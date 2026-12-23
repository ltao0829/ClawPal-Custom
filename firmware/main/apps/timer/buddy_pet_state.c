#include "buddy_pet_state.h"
#include "nvs.h"
#include <string.h>
#include <time.h>

#define PET_NVS_NS "clawpet"

static struct {
    bool loaded;
    uint32_t total_focus_min;
    uint32_t today_focus_min;
    uint32_t today_pomos;
    uint32_t today_ymd;
    uint32_t taps;
    uint32_t unsaved_taps;
    bool pomo_mode;
    bool pomo_running;
    uint8_t pomo_phase;
    uint8_t pomo_round;
    uint32_t pomo_remaining_s;
} pet;

static uint32_t current_ymd(void)
{
    time_t now = time(NULL);
    if (now < 1700000000) return 0;
    struct tm local;
    localtime_r(&now, &local);
    return (uint32_t)((local.tm_year + 1900) * 10000 + (local.tm_mon + 1) * 100 + local.tm_mday);
}

static void roll_day_if_needed(void)
{
    uint32_t ymd = current_ymd();
    if (ymd == 0) return;
    if (pet.today_ymd != ymd) {
        pet.today_ymd = ymd;
        pet.today_focus_min = 0;
        pet.today_pomos = 0;
    }
}

static void save_nvs(void)
{
    nvs_handle_t nvs;
    if (nvs_open(PET_NVS_NS, NVS_READWRITE, &nvs) != ESP_OK) return;
    nvs_set_u32(nvs, "total_m", pet.total_focus_min);
    nvs_set_u32(nvs, "today_m", pet.today_focus_min);
    nvs_set_u32(nvs, "today_p", pet.today_pomos);
    nvs_set_u32(nvs, "today_d", pet.today_ymd);
    nvs_set_u32(nvs, "taps", pet.taps);
    nvs_commit(nvs);
    nvs_close(nvs);
    pet.unsaved_taps = 0;
}

void buddy_pet_init(void)
{
    if (pet.loaded) return;
    pet.loaded = true;
    pet.pomo_round = 1;
    nvs_handle_t nvs;
    if (nvs_open(PET_NVS_NS, NVS_READONLY, &nvs) == ESP_OK) {
        nvs_get_u32(nvs, "total_m", &pet.total_focus_min);
        nvs_get_u32(nvs, "today_m", &pet.today_focus_min);
        nvs_get_u32(nvs, "today_p", &pet.today_pomos);
        nvs_get_u32(nvs, "today_d", &pet.today_ymd);
        nvs_get_u32(nvs, "taps", &pet.taps);
        nvs_close(nvs);
    }
    roll_day_if_needed();
}

void buddy_pet_record_focus(uint32_t minutes)
{
    if (!pet.loaded) buddy_pet_init();
    roll_day_if_needed();
    if (minutes == 0) minutes = 1;
    pet.total_focus_min += minutes;
    pet.today_focus_min += minutes;
    pet.today_pomos += 1;
    save_nvs();
}

void buddy_pet_record_tap(void)
{
    if (!pet.loaded) buddy_pet_init();
    pet.taps += 1;
    pet.unsaved_taps += 1;
    if (pet.unsaved_taps >= 5) save_nvs();
}

void buddy_pet_set_runtime(bool pomo_mode, bool running, uint8_t phase, uint8_t round, uint32_t remaining_s)
{
    pet.pomo_mode = pomo_mode;
    pet.pomo_running = running;
    pet.pomo_phase = phase;
    pet.pomo_round = round < 1 ? 1 : (round > 4 ? 4 : round);
    pet.pomo_remaining_s = remaining_s;
}

uint32_t buddy_pet_level(uint32_t total_focus_min)
{
    if (total_focus_min >= 1200) return 5;
    if (total_focus_min >= 450) return 4;
    if (total_focus_min >= 150) return 3;
    if (total_focus_min >= 30) return 2;
    return 1;
}

void buddy_pet_get(buddy_pet_snapshot_t *out)
{
    if (!out) return;
    if (!pet.loaded) buddy_pet_init();
    roll_day_if_needed();
    memset(out, 0, sizeof(*out));
    out->total_focus_min = pet.total_focus_min;
    out->today_focus_min = pet.today_focus_min;
    out->today_pomos = pet.today_pomos;
    out->taps = pet.taps;
    out->level = buddy_pet_level(pet.total_focus_min);
    out->pomo_mode = pet.pomo_mode;
    out->pomo_running = pet.pomo_running;
    out->pomo_phase = pet.pomo_phase;
    out->pomo_round = pet.pomo_round;
    out->pomo_remaining_s = pet.pomo_remaining_s;
}
