#pragma once

#include <stdbool.h>
#include <stdint.h>
#include "esp_err.h"

#define BUDDY_MAX_WIFI_SLOTS 4
#define BUDDY_MAX_HOST_SLOTS 4

typedef enum {
    BUDDY_PORTAL_NONE = 0,
    BUDDY_PORTAL_SRUN4K = 1,
} buddy_portal_type_t;

typedef struct {
    bool used;
    char ssid[33];
    char password[65];
    uint8_t portal_type;   /* buddy_portal_type_t */
    char portal_user[48];
    char portal_pass[65];
    uint16_t portal_acid;  /* 0 = auto-detect (fallback 1), default 1 */
} buddy_wifi_slot_t;

typedef struct {
    bool used;
    char name[33];
    char token[65];        /* 64 lowercase hex + NUL */
    int8_t preferred_wifi; /* -1 or 0..BUDDY_MAX_WIFI_SLOTS-1 */
} buddy_host_slot_t;

typedef struct {
    buddy_wifi_slot_t wifi[BUDDY_MAX_WIFI_SLOTS];
    buddy_host_slot_t hosts[BUDDY_MAX_HOST_SLOTS];
    int8_t active_wifi;    /* -1 or 0..BUDDY_MAX_WIFI_SLOTS-1 */
    int8_t active_host;    /* -1 or 0..BUDDY_MAX_HOST_SLOTS-1 */
} buddy_profiles_t;

/* Loads profiles from NVS namespace "buddy". Migrates legacy ssid/password/token
 * into slot 0 automatically on first boot after upgrading. */
esp_err_t buddy_profiles_init(void);

/* Thread-safe copy of all slots and active indices. */
void buddy_profiles_get(buddy_profiles_t *out);

/* Save or overwrite a Wi-Fi slot. If `slot` is -1, picks first free slot (or overwrites
 * active/last? returns ESP_ERR_NO_MEM when all 4 are full). Outputs assigned index via `out_slot`. */
esp_err_t buddy_profiles_save_wifi(int slot, const buddy_wifi_slot_t *cfg, bool activate, int *out_slot);
esp_err_t buddy_profiles_delete_wifi(int slot);
esp_err_t buddy_profiles_select_wifi(int slot);

/* Add a new host slot (or reuse first free slot). Returns ESP_ERR_NO_MEM when full. */
esp_err_t buddy_profiles_add_host(const char *name, const char *token, int8_t preferred_wifi, bool activate, int *out_slot);
esp_err_t buddy_profiles_delete_host(int slot);
esp_err_t buddy_profiles_select_host(int slot);

/* Helper counts & active accessors. */
int buddy_profiles_wifi_count(const buddy_profiles_t *p);
int buddy_profiles_host_count(const buddy_profiles_t *p);
bool buddy_profiles_get_active_wifi(buddy_wifi_slot_t *out);
bool buddy_profiles_get_active_host(buddy_host_slot_t *out);
