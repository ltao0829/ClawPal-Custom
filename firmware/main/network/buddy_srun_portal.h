#pragma once

#include <stdbool.h>
#include <stdint.h>
#include "buddy_profiles.h"

typedef enum {
    BUDDY_PORTAL_IDLE = 0,
    BUDDY_PORTAL_CHECKING,
    BUDDY_PORTAL_LOGGING_IN,
    BUDDY_PORTAL_ONLINE,
    BUDDY_PORTAL_FAILED,
} buddy_portal_state_t;

typedef struct {
    buddy_portal_state_t state;
    char message[64];
} buddy_portal_status_t;

/* Trigger an async SRun4K campus portal login (configure CLAWPAL_SRUN_PORTAL_HOST) for the given Wi-Fi slot.
 * Safe to call from network tasks or LVGL callbacks (non-blocking). */
void buddy_srun_portal_trigger(const char *sta_ip, const buddy_wifi_slot_t *slot);

/* Read current portal state and human-readable message (no passwords). */
void buddy_srun_portal_status(buddy_portal_status_t *out);

/* Reset portal status (e.g. when disconnecting or switching to a non-portal Wi-Fi). */
void buddy_srun_portal_reset(void);
