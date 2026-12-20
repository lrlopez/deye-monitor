#include "ui_picker.h"
#include <stdio.h>
#include "ui_constants.h"
#include "config.h"

static const int PK_MAX = 300;                 // 00:00..23:55 de 5 en 5 son 288
static lv_obj_t* s_ov     = nullptr;
static lv_obj_t* s_title  = nullptr;
static lv_obj_t* s_roller = nullptr;
static UiPickFn  s_fn     = nullptr;
static int       s_ctx    = 0;
static uint16_t  s_vals[PK_MAX];
static int       s_n      = 0;

static void show(bool v) {
    if (v) lv_obj_remove_flag(s_ov, LV_OBJ_FLAG_HIDDEN); else lv_obj_add_flag(s_ov, LV_OBJ_FLAG_HIDDEN);
}

static lv_obj_t* mk_btn(lv_obj_t* p, int w, int h, const char* txt, lv_color_t bg) {
    lv_obj_t* b = lv_button_create(p);
    lv_obj_set_size(b, w, h);
    lv_obj_set_style_bg_color(b, bg, 0);
    lv_obj_set_style_radius(b, SS(5), 0);
    lv_obj_set_style_shadow_width(b, 0, 0);
    lv_obj_set_style_border_width(b, 0, 0);
    lv_obj_set_style_pad_all(b, 0, 0);
    lv_obj_set_style_text_color(b, C_WHITE, 0);
    lv_obj_t* l = lv_label_create(b);
    lv_obj_set_style_text_font(l, &FONT_NORMAL, 0);
    lv_label_set_text(l, txt);
    lv_obj_center(l);
    return b;
}

static void build() {
    s_ov = lv_obj_create(lv_layer_top());
    lv_obj_remove_style_all(s_ov);
    lv_obj_set_size(s_ov, SCREEN_WIDTH, SCREEN_HEIGHT);
    lv_obj_set_style_bg_color(s_ov, C_OVERLAY, 0);
    lv_obj_set_style_bg_opa(s_ov, LV_OPA_60, 0);
    lv_obj_add_flag(s_ov, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_remove_flag(s_ov, LV_OBJ_FLAG_SCROLLABLE);

    const int PW = SX(280), PAD = SX(12), IW = PW - 2 * PAD;
    lv_obj_t* p = lv_obj_create(s_ov);
    lv_obj_set_size(p, PW, LV_SIZE_CONTENT);
    lv_obj_center(p);
    lv_obj_set_style_bg_color(p, C_CARD, 0);
    lv_obj_set_style_border_color(p, C_BORDER, 0);
    lv_obj_set_style_border_width(p, 1, 0);
    lv_obj_set_style_radius(p, UI_RADIUS, 0);
    lv_obj_set_style_pad_all(p, PAD, 0);
    lv_obj_remove_flag(p, LV_OBJ_FLAG_SCROLLABLE);

    int y = 0;
    s_title = lv_label_create(p);
    lv_obj_set_style_text_font(s_title, &FONT_NORMAL, 0);
    lv_obj_set_style_text_color(s_title, C_WHITE, 0);
    lv_obj_set_width(s_title, IW);
    lv_obj_set_style_text_align(s_title, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_set_pos(s_title, 0, y);
    lv_label_set_text(s_title, "");
    y += FONT_NORMAL_SIZE + SY(8);

    s_roller = lv_roller_create(p);
    lv_obj_set_width(s_roller, IW);
    lv_obj_set_pos(s_roller, 0, y);
    lv_obj_set_style_text_font(s_roller, &FONT_LARGE, 0);
    lv_obj_set_style_text_line_space(s_roller, SY(6), 0);
    lv_obj_set_style_text_align(s_roller, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_set_style_bg_color(s_roller, C_LIST, 0);
    lv_obj_set_style_text_color(s_roller, C_MUTED, 0);
    lv_obj_set_style_border_color(s_roller, C_BORDER, 0);
    lv_obj_set_style_border_width(s_roller, 1, 0);
    lv_obj_set_style_bg_color(s_roller, C_ACCENT, LV_PART_SELECTED);
    lv_obj_set_style_bg_opa(s_roller, LV_OPA_COVER, LV_PART_SELECTED);
    lv_obj_set_style_text_color(s_roller, C_WHITE, LV_PART_SELECTED);
    lv_obj_set_style_text_font(s_roller, &FONT_LARGE, LV_PART_SELECTED);
    lv_roller_set_options(s_roller, "0", LV_ROLLER_MODE_NORMAL);
    lv_roller_set_visible_row_count(s_roller, SCREEN_HEIGHT >= 400 ? 5 : 3);
    lv_obj_update_layout(s_roller);
    y += lv_obj_get_height(s_roller) + SY(10);

    const int bw = (IW - SX(8)) / 2, bh = FONT_NORMAL_SIZE + SY(14);
    lv_obj_t* cancel = mk_btn(p, bw, bh, "Cancelar", C_GBTN);
    lv_obj_set_pos(cancel, 0, y);
    lv_obj_add_event_cb(cancel, [](lv_event_t*) { show(false); }, LV_EVENT_CLICKED, nullptr);
    lv_obj_t* ok = mk_btn(p, bw, bh, "Aceptar", C_BTN);
    lv_obj_set_pos(ok, IW - bw, y);
    lv_obj_add_event_cb(ok, [](lv_event_t*) {
        show(false);
        const uint32_t k = lv_roller_get_selected(s_roller);
        if (s_fn && (int)k < s_n) s_fn(s_vals[k], s_ctx);
    }, LV_EVENT_CLICKED, nullptr);
    show(false);
}

void ui_picker_open(const char* title, int lo, int hi, int step, int cur, const char* unit, UiPickFn fn, int ctx) {
    if (step <= 0 || hi < lo) return;
    if (!s_ov) build();
    char* opts = (char*)lv_malloc(PK_MAX * 12);
    if (!opts) return;
    size_t len = 0;
    int sel = -1;
    s_n = 0;
    auto add = [&](int v) {
        if (s_n >= PK_MAX) return;
        if (v == cur) sel = s_n;
        s_vals[s_n++] = (uint16_t)v;
        if (unit) len += snprintf(opts + len, 12, "%s%d %s", len ? "\n" : "", v, unit);
        else      len += snprintf(opts + len, 12, "%s%02d:%02d", len ? "\n" : "", v / 60, v % 60);
    };
    const bool in_range = cur >= lo && cur <= hi;
    for (int v = lo; v <= hi; v += step) {
        if (in_range && sel < 0 && cur < v) add(cur);
        add(v);
    }
    if (in_range && sel < 0) add(cur);
    if (sel < 0) sel = cur > hi ? s_n - 1 : 0;
    lv_roller_set_options(s_roller, opts, LV_ROLLER_MODE_NORMAL);
    lv_free(opts);
    lv_roller_set_selected(s_roller, (uint32_t)sel, LV_ANIM_OFF);
    lv_label_set_text(s_title, title);
    s_fn = fn;
    s_ctx = ctx;
    show(true);
    lv_obj_move_foreground(s_ov);
}

void ui_picker_style_value(lv_obj_t* l) {
    lv_obj_add_flag(l, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_set_style_radius(l, SS(5), 0);
    lv_obj_set_style_border_color(l, C_BORDER, 0);
    lv_obj_set_style_border_width(l, 1, 0);
    lv_obj_set_style_text_align(l, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_set_style_bg_color(l, C_PRESS, LV_STATE_PRESSED);
    lv_obj_set_style_bg_opa(l, LV_OPA_COVER, LV_STATE_PRESSED);
    lv_obj_set_ext_click_area(l, SY(6));
}
