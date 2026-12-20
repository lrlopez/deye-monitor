#include <WiFi.h>
#include "config_screen.h"
#include "storage.h"
#include "telegram.h"
#include "ui_constants.h"
#include "config.h"
#include "backlight.h"
#include "data_store.h"
#include "input_validators.h"
#include "logger_scan_ui.h"
#include "tz_presets.h"
#include "clock_mode.h"
#include "ui_toast.h"
#include "ui_dialog.h"
#include "fw_update.h"
#include "app_state.h"
#include "inverter_view.h"
#include "control_screen.h"
#include "weather.h"
#include "weather_logic.h"
#include "weather_geo.h"

// Lista de redes WiFi: se ancla bajo el campo SSID (posición calculada al abrirla, dentro del área desplazable)
#define SSID_DROPDOWN_W  (CFG_FIELD_W + CFG_SCAN_BTN_W + 4)
#define SSID_DROPDOWN_H  SY(120)

// ── Disposición fija de la pantalla ───────────────────────────────────────
// [casa] ‹ título                         ← barra superior fija (la casa es la de main.cpp)
// ┌──────────────────────────────────────┐
// │ menú o sección abierta (desplazable) │
// └──────────────────────────────────────┘
// [Reiniciar sin guardar]  estado  [Guardar]  ← barra inferior fija (los puntos de página, debajo del estado)
#define CFG_TOP_H        NAV_H
#define CFG_BTN_H        (FONT_SMALL_SIZE + SY(14))
#define CFG_BOT_H        (CFG_BTN_H + SY(8))
#define CFG_BODY_H       (SCREEN_HEIGHT - CFG_TOP_H - CFG_BOT_H)

// ── Widgets formulario ────────────────────────────────────────────────────
static lv_obj_t* ta_ssid;
static lv_obj_t* ta_pass;
static lv_obj_t* ta_logger_ip;
static lv_obj_t* ta_logger_serial;
static lv_obj_t* lbl_ip;
static lv_obj_t* lbl_rssi;
static lv_obj_t* lbl_status;
static lv_obj_t* kb;
static lv_obj_t* s_ta_tg_token   = nullptr;
static lv_obj_t* s_ta_tg_chatid  = nullptr;
static lv_obj_t* s_slider_tg_warn = nullptr;
static lv_obj_t* s_slider_tg_thr  = nullptr;
static lv_obj_t* s_cb_tg_solar   = nullptr;
static lv_obj_t* s_cb_tg_grid    = nullptr;
static lv_obj_t* s_cb_tg_logger  = nullptr;
static lv_obj_t* s_cb_tg_report  = nullptr;   // informe diario (DEYE-71)

static lv_obj_t* s_slider_bl_op      = nullptr;
static lv_obj_t* s_lbl_bl_op         = nullptr;
static lv_obj_t* s_slider_bl_norm    = nullptr;
static lv_obj_t* s_lbl_bl_norm       = nullptr;
static lv_obj_t* s_slider_bl_red     = nullptr;
static lv_obj_t* s_lbl_bl_red        = nullptr;
static lv_obj_t* s_cb_bl_inact       = nullptr;
static lv_obj_t* s_slider_bl_inact   = nullptr;
static lv_obj_t* s_lbl_bl_inact      = nullptr;
static lv_obj_t* s_cb_bl_night       = nullptr;
static lv_obj_t* s_slider_bl_night   = nullptr;   // LV_SLIDER_MODE_RANGE
static lv_obj_t* s_lbl_bl_night      = nullptr;

static lv_obj_t* s_ta_admin_pass     = nullptr;
static lv_obj_t* s_ta_mdns          = nullptr;

static lv_obj_t* s_ta_inv_max_w  = nullptr;
static lv_obj_t* s_ta_grid_max_w = nullptr;
static lv_obj_t* s_ta_bat_cap_w  = nullptr;
static lv_obj_t* s_cb_bat_auto   = nullptr;   // «usar la capacidad configurada en el inversor» (reg. 204)
static lv_obj_t* s_cb_inv_write  = nullptr;   // «Permitir cambios en el inversor» (pantalla Control)
static lv_obj_t* s_cb_inv_pin    = nullptr;   // «Pedir PIN en Control»
static lv_obj_t* s_ta_inv_pin    = nullptr;   // PIN nuevo (vacío: se conserva el guardado)
static bool valid_pin_field(const char* s) { return !s[0] || (strlen(s) == 4 && strspn(s, "0123456789") == 4); }
static lv_obj_t* s_ta_bat_vnom   = nullptr;   // tensión nominal en V (para pasar Ah a Wh)

// Texto del checkbox con lo leído del inversor: «Usar la del inversor: 628 Ah» / «(sin leer)»
static void bat_auto_refresh_text() {
    if (!s_cb_bat_auto) return;
    char b[64];
    if (g_batt_cap_ah > 0) snprintf(b, sizeof(b), "Usar la del inversor: %u Ah", (unsigned)g_batt_cap_ah);
    else                   snprintf(b, sizeof(b), "Usar la del inversor (sin leer a\xC3\xBAn)");
    lv_checkbox_set_text(s_cb_bat_auto, b);
}

// ── Widgets scan WiFi ─────────────────────────────────────────────────────
static lv_obj_t*  scan_btn;
static lv_obj_t*  scan_btn_lbl;
static lv_obj_t*  ssid_list;        // lista flotante de redes
static lv_timer_t* scan_timer = nullptr;
static bool        s_scanning  = false;

// ── Config gráfica (estáticos para save_btn_cb) ───────────────────────────
static lv_obj_t* cb_autoscale;
static lv_obj_t* ta_kw;
static lv_obj_t* slider_kw_global = nullptr;

// ── Timestamp último refresco red ─────────────────────────────────────────
static uint32_t s_last_net_refresh = 0;

// ═════════════════════════════════════════════════════════════════════════
// Validación inmediata de campos (DEYE-57)
// ═════════════════════════════════════════════════════════════════════════
// Cada campo con regla se pinta con borde rojo en cuanto su contenido no es válido
// (también al abrir la pantalla si el valor guardado ya lo era) y, al pasar de
// válido a inválido, muestra el motivo en un aviso flotante superior (la línea de
// estado queda bajo los botones, fuera de la vista en las subpáginas largas, y el
// teclado taparía un aviso inferior). Guardar se niega mientras haya algún campo
// inválido. Las reglas son funciones puras de input_validators.h (con tests nativos).
struct FieldRule { lv_obj_t* ta; bool (*ok)(const char*); const char* hint; bool last_ok; };
static FieldRule  s_rules[14];
static int        s_nrules = 0;

static void rule_apply_style(const FieldRule& r) {
    const bool ok = r.ok(lv_textarea_get_text(r.ta));
    lv_obj_set_style_border_color(r.ta, ok ? C_ACCENT : C_ERR, LV_PART_MAIN);
    lv_obj_set_style_border_width(r.ta, ok ? 1 : 2, LV_PART_MAIN);
}

static void rule_event_cb(lv_event_t* e) {
    lv_obj_t* ta = (lv_obj_t*)lv_event_get_target(e);
    for (int i = 0; i < s_nrules; i++) {
        if (s_rules[i].ta != ta) continue;
        rule_apply_style(s_rules[i]);
        const bool ok = s_rules[i].ok(lv_textarea_get_text(ta));
        if (!ok && s_rules[i].last_ok) ui_toast_error(s_rules[i].hint);   // solo al empezar a ser inválido, no en cada tecla
        s_rules[i].last_ok = ok;
        return;
    }
}

// Registra una regla sobre `ta`. `accepted`: caracteres permitidos (los demás ni
// se pueden teclear); nullptr = cualquiera.
static void add_rule(lv_obj_t* ta, bool (*ok)(const char*), const char* hint,
                     const char* accepted = nullptr) {
    if (s_nrules >= (int)(sizeof(s_rules) / sizeof(s_rules[0]))) return;
    if (accepted) lv_textarea_set_accepted_chars(ta, accepted);
    s_rules[s_nrules] = { ta, ok, hint, ok(lv_textarea_get_text(ta)) };
    lv_obj_add_event_cb(ta, rule_event_cb, LV_EVENT_VALUE_CHANGED, nullptr);
    rule_apply_style(s_rules[s_nrules]);
    s_nrules++;
}

// Primer campo inválido (para negar el guardado y explicar por qué), o nullptr
static const FieldRule* first_invalid_rule() {
    for (int i = 0; i < s_nrules; i++)
        if (!s_rules[i].ok(lv_textarea_get_text(s_rules[i].ta))) return &s_rules[i];
    return nullptr;
}

// ═════════════════════════════════════════════════════════════════════════
// Subpáginas (DEYE-57)
// ═════════════════════════════════════════════════════════════════════════
// En vez de una lista de 9 secciones que obliga a hacer scroll, la pantalla
// muestra un MENÚ de tarjetas (icono de color, título y resumen, como en EduBell) y, al elegir
// una, solo esa sección. Las secciones se crean una vez y se muestran/ocultan: todos los widgets
// siguen existiendo, así que Guardar sigue leyendo todos los campos de una vez.
// «WiFi y red» reúne lo que antes eran dos secciones (WiFi y Red); «Actualizaciones» da información del
// sistema y permite instalar una versión desde GitHub; «Batería» (inverter_view.cpp) es solo de consulta.
// El orden es también el de las escenas cfgsN de tools/screenshots.
enum { SEC_WIFI = 0, SEC_INV, SEC_BATT, SEC_CHART, SEC_TG, SEC_PANT, SEC_WX, SEC_ADMIN, SEC_UPD, SEC_DATA, SEC_N };
static lv_obj_t*  s_sec[SEC_N]      = {};     // la tarjeta de cada sección
static lv_obj_t*  s_menu_btn[SEC_N] = {};     // su tarjeta del menú
static lv_obj_t*  s_menu_sum[SEC_N] = {};     // línea de resumen de la tarjeta
static const char* SEC_TITLE[SEC_N] = {
    "WiFi y red", "Inversor", "Bater\xC3\xAD\x61", "Gr\xC3\xA1\x66ica", "Telegram", "Pantalla", "Tiempo",
    "Acceso web", "Actualizaciones", "Datos"
};
static const char* SEC_ICON[SEC_N] = {
    LV_SYMBOL_WIFI, LV_SYMBOL_EDIT, LV_SYMBOL_BATTERY_FULL, LV_SYMBOL_CHART, LV_SYMBOL_BELL,
    LV_SYMBOL_EYE_OPEN, LV_SYMBOL_SUN, LV_SYMBOL_WARNING, LV_SYMBOL_DOWNLOAD, LV_SYMBOL_TRASH
};
static const uint32_t SEC_COLOR[SEC_N] = {    // color del icono
    0x4A9EFF, 0xF5C518, 0x2ECC71, 0x4A9EFF, 0xF5C518, 0x8B96A8, 0xFFB300, 0xF59E0B, 0x2ECC71, 0xE74C3C
};
static int        s_cur_sec = -1;             // -1 = menú
static lv_obj_t*  s_title_lbl   = nullptr;    // título superior; en una subpágina hace de "volver"
static lv_obj_t*  s_body        = nullptr;    // área desplazable entre las dos barras fijas
static lv_obj_t*  s_btn_save    = nullptr;
static lv_obj_t*  s_btn_restart = nullptr;
static lv_obj_t*  s_cfg_parent  = nullptr;
static lv_obj_t*  s_cb_clock    = nullptr;    // "Reloj en reposo" (DEYE-54)
static lv_obj_t*  s_dd_tz       = nullptr;    // zona horaria (DEYE-74)
static lv_obj_t*  s_cb_wx       = nullptr;    // "Mostrar el tiempo"
static lv_obj_t*  s_ta_wx_lat   = nullptr;
static lv_obj_t*  s_ta_wx_lon   = nullptr;
static lv_obj_t*  s_ta_wx_kwp   = nullptr;
static lv_obj_t*  s_ta_wx_q     = nullptr;    // localidad a buscar
static lv_obj_t*  s_btn_wx_q    = nullptr;
static lv_obj_t*  s_lbl_wx_st   = nullptr;    // «Buscando...», «Sin resultados», localidad elegida
static lv_obj_t*  s_wx_list     = nullptr;    // resultados (botones)
static char       s_wx_place[WX_PLACE_LEN] = {};   // localidad elegida ("" = coordenadas a mano)
static bool       s_wx_setting  = false;      // escribiendo lat/lon desde la búsqueda (no es una edición a mano)
static uint32_t   s_wx_seq      = 0;          // última búsqueda ya pintada
// Campos del tiempo: vacíos (sin configurar) o un número en su rango
static bool valid_wx_lat(const char* s) { float v; return !*s || wx_parse_coord(s, -90.f, 90.f, &v); }
static bool valid_wx_lon(const char* s) { float v; return !*s || wx_parse_coord(s, -180.f, 180.f, &v); }
static bool valid_wx_kwp(const char* s) { float v; return !*s || wx_parse_coord(s, 0.f, 100.f, &v); }
static void       show_section(int idx);      // definida más abajo (la usa save_btn_cb)
static int        section_of(lv_obj_t* obj);

// ═════════════════════════════════════════════════════════════════════════
// Helpers genéricos de UI
// ═════════════════════════════════════════════════════════════════════════
static lv_obj_t* make_section(lv_obj_t* parent, const char* title, int y, int h) {
    lv_obj_t* card = lv_obj_create(parent);
    lv_obj_set_pos(card, 10, y);
    lv_obj_set_size(card, CFG_SECTION_W, h);
    lv_obj_set_style_bg_color(card, C_CARD, 0);
    lv_obj_set_style_bg_opa(card, LV_OPA_COVER, 0);
    lv_obj_set_style_border_color(card, C_ACCENT, 0);
    lv_obj_set_style_border_width(card, 1, 0);
    lv_obj_set_style_border_opa(card, LV_OPA_30, 0);
    lv_obj_set_style_radius(card, UI_RADIUS, 0);
    lv_obj_set_style_pad_all(card, CFG_SEC_PAD, 0);
    lv_obj_set_scrollbar_mode(card, LV_SCROLLBAR_MODE_OFF);
    lv_obj_remove_flag(card, LV_OBJ_FLAG_SCROLLABLE);

    lv_obj_t* lbl = lv_label_create(card);
    lv_obj_set_pos(lbl, 0, 0);
    lv_obj_set_style_text_font(lbl, &FONT_SMALL, 0);
    lv_obj_set_style_text_color(lbl, C_ACCENT, 0);
    lv_label_set_text(lbl, title);
    return card;
}

static lv_obj_t* make_field(lv_obj_t* parent, int x, int y, int w,
                              bool password, const char* placeholder) {
    lv_obj_t* ta = lv_textarea_create(parent);
    lv_obj_set_pos(ta, x, y);
    lv_obj_set_size(ta, w, CFG_FIELD_H);
    lv_textarea_set_one_line(ta, true);
    lv_textarea_set_placeholder_text(ta, placeholder);
    if (password) lv_textarea_set_password_mode(ta, true);
    lv_obj_set_style_bg_color(ta, lv_color_hex(0x21262D), LV_PART_MAIN);
    lv_obj_set_style_bg_opa(ta, LV_OPA_COVER, LV_PART_MAIN);
    lv_obj_set_style_border_color(ta, C_ACCENT, LV_PART_MAIN);
    lv_obj_set_style_border_width(ta, 1, LV_PART_MAIN);
    lv_obj_set_style_text_color(ta, C_WHITE, LV_PART_MAIN);
    lv_obj_set_style_text_font(ta, &FONT_SMALL, LV_PART_MAIN);
    lv_obj_set_style_pad_ver(ta, 4, LV_PART_MAIN);
    lv_obj_set_style_pad_hor(ta, 6, LV_PART_MAIN);
    // Cursor: los estilos de LVGL se resuelven por especificidad de estado.
    // El tema tiene estilos para LV_PART_CURSOR|LV_STATE_FOCUSED que ganan
    // sobre estilos base locales → cursor invisible con foco, visible sin él.
    // Solución: ocultar en base y definir el estilo también con LV_STATE_FOCUSED.
    lv_obj_set_style_border_width(ta, 0, LV_PART_CURSOR);
    lv_obj_set_style_bg_opa(ta, LV_OPA_TRANSP, (lv_style_selector_t)LV_PART_CURSOR | LV_STATE_FOCUSED);
    lv_obj_set_style_border_side(ta, LV_BORDER_SIDE_LEFT, (lv_style_selector_t)LV_PART_CURSOR | LV_STATE_FOCUSED);
    lv_obj_set_style_border_color(ta, C_WHITE, (lv_style_selector_t)LV_PART_CURSOR | LV_STATE_FOCUSED);
    lv_obj_set_style_border_width(ta, 2, (lv_style_selector_t)LV_PART_CURSOR | LV_STATE_FOCUSED);
    return ta;
}

static lv_obj_t* make_row_label(lv_obj_t* parent, int y, const char* txt) {
    lv_obj_t* l = lv_label_create(parent);
    lv_obj_set_pos(l, 0, y + 10);
    lv_obj_set_style_text_font(l, &FONT_SMALL, 0);
    lv_obj_set_style_text_color(l, C_MUTED, 0);
    lv_label_set_text(l, txt);
    return l;
}

static lv_obj_t* make_info_row(lv_obj_t* parent, int y, const char* key) {
    lv_obj_t* lk = lv_label_create(parent);
    lv_obj_set_pos(lk, 0, y);
    lv_obj_set_style_text_font(lk, &FONT_SMALL, 0);
    lv_obj_set_style_text_color(lk, C_MUTED, 0);
    lv_label_set_text(lk, key);

    lv_obj_t* lv2 = lv_label_create(parent);
    lv_obj_set_pos(lv2, CFG_LBL_W, y);
    lv_obj_set_style_text_font(lv2, &FONT_SMALL, 0);
    lv_obj_set_style_text_color(lv2, C_WHITE, 0);
    lv_label_set_text(lv2, "...");
    return lv2;
}

// Crea: [label izq]  [slider]  [value label]
// Devuelve el slider. value_out recibe el label del valor.
static lv_obj_t* make_slider_row(lv_obj_t* parent, int y,
                                  const char* left_lbl,
                                  int vmin, int vmax, int vdef,
                                  lv_obj_t** value_lbl_out,
                                  const char* unit,
                                  lv_event_cb_t cb) {
    lv_obj_t* ll = lv_label_create(parent);
    lv_obj_set_pos(ll, 0, y + SY(4));
    lv_obj_set_style_text_font(ll, &FONT_SMALL, 0);
    lv_obj_set_style_text_color(ll, C_MUTED, 0);
    lv_label_set_text(ll, left_lbl);

    // Label de valor (a la derecha, ancho fijo)
    const int VAL_W = SX(44);
    *value_lbl_out = lv_label_create(parent);
    lv_obj_set_pos(*value_lbl_out, CFG_LBL_W, y + SY(4));
    lv_obj_set_size(*value_lbl_out, VAL_W, FONT_SMALL_SIZE + SY(4));
    lv_obj_set_style_text_font(*value_lbl_out, &FONT_SMALL, 0);
    lv_obj_set_style_text_color(*value_lbl_out, C_WHITE, 0);
    char buf[12]; snprintf(buf, sizeof(buf), "%d%s", vdef, unit);
    lv_label_set_text(*value_lbl_out, buf);

    // Slider
    int slider_x = CFG_LBL_W + VAL_W + SX(4);
    int slider_w = CFG_SECTION_W - CFG_SEC_PAD*2 - slider_x - SX(8);
    lv_obj_t* sl = lv_slider_create(parent);
    lv_obj_set_pos(sl, slider_x, y + SY(2));
    lv_obj_set_size(sl, slider_w, SS(16));
    lv_slider_set_range(sl, vmin, vmax);
    lv_slider_set_value(sl, vdef, LV_ANIM_OFF);
    lv_obj_set_style_bg_color(sl, C_BTN,                   LV_PART_INDICATOR);
    lv_obj_set_style_bg_color(sl, lv_color_hex(0x21262D),  LV_PART_MAIN);
    lv_obj_set_style_bg_color(sl, C_WHITE,                 LV_PART_KNOB);
    lv_obj_set_style_pad_all(sl, SX(4),                    LV_PART_KNOB);
    if (cb) lv_obj_add_event_cb(sl, cb, LV_EVENT_VALUE_CHANGED, *value_lbl_out);
    return sl;
}

// ── Icono de señal WiFi según RSSI ─────────────────────────────────────────
static const char* rssi_icon(int rssi) {
    (void)rssi;
    return LV_SYMBOL_WIFI;   // FA5 Free no tiene iconos de señal parcial; el nivel se indica por color
}

static lv_color_t rssi_color(int rssi) {
    if (rssi > -60) return C_OK;
    if (rssi > -75) return C_WARN;
    return C_ERR;
}

// ═════════════════════════════════════════════════════════════════════════
// Lista desplegable de SSIDs
// ═════════════════════════════════════════════════════════════════════════
static void close_ssid_list() {
    if (ssid_list) {
        lv_obj_del(ssid_list);
        ssid_list = nullptr;
    }
}

static void ssid_item_cb(lv_event_t* e) {
    const char* ssid = (const char*)lv_event_get_user_data(e);
    if (!ssid) return;
    lv_textarea_set_text(ta_ssid, ssid);
    close_ssid_list();
}

static void build_ssid_list(lv_obj_t* parent_screen) {
    close_ssid_list();   // cerrar si ya había una

    int n = WiFi.scanComplete();
    if (n <= 0) return;   // sin resultados aún

    // Ordenar índices por RSSI descendente
    int idx[n];
    for (int i = 0; i < n; i++) idx[i] = i;
    for (int i = 0; i < n-1; i++)
        for (int j = i+1; j < n; j++)
            if (WiFi.RSSI(idx[j]) > WiFi.RSSI(idx[i])) { int t=idx[i]; idx[i]=idx[j]; idx[j]=t; }

    // Contenedor flotante bajo el campo SSID, dentro del área desplazable (se mueve con ella)
    (void)parent_screen;
    lv_area_t a, b;
    lv_obj_get_coords(ta_ssid, &a);
    lv_obj_get_coords(s_body, &b);
    ssid_list = lv_list_create(s_body);
    lv_obj_set_pos(ssid_list, a.x1 - b.x1, a.y2 - b.y1 + lv_obj_get_scroll_y(s_body) + 2);   // (sin relleno arriba ni a la izquierda)
    lv_obj_set_size(ssid_list, SSID_DROPDOWN_W, SSID_DROPDOWN_H);
    lv_obj_set_style_bg_color(ssid_list, C_LIST, 0);
    lv_obj_set_style_bg_opa(ssid_list, LV_OPA_COVER, 0);
    lv_obj_set_style_border_color(ssid_list, C_ACCENT, 0);
    lv_obj_set_style_border_width(ssid_list, 1, 0);
    lv_obj_set_style_border_opa(ssid_list, LV_OPA_60, 0);
    lv_obj_set_style_radius(ssid_list, 6, 0);
    lv_obj_set_style_pad_all(ssid_list, 2, 0);
    lv_obj_set_style_pad_row(ssid_list, 1, 0);

    // Cabecera con conteo + botón cerrar
    lv_obj_t* hdr = lv_list_add_btn(ssid_list, nullptr, "");
    char hdr_txt[32];
    snprintf(hdr_txt, sizeof(hdr_txt), "%d redes encontradas", n);
    lv_obj_t* hdr_lbl = lv_obj_get_child(hdr, 0);
    if (hdr_lbl) {
        lv_label_set_text(hdr_lbl, hdr_txt);
        lv_obj_set_style_text_color(hdr_lbl, C_MUTED, 0);
        lv_obj_set_style_text_font(hdr_lbl, &FONT_SMALL, 0);
    }
    lv_obj_set_style_bg_color(hdr, lv_color_hex(0x0D1117), 0);
    lv_obj_set_style_bg_opa(hdr, LV_OPA_COVER, 0);
    lv_obj_add_event_cb(hdr, [](lv_event_t*){ close_ssid_list(); },
                        LV_EVENT_CLICKED, nullptr);

    // Ítem por red
    int shown = (n > 8) ? 8 : n;   // máximo 8 para no desbordarse
    static char s_ssid_bufs[8][33]; // buffers estáticos para el SSID de cada ítem
    for (int i = 0; i < shown; i++) {
        int  ri   = idx[i];
        int  rssi = WiFi.RSSI(ri);
        bool open = (WiFi.encryptionType(ri) == WIFI_AUTH_OPEN);

        strlcpy(s_ssid_bufs[i], WiFi.SSID(ri).c_str(), sizeof(s_ssid_bufs[i]));

        char txt[64];
        snprintf(txt, sizeof(txt), "%s %s (%d dBm)",
                 open ? LV_SYMBOL_WIFI : LV_SYMBOL_WIFI,
                 s_ssid_bufs[i], rssi);

        lv_obj_t* btn = lv_list_add_btn(ssid_list, nullptr, txt);
        lv_obj_set_style_bg_color(btn, C_LIST, 0);
        lv_obj_set_style_bg_opa(btn, LV_OPA_COVER, 0);
        lv_obj_set_style_bg_color(btn, lv_color_hex(0x21262D), LV_STATE_PRESSED);

        // Color del texto según señal
        lv_obj_t* item_lbl = lv_obj_get_child(btn, 0);
        if (item_lbl) {
            lv_obj_set_style_text_color(item_lbl, rssi_color(rssi), 0);
            lv_obj_set_style_text_font(item_lbl, &FONT_SMALL, 0);
        }
        lv_obj_add_event_cb(btn, ssid_item_cb, LV_EVENT_CLICKED, s_ssid_bufs[i]);
    }

    // Mover al frente para que quede sobre otros widgets
    lv_obj_move_foreground(ssid_list);
}

// ═════════════════════════════════════════════════════════════════════════
// Timer de sondeo del escaneo WiFi
// ═════════════════════════════════════════════════════════════════════════
static lv_obj_t* s_parent_screen = nullptr;   // guardado en init para el build_ssid_list

static void scan_poll_cb(lv_timer_t* /*t*/) {
    int result = WiFi.scanComplete();

    if (result == WIFI_SCAN_RUNNING) return;   // todavía escaneando

    // Escaneo terminado (resultado ≥ 0) o error (-1)
    lv_timer_del(scan_timer);
    scan_timer = nullptr;
    s_scanning = false;

    lv_label_set_text(scan_btn_lbl, LV_SYMBOL_REFRESH);
    lv_obj_set_style_text_color(scan_btn_lbl, C_ACCENT, 0);

    if (result > 0)
        build_ssid_list(s_parent_screen);
    else
        lv_label_set_text(lbl_status, "Sin redes encontradas");
}

// ── Callback botón scan ───────────────────────────────────────────────────
static void scan_btn_cb(lv_event_t* /*e*/) {
    if (s_scanning) return;

    close_ssid_list();
    WiFi.scanDelete();
    // async=true, show_hidden=false → no bloquea
    WiFi.scanNetworks(/*async=*/true, /*show_hidden=*/false);

    s_scanning = true;
    lv_label_set_text(scan_btn_lbl, LV_SYMBOL_LOOP);
    lv_obj_set_style_text_color(scan_btn_lbl, C_WARN, 0);
    lv_label_set_text(lbl_status, "Buscando redes WiFi...");

    // Comprobar resultado cada 300 ms
    scan_timer = lv_timer_create(scan_poll_cb, 300, nullptr);
}

// ═════════════════════════════════════════════════════════════════════════
// Teclado
// ═════════════════════════════════════════════════════════════════════════
// El teclado tapa la parte de abajo: mientras está abierto, el área desplazable gana un margen inferior
// de su altura, para que el campo con el foco se pueda llevar por encima.
static void kb_hide() {
    if (!kb) return;
    lv_obj_add_flag(kb, LV_OBJ_FLAG_HIDDEN);
    if (s_body) lv_obj_set_style_pad_bottom(s_body, SY(8), 0);
}

static void kb_show_for(lv_obj_t* ta) {
    lv_keyboard_set_textarea(kb, ta);
    lv_obj_remove_flag(kb, LV_OBJ_FLAG_HIDDEN);
    if (!s_body) return;
    lv_obj_set_style_pad_bottom(s_body, lv_obj_get_height(kb), 0);
    lv_obj_update_layout(s_body);
    // Campo justo por encima del teclado (o arriba del todo si no cabe de otra forma)
    lv_area_t a; lv_obj_get_coords(ta, &a);
    const int kb_top = SCREEN_HEIGHT - lv_obj_get_height(kb);
    int d = 0;                                     // cuánto subir el contenido (negativo: bajarlo)
    if (a.y2 + SY(6) > kb_top) d = a.y2 + SY(6) - kb_top;
    if (a.y1 - d < CFG_TOP_H)  d = a.y1 - CFG_TOP_H - SY(4);
    if (d) lv_obj_scroll_to_y(s_body, lv_obj_get_scroll_y(s_body) + d, LV_ANIM_ON);
}

static void kb_event_cb(lv_event_t* e) {
    if (lv_event_get_code(e) == LV_EVENT_READY ||
        lv_event_get_code(e) == LV_EVENT_CANCEL)
        kb_hide();
}

static void ta_event_cb(lv_event_t* e) {
    lv_event_code_t code = lv_event_get_code(e);
    lv_obj_t* ta = (lv_obj_t*)lv_event_get_target(e);
    if (code == LV_EVENT_FOCUSED) {
        kb_show_for(ta);
        if (ta == ta_ssid) close_ssid_list();  // cerrar lista al escribir
    }
    if (code == LV_EVENT_DEFOCUSED)
        kb_hide();
}

static void bl_pct_cb(lv_event_t* e) {
    int v = lv_slider_get_value((lv_obj_t*)lv_event_get_target(e));
    char buf[8]; snprintf(buf, sizeof(buf), "%d%%", v);
    lv_label_set_text((lv_obj_t*)lv_event_get_user_data(e), buf);
}
static void bl_inact_cb(lv_event_t* e) {
    int v = lv_slider_get_value((lv_obj_t*)lv_event_get_target(e));
    char buf[8]; snprintf(buf, sizeof(buf), "%ds", v * 10);
    lv_label_set_text((lv_obj_t*)lv_event_get_user_data(e), buf);
}
static void bl_night_range_cb(lv_event_t* e) {
    lv_obj_t* sl  = (lv_obj_t*)lv_event_get_target(e);
    lv_obj_t* lbl = (lv_obj_t*)lv_event_get_user_data(e);
    int32_t inicio = lv_slider_get_value(sl);       // knob derecho = inicio noche
    int32_t fin    = lv_slider_get_left_value(sl);  // knob izquierdo = fin noche
    char buf[16];
    snprintf(buf, sizeof(buf), "%02dh a %02dh", inicio, fin);
    lv_label_set_text(lbl, buf);
}

// ═════════════════════════════════════════════════════════════════════════
// Botón Reiniciar sin guardar (con confirmación — un toque accidental no
// debe reiniciar el dispositivo sin avisar)
// ═════════════════════════════════════════════════════════════════════════
static void do_restart() {
    lv_label_set_text(lbl_status, LV_SYMBOL_LOOP " Reiniciando...");
    lv_obj_set_style_text_color(lbl_status, C_WARN, 0);
    lv_timer_handler();
    Store.flush();   // persiste meta pendiente del DataStore antes de cortar
    delay(500);
    ESP.restart();
}

static void restart_confirm_yes_cb(lv_event_t* e) {
    lv_obj_t* mbox = (lv_obj_t*)lv_event_get_user_data(e);
    lv_msgbox_close(mbox);
    do_restart();
}

static void restart_confirm_no_cb(lv_event_t* e) {
    lv_obj_t* mbox = (lv_obj_t*)lv_event_get_user_data(e);
    lv_msgbox_close(mbox);
}

static void restart_btn_cb(lv_event_t* /*e*/) {
    lv_obj_t* mbox = lv_msgbox_create(nullptr);   // NULL = modal en layer_top
    lv_msgbox_add_title(mbox, "Reiniciar dispositivo");
    lv_msgbox_add_text(mbox, "Se perderán los cambios sin guardar. ¿Continuar?");
    lv_obj_t* btn_no  = lv_msgbox_add_footer_button(mbox, "Cancelar");
    lv_obj_t* btn_yes = lv_msgbox_add_footer_button(mbox, "Reiniciar");
    ui_msgbox_scale(mbox);
    lv_obj_add_event_cb(btn_no,  restart_confirm_no_cb,  LV_EVENT_CLICKED, mbox);
    lv_obj_add_event_cb(btn_yes, restart_confirm_yes_cb, LV_EVENT_CLICKED, mbox);
}

// ═════════════════════════════════════════════════════════════════════════
// Botón Borrar todo el historial (con confirmación — acción irreversible).
// El borrado real de los ficheros se hace en main.cpp ANTES de Store.begin(),
// igual que el resto de firmware — aquí solo se deja marcada la solicitud.
// ═════════════════════════════════════════════════════════════════════════
static void do_data_wipe() {
    lv_label_set_text(lbl_status, LV_SYMBOL_TRASH " Borrando historial...");
    lv_obj_set_style_text_color(lbl_status, C_ERR, 0);
    lv_timer_handler();
    File marker = LittleFS.open("/data_wipe_pending", "w");
    if (marker) marker.close();
    Store.flush();
    delay(500);
    ESP.restart();
}

// DEYE-58: el borrado es irreversible, así que pide DOS confirmaciones seguidas.
// El segundo diálogo deja "Cancelar" como primer botón y exige pulsar el texto
// completo "Sí, borrar definitivamente": un toque de más no basta.
static void data_wipe_confirm_no_cb(lv_event_t* e) {
    lv_obj_t* mbox = (lv_obj_t*)lv_event_get_user_data(e);
    lv_msgbox_close(mbox);
}

static void data_wipe_final_yes_cb(lv_event_t* e) {
    lv_obj_t* mbox = (lv_obj_t*)lv_event_get_user_data(e);
    lv_msgbox_close(mbox);
    do_data_wipe();
}

static void data_wipe_step2() {
    lv_obj_t* mbox = lv_msgbox_create(nullptr);   // NULL = modal en layer_top
    lv_msgbox_add_title(mbox, LV_SYMBOL_WARNING " CONFIRMACI\xC3\x93N FINAL");   // sin "Ú": no está en todas las fuentes
    lv_msgbox_add_text(mbox,
        "El historial NO se podrá recuperar. ¿Borrarlo definitivamente?");
    lv_obj_t* btn_no  = lv_msgbox_add_footer_button(mbox, "No, cancelar");
    lv_obj_t* btn_yes = lv_msgbox_add_footer_button(mbox, "Sí, borrar definitivamente");
    lv_obj_set_style_bg_color(btn_yes, lv_color_hex(0x7D2020), 0);
    ui_msgbox_scale(mbox);
    lv_obj_add_event_cb(btn_no,  data_wipe_confirm_no_cb, LV_EVENT_CLICKED, mbox);
    lv_obj_add_event_cb(btn_yes, data_wipe_final_yes_cb,  LV_EVENT_CLICKED, mbox);
}

// Paso 1: cierra su diálogo y abre el segundo
static void data_wipe_confirm_yes_cb(lv_event_t* e) {
    lv_obj_t* mbox = (lv_obj_t*)lv_event_get_user_data(e);
    lv_msgbox_close(mbox);
    data_wipe_step2();
}

static void data_wipe_btn_cb(lv_event_t* /*e*/) {
    lv_obj_t* mbox = lv_msgbox_create(nullptr);   // NULL = modal en layer_top
    lv_msgbox_add_title(mbox, "Borrar todo el historial");
    lv_msgbox_add_text(mbox,
        "Se eliminarán TODAS las medidas guardadas (5 min, horarias y "
        "diarias) de este dispositivo de forma permanente. El dispositivo "
        "se reiniciará. Esta acción no se puede deshacer. ¿Continuar?");
    lv_obj_t* btn_no  = lv_msgbox_add_footer_button(mbox, "Cancelar");
    lv_obj_t* btn_yes = lv_msgbox_add_footer_button(mbox, "Borrar todo");
    ui_msgbox_scale(mbox);
    lv_obj_add_event_cb(btn_no,  data_wipe_confirm_no_cb,  LV_EVENT_CLICKED, mbox);
    lv_obj_add_event_cb(btn_yes, data_wipe_confirm_yes_cb, LV_EVENT_CLICKED, mbox);
}

// ═════════════════════════════════════════════════════════════════════════
// Botón Guardar
// ═════════════════════════════════════════════════════════════════════════
static void save_btn_cb(lv_event_t* /*e*/) {
    close_ssid_list();

    // DEYE-57: no guardar con campos inválidos; llevar al usuario a la sección del error
    if (const FieldRule* bad = first_invalid_rule()) {
        const int sec = section_of(bad->ta);
        if (sec >= 0 && s_cur_sec != sec) show_section(sec);
        ui_toast_error(bad->hint);
        return;
    }

    // Cargar config actual ANTES de sobreescribirla para poder comparar
    AppConfig old_cfg{};
    Storage.loadConfig(old_cfg);

    AppConfig cfg{};
    strncpy(cfg.wifi_ssid, lv_textarea_get_text(ta_ssid),          sizeof(cfg.wifi_ssid)-1);
    strncpy(cfg.wifi_pass, lv_textarea_get_text(ta_pass),          sizeof(cfg.wifi_pass)-1);
    strncpy(cfg.logger_ip, lv_textarea_get_text(ta_logger_ip),     sizeof(cfg.logger_ip)-1);
    cfg.logger_serial = (uint32_t)strtoul(lv_textarea_get_text(ta_logger_serial), nullptr, 10);
    {
        auto clamp16 = [](const char* s, uint16_t def) -> uint16_t {
            int v = atoi(s);
            return (v >= 1 && v <= 65535) ? (uint16_t)v : def;
        };
        cfg.inv_max_w  = s_ta_inv_max_w  ? clamp16(lv_textarea_get_text(s_ta_inv_max_w),  INV_MAX_W_DEF)  : old_cfg.inv_max_w;
        cfg.grid_max_w = s_ta_grid_max_w ? clamp16(lv_textarea_get_text(s_ta_grid_max_w), GRID_MAX_W_DEF) : old_cfg.grid_max_w;
        cfg.bat_cap_w  = s_ta_bat_cap_w  ? clamp16(lv_textarea_get_text(s_ta_bat_cap_w),  BAT_CAP_W_DEF)  : old_cfg.bat_cap_w;
        cfg.bat_cap_auto = s_cb_bat_auto ? lv_obj_has_state(s_cb_bat_auto, LV_STATE_CHECKED) : old_cfg.bat_cap_auto;
        uint16_t vdv = s_ta_bat_vnom ? valid_battery_voltage_dv(lv_textarea_get_text(s_ta_bat_vnom)) : 0;
        cfg.bat_vnom_dv = vdv ? vdv : old_cfg.bat_vnom_dv;
    }
    // mDNS hostname: solo [a-z0-9-], sin guiones al inicio/fin, fallback al default
    if (s_ta_mdns) {
        String raw = lv_textarea_get_text(s_ta_mdns);
        String clean;
        for (size_t i = 0; i < (size_t)raw.length(); i++) {
            char c = raw[i];
            if (c >= 'A' && c <= 'Z') c += 32;
            if ((c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '-') clean += c;
        }
        while (clean.length() && clean[0] == '-') clean.remove(0, 1);
        while (clean.length() && clean[clean.length()-1] == '-') clean.remove(clean.length()-1);
        if (clean.isEmpty()) clean = MDNS_HOSTNAME;
        strncpy(cfg.mdns_hostname, clean.c_str(), sizeof(cfg.mdns_hostname) - 1);
        lv_textarea_set_text(s_ta_mdns, cfg.mdns_hostname);
    } else {
        strncpy(cfg.mdns_hostname, old_cfg.mdns_hostname, sizeof(cfg.mdns_hostname) - 1);
    }

    ChartConfig ccfg{};
    ccfg.autoscale = lv_obj_has_state(cb_autoscale, LV_STATE_CHECKED);
    ccfg.max_kw = (uint8_t)lv_slider_get_value(slider_kw_global);

    TelegramConfig tgcfg{};
    strncpy(tgcfg.token,   lv_textarea_get_text(s_ta_tg_token),
            sizeof(tgcfg.token) - 1);
    strncpy(tgcfg.chat_id, lv_textarea_get_text(s_ta_tg_chatid),
            sizeof(tgcfg.chat_id) - 1);
    tgcfg.batt_warn      = (uint8_t)lv_slider_get_value(s_slider_tg_warn);
    tgcfg.batt_threshold = (uint8_t)lv_slider_get_value(s_slider_tg_thr);
    tgcfg.notify_solar   = lv_obj_has_state(s_cb_tg_solar,  LV_STATE_CHECKED);
    tgcfg.notify_grid    = lv_obj_has_state(s_cb_tg_grid,   LV_STATE_CHECKED);
    tgcfg.notify_logger  = lv_obj_has_state(s_cb_tg_logger, LV_STATE_CHECKED);
    tgcfg.notify_report  = lv_obj_has_state(s_cb_tg_report, LV_STATE_CHECKED);

    BacklightConfig blcfg{};
    blcfg.op_pct             = (uint8_t)lv_slider_get_value(s_slider_bl_op);
    blcfg.normal_pct         = (uint8_t)lv_slider_get_value(s_slider_bl_norm);
    blcfg.reduced_pct        = (uint8_t)lv_slider_get_value(s_slider_bl_red);
    blcfg.inactivity_enabled = lv_obj_has_state(s_cb_bl_inact, LV_STATE_CHECKED);
    blcfg.inactivity_div10   = (uint8_t)lv_slider_get_value(s_slider_bl_inact);
    blcfg.night_enabled  = lv_obj_has_state(s_cb_bl_night, LV_STATE_CHECKED);
    blcfg.night_start_h  = (uint8_t)lv_slider_get_value(s_slider_bl_night);
    blcfg.night_end_h    = (uint8_t)lv_slider_get_left_value(s_slider_bl_night);

    bool needs_restart = (strcmp(cfg.wifi_ssid,      old_cfg.wifi_ssid)      != 0 ||
                          strcmp(cfg.wifi_pass,      old_cfg.wifi_pass)      != 0 ||
                          strcmp(cfg.logger_ip,      old_cfg.logger_ip)      != 0 ||
                          cfg.logger_serial        != old_cfg.logger_serial   ||
                          strcmp(cfg.mdns_hostname, old_cfg.mdns_hostname)   != 0);

    const uint8_t tz_new = (uint8_t)lv_dropdown_get_selected(s_dd_tz);
    if (tz_new != Storage.loadTimezone()) needs_restart = true;
    Storage.saveTimezone(tz_new);

    // Guardar todo una sola vez
    Storage.saveConfig(cfg);
    Storage.saveChartConfig(ccfg);
    Storage.saveTelegramConfig(tgcfg);
    Backlight.setConfig(blcfg);  // guarda en NVS y aplica en caliente
    if (s_cb_clock) clock_mode_set_enabled(lv_obj_has_state(s_cb_clock, LV_STATE_CHECKED));
    bool wx_no_coords = false;   // marcado sin coordenadas válidas: se guarda, pero se avisa
    if (s_cb_wx && s_ta_wx_lat && s_ta_wx_lon && s_ta_wx_kwp) {
        WeatherConfig wc = Storage.loadWeatherConfig();
        float v;
        wc.enabled = lv_obj_has_state(s_cb_wx, LV_STATE_CHECKED);
        wc.lat = wx_parse_coord(lv_textarea_get_text(s_ta_wx_lat), -90.f, 90.f, &v)   ? v : 0.f;
        wc.lon = wx_parse_coord(lv_textarea_get_text(s_ta_wx_lon), -180.f, 180.f, &v) ? v : 0.f;
        wc.kwp = wx_parse_coord(lv_textarea_get_text(s_ta_wx_kwp), 0.f, 100.f, &v)    ? v : 0.f;
        strlcpy(wc.place, s_wx_place, sizeof wc.place);
        wx_no_coords = wc.enabled && !wx_valid_coords(wc.lat, wc.lon);
        Storage.saveWeatherConfig(wc);   // no escribe si no cambia; el hilo del tiempo ve la versión nueva
    }
    if (s_cb_inv_write) control_screen_set_writable(lv_obj_has_state(s_cb_inv_write, LV_STATE_CHECKED));
    bool pin_missing = false;   // marcado sin PIN guardado ni escrito: no se activa
    if (s_cb_inv_pin && s_ta_inv_pin) {
        const char* np = lv_textarea_get_text(s_ta_inv_pin);
        if (!lv_obj_has_state(s_cb_inv_pin, LV_STATE_CHECKED)) control_screen_set_pin("");
        else if (strlen(np) == 4)                              control_screen_set_pin(np);
        else if (!control_screen_has_pin())                    pin_missing = true;
        lv_textarea_set_text(s_ta_inv_pin, "");
        if (pin_missing) lv_obj_remove_state(s_cb_inv_pin, LV_STATE_CHECKED);
        lv_textarea_set_placeholder_text(s_ta_inv_pin, control_screen_has_pin() ? "Guardado (escribe otro)"
                                                                                : "4 cifras");
    }

    // Aplicar credenciales Telegram en caliente
    Telegram.setCredentials(tgcfg.token, tgcfg.chat_id);

    // Contraseña de acceso web (solo si se escribió algo)
    if (s_ta_admin_pass) {
        const char* ap = lv_textarea_get_text(s_ta_admin_pass);
        if (strlen(ap) > 0) {
            Storage.saveAdminPassword(ap);
            lv_textarea_set_text(s_ta_admin_pass, "");
        }
    }

    if (needs_restart) {
        lv_label_set_text(lbl_status, LV_SYMBOL_OK " Guardado. Reiniciando...");
        lv_obj_set_style_text_color(lbl_status, C_OK, 0);
        lv_timer_handler();
        delay(1200);
        ESP.restart();
    } else {
        lv_label_set_text(lbl_status, (pin_missing || wx_no_coords) ? LV_SYMBOL_WARNING " Guardado, con avisos"
                                                                    : LV_SYMBOL_OK " Guardado");
        lv_obj_set_style_text_color(lbl_status, (pin_missing || wx_no_coords) ? C_WARN : C_OK, 0);
        // El motivo, en un aviso: no cabe entero entre los dos botones
        if (pin_missing)       ui_toast_error("Sin PIN: escribe 4 cifras para activarlo");
        else if (wx_no_coords) ui_toast_error("El tiempo necesita una localidad (o latitud y longitud)");
    }
}

// ═════════════════════════════════════════════════════════════════════════
// Sección «Actualizaciones»: información del sistema y firmware desde GitHub
// ═════════════════════════════════════════════════════════════════════════
// La consulta y la descarga corren en tareas propias (fw_update.cpp); aquí solo se lanzan y se pinta
// su estado cada medio segundo mientras la sección está abierta. Sin contraseña: quien tiene la
// pantalla delante ya puede cambiarlas todas (la clave web solo se edita aquí), pero hay confirmación.
static lv_obj_t* s_upd_ver = nullptr;
static lv_obj_t* s_upd_env = nullptr;
static lv_obj_t* s_upd_model = nullptr;
static lv_obj_t* s_upd_up = nullptr;
static lv_obj_t* s_upd_mem = nullptr;
static lv_obj_t* s_upd_fs = nullptr;
static lv_obj_t* s_upd_status = nullptr;
static lv_obj_t* s_upd_dd = nullptr;
static lv_obj_t* s_upd_btn_check = nullptr;
static lv_obj_t* s_upd_btn_inst = nullptr;
static lv_obj_t* s_upd_inst_lbl = nullptr;
static uint32_t  s_upd_last = 0;
static String    s_upd_opts;                             // opciones del desplegable ya cargadas
static FwReleaseInfo s_upd_rel[FW_MAX_RELEASES];
static int       s_upd_nrel = 0;
static char      s_upd_pending[24] = {0};                // versión a instalar, a la espera de confirmar

static void upd_set_btn_enabled(lv_obj_t* b, bool en) {
    if (en) lv_obj_remove_state(b, LV_STATE_DISABLED); else lv_obj_add_state(b, LV_STATE_DISABLED);
}

// Texto del botón «Instalar» según la versión elegida en el desplegable
static void upd_update_install_label() {
    const int sel = (int)lv_dropdown_get_selected(s_upd_dd);
    if (sel < 0 || sel >= s_upd_nrel) return;
    const FwReleaseInfo& r = s_upd_rel[sel];
    char b[48];
    snprintf(b, sizeof(b), "%s %s", r.installed ? LV_SYMBOL_LOOP " Reinstalar" :
                                    r.cmp < 0   ? LV_SYMBOL_DOWNLOAD " Volver a" : LV_SYMBOL_DOWNLOAD " Instalar", r.tag);
    lv_label_set_text(s_upd_inst_lbl, b);
}

static void upd_refresh() {
    FwStatus st; fw_update_status(st);
    char b[64];

    // ── Información del sistema ───────────────────────────────────────────
    lv_label_set_text(s_upd_ver, st.current);
    lv_label_set_text(s_upd_env, st.env[0] ? st.env : "desconocida");
    snprintf(b, sizeof(b), "%d", st.data_model);
    lv_label_set_text(s_upd_model, b);
    const uint32_t up = millis() / 1000;
    snprintf(b, sizeof(b), "%u d %u h %u min", (unsigned)(up / 86400), (unsigned)(up % 86400 / 3600), (unsigned)(up % 3600 / 60));
    lv_label_set_text(s_upd_up, b);
    snprintf(b, sizeof(b), "%u KB (bloque %u KB)", (unsigned)(ESP.getFreeHeap() / 1024), (unsigned)(ESP.getMaxAllocHeap() / 1024));
    lv_label_set_text(s_upd_mem, b);
    snprintf(b, sizeof(b), "%u / %u MB", (unsigned)(LittleFS.usedBytes() / 1048576UL), (unsigned)(LittleFS.totalBytes() / 1048576UL));
    lv_label_set_text(s_upd_fs, b);

    // ── Estado de la consulta / instalación ───────────────────────────────
    const bool busy = st.state == FwState::CHECKING || st.state == FwState::DOWNLOADING || st.state == FwState::INSTALLED;
    char t[128]; lv_color_t col = C_MUTED;
    switch (st.state) {
    case FwState::CHECKING:    snprintf(t, sizeof(t), "Consultando GitHub..."); col = C_WARN; break;
    case FwState::UP_TO_DATE:  snprintf(t, sizeof(t), "Al d\xC3\xAD\x61. \xC3\x9Altima: %s", st.latest); col = C_OK; break;
    case FwState::AVAILABLE:   snprintf(t, sizeof(t), "Hay una versi\xC3\xB3n nueva: %s", st.latest); col = C_OK; break;
    case FwState::DOWNLOADING: snprintf(t, sizeof(t), "Instalando %s: %u%%", st.target,
                                        st.size ? (unsigned)((uint64_t)st.done * 100 / st.size) : 0u); col = C_WARN; break;
    case FwState::INSTALLED:   snprintf(t, sizeof(t), "Instalado. Reiniciando..."); col = C_OK; break;
    case FwState::ERROR:       snprintf(t, sizeof(t), LV_SYMBOL_WARNING " %s", st.error); col = C_ERR; break;
    default:                   snprintf(t, sizeof(t), "Pulsa \"Buscar\" para consultar GitHub."); break;
    }
    lv_label_set_text(s_upd_status, t);
    lv_obj_set_style_text_color(s_upd_status, col, 0);
    upd_set_btn_enabled(s_upd_btn_check, !busy);

    // ── Lista de versiones (tras una consulta correcta) ───────────────────
    s_upd_nrel = busy ? 0 : fw_update_releases(s_upd_rel, FW_MAX_RELEASES);
    if (s_upd_nrel == 0) {
        lv_obj_add_flag(s_upd_dd, LV_OBJ_FLAG_HIDDEN);
        lv_obj_add_flag(s_upd_btn_inst, LV_OBJ_FLAG_HIDDEN);
        s_upd_opts = "";
        return;
    }
    String opts;
    int latest_i = 0;
    for (int i = 0; i < s_upd_nrel; i++) {
        const FwReleaseInfo& r = s_upd_rel[i];
        if (i) opts += "\n";
        opts += r.tag;
        if (r.installed)      opts += "  (instalada)";
        else if (r.cmp < 0)   opts += "  (anterior)";
        if (r.prerelease)     opts += "  [pre]";
        if (!strcmp(r.tag, st.latest)) latest_i = i;
    }
    if (opts != s_upd_opts) {                      // solo si cambió: recrear las opciones cierra el desplegable abierto
        s_upd_opts = opts;
        lv_dropdown_set_options(s_upd_dd, opts.c_str());
        lv_dropdown_set_selected(s_upd_dd, latest_i);
    }
    lv_obj_remove_flag(s_upd_dd, LV_OBJ_FLAG_HIDDEN);
    lv_obj_remove_flag(s_upd_btn_inst, LV_OBJ_FLAG_HIDDEN);
    upd_update_install_label();
}

static void upd_check_cb(lv_event_t*) {
    if (!fw_update_check_async()) ui_toast_error("Ya hay una operaci\xC3\xB3n en curso");
    upd_refresh();
}

static void upd_dd_cb(lv_event_t*) { upd_update_install_label(); }

static void upd_confirm_no_cb(lv_event_t* e) { lv_msgbox_close((lv_obj_t*)lv_event_get_user_data(e)); }
static void upd_confirm_yes_cb(lv_event_t* e) {
    lv_msgbox_close((lv_obj_t*)lv_event_get_user_data(e));
    if (!fw_update_install_async(s_upd_pending)) ui_toast_error("No se pudo iniciar la instalaci\xC3\xB3n");
    upd_refresh();
}

static void upd_install_cb(lv_event_t*) {
    const int sel = (int)lv_dropdown_get_selected(s_upd_dd);
    if (sel < 0 || sel >= s_upd_nrel) return;
    const FwReleaseInfo& r = s_upd_rel[sel];
    snprintf(s_upd_pending, sizeof(s_upd_pending), "%s", r.tag);
    char msg[220];
    int n = snprintf(msg, sizeof(msg), "%s %s? El equipo se reiniciar\xC3\xA1 al terminar.",
                     r.installed ? "\xC2\xBFReinstalar" : "\xC2\xBFInstalar", r.tag);
    if (r.cmp < 0)
        snprintf(msg + n, sizeof(msg) - n, " Es una versi\xC3\xB3n anterior: se rechazar\xC3\xA1 si su modelo de datos es "
                 "m\xC3\xA1s antiguo que el actual (%d).", fw_data_model());
    lv_obj_t* mbox = lv_msgbox_create(nullptr);   // NULL = modal en layer_top
    lv_msgbox_add_title(mbox, "Actualizar firmware");
    lv_msgbox_add_text(mbox, msg);
    lv_obj_t* btn_no  = lv_msgbox_add_footer_button(mbox, "Cancelar");
    lv_obj_t* btn_yes = lv_msgbox_add_footer_button(mbox, "Instalar");
    ui_msgbox_scale(mbox);
    lv_obj_add_event_cb(btn_no,  upd_confirm_no_cb,  LV_EVENT_CLICKED, mbox);
    lv_obj_add_event_cb(btn_yes, upd_confirm_yes_cb, LV_EVENT_CLICKED, mbox);
}

// ═════════════════════════════════════════════════════════════════════════
// Menú y navegación entre subpáginas (DEYE-57)
// ═════════════════════════════════════════════════════════════════════════
#define SEC_TOP        SY(4)              // y de la sección abierta dentro del área desplazable
#define MENU_COLS      3
#define MENU_GAP       SX(6)
#define MENU_PAD       SX(7)               // con más relleno, «Actualizaciones» no cabe a 800×480
#define MENU_CELL_H    ((CFG_BODY_H - SY(8) - 3 * MENU_GAP) / 4)   // cuatro filas caben sin desplazar
#define MENU_Y0        SY(4)

// Sección (índice) a la que pertenece un widget, subiendo por sus padres; -1 si ninguna
static int section_of(lv_obj_t* obj) {
    for (lv_obj_t* o = obj; o; o = lv_obj_get_parent(o))
        for (int i = 0; i < SEC_N; i++) if (s_sec[i] == o) return i;
    return -1;
}

static void menu_set_summary(int i, const char* txt, lv_color_t col) {
    lv_label_set_text(s_menu_sum[i], txt);
    lv_obj_set_style_text_color(s_menu_sum[i], col, 0);
}

// Resumen de una línea del estado actual de cada sección (lee los widgets en vivo,
// así refleja también lo editado y aún sin guardar)
static void menu_update_summaries() {
    char b[48];
    bool bad[SEC_N] = {};
    for (int r = 0; r < s_nrules; r++) {
        if (!s_rules[r].ok(lv_textarea_get_text(s_rules[r].ta))) {
            int s = section_of(s_rules[r].ta);
            if (s >= 0) bad[s] = true;
        }
    }

    const char* ssid = lv_textarea_get_text(ta_ssid);
    if (!ssid[0])                           menu_set_summary(SEC_WIFI, "Sin configurar", C_WARN);
    else if (WiFi.status() == WL_CONNECTED) menu_set_summary(SEC_WIFI, ssid, C_MUTED);
    else                                    menu_set_summary(SEC_WIFI, "Sin conexi\xC3\xB3n", C_WARN);
    menu_set_summary(SEC_INV, lv_textarea_get_text(ta_logger_ip), C_MUTED);
    inverter_view_summary(b, sizeof(b));
    menu_set_summary(SEC_BATT, b, C_MUTED);
    if (lv_obj_has_state(cb_autoscale, LV_STATE_CHECKED)) snprintf(b, sizeof(b), "Autoescalado");
    else snprintf(b, sizeof(b), "M\xC3\xA1x %d kW", (int)lv_slider_get_value(slider_kw_global));
    menu_set_summary(SEC_CHART, b, C_MUTED);
    snprintf(b, sizeof(b), "Versi\xC3\xB3n %s", APP_VERSION);
    menu_set_summary(SEC_UPD, b, C_MUTED);
    const bool tg = lv_textarea_get_text(s_ta_tg_token)[0] != '\0';
    menu_set_summary(SEC_TG, tg ? "Activo" : "Sin configurar", tg ? C_OK : C_MUTED);
    snprintf(b, sizeof(b), "Brillo %d%%", (int)lv_slider_get_value(s_slider_bl_op));
    menu_set_summary(SEC_PANT, b, C_MUTED);
    if (!lv_obj_has_state(s_cb_wx, LV_STATE_CHECKED)) menu_set_summary(SEC_WX, "Desactivado", C_MUTED);
    else if (s_wx_place[0])                           menu_set_summary(SEC_WX, s_wx_place, C_MUTED);
    else {
        float la, lo;
        const bool ok = wx_parse_coord(lv_textarea_get_text(s_ta_wx_lat), -90.f, 90.f, &la) &&
                        wx_parse_coord(lv_textarea_get_text(s_ta_wx_lon), -180.f, 180.f, &lo) && wx_valid_coords(la, lo);
        menu_set_summary(SEC_WX, ok ? "Coordenadas a mano" : "Falta la localidad", ok ? C_MUTED : C_WARN);
    }
    const bool pw = !Storage.loadAdminPassword().isEmpty();
    menu_set_summary(SEC_ADMIN, pw ? "Con clave" : "Sin clave", pw ? C_OK : C_WARN);
    menu_set_summary(SEC_DATA, "Borrar historial", C_MUTED);

    // Un campo inválido en una sección prevalece sobre su resumen normal
    for (int i = 0; i < SEC_N; i++)
        if (bad[i]) menu_set_summary(i, LV_SYMBOL_WARNING " Revisar", C_ERR);
}

static void show_menu() {
    s_cur_sec = -1;
    close_ssid_list();
    kb_hide();
    for (int i = 0; i < SEC_N; i++) {
        lv_obj_add_flag(s_sec[i], LV_OBJ_FLAG_HIDDEN);
        lv_obj_remove_flag(s_menu_btn[i], LV_OBJ_FLAG_HIDDEN);
    }
    menu_update_summaries();
    lv_label_set_text(s_title_lbl, LV_SYMBOL_SETTINGS "  Configuraci\xC3\xB3n");
    lv_obj_set_style_text_color(s_title_lbl, C_MUTED, 0);
    lv_obj_remove_flag(s_title_lbl, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_scroll_to_y(s_body, 0, LV_ANIM_OFF);
}

static void wx_show_results();            // sección «Tiempo» (más abajo)

static void show_section(int idx) {
    if (idx < 0 || idx >= SEC_N) return;
    s_cur_sec = idx;
    if (idx == SEC_BATT) { inverter_view_request_read(false); inverter_view_refresh(); }   // al abrirla, datos recientes
    close_ssid_list();
    kb_hide();
    for (int i = 0; i < SEC_N; i++) {
        lv_obj_add_flag(s_menu_btn[i], LV_OBJ_FLAG_HIDDEN);
        if (i != idx) lv_obj_add_flag(s_sec[i], LV_OBJ_FLAG_HIDDEN);
    }
    lv_obj_set_y(s_sec[idx], SEC_TOP);
    lv_obj_remove_flag(s_sec[idx], LV_OBJ_FLAG_HIDDEN);
    char t[40];
    snprintf(t, sizeof(t), LV_SYMBOL_LEFT "  %s", SEC_TITLE[idx]);
    lv_label_set_text(s_title_lbl, t);
    lv_obj_set_style_text_color(s_title_lbl, C_ACCENT, 0);
    lv_obj_add_flag(s_title_lbl, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_update_layout(s_sec[idx]);   // las coordenadas de una sección oculta no se calculan hasta mostrarla
    lv_obj_scroll_to_y(s_body, 0, LV_ANIM_OFF);
    if (idx == SEC_UPD) { s_upd_last = millis(); upd_refresh(); }
    if (idx == SEC_WX) wx_show_results();
}

static void menu_btn_cb(lv_event_t* e) {
    show_section((int)(intptr_t)lv_event_get_user_data(e));
}

static void build_menu(lv_obj_t* parent) {
    const int cell_w = (SCREEN_WIDTH - 2 * SX(10) - (MENU_COLS - 1) * MENU_GAP) / MENU_COLS;
    const int icon_w = FONT_NORMAL_SIZE + SX(8);
    const int line_n = lv_font_get_line_height(&FONT_NORMAL), line_s = lv_font_get_line_height(&FONT_SMALL);
    const int y_top  = (MENU_CELL_H - line_n - line_s) / 2;   // las dos líneas, centradas en la tarjeta
    for (int i = 0; i < SEC_N; i++) {
        const int col = i % MENU_COLS, row = i / MENU_COLS;
        lv_obj_t* b = lv_obj_create(parent);
        s_menu_btn[i] = b;
        lv_obj_set_pos(b, SX(10) + col * (cell_w + MENU_GAP), MENU_Y0 + row * (MENU_CELL_H + MENU_GAP));
        lv_obj_set_size(b, cell_w, MENU_CELL_H);
        lv_obj_set_style_bg_color(b, C_TILE, 0);
        lv_obj_set_style_bg_opa(b, LV_OPA_COVER, 0);
        lv_obj_set_style_bg_color(b, C_TILE_PRESS, LV_STATE_PRESSED);
        lv_obj_set_style_border_width(b, 0, 0);
        lv_obj_set_style_radius(b, UI_RADIUS, 0);
        lv_obj_set_style_pad_hor(b, MENU_PAD, 0);
        lv_obj_set_style_pad_ver(b, 0, 0);
        lv_obj_remove_flag(b, LV_OBJ_FLAG_SCROLLABLE);
        lv_obj_add_flag(b, LV_OBJ_FLAG_CLICKABLE);
        lv_obj_add_event_cb(b, menu_btn_cb, LV_EVENT_CLICKED, (void*)(intptr_t)i);

        // [icono] título / resumen debajo. Los tres son hijos directos de la tarjeta
        // (los simuladores de capturas la localizan por el texto del título).
        auto line = [&](int x, int y, int w, const lv_font_t* f, lv_color_t c, const char* txt) {
            lv_obj_t* l = lv_label_create(b);
            lv_obj_set_pos(l, x, y);
            lv_obj_set_width(l, w);
            lv_label_set_long_mode(l, LV_LABEL_LONG_DOT);
            lv_obj_set_height(l, lv_font_get_line_height(f));   // una línea: si no cabe, acaba en «...»
            lv_obj_set_style_text_font(l, f, 0);
            lv_obj_set_style_text_color(l, c, 0);
            lv_label_set_text(l, txt);
            return l;
        };
        const int inner = cell_w - 2 * MENU_PAD;
        line(0, y_top, icon_w, &FONT_NORMAL, lv_color_hex(SEC_COLOR[i]), SEC_ICON[i]);
        // Un título que no cabe junto al icono («Actualizaciones» a 800×480) pasa a la fuente pequeña
        lv_point_t ts;
        lv_text_get_size(&ts, SEC_TITLE[i], &FONT_NORMAL, 0, 0, LV_COORD_MAX, LV_TEXT_FLAG_NONE);
        const bool fits = ts.x <= inner - icon_w;
        lv_obj_t* tl = line(icon_w, y_top, inner - icon_w, fits ? &FONT_NORMAL : &FONT_SMALL, C_WHITE, SEC_TITLE[i]);
        if (!fits) lv_obj_set_y(tl, y_top + (line_n - line_s) / 2);
        s_menu_sum[i] = line(icon_w, y_top + line_n, inner - icon_w, &FONT_SMALL, C_MUTED, "");
    }
}

// ═════════════════════════════════════════════════════════════════════════
// Sección «Tiempo»: activar, buscar la localidad y potencia de las placas
// ═════════════════════════════════════════════════════════════════════════
// La búsqueda va al geocodificador de Open-Meteo desde el equipo (weather_geo.cpp, en su tarea); aquí
// se lanza y se pintan los resultados. Elegir uno rellena latitud y longitud, que siguen editables a mano.
static void wx_set_status(const char* txt, lv_color_t col) {
    lv_label_set_text(s_lbl_wx_st, txt);
    lv_obj_set_style_text_color(s_lbl_wx_st, col, 0);
}

// Estado sin búsqueda en curso: la localidad elegida, coordenadas a mano o nada
static void wx_status_idle() {
    char b[80];
    float la, lo;
    const bool coords = wx_parse_coord(lv_textarea_get_text(s_ta_wx_lat), -90.f, 90.f, &la) &&
                        wx_parse_coord(lv_textarea_get_text(s_ta_wx_lon), -180.f, 180.f, &lo) && wx_valid_coords(la, lo);
    if (s_wx_place[0]) { snprintf(b, sizeof b, LV_SYMBOL_GPS " %s", s_wx_place); wx_set_status(b, C_OK); }
    else if (coords)   wx_set_status("Coordenadas escritas a mano", C_MUTED);
    else               wx_set_status("Escribe tu localidad y pulsa Buscar", C_MUTED);
}

static void wx_pick_cb(lv_event_t* e) {
    const WxPlace* p = (const WxPlace*)lv_event_get_user_data(e);
    char b[16];
    s_wx_setting = true;
    snprintf(b, sizeof b, "%.4f", (double)p->lat); lv_textarea_set_text(s_ta_wx_lat, b);
    snprintf(b, sizeof b, "%.4f", (double)p->lon); lv_textarea_set_text(s_ta_wx_lon, b);
    s_wx_setting = false;
    strlcpy(s_wx_place, p->name, sizeof s_wx_place);
    lv_obj_add_state(s_cb_wx, LV_STATE_CHECKED);          // quien busca su localidad quiere ver el tiempo
    lv_obj_add_flag(s_wx_list, LV_OBJ_FLAG_HIDDEN);       // (sin borrar: este botón está dentro; se vacía en la próxima búsqueda)
    wx_status_idle();
    lv_label_set_text(lbl_status, "Pulsa Guardar para usar esta localidad");
    lv_obj_set_style_text_color(lbl_status, C_WARN, 0);
}

// Pinta el estado de la búsqueda; los resultados, solo cuando termina una nueva
static void wx_show_results() {
    static WxPlace res[WX_GEO_MAX];                       // los botones apuntan aquí
    int n = 0; uint32_t seq = 0;
    const WxGeoState st = wx_geo_status(res, WX_GEO_MAX, &n, &seq);
    if (st == WxGeoState::BUSY) {
        wx_set_status(LV_SYMBOL_LOOP " Buscando...", C_WARN);
        lv_obj_add_state(s_btn_wx_q, LV_STATE_DISABLED);
        return;
    }
    lv_obj_remove_state(s_btn_wx_q, LV_STATE_DISABLED);
    if (seq == s_wx_seq) {
        if (lv_obj_has_flag(s_wx_list, LV_OBJ_FLAG_HIDDEN)) wx_status_idle();
        return;
    }
    s_wx_seq = seq;
    lv_obj_clean(s_wx_list);
    if (st == WxGeoState::FAILED) {
        lv_obj_add_flag(s_wx_list, LV_OBJ_FLAG_HIDDEN);
        wx_set_status(LV_SYMBOL_WARNING " No se pudo buscar (\xC2\xBFsin Internet?)", C_ERR);
        return;
    }
    if (n == 0) {
        lv_obj_add_flag(s_wx_list, LV_OBJ_FLAG_HIDDEN);
        wx_set_status("Sin resultados: prueba con otro nombre", C_WARN);
        return;
    }
    wx_set_status("Elige tu localidad:", C_WHITE);
    for (int i = 0; i < n; i++) {
        lv_obj_t* b = lv_button_create(s_wx_list);
        lv_obj_set_size(b, lv_pct(100), FONT_SMALL_SIZE + SY(14));
        lv_obj_set_style_bg_color(b, lv_color_hex(0x21262D), 0);
        lv_obj_set_style_bg_color(b, C_TILE_PRESS, LV_STATE_PRESSED);
        lv_obj_set_style_border_color(b, C_ACCENT, 0);
        lv_obj_set_style_border_width(b, 1, 0);
        lv_obj_set_style_border_opa(b, LV_OPA_40, 0);
        lv_obj_set_style_shadow_width(b, 0, 0);
        lv_obj_set_style_radius(b, 6, 0);
        lv_obj_set_style_pad_hor(b, SX(8), 0);
        lv_obj_t* l = lv_label_create(b);
        lv_obj_set_width(l, lv_pct(100));
        lv_label_set_long_mode(l, LV_LABEL_LONG_DOT);
        lv_obj_set_style_text_font(l, &FONT_SMALL, 0);
        lv_label_set_text(l, res[i].name);
        lv_obj_align(l, LV_ALIGN_LEFT_MID, 0, 0);
        lv_obj_add_event_cb(b, wx_pick_cb, LV_EVENT_CLICKED, &res[i]);
    }
    lv_obj_remove_flag(s_wx_list, LV_OBJ_FLAG_HIDDEN);
}

static void wx_search() {
    const char* q = lv_textarea_get_text(s_ta_wx_q);
    while (*q == ' ') q++;
    kb_hide();
    if (!*q) { ui_toast_error("Escribe el nombre de tu localidad"); return; }
    if (WiFi.status() != WL_CONNECTED) { ui_toast_error("Sin conexi\xC3\xB3n WiFi: no se puede buscar"); return; }
    if (!wx_geo_search(q)) { ui_toast_error("Ya hay una b\xC3\xBAsqueda en curso"); return; }
    lv_obj_clean(s_wx_list);
    lv_obj_add_flag(s_wx_list, LV_OBJ_FLAG_HIDDEN);
    wx_show_results();
}

// Latitud o longitud editadas a mano: la localidad guardada deja de corresponder
static void wx_coord_edit_cb(lv_event_t*) {
    if (s_wx_setting || !s_wx_place[0]) return;
    s_wx_place[0] = '\0';
    wx_status_idle();
}

// Fila de altura fija con hijos en posiciones absolutas, dentro de una sección en columna
static lv_obj_t* wx_row(lv_obj_t* sec, int h) {
    lv_obj_t* r = lv_obj_create(sec);
    lv_obj_remove_style_all(r);
    lv_obj_set_size(r, lv_pct(100), h);
    lv_obj_remove_flag(r, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_remove_flag(r, LV_OBJ_FLAG_CLICKABLE);
    return r;
}

static void build_weather_section(lv_obj_t* body, int y) {
    const WeatherConfig wc = Storage.loadWeatherConfig();
    strlcpy(s_wx_place, wc.place, sizeof s_wx_place);

    lv_obj_t* sec = make_section(body, LV_SYMBOL_SUN " TIEMPO (OPEN-METEO)", y, 100);
    s_sec[SEC_WX] = sec;
    lv_obj_set_height(sec, LV_SIZE_CONTENT);              // crece con la lista de resultados
    lv_obj_set_flex_flow(sec, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_style_pad_row(sec, SY(6), 0);

    s_cb_wx = lv_checkbox_create(sec);
    lv_checkbox_set_text(s_cb_wx, "Mostrar el tiempo (inicio y reloj)");
    lv_obj_set_style_text_font(s_cb_wx, &FONT_SMALL, 0);
    lv_obj_set_style_text_color(s_cb_wx, C_WHITE, 0);
    if (wc.enabled) lv_obj_add_state(s_cb_wx, LV_STATE_CHECKED);

    // Localidad [campo][Buscar]
    const int IW = CFG_SECTION_W - CFG_SEC_PAD * 2, BTN_W = SX(80);
    lv_obj_t* row = wx_row(sec, CFG_FIELD_H);
    make_row_label(row, 0, "Localidad");
    s_ta_wx_q = make_field(row, CFG_LBL_W, 0, IW - CFG_LBL_W - BTN_W - SX(6), false, "Ej.: Vigo");
    lv_textarea_set_max_length(s_ta_wx_q, 40);
    lv_obj_add_event_cb(s_ta_wx_q, ta_event_cb, LV_EVENT_FOCUSED,   nullptr);
    lv_obj_add_event_cb(s_ta_wx_q, ta_event_cb, LV_EVENT_DEFOCUSED, nullptr);
    lv_obj_add_event_cb(s_ta_wx_q, [](lv_event_t*) { wx_search(); }, LV_EVENT_READY, nullptr);   // «OK» del teclado
    s_btn_wx_q = lv_button_create(row);
    lv_obj_set_pos(s_btn_wx_q, IW - BTN_W, 0);
    lv_obj_set_size(s_btn_wx_q, BTN_W, CFG_FIELD_H);
    lv_obj_set_style_bg_color(s_btn_wx_q, C_BTN, 0);
    lv_obj_set_style_bg_opa(s_btn_wx_q, LV_OPA_50, LV_STATE_DISABLED);
    lv_obj_set_style_radius(s_btn_wx_q, 6, 0);
    lv_obj_set_style_shadow_width(s_btn_wx_q, 0, 0);
    lv_obj_add_event_cb(s_btn_wx_q, [](lv_event_t*) { wx_search(); }, LV_EVENT_CLICKED, nullptr);
    lv_obj_t* bl = lv_label_create(s_btn_wx_q);
    lv_label_set_text(bl, "Buscar");
    lv_obj_set_style_text_font(bl, &FONT_SMALL, 0);
    lv_obj_center(bl);

    s_lbl_wx_st = lv_label_create(sec);
    lv_obj_set_width(s_lbl_wx_st, lv_pct(100));
    lv_label_set_long_mode(s_lbl_wx_st, LV_LABEL_LONG_WRAP);
    lv_obj_set_style_text_font(s_lbl_wx_st, &FONT_SMALL, 0);

    s_wx_list = lv_obj_create(sec);
    lv_obj_remove_style_all(s_wx_list);
    lv_obj_set_size(s_wx_list, lv_pct(100), LV_SIZE_CONTENT);
    lv_obj_set_flex_flow(s_wx_list, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_style_pad_row(s_wx_list, SY(4), 0);
    lv_obj_remove_flag(s_wx_list, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_remove_flag(s_wx_list, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_add_flag(s_wx_list, LV_OBJ_FLAG_HIDDEN);

    // Latitud, longitud y potencia pico (con la que se estima la producción del día)
    const int FW = SX(110);
    struct { lv_obj_t** ta; const char* lbl; const char* ph; float val; bool set;
             bool (*ok)(const char*); const char* hint; const char* chars; } rows[3] = {
        { &s_ta_wx_lat, "Latitud",  "40.4168", wc.lat, wx_valid_coords(wc.lat, wc.lon), valid_wx_lat,
          "Latitud: entre -90 y 90, con punto (ej. 40.4168)", "-0123456789." },
        { &s_ta_wx_lon, "Longitud", "-3.7038", wc.lon, wx_valid_coords(wc.lat, wc.lon), valid_wx_lon,
          "Longitud: entre -180 y 180, con punto (ej. -3.7038)", "-0123456789." },
        { &s_ta_wx_kwp, "Placas kWp", "0", wc.kwp, wc.kwp > 0, valid_wx_kwp,
          "kWp: potencia pico de las placas, entre 0 y 100 (ej. 6.5)", "0123456789." },
    };
    for (int i = 0; i < 3; i++) {
        lv_obj_t* r = wx_row(sec, CFG_FIELD_H);
        make_row_label(r, 0, rows[i].lbl);
        lv_obj_t* ta = make_field(r, CFG_LBL_W, 0, FW, false, rows[i].ph);
        if (rows[i].set) {
            char b[16]; snprintf(b, sizeof(b), i < 2 ? "%.4f" : "%.1f", (double)rows[i].val);
            lv_textarea_set_text(ta, b);
        }
        lv_textarea_set_max_length(ta, 9);
        lv_obj_add_event_cb(ta, ta_event_cb, LV_EVENT_FOCUSED,   nullptr);
        lv_obj_add_event_cb(ta, ta_event_cb, LV_EVENT_DEFOCUSED, nullptr);
        add_rule(ta, rows[i].ok, rows[i].hint, rows[i].chars);
        if (i < 2) lv_obj_add_event_cb(ta, wx_coord_edit_cb, LV_EVENT_VALUE_CHANGED, nullptr);
        *rows[i].ta = ta;
    }
    lv_obj_t* note = lv_label_create(sec);
    lv_obj_set_width(note, lv_pct(100));
    lv_label_set_long_mode(note, LV_LABEL_LONG_WRAP);
    lv_obj_set_style_text_font(note, &FONT_SMALL, 0);
    lv_obj_set_style_text_color(note, C_MUTED, 0);
    lv_label_set_text(note, "Con los kWp de las placas se estima la producci\xC3\xB3n solar del d\xC3\xAD\x61 "
                            "(0: no estimar).");
    wx_status_idle();
}

// ═════════════════════════════════════════════════════════════════════════
// Inicialización
// ═════════════════════════════════════════════════════════════════════════
void config_screen_init(lv_obj_t* parent) {
    s_parent_screen = parent;

    lv_obj_set_style_bg_color(parent, C_BG, 0);
    lv_obj_set_style_bg_opa(parent, LV_OPA_COVER, 0);

    // ── Barras fijas arriba y abajo; en medio, el área desplazable ────────
    lv_obj_remove_flag(parent, LV_OBJ_FLAG_SCROLLABLE);
    s_body = lv_obj_create(parent);
    lv_obj_remove_style_all(s_body);
    lv_obj_set_pos(s_body, 0, CFG_TOP_H);
    lv_obj_set_size(s_body, SCREEN_WIDTH, CFG_BODY_H);
    lv_obj_set_style_pad_bottom(s_body, SY(8), 0);
    lv_obj_set_scroll_dir(s_body, LV_DIR_VER);
    lv_obj_set_scrollbar_mode(s_body, LV_SCROLLBAR_MODE_ACTIVE);
    lv_obj_set_style_bg_color(s_body, C_MUTED, LV_PART_SCROLLBAR);
    lv_obj_set_style_bg_opa(s_body, LV_OPA_60, LV_PART_SCROLLBAR);
    lv_obj_set_style_width(s_body, SS(3), LV_PART_SCROLLBAR);
    lv_obj_set_style_radius(s_body, SS(2), LV_PART_SCROLLBAR);
    lv_obj_set_style_pad_right(s_body, SS(2), LV_PART_SCROLLBAR);
    lv_obj_t* const body = s_body;

    AppConfig   cfg  = {}; Storage.loadConfig(cfg);
    ChartConfig ccfg = Storage.loadChartConfig();

    // Posiciones Y calculadas en cascada
    // «WiFi y red»: SSID y clave (como el antiguo bloque WiFi) y debajo, desplazado NET_OFF, lo que era
    // «Estado red» (IP, señal, mDNS y zona horaria)
    const int NET_OFF      = CFG_FIELD_H*2 + SY(8);                  // bajo la fila de la clave (y = 62 + campo)
    const int SEC_WIFI_Y   = SY(30);
    const int SEC_WIFI_BASE_H = CFG_FIELD_H*2 + CFG_SEC_PAD*2 + SY(20);   // altura del antiguo bloque WiFi
    // +106: hasta la fila «Zona horaria» (DEYE-74); +TZ_ROOM: hueco debajo para que, al desplazar, su lista
    // se abra hacia abajo sin quedarse corta
    const int TZ_ROOM      = SY(90);
    const int SEC_WIFI_H   = NET_OFF + SY(106) + CFG_FIELD_H + CFG_SEC_PAD + TZ_ROOM;
    const int SEC_INV_Y    = SEC_WIFI_Y  + SEC_WIFI_H  + SY(4);
    const int SEC_INV_H    = SEC_WIFI_BASE_H + SY(44) * 8;   // + «Usar la del inversor», «Tensión nominal», «Permitir cambios» y el PIN
    const int SEC_CHART_Y  = SEC_INV_Y  + SEC_INV_H   + SY(4);
    const int SEC_CHART_H  = CFG_FIELD_H + SS(16) + CFG_SEC_PAD*2 + SY(30);
    const int SEC_TG_Y     = SEC_CHART_Y + SEC_CHART_H + SY(4);
    const int SEC_TG_H     = CFG_FIELD_H*2 + SS(16) + CFG_SEC_PAD*2 + SY(76) + SY(20) + SY(30);   // +30: «Informe diario»


    // ── Título (barra superior fija, junto a la casa) ─────────────────────
    // En una subpágina es «‹ Sección» y hace de «volver al menú»: zona amplia, fácil de acertar
    lv_obj_t* title = lv_label_create(parent);
    s_title_lbl = title;
    const int title_x = NAV_HOME_X + NAV_BTN_W + SX(8);
    lv_obj_set_pos(title, title_x, (CFG_TOP_H - lv_font_get_line_height(&FONT_NORMAL)) / 2);
    lv_obj_set_width(title, SCREEN_WIDTH - title_x - SX(10));
    lv_label_set_long_mode(title, LV_LABEL_LONG_DOT);
    lv_obj_set_style_text_font(title, &FONT_NORMAL, 0);
    lv_obj_set_style_text_color(title, C_MUTED, 0);
    lv_obj_set_style_text_opa(title, LV_OPA_60, LV_STATE_PRESSED);
    lv_label_set_text(title, LV_SYMBOL_SETTINGS "  Configuraci\xC3\xB3n");
    lv_obj_set_ext_click_area(title, SY(8));
    lv_obj_add_event_cb(title, [](lv_event_t*) { if (s_cur_sec >= 0) show_menu(); },
                        LV_EVENT_CLICKED, nullptr);

    // ── Sección WiFi ──────────────────────────────────────────────────────
    lv_obj_t* sec_wifi = make_section(body, LV_SYMBOL_WIFI " WiFi Y RED", SEC_WIFI_Y, SEC_WIFI_H);
    s_sec[SEC_WIFI] = sec_wifi;

    make_row_label(sec_wifi, SY(18), "SSID");
    ta_ssid = make_field(sec_wifi, CFG_LBL_W, SY(18), CFG_FIELD_W, false, "Nombre red WiFi");
    lv_textarea_set_text(ta_ssid, cfg.wifi_ssid);
    lv_obj_add_event_cb(ta_ssid, ta_event_cb, LV_EVENT_FOCUSED,   nullptr);
    lv_obj_add_event_cb(ta_ssid, ta_event_cb, LV_EVENT_DEFOCUSED, nullptr);

    scan_btn = lv_btn_create(sec_wifi);
    lv_obj_set_pos(scan_btn, CFG_LBL_W + CFG_FIELD_W + SX(4), SY(18));
    lv_obj_set_size(scan_btn, CFG_SCAN_BTN_W, CFG_FIELD_H);
    lv_obj_set_style_bg_color(scan_btn, lv_color_hex(0x21262D), 0);
    lv_obj_set_style_border_color(scan_btn, C_ACCENT, 0);
    lv_obj_set_style_border_width(scan_btn, 1, 0);
    lv_obj_set_style_radius(scan_btn, 6, 0);
    lv_obj_set_style_shadow_width(scan_btn, 0, 0);
    lv_obj_add_event_cb(scan_btn, scan_btn_cb, LV_EVENT_CLICKED, nullptr);

    scan_btn_lbl = lv_label_create(scan_btn);
    lv_label_set_text(scan_btn_lbl, LV_SYMBOL_REFRESH);
    lv_obj_set_style_text_color(scan_btn_lbl, C_ACCENT, 0);
    lv_obj_set_style_text_font(scan_btn_lbl, &FONT_NORMAL, 0);
    lv_obj_center(scan_btn_lbl);

    make_row_label(sec_wifi, SY(62), "Contrase\xC3\xB1\x61");
    ta_pass = make_field(sec_wifi, CFG_LBL_W, SY(62),
                         CFG_FIELD_W + CFG_SCAN_BTN_W + SX(4), true, "Contrase\xC3\xB1\x61 WiFi");
    lv_textarea_set_text(ta_pass, cfg.wifi_pass);
    lv_obj_add_event_cb(ta_pass, ta_event_cb, LV_EVENT_FOCUSED,   nullptr);
    lv_obj_add_event_cb(ta_pass, ta_event_cb, LV_EVENT_DEFOCUSED, nullptr);
    lv_textarea_set_max_length(ta_pass, 63);
    add_rule(ta_pass, valid_wifi_pass, "Clave WiFi: vac\xC3\xAD\x61 (red abierta) o de 8 a 63 caracteres");

    // ── Sección Inversor ──────────────────────────────────────────────────
    lv_obj_t* sec_inv = make_section(body, LV_SYMBOL_EDIT " INVERSOR / DATALOGGER", SEC_INV_Y, SEC_INV_H);
    s_sec[SEC_INV] = sec_inv;

    make_row_label(sec_inv, SY(18), "IP Logger");
    ta_logger_ip = make_field(sec_inv, CFG_LBL_W, SY(18),
                              CFG_FIELD_W, false, "192.168.1.xxx");
    lv_textarea_set_text(ta_logger_ip, cfg.logger_ip);
    lv_obj_add_event_cb(ta_logger_ip, ta_event_cb, LV_EVENT_FOCUSED,   nullptr);
    lv_obj_add_event_cb(ta_logger_ip, ta_event_cb, LV_EVENT_DEFOCUSED, nullptr);
    lv_textarea_set_max_length(ta_logger_ip, 15);
    add_rule(ta_logger_ip, valid_logger_ip, "IP del logger no v\xC3\xA1lida (ej. 192.168.1.50)", "0123456789.");

    make_row_label(sec_inv, SY(62), "N\xC3\xBAm. Serie");
    ta_logger_serial = make_field(sec_inv, CFG_LBL_W, SY(62),
                                  CFG_FIELD_W + CFG_SCAN_BTN_W + SX(4), false, "Decimal (etiqueta)");
    char sbuf[16];
    snprintf(sbuf, sizeof(sbuf), "%lu", (unsigned long)cfg.logger_serial);
    lv_textarea_set_text(ta_logger_serial, sbuf);
    lv_obj_add_event_cb(ta_logger_serial, ta_event_cb, LV_EVENT_FOCUSED,   nullptr);
    lv_obj_add_event_cb(ta_logger_serial, ta_event_cb, LV_EVENT_DEFOCUSED, nullptr);
    lv_textarea_set_max_length(ta_logger_serial, 10);
    add_rule(ta_logger_serial, valid_logger_serial, "N\xC3\xBAm. de serie: solo d\xC3\xADgitos, de 1 a 4294967295", "0123456789");

    // Botón de autodetección de la IP del logger (verifica con el serie si es válido)
    logger_scan_button(sec_inv, CFG_LBL_W + CFG_FIELD_W + SX(4), SY(18), CFG_SCAN_BTN_W,
                       ta_logger_ip, ta_logger_serial);

    // ── Inversor: capacidades de la instalación ───────────────────────────
    const int FW = CFG_FIELD_W + CFG_SCAN_BTN_W + SX(4);
    make_row_label(sec_inv, SY(106), "Inv. m\xC3\xA1x W");
    lv_obj_t* ta_inv_max_w = make_field(sec_inv, CFG_LBL_W, SY(106), FW, false, "6000");
    { char b[8]; snprintf(b, sizeof(b), "%u", cfg.inv_max_w);
      lv_textarea_set_text(ta_inv_max_w, b); }
    lv_textarea_set_max_length(ta_inv_max_w, 5);
    lv_obj_add_event_cb(ta_inv_max_w, ta_event_cb, LV_EVENT_FOCUSED,   nullptr);
    lv_obj_add_event_cb(ta_inv_max_w, ta_event_cb, LV_EVENT_DEFOCUSED, nullptr);
    add_rule(ta_inv_max_w, valid_capacity, "Potencia del inversor: n\xC3\xBAmero entre 1 y 65535", "0123456789");

    make_row_label(sec_inv, SY(150), "Red m\xC3\xA1x W");
    lv_obj_t* ta_grid_max_w = make_field(sec_inv, CFG_LBL_W, SY(150), FW, false, "6000");
    { char b[8]; snprintf(b, sizeof(b), "%u", cfg.grid_max_w);
      lv_textarea_set_text(ta_grid_max_w, b); }
    lv_textarea_set_max_length(ta_grid_max_w, 5);
    lv_obj_add_event_cb(ta_grid_max_w, ta_event_cb, LV_EVENT_FOCUSED,   nullptr);
    lv_obj_add_event_cb(ta_grid_max_w, ta_event_cb, LV_EVENT_DEFOCUSED, nullptr);
    add_rule(ta_grid_max_w, valid_capacity, "Potencia de red: n\xC3\xBAmero entre 1 y 65535", "0123456789");

    make_row_label(sec_inv, SY(194), "Cap. bat. Wh");
    lv_obj_t* ta_bat_cap_w = make_field(sec_inv, CFG_LBL_W, SY(194), FW, false, "16000");
    { char b[8]; snprintf(b, sizeof(b), "%u", cfg.bat_cap_w);
      lv_textarea_set_text(ta_bat_cap_w, b); }
    lv_textarea_set_max_length(ta_bat_cap_w, 5);
    lv_obj_add_event_cb(ta_bat_cap_w, ta_event_cb, LV_EVENT_FOCUSED,   nullptr);
    lv_obj_add_event_cb(ta_bat_cap_w, ta_event_cb, LV_EVENT_DEFOCUSED, nullptr);
    add_rule(ta_bat_cap_w, valid_capacity, "Capacidad de la bater\xC3\xAD\x61: n\xC3\xBAmero entre 1 y 65535", "0123456789");

    // Capacidad que el instalador configuró en el inversor (reg. 204): si se activa, manda sobre la manual
    s_cb_bat_auto = lv_checkbox_create(sec_inv);
    lv_obj_set_pos(s_cb_bat_auto, 0, SY(240));
    lv_obj_set_style_text_font(s_cb_bat_auto, &FONT_SMALL, 0);
    lv_obj_set_style_text_color(s_cb_bat_auto, C_WHITE, 0);
    if (cfg.bat_cap_auto) lv_obj_add_state(s_cb_bat_auto, LV_STATE_CHECKED);
    bat_auto_refresh_text();

    make_row_label(sec_inv, SY(282), "Tensi\xC3\xB3n nom. V");
    lv_obj_t* ta_bat_vnom = make_field(sec_inv, CFG_LBL_W, SY(282), FW, false, "51.2");
    { char b[8]; snprintf(b, sizeof(b), "%u.%u", (unsigned)(cfg.bat_vnom_dv / 10), (unsigned)(cfg.bat_vnom_dv % 10));
      lv_textarea_set_text(ta_bat_vnom, b); }
    lv_textarea_set_max_length(ta_bat_vnom, 5);
    lv_obj_add_event_cb(ta_bat_vnom, ta_event_cb, LV_EVENT_FOCUSED,   nullptr);
    lv_obj_add_event_cb(ta_bat_vnom, ta_event_cb, LV_EVENT_DEFOCUSED, nullptr);
    add_rule(ta_bat_vnom, valid_battery_voltage, "Tensi\xC3\xB3n nominal: entre 10 y 100 V (p. ej. 51.2)", "0123456789.");

    // Interruptor general de la pantalla Control: sin él, solo consulta (se guarda con «Guardar»)
    s_cb_inv_write = lv_checkbox_create(sec_inv);
    lv_obj_set_pos(s_cb_inv_write, 0, SY(328));
    lv_checkbox_set_text(s_cb_inv_write, "Permitir cambios en el inversor (pantalla Control)");
    lv_obj_set_style_text_font(s_cb_inv_write, &FONT_SMALL, 0);
    lv_obj_set_style_text_color(s_cb_inv_write, C_WHITE, 0);
    if (control_screen_writable()) lv_obj_add_state(s_cb_inv_write, LV_STATE_CHECKED);

    // PIN opcional de la pantalla Control (se guarda con «Guardar»; el campo nunca muestra el guardado)
    s_cb_inv_pin = lv_checkbox_create(sec_inv);
    lv_obj_set_pos(s_cb_inv_pin, 0, SY(372));
    lv_checkbox_set_text(s_cb_inv_pin, "Pedir PIN para aplicar cambios y perfiles");
    lv_obj_set_style_text_font(s_cb_inv_pin, &FONT_SMALL, 0);
    lv_obj_set_style_text_color(s_cb_inv_pin, C_WHITE, 0);
    if (control_screen_has_pin()) lv_obj_add_state(s_cb_inv_pin, LV_STATE_CHECKED);
    make_row_label(sec_inv, SY(410), "PIN Control");
    s_ta_inv_pin = make_field(sec_inv, CFG_LBL_W, SY(410), FW, true,
                              control_screen_has_pin() ? "Guardado (escribe otro)" : "4 cifras");
    lv_textarea_set_max_length(s_ta_inv_pin, 4);
    lv_obj_add_event_cb(s_ta_inv_pin, ta_event_cb, LV_EVENT_FOCUSED,   nullptr);
    lv_obj_add_event_cb(s_ta_inv_pin, ta_event_cb, LV_EVENT_DEFOCUSED, nullptr);
    add_rule(s_ta_inv_pin, valid_pin_field, "PIN: 4 cifras", "0123456789");

    s_ta_inv_max_w  = ta_inv_max_w;
    s_ta_grid_max_w = ta_grid_max_w;
    s_ta_bat_cap_w  = ta_bat_cap_w;
    s_ta_bat_vnom   = ta_bat_vnom;

    // ── Sección Batería: configuración leída del inversor (solo consulta) ─────
    {
        lv_obj_t* sec_batt = make_section(body, LV_SYMBOL_BATTERY_FULL " BATER\xC3\x8D\x41 Y PROGRAMACI\xC3\x93N",
                                          SEC_INV_Y, SY(100));
        s_sec[SEC_BATT] = sec_batt;
        lv_obj_set_height(sec_batt, inverter_view_build(sec_batt) + CFG_SEC_PAD * 2);
    }

    // ── Sección Gráfica ───────────────────────────────────────────────────────
    // h=100: fila checkbox(16+10) + fila label/valor(20) + fila slider(24) + padding
    lv_obj_t* sec_chart = make_section(body, LV_SYMBOL_CHART " GR\xC3\x81\x46ICA", SEC_CHART_Y, SEC_CHART_H);
    s_sec[SEC_CHART] = sec_chart;

    // Fila 1: checkbox autoescalado  (y=16)
    cb_autoscale = lv_checkbox_create(sec_chart);
    lv_obj_set_pos(cb_autoscale, 0, SY(16));
    lv_checkbox_set_text(cb_autoscale, "Autoescalado");
    lv_obj_set_style_text_font(cb_autoscale, &FONT_SMALL, 0);
    lv_obj_set_style_text_color(cb_autoscale, C_WHITE, 0);
    if (ccfg.autoscale) lv_obj_add_state(cb_autoscale, LV_STATE_CHECKED);

    // Fila 2: "Max kW:" a la izquierda, valor numérico a la derecha  (y=44)
    lv_obj_t* lkw = lv_label_create(sec_chart);
    lv_obj_set_pos(lkw, 0, SY(46));
    lv_obj_set_style_text_font(lkw, &FONT_SMALL, 0);
    lv_obj_set_style_text_color(lkw, C_MUTED, 0);
    lv_label_set_text(lkw, "M\xC3\xA1x kW:");

    lv_obj_t* CFG_LBL_kw_val = lv_label_create(sec_chart);
    lv_obj_set_pos(CFG_LBL_kw_val, SX(70), SY(46));
    lv_obj_set_style_text_font(CFG_LBL_kw_val, &FONT_SMALL, 0);
    lv_obj_set_style_text_color(CFG_LBL_kw_val, C_WHITE, 0);
    char kwbuf[8];
    snprintf(kwbuf, sizeof(kwbuf), "%d kW", ccfg.max_kw);
    lv_label_set_text(CFG_LBL_kw_val, kwbuf);

    // Fila 3: slider ocupando todo el ancho menos márgenes  (y=66)
    // Margen derecho de 16px para que el knob no sobresalga nunca
    lv_obj_t* slider_kw = lv_slider_create(sec_chart);
    lv_obj_set_pos(slider_kw, 0, SY(68));
    lv_obj_set_size(slider_kw, CFG_SECTION_W - CFG_SEC_PAD * 2 - SX(16), SY(16));
    lv_slider_set_range(slider_kw, 1, 20);
    lv_slider_set_value(slider_kw, ccfg.max_kw, LV_ANIM_OFF);
    lv_obj_set_style_bg_color(slider_kw, C_BTN,                   LV_PART_INDICATOR);
    lv_obj_set_style_bg_color(slider_kw, lv_color_hex(0x21262D),  LV_PART_MAIN);
    lv_obj_set_style_bg_color(slider_kw, C_WHITE,                 LV_PART_KNOB);
    lv_obj_set_style_pad_all(slider_kw,  4,                       LV_PART_KNOB);

    slider_kw_global = slider_kw;

    lv_obj_add_event_cb(slider_kw, [](lv_event_t* e) {
        lv_obj_t* sl  = (lv_obj_t*)lv_event_get_target(e);
        lv_obj_t* lbl = (lv_obj_t*)lv_event_get_user_data(e);
        char buf[8];
        snprintf(buf, sizeof(buf), "%d kW", (int)lv_slider_get_value(sl));
        lv_label_set_text(lbl, buf);
    }, LV_EVENT_VALUE_CHANGED, CFG_LBL_kw_val);

    // ── «WiFi y red»: estado de la conexión, mDNS y zona horaria (debajo de SSID y clave) ──────────
    lv_obj_t* sec_net = sec_wifi;
    lbl_ip   = make_info_row(sec_net, NET_OFF + SY(18), "IP ESP32");
    lbl_rssi = make_info_row(sec_net, NET_OFF + SY(38), "Se\xC3\xB1\x61l WiFi");

    make_row_label(sec_net, NET_OFF + SY(62), "mDNS");
    s_ta_mdns = make_field(sec_net, CFG_LBL_W, NET_OFF + SY(62),
                           CFG_FIELD_W + CFG_SCAN_BTN_W + SX(4), false, MDNS_HOSTNAME);
    lv_textarea_set_text(s_ta_mdns, cfg.mdns_hostname);
    lv_textarea_set_max_length(s_ta_mdns, 31);
    lv_obj_add_event_cb(s_ta_mdns, ta_event_cb, LV_EVENT_FOCUSED,   nullptr);
    lv_obj_add_event_cb(s_ta_mdns, ta_event_cb, LV_EVENT_DEFOCUSED, nullptr);
    add_rule(s_ta_mdns, valid_mdns, "mDNS: letras, n\xC3\xBAmeros y guiones (m\xC3\xA1x. 31), sin guion al principio ni al final",
             "abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789-");

    // Zona horaria (DEYE-74): un cambio reinicia, porque los epochs de medianoche del
    // histórico y de la caché se calculan con la zona vigente al arrancar
    make_row_label(sec_net, NET_OFF + SY(106), "Zona hor.");
    s_dd_tz = lv_dropdown_create(sec_net);
    {
        String opts;
        for (size_t i = 0; i < TZ_PRESET_COUNT; i++) { if (i) opts += "\n"; opts += TZ_PRESETS[i].label; }
        lv_dropdown_set_options(s_dd_tz, opts.c_str());
    }
    lv_dropdown_set_selected(s_dd_tz, Storage.loadTimezone());
    lv_obj_set_pos(s_dd_tz, CFG_LBL_W, NET_OFF + SY(106));
    lv_obj_set_size(s_dd_tz, CFG_FIELD_W + CFG_SCAN_BTN_W + SX(4), CFG_FIELD_H);
    lv_obj_set_style_bg_color(s_dd_tz, lv_color_hex(0x21262D), 0);
    lv_obj_set_style_text_color(s_dd_tz, C_WHITE, 0);
    lv_obj_set_style_text_font(s_dd_tz, &FONT_SMALL, 0);
    lv_obj_set_style_border_color(s_dd_tz, C_ACCENT, 0);
    lv_obj_set_style_border_width(s_dd_tz, 1, 0);
    lv_obj_set_style_pad_ver(s_dd_tz, 4, 0);
    lv_obj_t* tz_list = lv_dropdown_get_list(s_dd_tz);
    lv_obj_set_style_bg_color(tz_list, C_LIST, 0);
    lv_obj_set_style_text_color(tz_list, C_WHITE, 0);
    lv_obj_set_style_text_font(tz_list, &FONT_SMALL, 0);
    lv_obj_set_style_border_color(tz_list, C_ACCENT, 0);
    // Al tocarlo, antes de abrirse, se sube hasta arriba del área desplazable: así la lista cabe
    // hacia abajo (el hueco TZ_ROOM bajo la fila permite subirla también en las pantallas pequeñas)
    lv_obj_add_event_cb(s_dd_tz, [](lv_event_t* e) {
        lv_obj_t* dd = (lv_obj_t*)lv_event_get_target(e);
        if (lv_dropdown_is_open(dd)) return;
        lv_area_t a, b;
        lv_obj_get_coords(dd, &a);
        lv_obj_get_coords(s_body, &b);
        lv_obj_scroll_to_y(s_body, lv_obj_get_scroll_y(s_body) + (a.y1 - b.y1) - SY(4), LV_ANIM_OFF);
        lv_obj_update_layout(s_body);
    }, LV_EVENT_PRESSED, nullptr);

    // ── Sección Telegram ──────────────────────────────────────────────────
    TelegramConfig tgcfg = Storage.loadTelegramConfig();

    lv_obj_t* sec_tg = make_section(body, LV_SYMBOL_BELL " TELEGRAM", SEC_TG_Y, SEC_TG_H);
    s_sec[SEC_TG] = sec_tg;

    // Token
    make_row_label(sec_tg, SY(18), "Bot Token");
    lv_obj_t* ta_token = make_field(sec_tg, CFG_LBL_W, SY(18),
                                     CFG_SECTION_W - CFG_LBL_W - CFG_SEC_PAD, false, "123456:ABC...");
    lv_textarea_set_max_length(ta_token, sizeof(tgcfg.token) - 1);
    lv_textarea_set_text(ta_token, tgcfg.token);
    lv_obj_add_event_cb(ta_token, ta_event_cb, LV_EVENT_FOCUSED,   nullptr);
    lv_obj_add_event_cb(ta_token, ta_event_cb, LV_EVENT_DEFOCUSED, nullptr);
    add_rule(ta_token, valid_tg_token, "Token de Telegram no v\xC3\xA1lido (formato 123456789:AAH...)");

    // Chat ID
    make_row_label(sec_tg, SY(62), "Chat ID");
    lv_obj_t* ta_chatid = make_field(sec_tg, CFG_LBL_W, SY(62),
                                      CFG_FIELD_W + CFG_SCAN_BTN_W + SX(4), false, "-100123456789");
    lv_textarea_set_max_length(ta_chatid, sizeof(tgcfg.chat_id) - 1);
    lv_textarea_set_text(ta_chatid, tgcfg.chat_id);
    lv_obj_add_event_cb(ta_chatid, ta_event_cb, LV_EVENT_FOCUSED,   nullptr);
    lv_obj_add_event_cb(ta_chatid, ta_event_cb, LV_EVENT_DEFOCUSED, nullptr);
    add_rule(ta_chatid, valid_tg_chat, "Chat ID: un n\xC3\xBAmero (ej. -100123456789)", "-0123456789");

    // Umbral de aviso batería
    lv_obj_t* CFG_LBL_warn = lv_label_create(sec_tg);
    lv_obj_set_pos(CFG_LBL_warn, 0, SY(106));
    lv_obj_set_style_text_font(CFG_LBL_warn, &FONT_SMALL, 0);
    lv_obj_set_style_text_color(CFG_LBL_warn, C_MUTED, 0);
    lv_label_set_text(CFG_LBL_warn, "Aviso bat.:");

    lv_obj_t* CFG_LBL_warn_val = lv_label_create(sec_tg);
    lv_obj_set_pos(CFG_LBL_warn_val, SX(90), SY(106));
    lv_obj_set_style_text_font(CFG_LBL_warn_val, &FONT_SMALL, 0);
    lv_obj_set_style_text_color(CFG_LBL_warn_val, C_WHITE, 0);
    char warnbuf[8];
    snprintf(warnbuf, sizeof(warnbuf), "%d%%", tgcfg.batt_warn);
    lv_label_set_text(CFG_LBL_warn_val, warnbuf);

    lv_obj_t* slider_warn = lv_slider_create(sec_tg);
    lv_obj_set_pos(slider_warn, SX(134), SY(110));
    lv_obj_set_size(slider_warn, CFG_SECTION_W - SX(150), SY(16));
    lv_slider_set_range(slider_warn, 5, 95);
    lv_slider_set_value(slider_warn, tgcfg.batt_warn, LV_ANIM_OFF);
    lv_obj_set_style_bg_color(slider_warn, lv_color_hex(0xF5C518),  LV_PART_INDICATOR);
    lv_obj_set_style_bg_color(slider_warn, lv_color_hex(0x21262D),  LV_PART_MAIN);
    lv_obj_set_style_bg_color(slider_warn, C_WHITE,                  LV_PART_KNOB);
    lv_obj_set_style_pad_all(slider_warn, 4,                         LV_PART_KNOB);
    lv_obj_add_event_cb(slider_warn, [](lv_event_t* e) {
        lv_obj_t* sl  = (lv_obj_t*)lv_event_get_target(e);
        lv_obj_t* lbl = (lv_obj_t*)lv_event_get_user_data(e);
        char buf[8];
        snprintf(buf, sizeof(buf), "%d%%", (int)lv_slider_get_value(sl));
        lv_label_set_text(lbl, buf);
    }, LV_EVENT_VALUE_CHANGED, CFG_LBL_warn_val);

    // Umbral crítico batería
    lv_obj_t* CFG_LBL_thr = lv_label_create(sec_tg);
    lv_obj_set_pos(CFG_LBL_thr, 0, SY(132));
    lv_obj_set_style_text_font(CFG_LBL_thr, &FONT_SMALL, 0);
    lv_obj_set_style_text_color(CFG_LBL_thr, C_MUTED, 0);
    lv_label_set_text(CFG_LBL_thr, "Cr\xC3\xADtico:");

    lv_obj_t* CFG_LBL_thr_val = lv_label_create(sec_tg);
    lv_obj_set_pos(CFG_LBL_thr_val, SX(90), SY(132));
    lv_obj_set_style_text_font(CFG_LBL_thr_val, &FONT_SMALL, 0);
    lv_obj_set_style_text_color(CFG_LBL_thr_val, C_WHITE, 0);
    char thrbuf[8];
    snprintf(thrbuf, sizeof(thrbuf), "%d%%", tgcfg.batt_threshold);
    lv_label_set_text(CFG_LBL_thr_val, thrbuf);

    lv_obj_t* slider_thr = lv_slider_create(sec_tg);
    lv_obj_set_pos(slider_thr, SX(134), SY(136));
    lv_obj_set_size(slider_thr, CFG_SECTION_W - SX(150), SY(16));
    lv_slider_set_range(slider_thr, 5, 50);
    lv_slider_set_value(slider_thr, tgcfg.batt_threshold, LV_ANIM_OFF);
    lv_obj_set_style_bg_color(slider_thr, lv_color_hex(0xE74C3C),   LV_PART_INDICATOR);
    lv_obj_set_style_bg_color(slider_thr, lv_color_hex(0x21262D),   LV_PART_MAIN);
    lv_obj_set_style_bg_color(slider_thr, C_WHITE,                   LV_PART_KNOB);
    lv_obj_set_style_pad_all(slider_thr, 4,                          LV_PART_KNOB);
    lv_obj_add_event_cb(slider_thr, [](lv_event_t* e) {
        lv_obj_t* sl  = (lv_obj_t*)lv_event_get_target(e);
        lv_obj_t* lbl = (lv_obj_t*)lv_event_get_user_data(e);
        char buf[8];
        snprintf(buf, sizeof(buf), "%d%%", (int)lv_slider_get_value(sl));
        lv_label_set_text(lbl, buf);
    }, LV_EVENT_VALUE_CHANGED, CFG_LBL_thr_val);

    // Checkboxes de alertas
    lv_obj_t* cb_solar = lv_checkbox_create(sec_tg);
    lv_obj_set_pos(cb_solar, 0, SY(158));
    lv_checkbox_set_text(cb_solar, "Solar");
    lv_obj_set_style_text_font(cb_solar, &FONT_SMALL, 0);
    lv_obj_set_style_text_color(cb_solar, C_WHITE, 0);
    if (tgcfg.notify_solar) lv_obj_add_state(cb_solar, LV_STATE_CHECKED);

    lv_obj_t* cb_grid = lv_checkbox_create(sec_tg);
    lv_obj_set_pos(cb_grid, SX(90), SY(158));
    lv_checkbox_set_text(cb_grid, "Red");
    lv_obj_set_style_text_font(cb_grid, &FONT_SMALL, 0);
    lv_obj_set_style_text_color(cb_grid, C_WHITE, 0);
    if (tgcfg.notify_grid) lv_obj_add_state(cb_grid, LV_STATE_CHECKED);

    lv_obj_t* cb_logger = lv_checkbox_create(sec_tg);
    lv_obj_set_pos(cb_logger, SX(165), SY(158));
    lv_checkbox_set_text(cb_logger, "Logger");
    lv_obj_set_style_text_font(cb_logger, &FONT_SMALL, 0);
    lv_obj_set_style_text_color(cb_logger, C_WHITE, 0);
    if (tgcfg.notify_logger) lv_obj_add_state(cb_logger, LV_STATE_CHECKED);

    // Informe diario (DEYE-71), en una fila propia debajo de los avisos
    lv_obj_t* cb_report = lv_checkbox_create(sec_tg);
    lv_obj_set_pos(cb_report, SX(90), SY(188));
    lv_checkbox_set_text(cb_report, "Informe diario (21:00)");
    lv_obj_set_style_text_font(cb_report, &FONT_SMALL, 0);
    lv_obj_set_style_text_color(cb_report, C_WHITE, 0);
    if (tgcfg.notify_report) lv_obj_add_state(cb_report, LV_STATE_CHECKED);
    s_cb_tg_report = cb_report;

    // Botón de prueba
    lv_obj_t* btn_test = lv_btn_create(sec_tg);
    lv_obj_set_pos(btn_test, CFG_SECTION_W - CFG_SEC_PAD*2 - SX(110), SY(154));
    lv_obj_set_size(btn_test, SX(110), SY(30));
    lv_obj_set_style_bg_color(btn_test, lv_color_hex(0x2D7D46), 0);
    lv_obj_set_style_radius(btn_test, 6, 0);
    lv_obj_add_event_cb(btn_test, [](lv_event_t*) {
        Telegram.enqueueAlert(AlertType::TEST);
    }, LV_EVENT_CLICKED, nullptr);
    lv_obj_t* CFG_LBL_test = lv_label_create(btn_test);
    lv_label_set_text(CFG_LBL_test, LV_SYMBOL_BELL " Probar");
    lv_obj_set_style_text_font(CFG_LBL_test, &FONT_SMALL, 0);
    lv_obj_center(CFG_LBL_test);

    // Guardar referencias para save_btn_cb
    s_ta_tg_token   = ta_token;
    s_ta_tg_chatid  = ta_chatid;
    s_slider_tg_warn = slider_warn;
    s_slider_tg_thr  = slider_thr;
    s_cb_tg_solar   = cb_solar;
    s_cb_tg_grid    = cb_grid;
    s_cb_tg_logger  = cb_logger;

    // ── Sección PANTALLA ──────────────────────────────────────────────────
    BacklightConfig blcfg = Storage.loadBacklightConfig();

    // Altura: igual que antes + 1 fila extra (SS16 + 10) para brillo operación
    const int SEC_BL_Y    = SEC_TG_Y + SEC_TG_H + SY(4);
    const int SEC_BL_H    = SY(256);
    const int SEC_ADMIN_Y = SEC_BL_Y + SEC_BL_H + SY(4);
    const int SEC_ADMIN_H = CFG_FIELD_H + CFG_SEC_PAD*2 + SY(50);
    const int SEC_DATA_Y  = SEC_ADMIN_Y + SEC_ADMIN_H + SY(4);
    const int SEC_DATA_H  = CFG_FIELD_H + CFG_SEC_PAD*2 + SY(50);

    lv_obj_t* sec_bl = make_section(body,
                        LV_SYMBOL_EYE_OPEN " PANTALLA", SEC_BL_Y, SEC_BL_H);
    s_sec[SEC_PANT] = sec_bl;

    // Fila 1: Brillo de operación (mientras se toca la pantalla)
    const int R1 = SY(18);
    s_slider_bl_op = make_slider_row(sec_bl, R1,
        "Brillo operaci\xC3\xB3n:", 10, 100, blcfg.op_pct,
        &s_lbl_bl_op, "%", bl_pct_cb);

    // Fila 2: Brillo diurno en reposo
    const int R2 = R1 + SS(16) + SY(10);
    s_slider_bl_norm = make_slider_row(sec_bl, R2,
        "Brillo diurno:", 0, 100, blcfg.normal_pct,
        &s_lbl_bl_norm, "%", bl_pct_cb);

    // Fila 3: Brillo reducido (nocturno en reposo)
    const int R3_RED = R2 + SS(16) + SY(10);
    s_slider_bl_red = make_slider_row(sec_bl, R3_RED,
        "Brillo reducido:", 0, 100, blcfg.reduced_pct,
        &s_lbl_bl_red, "%", bl_pct_cb);

    // Fila 4: Checkbox inactividad + slider segundos
    const int R3 = R3_RED + SS(16) + SY(10);
    s_cb_bl_inact = lv_checkbox_create(sec_bl);
    lv_obj_set_pos(s_cb_bl_inact, 0, R3);
    lv_checkbox_set_text(s_cb_bl_inact, "Reducir con inactividad");
    lv_obj_set_style_text_font(s_cb_bl_inact, &FONT_SMALL, 0);
    lv_obj_set_style_text_color(s_cb_bl_inact, C_WHITE, 0);
    if (blcfg.inactivity_enabled) lv_obj_add_state(s_cb_bl_inact, LV_STATE_CHECKED);

    const int R3B = R3 + SY(22);
    s_slider_bl_inact = make_slider_row(sec_bl, R3B,
        "Espera:", 1, 18, blcfg.inactivity_div10,
        &s_lbl_bl_inact, "s", bl_inact_cb);
    // Corregir el label inicial (muestra div10 * 10)
    char ibuf[8];
    snprintf(ibuf, sizeof(ibuf), "%ds", blcfg.inactivity_div10 * 10);
    lv_label_set_text(s_lbl_bl_inact, ibuf);

    // Fila 4: Checkbox horario nocturno
    const int R4 = R3B + SS(16) + SY(10);
    s_cb_bl_night = lv_checkbox_create(sec_bl);
    lv_obj_set_pos(s_cb_bl_night, 0, R4);
    lv_checkbox_set_text(s_cb_bl_night, LV_SYMBOL_MOON " Horario nocturno");
    lv_obj_set_style_text_font(s_cb_bl_night, &FONT_SMALL, 0);
    lv_obj_set_style_text_color(s_cb_bl_night, C_WHITE, 0);
    if (blcfg.night_enabled) lv_obj_add_state(s_cb_bl_night, LV_STATE_CHECKED);

    // Fila 5: slider de rango para el horario nocturno
    // knob izquierdo = fin de noche (madrugada), knob derecho = inicio de noche (tarde)
    const int R5 = R4 + SY(22);

    s_lbl_bl_night = lv_label_create(sec_bl);
    lv_obj_set_pos(s_lbl_bl_night, 0, R5 + SY(2));
    lv_obj_set_style_text_font(s_lbl_bl_night, &FONT_SMALL, 0);
    lv_obj_set_style_text_color(s_lbl_bl_night, C_WHITE, 0);
    {
        // Garantizar que end_h < start_h para que el range slider sea válido
        uint8_t ns = blcfg.night_start_h;
        uint8_t ne = blcfg.night_end_h;
        if (ne >= ns) { ne = 6; ns = 22; }
        char nbuf[16];
        snprintf(nbuf, sizeof(nbuf), "%02dh a %02dh", ns, ne);
        lv_label_set_text(s_lbl_bl_night, nbuf);

        int night_w = CFG_SECTION_W - CFG_SEC_PAD * 2 - SX(22);
        s_slider_bl_night = lv_slider_create(sec_bl);
        lv_obj_set_pos(s_slider_bl_night, SX(8), R5 + SY(24));
        lv_obj_set_size(s_slider_bl_night, night_w, SS(16));
        lv_slider_set_mode(s_slider_bl_night, LV_SLIDER_MODE_RANGE);
        lv_slider_set_range(s_slider_bl_night, 0, 23);
        lv_slider_set_left_value(s_slider_bl_night, ne, LV_ANIM_OFF);  // fin (izq)
        lv_slider_set_value(s_slider_bl_night,      ns, LV_ANIM_OFF);  // inicio (der)
        // Fondo oscuro = noche; indicador claro = franja de día entre los knobs
        lv_obj_set_style_bg_color(s_slider_bl_night, lv_color_hex(0x1A237E), LV_PART_MAIN);
        lv_obj_set_style_bg_opa(s_slider_bl_night, LV_OPA_COVER,             LV_PART_MAIN);
        lv_obj_set_style_bg_color(s_slider_bl_night, lv_color_hex(0xB0BEC5), LV_PART_INDICATOR);
        lv_obj_set_style_bg_opa(s_slider_bl_night, LV_OPA_COVER,             LV_PART_INDICATOR);
        lv_obj_set_style_bg_color(s_slider_bl_night, lv_color_hex(0xFFB300), LV_PART_KNOB);
        lv_obj_set_style_pad_all(s_slider_bl_night, SX(4),                   LV_PART_KNOB);
        lv_obj_add_event_cb(s_slider_bl_night, bl_night_range_cb,
                             LV_EVENT_VALUE_CHANGED, s_lbl_bl_night);
    }

    // Fila 6: modo reloj en reposo (DEYE-54) — tras el slider del horario nocturno
    {
        const int R6 = R5 + SY(24) + SS(16) + SY(8);
        s_cb_clock = lv_checkbox_create(sec_bl);
        lv_obj_set_pos(s_cb_clock, 0, R6);
        lv_checkbox_set_text(s_cb_clock, "Reloj en reposo");
        lv_obj_set_style_text_font(s_cb_clock, &FONT_SMALL, 0);
        lv_obj_set_style_text_color(s_cb_clock, C_WHITE, 0);
        if (clock_mode_enabled()) lv_obj_add_state(s_cb_clock, LV_STATE_CHECKED);

    }

    build_weather_section(body, SEC_BL_Y);

    // ── Sección Acceso Web ────────────────────────────────────────────────────
    {
        String pw_status = Storage.loadAdminPassword().isEmpty()
            ? "Sin clave: web admin/OTA bloqueadas"
            : "Contrase\xC3\xB1\x61 configurada";

        lv_obj_t* sec_admin = make_section(body,
            LV_SYMBOL_WARNING " ACCESO WEB", SEC_ADMIN_Y, SEC_ADMIN_H);
        s_sec[SEC_ADMIN] = sec_admin;

        lv_obj_t* lbl_pw_st = lv_label_create(sec_admin);
        lv_obj_set_pos(lbl_pw_st, 0, SY(18));
        lv_obj_set_style_text_font(lbl_pw_st, &FONT_SMALL, 0);
        lv_obj_set_style_text_color(lbl_pw_st,
            Storage.loadAdminPassword().isEmpty() ? C_WARN : C_OK, 0);
        lv_label_set_text(lbl_pw_st, pw_status.c_str());

        make_row_label(sec_admin, SY(40), "Nueva clave");
        s_ta_admin_pass = make_field(sec_admin, CFG_LBL_W, SY(40),
            CFG_SECTION_W - CFG_LBL_W - CFG_SEC_PAD*2, true, "Nueva contrase\xC3\xB1\x61 web...");
        lv_obj_add_event_cb(s_ta_admin_pass, ta_event_cb, LV_EVENT_FOCUSED,   nullptr);
        lv_obj_add_event_cb(s_ta_admin_pass, ta_event_cb, LV_EVENT_DEFOCUSED, nullptr);
        lv_textarea_set_max_length(s_ta_admin_pass, 63);
        add_rule(s_ta_admin_pass, valid_admin_pass, "La clave web debe tener al menos 8 caracteres");
    }

    // ── Sección Datos históricos ─────────────────────────────────────────────
    {
        lv_obj_t* sec_data = make_section(body,
            LV_SYMBOL_TRASH " DATOS HIST\xC3\x93RICOS", SEC_DATA_Y, SEC_DATA_H);
        s_sec[SEC_DATA] = sec_data;

        lv_obj_t* lbl_data_info = lv_label_create(sec_data);
        lv_obj_set_pos(lbl_data_info, 0, SY(18));
        lv_obj_set_style_text_font(lbl_data_info, &FONT_SMALL, 0);
        lv_obj_set_style_text_color(lbl_data_info, C_MUTED2, 0);
        lv_label_set_text(lbl_data_info,
            "Borra todas las medidas guardadas (5 min, horarias y diarias).");

        lv_obj_t* btn_wipe = lv_btn_create(sec_data);
        lv_obj_set_pos(btn_wipe, 0, SY(40));
        lv_obj_set_size(btn_wipe, CFG_SECTION_W - CFG_SEC_PAD*2, CFG_FIELD_H);
        lv_obj_set_style_bg_color(btn_wipe, lv_color_hex(0x7D2020), 0);
        lv_obj_set_style_radius(btn_wipe, 6, 0);
        lv_obj_add_event_cb(btn_wipe, data_wipe_btn_cb, LV_EVENT_CLICKED, nullptr);
        lv_obj_t* wipe_lbl = lv_label_create(btn_wipe);
        lv_label_set_text(wipe_lbl, LV_SYMBOL_TRASH " Borrar todo el historial");
        lv_obj_set_style_text_font(wipe_lbl, &FONT_SMALL, 0);
        lv_obj_center(wipe_lbl);
    }

    // ── Sección Actualizaciones: información del sistema + firmware desde GitHub ─────────────
    {
        // Disposición (sin scroll en las placas grandes): [Buscar | estado] / 6 filas de información /
        // [versión a instalar | Instalar]
        const int ROW = SY(18), IW = CFG_SECTION_W - CFG_SEC_PAD*2;
        const int BW  = IW * 38 / 100;                           // ancho de los botones
        const int Y_TOP  = SY(18);
        const int Y_INFO = Y_TOP + CFG_FIELD_H + SY(8);
        const int Y_DD   = Y_INFO + 6*ROW + SY(8);
        const int SEC_UPD_H = Y_DD + CFG_FIELD_H + CFG_SEC_PAD*2;
        lv_obj_t* sec_upd = make_section(body, LV_SYMBOL_DOWNLOAD " ACTUALIZACIONES", SEC_BL_Y, SEC_UPD_H);
        s_sec[SEC_UPD] = sec_upd;

        s_upd_ver   = make_info_row(sec_upd, Y_INFO + 0*ROW, "Versi\xC3\xB3n");
        s_upd_env   = make_info_row(sec_upd, Y_INFO + 1*ROW, "Placa");
        s_upd_model = make_info_row(sec_upd, Y_INFO + 2*ROW, "Modelo datos");
        s_upd_up    = make_info_row(sec_upd, Y_INFO + 3*ROW, "En marcha");
        s_upd_mem   = make_info_row(sec_upd, Y_INFO + 4*ROW, "RAM libre");
        s_upd_fs    = make_info_row(sec_upd, Y_INFO + 5*ROW, "Almacenam.");
        lv_obj_t* vals[] = { s_upd_ver, s_upd_env, s_upd_model, s_upd_up, s_upd_mem, s_upd_fs };
        for (lv_obj_t* v : vals) {
            lv_obj_set_width(v, IW - CFG_LBL_W);
            lv_label_set_long_mode(v, LV_LABEL_LONG_CLIP);
        }

        // Estado de la consulta/instalación, a la derecha del botón Buscar (hasta 2 líneas)
        s_upd_status = lv_label_create(sec_upd);
        lv_obj_set_pos(s_upd_status, BW + SX(10), Y_TOP);
        lv_obj_set_size(s_upd_status, IW - BW - SX(10), CFG_FIELD_H);
        lv_label_set_long_mode(s_upd_status, LV_LABEL_LONG_WRAP);
        lv_obj_set_style_text_font(s_upd_status, &FONT_SMALL, 0);
        lv_obj_set_style_text_color(s_upd_status, C_MUTED, 0);
        lv_label_set_text(s_upd_status, "");

        // Versión a instalar (aparece tras una consulta correcta); se abre hacia arriba para no salirse de la pantalla
        s_upd_dd = lv_dropdown_create(sec_upd);
        lv_dropdown_set_options(s_upd_dd, " ");
        lv_dropdown_set_dir(s_upd_dd, LV_DIR_TOP);
        lv_obj_set_pos(s_upd_dd, 0, Y_DD);
        lv_obj_set_size(s_upd_dd, IW - BW - SX(8), CFG_FIELD_H);
        lv_obj_set_style_bg_color(s_upd_dd, lv_color_hex(0x21262D), 0);
        lv_obj_set_style_text_color(s_upd_dd, C_WHITE, 0);
        lv_obj_set_style_text_font(s_upd_dd, &FONT_SMALL, 0);
        lv_obj_set_style_border_color(s_upd_dd, C_ACCENT, 0);
        lv_obj_set_style_border_width(s_upd_dd, 1, 0);
        lv_obj_set_style_pad_ver(s_upd_dd, 4, 0);
        lv_obj_t* upd_list = lv_dropdown_get_list(s_upd_dd);
        lv_obj_set_style_bg_color(upd_list, C_LIST, 0);
        lv_obj_set_style_text_color(upd_list, C_WHITE, 0);
        lv_obj_set_style_text_font(upd_list, &FONT_SMALL, 0);
        lv_obj_set_style_border_color(upd_list, C_ACCENT, 0);
        lv_obj_add_event_cb(s_upd_dd, upd_dd_cb, LV_EVENT_VALUE_CHANGED, nullptr);
        lv_obj_add_flag(s_upd_dd, LV_OBJ_FLAG_HIDDEN);

        auto mk_btn = [&](int x, int y, lv_color_t bg, const char* txt, lv_event_cb_t cb, lv_obj_t** lbl_out) {
            lv_obj_t* b = lv_btn_create(sec_upd);
            lv_obj_set_pos(b, x, y);
            lv_obj_set_size(b, BW, CFG_FIELD_H);
            lv_obj_set_style_bg_color(b, bg, 0);
            lv_obj_set_style_bg_opa(b, LV_OPA_50, LV_STATE_DISABLED);
            lv_obj_set_style_radius(b, 6, 0);
            lv_obj_add_event_cb(b, cb, LV_EVENT_CLICKED, nullptr);
            lv_obj_t* l = lv_label_create(b);
            lv_label_set_text(l, txt);
            lv_obj_set_style_text_font(l, &FONT_SMALL, 0);
            lv_obj_center(l);
            if (lbl_out) *lbl_out = l;
            return b;
        };
        s_upd_btn_check = mk_btn(0, Y_TOP, C_BTN, LV_SYMBOL_REFRESH " Buscar", upd_check_cb, nullptr);
        s_upd_btn_inst  = mk_btn(IW - BW, Y_DD, lv_color_hex(0x2D7D46), LV_SYMBOL_DOWNLOAD " Instalar", upd_install_cb, &s_upd_inst_lbl);
        lv_obj_add_flag(s_upd_btn_inst, LV_OBJ_FLAG_HIDDEN);
    }

    // ── Barra inferior fija: Reiniciar sin guardar · estado · Guardar ──────
    // Siempre a la vista, también con una sección larga desplazada. El estado va entre los dos botones,
    // por encima de los puntos de página.
    const int bot_y = SCREEN_HEIGHT - CFG_BOT_H + SY(2);
    lv_obj_t* btn_rst = lv_btn_create(parent);
    s_btn_restart = btn_rst;
    lv_obj_set_style_pad_hor(btn_rst, SX(10), 0);
    lv_obj_set_size(btn_rst, LV_SIZE_CONTENT, CFG_BTN_H);
    lv_obj_set_pos(btn_rst, SX(10), bot_y);
    lv_obj_set_style_bg_color(btn_rst, lv_color_hex(0x7D2020), 0);
    lv_obj_set_style_radius(btn_rst, 6, 0);
    lv_obj_set_style_shadow_width(btn_rst, 0, 0);
    lv_obj_add_event_cb(btn_rst, restart_btn_cb, LV_EVENT_CLICKED, nullptr);
    lv_obj_t* rst_lbl = lv_label_create(btn_rst);
    lv_label_set_text(rst_lbl, LV_SYMBOL_LOOP " Reiniciar sin guardar");
    lv_obj_set_style_text_font(rst_lbl, &FONT_SMALL, 0);
    lv_obj_center(rst_lbl);

    lv_obj_t* btn = lv_btn_create(parent);
    s_btn_save = btn;
    lv_obj_set_style_pad_hor(btn, SX(16), 0);
    lv_obj_set_size(btn, LV_SIZE_CONTENT, CFG_BTN_H);
    lv_obj_align(btn, LV_ALIGN_TOP_RIGHT, -SX(10), bot_y);
    lv_obj_set_style_bg_color(btn, C_BTN, 0);
    lv_obj_set_style_radius(btn, 6, 0);
    lv_obj_set_style_shadow_width(btn, 0, 0);
    lv_obj_add_event_cb(btn, save_btn_cb, LV_EVENT_CLICKED, nullptr);
    lv_obj_t* blbl = lv_label_create(btn);
    lv_label_set_text(blbl, LV_SYMBOL_SAVE " Guardar");
    lv_obj_set_style_text_font(blbl, &FONT_SMALL, 0);
    lv_obj_center(blbl);

    lv_obj_update_layout(parent);
    const int st_x = lv_obj_get_x(btn_rst) + lv_obj_get_width(btn_rst) + SX(8);
    const int st_w = lv_obj_get_x(btn) - SX(8) - st_x;
    lbl_status = lv_label_create(parent);
    lv_obj_set_pos(lbl_status, st_x, bot_y + SY(1));
    lv_obj_set_width(lbl_status, st_w > 0 ? st_w : SX(100));
    lv_label_set_long_mode(lbl_status, LV_LABEL_LONG_DOT);
    lv_obj_set_style_text_align(lbl_status, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_set_style_text_font(lbl_status, &FONT_SMALL, 0);
    lv_obj_set_style_text_color(lbl_status, C_MUTED, 0);
    lv_label_set_text(lbl_status, "");

    // ── Teclado ────────────────────────────────────────────────────────────
    // El teclado se ancla a la pantalla raíz para no desplazarse con el scroll
    kb = lv_keyboard_create(lv_layer_top());
    lv_obj_set_size(kb, SCREEN_WIDTH, SY(140));
    lv_obj_align(kb, LV_ALIGN_BOTTOM_MID, 0, 0);
    lv_obj_add_flag(kb, LV_OBJ_FLAG_HIDDEN);
    lv_obj_add_event_cb(kb, kb_event_cb, LV_EVENT_READY,  nullptr);
    lv_obj_add_event_cb(kb, kb_event_cb, LV_EVENT_CANCEL, nullptr);
    kb_hide();

    // ── Menú de subpáginas (DEYE-57) ──────────────────────────────────────
    s_cfg_parent = parent;
    build_menu(body);
    show_menu();
}

// ═════════════════════════════════════════════════════════════════════════
// Refresco periódico de red
// ═════════════════════════════════════════════════════════════════════════
void config_screen_tick() {
    // «Actualizaciones» abierta: estado de la consulta/instalación al instante (cada 0,5 s)
    if (s_cur_sec == SEC_UPD && millis() - s_upd_last >= 500) { s_upd_last = millis(); upd_refresh(); }
    if (s_cur_sec == SEC_INV && millis() - s_upd_last >= 1000) { s_upd_last = millis(); bat_auto_refresh_text(); }
    if (s_cur_sec == SEC_BATT && millis() - s_upd_last >= 1000) { s_upd_last = millis(); inverter_view_tick(); }
    if (s_cur_sec == SEC_WX && millis() - s_upd_last >= 300) { s_upd_last = millis(); wx_show_results(); }
    if (millis() - s_last_net_refresh < 5000) return;
    s_last_net_refresh = millis();
    if (s_cur_sec < 0) menu_update_summaries();   // objetivo de la batería, conexión WiFi…

    if (WiFi.status() == WL_CONNECTED) {
        lv_label_set_text(lbl_ip, WiFi.localIP().toString().c_str());
        int32_t rssi = WiFi.RSSI();
        const char* qual = rssi > -60 ? "Buena" : rssi > -75 ? "Regular" : "Debil";
        char buf[32]; snprintf(buf, sizeof(buf), "%s (%d dBm)", qual, (int)rssi);
        lv_label_set_text(lbl_rssi, buf);
        lv_obj_set_style_text_color(lbl_rssi, rssi_color(rssi), 0);
    } else {
        lv_label_set_text(lbl_ip,   "Sin conexi\xC3\xB3n");
        lv_label_set_text(lbl_rssi, "--");
        lv_obj_set_style_text_color(lbl_rssi, C_ERR, 0);
    }
}