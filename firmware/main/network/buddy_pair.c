#include "buddy_pair.h"
#include "buddy_profiles.h"

#include <ctype.h>
#include <stdio.h>
#include <string.h>

#include "cJSON.h"
#include "esp_log.h"
#include "esp_random.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "mbedtls/ecdh.h"
#include "mbedtls/ecp.h"
#include "mbedtls/gcm.h"
#include "mbedtls/md.h"
#include "mbedtls/sha256.h"

#define PAIR_WINDOW_US (120LL * 1000 * 1000)
#define PAIR_MAX_ATTEMPTS 3

static const char *TAG = "buddy_pair";

static SemaphoreHandle_t pair_lock;
static char dev_id[13];
static char brd_id[48];
static buddy_pair_done_cb_t done_cb;

static bool active;
static char pin[7];
static int64_t expires_us;
static uint8_t attempts;
static bool key_ready;
static mbedtls_ecp_group grp;
static mbedtls_mpi priv_d;
static mbedtls_ecp_point pub_q;
static char pending_token[65];
static char pending_host[33];

static int esp_rng_cb(void *ctx, unsigned char *buf, size_t len)
{
    (void)ctx;
    esp_fill_random(buf, len);
    return 0;
}

static void to_hex(const uint8_t *in, size_t len, char *out)
{
    static const char hex[] = "0123456789abcdef";
    for (size_t i = 0; i < len; ++i) {
        out[i * 2] = hex[in[i] >> 4];
        out[i * 2 + 1] = hex[in[i] & 15];
    }
    out[len * 2] = '\0';
}

static int hex_val(char c)
{
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}

static bool from_hex(const char *hex, uint8_t *out, size_t out_len)
{
    if (!hex || strlen(hex) != out_len * 2) return false;
    for (size_t i = 0; i < out_len; ++i) {
        int hi = hex_val(hex[i * 2]);
        int lo = hex_val(hex[i * 2 + 1]);
        if (hi < 0 || lo < 0) return false;
        out[i] = (uint8_t)((hi << 4) | lo);
    }
    return true;
}

static bool hmac_sha256_hex(const char *key, const char *msg, char out_hex[65])
{
    uint8_t digest[32];
    const mbedtls_md_info_t *info = mbedtls_md_info_from_type(MBEDTLS_MD_SHA256);
    if (!info || mbedtls_md_hmac(info, (const uint8_t *)key, strlen(key),
                                 (const uint8_t *)msg, strlen(msg), digest) != 0) return false;
    to_hex(digest, 32, out_hex);
    return true;
}

static bool eq_const_time(const char *a, const char *b, size_t len)
{
    uint8_t diff = 0;
    for (size_t i = 0; i < len; ++i) diff |= (uint8_t)(a[i] ^ b[i]);
    return diff == 0;
}

static void clear_locked(void)
{
    active = false;
    memset(pin, 0, sizeof(pin));
    expires_us = 0;
    attempts = 0;
    memset(pending_token, 0, sizeof(pending_token));
    memset(pending_host, 0, sizeof(pending_host));
    if (key_ready) {
        mbedtls_ecp_point_free(&pub_q);
        mbedtls_mpi_free(&priv_d);
        mbedtls_ecp_group_free(&grp);
        key_ready = false;
    }
}

void buddy_pair_init(const char *device_id, const char *board_id, buddy_pair_done_cb_t on_done)
{
    if (!pair_lock) pair_lock = xSemaphoreCreateMutex();
    strlcpy(dev_id, device_id ? device_id : "", sizeof(dev_id));
    strlcpy(brd_id, board_id ? board_id : "", sizeof(brd_id));
    done_cb = on_done;
}

bool buddy_pair_start(char out_pin[7])
{
    if (!pair_lock) return false;
    xSemaphoreTake(pair_lock, portMAX_DELAY);
    clear_locked();

    mbedtls_ecp_group_init(&grp);
    mbedtls_mpi_init(&priv_d);
    mbedtls_ecp_point_init(&pub_q);
    key_ready = true;

    if (mbedtls_ecp_group_load(&grp, MBEDTLS_ECP_DP_SECP256R1) != 0 ||
        mbedtls_ecdh_gen_public(&grp, &priv_d, &pub_q, esp_rng_cb, NULL) != 0) {
        clear_locked();
        xSemaphoreGive(pair_lock);
        ESP_LOGE(TAG, "ECDH keygen failed");
        return false;
    }

    uint32_t code = esp_random() % 1000000U;
    snprintf(pin, sizeof(pin), "%06lu", (unsigned long)code);
    expires_us = esp_timer_get_time() + PAIR_WINDOW_US;
    attempts = 0;
    active = true;
    if (out_pin) memcpy(out_pin, pin, 7);
    xSemaphoreGive(pair_lock);
    ESP_LOGI(TAG, "Pairing window opened (120s)");
    return true;
}

void buddy_pair_cancel(void)
{
    if (!pair_lock) return;
    xSemaphoreTake(pair_lock, portMAX_DELAY);
    clear_locked();
    xSemaphoreGive(pair_lock);
}

static bool expire_check_locked(void)
{
    if (active && esp_timer_get_time() >= expires_us) {
        clear_locked();
        return false;
    }
    return active;
}

bool buddy_pair_is_active(void)
{
    if (!pair_lock) return false;
    xSemaphoreTake(pair_lock, portMAX_DELAY);
    bool ok = expire_check_locked();
    xSemaphoreGive(pair_lock);
    return ok;
}

void buddy_pair_status(bool *is_active, char pin_out[7], uint32_t *remaining_s, uint8_t *attempts_left)
{
    if (!pair_lock) {
        if (is_active) *is_active = false;
        if (pin_out) pin_out[0] = '\0';
        if (remaining_s) *remaining_s = 0;
        if (attempts_left) *attempts_left = 0;
        return;
    }
    xSemaphoreTake(pair_lock, portMAX_DELAY);
    bool ok = expire_check_locked();
    if (is_active) *is_active = ok;
    if (pin_out) {
        if (ok) memcpy(pin_out, pin, 7);
        else pin_out[0] = '\0';
    }
    if (remaining_s) {
        int64_t left = ok ? (expires_us - esp_timer_get_time()) : 0;
        *remaining_s = left > 0 ? (uint32_t)(left / 1000000LL) : 0;
    }
    if (attempts_left) {
        *attempts_left = ok && attempts < PAIR_MAX_ATTEMPTS ? (uint8_t)(PAIR_MAX_ATTEMPTS - attempts) : 0;
    }
    xSemaphoreGive(pair_lock);
}

int buddy_pair_exchange(const char *body, size_t body_len, char *out_json, size_t out_cap)
{
    if (!pair_lock || !body || !out_json) return 500;
    xSemaphoreTake(pair_lock, portMAX_DELAY);
    if (!expire_check_locked() || !key_ready) {
        xSemaphoreGive(pair_lock);
        snprintf(out_json, out_cap, "{\"error\":\"closed\"}");
        return 403;
    }

    cJSON *root = cJSON_ParseWithLength(body, body_len);
    const char *pub_hex = cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(root, "pub"));
    const char *mac_hex = cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(root, "mac"));
    const char *host = cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(root, "host"));
    uint8_t peer_pub[65];
    bool valid = pub_hex && strlen(pub_hex) == 130 && from_hex(pub_hex, peer_pub, 65) && peer_pub[0] == 0x04 &&
                 mac_hex && strlen(mac_hex) == 64;
    if (!valid) {
        cJSON_Delete(root);
        xSemaphoreGive(pair_lock);
        snprintf(out_json, out_cap, "{\"error\":\"invalid\"}");
        return 400;
    }

    char mac_msg[160], expected_mac[65];
    snprintf(mac_msg, sizeof(mac_msg), "%s|%s", pub_hex, dev_id);
    if (!hmac_sha256_hex(pin, mac_msg, expected_mac)) {
        cJSON_Delete(root);
        xSemaphoreGive(pair_lock);
        snprintf(out_json, out_cap, "{\"error\":\"crypto\"}");
        return 500;
    }

    char supplied_mac[65];
    for (int i = 0; i < 64; ++i) supplied_mac[i] = (char)tolower((unsigned char)mac_hex[i]);
    supplied_mac[64] = '\0';

    if (!eq_const_time(expected_mac, supplied_mac, 64)) {
        attempts++;
        uint8_t rem = attempts < PAIR_MAX_ATTEMPTS ? (uint8_t)(PAIR_MAX_ATTEMPTS - attempts) : 0;
        if (attempts >= PAIR_MAX_ATTEMPTS) {
            clear_locked();
            cJSON_Delete(root);
            xSemaphoreGive(pair_lock);
            ESP_LOGW(TAG, "Pairing locked after 3 wrong PINs");
            snprintf(out_json, out_cap, "{\"error\":\"locked\"}");
            return 403;
        }
        cJSON_Delete(root);
        xSemaphoreGive(pair_lock);
        snprintf(out_json, out_cap, "{\"error\":\"bad_pin\",\"remaining\":%u}", (unsigned)rem);
        return 401;
    }

    /* ECDH shared secret -> SHA256(S || pin || "clawpal-pair-v1") */
    mbedtls_ecp_point qp;
    mbedtls_mpi z;
    mbedtls_ecp_point_init(&qp);
    mbedtls_mpi_init(&z);

    uint8_t shared[32], kdf_in[32 + 6 + 15], enc_key[32];
    uint8_t board_pub[65];
    size_t board_pub_len = 0;
    bool ok = mbedtls_ecp_point_read_binary(&grp, &qp, peer_pub, 65) == 0 &&
              mbedtls_ecp_check_pubkey(&grp, &qp) == 0 &&
              mbedtls_ecdh_compute_shared(&grp, &z, &qp, &priv_d, esp_rng_cb, NULL) == 0 &&
              mbedtls_mpi_write_binary(&z, shared, 32) == 0 &&
              mbedtls_ecp_point_write_binary(&grp, &pub_q, MBEDTLS_ECP_PF_UNCOMPRESSED, &board_pub_len, board_pub, sizeof(board_pub)) == 0 &&
              board_pub_len == 65;

    mbedtls_mpi_free(&z);
    mbedtls_ecp_point_free(&qp);

    if (!ok) {
        cJSON_Delete(root);
        xSemaphoreGive(pair_lock);
        snprintf(out_json, out_cap, "{\"error\":\"ecdh\"}");
        return 400;
    }

    memcpy(kdf_in, shared, 32);
    memcpy(kdf_in + 32, pin, 6);
    memcpy(kdf_in + 38, "clawpal-pair-v1", 15);
    mbedtls_sha256(kdf_in, sizeof(kdf_in), enc_key, 0);
    memset(shared, 0, sizeof(shared));
    memset(kdf_in, 0, sizeof(kdf_in));

    uint8_t tok_rnd[32], iv[12], ct[64], tag[16];
    esp_fill_random(tok_rnd, sizeof(tok_rnd));
    esp_fill_random(iv, sizeof(iv));
    to_hex(tok_rnd, 32, pending_token);
    memset(tok_rnd, 0, sizeof(tok_rnd));
    strlcpy(pending_host, (host && host[0]) ? host : "PC", sizeof(pending_host));

    mbedtls_gcm_context gcm;
    mbedtls_gcm_init(&gcm);
    ok = mbedtls_gcm_setkey(&gcm, MBEDTLS_CIPHER_ID_AES, enc_key, 256) == 0 &&
         mbedtls_gcm_crypt_and_tag(&gcm, MBEDTLS_GCM_ENCRYPT, 64, iv, 12,
                                   (const uint8_t *)dev_id, strlen(dev_id),
                                   (const uint8_t *)pending_token, ct, 16, tag) == 0;
    mbedtls_gcm_free(&gcm);
    memset(enc_key, 0, sizeof(enc_key));
    cJSON_Delete(root);

    if (!ok) {
        memset(pending_token, 0, sizeof(pending_token));
        xSemaphoreGive(pair_lock);
        snprintf(out_json, out_cap, "{\"error\":\"gcm\"}");
        return 500;
    }

    char board_pub_hex[131], iv_hex[25], ct_hex[129], tag_hex[33];
    to_hex(board_pub, 65, board_pub_hex);
    to_hex(iv, 12, iv_hex);
    to_hex(ct, 64, ct_hex);
    to_hex(tag, 16, tag_hex);
    snprintf(out_json, out_cap,
             "{\"pub\":\"%s\",\"iv\":\"%s\",\"ct\":\"%s\",\"tag\":\"%s\",\"board\":\"%s\",\"id\":\"%s\"}",
             board_pub_hex, iv_hex, ct_hex, tag_hex, brd_id, dev_id);
    xSemaphoreGive(pair_lock);
    return 200;
}

int buddy_pair_finish(const char *body, size_t body_len, int8_t active_wifi, char *out_json, size_t out_cap)
{
    if (!pair_lock || !body || !out_json) return 500;
    xSemaphoreTake(pair_lock, portMAX_DELAY);
    if (!expire_check_locked() || !pending_token[0]) {
        xSemaphoreGive(pair_lock);
        snprintf(out_json, out_cap, "{\"error\":\"closed\"}");
        return 403;
    }

    cJSON *root = cJSON_ParseWithLength(body, body_len);
    const char *proof_hex = cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(root, "proof"));
    const char *host_opt = cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(root, "host"));
    if (!proof_hex || strlen(proof_hex) != 64) {
        cJSON_Delete(root);
        xSemaphoreGive(pair_lock);
        snprintf(out_json, out_cap, "{\"error\":\"invalid\"}");
        return 400;
    }

    char msg[64], expected[65], supplied[65];
    snprintf(msg, sizeof(msg), "pair-finish|%s", dev_id);
    if (!hmac_sha256_hex(pending_token, msg, expected)) {
        cJSON_Delete(root);
        xSemaphoreGive(pair_lock);
        snprintf(out_json, out_cap, "{\"error\":\"crypto\"}");
        return 500;
    }
    for (int i = 0; i < 64; ++i) supplied[i] = (char)tolower((unsigned char)proof_hex[i]);
    supplied[64] = '\0';
    if (!eq_const_time(expected, supplied, 64)) {
        cJSON_Delete(root);
        xSemaphoreGive(pair_lock);
        snprintf(out_json, out_cap, "{\"error\":\"bad_proof\"}");
        return 401;
    }

    char final_host[33], final_token[65];
    strlcpy(final_host, (host_opt && host_opt[0]) ? host_opt : pending_host, sizeof(final_host));
    strlcpy(final_token, pending_token, sizeof(final_token));
    cJSON_Delete(root);

    int slot = -1;
    esp_err_t err = buddy_profiles_add_host(final_host, final_token, active_wifi, true, &slot);
    if (err != ESP_OK) {
        clear_locked();
        memset(final_token, 0, sizeof(final_token));
        xSemaphoreGive(pair_lock);
        snprintf(out_json, out_cap, "{\"error\":\"%s\"}", err == ESP_ERR_NO_MEM ? "full" : "storage");
        return err == ESP_ERR_NO_MEM ? 409 : 500;
    }

    clear_locked();
    xSemaphoreGive(pair_lock);

    if (done_cb) done_cb(slot, final_host, final_token);
    memset(final_token, 0, sizeof(final_token));
    ESP_LOGI(TAG, "Wireless pairing completed into host slot %d", slot);
    snprintf(out_json, out_cap, "{\"saved\":true,\"slot\":%d}", slot);
    return 200;
}
