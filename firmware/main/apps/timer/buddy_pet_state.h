#pragma once

#include <stdbool.h>
#include <stdint.h>

typedef enum {
    BUDDY_POMO_FOCUS = 0,
    BUDDY_POMO_SHORT_BREAK = 1,
    BUDDY_POMO_LONG_BREAK = 2,
} buddy_pomo_phase_t;

typedef struct {
    uint32_t total_focus_min;
    uint32_t today_focus_min;
    uint32_t today_pomos;
    uint32_t taps;
    uint32_t level;          /* 1..5 */
    /* Runtime Pomodoro status (shared between Timer and Home crab). */
    bool pomo_mode;
    bool pomo_running;
    uint8_t pomo_phase;      /* buddy_pomo_phase_t */
    uint8_t pomo_round;      /* 1..4 */
    uint32_t pomo_remaining_s;
} buddy_pet_snapshot_t;

void buddy_pet_init(void);
void buddy_pet_record_focus(uint32_t minutes);
void buddy_pet_record_tap(void);
void buddy_pet_set_runtime(bool pomo_mode, bool running, uint8_t phase, uint8_t round, uint32_t remaining_s);
void buddy_pet_get(buddy_pet_snapshot_t *out);
uint32_t buddy_pet_level(uint32_t total_focus_min);
