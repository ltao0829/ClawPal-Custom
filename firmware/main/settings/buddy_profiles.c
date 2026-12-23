#include "buddy_profiles.h"

#include <ctype.h>
#include <stdio.h>
#include <string.h>

#include "esp_check.h"
#include "esp_log.h"
#include "esp_random.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "nvs.h"

#define PROF_META_VERSION 1
#define NVS_NS "buddy"

static const char *TAG = "buddy_profiles";

typedef struct {
    uint8_t version;
    int8_t active_wifi;
    int8_t active_host;
    uint8_t reserved;
} prof_meta_t;

static SemaphoreHandle_t prof_lock;
static buddy_profiles_t store;

static bool is_lower_hex_64(const char *s)
{
    if (!s || strlen(s) != 64) return false;
    for (int i = 0; i < 64; ++i) {
        if (!isxdigit((unsigned char)s[i])) return false;
    }
    return true;
}

static void random_hex_32(char out[65])
{
    static const char hex[] = "0123456789abcdef";
    uint8_t rnd[32];
    esp_fill_random(rnd, sizeof(rnd));
    for (int i = 0; i < 32; ++i) {
        out[i * 2] = hex[rnd[i] >> 4];
        out[i * 2 + 1] = hex[rnd[i] & 15];
    }
    out[64] = '\0';
    memset(rnd, 0, sizeof(rnd));
}

static void normalize_lower(char *s)
{
    for (; *s; ++s) *s = (char)tolower((unsigned char)*s);
}

static esp_err_t load_legacy_str(nvs_handle_t nvs, const char *key, char *out, size_t cap)
{
    size_t sz = cap;
    out[0] = '\0';
    esp_err_t err = nvs_get_str(nvs, key, out, &sz);
    return err == ESP_ERR_NVS_NOT_FOUND ? ESP_OK : err;
}

static void slot_key(char out[8], const char *prefix, int idx)
{
    snprintf(out, 8, "%s%d", prefix, idx);
}

/* Keep legacy NVS keys synced with active slots so rollback or USB tools stay compatible. */
static esp_err_t sync_legacy_locked(nvs_handle_t nvs)
{
    esp_err_t err = ESP_OK;
    if (store.active_wifi >= 0 && store.active_wifi < BUDDY_MAX_WIFI_SLOTS && store.wifi[store.active_wifi].used) {
        const buddy_wifi_slot_t *w = &store.wifi[store.active_wifi];
        err = nvs_set_str(nvs, "ssid", w->ssid);
        if (err == ESP_OK) err = nvs_set_str(nvs, "password", w->password);
    } else {
        err = nvs_set_str(nvs, "ssid", "");
        if (err == ESP_OK) err = nvs_set_str(nvs, "password", "");
    }
    if (err == ESP_OK && store.active_host >= 0 && store.active_host < BUDDY_MAX_HOST_SLOTS && store.hosts[store.active_host].used) {
        err = nvs_set_str(nvs, "token", store.hosts[store.active_host].token);
    }
    return err;
}

static esp_err_t persist_meta_locked(nvs_handle_t nvs)
{
    prof_meta_t meta = {
        .version = PROF_META_VERSION,
        .active_wifi = store.active_wifi,
        .active_host = store.active_host,
        .reserved = 0,
    };
    esp_err_t err = nvs_set_blob(nvs, "prof_v1", &meta, sizeof(meta));
    if (err == ESP_OK) err = sync_legacy_locked(nvs);
    return err;
}

static esp_err_t persist_wifi_locked(nvs_handle_t nvs, int slot)
{
    char key[8];
    slot_key(key, "wf", slot);
    if (!store.wifi[slot].used) {
        esp_err_t err = nvs_erase_key(nvs, key);
        return err == ESP_ERR_NVS_NOT_FOUND ? ESP_OK : err;
    }
    return nvs_set_blob(nvs, key, &store.wifi[slot], sizeof(buddy_wifi_slot_t));
}

static esp_err_t persist_host_locked(nvs_handle_t nvs, int slot)
{
    char key[8];
    slot_key(key, "hs", slot);
    if (!store.hosts[slot].used) {
        esp_err_t err = nvs_erase_key(nvs, key);
        return err == ESP_ERR_NVS_NOT_FOUND ? ESP_OK : err;
    }
    return nvs_set_blob(nvs, key, &store.hosts[slot], sizeof(buddy_host_slot_t));
}

static int first_used_wifi_locked(void)
{
    for (int i = 0; i < BUDDY_MAX_WIFI_SLOTS; ++i) {
        if (store.wifi[i].used && store.wifi[i].ssid[0]) return i;
    }
    return -1;
}

static int first_used_host_locked(void)
{
    for (int i = 0; i < BUDDY_MAX_HOST_SLOTS; ++i) {
        if (store.hosts[i].used && is_lower_hex_64(store.hosts[i].token)) return i;
    }
    return -1;
}

esp_err_t buddy_profiles_init(void)
{
    if (!prof_lock) {
        prof_lock = xSemaphoreCreateMutex();
        if (!prof_lock) return ESP_ERR_NO_MEM;
    }
    xSemaphoreTake(prof_lock, portMAX_DELAY);
    memset(&store, 0, sizeof(store));
    store.active_wifi = -1;
    store.active_host = -1;

    nvs_handle_t nvs;
    esp_err_t err = nvs_open(NVS_NS, NVS_READWRITE, &nvs);
    if (err != ESP_OK) {
        xSemaphoreGive(prof_lock);
        return err;
    }

    prof_meta_t meta = {0};
    size_t meta_sz = sizeof(meta);
    esp_err_t meta_err = nvs_get_blob(nvs, "prof_v1", &meta, &meta_sz);

    if (meta_err == ESP_OK && meta_sz == sizeof(meta) && meta.version == PROF_META_VERSION) {
        for (int i = 0; i < BUDDY_MAX_WIFI_SLOTS; ++i) {
            char key[8];
            slot_key(key, "wf", i);
            size_t sz = sizeof(buddy_wifi_slot_t);
            buddy_wifi_slot_t w = {0};
            if (nvs_get_blob(nvs, key, &w, &sz) == ESP_OK && sz == sizeof(buddy_wifi_slot_t) && w.used && w.ssid[0]) {
                w.ssid[sizeof(w.ssid) - 1] = '\0';
                w.password[sizeof(w.password) - 1] = '\0';
                w.portal_user[sizeof(w.portal_user) - 1] = '\0';
                w.portal_pass[sizeof(w.portal_pass) - 1] = '\0';
                store.wifi[i] = w;
            }
        }
        for (int i = 0; i < BUDDY_MAX_HOST_SLOTS; ++i) {
            char key[8];
            slot_key(key, "hs", i);
            size_t sz = sizeof(buddy_host_slot_t);
            buddy_host_slot_t h = {0};
            if (nvs_get_blob(nvs, key, &h, &sz) == ESP_OK && sz == sizeof(buddy_host_slot_t) && h.used && is_lower_hex_64(h.token)) {
                h.name[sizeof(h.name) - 1] = '\0';
                h.token[sizeof(h.token) - 1] = '\0';
                normalize_lower(h.token);
                store.hosts[i] = h;
            }
        }
        store.active_wifi = (meta.active_wifi >= 0 && meta.active_wifi < BUDDY_MAX_WIFI_SLOTS && store.wifi[meta.active_wifi].used)
            ? meta.active_wifi : first_used_wifi_locked();
        store.active_host = (meta.active_host >= 0 && meta.active_host < BUDDY_MAX_HOST_SLOTS && store.hosts[meta.active_host].used)
            ? meta.active_host : first_used_host_locked();
        ESP_LOGI(TAG, "Loaded profiles: %d wifi, %d hosts (active w=%d h=%d)",
                 buddy_profiles_wifi_count(&store), buddy_profiles_host_count(&store),
                 (int)store.active_wifi, (int)store.active_host);
    } else {
        /* Migrate existing single-host legacy NVS keys into slot 0. */
        char ssid[33], password[65], token[65];
        err = load_legacy_str(nvs, "ssid", ssid, sizeof(ssid));
        if (err == ESP_OK) err = load_legacy_str(nvs, "password", password, sizeof(password));
        if (err == ESP_OK) err = load_legacy_str(nvs, "token", token, sizeof(token));
        if (err == ESP_OK) {
            if (!is_lower_hex_64(token)) {
                random_hex_32(token);
            } else {
                normalize_lower(token);
            }
            if (ssid[0]) {
                store.wifi[0].used = true;
                strlcpy(store.wifi[0].ssid, ssid, sizeof(store.wifi[0].ssid));
                strlcpy(store.wifi[0].password, password, sizeof(store.wifi[0].password));
                store.wifi[0].portal_type = BUDDY_PORTAL_NONE;
                store.wifi[0].portal_acid = 1;
                store.active_wifi = 0;
                err = persist_wifi_locked(nvs, 0);
            }
            store.hosts[0].used = true;
            strlcpy(store.hosts[0].name, "PC 1", sizeof(store.hosts[0].name));
            strlcpy(store.hosts[0].token, token, sizeof(store.hosts[0].token));
            store.hosts[0].preferred_wifi = store.active_wifi;
            store.active_host = 0;
            if (err == ESP_OK) err = persist_host_locked(nvs, 0);
            if (err == ESP_OK) err = persist_meta_locked(nvs);
            if (err == ESP_OK) err = nvs_commit(nvs);
            memset(password, 0, sizeof(password));
            memset(token, 0, sizeof(token));
            ESP_LOGI(TAG, "Migrated legacy settings into slot 0 (wifi=%s)", store.active_wifi == 0 ? "yes" : "no");
        }
    }

    /* Guarantee at least one valid host slot with a 64-hex token exists. */
    if (err == ESP_OK && store.active_host < 0) {
        char token[65];
        random_hex_32(token);
        store.hosts[0].used = true;
        strlcpy(store.hosts[0].name, "PC 1", sizeof(store.hosts[0].name));
        strlcpy(store.hosts[0].token, token, sizeof(store.hosts[0].token));
        store.hosts[0].preferred_wifi = store.active_wifi;
        store.active_host = 0;
        memset(token, 0, sizeof(token));
        err = persist_host_locked(nvs, 0);
        if (err == ESP_OK) err = persist_meta_locked(nvs);
        if (err == ESP_OK) err = nvs_commit(nvs);
    }

    nvs_close(nvs);
    xSemaphoreGive(prof_lock);
    return err;
}

void buddy_profiles_get(buddy_profiles_t *out)
{
    if (!out || !prof_lock) return;
    xSemaphoreTake(prof_lock, portMAX_DELAY);
    *out = store;
    xSemaphoreGive(prof_lock);
}

int buddy_profiles_wifi_count(const buddy_profiles_t *p)
{
    int count = 0;
    for (int i = 0; i < BUDDY_MAX_WIFI_SLOTS; ++i) if (p->wifi[i].used) ++count;
    return count;
}

int buddy_profiles_host_count(const buddy_profiles_t *p)
{
    int count = 0;
    for (int i = 0; i < BUDDY_MAX_HOST_SLOTS; ++i) if (p->hosts[i].used) ++count;
    return count;
}

bool buddy_profiles_get_active_wifi(buddy_wifi_slot_t *out)
{
    if (!out || !prof_lock) return false;
    xSemaphoreTake(prof_lock, portMAX_DELAY);
    bool ok = store.active_wifi >= 0 && store.active_wifi < BUDDY_MAX_WIFI_SLOTS && store.wifi[store.active_wifi].used;
    if (ok) *out = store.wifi[store.active_wifi];
    else memset(out, 0, sizeof(*out));
    xSemaphoreGive(prof_lock);
    return ok;
}

bool buddy_profiles_get_active_host(buddy_host_slot_t *out)
{
    if (!out || !prof_lock) return false;
    xSemaphoreTake(prof_lock, portMAX_DELAY);
    bool ok = store.active_host >= 0 && store.active_host < BUDDY_MAX_HOST_SLOTS && store.hosts[store.active_host].used;
    if (ok) *out = store.hosts[store.active_host];
    else memset(out, 0, sizeof(*out));
    xSemaphoreGive(prof_lock);
    return ok;
}

esp_err_t buddy_profiles_save_wifi(int slot, const buddy_wifi_slot_t *cfg, bool activate, int *out_slot)
{
    if (!prof_lock || !cfg || !cfg->ssid[0] || strlen(cfg->ssid) > 32) return ESP_ERR_INVALID_ARG;
    size_t plen = strlen(cfg->password);
    if (!(plen == 0 || (plen >= 8 && plen <= 64))) return ESP_ERR_INVALID_ARG;

    xSemaphoreTake(prof_lock, portMAX_DELAY);
    int target = slot;
    if (target < 0) {
        /* Reuse matching SSID slot first if already saved. */
        for (int i = 0; i < BUDDY_MAX_WIFI_SLOTS; ++i) {
            if (store.wifi[i].used && strcmp(store.wifi[i].ssid, cfg->ssid) == 0) {
                target = i;
                break;
            }
        }
        if (target < 0) {
            for (int i = 0; i < BUDDY_MAX_WIFI_SLOTS; ++i) {
                if (!store.wifi[i].used) { target = i; break; }
            }
        }
        if (target < 0) {
            xSemaphoreGive(prof_lock);
            return ESP_ERR_NO_MEM;
        }
    } else if (target >= BUDDY_MAX_WIFI_SLOTS) {
        xSemaphoreGive(prof_lock);
        return ESP_ERR_INVALID_ARG;
    }

    buddy_wifi_slot_t clean = *cfg;
    clean.used = true;
    clean.ssid[sizeof(clean.ssid) - 1] = '\0';
    clean.password[sizeof(clean.password) - 1] = '\0';
    clean.portal_user[sizeof(clean.portal_user) - 1] = '\0';
    clean.portal_pass[sizeof(clean.portal_pass) - 1] = '\0';
    if (clean.portal_type > BUDDY_PORTAL_SRUN4K) clean.portal_type = BUDDY_PORTAL_NONE;
    if (clean.portal_type == BUDDY_PORTAL_NONE) {
        clean.portal_user[0] = '\0';
        clean.portal_pass[0] = '\0';
    }
    store.wifi[target] = clean;
    if (activate || store.active_wifi < 0) store.active_wifi = (int8_t)target;

    nvs_handle_t nvs;
    esp_err_t err = nvs_open(NVS_NS, NVS_READWRITE, &nvs);
    if (err == ESP_OK) {
        err = persist_wifi_locked(nvs, target);
        if (err == ESP_OK) err = persist_meta_locked(nvs);
        if (err == ESP_OK) err = nvs_commit(nvs);
        nvs_close(nvs);
    }
    if (err == ESP_OK && out_slot) *out_slot = target;
    xSemaphoreGive(prof_lock);
    return err;
}

esp_err_t buddy_profiles_delete_wifi(int slot)
{
    if (!prof_lock || slot < 0 || slot >= BUDDY_MAX_WIFI_SLOTS) return ESP_ERR_INVALID_ARG;
    xSemaphoreTake(prof_lock, portMAX_DELAY);
    if (!store.wifi[slot].used) {
        xSemaphoreGive(prof_lock);
        return ESP_ERR_NOT_FOUND;
    }
    memset(&store.wifi[slot], 0, sizeof(buddy_wifi_slot_t));
    if (store.active_wifi == slot) {
        store.active_wifi = (int8_t)first_used_wifi_locked();
    }
    for (int i = 0; i < BUDDY_MAX_HOST_SLOTS; ++i) {
        if (store.hosts[i].used && store.hosts[i].preferred_wifi == slot) {
            store.hosts[i].preferred_wifi = -1;
        }
    }
    nvs_handle_t nvs;
    esp_err_t err = nvs_open(NVS_NS, NVS_READWRITE, &nvs);
    if (err == ESP_OK) {
        err = persist_wifi_locked(nvs, slot);
        if (err == ESP_OK) err = persist_meta_locked(nvs);
        if (err == ESP_OK) err = nvs_commit(nvs);
        nvs_close(nvs);
    }
    xSemaphoreGive(prof_lock);
    return err;
}

esp_err_t buddy_profiles_select_wifi(int slot)
{
    if (!prof_lock || slot < 0 || slot >= BUDDY_MAX_WIFI_SLOTS) return ESP_ERR_INVALID_ARG;
    xSemaphoreTake(prof_lock, portMAX_DELAY);
    if (!store.wifi[slot].used) {
        xSemaphoreGive(prof_lock);
        return ESP_ERR_NOT_FOUND;
    }
    store.active_wifi = (int8_t)slot;
    nvs_handle_t nvs;
    esp_err_t err = nvs_open(NVS_NS, NVS_READWRITE, &nvs);
    if (err == ESP_OK) {
        err = persist_meta_locked(nvs);
        if (err == ESP_OK) err = nvs_commit(nvs);
        nvs_close(nvs);
    }
    xSemaphoreGive(prof_lock);
    return err;
}

esp_err_t buddy_profiles_add_host(const char *name, const char *token, int8_t preferred_wifi, bool activate, int *out_slot)
{
    if (!prof_lock || !is_lower_hex_64(token)) return ESP_ERR_INVALID_ARG;
    xSemaphoreTake(prof_lock, portMAX_DELAY);
    int target = -1;
    for (int i = 0; i < BUDDY_MAX_HOST_SLOTS; ++i) {
        if (!store.hosts[i].used) { target = i; break; }
    }
    if (target < 0) {
        xSemaphoreGive(prof_lock);
        return ESP_ERR_NO_MEM;
    }
    buddy_host_slot_t h = {0};
    h.used = true;
    if (name && name[0]) strlcpy(h.name, name, sizeof(h.name));
    else snprintf(h.name, sizeof(h.name), "PC %d", target + 1);
    strlcpy(h.token, token, sizeof(h.token));
    normalize_lower(h.token);
    h.preferred_wifi = (preferred_wifi >= 0 && preferred_wifi < BUDDY_MAX_WIFI_SLOTS) ? preferred_wifi : -1;
    store.hosts[target] = h;
    if (activate || store.active_host < 0) store.active_host = (int8_t)target;

    nvs_handle_t nvs;
    esp_err_t err = nvs_open(NVS_NS, NVS_READWRITE, &nvs);
    if (err == ESP_OK) {
        err = persist_host_locked(nvs, target);
        if (err == ESP_OK) err = persist_meta_locked(nvs);
        if (err == ESP_OK) err = nvs_commit(nvs);
        nvs_close(nvs);
    }
    if (err == ESP_OK && out_slot) *out_slot = target;
    xSemaphoreGive(prof_lock);
    return err;
}

esp_err_t buddy_profiles_delete_host(int slot)
{
    if (!prof_lock || slot < 0 || slot >= BUDDY_MAX_HOST_SLOTS) return ESP_ERR_INVALID_ARG;
    xSemaphoreTake(prof_lock, portMAX_DELAY);
    if (!store.hosts[slot].used) {
        xSemaphoreGive(prof_lock);
        return ESP_ERR_NOT_FOUND;
    }
    memset(&store.hosts[slot], 0, sizeof(buddy_host_slot_t));
    if (store.active_host == slot) {
        store.active_host = (int8_t)first_used_host_locked();
    }
    nvs_handle_t nvs;
    esp_err_t err = nvs_open(NVS_NS, NVS_READWRITE, &nvs);
    if (err == ESP_OK) {
        err = persist_host_locked(nvs, slot);
        if (err == ESP_OK) err = persist_meta_locked(nvs);
        if (err == ESP_OK) err = nvs_commit(nvs);
        nvs_close(nvs);
    }
    xSemaphoreGive(prof_lock);
    return err;
}

esp_err_t buddy_profiles_select_host(int slot)
{
    if (!prof_lock || slot < 0 || slot >= BUDDY_MAX_HOST_SLOTS) return ESP_ERR_INVALID_ARG;
    xSemaphoreTake(prof_lock, portMAX_DELAY);
    if (!store.hosts[slot].used) {
        xSemaphoreGive(prof_lock);
        return ESP_ERR_NOT_FOUND;
    }
    store.active_host = (int8_t)slot;
    nvs_handle_t nvs;
    esp_err_t err = nvs_open(NVS_NS, NVS_READWRITE, &nvs);
    if (err == ESP_OK) {
        err = persist_meta_locked(nvs);
        if (err == ESP_OK) err = nvs_commit(nvs);
        nvs_close(nvs);
    }
    xSemaphoreGive(prof_lock);
    return err;
}
