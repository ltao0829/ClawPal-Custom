#include "buddy_lyrics_view.h"
#include "buddy_lyrics_font.h"
#include "buddy_theme.h"
#include "buddy_language_fonts.h"
#define BUDDY_LANGUAGE_LVGL
#include "buddy_language.h"
#include "board.h"
#include "esp_heap_caps.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* Each line lights up a little before it is sung: a late line is noticed, an early one isn't. */
#define LEAD_MS 150
/* The reel's slide: quick, and eased so it settles rather than stops. */
#define SLIDE_MS 260
#define TICK_MS 30
/* One line before the current one and the rest after it, as many as fit. */
#define SLOTS 7
#define GAP 12
#define WIDE_GAP 14
#define TRANS_GAP 4
#define OFFSET_STEP_MS 500
#define OFFSET_LIMIT_MS 5000
#define HOLD_LOCAL_MS 3000U
#define TOOLS_COLLAPSE_MS 6500U
#define PANEL_PAD_X 18

static struct {
    lv_obj_t *panel, *heading, *window, *reel, *slots[SLOTS], *trans[SLOTS], *message, *plain;
    lv_obj_t *tools, *minus_btn, *offset_btn, *offset_lbl, *plus_btn, *biling_btn, *biling_lbl;
    lv_timer_t *timer;
    buddy_lyrics_t *lyrics;
    buddy_lyrics_sync_t sync;
    const lv_font_t *font;
    uint8_t *font_buf;
    buddy_lyrics_font_t font_meta;
    bool font_valid;
    lv_font_t dyn_font;
    buddy_music_control_callback_t send;
    char title[192], artist[128];
    int shown;        /* the line lit now: -1 before the first, -2 when the reel must be set again */
    int line_h, trans_h, anchor, width, panel_w, win_h;
    bool open, heading_on, has_trans;
    bool tools_expanded;
    uint32_t tools_expand_tick;
    bool bilingual_on, local_biling_dirty;
    uint32_t local_biling_tick;
    int16_t local_offset_ms;
    bool local_offset_dirty;
    uint32_t local_offset_tick;
    uint32_t plain_id; /* the plain document now in the scroller, 0 for none */
    uint32_t accent;
} lv;

static lv_obj_t *label(lv_obj_t *parent, const lv_font_t *font, uint32_t color)
{
    lv_obj_t *obj = lv_label_create(parent);
    lv_label_set_text(obj, "");
    lv_obj_set_style_text_font(obj, font, 0);
    lv_obj_set_style_text_color(obj, lv_color_hex(color), 0);
    lv_obj_clear_flag(obj, LV_OBJ_FLAG_CLICKABLE);
    return obj;
}

static lv_obj_t *plain_box(lv_obj_t *parent)
{
    lv_obj_t *obj = lv_obj_create(parent);
    lv_obj_remove_style_all(obj);
    lv_obj_clear_flag(obj, LV_OBJ_FLAG_SCROLLABLE | LV_OBJ_FLAG_CLICKABLE);
    return obj;
}

static lv_obj_t *tool_btn(lv_obj_t *parent, int w, int h, const char *text, lv_obj_t **caption, lv_event_cb_t cb, void *ud)
{
    lv_obj_t *btn = plain_box(parent);
    lv_obj_set_size(btn, w, h);
    lv_obj_add_flag(btn, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_set_ext_click_area(btn, 3);
    lv_obj_set_style_radius(btn, buddy_theme_round(LV_RADIUS_CIRCLE), 0);
    lv_obj_set_style_bg_color(btn, lv_color_hex(0x161D2B), 0);
    lv_obj_set_style_bg_opa(btn, LV_OPA_80, 0);
    lv_obj_set_style_border_width(btn, 1, 0);
    lv_obj_set_style_border_color(btn, lv_color_hex(0xFFFFFF), 0);
    lv_obj_set_style_border_opa(btn, LV_OPA_20, 0);
    lv_obj_set_style_bg_color(btn, lv_color_hex(0x283347), LV_STATE_PRESSED);
    lv_obj_t *lbl = label(btn, &buddy_language_font_14, BUDDY_COLOR_TEXT);
    lv_label_set_text(lbl, text);
    lv_obj_center(lbl);
    if (caption) *caption = lbl;
    lv_obj_add_event_cb(btn, cb, LV_EVENT_CLICKED, ud);
    return btn;
}

static void set_text(lv_obj_t *obj, const char *text)
{
    if (strcmp(lv_label_get_text(obj), text) != 0) lv_label_set_text(obj, text);
}

static void show(lv_obj_t *obj, bool visible)
{
    if (!obj) return;
    if (visible) lv_obj_clear_flag(obj, LV_OBJ_FLAG_HIDDEN);
    else lv_obj_add_flag(obj, LV_OBJ_FLAG_HIDDEN);
}

static bool document_ready(void)
{
    return lv.lyrics && lv.lyrics->count && lv.lyrics->id == lv.sync.id &&
           (lv.sync.status == BUDDY_LYRICS_SYNCED || lv.sync.status == BUDDY_LYRICS_PLAIN);
}

static bool doc_has_translations(void)
{
    if (!lv.lyrics) return false;
    for (unsigned i = 0; i < lv.lyrics->count; ++i)
        if (lv.lyrics->lines[i].trans_offset > 0) return true;
    return false;
}

static void layout_tools(void)
{
    if (!lv.tools) return;
    bool wide = BOARD_DISPLAY_WIDTH >= 800;
    int pad_x = wide ? PANEL_PAD_X : 0;
    int x = 0;
    const int btn_h = 32;
    if (lv.tools_expanded) {
        show(lv.minus_btn, true);
        lv_obj_set_size(lv.minus_btn, 40, btn_h);
        lv_obj_set_pos(lv.minus_btn, x, 0);
        x += 40 + 8;
        lv_obj_set_size(lv.offset_btn, 56, btn_h);
        lv_obj_set_pos(lv.offset_btn, x, 0);
        x += 56 + 8;
        show(lv.plus_btn, true);
        lv_obj_set_size(lv.plus_btn, 40, btn_h);
        lv_obj_set_pos(lv.plus_btn, x, 0);
        x += 40;
        if (lv.has_trans) x += 8;
    } else {
        show(lv.minus_btn, false);
        show(lv.plus_btn, false);
        lv_obj_set_size(lv.offset_btn, 56, btn_h);
        lv_obj_set_pos(lv.offset_btn, x, 0);
        x += 56;
        if (lv.has_trans) x += 8;
    }
    if (lv.has_trans) {
        const char *bt = lv.biling_lbl ? lv_label_get_text(lv.biling_lbl) : "";
        lv_coord_t btw = lv_txt_get_width(bt, (uint32_t)strlen(bt), &buddy_language_font_14, 0, LV_TEXT_FLAG_NONE);
        int bw = LV_MAX(40, (int)btw + 16);
        lv_obj_set_size(lv.biling_btn, bw, btn_h);
        lv_obj_set_pos(lv.biling_btn, x, 0);
        x += bw;
    }
    lv_obj_set_size(lv.tools, x, btn_h);
    if (wide) {
        lv_obj_set_pos(lv.tools, lv.panel_w - pad_x - x, 8);
        int head_w = lv.panel_w - 2 * pad_x - x - 12;
        if (head_w < 40) head_w = 40;
        lv_obj_set_width(lv.heading, head_w);
    }
}

static void style_tools(void)
{
    if (!lv.tools) return;
    bool wide = BOARD_DISPLAY_WIDTH >= 800;
    uint32_t accent = lv.accent ? lv.accent : BUDDY_COLOR_ACCENT;
    char buf[16];
    int tenths = lv.local_offset_ms / 100;
    if (tenths == 0) snprintf(buf, sizeof(buf), "0.0s");
    else snprintf(buf, sizeof(buf), "%+.1fs", (double)lv.local_offset_ms / 1000.0);
    set_text(lv.offset_lbl, buf);
    lv_obj_set_style_text_color(lv.offset_lbl, lv_color_hex(lv.local_offset_ms != 0 ? accent : BUDDY_COLOR_MUTED), 0);
    lv_obj_set_style_border_color(lv.offset_btn, lv_color_hex(lv.tools_expanded || lv.local_offset_ms != 0 ? accent : 0xFFFFFF), 0);
    lv_obj_set_style_border_opa(lv.offset_btn, lv.tools_expanded || lv.local_offset_ms != 0 ? LV_OPA_70 : LV_OPA_20, 0);
    show(lv.biling_btn, lv.has_trans);
    if (lv.bilingual_on) {
        lv_obj_set_style_bg_color(lv.biling_btn, lv_color_mix(lv_color_hex(accent), lv_color_hex(0x0B0F18), 72), 0);
        lv_obj_set_style_border_color(lv.biling_btn, lv_color_hex(accent), 0);
        lv_obj_set_style_border_opa(lv.biling_btn, LV_OPA_90, 0);
        lv_obj_set_style_text_color(lv.biling_lbl, lv_color_hex(0xF5F7FA), 0);
    } else {
        lv_obj_set_style_bg_color(lv.biling_btn, lv_color_hex(0x161D2B), 0);
        lv_obj_set_style_border_color(lv.biling_btn, lv_color_hex(0xFFFFFF), 0);
        lv_obj_set_style_border_opa(lv.biling_btn, LV_OPA_20, 0);
        lv_obj_set_style_text_color(lv.biling_lbl, lv_color_hex(BUDDY_COLOR_MUTED), 0);
    }
    layout_tools();
    show(lv.tools, wide && document_ready() && lv.lyrics && lv.lyrics->synced);
}

/* A line's words; a pause, an unreadable line and the wait before the first are a music note. */
static const char *line_text(int index)
{
    if (!lv.lyrics || index < -1 || index >= (int)lv.lyrics->count) return "";
    if (index == -1) return LV_SYMBOL_AUDIO;
    const buddy_lyric_line_t *line = &lv.lyrics->lines[index];
    const char *text = lv.lyrics->text + line->offset;
    return line->missing || !text[0] ? LV_SYMBOL_AUDIO : text;
}

static const char *line_trans(int index)
{
    if (!lv.bilingual_on || !lv.lyrics || index < 0 || index >= (int)lv.lyrics->count) return "";
    const buddy_lyric_line_t *line = &lv.lyrics->lines[index];
    if (line->missing || line->trans_offset == 0) return "";
    return lv.lyrics->text + line->trans_offset;
}

/* Where the song is now on this display's clock, counting on from the PC's reference point.
 * sync.position_ms already includes sync.offset_ms; apply only the local delta to avoid doubling. */
static uint32_t position_now(void)
{
    if (!lv.sync.anchor) return 0;
    int64_t position = (int64_t)lv.sync.position_ms + (int64_t)(lv.local_offset_ms - lv.sync.offset_ms);
    if (lv.sync.playing) position += (int32_t)(lv_tick_get() - lv.sync.at_ms);
    return position < 0 ? 0 : position > BUDDY_LYRICS_MAX_MS ? BUDDY_LYRICS_MAX_MS : (uint32_t)position;
}

/* The last line whose time has come, or -1 before the first. */
static int line_at(uint32_t ms)
{
    int low = 0, high = (int)lv.lyrics->count - 1, found = -1;
    while (low <= high) {
        int middle = (low + high) / 2;
        if (lv.lyrics->lines[middle].time_ms <= ms) { found = middle; low = middle + 1; }
        else high = middle - 1;
    }
    return found;
}

static bool dyn_get_glyph_dsc(const lv_font_t *font, lv_font_glyph_dsc_t *dsc_out, uint32_t letter, uint32_t letter_next)
{
    (void)letter_next;
    if (!lv.font_valid) return false;
    buddy_lyrics_font_glyph_t g;
    if (!buddy_lyrics_font_find(&lv.font_meta, letter, &g, NULL)) return false;
    dsc_out->resolved_font = font;
    dsc_out->adv_w = g.adv_w;
    dsc_out->box_w = g.box_w;
    dsc_out->box_h = g.box_h;
    dsc_out->ofs_x = g.ofs_x;
    dsc_out->ofs_y = g.ofs_y;
    dsc_out->bpp = 4;
    dsc_out->is_placeholder = 0;
    return true;
}

static const uint8_t *dyn_get_glyph_bitmap(const lv_font_t *font, uint32_t letter)
{
    (void)font;
    if (!lv.font_valid) return NULL;
    buddy_lyrics_font_glyph_t g;
    const uint8_t *bmp = NULL;
    if (!buddy_lyrics_font_find(&lv.font_meta, letter, &g, &bmp)) return NULL;
    return bmp;
}

static const lv_font_t *active_line_font(void)
{
    if (BOARD_DISPLAY_WIDTH >= 800 && lv.font_valid && lv.lyrics && lv.font_meta.doc_id == lv.lyrics->id)
        return &lv.dyn_font;
    return lv.font;
}

static const lv_font_t *context_line_font(void)
{
    return BOARD_DISPLAY_WIDTH >= 800 ? &buddy_language_font_20 : lv.font;
}

static const lv_font_t *active_trans_font(void)
{
    return BOARD_DISPLAY_WIDTH >= 800 ? &buddy_language_font_20 : &buddy_language_font_16;
}

static const lv_font_t *context_trans_font(void)
{
    return &buddy_language_font_16;
}

/* A line takes one or two rows of type; longer ones end with dots. Translation adds one row.
 * On wide screens, the active line always gets up to two rows even with translation enabled. */
static int line_height(const char *text, const char *trans, bool active, int *out_main_h)
{
    bool wide = BOARD_DISPLAY_WIDTH >= 800;
    const lv_font_t *font = active ? active_line_font() : context_line_font();
    const lv_font_t *tfont = active ? active_trans_font() : context_trans_font();
    int single_h = lv_font_get_line_height(font);
    int trans_h = lv_font_get_line_height(tfont);
    bool has_trans = trans && trans[0];
    int main_h;
    if (!active && has_trans) {
        main_h = single_h;
    } else if (active && wide && has_trans) {
        lv_point_t size;
        lv_txt_get_size(&size, text, font, 0, 4, lv.width, LV_TEXT_FLAG_NONE);
        main_h = size.y <= single_h ? single_h : 2 * single_h + 4;
    } else if (has_trans) {
        main_h = single_h;
    } else {
        lv_point_t size;
        lv_txt_get_size(&size, text, font, 0, 4, lv.width, LV_TEXT_FLAG_NONE);
        main_h = size.y <= single_h ? single_h : 2 * single_h + 4;
    }
    if (out_main_h) *out_main_h = main_h;
    return has_trans ? main_h + TRANS_GAP + trans_h : main_h;
}

/* Lays the reel out around line `index`, the current one at the anchor. Returns where line
 * `index + 1` sits, which is how far the reel slides when it comes. */
static int arrange(int index)
{
    bool wide = BOARD_DISPLAY_WIDTH >= 800;
    int gap = wide ? WIDE_GAP : GAP;
    const lv_font_t *afont = active_line_font();
    const lv_font_t *cfont = context_line_font();
    const lv_font_t *atfont = active_trans_font();
    const lv_font_t *ctfont = context_trans_font();
    int main_h[SLOTS], heights[SLOTS], y[SLOTS];
    for (int r = 0; r < SLOTS; ++r) {
        int idx = index - 1 + r;
        heights[r] = line_height(line_text(idx), line_trans(idx), r == 1, &main_h[r]);
    }
    int anchor = lv.anchor;
    if (wide && lv.win_h >= 200) {
        int target = lv.win_h / 3 - heights[1] / 2;
        int min_y = heights[0] + gap;
        anchor = LV_MAX(min_y, target);
        if (anchor + heights[1] > lv.win_h - 4)
            anchor = LV_MAX(2, lv.win_h - heights[1] - 4);
    }
    y[1] = anchor;
    y[0] = y[1] - gap - heights[0];
    for (int r = 2; r < SLOTS; ++r) y[r] = y[r - 1] + heights[r - 1] + gap;
    static const lv_opa_t fade_compact[SLOTS] = { LV_OPA_30, LV_OPA_COVER, LV_OPA_70, LV_OPA_40, LV_OPA_20, LV_OPA_10, LV_OPA_TRANSP };
    static const lv_opa_t fade_wide[SLOTS] = { LV_OPA_30, LV_OPA_COVER, LV_OPA_50, LV_OPA_30, LV_OPA_10, LV_OPA_TRANSP, LV_OPA_TRANSP };
    static const lv_opa_t tfade_compact[SLOTS] = { LV_OPA_20, LV_OPA_90, LV_OPA_50, LV_OPA_30, LV_OPA_10, LV_OPA_TRANSP, LV_OPA_TRANSP };
    static const lv_opa_t tfade_wide[SLOTS] = { LV_OPA_20, LV_OPA_90, LV_OPA_40, LV_OPA_20, LV_OPA_TRANSP, LV_OPA_TRANSP, LV_OPA_TRANSP };
    const lv_opa_t *fade = wide ? fade_wide : fade_compact;
    const lv_opa_t *tfade = wide ? tfade_wide : tfade_compact;
    uint32_t accent = lv.accent ? lv.accent : BUDDY_COLOR_ACCENT;
    for (int r = 0; r < SLOTS; ++r) {
        int idx = index - 1 + r;
        const char *words = line_text(idx);
        const char *trans = line_trans(idx);
        bool active = (r == 1);
        const lv_font_t *slot_font = active ? afont : cfont;
        const lv_font_t *tr_font = active ? atfont : ctfont;
        lv_obj_t *slot = lv.slots[r];
        lv_obj_t *tlbl = lv.trans[r];
        if (lv_obj_get_style_text_font(slot, 0) != slot_font)
            lv_obj_set_style_text_font(slot, slot_font, 0);
        set_text(slot, words);
        lv_obj_set_pos(slot, 0, y[r]);
        lv_obj_set_size(slot, lv.width, main_h[r]);
        lv_obj_set_style_text_color(slot, lv_color_hex(active ? (wide ? 0xFFFFFF : 0xF5F7FA) : BUDDY_COLOR_MUTED), 0);
        lv_obj_set_style_text_opa(slot, fade[r], 0);
        if (trans && trans[0]) {
            if (lv_obj_get_style_text_font(tlbl, 0) != tr_font)
                lv_obj_set_style_text_font(tlbl, tr_font, 0);
            set_text(tlbl, trans);
            lv_obj_set_pos(tlbl, 0, y[r] + main_h[r] + TRANS_GAP);
            lv_obj_set_size(tlbl, lv.width, lv_font_get_line_height(tr_font));
            lv_obj_set_style_text_color(tlbl, lv_color_hex(active ? accent : BUDDY_COLOR_MUTED), 0);
            lv_obj_set_style_text_opa(tlbl, tfade[r], 0);
            show(tlbl, true);
        } else {
            show(tlbl, false);
        }
    }
    return y[2] - y[1];
}

static void slide(void *obj, int32_t value) { lv_obj_set_style_translate_y(obj, (lv_coord_t)value, 0); }

static void glide(int from)
{
    uint32_t time = SLIDE_MS * buddy_theme.motion_pct / 100U;
    lv_anim_del(lv.reel, slide);
    if (!time || !from) { lv_obj_set_style_translate_y(lv.reel, 0, 0); return; }
    lv_obj_set_style_translate_y(lv.reel, (lv_coord_t)from, 0);
    lv_anim_t anim;
    lv_anim_init(&anim);
    lv_anim_set_var(&anim, lv.reel);
    lv_anim_set_exec_cb(&anim, slide);
    lv_anim_set_values(&anim, from, 0);
    lv_anim_set_time(&anim, time);
    lv_anim_set_path_cb(&anim, lv_anim_path_ease_out);
    lv_anim_start(&anim);
}

static void draw_synced(bool animate)
{
    int index = line_at(position_now() + LEAD_MS);
    if (index == lv.shown) return;
    int previous = lv.shown;
    lv.shown = index;
    int step = arrange(index);
    int from = !animate || previous == -2 ? 0 : index == previous + 1 ? step : index > previous ? lv.line_h : -lv.line_h;
    glide(from);
}

static void tick(lv_timer_t *timer)
{
    (void)timer;
    if (lv.tools_expanded && lv_tick_elaps(lv.tools_expand_tick) >= TOOLS_COLLAPSE_MS) {
        lv.tools_expanded = false;
        style_tools();
    }
    if (lv.open && document_ready() && lv.lyrics->synced) draw_synced(true);
}

static void offset_clicked(lv_event_t *event)
{
    int delta = (int)(intptr_t)lv_event_get_user_data(event);
    if (delta == 0 && !lv.tools_expanded) {
        lv.tools_expanded = true;
        lv.tools_expand_tick = lv_tick_get();
        style_tools();
        return;
    }
    lv.tools_expanded = true;
    lv.tools_expand_tick = lv_tick_get();
    int next = delta == 0 ? 0 : (int)lv.local_offset_ms + delta;
    if (next < -OFFSET_LIMIT_MS) next = -OFFSET_LIMIT_MS;
    if (next > OFFSET_LIMIT_MS) next = OFFSET_LIMIT_MS;
    lv.local_offset_ms = (int16_t)next;
    lv.local_offset_dirty = true;
    lv.local_offset_tick = lv_tick_get();
    lv.shown = -2;
    style_tools();
    if (document_ready() && lv.lyrics->synced) draw_synced(false);
    if (lv.send) lv.send("lyrics_offset", (uint32_t)(next + OFFSET_LIMIT_MS));
}

static void bilingual_clicked(lv_event_t *event)
{
    (void)event;
    lv.bilingual_on = !lv.bilingual_on;
    lv.local_biling_dirty = true;
    lv.local_biling_tick = lv_tick_get();
    lv.shown = -2;
    lv.plain_id = 0;
    style_tools();
    if (document_ready() && lv.lyrics->synced) draw_synced(false);
    if (lv.send) lv.send("lyrics_bilingual", lv.bilingual_on ? 1U : 0U);
}

/* Plain lyrics: every line at once, in a column the finger scrolls. */
static void fill_plain(void)
{
    if (lv.plain_id == lv.lyrics->id) return;
    lv.plain_id = lv.lyrics->id;
    size_t size = 1;
    for (unsigned i = 0; i < lv.lyrics->count; ++i) {
        size += strlen(lv.lyrics->text + lv.lyrics->lines[i].offset) + 8;
        if (lv.bilingual_on && lv.lyrics->lines[i].trans_offset)
            size += strlen(lv.lyrics->text + lv.lyrics->lines[i].trans_offset) + 4;
    }
    char *text = heap_caps_malloc(size, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (!text) text = malloc(size);
    if (!text) return;
    size_t used = 0;
    for (unsigned i = 0; i < lv.lyrics->count; ++i) {
        const buddy_lyric_line_t *line = &lv.lyrics->lines[i];
        const char *words = line->missing ? LV_SYMBOL_AUDIO : lv.lyrics->text + line->offset;
        size_t length = strlen(words);
        memcpy(text + used, words, length);
        used += length;
        if (lv.bilingual_on && !line->missing && line->trans_offset) {
            const char *trans = lv.lyrics->text + line->trans_offset;
            size_t tlen = strlen(trans);
            if (tlen) {
                text[used++] = '\n';
                memcpy(text + used, trans, tlen);
                used += tlen;
            }
        }
        if (i + 1 < lv.lyrics->count) text[used++] = '\n';
    }
    text[used] = 0;
    lv_label_set_text(lv.plain, text);
    free(text);
    lv_obj_scroll_to_y(lv.window, 0, LV_ANIM_OFF);
}

static void refresh(void)
{
    if (!lv.panel) return;
    bool ready = document_ready(), plain = ready && !lv.lyrics->synced, synced = ready && lv.lyrics->synced;
    show(lv.reel, synced);
    show(lv.plain, plain);
    show(lv.message, !ready);
    if (plain) {
        lv_obj_add_flag(lv.window, LV_OBJ_FLAG_SCROLLABLE | LV_OBJ_FLAG_CLICKABLE);
        fill_plain();
    } else {
        lv_obj_clear_flag(lv.window, LV_OBJ_FLAG_SCROLLABLE | LV_OBJ_FLAG_CLICKABLE);
        lv_obj_scroll_to_y(lv.window, 0, LV_ANIM_OFF);
        lv.plain_id = 0;
    }
    char heading[352];
    if (plain) snprintf(heading, sizeof(heading), "%s", BT(BT_LYRICS_NOT_SYNCED));
    else if (lv.artist[0]) snprintf(heading, sizeof(heading), "%s  \xC2\xB7  %s", lv.title, lv.artist);
    else snprintf(heading, sizeof(heading), "%s", lv.title);
    set_text(lv.heading, heading);
    style_tools();
    if (!ready) {
        lv.shown = -2;
        set_text(lv.message, lv.sync.status == BUDDY_LYRICS_NONE ? BT(BT_NO_LYRICS_FOUND) :
            lv.sync.status == BUDDY_LYRICS_INSTRUMENTAL ? BT(BT_LYRICS_INSTRUMENTAL) :
            lv.sync.status == BUDDY_LYRICS_UNSUPPORTED ? BT(BT_LYRICS_UNSUPPORTED) :
            lv.sync.status == BUDDY_LYRICS_UNAVAILABLE ? BT(BT_LYRICS_UNAVAILABLE) : BT(BT_LOOKING_FOR_LYRICS));
    } else if (synced) draw_synced(lv.open);
}

void buddy_lyrics_view_create(lv_obj_t *page)
{
    lv.shown = -2;
    lv.accent = BUDDY_COLOR_ACCENT;
    lv.font = &buddy_language_font_24_dynamic;
    lv.dyn_font = (lv_font_t){
        .get_glyph_dsc = dyn_get_glyph_dsc,
        .get_glyph_bitmap = dyn_get_glyph_bitmap,
        .line_height = 38,
        .base_line = 8,
        .subpx = LV_FONT_SUBPX_NONE,
        .underline_position = -2,
        .underline_thickness = 2,
        .dsc = NULL,
        .fallback = &buddy_language_font_32,
        .user_data = NULL,
    };
    lv.trans_h = lv_font_get_line_height(&buddy_language_font_16);
    lv.bilingual_on = true;
    lv.panel = plain_box(page);
    lv_obj_add_flag(lv.panel, LV_OBJ_FLAG_HIDDEN);
    if (BOARD_DISPLAY_WIDTH >= 800) {
        lv_obj_set_style_bg_color(lv.panel, lv_color_hex(0x0A0E16), 0);
        lv_obj_set_style_bg_opa(lv.panel, LV_OPA_40, 0);
        lv_obj_set_style_radius(lv.panel, 16, 0);
        lv_obj_set_style_border_width(lv.panel, 1, 0);
        lv_obj_set_style_border_color(lv.panel, lv_color_hex(0xFFFFFF), 0);
        lv_obj_set_style_border_opa(lv.panel, LV_OPA_10, 0);
        lv_obj_set_style_clip_corner(lv.panel, true, 0);
    }
    lv.heading = label(lv.panel, &buddy_language_font_16, BUDDY_COLOR_MUTED);
    lv_label_set_long_mode(lv.heading, LV_LABEL_LONG_DOT);
    /* Collapsible quick controls: [0.0s] [译] collapsed; [-0.5 | 0.0s | +0.5] [译] expanded. */
    lv.tools = plain_box(lv.panel);
    lv.minus_btn = tool_btn(lv.tools, 38, 26, "-0.5", NULL, offset_clicked, (void *)(intptr_t)-OFFSET_STEP_MS);
    lv.offset_btn = tool_btn(lv.tools, 54, 26, "0.0s", &lv.offset_lbl, offset_clicked, (void *)(intptr_t)0);
    lv.plus_btn = tool_btn(lv.tools, 38, 26, "+0.5", NULL, offset_clicked, (void *)(intptr_t)OFFSET_STEP_MS);
    lv.biling_btn = tool_btn(lv.tools, 34, 26, BT(BT_LYRICS_BILINGUAL_BTN), &lv.biling_lbl, bilingual_clicked, NULL);
    lv_obj_set_size(lv.tools, 94, 26);

    lv.window = plain_box(lv.panel);
    lv_obj_add_flag(lv.window, LV_OBJ_FLAG_SCROLL_CHAIN_VER);
    lv_obj_set_scroll_dir(lv.window, LV_DIR_VER);
    lv_obj_set_scrollbar_mode(lv.window, LV_SCROLLBAR_MODE_ACTIVE);
    lv.reel = plain_box(lv.window);
    for (int r = 0; r < SLOTS; ++r) {
        lv.slots[r] = label(lv.reel, lv.font, BUDDY_COLOR_MUTED);
        lv_label_set_long_mode(lv.slots[r], LV_LABEL_LONG_DOT);
        lv_obj_set_style_text_line_space(lv.slots[r], 4, 0);
        lv.trans[r] = label(lv.reel, &buddy_language_font_16, BUDDY_COLOR_MUTED);
        lv_label_set_long_mode(lv.trans[r], LV_LABEL_LONG_DOT);
        show(lv.trans[r], false);
    }
    lv.message = label(lv.window, &buddy_language_font_24, BUDDY_COLOR_MUTED);
    lv_label_set_long_mode(lv.message, LV_LABEL_LONG_WRAP);
    lv_obj_set_style_text_align(lv.message, LV_TEXT_ALIGN_CENTER, 0);
    lv.plain = label(lv.window, &buddy_language_font_20, BUDDY_COLOR_TEXT);
    lv_label_set_long_mode(lv.plain, LV_LABEL_LONG_WRAP);
    lv_obj_set_style_text_line_space(lv.plain, 6, 0);
    show(lv.plain, false);
    show(lv.reel, false);
}

void buddy_lyrics_view_place(int x, int y, int width, int height, const lv_font_t *font, bool heading)
{
    if (!lv.panel) return;
    bool wide = BOARD_DISPLAY_WIDTH >= 800;
    int pad_x = wide ? PANEL_PAD_X : 0;
    const lv_font_t *small = wide ? &buddy_language_font_16 : &buddy_language_font_14;
    lv.font = font;
    lv.heading_on = heading;
    lv.panel_w = width;
    lv.width = width - 2 * pad_x;
    if (lv.width < 40) lv.width = width;
    lv_obj_set_pos(lv.panel, x, y);
    lv_obj_set_size(lv.panel, width, height);
    int top_h = wide ? 40 : (heading ? LV_MAX(lv_font_get_line_height(small), 26) + 6 : 0);
    show(lv.heading, heading);
    lv_obj_set_style_text_font(lv.heading, small, 0);
    lv_obj_set_pos(lv.heading, pad_x, wide ? (10 + (26 - lv_font_get_line_height(small)) / 2) : (heading ? (top_h - 6 - lv_font_get_line_height(small)) / 2 : 0));
    lv_obj_set_size(lv.heading, lv.width, lv_font_get_line_height(small));
    int win_h = height - top_h - (wide ? 10 : 0);
    if (win_h < 40) win_h = height - top_h;
    lv.win_h = win_h;
    lv_obj_set_pos(lv.window, pad_x, top_h);
    lv_obj_set_size(lv.window, lv.width, win_h);
    lv_obj_set_size(lv.reel, lv.width, win_h);
    for (int r = 0; r < SLOTS; ++r) lv_obj_set_style_text_font(lv.slots[r], font, 0);
    buddy_theme_type(lv.reel);
    lv.font = lv_obj_get_style_text_font(lv.slots[0], 0);
    lv.line_h = lv_font_get_line_height(lv.font);
    lv.trans_h = lv_font_get_line_height(&buddy_language_font_16);
    lv.anchor = win_h >= 4 * lv.line_h ? LV_MAX(lv.line_h + GAP, win_h / 3 - lv.line_h / 2) : 2;
    const lv_font_t *message = wide ? &buddy_language_font_20 : BOARD_DISPLAY_HEIGHT < 400 ? &buddy_language_font_16 : &buddy_language_font_20;
    lv_obj_set_style_text_font(lv.message, message, 0);
    lv_obj_set_pos(lv.message, 0, win_h > 60 ? (win_h - 40) / 3 : 0);
    lv_obj_set_width(lv.message, lv.width);
    lv_obj_set_style_text_font(lv.plain, wide ? &buddy_language_font_20 : BOARD_DISPLAY_HEIGHT < 400 ? &buddy_language_font_14 : &buddy_language_font_16, 0);
    lv_obj_set_pos(lv.plain, 0, 0);
    lv_obj_set_width(lv.plain, lv.width - 8);
    lv.shown = -2;
    lv.plain_id = 0;
    style_tools();
    refresh();
}

void buddy_lyrics_view_set_document(buddy_lyrics_t *lyrics)
{
    free(lv.lyrics);
    lv.lyrics = lyrics;
    lv.has_trans = doc_has_translations();
    lv.shown = -2;
    lv.plain_id = 0;
    refresh();
}

void buddy_lyrics_view_set_font(uint8_t *data, size_t size)
{
    if (!data) return;
    buddy_lyrics_font_t parsed;
    if (!buddy_lyrics_font_parse(data, size, &parsed)) {
        free(data);
        return;
    }
    /* Detach any active slot from the dynamic font before freeing the old PSRAM buffer. */
    if (lv.panel) {
        for (int r = 0; r < SLOTS; ++r) {
            if (lv.slots[r] && lv_obj_get_style_text_font(lv.slots[r], 0) == &lv.dyn_font)
                lv_obj_set_style_text_font(lv.slots[r], lv.font, 0);
        }
    }
    lv.font_valid = false;
    free(lv.font_buf);
    lv.font_buf = data;
    lv.font_meta = parsed;
    lv.font_meta.raw = lv.font_buf;
    lv.dyn_font.line_height = parsed.line_height;
    lv.dyn_font.base_line = parsed.base_line;
    lv.font_valid = true;
    lv.shown = -2;
    if (lv.open && document_ready() && lv.lyrics && lv.lyrics->synced) {
        draw_synced(false);
        if (lv.panel) lv_obj_invalidate(lv.panel);
    }
}

void buddy_lyrics_view_update(const buddy_lyrics_sync_t *sync, const char *title, const char *artist)
{
    bool changed = sync->id != lv.sync.id || sync->status != lv.sync.status || sync->anchor != lv.sync.anchor ||
                   sync->offset_ms != lv.sync.offset_ms || sync->bilingual != lv.sync.bilingual ||
                   strcmp(title, lv.title) != 0 || strcmp(artist, lv.artist) != 0;
    if (sync->id != lv.sync.id) {
        lv.shown = -2;
        lv.local_offset_dirty = false;
    }
    lv.sync = *sync;
    if (lv.local_offset_dirty) {
        if (sync->offset_ms == lv.local_offset_ms || lv_tick_elaps(lv.local_offset_tick) >= HOLD_LOCAL_MS)
            lv.local_offset_dirty = false;
    } else {
        lv.local_offset_ms = sync->offset_ms;
    }
    if (lv.local_biling_dirty) {
        if (sync->bilingual == lv.bilingual_on || lv_tick_elaps(lv.local_biling_tick) >= HOLD_LOCAL_MS)
            lv.local_biling_dirty = false;
    } else {
        lv.bilingual_on = sync->bilingual;
    }
    snprintf(lv.title, sizeof(lv.title), "%s", title);
    snprintf(lv.artist, sizeof(lv.artist), "%s", artist);
    if (changed) refresh();
}

void buddy_lyrics_view_set_open(bool open)
{
    if (!lv.panel || open == lv.open) return;
    lv.open = open;
    show(lv.panel, open);
    if (open && !lv.timer) lv.timer = lv_timer_create(tick, TICK_MS, NULL);
    if (lv.timer) {
        if (open) lv_timer_resume(lv.timer);
        else lv_timer_pause(lv.timer);
    }
    lv.shown = -2;
    refresh();
}

void buddy_lyrics_view_set_visible(bool visible)
{
    if (!lv.timer) return;
    if (visible && lv.open) {
        lv_timer_resume(lv.timer);
        if (document_ready() && lv.sync.status == BUDDY_LYRICS_SYNCED) {
            lv.shown = -2;
            draw_synced(false);
        }
    } else {
        lv_timer_pause(lv.timer);
    }
}

bool buddy_lyrics_view_is_open(void) { return lv.open; }
bool buddy_lyrics_view_ready(void) { return document_ready(); }
void buddy_lyrics_view_set_control(buddy_music_control_callback_t send) { lv.send = send; }
void buddy_lyrics_view_set_accent(uint32_t accent)
{
    if (!accent || accent == lv.accent) return;
    lv.accent = accent;
    style_tools();
    if (lv.open && document_ready() && lv.lyrics && lv.lyrics->synced) {
        lv.shown = -2;
        draw_synced(false);
    }
}
