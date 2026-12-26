/* Hosts & Wi-Fi manager: opened directly from the status bar Wi-Fi/connection badge.
 * Manages up to 4 paired PC hosts (manual switch + 6-digit wireless PIN pairing) and
 * up to 4 saved Wi-Fi networks (switch + manual Setup AP + SRun4K campus portal status). */
#include "buddy_hosts_app.h"
#include "buddy_profiles.h"
#include "buddy_network.h"
#include "buddy_pair.h"
#include "buddy_srun_portal.h"
#include "buddy_ui_kit.h"
#include "buddy_theme.h"
#include "buddy_language_fonts.h"
#include "board.h"

#include <stdio.h>
#include <string.h>

#define C_BG      BUDDY_COLOR_BG
#define C_SURFACE BUDDY_COLOR_SURFACE
#define C_PRESSED BUDDY_COLOR_PRESSED
#define C_TEXT    BUDDY_COLOR_TEXT
#define C_MUTED   BUDDY_COLOR_MUTED
#define C_RULE    BUDDY_COLOR_RULE
#define C_ACCENT  BUDDY_COLOR_ACCENT
#define C_WARN    BUDDY_COLOR_WARNING

static struct {
    lv_obj_t *page;
    lv_obj_t *ip_label;
    lv_obj_t *portal_bar, *portal_text, *portal_btn;
    lv_obj_t *host_head, *pair_btn;
    lv_obj_t *wifi_head, *add_wifi_btn;

    lv_obj_t *host_cards[BUDDY_MAX_HOST_SLOTS];
    lv_obj_t *host_names[BUDDY_MAX_HOST_SLOTS];
    lv_obj_t *host_subs[BUDDY_MAX_HOST_SLOTS];
    lv_obj_t *host_del[BUDDY_MAX_HOST_SLOTS];

    lv_obj_t *wifi_cards[BUDDY_MAX_WIFI_SLOTS];
    lv_obj_t *wifi_names[BUDDY_MAX_WIFI_SLOTS];
    lv_obj_t *wifi_subs[BUDDY_MAX_WIFI_SLOTS];
    lv_obj_t *wifi_badges[BUDDY_MAX_WIFI_SLOTS];
    lv_obj_t *wifi_del[BUDDY_MAX_WIFI_SLOTS];

    lv_obj_t *pin_modal, *pin_digits, *pin_meta, *pin_bar;
    lv_obj_t *ap_modal, *ap_ssid, *ap_pass, *ap_status;
    lv_obj_t *toast;
    uint32_t toast_until;
    bool shown;
} ui_h;

static void refresh(void);

static void show_toast(const char *msg)
{
    if (!ui_h.toast) return;
    kit_set_label(ui_h.toast, msg);
    kit_visible(ui_h.toast, true);
    ui_h.toast_until = lv_tick_get() + 3000;
}

static void host_card_clicked(lv_event_t *e)
{
    int slot = (int)(intptr_t)lv_event_get_user_data(e);
    buddy_profiles_t p;
    buddy_profiles_get(&p);
    if (slot < 0 || slot >= BUDDY_MAX_HOST_SLOTS || !p.hosts[slot].used) return;
    if (p.active_host == slot) return;
    if (buddy_network_switch_host(slot)) show_toast("正在切换到所选电脑...");
    refresh();
}

static void host_del_clicked(lv_event_t *e)
{
    int slot = (int)(intptr_t)lv_event_get_user_data(e);
    if (!buddy_network_delete_host(slot)) {
        show_toast("至少保留一台已配对电脑");
        return;
    }
    show_toast("已删除主机");
    refresh();
}

static void wifi_card_clicked(lv_event_t *e)
{
    int slot = (int)(intptr_t)lv_event_get_user_data(e);
    buddy_profiles_t p;
    buddy_profiles_get(&p);
    if (slot < 0 || slot >= BUDDY_MAX_WIFI_SLOTS || !p.wifi[slot].used) return;
    if (buddy_network_switch_wifi(slot)) show_toast("正在切换 Wi-Fi...");
    refresh();
}

static void wifi_del_clicked(lv_event_t *e)
{
    int slot = (int)(intptr_t)lv_event_get_user_data(e);
    if (buddy_network_delete_wifi(slot)) show_toast("已删除 Wi-Fi");
    refresh();
}

static void pair_btn_clicked(lv_event_t *e)
{
    (void)e;
    buddy_profiles_t p;
    buddy_profiles_get(&p);
    if (buddy_profiles_host_count(&p) >= BUDDY_MAX_HOST_SLOTS) {
        show_toast("主机已满(4/4)，请先删除");
        return;
    }
    char pin[7];
    if (!buddy_pair_start(pin)) {
        show_toast("配对启动失败");
        return;
    }
    refresh();
}

static void pair_cancel_clicked(lv_event_t *e)
{
    (void)e;
    buddy_pair_cancel();
    refresh();
}

static void add_wifi_clicked(lv_event_t *e)
{
    (void)e;
    char s[33], pw[65];
    if (buddy_network_open_setup_ap(s, pw)) {
        kit_set_label(ui_h.ap_ssid, "正在扫描并开启热点...");
        kit_set_label(ui_h.ap_pass, "请稍候 1-2 秒");
        kit_visible(ui_h.ap_modal, true);
        lv_obj_move_foreground(ui_h.ap_modal);
    } else {
        show_toast("配网热点启动失败");
    }
}

static void ap_close_clicked(lv_event_t *e)
{
    (void)e;
    buddy_network_close_setup_ap();
    kit_visible(ui_h.ap_modal, false);
    refresh();
}

static void portal_relogin_clicked(lv_event_t *e)
{
    (void)e;
    buddy_network_trigger_portal();
    show_toast("正在重新登录校园网...");
    refresh();
}

static lv_obj_t *make_pill_btn(lv_obj_t *parent, const char *text, int x, int y, int w, int h, bool accent, lv_event_cb_t cb, void *ud)
{
    lv_obj_t *b = kit_box(parent, x, y, w, h);
    lv_obj_add_flag(b, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_set_style_bg_color(b, kit_color(accent ? C_ACCENT : C_SURFACE), 0);
    lv_obj_set_style_bg_opa(b, LV_OPA_COVER, 0);
    lv_obj_set_style_bg_color(b, kit_color(C_PRESSED), LV_STATE_PRESSED);
    lv_obj_set_style_border_width(b, accent ? 0 : 1, 0);
    lv_obj_set_style_border_color(b, kit_color(C_RULE), 0);
    lv_obj_set_style_radius(b, buddy_theme_round(LV_RADIUS_CIRCLE), 0);
    lv_obj_t *lbl = kit_text(b, text, 0, (h - 20) / 2, w, &buddy_language_font_14, accent ? C_BG : C_TEXT);
    lv_obj_set_style_text_align(lbl, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_add_event_cb(b, cb, LV_EVENT_CLICKED, ud);
    return b;
}

static void create_slot_cards(lv_obj_t *parent, int col_x, bool is_host)
{
    for (int i = 0; i < 4; ++i) {
        int y = 104 + i * 74;
        lv_obj_t *card = kit_box(parent, col_x, y, 364, 66);
        lv_obj_add_flag(card, LV_OBJ_FLAG_CLICKABLE);
        lv_obj_set_style_bg_color(card, kit_color(C_SURFACE), 0);
        lv_obj_set_style_bg_opa(card, LV_OPA_COVER, 0);
        lv_obj_set_style_bg_color(card, kit_color(C_PRESSED), LV_STATE_PRESSED);
        lv_obj_set_style_radius(card, buddy_theme_round(12), 0);
        lv_obj_set_style_border_width(card, 1, 0);
        lv_obj_set_style_border_color(card, kit_color(C_RULE), 0);
        lv_obj_add_event_cb(card, is_host ? host_card_clicked : wifi_card_clicked, LV_EVENT_CLICKED, (void *)(intptr_t)i);

        lv_obj_t *name = kit_text(card, "", 16, 11, 240, &buddy_language_font_20, C_TEXT);
        lv_obj_t *sub = kit_text(card, "", 16, 38, 286, &buddy_language_font_14, C_MUTED);
        lv_obj_t *del = make_pill_btn(card, "x", 312, 16, 36, 34, false,
                                      is_host ? host_del_clicked : wifi_del_clicked, (void *)(intptr_t)i);
        if (is_host) {
            ui_h.host_cards[i] = card;
            ui_h.host_names[i] = name;
            ui_h.host_subs[i] = sub;
            ui_h.host_del[i] = del;
        } else {
            lv_obj_t *badge = kit_box(card, 238, 12, 62, 22);
            lv_obj_set_style_bg_color(badge, kit_color(C_ACCENT), 0);
            lv_obj_set_style_bg_opa(badge, LV_OPA_20, 0);
            lv_obj_set_style_radius(badge, buddy_theme_round(6), 0);
            lv_obj_t *bt = kit_text(badge, "校园网", 0, 2, 62, &buddy_language_font_14, C_ACCENT);
            lv_obj_set_style_text_align(bt, LV_TEXT_ALIGN_CENTER, 0);
            lv_obj_add_flag(badge, LV_OBJ_FLAG_HIDDEN);
            ui_h.wifi_cards[i] = card;
            ui_h.wifi_names[i] = name;
            ui_h.wifi_subs[i] = sub;
            ui_h.wifi_badges[i] = badge;
            ui_h.wifi_del[i] = del;
        }
    }
}

static lv_obj_t *create(lv_obj_t *screen)
{
    ui_h.page = kit_box(screen, 0, 0, BOARD_DISPLAY_WIDTH, BOARD_DISPLAY_HEIGHT - 44);
    lv_obj_set_style_bg_color(ui_h.page, kit_color(C_BG), 0);
    lv_obj_set_style_bg_opa(ui_h.page, LV_OPA_COVER, 0);

    kit_text(ui_h.page, "连接与主机", 24, 14, 210, &buddy_language_font_24, C_TEXT);
    ui_h.ip_label = kit_text(ui_h.page, "", 232, 22, 220, &buddy_language_font_14, C_MUTED);

    /* SRun4K campus portal compact bar on the top right (visible when active Wi-Fi enables it). */
    ui_h.portal_bar = kit_box(ui_h.page, 456, 12, 320, 36);
    lv_obj_set_style_bg_color(ui_h.portal_bar, kit_color(C_SURFACE), 0);
    lv_obj_set_style_bg_opa(ui_h.portal_bar, LV_OPA_COVER, 0);
    lv_obj_set_style_radius(ui_h.portal_bar, buddy_theme_round(LV_RADIUS_CIRCLE), 0);
    ui_h.portal_text = kit_text(ui_h.portal_bar, "校园网: 未登录", 14, 9, 222, &buddy_language_font_14, C_TEXT);
    ui_h.portal_btn = make_pill_btn(ui_h.portal_bar, "重登", 244, 4, 68, 28, true, portal_relogin_clicked, NULL);
    lv_obj_add_flag(ui_h.portal_bar, LV_OBJ_FLAG_HIDDEN);

    /* Column headers */
    ui_h.host_head = kit_text(ui_h.page, "电脑 (0/4)", 24, 68, 200, &buddy_language_font_20, C_TEXT);
    ui_h.pair_btn = make_pill_btn(ui_h.page, "+ 无线配对", 268, 62, 120, 34, true, pair_btn_clicked, NULL);

    ui_h.wifi_head = kit_text(ui_h.page, "Wi-Fi (0/4)", 412, 68, 200, &buddy_language_font_20, C_TEXT);
    ui_h.add_wifi_btn = make_pill_btn(ui_h.page, "+ 添加", 676, 62, 100, 34, true, add_wifi_clicked, NULL);

    create_slot_cards(ui_h.page, 24, true);
    create_slot_cards(ui_h.page, 412, false);

    ui_h.toast = kit_text(ui_h.page, "", 24, 404, 752, &buddy_language_font_14, C_ACCENT);
    lv_obj_set_style_text_align(ui_h.toast, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_add_flag(ui_h.toast, LV_OBJ_FLAG_HIDDEN);

    /* Pairing PIN modal */
    ui_h.pin_modal = kit_box(ui_h.page, 0, 0, BOARD_DISPLAY_WIDTH, BOARD_DISPLAY_HEIGHT - 44);
    lv_obj_add_flag(ui_h.pin_modal, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_set_style_bg_color(ui_h.pin_modal, kit_color(C_BG), 0);
    lv_obj_set_style_bg_opa(ui_h.pin_modal, LV_OPA_90, 0);
    lv_obj_t *pc = kit_box(ui_h.pin_modal, 170, 56, 460, 310);
    lv_obj_set_style_bg_color(pc, kit_color(C_SURFACE), 0);
    lv_obj_set_style_bg_opa(pc, LV_OPA_COVER, 0);
    lv_obj_set_style_radius(pc, buddy_theme_round(18), 0);
    lv_obj_set_style_border_width(pc, 1, 0);
    lv_obj_set_style_border_color(pc, kit_color(C_ACCENT), 0);
    lv_obj_t *pt = kit_text(pc, "无线配对新电脑", 24, 24, 412, &buddy_language_font_24, C_TEXT);
    lv_obj_set_style_text_align(pt, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_t *pd = kit_text(pc, "请在电脑伴侣端选择无线配对并输入以下 6 位码", 24, 62, 412, &buddy_language_font_14, C_MUTED);
    lv_obj_set_style_text_align(pd, LV_TEXT_ALIGN_CENTER, 0);
    ui_h.pin_digits = kit_text(pc, "------", 24, 108, 412, &buddy_language_font_48, C_ACCENT);
    lv_obj_set_style_text_align(ui_h.pin_digits, LV_TEXT_ALIGN_CENTER, 0);
    ui_h.pin_meta = kit_text(pc, "", 24, 184, 412, &buddy_language_font_16, C_TEXT);
    lv_obj_set_style_text_align(ui_h.pin_meta, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_t *track = kit_box(pc, 60, 218, 340, 6);
    lv_obj_set_style_bg_color(track, kit_color(C_RULE), 0);
    lv_obj_set_style_bg_opa(track, LV_OPA_COVER, 0);
    lv_obj_set_style_radius(track, LV_RADIUS_CIRCLE, 0);
    ui_h.pin_bar = kit_box(track, 0, 0, 340, 6);
    lv_obj_set_style_bg_color(ui_h.pin_bar, kit_color(C_ACCENT), 0);
    lv_obj_set_style_bg_opa(ui_h.pin_bar, LV_OPA_COVER, 0);
    lv_obj_set_style_radius(ui_h.pin_bar, LV_RADIUS_CIRCLE, 0);
    make_pill_btn(pc, "取消", 160, 246, 140, 42, false, pair_cancel_clicked, NULL);
    lv_obj_add_flag(ui_h.pin_modal, LV_OBJ_FLAG_HIDDEN);

    /* Add Wi-Fi Setup AP modal */
    ui_h.ap_modal = kit_box(ui_h.page, 0, 0, BOARD_DISPLAY_WIDTH, BOARD_DISPLAY_HEIGHT - 44);
    lv_obj_add_flag(ui_h.ap_modal, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_set_style_bg_color(ui_h.ap_modal, kit_color(C_BG), 0);
    lv_obj_set_style_bg_opa(ui_h.ap_modal, LV_OPA_90, 0);
    lv_obj_t *ac = kit_box(ui_h.ap_modal, 150, 56, 500, 310);
    lv_obj_set_style_bg_color(ac, kit_color(C_SURFACE), 0);
    lv_obj_set_style_bg_opa(ac, LV_OPA_COVER, 0);
    lv_obj_set_style_radius(ac, buddy_theme_round(18), 0);
    lv_obj_set_style_border_width(ac, 1, 0);
    lv_obj_set_style_border_color(ac, kit_color(C_ACCENT), 0);
    lv_obj_t *at = kit_text(ac, "添加 Wi-Fi / 配置校园网", 24, 24, 452, &buddy_language_font_24, C_TEXT);
    lv_obj_set_style_text_align(at, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_t *as1 = kit_text(ac, "1. 用手机连接下面热点", 36, 76, 428, &buddy_language_font_16, C_MUTED);
    (void)as1;
    ui_h.ap_ssid = kit_text(ac, "", 36, 108, 428, &buddy_language_font_20, C_ACCENT);
    ui_h.ap_pass = kit_text(ac, "", 36, 142, 428, &buddy_language_font_20, C_TEXT);
    ui_h.ap_status = kit_text(ac, "等待手机连入后打开 http://192.168.4.1", 36, 188, 428, &buddy_language_font_16, C_MUTED);
    lv_obj_t *as3 = kit_text(ac, "可点选周围 2.4G Wi-Fi 或勾选校园网登录", 36, 214, 428, &buddy_language_font_14, C_MUTED);
    (void)as3;
    make_pill_btn(ac, "关闭热点", 180, 248, 140, 42, false, ap_close_clicked, NULL);
    lv_obj_add_flag(ui_h.ap_modal, LV_OBJ_FLAG_HIDDEN);

    return ui_h.page;
}

static void refresh(void)
{
    if (!ui_h.page) return;
    const buddy_app_env_t *env = buddy_ui_env();
    buddy_profiles_t p;
    buddy_profiles_get(&p);

    char buf[96];
    if (env->ip[0]) snprintf(buf, sizeof(buf), "IP: %s", env->ip);
    else snprintf(buf, sizeof(buf), "未连接 Wi-Fi");
    kit_set_label(ui_h.ip_label, buf);

    /* SRun4K portal status bar */
    bool show_portal = p.active_wifi >= 0 && p.active_wifi < BUDDY_MAX_WIFI_SLOTS &&
                       p.wifi[p.active_wifi].used && p.wifi[p.active_wifi].portal_type == BUDDY_PORTAL_SRUN4K;
    kit_visible(ui_h.portal_bar, show_portal);
    if (show_portal) {
        buddy_portal_status_t ps;
        buddy_srun_portal_status(&ps);
        const char *st = ps.state == BUDDY_PORTAL_ONLINE ? "校园网: 已在线" :
                         ps.state == BUDDY_PORTAL_LOGGING_IN || ps.state == BUDDY_PORTAL_CHECKING ? "校园网: 登录中..." :
                         ps.state == BUDDY_PORTAL_FAILED ? "校园网: 登录失败" : "校园网: 待登录";
        kit_set_label(ui_h.portal_text, ps.message[0] && ps.state == BUDDY_PORTAL_FAILED ? ps.message : st);
        lv_obj_set_style_text_color(ui_h.portal_text, kit_color(ps.state == BUDDY_PORTAL_ONLINE ? C_ACCENT :
                                                                ps.state == BUDDY_PORTAL_FAILED ? C_WARN : C_TEXT), 0);
    }

    int hc = buddy_profiles_host_count(&p);
    int wc = buddy_profiles_wifi_count(&p);
    snprintf(buf, sizeof(buf), "电脑 (%d/4)", hc);
    kit_set_label(ui_h.host_head, buf);
    snprintf(buf, sizeof(buf), "Wi-Fi (%d/4)", wc);
    kit_set_label(ui_h.wifi_head, buf);

    for (int i = 0; i < BUDDY_MAX_HOST_SLOTS; ++i) {
        bool used = p.hosts[i].used;
        bool active = used && (p.active_host == i);
        kit_visible(ui_h.host_del[i], used && hc > 1);
        lv_obj_set_style_border_color(ui_h.host_cards[i], kit_color(active ? C_ACCENT : C_RULE), 0);
        lv_obj_set_style_border_width(ui_h.host_cards[i], active ? 2 : 1, 0);
        if (!used) {
            snprintf(buf, sizeof(buf), "槽位 %d (空)", i + 1);
            kit_set_label(ui_h.host_names[i], buf);
            lv_obj_set_style_text_color(ui_h.host_names[i], kit_color(C_MUTED), 0);
            kit_set_label(ui_h.host_subs[i], "点击「+ 无线配对」添加");
            lv_obj_set_style_text_color(ui_h.host_subs[i], kit_color(C_MUTED), 0);
        } else {
            kit_set_label(ui_h.host_names[i], p.hosts[i].name);
            lv_obj_set_style_text_color(ui_h.host_names[i], kit_color(C_TEXT), 0);
            const char *sub = active ? (env->connection == BUDDY_PC_CONNECTED ? "当前 · 已连接" : "当前 · 等待电脑") : "未激活 · 点击切换";
            kit_set_label(ui_h.host_subs[i], sub);
            lv_obj_set_style_text_color(ui_h.host_subs[i], kit_color(active ? C_ACCENT : C_MUTED), 0);
        }
    }

    for (int i = 0; i < BUDDY_MAX_WIFI_SLOTS; ++i) {
        bool used = p.wifi[i].used;
        bool active = used && (p.active_wifi == i);
        kit_visible(ui_h.wifi_del[i], used);
        kit_visible(ui_h.wifi_badges[i], used && p.wifi[i].portal_type == BUDDY_PORTAL_SRUN4K);
        lv_obj_set_style_border_color(ui_h.wifi_cards[i], kit_color(active ? C_ACCENT : C_RULE), 0);
        lv_obj_set_style_border_width(ui_h.wifi_cards[i], active ? 2 : 1, 0);
        if (!used) {
            snprintf(buf, sizeof(buf), "槽位 %d (空)", i + 1);
            kit_set_label(ui_h.wifi_names[i], buf);
            lv_obj_set_style_text_color(ui_h.wifi_names[i], kit_color(C_MUTED), 0);
            kit_set_label(ui_h.wifi_subs[i], "点击「+ 添加」配置");
            lv_obj_set_style_text_color(ui_h.wifi_subs[i], kit_color(C_MUTED), 0);
        } else {
            kit_set_label(ui_h.wifi_names[i], p.wifi[i].ssid);
            lv_obj_set_style_text_color(ui_h.wifi_names[i], kit_color(C_TEXT), 0);
            uint8_t reason = active && !env->ip[0] ? buddy_network_last_disconnect_reason() : 0;
            const char *sub = active ? (env->ip[0] ? "当前 · 已连接" : "当前 · 连接中...") : "点击切换";
            if (reason == 201) sub = "未找到信号(仅支持2.4G)";
            else if (reason == 202 || reason == 15 || reason == 204) sub = "密码错或不支持802.1X";
            else if (reason != 0) {
                snprintf(buf, sizeof(buf), "连接失败(码 %u)", (unsigned)reason);
                sub = buf;
            }
            kit_set_label(ui_h.wifi_subs[i], sub);
            lv_obj_set_style_text_color(ui_h.wifi_subs[i], kit_color(active ? (reason ? C_WARN : C_ACCENT) : C_MUTED), 0);
        }
    }

    /* Pairing PIN modal */
    bool pair_on = false;
    char pin[7] = "";
    uint32_t rem_s = 0;
    uint8_t left = 0;
    buddy_pair_status(&pair_on, pin, &rem_s, &left);
    kit_visible(ui_h.pin_modal, pair_on);
    if (pair_on) {
        char fmt[16];
        snprintf(fmt, sizeof(fmt), "%.3s %.3s", pin, pin + 3);
        kit_set_label(ui_h.pin_digits, fmt);
        snprintf(buf, sizeof(buf), "剩余 %lu 秒 · 可试 %u 次", (unsigned long)rem_s, (unsigned)left);
        kit_set_label(ui_h.pin_meta, buf);
        lv_obj_set_width(ui_h.pin_bar, (lv_coord_t)(340 * (rem_s > 120 ? 120 : rem_s) / 120));
    }

    /* Setup AP modal */
    bool ap_on = false, ap_starting = false;
    char ap_s[33] = "", ap_p[65] = "", ap_err[48] = "";
    buddy_network_setup_ap_state(&ap_on, &ap_starting, ap_s, ap_p, ap_err);
    bool show_ap = (ap_on || ap_starting) && !pair_on;
    kit_visible(ui_h.ap_modal, show_ap);
    if (show_ap) {
        lv_obj_move_foreground(ui_h.ap_modal);
        if (ap_on) {
            snprintf(buf, sizeof(buf), "热点名: %s", ap_s);
            kit_set_label(ui_h.ap_ssid, buf);
            snprintf(buf, sizeof(buf), "密码: %s", ap_p);
            kit_set_label(ui_h.ap_pass, buf);
            uint8_t n = buddy_network_ap_clients();
            kit_set_label(ui_h.ap_status, n > 0 ? "已连入手机，请打开 http://192.168.4.1" : "等待手机连入后打开 http://192.168.4.1");
            lv_obj_set_style_text_color(ui_h.ap_status, kit_color(n > 0 ? C_ACCENT : C_MUTED), 0);
        } else {
            kit_set_label(ui_h.ap_ssid, "正在扫描并开启热点...");
            kit_set_label(ui_h.ap_pass, "请稍候 1-2 秒");
        }
    } else if (ap_err[0]) {
        snprintf(buf, sizeof(buf), "热点失败: %s", ap_err);
        show_toast(buf);
    }

    if (ui_h.toast && !lv_obj_has_flag(ui_h.toast, LV_OBJ_FLAG_HIDDEN) &&
        (int32_t)(lv_tick_get() - ui_h.toast_until) >= 0) {
        kit_visible(ui_h.toast, false);
    }
}

static void show(bool shown)
{
    ui_h.shown = shown;
    kit_visible(ui_h.page, shown);
    if (shown) refresh();
}

static void second(void)
{
    if (ui_h.shown) refresh();
}

static void conn_changed(buddy_connection_state_t state)
{
    (void)state;
    if (ui_h.shown) refresh();
}

/* Keep out of the Apps launcher grid and Home shortcut rows; opened via status bar tap. */
static bool never_offered(void) { return false; }

static bool holds_screen(void)
{
    return ui_h.shown && (buddy_pair_is_active() || buddy_network_setup_ap_info(NULL, NULL, NULL));
}

const buddy_app_def_t buddy_hosts_app = {
    .id = BUDDY_APP_HOSTS,
    .key = "hosts",
    .name = BT_CONNECTION,
    .short_name = BT_CONNECTION,
    .description = BT_WI_FI_NETWORK,
    .sizes = BUDDY_APP_SIZE_WIDE,
    .flags = 0,
    .create = create,
    .show = show,
    .second = second,
    .connection = conn_changed,
    .offered = never_offered,
    .holds_screen = holds_screen,
};
