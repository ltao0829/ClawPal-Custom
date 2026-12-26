/* Clock: Classic view, Art clock, and Standby photo frame (tap top-right pill to cycle). */
#include "buddy_clock_app.h"
#include "buddy_app.h"
#include "buddy_ui_kit.h"
#include "buddy_theme.h"
#include "buddy_language_fonts.h"
#include "buddy_clock_font.h"
#include "buddy_numeral_fonts.h"
#include "buddy_ui_motion.h"
#include "buddy_weather.h"
#include "buddy_weather_animation.h"
#include "buddy_weather_units.h"
#include "buddy_weather_page.h"
#include "board.h"
#include "esp_heap_caps.h"
#include "extra/libs/sjpg/tjpgd.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#define C_CLOCK_BG   BUDDY_COLOR_CLOCK_BG
#define C_CLOCK_TEXT BUDDY_COLOR_CLOCK_TEXT
#define C_CLOCK_DATE BUDDY_COLOR_MUTED

enum { CLOCK_MODE_CLASSIC = 0, CLOCK_MODE_ART = 1, CLOCK_MODE_PHOTO = 2 };

typedef struct {
    const uint8_t *data;
    size_t size, position;
    lv_color_t *out;
    uint16_t width;
} photo_io_t;

static struct {
    lv_obj_t *page, *large, *date, *mascot;
    lv_obj_t *weather_row, *weather_icon, *weather_text, *weather_note;
    /* Top-right mode switcher pill (Classic / Art / Photo). */
    lv_obj_t *mode_btn, *mode_label;
    /* Art clock layer. */
    lv_obj_t *art_panel, *art_card_h, *art_card_m, *art_hour, *art_min, *art_colon;
    lv_obj_t *art_sec_bar, *art_date, *art_weather, *art_week[7];
    /* Photo frame layer. */
    lv_obj_t *photo_panel, *photo_img, *photo_overlay, *photo_time, *photo_meta, *photo_empty;
    lv_img_dsc_t photo_dsc;
    lv_color_t *photo_pixels;
    uint8_t *photo_jpeg;
    size_t photo_jpeg_len;
    uint32_t photo_id, decoded_id;
    uint8_t mode;
    bool shown, manual_mode, weather_available, weather_day;
    uint8_t weather_code;
    char last_pc_mode[16];
    char cached_weather[96];
    int last_today;
} ck;

static size_t photo_jpeg_input(JDEC *decoder, uint8_t *buffer, size_t count)
{
    photo_io_t *io = decoder->device;
    size_t left = io->size - io->position;
    if (count > left) count = left;
    if (buffer) memcpy(buffer, io->data + io->position, count);
    io->position += count;
    return count;
}

static int photo_jpeg_output(JDEC *decoder, void *bitmap, JRECT *rect)
{
    photo_io_t *io = decoder->device;
    const uint8_t *rgb = bitmap;
    for (unsigned y = rect->top; y <= rect->bottom; ++y) {
        lv_color_t *row = io->out + (size_t)y * io->width + rect->left;
        for (unsigned x = rect->left; x <= rect->right; ++x, rgb += 3)
            *row++ = lv_color_make(rgb[0], rgb[1], rgb[2]);
    }
    return 1;
}

static void free_decoded_photo(void)
{
    if (ck.photo_img) { lv_img_set_src(ck.photo_img, NULL); kit_visible(ck.photo_img, false); }
    free(ck.photo_pixels);
    ck.photo_pixels = NULL;
    ck.decoded_id = 0;
}

static void ensure_decoded_photo(void)
{
    if (!ck.shown || ck.mode != CLOCK_MODE_PHOTO || !ck.photo_jpeg || !ck.photo_jpeg_len) {
        kit_visible(ck.photo_empty, ck.mode == CLOCK_MODE_PHOTO && !ck.photo_jpeg);
        return;
    }
    kit_visible(ck.photo_empty, false);
    if (ck.decoded_id == ck.photo_id && ck.photo_pixels) return;
    free_decoded_photo();
    void *pool = malloc(4096);
    if (!pool) return;
    JDEC decoder;
    photo_io_t io = { .data = ck.photo_jpeg, .size = ck.photo_jpeg_len };
    bool ok = jd_prepare(&decoder, photo_jpeg_input, pool, 4096, &io) == JDR_OK &&
              decoder.width && decoder.height &&
              (uint32_t)decoder.width * decoder.height <= BUDDY_PIN_MAX_PIXELS;
    lv_color_t *pixels = NULL;
    if (ok) {
        io.width = decoder.width;
        pixels = io.out = heap_caps_malloc((size_t)decoder.width * decoder.height * sizeof(lv_color_t),
                                           MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
        ok = pixels && jd_decomp(&decoder, photo_jpeg_output, 0) == JDR_OK;
    }
    free(pool);
    if (!ok) { free(pixels); return; }
    ck.photo_pixels = pixels;
    ck.decoded_id = ck.photo_id;
    memset(&ck.photo_dsc, 0, sizeof(ck.photo_dsc));
    ck.photo_dsc.header.cf = LV_IMG_CF_TRUE_COLOR;
    ck.photo_dsc.header.w = decoder.width;
    ck.photo_dsc.header.h = decoder.height;
    ck.photo_dsc.data_size = (uint32_t)decoder.width * decoder.height * sizeof(lv_color_t);
    ck.photo_dsc.data = (const uint8_t *)pixels;
    lv_img_cache_invalidate_src(&ck.photo_dsc);
    lv_img_set_src(ck.photo_img, &ck.photo_dsc);
    lv_obj_set_size(ck.photo_img, decoder.width, decoder.height);
    int w = BOARD_DISPLAY_WIDTH, h = BOARD_DISPLAY_HEIGHT - 44;
    if (decoder.width < w || decoder.height < h) {
        uint32_t zx = (uint32_t)w * LV_IMG_ZOOM_NONE / (uint32_t)decoder.width;
        uint32_t zy = (uint32_t)h * LV_IMG_ZOOM_NONE / (uint32_t)decoder.height;
        uint32_t zoom = LV_MAX(zx, zy);
        if (zoom > 4U * LV_IMG_ZOOM_NONE) zoom = 4U * LV_IMG_ZOOM_NONE;
        lv_img_set_zoom(ck.photo_img, (uint16_t)zoom);
    } else {
        lv_img_set_zoom(ck.photo_img, LV_IMG_ZOOM_NONE);
    }
    lv_obj_center(ck.photo_img);
    kit_visible(ck.photo_img, true);
}

static void refresh_art_and_photo_time(void)
{
    const buddy_app_env_t *env = buddy_ui_env();
    time_t now = time(NULL);
    bool have_time = now >= 1700000000;
    struct tm local;
    if (have_time) localtime_r(&now, &local);
    if (ck.art_hour && ck.art_min) {
        if (have_time) {
            int hr = buddy_settings_get().use_24h ? local.tm_hour : ((local.tm_hour % 12) ? (local.tm_hour % 12) : 12);
            char hbuf[8], mbuf[8];
            snprintf(hbuf, sizeof(hbuf), "%02d", hr);
            snprintf(mbuf, sizeof(mbuf), "%02d", local.tm_min);
            kit_set_label(ck.art_hour, hbuf);
            kit_set_label(ck.art_min, mbuf);
            lv_bar_set_value(ck.art_sec_bar, local.tm_sec * 1000 / 59, LV_ANIM_OFF);
            int today = (local.tm_wday + 6) % 7;
            if (today != ck.last_today) {
                ck.last_today = today;
                for (int i = 0; i < 7; ++i)
                    lv_obj_set_style_text_color(ck.art_week[i],
                        kit_color(i == today ? BUDDY_COLOR_ACCENT : C_CLOCK_DATE), 0);
            }
        } else {
            kit_set_label(ck.art_hour, "--");
            kit_set_label(ck.art_min, "--");
            lv_bar_set_value(ck.art_sec_bar, 0, LV_ANIM_OFF);
        }
        kit_set_label(ck.art_date, env->date_text);
        kit_set_label(ck.art_weather, ck.cached_weather);
    }
    if (ck.photo_time && ck.photo_meta) {
        kit_set_label(ck.photo_time, env->time_text);
        char meta[192];
        if (ck.cached_weather[0]) snprintf(meta, sizeof(meta), "%s  ·  %s", env->date_text, ck.cached_weather);
        else snprintf(meta, sizeof(meta), "%s", env->date_text);
        kit_set_label(ck.photo_meta, meta);
    }
}

static const char *mode_name(uint8_t mode)
{
    return mode == CLOCK_MODE_ART ? BT(BT_CLOCK_MODE_ART) :
           mode == CLOCK_MODE_PHOTO ? BT(BT_CLOCK_MODE_PHOTO) : BT(BT_CLOCK_MODE_CLASSIC);
}

static void apply_mode_visibility(void)
{
    if (!ck.page) return;
    bool classic = ck.mode == CLOCK_MODE_CLASSIC;
    bool art = ck.mode == CLOCK_MODE_ART;
    bool photo = ck.mode == CLOCK_MODE_PHOTO;
    bool show_art = art || (photo && !ck.photo_jpeg);
    kit_visible(ck.large, classic);
    kit_visible(ck.date, classic);
    kit_visible(ck.weather_row, classic && buddy_ui_env()->settings->weather_enabled);
    kit_visible(ck.weather_note, classic && buddy_ui_env()->settings->weather_enabled);
    kit_visible(ck.mascot, classic && buddy_theme_has_mascot() && BOARD_DISPLAY_HEIGHT >= 400);
    kit_visible(ck.art_panel, show_art);
    kit_visible(ck.photo_panel, photo && ck.photo_jpeg != NULL);
    kit_visible(ck.photo_empty, photo && !ck.photo_jpeg);
    if (ck.mode_label) kit_set_label(ck.mode_label, mode_name(ck.mode));
    if (ck.mode_btn) lv_obj_move_foreground(ck.mode_btn);
    if (photo) ensure_decoded_photo();
    else free_decoded_photo();
    refresh_art_and_photo_time();
}

static uint8_t parse_mode_key(const char *key)
{
    if (!key || !key[0]) return CLOCK_MODE_CLASSIC;
    if (strcmp(key, "art") == 0) return CLOCK_MODE_ART;
    if (strcmp(key, "photo") == 0) return CLOCK_MODE_PHOTO;
    return CLOCK_MODE_CLASSIC;
}

static void mode_btn_clicked(lv_event_t *event)
{
    (void)event;
    ck.manual_mode = true;
    ck.mode = (uint8_t)((ck.mode + 1) % 3);
    apply_mode_visibility();
}

static void photo_tapped(lv_event_t *event)
{
    (void)event;
    if (buddy_ui_env()->send) buddy_ui_env()->send("standby_next", 0);
}

/* Clock: one centred column with large numerals. There is no room for the crab here. */
static void tiny_clock(void)
{
    int w = BOARD_DISPLAY_WIDTH, top = 22;
    kit_visible(ck.mascot, false);
    kit_small_text(ck.large, 12, top, w - 24, 70, &buddy_clock_font);
    kit_small_text(ck.date, 12, top + 82, w - 24, 22, &buddy_language_font_16);
    kit_place(ck.weather_row, 12, top + 110, w - 24, 28);
    kit_small_text(ck.weather_note, 12, top + 140, w - 24, 20, &buddy_language_font_14);
}

static void create_art_layer(void)
{
    int w = BOARD_DISPLAY_WIDTH, h = BOARD_DISPLAY_HEIGHT - 44;
    ck.art_panel = kit_box(ck.page, 0, 0, w, h);
    lv_obj_set_style_bg_color(ck.art_panel, kit_color(C_CLOCK_BG), 0);
    lv_obj_set_style_bg_opa(ck.art_panel, LV_OPA_COVER, 0);
    int card_w = w >= 800 ? 220 : (w - 60) / 2;
    int card_h = w >= 800 ? 186 : 120;
    int gap = w >= 800 ? 44 : 20;
    int x0 = (w - (2 * card_w + gap)) / 2;
    int y0 = w >= 800 ? 86 : 70;
    ck.art_card_h = kit_box(ck.art_panel, x0, y0, card_w, card_h);
    ck.art_card_m = kit_box(ck.art_panel, x0 + card_w + gap, y0, card_w, card_h);
    for (int i = 0; i < 2; ++i) {
        lv_obj_t *c = i ? ck.art_card_m : ck.art_card_h;
        lv_obj_set_style_radius(c, buddy_theme_round(22), 0);
        lv_obj_set_style_bg_color(c, kit_color(BUDDY_COLOR_SURFACE), 0);
        lv_obj_set_style_bg_opa(c, LV_OPA_COVER, 0);
        lv_obj_set_style_border_width(c, 1, 0);
        lv_obj_set_style_border_color(c, kit_color(BUDDY_COLOR_RULE), 0);
    }
    const lv_font_t *num_font = w >= 800 ? &buddy_numeral_font_128 : &buddy_clock_font;
    ck.art_hour = kit_text(ck.art_card_h, "--", 0, 0, card_w, num_font, BUDDY_COLOR_ACCENT);
    lv_obj_set_style_text_align(ck.art_hour, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_center(ck.art_hour);
    ck.art_min = kit_text(ck.art_card_m, "--", 0, 0, card_w, num_font, C_CLOCK_TEXT);
    lv_obj_set_style_text_align(ck.art_min, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_center(ck.art_min);
    ck.art_colon = kit_text(ck.art_panel, ":", x0 + card_w, y0 + card_h / 2 - 40, gap, &buddy_clock_font, C_CLOCK_DATE);
    lv_obj_set_style_text_align(ck.art_colon, LV_TEXT_ALIGN_CENTER, 0);
    ck.art_sec_bar = kit_progress_bar(ck.art_panel, x0, y0 + card_h + 24, 2 * card_w + gap);
    lv_obj_set_height(ck.art_sec_bar, 4);
    lv_bar_set_range(ck.art_sec_bar, 0, 1000);
    int week_w = 2 * card_w + gap;
    int col_w = week_w / 7;
    for (int i = 0; i < 7; ++i) {
        ck.art_week[i] = kit_text(ck.art_panel, buddy_weekday((i + 1) % 7), x0 + i * col_w, y0 + card_h + 44, col_w,
                                  &buddy_language_font_16, C_CLOCK_DATE);
        lv_obj_set_style_text_align(ck.art_week[i], LV_TEXT_ALIGN_CENTER, 0);
    }
    ck.art_date = kit_text(ck.art_panel, "", 28, y0 + card_h + 84, w - 56, &buddy_language_font_20, C_CLOCK_TEXT);
    lv_obj_set_style_text_align(ck.art_date, LV_TEXT_ALIGN_CENTER, 0);
    ck.art_weather = kit_text(ck.art_panel, "", 28, y0 + card_h + 116, w - 56, &buddy_language_font_16, C_CLOCK_DATE);
    lv_obj_set_style_text_align(ck.art_weather, LV_TEXT_ALIGN_CENTER, 0);
    ck.last_today = -1;
}

static void create_photo_layer(void)
{
    int w = BOARD_DISPLAY_WIDTH, h = BOARD_DISPLAY_HEIGHT - 44;
    ck.photo_panel = kit_box(ck.page, 0, 0, w, h);
    lv_obj_set_style_bg_color(ck.photo_panel, kit_color(C_CLOCK_BG), 0);
    lv_obj_set_style_bg_opa(ck.photo_panel, LV_OPA_COVER, 0);
    lv_obj_set_style_clip_corner(ck.photo_panel, true, 0);
    lv_obj_add_flag(ck.photo_panel, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_add_event_cb(ck.photo_panel, photo_tapped, LV_EVENT_CLICKED, NULL);
    ck.photo_img = lv_img_create(ck.photo_panel);
    lv_obj_clear_flag(ck.photo_img, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_add_flag(ck.photo_img, LV_OBJ_FLAG_HIDDEN);
    /* Translucent dark time + weather pill at bottom-left. */
    ck.photo_overlay = kit_box(ck.photo_panel, 24, h - 102, w >= 800 ? 310 : w - 48, 78);
    lv_obj_set_style_bg_color(ck.photo_overlay, lv_color_hex(0x000000), 0);
    lv_obj_set_style_bg_opa(ck.photo_overlay, LV_OPA_60, 0);
    lv_obj_set_style_radius(ck.photo_overlay, buddy_theme_round(16), 0);
    lv_obj_clear_flag(ck.photo_overlay, LV_OBJ_FLAG_CLICKABLE);
    ck.photo_time = kit_text(ck.photo_overlay, "--:--", 18, 8, 274, &buddy_language_font_32, 0xFFFFFF);
    ck.photo_meta = kit_text(ck.photo_overlay, "", 18, 48, 274, &buddy_language_font_14, 0xE0DCD6);
    ck.photo_empty = kit_text(ck.page, BT(BT_CLOCK_PHOTO_EMPTY), 28, h - 34, w - 56, &buddy_language_font_14, C_CLOCK_DATE);
    lv_obj_set_style_text_align(ck.photo_empty, LV_TEXT_ALIGN_CENTER, 0);
    kit_visible(ck.photo_empty, false);
}

static lv_obj_t *create(lv_obj_t *screen)
{
    int w = BOARD_DISPLAY_WIDTH;
    ck.mode = CLOCK_MODE_ART;
    ck.page = kit_box(screen, 0, 0, 800, 440);
    lv_obj_set_style_bg_color(ck.page, kit_color(C_CLOCK_BG), 0);
    lv_obj_set_style_bg_opa(ck.page, LV_OPA_COVER, 0);
    ck.large = kit_text(ck.page, "--:--", 60, 145, 680, &buddy_clock_font, C_CLOCK_TEXT);
    lv_obj_set_style_text_align(ck.large, LV_TEXT_ALIGN_CENTER, 0);
    ck.date = kit_text(ck.page, "", 80, 251, 640, &buddy_language_font_24, C_CLOCK_DATE);
    lv_obj_set_style_text_align(ck.date, LV_TEXT_ALIGN_CENTER, 0);
    ck.weather_row = kit_box(ck.page, 28, 290, 744, 26);
    ck.weather_icon = kit_box(ck.weather_row, 0, 0, 28, 26);
    lv_obj_add_event_cb(ck.weather_icon, buddy_weather_page_draw_mark, LV_EVENT_DRAW_MAIN, NULL);
    ck.weather_text = kit_text(ck.weather_row, BT(BT_WEATHER_LOADING), 0, 1, 744,
                               &buddy_language_font_20, C_CLOCK_DATE);
    ck.weather_note = kit_text(ck.page, "", 28, 418, 744,
                               &buddy_language_font_14, C_CLOCK_DATE);
    lv_obj_set_style_text_align(ck.weather_note, LV_TEXT_ALIGN_CENTER, 0);
    ck.mascot = lv_img_create(ck.page);
    lv_obj_set_pos(ck.mascot, 352, 316);
    lv_img_set_antialias(ck.mascot, false);
    lv_obj_clear_flag(ck.mascot, LV_OBJ_FLAG_CLICKABLE);
    create_art_layer();
    create_photo_layer();
    /* Subtle top-right mode pill. */
    ck.mode_btn = kit_box(ck.page, w - 104, 18, 82, 32);
    lv_obj_add_flag(ck.mode_btn, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_set_ext_click_area(ck.mode_btn, 8);
    lv_obj_set_style_bg_color(ck.mode_btn, lv_color_hex(0x000000), 0);
    lv_obj_set_style_bg_opa(ck.mode_btn, LV_OPA_50, 0);
    lv_obj_set_style_radius(ck.mode_btn, buddy_theme_round(LV_RADIUS_CIRCLE), 0);
    lv_obj_set_style_border_width(ck.mode_btn, 1, 0);
    lv_obj_set_style_border_color(ck.mode_btn, kit_color(BUDDY_COLOR_RULE), 0);
    ck.mode_label = kit_text(ck.mode_btn, mode_name(ck.mode), 0, 0, 82, &buddy_language_font_14, C_CLOCK_TEXT);
    lv_obj_set_style_text_align(ck.mode_label, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_center(ck.mode_label);
    lv_obj_add_event_cb(ck.mode_btn, mode_btn_clicked, LV_EVENT_CLICKED, NULL);
    apply_mode_visibility();
    return ck.page;
}

static void layout(void)
{
    if (BOARD_DISPLAY_WIDTH < 800) {
        int w = BOARD_DISPLAY_WIDTH, body = BOARD_DISPLAY_HEIGHT - 44;
        kit_place(ck.page, 0, 0, w, body);
        lv_obj_set_pos(ck.mode_btn, w - 88, 10);
        if (BOARD_DISPLAY_HEIGHT < 400) tiny_clock();
        else {
            kit_small_text(ck.large, 12, 115, w - 24, 96, &buddy_clock_font);
            kit_small_text(ck.date, 12, 215, w - 24, 28, &buddy_language_font_16);
            kit_place(ck.weather_row, 12, 250, w - 24, 28);
            kit_small_text(ck.weather_note, 12, 397, w - 24, 22, &buddy_language_font_14);
            lv_obj_set_pos(ck.mascot, (w - 96) / 2, 286);
        }
    }
}

static void theme(void)
{
    buddy_theme_numerals(ck.large);
    if (!buddy_theme_has_mascot()) kit_visible(ck.mascot, false);
}

static void settle(void)
{
    buddy_ui_motion_cancel(ck.large);
    buddy_ui_motion_cancel(ck.date);
}

static void show(bool shown)
{
    ck.shown = shown;
    kit_visible(ck.page, shown);
    if (!shown) { settle(); free_decoded_photo(); }
    else apply_mode_visibility();
}

static void enter(void)
{
    if (ck.mode == CLOCK_MODE_CLASSIC) {
        buddy_ui_motion_enter(ck.large, 8, 200, 0);
        buddy_ui_motion_enter(ck.date, 6, 180, 20);
    }
    apply_mode_visibility();
}

static void update(const buddy_stats_t *stats)
{
    if (!stats || !stats->standby_mode[0]) return;
    if (strcmp(ck.last_pc_mode, stats->standby_mode) != 0) {
        snprintf(ck.last_pc_mode, sizeof(ck.last_pc_mode), "%s", stats->standby_mode);
        ck.manual_mode = false;
        ck.mode = parse_mode_key(stats->standby_mode);
        if (ck.shown) apply_mode_visibility();
    }
}

static void time_changed(void)
{
    const buddy_app_env_t *env = buddy_ui_env();
    lv_label_set_text(ck.large, env->time_text);
    lv_label_set_text(ck.date, env->date_text);
    refresh_art_and_photo_time();
}

static void weather_changed(const buddy_weather_t *weather)
{
    char reading[96], note[160];
    if (weather->available) {
        const char *description = buddy_weather_description(weather->code, weather->is_day);
        char temperature[24];
        buddy_weather_format_temperature(temperature, sizeof(temperature), weather->temperature_c,
                                         buddy_ui_env()->settings->weather_fahrenheit);
        snprintf(reading, sizeof(reading), "%s  /  %s", temperature, description ? description : BT(BT_WEATHER));
        snprintf(ck.cached_weather, sizeof(ck.cached_weather), "%s", reading);
    } else {
        snprintf(reading, sizeof(reading), "%s", weather->failed || weather->age_s ?
                 BT(BT_WEATHER_UNAVAILABLE) : BT(BT_WEATHER_LOADING));
        ck.cached_weather[0] = '\0';
    }
    if (weather->available && weather->stale) {
        unsigned minutes = weather->age_s / 60;
        snprintf(note, sizeof(note), BT(BT_S_UPDATED_U_MIN_AGO), buddy_weather_city(), minutes);
    } else {
        snprintf(note, sizeof(note), "%s", buddy_weather_city());
    }
    bool changed_icon = ck.weather_available != weather->available ||
                        ck.weather_code != weather->code || ck.weather_day != weather->is_day;
    ck.weather_available = weather->available;
    ck.weather_code = weather->code;
    ck.weather_day = weather->is_day;
    if (strcmp(lv_label_get_text(ck.weather_text), reading) != 0) {
        lv_label_set_text(ck.weather_text, reading);
        lv_point_t size;
        const lv_font_t *font = BOARD_DISPLAY_WIDTH < 800 ? &buddy_language_font_16 : &buddy_language_font_20;
        lv_obj_set_style_text_font(ck.weather_text, font, 0);
        lv_txt_get_size(&size, reading, font, 0, 0, 700, LV_TEXT_FLAG_NONE);
        int icon_width = weather->available ? 38 : 0;
        int row_width = lv_obj_get_width(ck.weather_row);
        if (size.x > row_width - icon_width - 2) size.x = row_width - icon_width - 2;
        int left = (row_width - size.x - icon_width) / 2;
        lv_obj_set_pos(ck.weather_icon, left, 0);
        lv_obj_set_pos(ck.weather_text, left + icon_width, 1);
        lv_obj_set_width(ck.weather_text, size.x + 2);
    }
    if (strcmp(lv_label_get_text(ck.weather_note), note) != 0)
        lv_label_set_text(ck.weather_note, note);
    kit_visible(ck.weather_icon, weather->available && ck.mode == CLOCK_MODE_CLASSIC);
    if (changed_icon) lv_obj_invalidate(ck.weather_icon);
    refresh_art_and_photo_time();
}

static void settings(const buddy_settings_t *settings, bool enabled)
{
    (void)enabled;
    kit_visible(ck.weather_row, settings->weather_enabled && ck.mode == CLOCK_MODE_CLASSIC);
    kit_visible(ck.weather_note, settings->weather_enabled && ck.mode == CLOCK_MODE_CLASSIC);
}

static const char *status(char *buffer, size_t size, bool home)
{
    (void)buffer; (void)size; (void)home;
    return buddy_ui_env()->time_text;
}

static buddy_mascot_state_t mascot(void)
{
    const buddy_app_env_t *env = buddy_ui_env();
    if (env->pc_away) return BUDDY_MASCOT_SLEEPING;
    time_t now = time(NULL);
    if (now >= 1700000000) {
        struct tm local;
        localtime_r(&now, &local);
        if (local.tm_hour >= 22 || local.tm_hour < 6) return BUDDY_MASCOT_NIGHT;
        if (local.tm_hour >= 6 && local.tm_hour < 9) return BUDDY_MASCOT_COFFEE;
    }
    if (env->weather->available) {
        buddy_mascot_state_t w = BUDDY_WEATHER_ANIMATION(env->weather->code, env->weather->is_day);
        if (w == BUDDY_MASCOT_STORM || w == BUDDY_MASCOT_SNOWY || w == BUDDY_MASCOT_RAINY) return w;
    }
    return buddy_ui_pc_fresh() ? BUDDY_MASCOT_IDLE : BUDDY_MASCOT_SLEEPING;
}

static lv_obj_t *crab(void) { return ck.mascot; }

static bool hop(lv_obj_t **actor, int *rest_y, buddy_mascot_state_t *state)
{
    if (ck.mode != CLOCK_MODE_CLASSIC) return false;
    *actor = ck.mascot;
    *rest_y = BOARD_DISPLAY_WIDTH < 800 ? (BOARD_DISPLAY_HEIGHT < 400 ? 96 : 286) : 316;
    *state = BUDDY_MASCOT_SLEEPING;
    return true;
}

static unsigned footer(char *buffer, size_t size, bool chip)
{
    if (!chip && buddy_ui_env()->opened_offline) snprintf(buffer, size, "%s", BT(BT_YOUR_PC_APPS_RETURN_WHEN_IT_RECONNECTS));
    return 0;
}

bool buddy_clock_app_set_photo(uint32_t id, uint8_t *jpeg, size_t length)
{
    if (!jpeg || !length) { free(jpeg); return false; }
    free_decoded_photo();
    free(ck.photo_jpeg);
    ck.photo_jpeg = jpeg;
    ck.photo_jpeg_len = length;
    ck.photo_id = id;
    if (ck.shown && ck.mode == CLOCK_MODE_PHOTO) apply_mode_visibility();
    return true;
}

static void clock_icon(buddy_icon_pen_t *pen)
{
    buddy_icon_box(pen, 17, 19, 66, 66, LV_RADIUS_CIRCLE);
    buddy_icon_line(pen, 50, 52, 50, 32);
    buddy_icon_line(pen, 50, 52, 67, 60);
}

const buddy_app_def_t buddy_clock_app = {
    .id = BUDDY_APP_CLOCK, .key = "clock",
    .name = BT_CLOCK, .short_name = BT_CLOCK, .description = BT_A_QUIETER_VIEW_OF_THE_TIME,
    .sizes = BUDDY_APP_SIZE_ALL, .flags = BUDDY_APP_OFFLINE | BUDDY_APP_FROM_HOME,
    .icon = clock_icon,
    .create = create, .layout = layout, .theme = theme,
    .show = show, .enter = enter, .settle = settle, .update = update,
    .time_changed = time_changed, .weather_changed = weather_changed, .settings = settings,
    .status = status, .mascot = mascot, .crab = crab, .hop = hop, .footer = footer,
};
