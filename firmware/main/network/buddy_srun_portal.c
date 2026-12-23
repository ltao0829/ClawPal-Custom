#include "buddy_srun_portal.h"
#include "buddy_srun_crypto.h"

#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "cJSON.h"
#include "esp_crt_bundle.h"
#include "esp_heap_caps.h"
#include "esp_http_client.h"
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"

/* Override at build time (e.g. -DCLAWPAL_SRUN_PORTAL_HOST=\"gw.your-campus.edu.cn\") for your SRun4K gateway. */
#ifndef CLAWPAL_SRUN_PORTAL_HOST
#define CLAWPAL_SRUN_PORTAL_HOST "gw.example.edu.cn"
#endif
#define PORTAL_HOST CLAWPAL_SRUN_PORTAL_HOST
#define PORTAL_RESP_CAP 4096

static const char *TAG = "srun_portal";

static portMUX_TYPE status_lock = portMUX_INITIALIZER_UNLOCKED;
static buddy_portal_status_t current_status = { .state = BUDDY_PORTAL_IDLE, .message = "" };
static volatile bool login_running;

typedef struct {
    char ip[16];
    buddy_wifi_slot_t slot;
} portal_job_t;

static void set_status(buddy_portal_state_t state, const char *msg)
{
    taskENTER_CRITICAL(&status_lock);
    current_status.state = state;
    strlcpy(current_status.message, msg ? msg : "", sizeof(current_status.message));
    taskEXIT_CRITICAL(&status_lock);
}

void buddy_srun_portal_status(buddy_portal_status_t *out)
{
    if (!out) return;
    taskENTER_CRITICAL(&status_lock);
    *out = current_status;
    taskEXIT_CRITICAL(&status_lock);
}

void buddy_srun_portal_reset(void)
{
    set_status(BUDDY_PORTAL_IDLE, "");
}

/* Strip JSONP wrapper like jQuery1124001({...}) and parse inner JSON object. */
static cJSON *parse_jsonp(const char *body)
{
    const char *start = strchr(body, '{');
    const char *end = strrchr(body, '}');
    if (!start || !end || end <= start) return NULL;
    return cJSON_ParseWithLength(start, (size_t)(end - start + 1));
}

static int http_get_text(const char *url, bool use_tls, char *buf, size_t cap, char *loc_out, size_t loc_cap)
{
    if (loc_out && loc_cap > 0) loc_out[0] = '\0';
    esp_http_client_config_t cfg = {
        .url = url,
        .timeout_ms = 6000,
        .buffer_size = 1024,
        .buffer_size_tx = 1024,
        .disable_auto_redirect = true,
        .user_agent = "ClawPal/SRun4K",
    };
    if (use_tls) cfg.crt_bundle_attach = esp_crt_bundle_attach;

    esp_http_client_handle_t client = esp_http_client_init(&cfg);
    if (!client) return -1;

    esp_err_t err = esp_http_client_open(client, 0);
    int status = -1;
    if (err == ESP_OK) {
        esp_http_client_fetch_headers(client);
        status = esp_http_client_get_status_code(client);
        if (loc_out && loc_cap > 0) {
            char *loc = NULL;
            if (esp_http_client_get_header(client, "Location", &loc) == ESP_OK && loc) {
                strlcpy(loc_out, loc, loc_cap);
            }
        }
        if (buf && cap > 1 && status >= 200 && status < 300) {
            int n = esp_http_client_read_response(client, buf, (int)(cap - 1));
            if (n >= 0) buf[n] = '\0';
            else buf[0] = '\0';
        }
    }
    esp_http_client_cleanup(client);
    return status;
}

static void extract_acid_from_location(const char *location, char out[8])
{
    const char *p = strstr(location, "ac_id=");
    if (!p) { strlcpy(out, "1", 8); return; }
    p += 6;
    size_t i = 0;
    while (isdigit((unsigned char)p[i]) && i < 6) { out[i] = p[i]; ++i; }
    if (i == 0) strlcpy(out, "1", 8);
    else out[i] = '\0';
}

static bool portal_try_base(const char *scheme, bool use_tls, const portal_job_t *job, char *resp, size_t resp_cap)
{
    char *url = heap_caps_malloc(1536, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (!url) { set_status(BUDDY_PORTAL_FAILED, "内存不足"); return false; }

    /* Step 1: Check whether already authenticated. */
    set_status(BUDDY_PORTAL_CHECKING, "检查认证状态...");
    snprintf(url, 1536, "%s://" PORTAL_HOST "/cgi-bin/rad_user_info?callback=jQuery1124001", scheme);
    int st = http_get_text(url, use_tls, resp, resp_cap, NULL, 0);
    if (st == 200) {
        cJSON *json = parse_jsonp(resp);
        const char *err = cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(json, "error"));
        const char *uname = cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(json, "user_name"));
        bool online = err && strcmp(err, "ok") == 0 && uname && uname[0];
        cJSON_Delete(json);
        if (online) {
            free(url);
            set_status(BUDDY_PORTAL_ONLINE, "已在线");
            ESP_LOGI(TAG, "SRun4K portal already online");
            return true;
        }
    } else if (st < 0) {
        free(url);
        return false; /* Transport failed (e.g. TLS before NTP); caller can fall back to HTTP. */
    }

    if (!job->slot.portal_user[0] || !job->slot.portal_pass[0]) {
        free(url);
        set_status(BUDDY_PORTAL_FAILED, "未填校园网账号");
        return true;
    }

    /* Step 2: Resolve ac_id (default 1 for standard SRun4K portals). */
    char acid[8];
    if (job->slot.portal_acid > 0) {
        snprintf(acid, sizeof(acid), "%u", (unsigned)job->slot.portal_acid);
    } else {
        char loc[256];
        snprintf(url, 1536, "%s://" PORTAL_HOST "/", scheme);
        http_get_text(url, use_tls, NULL, 0, loc, sizeof(loc));
        extract_acid_from_location(loc, acid);
    }

    /* Step 3: Fetch challenge. */
    set_status(BUDDY_PORTAL_LOGGING_IN, "正在登录校园网...");
    char u_enc[128];
    if (!srun_url_encode(job->slot.portal_user, u_enc, sizeof(u_enc))) {
        free(url);
        set_status(BUDDY_PORTAL_FAILED, "账号编码失败");
        return true;
    }
    snprintf(url, 1536, "%s://" PORTAL_HOST "/cgi-bin/get_challenge?callback=jQuery1124001&username=%s&ip=%s",
             scheme, u_enc, job->ip);
    st = http_get_text(url, use_tls, resp, resp_cap, NULL, 0);
    if (st != 200) {
        free(url);
        set_status(BUDDY_PORTAL_FAILED, "获取挑战失败");
        return true;
    }
    cJSON *cj = parse_jsonp(resp);
    const char *chal_s = cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(cj, "challenge"));
    const char *cip_s = cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(cj, "client_ip"));
    char challenge[80] = "", client_ip[24] = "";
    if (chal_s) strlcpy(challenge, chal_s, sizeof(challenge));
    if (cip_s && cip_s[0]) strlcpy(client_ip, cip_s, sizeof(client_ip));
    else strlcpy(client_ip, job->ip, sizeof(client_ip));
    cJSON_Delete(cj);

    if (!challenge[0]) {
        free(url);
        set_status(BUDDY_PORTAL_FAILED, "挑战为空");
        return true;
    }

    /* Step 4: Build SRun4K payload and submit login. */
    char *query = heap_caps_malloc(1400, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (!query || !srun_build_login_query(job->slot.portal_user, job->slot.portal_pass,
                                         client_ip, acid, challenge, query, 1400)) {
        free(query);
        free(url);
        set_status(BUDDY_PORTAL_FAILED, "构造请求失败");
        return true;
    }
    snprintf(url, 1536, "%s://" PORTAL_HOST "/cgi-bin/srun_portal?%s", scheme, query);
    memset(query, 0, 1400);
    free(query);

    st = http_get_text(url, use_tls, resp, resp_cap, NULL, 0);
    free(url);
    if (st != 200) {
        set_status(BUDDY_PORTAL_FAILED, "登录请求失败");
        return true;
    }

    cJSON *lj = parse_jsonp(resp);
    const char *res = cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(lj, "res"));
    const char *err = cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(lj, "error"));
    const char *suc = cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(lj, "suc_msg"));
    const char *emsg = cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(lj, "error_msg"));
    bool ok = (res && strcmp(res, "ok") == 0) || (err && strcmp(err, "ok") == 0) ||
              (suc && strstr(suc, "login_ok") != NULL);
    if (ok) {
        set_status(BUDDY_PORTAL_ONLINE, "已登录");
        ESP_LOGI(TAG, "SRun4K portal login succeeded (ac_id=%s)", acid);
    } else {
        char msg[64];
        if (emsg && emsg[0]) snprintf(msg, sizeof(msg), "失败: %.52s", emsg);
        else snprintf(msg, sizeof(msg), "登录失败(%s)", err && err[0] ? err : "unknown");
        set_status(BUDDY_PORTAL_FAILED, msg);
        ESP_LOGW(TAG, "SRun4K portal login failed (ac_id=%s, err=%s)", acid, err ? err : "unknown");
    }
    cJSON_Delete(lj);
    return true;
}

static void portal_task(void *arg)
{
    portal_job_t *job = arg;
    char *resp = heap_caps_calloc(1, PORTAL_RESP_CAP, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (!resp) {
        set_status(BUDDY_PORTAL_FAILED, "内存不足");
    } else {
        bool handled = false;
        /* Pre-NTP boot has no valid wall clock, so TLS verification would fail before portal login. */
        if (time(NULL) >= 1700000000) {
            handled = portal_try_base("https", true, job, resp, PORTAL_RESP_CAP);
        }
        if (!handled) {
            if (!portal_try_base("http", false, job, resp, PORTAL_RESP_CAP)) {
                set_status(BUDDY_PORTAL_FAILED, "无法连接网关");
            }
        }
        free(resp);
    }
    memset(job, 0, sizeof(*job));
    free(job);
    login_running = false;
    vTaskDelete(NULL);
}

void buddy_srun_portal_trigger(const char *sta_ip, const buddy_wifi_slot_t *slot)
{
    if (!slot || slot->portal_type != BUDDY_PORTAL_SRUN4K) return;
    if (login_running) return;
    portal_job_t *job = calloc(1, sizeof(*job));
    if (!job) return;
    if (sta_ip) strlcpy(job->ip, sta_ip, sizeof(job->ip));
    job->slot = *slot;
    login_running = true;
    set_status(BUDDY_PORTAL_CHECKING, "正在连接校园网...");
    if (xTaskCreate(portal_task, "srun_portal", 6144, job, 2, NULL) != pdPASS) {
        memset(job, 0, sizeof(*job));
        free(job);
        login_running = false;
        set_status(BUDDY_PORTAL_FAILED, "任务启动失败");
    }
}
