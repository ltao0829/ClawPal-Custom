/* Native Antigravity and Gemini pages driven by pc.stats sections over the existing WebSocket.
 * Antigravity aligns with Codex / Claude Code: Tab 0 shows real Account Usage windows from
 * `agy usage --json` (two 270-degree gauges, time-progress marker, countdown, reset timestamp,
 * pace projection, and model-group toggle between Gemini Models and Claude/GPT models), falling
 * back cleanly to Codex-aligned status wording when unavailable. Gemini keeps its Overview / Tasks
 * dual-tab view. */
#include "buddy_app.h"
#include "buddy_ui_kit.h"
#include "buddy_theme.h"
#include "buddy_language_fonts.h"
#include "buddy_ui_motion.h"
#include "buddy_home_logos.h"
#include "board.h"
#include <math.h>
#include <stdio.h>
#include <string.h>
#include <time.h>

#define GAUGE_START 135
#define GAUGE_SWEEP 270

typedef struct {
    buddy_app_t id;
    const lv_img_dsc_t *logo;
    uint32_t accent;
    buddy_text_key_t title, open_on_pc, empty_body;
    bool gemini;
} ext_copy_t;

typedef struct {
    const buddy_external_agent_t *data;
    const ext_copy_t *copy;
    lv_obj_t *page, *logo, *heading, *summary, *status, *age, *mascot;
    lv_obj_t *group_btn, *group_label;
    lv_obj_t *tab_track, *tabs[2], *tab_labels[2];
    lv_obj_t *overview_body, *tasks_body;
    lv_obj_t *overview_empty_title, *overview_empty_body;
    lv_obj_t *tasks_empty_title, *tasks_empty_body;
    lv_obj_t *cards[2], *gauges[2], *time_marks[2], *card_values[2], *card_captions[2];
    lv_obj_t *card_titles[2], *card_primary[2], *card_secondary[2], *card_tertiary[2];
    lv_obj_t *task_rows[3], *task_dots[3], *task_titles[3], *task_details[3], *task_states[3];
    int card_top, card_step, card_single_top, gauge_size;
    uint8_t group_index;
    bool working[3], chip_on_details, chip_below, tasks_selected, tab_initialized, tab_manual;
} ext_view_t;

static struct {
    lv_obj_t *screen;
    ext_view_t antigravity, gemini;
} ext;

static const ext_copy_t antigravity_copy = {
    BUDDY_APP_ANTIGRAVITY, &buddy_logo_antigravity, 0x5CA9FF,
    BT_ANTIGRAVITY, BT_OPEN_ANTIGRAVITY_ON_YOUR_PC, BT_ANTIGRAVITY_EMPTY_BODY, false,
};

static const ext_copy_t gemini_copy = {
    BUDDY_APP_GEMINI, &buddy_logo_gemini, 0x8AB4F8,
    BT_GEMINI, BT_OPEN_GEMINI_ON_YOUR_PC, BT_GEMINI_EMPTY_BODY, true,
};

static bool usage_window_available(const buddy_codex_window_t *window)
{
    return window->available && isfinite(window->remaining_percent) &&
        window->remaining_percent >= 0 && window->remaining_percent <= 100;
}

static bool ext_usage_has_windows(const buddy_external_agent_t *data)
{
    if (!buddy_ui_env()->have_stats || !data->present || !data->usage.present ||
        !data->usage.available || !data->usage.group_count) return false;
    for (unsigned g = 0; g < data->usage.group_count && g < BUDDY_EXT_USAGE_GROUPS; ++g) {
        if (usage_window_available(&data->usage.groups[g].primary) ||
            usage_window_available(&data->usage.groups[g].secondary)) return true;
    }
    return false;
}

static bool ext_usage_stale(const buddy_external_agent_t *data)
{
    return ext_usage_has_windows(data) && (data->usage.stale || !buddy_ui_pc_fresh());
}

static const buddy_ext_usage_group_t *ext_active_group(ext_view_t *view)
{
    const buddy_ext_usage_t *u = &view->data->usage;
    if (!u->group_count) return NULL;
    unsigned idx = view->group_index % u->group_count;
    return &u->groups[idx];
}

static void age_text(char *buffer, size_t size, uint32_t source_age)
{
    uint64_t age = (uint64_t)source_age + lv_tick_elaps(buddy_ui_env()->last_stats_tick) / 1000U;
    if (age < 60) snprintf(buffer, size, BT(BT_LU_S_AGO), (unsigned long)age);
    else if (age < 3600) snprintf(buffer, size, BT(BT_LU_MIN_AGO), (unsigned long)(age / 60U));
    else if (age < 86400) snprintf(buffer, size, BT(BT_LU_H_AGO), (unsigned long)(age / 3600U));
    else snprintf(buffer, size, BT(BT_LU_D_AGO), (unsigned long)(age / 86400U));
}

static void usage_window_name(char *buffer, size_t size, uint32_t minutes)
{
    if (minutes == 10080U) snprintf(buffer, size, "%s", BT(BT_WEEKLY_LIMIT));
    else if (minutes == 1440U) snprintf(buffer, size, "%s", BT(BT_DAILY_LIMIT));
    else if (minutes && minutes % 1440U == 0)
        snprintf(buffer, size, BT(BT_LU_DAY_LIMIT), (unsigned long)(minutes / 1440U));
    else if (minutes && minutes % 60U == 0)
        snprintf(buffer, size, BT(BT_LU_HOUR_LIMIT), (unsigned long)(minutes / 60U));
    else if (minutes) snprintf(buffer, size, BT(BT_LU_MINUTE_LIMIT), (unsigned long)minutes);
    else snprintf(buffer, size, "%s", BT(BT_USAGE_LIMIT));
}

static void duration_text(char *buffer, size_t size, int64_t seconds)
{
    uint64_t minutes = seconds > 0 ? ((uint64_t)seconds + 59U) / 60U : 0;
    if (minutes >= 1440U) snprintf(buffer, size, BT(BT_LU_D_LU_H), (unsigned long)(minutes / 1440U), (unsigned long)(minutes / 60U % 24U));
    else if (minutes >= 60U) snprintf(buffer, size, BT(BT_LU_H_LU_MIN), (unsigned long)(minutes / 60U), (unsigned long)(minutes % 60U));
    else snprintf(buffer, size, BT(BT_LU_MIN), (unsigned long)(minutes ? minutes : 1U));
}

static void reset_stamp(char *buffer, size_t size, uint32_t resets_at)
{
    time_t timestamp = resets_at;
    struct tm local;
    localtime_r(&timestamp, &local);
    char date[96], hour[40];
    buddy_date(date, sizeof(date), &local, true);
    kit_hour_text(hour, sizeof(hour), &local);
    snprintf(buffer, size, "%s %s", date, hour);
}

static bool usage_pace(const buddy_codex_window_t *window, int64_t now, int64_t *runs_out)
{
    *runs_out = 0;
    if (!now || !window->resets_at || !window->window_minutes || (int64_t)window->resets_at <= now) return false;
    int64_t length = (int64_t)window->window_minutes * 60, left = (int64_t)window->resets_at - now;
    if (left > length || length - left < length / 10) return false;
    double used = 100.0 - window->remaining_percent;
    if (used <= 0) return true;
    double lasts = window->remaining_percent / (used / (double)(length - left));
    if ((double)now + lasts < (double)window->resets_at) *runs_out = now + (int64_t)lasts;
    return true;
}

static void place_time_mark(ext_view_t *view, unsigned i, const buddy_codex_window_t *window, int64_t now)
{
    int64_t length = (int64_t)window->window_minutes * 60, left = (int64_t)window->resets_at - now;
    bool known = now && window->resets_at && length > 0 && left > 0 && left <= length;
    kit_visible(view->time_marks[i], known);
    if (!known) return;
    int size = view->gauge_size, radius = size / 2 - size / 20;
    int16_t angle = (int16_t)(GAUGE_START + GAUGE_SWEEP * left / length);
    lv_obj_set_pos(view->time_marks[i], size / 2 + radius * lv_trigo_cos(angle) / LV_TRIGO_SIN_MAX - 6,
                   size / 2 + radius * lv_trigo_sin(angle) / LV_TRIGO_SIN_MAX - 6);
}

static void format_group_chip(char *buffer, size_t size, const buddy_ext_usage_group_t *group, unsigned idx, unsigned count)
{
    const char *label = "Pool";
    if (strstr(group->name, "Gemini") || strstr(group->name, "gemini")) label = "Gemini";
    else if (strstr(group->name, "Claude") || strstr(group->name, "GPT")) label = "Claude/GPT";
    else if (group->name[0]) label = group->name;
    snprintf(buffer, size, "%.11s %u/%u", label, idx + 1U, count);
}

static bool ext_stale(const buddy_external_agent_t *data)
{
    return data->present && data->available && (data->stale || !buddy_ui_pc_fresh() || strcmp(data->status, "closed") == 0);
}

static bool ext_desktop_only(const buddy_external_agent_t *data, const ext_copy_t *copy)
{
    return copy->gemini && data->present && strcmp(data->status, "desktop") == 0 && !data->total_count;
}

static const char *ext_usage_status_text(const buddy_external_agent_t *data)
{
    if (ext_usage_has_windows(data)) return ext_usage_stale(data) ? BT(BT_CACHED_LIMITS) : BT(BT_ACCOUNT_LIMITS);
    if (!buddy_ui_pc_fresh()) return BT(BT_WAITING_FOR_PC);
    const char *s = data->usage.status;
    if (strcmp(s, "sign_in") == 0) return BT(BT_SIGN_IN_ON_YOUR_PC);
    if (strcmp(s, "cli_missing") == 0) return BT(BT_LIMITS_UNAVAILABLE);
    if (strcmp(s, "no_limits") == 0) return BT(BT_NO_LIMITS_REPORTED);
    if (strcmp(s, "error") == 0 || strcmp(s, "unavailable") == 0) return BT(BT_LIMITS_UNAVAILABLE);
    return BT(BT_WAITING_FOR_LIMITS);
}

static const char *ext_status_text(const buddy_external_agent_t *data, const ext_copy_t *copy)
{
    if (!buddy_ui_pc_fresh()) return BT(BT_WAITING_FOR_PC);
    if (!data->present) return BT(copy->open_on_pc);
    if (copy->gemini && strcmp(data->status, "desktop") == 0) return BT(BT_GEMINI_DESKTOP_ACTIVE);
    if (ext_stale(data)) return BT(BT_CACHED_ACTIVITY);
    if (data->running && data->working_count > 0) return BT(BT_RUNNING);
    if (data->running) return BT(BT_READY);
    return BT(BT_NOT_RUNNING);
}

static uint32_t ext_waiting_count(const buddy_external_agent_t *data)
{
    uint32_t waiting = 0;
    uint32_t count = data->item_count > 3 ? 3 : data->item_count;
    for (uint32_t i = 0; i < count; ++i)
        if (strcmp(data->items[i].state, "waiting") == 0) ++waiting;
    return waiting;
}

static lv_obj_t *ext_gauge(lv_obj_t *parent)
{
    lv_obj_t *arc = lv_arc_create(parent);
    lv_obj_remove_style_all(arc);
    lv_arc_set_bg_angles(arc, GAUGE_START, (GAUGE_START + GAUGE_SWEEP) % 360);
    lv_arc_set_range(arc, 0, 1000);
    lv_obj_set_style_arc_color(arc, kit_color(BUDDY_COLOR_RULE), LV_PART_MAIN);
    lv_obj_set_style_arc_rounded(arc, !buddy_theme.square, LV_PART_MAIN);
    lv_obj_set_style_arc_rounded(arc, !buddy_theme.square, LV_PART_INDICATOR);
    lv_obj_clear_flag(arc, LV_OBJ_FLAG_CLICKABLE);
    return arc;
}

static void ext_card_layout(ext_view_t *view, unsigned i, int width, int height, int gauge,
                            const lv_font_t *value_font, const lv_font_t *title_font,
                            const lv_font_t *primary_font, const lv_font_t *small_font)
{
    lv_obj_set_size(view->cards[i], width, height);
    int pad = (height - gauge) / 2, arc = gauge / buddy_theme.gauge_div;
    lv_obj_set_pos(view->gauges[i], pad, pad);
    lv_obj_set_size(view->gauges[i], gauge, gauge);
    lv_obj_set_style_arc_width(view->gauges[i], arc, LV_PART_MAIN);
    lv_obj_set_style_arc_width(view->gauges[i], arc, LV_PART_INDICATOR);
    lv_obj_set_style_text_font(view->card_values[i], value_font, 0);
    lv_obj_set_style_text_font(view->card_captions[i], &buddy_language_font_14, 0);
    bool caption = gauge >= 100;
    kit_visible(view->card_captions[i], caption);
    lv_obj_align(view->card_values[i], LV_ALIGN_CENTER, 0, caption ? -lv_font_get_line_height(&buddy_language_font_14) / 2 : 0);
    lv_obj_align(view->card_captions[i], LV_ALIGN_CENTER, 0, lv_font_get_line_height(value_font) / 2);
    view->gauge_size = gauge;
    lv_obj_t *lines[] = { view->card_titles[i], view->card_primary[i], view->card_secondary[i], view->card_tertiary[i] };
    const lv_font_t *fonts[] = { title_font, primary_font, small_font, small_font };
    int text_x = pad + gauge + 18, total = -4;
    for (unsigned k = 0; k < 4; ++k) total += lv_font_get_line_height(fonts[k]) + 4;
    int y = (height - total) / 2;
    for (unsigned k = 0; k < 4; ++k) {
        int line = lv_font_get_line_height(fonts[k]);
        lv_obj_set_pos(lines[k], text_x, y);
        lv_obj_set_size(lines[k], width - text_x - 14, line);
        lv_obj_set_style_text_font(lines[k], fonts[k], 0);
        y += line + 4;
    }
}

static void ext_task_layout(ext_view_t *view, int width, int height, int step,
                            const lv_font_t *title_font, const lv_font_t *detail_font, bool chip_on_details)
{
    int title_h = lv_font_get_line_height(title_font), detail_h = lv_font_get_line_height(detail_font);
    int chip_h = lv_font_get_line_height(&buddy_language_font_14) + 6, y = (height - title_h - 4 - detail_h) / 2;
    view->chip_on_details = chip_on_details;
    for (unsigned i = 0; i < 3; ++i) {
        lv_obj_set_pos(view->task_rows[i], 0, (int)i * step);
        lv_obj_set_size(view->task_rows[i], width, height);
        lv_obj_set_pos(view->task_dots[i], 16, y + (title_h - 10) / 2);
        lv_obj_set_pos(view->task_titles[i], 36, y);
        lv_obj_set_size(view->task_titles[i], width - 52 - (chip_on_details ? 0 : 150), title_h);
        lv_obj_set_style_text_font(view->task_titles[i], title_font, 0);
        lv_obj_set_pos(view->task_details[i], 36, y + title_h + 4);
        lv_obj_set_size(view->task_details[i], width - 52 - (chip_on_details ? 130 : 0), detail_h);
        lv_obj_set_style_text_font(view->task_details[i], detail_font, 0);
        int chip_line = chip_on_details ? y + title_h + 4 : y, chip_line_h = chip_on_details ? detail_h : title_h;
        lv_obj_align(view->task_states[i], LV_ALIGN_TOP_RIGHT, -14, chip_line + (chip_line_h - chip_h) / 2);
    }
}

/* Antigravity Tab 0: Codex-aligned Account Usage view backed by `agy usage --json`. */
static void refresh_ext_usage(ext_view_t *view)
{
    const buddy_external_agent_t *data = view->data;
    const ext_copy_t *copy = view->copy;
    bool fresh = buddy_ui_pc_fresh();
    bool available = ext_usage_has_windows(data);
    bool stale = ext_usage_stale(data);
    const buddy_ext_usage_group_t *group = available ? ext_active_group(view) : NULL;
    char buffer[160], when[96];

    const buddy_codex_window_t *windows[2];
    unsigned count = 0;
    if (group && usage_window_available(&group->primary)) windows[count++] = &group->primary;
    if (group && usage_window_available(&group->secondary)) windows[count++] = &group->secondary;

    int64_t now = kit_wall_clock();
    for (unsigned i = 0; i < 2; ++i) {
        kit_visible(view->cards[i], i < count);
        if (i >= count) { kit_visible(view->time_marks[i], false); continue; }
        const buddy_codex_window_t *window = windows[i];
        lv_obj_set_y(view->cards[i], count == 1 ? view->card_single_top : view->card_top + (int)i * view->card_step);
        usage_window_name(buffer, sizeof(buffer), window->window_minutes);
        kit_set_label(view->card_titles[i], buffer);
        snprintf(buffer, sizeof(buffer), window->remaining_percent < 10.f ? "%.1f%%" : "%.0f%%", window->remaining_percent);
        kit_set_label(view->card_values[i], buffer);
        kit_set_label(view->card_captions[i], BT(BT_GAUGE_LEFT));
        uint32_t level = stale ? BUDDY_COLOR_MUTED : window->remaining_percent < 20.f ? BUDDY_COLOR_WARNING : copy->accent;
        lv_obj_set_style_text_color(view->card_values[i], kit_color(stale ? BUDDY_COLOR_MUTED : BUDDY_COLOR_TEXT), 0);
        lv_obj_set_style_arc_color(view->gauges[i], kit_color(level), LV_PART_INDICATOR);
        lv_arc_set_value(view->gauges[i], (int16_t)lroundf(window->remaining_percent * 10.f));
        place_time_mark(view, i, window, now);
        if (window->resets_at && now && (int64_t)window->resets_at > now) {
            duration_text(when, sizeof(when), (int64_t)window->resets_at - now);
            snprintf(buffer, sizeof(buffer), BT(BT_RESETS_IN_S), when);
            kit_set_label(view->card_primary[i], buffer);
            reset_stamp(buffer, sizeof(buffer), window->resets_at);
            kit_set_label(view->card_secondary[i], buffer);
        } else {
            if (window->resets_at) {
                reset_stamp(when, sizeof(when), window->resets_at);
                snprintf(buffer, sizeof(buffer), BT(BT_RESETS_VALUE), when);
            } else if (window->reset_text[0]) snprintf(buffer, sizeof(buffer), BT(BT_RESETS_VALUE), window->reset_text);
            else snprintf(buffer, sizeof(buffer), "%s", BT(BT_RESET_TIME_UNAVAILABLE));
            kit_set_label(view->card_primary[i], buffer);
            kit_set_label(view->card_secondary[i], "");
        }
        lv_obj_set_style_text_color(view->card_secondary[i], kit_color(BUDDY_COLOR_MUTED), 0);
        int64_t runs_out;
        bool pace = !stale && usage_pace(window, now, &runs_out);
        if (window->remaining_percent <= 0.f) {
            kit_set_label(view->card_tertiary[i], BT(BT_LIMIT_REACHED));
            lv_obj_set_style_text_color(view->card_tertiary[i], kit_color(BUDDY_COLOR_WARNING), 0);
        } else if (pace && runs_out) {
            time_t timestamp = (time_t)runs_out;
            struct tm local;
            localtime_r(&timestamp, &local);
            kit_hour_text(when, sizeof(when), &local);
            snprintf(buffer, sizeof(buffer), BT(BT_RUNS_OUT_AROUND_S), when);
            kit_set_label(view->card_tertiary[i], buffer);
            lv_obj_set_style_text_color(view->card_tertiary[i], kit_color(BUDDY_COLOR_WARNING), 0);
        } else {
            kit_set_label(view->card_tertiary[i], pace ? BT(BT_LASTS_UNTIL_RESET) : "");
            lv_obj_set_style_text_color(view->card_tertiary[i], kit_color(copy->accent), 0);
        }
    }

    kit_visible(view->overview_empty_title, !available);
    kit_visible(view->overview_empty_body, !available);
    if (!available) {
        kit_set_label(view->overview_empty_title, ext_usage_status_text(data));
        const char *s = data->usage.status;
        const char *body = BT(BT_ANTIGRAVITY_READING_LIMITS);
        if (!fresh) body = BT(BT_KEEP_CLAWPAL_RUNNING_IN_YOUR_PC_S_TRAY_LIMITS);
        else if (strcmp(s, "sign_in") == 0) body = BT(BT_ANTIGRAVITY_SIGN_IN_CLI);
        else if (strcmp(s, "cli_missing") == 0) body = BT(BT_ANTIGRAVITY_CLI_MISSING);
        else if (strcmp(s, "no_limits") == 0) body = BT(BT_YOUR_ACCOUNT_DID_NOT_REPORT_A_USAGE_WINDOW_BUDDY);
        else if (strcmp(s, "error") == 0 || strcmp(s, "unavailable") == 0)
            body = BT(BT_THE_PC_COULD_NOT_REFRESH_YOUR_ACCOUNT_LIMITS_BUDDY);
        kit_set_label(view->overview_empty_body, body);
    }

    bool show_group = available && data->usage.group_count > 1 && !view->tasks_selected;
    kit_visible(view->group_btn, show_group);
    if (show_group && group) {
        unsigned idx = view->group_index % data->usage.group_count;
        format_group_chip(buffer, sizeof(buffer), group, idx, data->usage.group_count);
        kit_set_label(view->group_label, buffer);
    }

    if (view->tasks_selected) return;
    kit_set_label(view->summary, group && group->name[0] ? group->name : BT(BT_ACCOUNT_USAGE));
    kit_set_label(view->status, ext_usage_status_text(data));
    lv_obj_set_style_text_color(view->status, kit_color(stale || !available ? BUDDY_COLOR_WARNING : copy->accent), 0);
    if (available) {
        uint64_t age = (uint64_t)data->usage.age_s + lv_tick_elaps(buddy_ui_env()->last_stats_tick) / 1000U;
        const char *label = stale ? BT(BT_CACHED_UPDATED) : BT(BT_UPDATED);
        if (age < 60) snprintf(buffer, sizeof(buffer), BT(BT_S_LU_S_AGO), label, (unsigned long)age);
        else if (age < 3600) snprintf(buffer, sizeof(buffer), BT(BT_S_LU_MIN_AGO), label, (unsigned long)(age / 60U));
        else if (age < 86400) snprintf(buffer, sizeof(buffer), BT(BT_S_LU_H_AGO), label, (unsigned long)(age / 3600U));
        else snprintf(buffer, sizeof(buffer), BT(BT_S_LU_D_AGO), label, (unsigned long)(age / 86400U));
        kit_set_label(view->age, buffer);
    } else {
        kit_set_label(view->age, BT(BT_NO_ACCOUNT_LIMITS_AVAILABLE));
    }
}

/* Gemini Tab 0: Local session overview gauges. */
static void refresh_ext_overview(ext_view_t *view)
{
    const buddy_external_agent_t *data = view->data;
    const ext_copy_t *copy = view->copy;
    bool fresh = buddy_ui_pc_fresh();
    bool desktop_only = ext_desktop_only(data, copy);
    bool has_overview = fresh && data->present && (data->available || desktop_only);
    bool stale = ext_stale(data);
    uint32_t waiting = ext_waiting_count(data);
    char buffer[160], age[40];

    kit_visible(view->group_btn, false);
    for (unsigned i = 0; i < 2; ++i) {
        kit_visible(view->time_marks[i], false);
        kit_visible(view->cards[i], has_overview);
        if (has_overview) lv_obj_set_y(view->cards[i], view->card_top + (int)i * view->card_step);
    }
    kit_visible(view->overview_empty_title, !has_overview);
    kit_visible(view->overview_empty_body, !has_overview);

    if (!has_overview) {
        const char *title = ext_status_text(data, copy);
        const char *body = !fresh ? BT(BT_KEEP_CLAWPAL_RUNNING_IN_YOUR_PC_S_TRAY_RECORDED) : BT(copy->empty_body);
        kit_set_label(view->overview_empty_title, title);
        kit_set_label(view->overview_empty_body, body);
        return;
    }

    uint32_t denom = data->total_count > 0 ? data->total_count : 1U;
    int16_t active_arc = 0;
    if (data->working_count > 0) {
        uint32_t pct = (data->working_count * 1000U) / denom;
        if (pct < 120U) pct = 120U;
        if (pct > 1000U) pct = 1000U;
        active_arc = (int16_t)pct;
    } else if (waiting > 0) active_arc = 150;
    else if (desktop_only) active_arc = 500;
    uint32_t active_tone = stale ? BUDDY_COLOR_MUTED :
        (data->working_count > 0 || desktop_only) ? copy->accent :
        waiting > 0 ? BUDDY_COLOR_WARNING : BUDDY_COLOR_MUTED;
    snprintf(buffer, sizeof(buffer), "%lu", (unsigned long)data->working_count);
    kit_set_label(view->card_values[0], buffer);
    kit_set_label(view->card_captions[0], BT(BT_GAUGE_WORKING));
    lv_obj_set_style_text_color(view->card_values[0], kit_color(stale ? BUDDY_COLOR_MUTED : BUDDY_COLOR_TEXT), 0);
    lv_obj_set_style_arc_color(view->gauges[0], kit_color(active_tone), LV_PART_INDICATOR);
    lv_arc_set_value(view->gauges[0], active_arc);

    kit_set_label(view->card_titles[0], BT(BT_ACTIVE_SESSIONS));
    if (desktop_only) snprintf(buffer, sizeof(buffer), "%s", BT(BT_GEMINI_DESKTOP_ACTIVE));
    else snprintf(buffer, sizeof(buffer), BT(BT_LU_WORKING_LU_TOTAL), (unsigned long)data->working_count, (unsigned long)data->total_count);
    kit_set_label(view->card_primary[0], buffer);
    if (waiting > 0) {
        snprintf(buffer, sizeof(buffer), BT(BT_WAITING_FOR_YOU_COUNT), (unsigned long)waiting);
        kit_set_label(view->card_secondary[0], buffer);
        lv_obj_set_style_text_color(view->card_secondary[0], kit_color(stale ? BUDDY_COLOR_MUTED : BUDDY_COLOR_WARNING), 0);
    } else {
        kit_set_label(view->card_secondary[0], BT(BT_NO_TASKS_WAITING));
        lv_obj_set_style_text_color(view->card_secondary[0], kit_color(BUDDY_COLOR_MUTED), 0);
    }
    kit_set_label(view->card_tertiary[0], stale ? BT(BT_LOCAL_METADATA_CACHED) : BT(BT_LOCAL_METADATA_LIVE));
    lv_obj_set_style_text_color(view->card_tertiary[0], kit_color(stale ? BUDDY_COLOR_WARNING : copy->accent), 0);

    int16_t fresh_arc = stale ? 250 : data->running ? 1000 : 600;
    uint32_t fresh_tone = stale ? BUDDY_COLOR_MUTED : data->running ? copy->accent : BUDDY_COLOR_MUTED;
    snprintf(buffer, sizeof(buffer), "%lu", (unsigned long)data->total_count);
    kit_set_label(view->card_values[1], buffer);
    kit_set_label(view->card_captions[1], BT(BT_GAUGE_RECORDED));
    lv_obj_set_style_text_color(view->card_values[1], kit_color(stale ? BUDDY_COLOR_MUTED : BUDDY_COLOR_TEXT), 0);
    lv_obj_set_style_arc_color(view->gauges[1], kit_color(fresh_tone), LV_PART_INDICATOR);
    lv_arc_set_value(view->gauges[1], fresh_arc);

    kit_set_label(view->card_titles[1], BT(BT_LATEST_ACTIVITY));
    if (data->item_count > 0) {
        const buddy_codex_task_t *top = &data->items[0];
        kit_set_label(view->card_primary[1], top->title[0] ? top->title : BT(BT_UNTITLED_TASK));
        if (strcmp(top->state, "unknown") == 0 && top->age_s >= 31536000U) snprintf(age, sizeof(age), "%s", BT(BT_ACTIVITY_TIME_UNKNOWN));
        else age_text(age, sizeof(age), top->age_s);
        snprintf(buffer, sizeof(buffer), "%s \xC2\xB7 %s", top->project[0] ? top->project : BT(BT_NO_PROJECT_RECORDED), age);
        kit_set_label(view->card_secondary[1], buffer);
        lv_obj_set_style_text_color(view->card_secondary[1], kit_color(BUDDY_COLOR_MUTED), 0);

        bool recent_working = strcmp(top->state, "working") == 0 &&
            (uint64_t)top->age_s + lv_tick_elaps(buddy_ui_env()->last_stats_tick) / 1000U <= 180U;
        bool attention = strcmp(top->state, "waiting") == 0 || strcmp(top->state, "interrupted") == 0;
        const char *state = recent_working ? (stale ? BT(BT_WAS_WORKING) : BT(BT_RECENTLY_WORKING)) :
            strcmp(top->state, "waiting") == 0 ? BT(BT_WAITING_FOR_YOU) :
            strcmp(top->state, "completed") == 0 ? BT(BT_COMPLETED) :
            strcmp(top->state, "interrupted") == 0 ? BT(BT_INTERRUPTED) :
            strcmp(top->state, "recent") == 0 ? BT(BT_RECENT) : BT(BT_UNKNOWN);
        uint32_t tone = recent_working && !stale ? copy->accent : attention && !stale ? BUDDY_COLOR_WARNING : BUDDY_COLOR_MUTED;
        kit_set_label(view->card_tertiary[1], state);
        lv_obj_set_style_text_color(view->card_tertiary[1], kit_color(tone), 0);
    } else if (desktop_only) {
        kit_set_label(view->card_primary[1], BT(BT_GEMINI_DESKTOP_ACTIVE));
        kit_set_label(view->card_secondary[1], "");
        kit_set_label(view->card_tertiary[1], BT(BT_NO_RECENT_TASKS_RECORDED));
        lv_obj_set_style_text_color(view->card_tertiary[1], kit_color(BUDDY_COLOR_MUTED), 0);
    } else {
        kit_set_label(view->card_primary[1], BT(BT_NO_RECENT_TASKS_RECORDED));
        kit_set_label(view->card_secondary[1], "");
        kit_set_label(view->card_tertiary[1], "");
        lv_obj_set_style_text_color(view->card_tertiary[1], kit_color(BUDDY_COLOR_MUTED), 0);
    }
}

static void refresh_ext_tasks(ext_view_t *view)
{
    const buddy_external_agent_t *data = view->data;
    const ext_copy_t *copy = view->copy;
    bool fresh = buddy_ui_pc_fresh();
    bool available = fresh && data->present && data->available && data->item_count > 0;
    bool stale = ext_stale(data);
    unsigned count = data->present && data->available ? data->item_count : 0;
    if (count > 3) count = 3;
    char buffer[160], age[40];

    for (unsigned i = 0; i < 3; ++i) {
        view->working[i] = false;
        kit_visible(view->task_rows[i], i < count);
        if (i >= count) continue;
        const buddy_codex_task_t *task = &data->items[i];
        kit_set_label(view->task_titles[i], task->title[0] ? task->title : BT(BT_UNTITLED_TASK));
        bool recent_working = strcmp(task->state, "working") == 0 &&
            (uint64_t)task->age_s + lv_tick_elaps(buddy_ui_env()->last_stats_tick) / 1000U <= 180U;
        bool attention = strcmp(task->state, "waiting") == 0 || strcmp(task->state, "interrupted") == 0;
        const char *state = recent_working ? (stale ? BT(BT_WAS_WORKING) : BT(BT_RECENTLY_WORKING)) :
            strcmp(task->state, "waiting") == 0 ? BT(BT_WAITING_FOR_YOU) :
            strcmp(task->state, "completed") == 0 ? BT(BT_COMPLETED) :
            strcmp(task->state, "interrupted") == 0 ? BT(BT_INTERRUPTED) :
            strcmp(task->state, "recent") == 0 ? BT(BT_RECENT) : BT(BT_UNKNOWN);
        uint32_t tone = recent_working && !stale ? copy->accent : attention && !stale ? BUDDY_COLOR_WARNING : BUDDY_COLOR_MUTED;
        view->working[i] = recent_working && !stale;
        kit_set_label(view->task_states[i], state);
        lv_coord_t chip = lv_txt_get_width(state, (uint32_t)strlen(state), &buddy_language_font_14, 0, LV_TEXT_FLAG_NONE) + 20;
        lv_obj_t *beside = view->chip_on_details ? view->task_details[i] : view->task_titles[i];
        if (!view->chip_below) lv_obj_set_width(beside, lv_obj_get_width(view->task_rows[i]) - 36 - 14 - chip - 12);
        lv_obj_set_style_text_color(view->task_states[i], kit_color(tone), 0);
        lv_obj_set_style_bg_color(view->task_states[i], lv_color_mix(kit_color(tone), kit_color(BUDDY_COLOR_SURFACE), 44), 0);
        lv_obj_set_style_bg_color(view->task_dots[i], kit_color(tone), 0);
        if (!view->working[i]) lv_obj_set_style_bg_opa(view->task_dots[i], LV_OPA_COVER, 0);
        if (strcmp(task->state, "unknown") == 0 && task->age_s >= 31536000U) snprintf(age, sizeof(age), "%s", BT(BT_ACTIVITY_TIME_UNKNOWN));
        else age_text(age, sizeof(age), task->age_s);
        snprintf(buffer, sizeof(buffer), "%s \xC2\xB7 %s", task->project[0] ? task->project : BT(BT_NO_PROJECT_RECORDED), age);
        kit_set_label(view->task_details[i], buffer);
    }

    kit_visible(view->tasks_empty_title, !count);
    kit_visible(view->tasks_empty_body, !count);
    if (!count) {
        const char *title = available ? BT(BT_NO_RECENT_TASKS_RECORDED) : BT(BT_WAITING_FOR_TASK_ACTIVITY);
        const char *body = BT(copy->empty_body);
        if (!fresh) {
            title = BT(BT_WAITING_FOR_YOUR_PC);
            body = BT(BT_KEEP_CLAWPAL_RUNNING_IN_YOUR_PC_S_TRAY_RECORDED);
        } else if (copy->gemini && data->present && strcmp(data->status, "desktop") == 0) {
            title = BT(BT_GEMINI_DESKTOP_ACTIVE);
            body = BT(copy->empty_body);
        } else if (!data->present || !data->running) {
            title = BT(copy->open_on_pc);
            body = BT(copy->empty_body);
        }
        kit_set_label(view->tasks_empty_title, title);
        kit_set_label(view->tasks_empty_body, body);
    }
}

static void refresh_ext(ext_view_t *view)
{
    if (!view->page) return;
    const buddy_external_agent_t *data = view->data;
    const ext_copy_t *copy = view->copy;
    bool fresh = buddy_ui_pc_fresh();
    bool stale = ext_stale(data);

    if (!view->tab_initialized && !view->tab_manual && fresh && data->present && data->available) {
        view->tasks_selected = !ext_usage_has_windows(data) && data->item_count > 0 && data->working_count > 0 && !stale;
        view->tab_initialized = true;
    }

    char buffer[160], age[40];
    if (copy->gemini || view->tasks_selected) {
        if (!fresh) snprintf(buffer, sizeof(buffer), "%s", BT(BT_WAITING_FOR_PC));
        else if (!data->present) snprintf(buffer, sizeof(buffer), "%s", BT(BT_RECORDED_ACTIVITY));
        else if (ext_desktop_only(data, copy)) snprintf(buffer, sizeof(buffer), "%s", BT(BT_GEMINI_DESKTOP_ACTIVE));
        else if (stale) snprintf(buffer, sizeof(buffer), BT(BT_CACHED_LU_RECORDED_TASKS), (unsigned long)data->total_count);
        else snprintf(buffer, sizeof(buffer), BT(BT_LU_RECENTLY_WORKING_LU_RECORDED),
                      (unsigned long)data->working_count, (unsigned long)data->total_count);
        kit_set_label(view->summary, buffer);

        kit_set_label(view->status, ext_status_text(data, copy));
        lv_obj_set_style_text_color(view->status, kit_color(!fresh || stale || !data->running ? BUDDY_COLOR_WARNING : copy->accent), 0);

        if (data->present && data->available) {
            age_text(age, sizeof(age), data->age_s);
            snprintf(buffer, sizeof(buffer), BT(BT_S_S_RECENT_LOCAL_RECORDS_ONLY), stale ? BT(BT_CACHED_SNAPSHOT) : BT(BT_SNAPSHOT), age);
        } else if (copy->gemini && data->present && strcmp(data->status, "desktop") == 0) {
            snprintf(buffer, sizeof(buffer), "%s", BT(BT_GEMINI_DESKTOP_ACTIVE));
        } else {
            snprintf(buffer, sizeof(buffer), "%s", BT(BT_NO_LOCAL_TASK_SNAPSHOT_AVAILABLE));
        }
        kit_set_label(view->age, buffer);
    }

    if (copy->gemini) refresh_ext_overview(view);
    else refresh_ext_usage(view);
    refresh_ext_tasks(view);
    kit_visible(view->overview_body, !view->tasks_selected);
    kit_visible(view->tasks_body, view->tasks_selected);
    for (unsigned i = 0; i < 2; ++i) {
        bool selected = (i == 1) == view->tasks_selected;
        lv_obj_set_style_bg_opa(view->tabs[i], selected ? LV_OPA_COVER : LV_OPA_TRANSP, 0);
        lv_obj_set_style_text_color(view->tab_labels[i], kit_color(selected ? (buddy_theme.cased ? BUDDY_COLOR_FRAME_INK : copy->accent) : BUDDY_COLOR_MUTED), 0);
    }
    buddy_ui_refresh_status();
}

static void ext_tab_clicked(lv_event_t *event)
{
    ext_view_t *view = lv_event_get_user_data(event);
    bool tasks = (uintptr_t)lv_obj_get_user_data(lv_event_get_current_target(event)) == 1;
    view->tab_manual = true;
    view->tab_initialized = true;
    if (tasks == view->tasks_selected) return;
    view->tasks_selected = tasks;
    refresh_ext(view);
    buddy_ui_refresh_footer();
    buddy_ui_motion_enter(tasks ? view->tasks_body : view->overview_body, 6, 180, 0);
}

static void ext_group_clicked(lv_event_t *event)
{
    ext_view_t *view = lv_event_get_user_data(event);
    if (view->data->usage.group_count <= 1) return;
    view->group_index = (uint8_t)((view->group_index + 1U) % view->data->usage.group_count);
    refresh_ext(view);
    buddy_ui_motion_enter(view->overview_body, 6, 160, 0);
}

static void create_ext_page(ext_view_t *view, const buddy_external_agent_t *data, const ext_copy_t *copy)
{
    view->data = data;
    view->copy = copy;
    view->page = kit_box(ext.screen, 0, 0, 800, 440);
    view->logo = lv_img_create(view->page);
    lv_img_set_src(view->logo, copy->logo);
    lv_img_set_zoom(view->logo, 192);
    lv_obj_set_pos(view->logo, 21, 14);
    lv_obj_clear_flag(view->logo, LV_OBJ_FLAG_CLICKABLE);
    view->heading = kit_text(view->page, BT(copy->title), 84, 18, 420, &buddy_language_font_24, BUDDY_COLOR_TEXT);
    view->summary = kit_text(view->page, copy->gemini ? BT(BT_RECORDED_ACTIVITY) : BT(BT_ACCOUNT_USAGE), 84, 52, 420, &buddy_language_font_16, BUDDY_COLOR_MUTED);

    /* Segmented switch: Antigravity uses Usage / Tasks (matching Codex); Gemini uses Overview / Tasks. */
    view->tab_track = kit_surface_card(view->page, LV_RADIUS_CIRCLE);
    lv_obj_set_pos(view->tab_track, 532, 20);
    lv_obj_set_size(view->tab_track, 240, 46);
    for (unsigned i = 0; i < 2; ++i) {
        view->tabs[i] = kit_box(view->tab_track, 4 + (int)i * 116, 4, 116, 38);
        lv_obj_add_flag(view->tabs[i], LV_OBJ_FLAG_CLICKABLE);
        lv_obj_set_style_radius(view->tabs[i], buddy_theme_round(LV_RADIUS_CIRCLE), 0);
        lv_obj_set_style_bg_color(view->tabs[i], kit_color(buddy_theme.cased ? copy->accent : BUDDY_COLOR_RULE), 0);
        lv_obj_set_style_bg_color(view->tabs[i], kit_color(BUDDY_COLOR_PRESSED), LV_STATE_PRESSED);
        lv_obj_set_style_bg_opa(view->tabs[i], LV_OPA_COVER, LV_STATE_PRESSED);
        buddy_text_key_t label_key = i ? BT_TASKS : (copy->gemini ? BT_OVERVIEW : BT_USAGE);
        view->tab_labels[i] = kit_text(view->tabs[i], BT(label_key), 0, 0, 108, &buddy_language_font_16, BUDDY_COLOR_MUTED);
        lv_obj_set_style_text_align(view->tab_labels[i], LV_TEXT_ALIGN_CENTER, 0);
        lv_obj_align(view->tab_labels[i], LV_ALIGN_CENTER, 0, 0);
        lv_obj_set_user_data(view->tabs[i], (void *)(uintptr_t)i);
        lv_obj_add_event_cb(view->tabs[i], ext_tab_clicked, LV_EVENT_CLICKED, view);
    }
    kit_rule(view->page, 28, 84, 744, 1);

    /* Right column: mascot, status, freshness, and Antigravity model-pool switcher pill. */
    view->mascot = lv_img_create(view->page);
    lv_obj_set_pos(view->mascot, 636, 116);
    lv_img_set_antialias(view->mascot, false);
    lv_obj_clear_flag(view->mascot, LV_OBJ_FLAG_CLICKABLE);
    view->status = kit_text(view->page, BT(BT_WAITING_FOR_PC), 600, 228, 172, &buddy_language_font_16, BUDDY_COLOR_WARNING);
    lv_label_set_long_mode(view->status, LV_LABEL_LONG_WRAP);
    lv_obj_set_height(view->status, 48);
    lv_obj_set_style_text_align(view->status, LV_TEXT_ALIGN_CENTER, 0);
    view->age = kit_text(view->page, copy->gemini ? BT(BT_NO_LOCAL_TASK_SNAPSHOT_AVAILABLE) : BT(BT_NO_ACCOUNT_LIMITS_AVAILABLE), 600, 280, 172, &buddy_language_font_14, BUDDY_COLOR_MUTED);
    lv_label_set_long_mode(view->age, LV_LABEL_LONG_WRAP);
    lv_obj_set_height(view->age, 64);
    lv_obj_set_style_text_align(view->age, LV_TEXT_ALIGN_CENTER, 0);

    view->group_btn = kit_surface_card(view->page, LV_RADIUS_CIRCLE);
    lv_obj_set_pos(view->group_btn, 600, 354);
    lv_obj_set_size(view->group_btn, 172, 38);
    lv_obj_add_flag(view->group_btn, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_set_style_bg_color(view->group_btn, kit_color(BUDDY_COLOR_PRESSED), LV_STATE_PRESSED);
    lv_obj_add_event_cb(view->group_btn, ext_group_clicked, LV_EVENT_CLICKED, view);
    view->group_label = kit_text(view->group_btn, "Gemini 1/2", 0, 0, 156, &buddy_language_font_14, copy->accent);
    lv_obj_set_style_text_align(view->group_label, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_align(view->group_label, LV_ALIGN_CENTER, 0, 0);
    kit_visible(view->group_btn, false);

    /* Tab 1: Usage (Antigravity) / Overview (Gemini) cards with 270-degree gauges. */
    view->overview_body = kit_box(view->page, 28, 100, 548, 300);
    for (unsigned i = 0; i < 2; ++i) {
        view->cards[i] = kit_surface_card(view->overview_body, 16);
        view->gauges[i] = ext_gauge(view->cards[i]);
        view->card_values[i] = lv_label_create(view->gauges[i]);
        lv_label_set_text(view->card_values[i], "--");
        lv_obj_set_style_text_color(view->card_values[i], kit_color(BUDDY_COLOR_TEXT), 0);
        view->card_captions[i] = lv_label_create(view->gauges[i]);
        lv_label_set_text(view->card_captions[i], copy->gemini ? (i ? BT(BT_GAUGE_RECORDED) : BT(BT_GAUGE_WORKING)) : BT(BT_GAUGE_LEFT));
        lv_obj_set_style_text_color(view->card_captions[i], kit_color(BUDDY_COLOR_MUTED), 0);
        view->time_marks[i] = kit_box(view->gauges[i], 0, 0, 12, 12);
        lv_obj_set_style_radius(view->time_marks[i], buddy_theme_round(LV_RADIUS_CIRCLE), 0);
        lv_obj_set_style_bg_color(view->time_marks[i], kit_color(BUDDY_COLOR_TEXT), 0);
        lv_obj_set_style_bg_opa(view->time_marks[i], LV_OPA_COVER, 0);
        lv_obj_set_style_border_color(view->time_marks[i], kit_color(BUDDY_COLOR_SURFACE), 0);
        lv_obj_set_style_border_width(view->time_marks[i], 3, 0);
        kit_visible(view->time_marks[i], false);
        view->card_titles[i] = kit_text(view->cards[i], copy->gemini ? (i ? BT(BT_LATEST_ACTIVITY) : BT(BT_ACTIVE_SESSIONS)) : BT(BT_USAGE_LIMIT), 0, 0, 100, &buddy_language_font_16, BUDDY_COLOR_MUTED);
        view->card_primary[i] = kit_text(view->cards[i], "", 0, 0, 100, &buddy_language_font_24, BUDDY_COLOR_TEXT);
        lv_label_set_long_mode(view->card_primary[i], LV_LABEL_LONG_DOT);
        view->card_secondary[i] = kit_text(view->cards[i], "", 0, 0, 100, &buddy_language_font_16, BUDDY_COLOR_MUTED);
        lv_label_set_long_mode(view->card_secondary[i], LV_LABEL_LONG_DOT);
        view->card_tertiary[i] = kit_text(view->cards[i], "", 0, 0, 100, &buddy_language_font_16, copy->accent);
        lv_label_set_long_mode(view->card_tertiary[i], LV_LABEL_LONG_DOT);
        ext_card_layout(view, i, 548, 140, 116, &buddy_language_font_32, &buddy_language_font_16,
                        &buddy_language_font_24, &buddy_language_font_16);
    }
    view->card_top = 0;
    view->card_step = 152;
    view->card_single_top = 76;
    view->overview_empty_title = kit_text(view->overview_body, BT(BT_WAITING_FOR_PC), 0, 40, 548, &buddy_language_font_32, BUDDY_COLOR_TEXT);
    lv_label_set_long_mode(view->overview_empty_title, LV_LABEL_LONG_WRAP);
    lv_obj_set_height(view->overview_empty_title, 84);
    view->overview_empty_body = kit_text(view->overview_body, "", 0, 140, 548, &buddy_language_font_20, BUDDY_COLOR_MUTED);
    lv_label_set_long_mode(view->overview_empty_body, LV_LABEL_LONG_WRAP);
    lv_obj_set_height(view->overview_empty_body, 120);

    /* Tab 2: Recent task list. */
    view->tasks_body = kit_box(view->page, 28, 100, 548, 300);
    for (unsigned i = 0; i < 3; ++i) {
        view->task_rows[i] = kit_surface_card(view->tasks_body, 14);
        view->task_dots[i] = kit_box(view->task_rows[i], 0, 0, 10, 10);
        lv_obj_set_style_radius(view->task_dots[i], buddy_theme_round(LV_RADIUS_CIRCLE), 0);
        lv_obj_set_style_bg_opa(view->task_dots[i], LV_OPA_COVER, 0);
        view->task_titles[i] = kit_text(view->task_rows[i], "", 0, 0, 100, &buddy_language_font_20, BUDDY_COLOR_TEXT);
        view->task_details[i] = kit_text(view->task_rows[i], "", 0, 0, 100, &buddy_language_font_16, BUDDY_COLOR_MUTED);
        view->task_states[i] = lv_label_create(view->task_rows[i]);
        lv_obj_set_style_text_font(view->task_states[i], &buddy_language_font_14, 0);
        lv_obj_set_style_bg_opa(view->task_states[i], LV_OPA_COVER, 0);
        lv_obj_set_style_radius(view->task_states[i], buddy_theme_round(LV_RADIUS_CIRCLE), 0);
        lv_obj_set_style_pad_hor(view->task_states[i], 10, 0);
        lv_obj_set_style_pad_ver(view->task_states[i], 3, 0);
        lv_label_set_text(view->task_states[i], "");
    }
    ext_task_layout(view, 548, 90, 102, &buddy_language_font_20, &buddy_language_font_16, false);
    view->tasks_empty_title = kit_text(view->tasks_body, BT(BT_WAITING_FOR_TASK_ACTIVITY), 0, 40, 548, &buddy_language_font_32, BUDDY_COLOR_TEXT);
    lv_label_set_long_mode(view->tasks_empty_title, LV_LABEL_LONG_WRAP);
    lv_obj_set_height(view->tasks_empty_title, 84);
    view->tasks_empty_body = kit_text(view->tasks_body, "", 0, 140, 548, &buddy_language_font_20, BUDDY_COLOR_MUTED);
    lv_label_set_long_mode(view->tasks_empty_body, LV_LABEL_LONG_WRAP);
    lv_obj_set_height(view->tasks_empty_body, 120);
    refresh_ext(view);
}

#if BOARD_DISPLAY_WIDTH < 800
static void ext_tiny_layout(ext_view_t *view)
{
    int w = BOARD_DISPLAY_WIDTH, W = w - 24, tab = (138 - 8) / 2, top = 46, card = 140, step = 152;
    int title_h = lv_font_get_line_height(&buddy_language_font_16), detail_h = lv_font_get_line_height(&buddy_language_font_14);
    int details_y = 4 + title_h, chip_y = details_y + detail_h + 1, row = chip_y + detail_h + 9, row_step = row + 2;
    kit_small_text(view->heading, 12, 9, w - 170, 26, &buddy_language_font_20);
    kit_visible(view->summary, false);
    kit_visible(view->mascot, false);
    kit_place(view->tab_track, w - 150, 6, 138, 32);
    for (int i = 0; i < 2; ++i) {
        kit_place(view->tabs[i], 4 + i * tab, 3, tab, 26);
        lv_obj_set_width(view->tab_labels[i], tab - 6);
        lv_obj_set_style_text_font(view->tab_labels[i], &buddy_language_font_14, 0);
        lv_obj_align(view->tab_labels[i], LV_ALIGN_CENTER, 0, 0);
    }
    kit_place(view->overview_body, 12, top, W, step + card);
    kit_place(view->tasks_body, 12, top, W, 2 * row_step + row);
    for (int i = 0; i < 2; ++i) {
        ext_card_layout(view, i, W, card, 88, &buddy_language_font_24, &buddy_language_font_14, &buddy_language_font_16, &buddy_language_font_14);
        lv_obj_set_x(view->gauges[i], 16);
        lv_obj_t *lines[] = { view->card_titles[i], view->card_primary[i], view->card_secondary[i], view->card_tertiary[i] };
        for (int k = 0; k < 4; ++k) { lv_obj_set_x(lines[k], 118); lv_obj_set_width(lines[k], W - 118 - 12); }
    }
    view->card_top = 0;
    view->card_step = step;
    view->card_single_top = 0;
    ext_task_layout(view, W, row, row_step, &buddy_language_font_16, &buddy_language_font_14, true);
    view->chip_below = true;
    for (int i = 0; i < 3; ++i) {
        lv_obj_set_pos(view->task_titles[i], 36, 4);
        lv_obj_set_width(view->task_titles[i], W - 52);
        lv_obj_set_pos(view->task_dots[i], 16, 4 + (title_h - 10) / 2);
        lv_obj_set_pos(view->task_details[i], 36, details_y);
        lv_obj_set_width(view->task_details[i], W - 52);
        lv_obj_align(view->task_states[i], LV_ALIGN_TOP_LEFT, 36, chip_y);
    }
    lv_obj_t *titles[] = { view->overview_empty_title, view->tasks_empty_title };
    lv_obj_t *bodies[] = { view->overview_empty_body, view->tasks_empty_body };
    for (int i = 0; i < 2; ++i) {
        kit_small_text(titles[i], 0, 8, W, 30, &buddy_language_font_20);
        kit_small_text(bodies[i], 0, 42, W, 96, &buddy_language_font_14);
    }
    int below = top + step + card + 8;
    lv_obj_t *notes[] = { view->status, view->age };
    for (int i = 0; i < 2; ++i) {
        kit_small_text(notes[i], 12, below + i * 20, W, 20, &buddy_language_font_14);
        lv_obj_set_style_text_align(notes[i], LV_TEXT_ALIGN_LEFT, 0);
        lv_label_set_long_mode(notes[i], LV_LABEL_LONG_DOT);
    }
    kit_place(view->group_btn, 12, below + 44, W, 32);
    lv_obj_set_width(view->group_label, W - 16);
    lv_obj_align(view->group_label, LV_ALIGN_CENTER, 0, 0);
    lv_obj_t *stops[] = { kit_view_start(view->page, 0), kit_view_start(view->page, top + step - 8) };
    kit_snap_views(view->page, stops, 2);
}

static void ext_compact_layout(ext_view_t *view)
{
    int w = BOARD_DISPLAY_WIDTH;
    kit_fit_labels(view->page, w);
    kit_visible(view->logo, false);
    if (BOARD_DISPLAY_HEIGHT < 400) { ext_tiny_layout(view); return; }
    kit_small_text(view->heading, 12, 8, w - 120, 28, &buddy_language_font_20);
    kit_small_text(view->summary, 12, 36, w - 120, 22, &buddy_language_font_14);
    lv_obj_set_pos(view->mascot, w - 106, -15);
    kit_place(view->tab_track, 12, 64, w - 24, 44);
    for (int i = 0; i < 2; ++i) {
        kit_place(view->tabs[i], 4 + i * ((w - 32) / 2), 4, (w - 32) / 2, 36);
        lv_obj_set_width(view->tab_labels[i], (w - 32) / 2 - 8);
        lv_obj_align(view->tab_labels[i], LV_ALIGN_CENTER, 0, 0);
    }
    int card = 128, gauge = 104, body = card * 2 + 10;
    kit_place(view->overview_body, 12, 120, w - 24, body);
    kit_place(view->tasks_body, 12, 120, w - 24, 3 * 88);
    for (int i = 0; i < 2; ++i)
        ext_card_layout(view, i, w - 24, card, gauge, &buddy_language_font_32, &buddy_language_font_14, &buddy_language_font_20, &buddy_language_font_14);
    view->card_top = 0;
    view->card_step = card + 10;
    view->card_single_top = 0;
    ext_task_layout(view, w - 24, 80, 88, &buddy_language_font_20, &buddy_language_font_14, false);
    lv_obj_t *titles[] = { view->overview_empty_title, view->tasks_empty_title };
    lv_obj_t *bodies[] = { view->overview_empty_body, view->tasks_empty_body };
    for (int i = 0; i < 2; ++i) {
        kit_small_text(titles[i], 0, 8, w - 24, 60, &buddy_language_font_24);
        kit_small_text(bodies[i], 0, 74, w - 24, 170, &buddy_language_font_16);
    }
    int below = 120 + body + 8;
    kit_small_text(view->status, 12, below, w - 24, 22, &buddy_language_font_14);
    lv_obj_set_style_text_align(view->status, LV_TEXT_ALIGN_LEFT, 0);
    kit_small_text(view->age, 12, below + 24, w - 24, 40, &buddy_language_font_14);
    lv_obj_set_style_text_align(view->age, LV_TEXT_ALIGN_LEFT, 0);
    kit_place(view->group_btn, 12, below + 68, w - 24, 36);
    lv_obj_set_width(view->group_label, w - 40);
    lv_obj_align(view->group_label, LV_ALIGN_CENTER, 0, 0);
}
#endif

static void ext_layout(ext_view_t *view)
{
#if BOARD_DISPLAY_WIDTH < 800
    int w = BOARD_DISPLAY_WIDTH, body = BOARD_DISPLAY_HEIGHT - 44;
    kit_place(view->page, 0, 0, w, body);
    kit_scrollable(view->page);
    ext_compact_layout(view);
#else
    (void)view;
#endif
}

static void ext_theme(ext_view_t *view)
{
    buddy_theme_numerals(view->card_values[0]);
    buddy_theme_numerals(view->card_values[1]);
    if (!buddy_theme_has_mascot()) {
        kit_visible(view->mascot, false);
        if (BOARD_DISPLAY_WIDTH >= 800) {
            lv_obj_set_style_text_align(view->status, LV_TEXT_ALIGN_LEFT, 0);
            lv_obj_set_style_text_align(view->age, LV_TEXT_ALIGN_LEFT, 0);
            lv_obj_set_pos(view->status, 604, 112);
            lv_obj_set_pos(view->age, 604, 164);
            lv_obj_set_pos(view->group_btn, 604, 236);
        }
    }
    buddy_theme_heading(view->heading);
}

static void ext_settle(ext_view_t *view)
{
    buddy_ui_motion_cancel(view->overview_body);
    buddy_ui_motion_cancel(view->tasks_body);
}

static void ext_show(ext_view_t *view, bool shown)
{
    kit_visible(view->page, shown);
    if (!shown) ext_settle(view);
}

static void ext_animate(ext_view_t *view, buddy_app_t app)
{
    const buddy_app_env_t *env = buddy_ui_env();
    if (env->active_app != app || !view->page || !view->tasks_selected || env->menu_open) return;
    lv_opa_t pulse = (lv_tick_get() / 600U) % 2U ? LV_OPA_COVER : LV_OPA_40;
    for (unsigned i = 0; i < 3; ++i)
        if (view->working[i]) lv_obj_set_style_bg_opa(view->task_dots[i], pulse, 0);
}

static const char *ext_tile_status(char *buffer, size_t size, const buddy_external_agent_t *data, const ext_copy_t *copy, bool home)
{
    bool fresh = buddy_ui_pc_fresh() && buddy_ui_env()->have_stats;
    if (!copy->gemini && ext_usage_has_windows(data)) {
        const buddy_ext_usage_group_t *g = &data->usage.groups[0];
        const buddy_codex_window_t *w = usage_window_available(&g->primary) ? &g->primary : &g->secondary;
        if (home && usage_window_available(w)) {
            snprintf(buffer, size, BT(BT_0F_LEFT_S), w->remaining_percent, ext_usage_stale(data) ? BT(BT_CACHED) : "");
            return buffer;
        }
        if (!home && !(fresh && data->running && data->working_count) && usage_window_available(w)) {
            snprintf(buffer, size, BT(BT_0F_REMAINING), w->remaining_percent);
            return buffer;
        }
    }
    if (home) {
        if (!fresh || !data->present) return BT(BT_NOT_RUNNING);
        if (data->running && data->working_count) {
            snprintf(buffer, size, BT(BT_LU_RECENTLY_WORKING), (unsigned long)data->working_count);
            return buffer;
        }
        if (copy->gemini && strcmp(data->status, "desktop") == 0) return BT(BT_GEMINI_DESKTOP_ACTIVE);
        if (ext_stale(data)) return BT(BT_CACHED_ACTIVITY);
        return data->running ? BT(BT_READY) : BT(BT_NOT_RUNNING);
    }
    if (!fresh || !data->present) return BT(copy->open_on_pc);
    if (data->running && data->working_count) {
        snprintf(buffer, size, BT(BT_LU_RECENTLY_WORKING), (unsigned long)data->working_count);
        return buffer;
    }
    if (copy->gemini && strcmp(data->status, "desktop") == 0) return BT(BT_GEMINI_DESKTOP_ACTIVE);
    return data->running ? BT(BT_READY) : BT(BT_NOT_RUNNING);
}

static buddy_mascot_state_t ext_mood(const buddy_external_agent_t *data)
{
    if (buddy_ui_env()->pc_away) return BUDDY_MASCOT_SLEEPING;
    if (!buddy_ui_pc_fresh()) return BUDDY_MASCOT_IDLE;
    if (strcmp(data->status, "error") == 0 || strcmp(data->status, "failed") == 0)
        return BUDDY_MASCOT_ERROR;
    if (data->available && !data->stale) {
        for (uint32_t i = 0; i < data->item_count && i < 3; ++i)
            if (strcmp(data->items[i].state, "waiting") == 0) return BUDDY_MASCOT_THINKING;
        if (data->working_count > 0) return BUDDY_MASCOT_TYPING;
    }
    if (data->usage.available && !data->usage.stale) {
        for (uint8_t i = 0; i < data->usage.group_count && i < BUDDY_EXT_USAGE_GROUPS; ++i) {
            const buddy_codex_window_t *w = &data->usage.groups[i].primary;
            if (w->available && isfinite(w->remaining_percent) && w->remaining_percent <= 10.0f)
                return BUDDY_MASCOT_HOT;
        }
    }
    return data->present && data->running ? BUDDY_MASCOT_COFFEE : BUDDY_MASCOT_IDLE;
}

static unsigned ext_footer(ext_view_t *view, char *buffer, size_t size, bool chip)
{
    if (!chip && !view->tasks_selected) {
        if (!view->copy->gemini && ext_usage_stale(view->data))
            snprintf(buffer, size, "%s", BT(BT_SAVED_LIMITS_WAITING_FOR_AN_UPDATE));
        else if (view->copy->gemini && ext_stale(view->data))
            snprintf(buffer, size, "%s", BT(BT_SAVED_ACTIVITY_WAITING_FOR_AN_UPDATE));
    }
    return 0;
}

/* ---- Antigravity (Primary) ---- */
static lv_obj_t *ag_create(lv_obj_t *screen) { ext.screen = screen; create_ext_page(&ext.antigravity, &buddy_ui_env()->stats->antigravity, &antigravity_copy); return ext.antigravity.page; }
static void ag_layout(void) { ext_layout(&ext.antigravity); }
static void ag_theme(void) { ext_theme(&ext.antigravity); }
static void ag_show(bool shown) { ext_show(&ext.antigravity, shown); }
static void ag_settle(void) { ext_settle(&ext.antigravity); }
static void ag_refresh(void) { refresh_ext(&ext.antigravity); }
static void ag_update(const buddy_stats_t *stats) { (void)stats; ag_refresh(); }
static void ag_animate(void) { ext_animate(&ext.antigravity, BUDDY_APP_ANTIGRAVITY); }
static const char *ag_status(char *buffer, size_t size, bool home) { return ext_tile_status(buffer, size, &buddy_ui_env()->stats->antigravity, &antigravity_copy, home); }
static bool ag_wants(void) { const buddy_external_agent_t *d = &buddy_ui_env()->stats->antigravity; return buddy_ui_pc_fresh() && d->present && d->running; }
static bool ag_auto(const buddy_stats_t *stats) { return stats->auto_open_antigravity; }
static buddy_mascot_state_t ag_mascot(void) { return ext_mood(&buddy_ui_env()->stats->antigravity); }
static lv_obj_t *ag_crab(void) { return ext.antigravity.mascot; }
static unsigned ag_footer(char *buffer, size_t size, bool chip) { return ext_footer(&ext.antigravity, buffer, size, chip); }

const buddy_app_def_t buddy_antigravity_app = {
    .id = BUDDY_APP_ANTIGRAVITY, .key = "antigravity",
    .name = BT_ANTIGRAVITY, .short_name = BT_ANTIGRAVITY, .description = BT_YOUR_ACCOUNT_LIMITS,
    .sizes = BUDDY_APP_SIZE_ALL, .flags = BUDDY_APP_OFFLINE, .auto_rank = 1,
    .logo = &buddy_logo_antigravity,
    .create = ag_create, .layout = ag_layout, .theme = ag_theme, .show = ag_show, .settle = ag_settle,
    .update = ag_update, .second = ag_refresh, .refresh = ag_refresh, .animate = ag_animate,
    .status = ag_status, .wants_screen = ag_wants, .auto_open = ag_auto,
    .mascot = ag_mascot, .crab = ag_crab, .footer = ag_footer,
};

/* ---- Gemini (Secondary) ---- */
static lv_obj_t *gm_create(lv_obj_t *screen) { ext.screen = screen; create_ext_page(&ext.gemini, &buddy_ui_env()->stats->gemini, &gemini_copy); return ext.gemini.page; }
static void gm_layout(void) { ext_layout(&ext.gemini); }
static void gm_theme(void) { ext_theme(&ext.gemini); }
static void gm_show(bool shown) { ext_show(&ext.gemini, shown); }
static void gm_settle(void) { ext_settle(&ext.gemini); }
static void gm_refresh(void) { refresh_ext(&ext.gemini); }
static void gm_update(const buddy_stats_t *stats) { (void)stats; gm_refresh(); }
static void gm_animate(void) { ext_animate(&ext.gemini, BUDDY_APP_GEMINI); }
static const char *gm_status(char *buffer, size_t size, bool home) { return ext_tile_status(buffer, size, &buddy_ui_env()->stats->gemini, &gemini_copy, home); }
static bool gm_wants(void) { const buddy_external_agent_t *d = &buddy_ui_env()->stats->gemini; return buddy_ui_pc_fresh() && d->present && d->running; }
static bool gm_auto(const buddy_stats_t *stats) { return stats->auto_open_gemini; }
static buddy_mascot_state_t gm_mascot(void) { return ext_mood(&buddy_ui_env()->stats->gemini); }
static lv_obj_t *gm_crab(void) { return ext.gemini.mascot; }
static unsigned gm_footer(char *buffer, size_t size, bool chip) { return ext_footer(&ext.gemini, buffer, size, chip); }

const buddy_app_def_t buddy_gemini_app = {
    .id = BUDDY_APP_GEMINI, .key = "gemini",
    .name = BT_GEMINI, .short_name = BT_GEMINI, .description = BT_GEMINI_DESCRIPTION,
    .sizes = BUDDY_APP_SIZE_ALL, .flags = BUDDY_APP_OFFLINE, .auto_rank = 4,
    .logo = &buddy_logo_gemini,
    .create = gm_create, .layout = gm_layout, .theme = gm_theme, .show = gm_show, .settle = gm_settle,
    .update = gm_update, .second = gm_refresh, .refresh = gm_refresh, .animate = gm_animate,
    .status = gm_status, .wants_screen = gm_wants, .auto_open = gm_auto,
    .mascot = gm_mascot, .crab = gm_crab, .footer = gm_footer,
};
