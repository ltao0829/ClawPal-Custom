#pragma once

#include "esp_err.h"
#include "buddy_model.h"

typedef struct {
    /* Callbacks run on network tasks. Copy strings/data before returning. */
    void (*on_state)(buddy_connection_state_t state, const char *ssid,
                     const char *ip, const char *detail);
    void (*on_stats)(const buddy_stats_t *stats);
    /* Show an Allow/Deny prompt; repeated while the companion waits, so it must be idempotent.
     * Detail is the new firmware version or Wi-Fi network name, or empty from older companions. */
    void (*on_confirm)(buddy_confirm_action_t action, const char *detail);
} buddy_network_callbacks_t;

/* NVS must already be initialized. Namespace buddy: ssid, password, token,
 * setup_key. Secrets are never written to logs. */
esp_err_t buddy_network_start(const buddy_network_callbacks_t *callbacks);

/* Nonblocking request for play_pause, next, previous, shuffle, repeat, mute,
 * seek (value in seconds) or volume (value 0..100); toggles ignore the value.
 * False means offline, unsupported, or busy. Acceptance means queued, not
 * confirmed execution; music.control_id/control_ok/control_error in telemetry
 * confirm the result. */
bool buddy_network_music_control(const char *action, uint32_t value);

/* Record the touch-screen answer to a pending confirmation. Safe from the UI task. */
void buddy_network_confirm_result(buddy_confirm_action_t action, bool approved);

/* Multi-Wi-Fi & Multi-Host actions (non-blocking, safe from LVGL callbacks). */
bool buddy_network_switch_wifi(int slot);
bool buddy_network_delete_wifi(int slot);
bool buddy_network_switch_host(int slot);
bool buddy_network_delete_host(int slot);
bool buddy_network_open_setup_ap(char out_ssid[33], char out_pass[65]);
void buddy_network_close_setup_ap(void);
bool buddy_network_setup_ap_info(bool *active, char out_ssid[33], char out_pass[65]);
bool buddy_network_setup_ap_state(bool *active, bool *starting, char out_ssid[33], char out_pass[65], char out_err[48]);
uint8_t buddy_network_last_disconnect_reason(void);
uint8_t buddy_network_ap_clients(void);
void buddy_network_trigger_portal(void);
