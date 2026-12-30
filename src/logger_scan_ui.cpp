#include "logger_scan_ui.h"
#include <WiFi.h>
#include "ui_constants.h"
#include "ui_toast.h"
#include "logger_search.h"
#include "input_validators.h"

static LoggerFound s_res[LOGGER_SEARCH_MAX];
static int         s_n = 0;
static bool        s_waiting = false;
static lv_obj_t   *s_ta_ip, *s_ta_serial, *s_lbl;
static lv_timer_t* s_timer = nullptr;
static lv_obj_t*   s_modal = nullptr;

static void modal_close() {
    if (s_modal) { lv_obj_delete(s_modal); s_modal = nullptr; }
}

static void pick(const LoggerFound& f) {
    if (lv_obj_is_valid(s_ta_ip)) lv_textarea_set_text(s_ta_ip, f.ip);
    if (f.serial && s_ta_serial && lv_obj_is_valid(s_ta_serial)) {
        char b[12];
        snprintf(b, sizeof(b), "%lu", (unsigned long)f.serial);
        lv_textarea_set_text(s_ta_serial, b);
    }
}

static void item_cb(lv_event_t* e) {
    pick(s_res[(int)(intptr_t)lv_event_get_user_data(e)]);
    modal_close();
}

static void describe(const LoggerFound& f, char* out, size_t size) {
    if (f.serial) snprintf(out, size, "%s, serie %lu%s", f.ip, (unsigned long)f.serial,
                           f.status == LOGGER_OK ? " (verificado)" : " (sin verificar)");
    else          snprintf(out, size, "%s (sin verificar)", f.ip);
}

static void modal_open() {
    modal_close();
    s_modal = lv_obj_create(lv_layer_top());
    lv_obj_set_size(s_modal, SCREEN_WIDTH, SCREEN_HEIGHT);
    lv_obj_set_pos(s_modal, 0, 0);
    lv_obj_set_style_bg_color(s_modal, C_BG, 0);
    lv_obj_set_style_bg_opa(s_modal, LV_OPA_COVER, 0);
    lv_obj_set_style_border_width(s_modal, 0, 0);
    lv_obj_set_style_radius(s_modal, 0, 0);
    lv_obj_set_style_pad_all(s_modal, 0, 0);
    ui_flag_off(s_modal, LV_OBJ_FLAG_SCROLLABLE);

    lv_obj_t* t = lv_label_create(s_modal);
    lv_label_set_text(t, "Elige tu datalogger");
    lv_obj_set_style_text_font(t, &FONT_NORMAL, 0);
    lv_obj_set_style_text_color(t, C_WHITE, 0);
    lv_obj_align(t, LV_ALIGN_TOP_MID, 0, SY(8));

    const int foot_h = CFG_FIELD_H + SY(10);
    lv_obj_t* list = lv_list_create(s_modal);
    lv_obj_set_pos(list, SX(10), SY(34));
    lv_obj_set_size(list, SCREEN_WIDTH - 2 * SX(10), SCREEN_HEIGHT - SY(34) - foot_h - SY(6));
    lv_obj_set_style_bg_color(list, C_LIST, 0);
    lv_obj_set_style_bg_opa(list, LV_OPA_COVER, 0);
    lv_obj_set_style_border_color(list, C_ACCENT, 0);
    lv_obj_set_style_border_width(list, 1, 0);
    lv_obj_set_style_radius(list, 6, 0);
    lv_obj_set_style_pad_all(list, 2, 0);
    lv_obj_set_style_pad_row(list, 1, 0);

    for (int i = 0; i < s_n; i++) {
        char d[64], txt[80];
        describe(s_res[i], d, sizeof(d));
        snprintf(txt, sizeof(txt), LV_SYMBOL_WIFI " %s", d);
        lv_obj_t* b = lv_list_add_btn(list, nullptr, txt);
        lv_obj_set_style_bg_color(b, C_LIST, 0);
        lv_obj_set_style_bg_opa(b, LV_OPA_COVER, 0);
        lv_obj_set_style_bg_color(b, lv_color_hex(0x21262D), LV_STATE_PRESSED);
        lv_obj_t* l = lv_obj_get_child(b, 0);
        if (l) {
            lv_obj_set_style_text_color(l, s_res[i].status == LOGGER_OK ? C_OK : C_WHITE, 0);
            lv_obj_set_style_text_font(l, &FONT_SMALL, 0);
        }
        lv_obj_add_event_cb(b, item_cb, LV_EVENT_CLICKED, (void*)(intptr_t)i);
    }

    lv_obj_t* c = lv_btn_create(s_modal);
    lv_obj_set_pos(c, SX(10), SCREEN_HEIGHT - foot_h);
    lv_obj_set_size(c, SX(140), CFG_FIELD_H);
    lv_obj_set_style_bg_color(c, C_GBTN, 0);
    lv_obj_set_style_radius(c, 6, 0);
    lv_obj_set_style_shadow_width(c, 0, 0);
    lv_obj_add_event_cb(c, [](lv_event_t*) { modal_close(); }, LV_EVENT_CLICKED, nullptr);
    lv_obj_t* cl = lv_label_create(c);
    lv_label_set_text(cl, "Cancelar");
    lv_obj_set_style_text_font(cl, &FONT_NORMAL, 0);
    lv_obj_center(cl);
}

static void stop_waiting() {
    s_waiting = false;
    if (lv_obj_is_valid(s_lbl)) {
        lv_label_set_text(s_lbl, LV_SYMBOL_GPS);
        lv_obj_set_style_text_color(s_lbl, C_ACCENT, 0);
    }
}

static void poll_cb(lv_timer_t*) {
    if (!logger_search_take(s_res, &s_n)) return;
    lv_timer_delete(s_timer);
    s_timer = nullptr;
    stop_waiting();

    if (s_n == 0) {
        ui_toast_error("No se ha encontrado ning\xC3\xBAn logger. Escribe su IP a mano");
    } else if (s_n == 1) {
        pick(s_res[0]);
        char d[64], b[96];
        describe(s_res[0], d, sizeof(d));
        snprintf(b, sizeof(b), "Logger encontrado: %s", d);
        ui_toast_show(b);
    } else {
        modal_open();
    }
}

static void btn_cb(lv_event_t* e) {
    if (s_waiting) return;
    lv_obj_t* btn = (lv_obj_t*)lv_event_get_target(e);
    lv_obj_t** pair = (lv_obj_t**)lv_event_get_user_data(e);   // {ta_ip, ta_serial}

    if (WiFi.status() != WL_CONNECTED) {
        ui_toast_error("Sin conexi\xC3\xB3n WiFi: no se puede buscar el logger");
        return;
    }
    s_ta_ip     = pair[0];
    s_ta_serial = pair[1];
    s_lbl       = lv_obj_get_child(btn, 0);
    const char* sn = s_ta_serial ? lv_textarea_get_text(s_ta_serial) : "";
    if (!logger_search_start(valid_logger_serial(sn) ? (uint32_t)strtoul(sn, nullptr, 10) : 0)) {
        ui_toast_error("No se ha podido iniciar la b\xC3\xBAsqueda. Vuelve a intentarlo");
        return;
    }
    s_waiting = true;
    lv_label_set_text(s_lbl, LV_SYMBOL_LOOP);
    lv_obj_set_style_text_color(s_lbl, C_WARN, 0);
    ui_toast_show("Buscando el logger en la red...", 2500);
    s_timer = lv_timer_create(poll_cb, 250, nullptr);
}

lv_obj_t* logger_scan_button(lv_obj_t* parent, int x, int y, int w,
                             lv_obj_t* ta_ip, lv_obj_t* ta_serial) {
    // Los dos campos viven toda la ejecución (las pantallas no se destruyen): basta un par estático por botón
    lv_obj_t** pair = (lv_obj_t**)lv_malloc(2 * sizeof(lv_obj_t*));
    pair[0] = ta_ip;
    pair[1] = ta_serial;

    lv_obj_t* b = lv_btn_create(parent);
    lv_obj_set_pos(b, x, y);
    lv_obj_set_size(b, w, CFG_FIELD_H);
    lv_obj_set_style_bg_color(b, lv_color_hex(0x21262D), 0);
    lv_obj_set_style_border_color(b, C_ACCENT, 0);
    lv_obj_set_style_border_width(b, 1, 0);
    lv_obj_set_style_radius(b, 6, 0);
    lv_obj_set_style_shadow_width(b, 0, 0);
    lv_obj_add_event_cb(b, btn_cb, LV_EVENT_CLICKED, pair);
    lv_obj_t* l = lv_label_create(b);
    lv_label_set_text(l, LV_SYMBOL_GPS);
    lv_obj_set_style_text_color(l, C_ACCENT, 0);
    lv_obj_set_style_text_font(l, &FONT_NORMAL, 0);
    lv_obj_center(l);
    return b;
}
