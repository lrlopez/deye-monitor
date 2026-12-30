#include <WiFi.h>
#include "config_screen.h"
#include "storage.h"
#include "telegram.h"
#include "ui_constants.h"
#include "config.h"
#include "tuning.h"
#include "backlight.h"
#include "data_store.h"
#include "input_validators.h"
#include "logger_scan_ui.h"
#include "tz_presets.h"
#include "clock_mode.h"
#include "ui_toast.h"
#include "ui_dialog.h"
#include "ui_picker.h"
#include "ui_keyboard.h"
#include "fw_update.h"
#include "app_state.h"
#include "inverter_view.h"
#include "control_screen.h"
#include "mqtt_ha.h"
#include "weather.h"
#include "weather_logic.h"
#include "weather_geo.h"
#include "indoor_sensor.h"

// ── Disposición fija de la pantalla ───────────────────────────────────────
// [casa] ‹ título                         ← barra superior fija (la casa es la de main.cpp)
// ┌──────────────────────────────────────┐
// │ menú o sección abierta (desplazable) │
// └──────────────────────────────────────┘
// [Descartar]  cambios en…  [Guardar]     ← barra inferior, solo con cambios sin guardar
// Sin cambios pendientes la barra no está y el área desplazable llega hasta los puntos de página.
#define CFG_TOP_H        NAV_H
#define CFG_BTN_H        (FONT_SMALL_SIZE + SY(14))
#define CFG_BOT_H        (CFG_BTN_H + SY(8))
#define CFG_DOTS_H       SS(14)                                     // franja de los puntos de página
#define CFG_BODY_H       (SCREEN_HEIGHT - CFG_TOP_H - CFG_BOT_H)    // con la barra inferior
#define CFG_BODY_FULL_H  (SCREEN_HEIGHT - CFG_TOP_H - CFG_DOTS_H)   // sin ella

// Medidas dentro de una sección (tarjeta en columna; cada fila es un contenedor de alto fijo)
#define CFG_IW           (CFG_SECTION_W - CFG_SEC_PAD * 2 - 2)      // ancho útil de la tarjeta (menos el borde)
#define CFG_FW           (CFG_IW - CFG_LBL_W)                       // campo a todo lo ancho tras la etiqueta
#define CFG_SL_ROW_H     (FONT_SMALL_SIZE + SY(16))                 // fila de deslizador
#define CFG_VAL_W        SX(64)                                     // valor tocable de un deslizador

// Lista de redes WiFi: se ancla bajo el campo SSID (posición calculada al abrirla, dentro del área desplazable)
#define SSID_DROPDOWN_W  CFG_FW
#define SSID_DROPDOWN_H  SY(120)

// Marca de los widgets que no son ajustes guardables (búsqueda de localidad, versión a instalar):
// no cuentan como «cambios sin guardar»
#define CFG_NOT_SETTING  LV_OBJ_FLAG_USER_1

// ── Widgets formulario ────────────────────────────────────────────────────
static lv_obj_t* ta_ssid;
static lv_obj_t* ta_pass;
static lv_obj_t* ta_logger_ip;
static lv_obj_t* ta_logger_serial;
static lv_obj_t* lbl_ip;
static lv_obj_t* lbl_rssi;
static lv_obj_t* lbl_status;
static lv_obj_t* kb;
static lv_obj_t* s_lbl_inv_state = nullptr;   // Inversor: «Conectado, hace 5 s» / «Sin respuesta»
static lv_obj_t* s_ta_tg_token   = nullptr;
static lv_obj_t* s_ta_tg_chatid  = nullptr;
static lv_obj_t* s_slider_tg_warn = nullptr;
static lv_obj_t* s_slider_tg_thr  = nullptr;
static lv_obj_t* s_cb_tg_solar   = nullptr;
static lv_obj_t* s_cb_tg_grid    = nullptr;
static lv_obj_t* s_cb_tg_logger  = nullptr;
static lv_obj_t* s_cb_tg_report  = nullptr;   // informe diario (DEYE-71)
static lv_obj_t* s_cb_mq         = nullptr;   // MQTT / Home Assistant (antes solo en /admin)
static lv_obj_t* s_ta_mq_host    = nullptr;
static lv_obj_t* s_ta_mq_port    = nullptr;
static lv_obj_t* s_ta_mq_user    = nullptr;
static lv_obj_t* s_ta_mq_pass    = nullptr;   // vacío = se conserva la guardada
static lv_obj_t* s_ta_mq_pref    = nullptr;
static lv_obj_t* s_cb_mq_prof    = nullptr;

static lv_obj_t* s_slider_bl_op      = nullptr;
static lv_obj_t* s_slider_bl_norm    = nullptr;
static lv_obj_t* s_slider_bl_red     = nullptr;
static lv_obj_t* s_cb_bl_inact       = nullptr;
static lv_obj_t* s_slider_bl_inact   = nullptr;
static lv_obj_t* s_cb_bl_night       = nullptr;
static lv_obj_t* s_slider_bl_night   = nullptr;   // LV_SLIDER_MODE_RANGE: izquierda = fin, derecha = inicio
static lv_obj_t* s_lbl_night_from    = nullptr;   // «22 h» (tocable)
static lv_obj_t* s_lbl_night_to      = nullptr;   // «06 h» (tocable)

static lv_obj_t* s_ta_admin_pass     = nullptr;
static lv_obj_t* s_lbl_pw_st         = nullptr;
static lv_obj_t* s_ta_mdns          = nullptr;

static lv_obj_t* s_ta_inv_max_w  = nullptr;
static lv_obj_t* s_ta_grid_max_w = nullptr;
static lv_obj_t* s_ta_bat_cap_w  = nullptr;
static lv_obj_t* s_cb_bat_auto   = nullptr;   // «usar la capacidad configurada en el inversor» (reg. 204)
static lv_obj_t* s_cb_inv_write  = nullptr;   // «Permitir cambios en el inversor» (pantalla Control)
static lv_obj_t* s_cb_inv_pin    = nullptr;   // «Pedir PIN en Control»
static lv_obj_t* s_ta_inv_pin    = nullptr;   // PIN nuevo (vacío: se conserva el guardado)
static bool valid_pin_field(const char* s) { return !s[0] || (strlen(s) == 4 && strspn(s, "0123456789") == 4); }
static bool valid_mq_port(const char* s) { const long v = atol(s); return *s && strspn(s, "0123456789") == strlen(s) && v >= 1 && v <= 65535; }
static bool valid_mq_pref(const char* s) { return mqtt_valid_prefix(s); }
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
static lv_obj_t* slider_kw_global = nullptr;

// ── Timestamp último refresco red ─────────────────────────────────────────
static uint32_t s_last_net_refresh = 0;

// ── Conexión con el inversor (para el resumen y la sección Inversor) ──────
static uint32_t s_seen_energy_seq = 0;
static uint32_t s_last_energy_ms  = 0;          // millis() de la última lectura buena (0 = ninguna)

static bool s_populating = false;               // rellenando los campos con lo guardado (sin avisos)
static void set_status(const char* txt, lv_color_t col);

// ═════════════════════════════════════════════════════════════════════════
// Validación inmediata de campos (DEYE-57)
// ═════════════════════════════════════════════════════════════════════════
// Cada campo con regla se pinta con borde rojo en cuanto su contenido no es válido
// (también al abrir la pantalla si el valor guardado ya lo era) y, al pasar de
// válido a inválido, muestra el motivo en un aviso flotante superior. Guardar se niega
// mientras haya algún campo inválido. Las reglas son funciones puras de input_validators.h
// (con tests nativos).
struct FieldRule { lv_obj_t* ta; bool (*ok)(const char*); const char* hint; bool last_ok; };
static FieldRule  s_rules[24];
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
        if (!strcmp(lv_textarea_get_text(ta), "-")) return;   // número negativo a medio escribir: aún no hay que avisar
        if (!ok && s_rules[i].last_ok && !s_populating) ui_toast_error(s_rules[i].hint);   // solo al empezar a ser inválido
        s_rules[i].last_ok = ok;
        return;
    }
}

// Escribe un valor desde el código. Con límite de longitud o caracteres permitidos, lv_textarea_set_text()
// los añade de uno en uno y avisa del cambio en cada uno: un «-3.6340» pasa por «-», que no es válido, y
// saltaba el aviso de error con el campo bien relleno. Aquí solo cuenta el valor final.
static void ta_set_value(lv_obj_t* ta, const char* txt) {
    const bool prev = s_populating;
    s_populating = true;
    lv_textarea_set_text(ta, txt);
    s_populating = prev;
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
// Subpáginas
// ═════════════════════════════════════════════════════════════════════════
// La pantalla muestra un MENÚ de 9 tarjetas (icono de color, título y resumen) en 3×3, agrupadas por
// intención: conectar el equipo (WiFi y red, Inversor, Mi instalación), lo que se ve y avisa (Pantalla,
// Tiempo, Avisos) y mantenerlo (Seguridad, Sistema, Batería del inversor). Al elegir una, solo esa
// sección. Las secciones se crean una vez y se muestran/ocultan: todos los widgets siguen existiendo,
// así que Guardar sigue leyendo todos los campos de una vez. El orden es también el de las escenas
// cfgsN de tools/screenshots.
enum { SEC_WIFI = 0, SEC_INV, SEC_INST, SEC_PANT, SEC_WX, SEC_AVISOS, SEC_SEG, SEC_SYS, SEC_BATT, SEC_N };
static lv_obj_t*  s_sec[SEC_N]      = {};     // la tarjeta de cada sección
static lv_obj_t*  s_menu_btn[SEC_N] = {};     // su tarjeta del menú
static lv_obj_t*  s_menu_sum[SEC_N] = {};     // línea de resumen de la tarjeta
static lv_obj_t*  s_menu_dot[SEC_N] = {};     // punto ámbar: cambios sin guardar
static const char* SEC_TITLE[SEC_N] = {
    "WiFi y red", "Inversor", "Mi instalaci\xC3\xB3n", "Pantalla", "Tiempo", "Avisos",
    "Seguridad", "Sistema", "Bater\xC3\xAD\x61 del inversor"
};
static const char* SEC_ICON[SEC_N] = {
    LV_SYMBOL_WIFI, LV_SYMBOL_CHARGE, LV_SYMBOL_HOME, LV_SYMBOL_EYE_OPEN, LV_SYMBOL_SUN, LV_SYMBOL_BELL,
    LV_SYMBOL_EYE_CLOSE, LV_SYMBOL_DRIVE, LV_SYMBOL_BATTERY_FULL
};
static const uint32_t SEC_COLOR[SEC_N] = {    // color del icono
    0x4A9EFF, 0xF5C518, 0x2ECC71, 0x8B96A8, 0xFFB300, 0xF59E0B, 0xE74C3C, 0x4A9EFF, 0x2ECC71
};
// Secciones sin ajustes que guardar (solo consulta o acciones)
static bool sec_has_settings(int i) { return i != SEC_SYS && i != SEC_BATT; }

static int        s_cur_sec = -1;             // -1 = menú
static lv_obj_t*  s_title_lbl   = nullptr;    // título superior; en una subpágina hace de "volver"
static lv_obj_t*  s_body        = nullptr;    // área desplazable entre las barras fijas
static lv_obj_t*  s_bar         = nullptr;    // barra inferior (solo con cambios)
static lv_obj_t*  s_btn_save    = nullptr;
static lv_obj_t*  s_save_lbl    = nullptr;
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
static void       show_menu();

// Navegación a otras pantallas (la pone main.cpp)
static void (*s_go_config)()  = nullptr;
static void (*s_go_control)() = nullptr;
static bool  s_active = false;                // la pantalla Configuración es la visible

// ═════════════════════════════════════════════════════════════════════════
// Helpers genéricos de UI
// ═════════════════════════════════════════════════════════════════════════
// Tarjeta de sección: columna de filas, sin título propio (ya está en la barra superior)
static lv_obj_t* make_section(lv_obj_t* parent) {
    lv_obj_t* card = lv_obj_create(parent);
    lv_obj_set_pos(card, 10, SY(4));
    lv_obj_set_size(card, CFG_SECTION_W, LV_SIZE_CONTENT);
    lv_obj_set_style_bg_color(card, C_CARD, 0);
    lv_obj_set_style_bg_opa(card, LV_OPA_COVER, 0);
    lv_obj_set_style_border_color(card, C_ACCENT, 0);
    lv_obj_set_style_border_width(card, 1, 0);
    lv_obj_set_style_border_opa(card, LV_OPA_30, 0);
    lv_obj_set_style_radius(card, UI_RADIUS, 0);
    lv_obj_set_style_pad_all(card, CFG_SEC_PAD, 0);
    lv_obj_set_scrollbar_mode(card, LV_SCROLLBAR_MODE_OFF);
    ui_flag_off(card, LV_OBJ_FLAG_SCROLLABLE);   // el gesto de desplazamiento llega al área de abajo
    lv_obj_set_flex_flow(card, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_style_pad_row(card, SY(6), 0);
    ui_flag_on(card, LV_OBJ_FLAG_HIDDEN);
    return card;
}

// Fila de altura fija con hijos en posiciones absolutas, dentro de una sección en columna
static lv_obj_t* sec_row(lv_obj_t* sec, int h) {
    lv_obj_t* r = lv_obj_create(sec);
    lv_obj_remove_style_all(r);
    lv_obj_set_size(r, lv_pct(100), h);
    ui_flag_off(r, LV_OBJ_FLAG_SCROLLABLE);
    ui_flag_off(r, LV_OBJ_FLAG_CLICKABLE);
    return r;
}

static lv_obj_t* mk_text(lv_obj_t* parent, const lv_font_t* f, lv_color_t col, const char* txt) {
    lv_obj_t* l = lv_label_create(parent);
    lv_obj_set_style_text_font(l, f, 0);
    lv_obj_set_style_text_color(l, col, 0);
    lv_label_set_text(l, txt);
    return l;
}

// Etiqueta de la izquierda de una fila, centrada en vertical
static lv_obj_t* row_label(lv_obj_t* row, const char* txt) {
    lv_obj_t* l = mk_text(row, &FONT_SMALL, C_MUTED, txt);
    lv_obj_set_width(l, CFG_LBL_W - SX(4));
    lv_label_set_long_mode(l, LV_LABEL_LONG_DOT);
    lv_obj_align(l, LV_ALIGN_LEFT_MID, 0, 0);
    return l;
}

// Subtítulo dentro de una sección que reúne varios temas («Gráfica», «Home Assistant (MQTT)»...)
static lv_obj_t* heading(lv_obj_t* sec, const char* txt) {
    lv_obj_t* l = mk_text(sec, &FONT_SMALL, C_ACCENT, txt);
    lv_obj_set_style_pad_top(l, SY(4), 0);
    return l;
}

// Línea gris de ayuda bajo un ajuste poco obvio
static lv_obj_t* help_row(lv_obj_t* sec, const char* txt) {
    lv_obj_t* l = mk_text(sec, &FONT_SMALL, C_MUTED2, txt);
    lv_obj_set_width(l, lv_pct(100));
    lv_label_set_long_mode(l, LV_LABEL_LONG_WRAP);
    return l;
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

static void ta_event_cb(lv_event_t* e);

// [Etiqueta] [campo de ancho w]; el campo abre el teclado al enfocarlo
static lv_obj_t* field_row(lv_obj_t* sec, const char* label, int w, bool password, const char* ph, int max_len,
                           lv_obj_t** row_out = nullptr) {
    lv_obj_t* r = sec_row(sec, CFG_FIELD_H);
    row_label(r, label);
    lv_obj_t* ta = make_field(r, CFG_LBL_W, 0, w, password, ph);
    if (max_len > 0) lv_textarea_set_max_length(ta, max_len);
    lv_obj_add_event_cb(ta, ta_event_cb, LV_EVENT_FOCUSED,   nullptr);
    lv_obj_add_event_cb(ta, ta_event_cb, LV_EVENT_DEFOCUSED, nullptr);
    if (row_out) *row_out = r;
    return ta;
}

static lv_obj_t* check_row(lv_obj_t* sec, const char* txt) {
    lv_obj_t* cb = lv_checkbox_create(sec);
    lv_checkbox_set_text(cb, txt);
    lv_obj_set_style_text_font(cb, &FONT_SMALL, 0);
    lv_obj_set_style_text_color(cb, C_WHITE, 0);
    return cb;
}

// [Clave]  valor  (información, no editable)
static lv_obj_t* info_row(lv_obj_t* sec, const char* key) {
    lv_obj_t* r = sec_row(sec, FONT_SMALL_SIZE + SY(4));
    row_label(r, key);
    lv_obj_t* v = mk_text(r, &FONT_SMALL, C_WHITE, "...");
    lv_obj_set_width(v, CFG_IW - CFG_LBL_W);
    lv_label_set_long_mode(v, LV_LABEL_LONG_DOT);
    lv_obj_align(v, LV_ALIGN_LEFT_MID, CFG_LBL_W, 0);
    return v;
}

static lv_obj_t* mk_button(lv_obj_t* parent, const char* txt, lv_color_t bg, lv_event_cb_t cb, lv_obj_t** lbl_out = nullptr) {
    lv_obj_t* b = lv_button_create(parent);
    lv_obj_set_style_bg_color(b, bg, 0);
    lv_obj_set_style_bg_opa(b, LV_OPA_50, LV_STATE_DISABLED);
    lv_obj_set_style_radius(b, 6, 0);
    lv_obj_set_style_shadow_width(b, 0, 0);
    if (cb) lv_obj_add_event_cb(b, cb, LV_EVENT_CLICKED, nullptr);
    lv_obj_t* l = mk_text(b, &FONT_SMALL, C_WHITE, txt);
    lv_obj_center(l);
    if (lbl_out) *lbl_out = l;
    return b;
}

// ── Deslizadores con el valor tocable ─────────────────────────────────────
// [Etiqueta] [valor] [==o=====]. Al tocar el valor se abre el selector de rueda de Control (más preciso
// con el dedo que el deslizador). `scale`: lo mostrado es el valor del deslizador × scale (espera en
// décimas de minuto → segundos).
struct SliderDef { lv_obj_t* sl; lv_obj_t* val; int scale; const char* unit; const char* title; };
static SliderDef s_sliders[8];
static int       s_nsliders = 0;

static void slider_paint(int i) {
    const SliderDef& d = s_sliders[i];
    char b[16]; snprintf(b, sizeof b, "%d %s", (int)lv_slider_get_value(d.sl) * d.scale, d.unit);
    lv_label_set_text(d.val, b);
}

static lv_obj_t* slider_row(lv_obj_t* sec, const char* label, int vmin, int vmax, int scale,
                            const char* unit, const char* title, lv_color_t col) {
    lv_obj_t* r = sec_row(sec, CFG_SL_ROW_H);
    row_label(r, label);
    lv_obj_t* v = mk_text(r, &FONT_SMALL, C_WHITE, "");
    lv_obj_set_size(v, CFG_VAL_W, FONT_SMALL_SIZE + SY(10));
    lv_obj_set_style_pad_top(v, SY(4), 0);
    ui_picker_style_value(v);
    lv_obj_align(v, LV_ALIGN_LEFT_MID, CFG_LBL_W, 0);

    const int x = CFG_LBL_W + CFG_VAL_W + SX(14);
    lv_obj_t* sl = lv_slider_create(r);
    lv_obj_set_size(sl, CFG_IW - x - SX(10), SS(14));      // margen para que el botón no se salga
    lv_obj_align(sl, LV_ALIGN_LEFT_MID, x, 0);
    lv_slider_set_range(sl, vmin, vmax);
    lv_obj_set_style_bg_color(sl, col,                     LV_PART_INDICATOR);
    lv_obj_set_style_bg_color(sl, lv_color_hex(0x21262D),  LV_PART_MAIN);
    lv_obj_set_style_bg_color(sl, C_WHITE,                 LV_PART_KNOB);
    lv_obj_set_style_pad_all(sl, SX(4),                    LV_PART_KNOB);

    if (s_nsliders < (int)(sizeof s_sliders / sizeof s_sliders[0])) {
        const int i = s_nsliders++;
        s_sliders[i] = { sl, v, scale, unit, title };
        lv_obj_add_event_cb(sl, [](lv_event_t* e) { slider_paint((int)(intptr_t)lv_event_get_user_data(e)); },
                            LV_EVENT_VALUE_CHANGED, (void*)(intptr_t)i);
        lv_obj_add_event_cb(v, [](lv_event_t* e) {
            const int k = (int)(intptr_t)lv_event_get_user_data(e);
            const SliderDef& d = s_sliders[k];
            const int sc = d.scale;
            ui_picker_open(d.title, (int)lv_slider_get_min_value(d.sl) * sc, (int)lv_slider_get_max_value(d.sl) * sc, sc,
                           (int)lv_slider_get_value(d.sl) * sc, d.unit, [](int val, int c) {
                lv_slider_set_value(s_sliders[c].sl, val / s_sliders[c].scale, LV_ANIM_OFF);
                lv_obj_send_event(s_sliders[c].sl, LV_EVENT_VALUE_CHANGED, nullptr);
            }, k);
        }, LV_EVENT_CLICKED, (void*)(intptr_t)i);
    }
    return sl;
}

static void slider_set(lv_obj_t* sl, int v) {
    lv_slider_set_value(sl, v, LV_ANIM_OFF);
    lv_obj_send_event(sl, LV_EVENT_VALUE_CHANGED, nullptr);
}

// Horario nocturno: el deslizador de rango y las dos horas tocables
static void night_paint() {
    char b[8];
    snprintf(b, sizeof b, "%02d h", (int)lv_slider_get_value(s_slider_bl_night));      lv_label_set_text(s_lbl_night_from, b);
    snprintf(b, sizeof b, "%02d h", (int)lv_slider_get_left_value(s_slider_bl_night)); lv_label_set_text(s_lbl_night_to, b);
}

// Inicio (derecha) siempre mayor que el fin (izquierda)
static void night_set(int start_h, int end_h) {
    if (end_h >= start_h) { end_h = 6; start_h = 22; }
    lv_slider_set_left_value(s_slider_bl_night, 0, LV_ANIM_OFF);   // LVGL no deja la izquierda por encima de la derecha
    lv_slider_set_value(s_slider_bl_night, start_h, LV_ANIM_OFF);
    lv_slider_set_left_value(s_slider_bl_night, end_h, LV_ANIM_OFF);
    night_paint();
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
        set_status("Sin redes encontradas", C_WARN);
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
    set_status("Buscando redes WiFi...", C_MUTED);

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
    ui_flag_on(kb, LV_OBJ_FLAG_HIDDEN);
    if (s_body) lv_obj_set_style_pad_bottom(s_body, SY(8), 0);
}

static void kb_show_for(lv_obj_t* ta) {
    lv_keyboard_set_textarea(kb, ta);
    ui_flag_off(kb, LV_OBJ_FLAG_HIDDEN);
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

// Aviso que se queda en pantalla mientras el equipo se reinicia (sin botones)
static void show_busy(const char* txt) {
    kb_hide();
    lv_obj_t* mbox = lv_msgbox_create(nullptr);
    lv_msgbox_add_text(mbox, txt);
    ui_msgbox_scale(mbox);
    lv_refr_now(nullptr);
}

// ═════════════════════════════════════════════════════════════════════════
// Botón Reiniciar (Sistema), con confirmación: un toque accidental no debe
// reiniciar el dispositivo sin avisar
// ═════════════════════════════════════════════════════════════════════════
static uint32_t dirty_mask();

static void do_restart() {
    show_busy(LV_SYMBOL_LOOP " Reiniciando...");
    Store.flush();   // persiste meta pendiente del DataStore antes de cortar
    delay(500);
    ESP.restart();
}

static void msgbox_close_cb(lv_event_t* e) { lv_msgbox_close((lv_obj_t*)lv_event_get_user_data(e)); }

static void restart_btn_cb(lv_event_t* /*e*/) {
    lv_obj_t* mbox = lv_msgbox_create(nullptr);   // NULL = modal en layer_top
    lv_msgbox_add_title(mbox, "Reiniciar el equipo");
    lv_msgbox_add_text(mbox, dirty_mask() ? "Hay cambios sin guardar: se perder\xC3\xA1n. \xC2\xBF" "Reiniciar?"
                                          : "\xC2\xBF" "Reiniciar ahora?");
    lv_obj_t* btn_no  = lv_msgbox_add_footer_button(mbox, "Cancelar");
    lv_obj_t* btn_yes = lv_msgbox_add_footer_button(mbox, "Reiniciar");
    ui_msgbox_scale(mbox);
    lv_obj_add_event_cb(btn_no,  msgbox_close_cb, LV_EVENT_CLICKED, mbox);
    lv_obj_add_event_cb(btn_yes, [](lv_event_t* e) {
        lv_msgbox_close((lv_obj_t*)lv_event_get_user_data(e));
        do_restart();
    }, LV_EVENT_CLICKED, mbox);
}

// ═════════════════════════════════════════════════════════════════════════
// Botón Borrar todo el historial (con confirmación — acción irreversible).
// El borrado real de los ficheros se hace en main.cpp ANTES de Store.begin(),
// igual que el resto de firmware — aquí solo se deja marcada la solicitud.
// ═════════════════════════════════════════════════════════════════════════
static void do_data_wipe() {
    show_busy(LV_SYMBOL_TRASH " Borrando el historial...");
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
// Valores guardados ↔ campos
// ═════════════════════════════════════════════════════════════════════════
static uint8_t s_saved_tz = 0;                 // zona horaria guardada (evita leer NVS en cada sondeo)

// mDNS: solo [a-z0-9-], sin guiones al inicio/fin; vacío → el de fábrica
static void clean_mdns(const char* raw, char* out, size_t n) {
    size_t k = 0;
    for (const char* p = raw; *p && k + 1 < n; p++) {
        char c = *p;
        if (c >= 'A' && c <= 'Z') c += 32;
        if ((c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '-') out[k++] = c;
    }
    out[k] = '\0';
    size_t a = 0;
    while (out[a] == '-') a++;
    if (a) memmove(out, out + a, strlen(out + a) + 1);
    k = strlen(out);
    while (k && out[k - 1] == '-') out[--k] = '\0';
    if (!out[0]) strlcpy(out, MDNS_HOSTNAME, n);
}

// Guardar reiniciará el equipo: cambian la WiFi, el logger, el nombre mDNS o la zona horaria.
// `m`: secciones con cambios (las demás no se guardan, así que no cuentan)
static bool restart_needed(uint32_t m) {
    AppConfig old{};
    Storage.loadConfig(old);
    char md[32];
    clean_mdns(lv_textarea_get_text(s_ta_mdns), md, sizeof md);
    return ((m & (1u << SEC_WIFI)) &&
            (strcmp(lv_textarea_get_text(ta_ssid), old.wifi_ssid) != 0 ||
             strcmp(lv_textarea_get_text(ta_pass), old.wifi_pass) != 0 ||
             strcmp(md, old.mdns_hostname) != 0 ||
             (uint8_t)lv_dropdown_get_selected(s_dd_tz) != s_saved_tz)) ||
           ((m & (1u << SEC_INV)) &&
            (strcmp(lv_textarea_get_text(ta_logger_ip), old.logger_ip) != 0 ||
             (uint32_t)strtoul(lv_textarea_get_text(ta_logger_serial), nullptr, 10) != old.logger_serial));
}

static void set_check(lv_obj_t* cb, bool on) {
    if (on) lv_obj_add_state(cb, LV_STATE_CHECKED); else lv_obj_remove_state(cb, LV_STATE_CHECKED);
}

static void set_num(lv_obj_t* ta, unsigned v) { char b[12]; snprintf(b, sizeof b, "%u", v); lv_textarea_set_text(ta, b); }

static void pw_status_paint() {
    const bool pw = !Storage.loadAdminPassword().isEmpty();
    lv_label_set_text(s_lbl_pw_st, pw ? "Contrase\xC3\xB1\x61 configurada" : "Sin clave: la web no deja cambiar nada");
    lv_obj_set_style_text_color(s_lbl_pw_st, pw ? C_OK : C_WARN, 0);
}

static void wx_status_idle();

// Pone en todos los campos lo guardado. Al abrir la pantalla y con «Descartar».
static void populate() {
    s_populating = true;
    AppConfig cfg{};
    Storage.loadConfig(cfg);
    s_saved_tz = Storage.loadTimezone();

    // WiFi y red
    lv_textarea_set_text(ta_ssid, cfg.wifi_ssid);
    lv_textarea_set_text(ta_pass, cfg.wifi_pass);
    lv_textarea_set_text(s_ta_mdns, cfg.mdns_hostname);
    lv_dropdown_set_selected(s_dd_tz, s_saved_tz);

    // Inversor y Mi instalación
    lv_textarea_set_text(ta_logger_ip, cfg.logger_ip);
    set_num(ta_logger_serial, (unsigned)cfg.logger_serial);
    set_num(s_ta_inv_max_w, cfg.inv_max_w);
    set_num(s_ta_grid_max_w, cfg.grid_max_w);
    set_num(s_ta_bat_cap_w, cfg.bat_cap_w);
    set_check(s_cb_bat_auto, cfg.bat_cap_auto);
    { char b[8]; snprintf(b, sizeof b, "%u.%u", (unsigned)(cfg.bat_vnom_dv / 10), (unsigned)(cfg.bat_vnom_dv % 10));
      lv_textarea_set_text(s_ta_bat_vnom, b); }

    // Pantalla (con la gráfica)
    const BacklightConfig bl = Storage.loadBacklightConfig();
    slider_set(s_slider_bl_op, bl.op_pct);
    slider_set(s_slider_bl_norm, bl.normal_pct);
    slider_set(s_slider_bl_red, bl.reduced_pct);
    set_check(s_cb_bl_inact, bl.inactivity_enabled);
    slider_set(s_slider_bl_inact, bl.inactivity_div10);
    set_check(s_cb_bl_night, bl.night_enabled);
    night_set(bl.night_start_h, bl.night_end_h);
    set_check(s_cb_clock, clock_mode_enabled());
    const ChartConfig cc = Storage.loadChartConfig();
    set_check(cb_autoscale, cc.autoscale);
    slider_set(slider_kw_global, cc.max_kw);

    // Tiempo
    const WeatherConfig wc = Storage.loadWeatherConfig();
    set_check(s_cb_wx, wc.enabled);
    s_wx_setting = true;                      // no es una edición a mano: no borra la localidad
    char b[16];
    const bool coords = wx_valid_coords(wc.lat, wc.lon);
    if (coords) snprintf(b, sizeof b, "%.4f", (double)wc.lat); else b[0] = '\0';
    lv_textarea_set_text(s_ta_wx_lat, b);
    if (coords) snprintf(b, sizeof b, "%.4f", (double)wc.lon); else b[0] = '\0';
    lv_textarea_set_text(s_ta_wx_lon, b);
    if (wc.kwp > 0) snprintf(b, sizeof b, "%.1f", (double)wc.kwp); else b[0] = '\0';
    lv_textarea_set_text(s_ta_wx_kwp, b);
    s_wx_setting = false;
    strlcpy(s_wx_place, wc.place, sizeof s_wx_place);
    ui_flag_on(s_wx_list, LV_OBJ_FLAG_HIDDEN);
    wx_status_idle();

    // Avisos: Telegram y MQTT
    const TelegramConfig tg = Storage.loadTelegramConfig();
    lv_textarea_set_text(s_ta_tg_token, tg.token);
    lv_textarea_set_text(s_ta_tg_chatid, tg.chat_id);
    slider_set(s_slider_tg_warn, tg.batt_warn);
    slider_set(s_slider_tg_thr, tg.batt_threshold);
    set_check(s_cb_tg_solar, tg.notify_solar);
    set_check(s_cb_tg_grid, tg.notify_grid);
    set_check(s_cb_tg_logger, tg.notify_logger);
    set_check(s_cb_tg_report, tg.notify_report);
    const MqttConfig mq = Storage.loadMqttConfig();
    set_check(s_cb_mq, mq.enabled);
    lv_textarea_set_text(s_ta_mq_host, mq.host);
    set_num(s_ta_mq_port, mq.port);
    lv_textarea_set_text(s_ta_mq_user, mq.user);
    lv_textarea_set_text(s_ta_mq_pass, "");
    lv_textarea_set_placeholder_text(s_ta_mq_pass, mq.pass[0] ? "Guardada (escribe otra)" : "Sin contrase\xC3\xB1\x61");
    lv_textarea_set_text(s_ta_mq_pref, mq.prefix);
    set_check(s_cb_mq_prof, mq.allow_profile);

    // Seguridad
    lv_textarea_set_text(s_ta_admin_pass, "");
    pw_status_paint();
    set_check(s_cb_inv_write, control_screen_writable());
    set_check(s_cb_inv_pin, control_screen_has_pin());
    lv_textarea_set_text(s_ta_inv_pin, "");
    lv_textarea_set_placeholder_text(s_ta_inv_pin, control_screen_has_pin() ? "Guardado (escribe otro)" : "4 cifras");

    for (int i = 0; i < s_nrules; i++) {           // estilo y estado de validación con los valores nuevos
        rule_apply_style(s_rules[i]);
        s_rules[i].last_ok = s_rules[i].ok(lv_textarea_get_text(s_rules[i].ta));
    }
    bat_auto_refresh_text();
    s_populating = false;
}

// ═════════════════════════════════════════════════════════════════════════
// Cambios sin guardar
// ═════════════════════════════════════════════════════════════════════════
// Cada sección tiene una huella de sus campos (texto, casillas, deslizadores, desplegables). Se toma al
// rellenarlos con lo guardado y, cada 300 ms, se compara: las secciones distintas tienen cambios. Así no
// hay que acordarse de avisar desde cada callback.
static uint32_t fnv(uint32_t h, const void* p, size_t n) {
    const uint8_t* b = (const uint8_t*)p;
    for (size_t i = 0; i < n; i++) { h ^= b[i]; h *= 16777619u; }
    return h;
}

static uint32_t hash_obj(lv_obj_t* o, uint32_t h) {
    if (ui_flag_is(o, CFG_NOT_SETTING)) return h;
    if (lv_obj_check_type(o, &lv_textarea_class)) {
        const char* t = lv_textarea_get_text(o);
        return fnv(h, t, strlen(t) + 1);
    }
    if (lv_obj_check_type(o, &lv_checkbox_class)) {
        const uint8_t c = lv_obj_has_state(o, LV_STATE_CHECKED) ? 1 : 0;
        return fnv(h, &c, 1);
    }
    if (lv_obj_check_type(o, &lv_slider_class)) {
        const int32_t v[2] = { lv_slider_get_value(o), lv_slider_get_left_value(o) };
        return fnv(h, v, sizeof v);
    }
    if (lv_obj_check_type(o, &lv_dropdown_class)) {
        const uint32_t v = lv_dropdown_get_selected(o);
        return fnv(h, &v, sizeof v);
    }
    const uint32_t n = lv_obj_get_child_count(o);
    for (uint32_t i = 0; i < n; i++) h = hash_obj(lv_obj_get_child(o, i), h);
    return h;
}

static uint32_t sec_hash(int i) {
    uint32_t h = hash_obj(s_sec[i], 2166136261u);
    if (i == SEC_WX) h = fnv(h, s_wx_place, strlen(s_wx_place));   // la localidad no es un campo
    return h;
}

static uint32_t s_base[SEC_N] = {};
static uint32_t s_dirty       = 0;
static bool     s_dirty_rst   = false;
static bool     s_dirty_ready = false;        // ya se tomó la huella de lo guardado

static uint32_t dirty_mask() {
    if (!s_dirty_ready) return 0;
    uint32_t m = 0;
    for (int i = 0; i < SEC_N; i++)
        if (sec_has_settings(i) && sec_hash(i) != s_base[i]) m |= 1u << i;
    return m;
}

static void layout_menu(int body_h);

// «Sin guardar: Pantalla, Tiempo»
static void dirty_list(uint32_t m, char* out, size_t n) {
    int k = snprintf(out, n, "Sin guardar: ");
    bool first = true;
    for (int i = 0; i < SEC_N && k < (int)n; i++) {
        if (!(m & (1u << i))) continue;
        k += snprintf(out + k, n - k, "%s%s", first ? "" : ", ", SEC_TITLE[i]);
        first = false;
    }
}

static void dirty_apply() {
    for (int i = 0; i < SEC_N; i++)
        if (s_menu_dot[i]) {
            if (s_dirty & (1u << i)) ui_flag_off(s_menu_dot[i], LV_OBJ_FLAG_HIDDEN);
            else                     ui_flag_on(s_menu_dot[i], LV_OBJ_FLAG_HIDDEN);
        }
    const bool show = s_dirty != 0;
    if (show) ui_flag_off(s_bar, LV_OBJ_FLAG_HIDDEN); else ui_flag_on(s_bar, LV_OBJ_FLAG_HIDDEN);
    const int body_h = show ? CFG_BODY_H : CFG_BODY_FULL_H;
    if (lv_obj_get_height(s_body) != body_h) {
        lv_obj_set_height(s_body, body_h);
        layout_menu(body_h);
    }
    if (!show) return;
    lv_label_set_text(s_save_lbl, s_dirty_rst ? LV_SYMBOL_LOOP " Guardar y reiniciar" : LV_SYMBOL_SAVE " Guardar");
    lv_obj_set_style_bg_color(s_btn_save, s_dirty_rst ? lv_color_hex(0x9A6700) : C_BTN, 0);
    char b[160];
    dirty_list(s_dirty, b, sizeof b);
    lv_label_set_text(lbl_status, b);
    // El estado ocupa el hueco entre los dos botones (el de guardar cambia de ancho)
    lv_obj_update_layout(s_bar);
    lv_obj_t* disc = lv_obj_get_child(s_bar, 0);
    const int x0 = lv_obj_get_x(disc) + lv_obj_get_width(disc) + SX(8);
    const int w  = lv_obj_get_x(s_btn_save) - SX(8) - x0;
    const int lw = w > SX(20) ? w : SX(20);
    lv_obj_set_x(lbl_status, x0);
    lv_obj_set_size(lbl_status, lw, lv_font_get_line_height(&FONT_SMALL));
    // Si la lista no cabe en una línea, solo el número de secciones
    lv_point_t ts;
    lv_text_get_size(&ts, b, &FONT_SMALL, 0, 0, LV_COORD_MAX, LV_TEXT_FLAG_NONE);
    if (ts.x > lw) {
        int n = 0;
        for (uint32_t m = s_dirty; m; m &= m - 1) n++;
        if (n > 1) {
            snprintf(b, sizeof b, "Sin guardar: %d secciones", n);
            lv_label_set_text(lbl_status, b);
        }
    }
}

static void dirty_poll(bool force = false) {
    const uint32_t m = dirty_mask();
    const bool rst = m && restart_needed(m);
    if (!force && m == s_dirty && rst == s_dirty_rst) return;
    s_dirty = m;
    s_dirty_rst = rst;
    dirty_apply();
}

// Lo que hay ahora en los campos pasa a ser «lo guardado»
static void dirty_rebase() {
    for (int i = 0; i < SEC_N; i++) s_base[i] = sec_hash(i);
    s_dirty_ready = true;
    dirty_poll(true);
}

static uint32_t s_cfg_ver = 0;   // Storage.configVersion() de lo que hay en los campos

// Pone en los campos lo guardado y lo toma como punto de partida
static void load_saved() {
    s_cfg_ver = Storage.configVersion();   // antes de leer: un guardado simultáneo provoca otra carga
    populate();
    dirty_rebase();
}

static void set_status(const char* txt, lv_color_t col) {
    if (lv_color_eq(col, C_ERR) || lv_color_eq(col, C_WARN)) ui_toast_error(txt);
    else                                                    ui_toast_show(txt);
}

// ═════════════════════════════════════════════════════════════════════════
// Guardar
// ═════════════════════════════════════════════════════════════════════════
static void save_btn_cb(lv_event_t* /*e*/) {
    close_ssid_list();
    kb_hide();

    // DEYE-57: no guardar con campos inválidos; llevar al usuario a la sección del error
    if (const FieldRule* bad = first_invalid_rule()) {
        const int sec = section_of(bad->ta);
        if (sec >= 0 && s_cur_sec != sec) show_section(sec);
        ui_toast_error(bad->hint);
        return;
    }
    // Solo se escriben las secciones con cambios: en las demás, los campos pueden ser más viejos que lo
    // guardado (cambiado desde la web, Telegram o el redescubrimiento del datalogger) y lo desharían.
    const uint32_t m = dirty_mask();
    const auto changed = [m](int sec) { return (m & (1u << sec)) != 0; };
    const bool needs_restart = restart_needed(m);   // antes de guardar: compara con lo guardado

    AppConfig cfg{};
    Storage.loadConfig(cfg);
    if (changed(SEC_WIFI)) {
        strlcpy(cfg.wifi_ssid, lv_textarea_get_text(ta_ssid), sizeof cfg.wifi_ssid);
        strlcpy(cfg.wifi_pass, lv_textarea_get_text(ta_pass), sizeof cfg.wifi_pass);
        clean_mdns(lv_textarea_get_text(s_ta_mdns), cfg.mdns_hostname, sizeof cfg.mdns_hostname);
        Storage.saveTimezone((uint8_t)lv_dropdown_get_selected(s_dd_tz));
    }
    if (changed(SEC_INV)) {
        strlcpy(cfg.logger_ip, lv_textarea_get_text(ta_logger_ip), sizeof cfg.logger_ip);
        cfg.logger_serial = (uint32_t)strtoul(lv_textarea_get_text(ta_logger_serial), nullptr, 10);
    }
    if (changed(SEC_INST)) {
        auto clamp16 = [](const char* s, uint16_t def) -> uint16_t {
            int v = atoi(s);
            return (v >= 1 && v <= 65535) ? (uint16_t)v : def;
        };
        cfg.inv_max_w  = clamp16(lv_textarea_get_text(s_ta_inv_max_w),  INV_MAX_W_DEF);
        cfg.grid_max_w = clamp16(lv_textarea_get_text(s_ta_grid_max_w), GRID_MAX_W_DEF);
        cfg.bat_cap_w  = clamp16(lv_textarea_get_text(s_ta_bat_cap_w),  BAT_CAP_W_DEF);
        cfg.bat_cap_auto = lv_obj_has_state(s_cb_bat_auto, LV_STATE_CHECKED);
        const uint16_t vdv = valid_battery_voltage_dv(lv_textarea_get_text(s_ta_bat_vnom));
        if (vdv) cfg.bat_vnom_dv = vdv;
    }
    if (changed(SEC_WIFI) || changed(SEC_INV) || changed(SEC_INST)) Storage.saveConfig(cfg);

    if (changed(SEC_PANT)) {
        ChartConfig ccfg{};
        ccfg.autoscale = lv_obj_has_state(cb_autoscale, LV_STATE_CHECKED);
        ccfg.max_kw = (uint8_t)lv_slider_get_value(slider_kw_global);
        Storage.saveChartConfig(ccfg);

        BacklightConfig blcfg{};
        blcfg.op_pct             = (uint8_t)lv_slider_get_value(s_slider_bl_op);
        blcfg.normal_pct         = (uint8_t)lv_slider_get_value(s_slider_bl_norm);
        blcfg.reduced_pct        = (uint8_t)lv_slider_get_value(s_slider_bl_red);
        blcfg.inactivity_enabled = lv_obj_has_state(s_cb_bl_inact, LV_STATE_CHECKED);
        blcfg.inactivity_div10   = (uint8_t)lv_slider_get_value(s_slider_bl_inact);
        blcfg.night_enabled  = lv_obj_has_state(s_cb_bl_night, LV_STATE_CHECKED);
        blcfg.night_start_h  = (uint8_t)lv_slider_get_value(s_slider_bl_night);
        blcfg.night_end_h    = (uint8_t)lv_slider_get_left_value(s_slider_bl_night);
        Backlight.setConfig(blcfg);  // guarda en NVS y aplica en caliente
        clock_mode_set_enabled(lv_obj_has_state(s_cb_clock, LV_STATE_CHECKED));
    }

    if (changed(SEC_AVISOS)) {
        TelegramConfig tgcfg{};
        strlcpy(tgcfg.token,   lv_textarea_get_text(s_ta_tg_token),  sizeof tgcfg.token);
        strlcpy(tgcfg.chat_id, lv_textarea_get_text(s_ta_tg_chatid), sizeof tgcfg.chat_id);
        tgcfg.batt_warn      = (uint8_t)lv_slider_get_value(s_slider_tg_warn);
        tgcfg.batt_threshold = (uint8_t)lv_slider_get_value(s_slider_tg_thr);
        tgcfg.notify_solar   = lv_obj_has_state(s_cb_tg_solar,  LV_STATE_CHECKED);
        tgcfg.notify_grid    = lv_obj_has_state(s_cb_tg_grid,   LV_STATE_CHECKED);
        tgcfg.notify_logger  = lv_obj_has_state(s_cb_tg_logger, LV_STATE_CHECKED);
        tgcfg.notify_report  = lv_obj_has_state(s_cb_tg_report, LV_STATE_CHECKED);
        Storage.saveTelegramConfig(tgcfg);
        Telegram.setCredentials(tgcfg.token, tgcfg.chat_id);   // en caliente

        // MQTT: la tarea lee la configuración cada 5 s y reconecta si cambia. Contraseña vacía = la guardada.
        const MqttConfig old = Storage.loadMqttConfig();
        MqttConfig mq = old;
        mq.enabled = lv_obj_has_state(s_cb_mq, LV_STATE_CHECKED);
        strlcpy(mq.host, lv_textarea_get_text(s_ta_mq_host), sizeof mq.host);
        mq.port = (uint16_t)atol(lv_textarea_get_text(s_ta_mq_port));
        strlcpy(mq.user, lv_textarea_get_text(s_ta_mq_user), sizeof mq.user);
        const char* mp = lv_textarea_get_text(s_ta_mq_pass);
        if (mp[0]) strlcpy(mq.pass, mp, sizeof mq.pass);
        strlcpy(mq.prefix, lv_textarea_get_text(s_ta_mq_pref), sizeof mq.prefix);
        mq.allow_profile = lv_obj_has_state(s_cb_mq_prof, LV_STATE_CHECKED);
        if (mq.enabled != old.enabled || strcmp(mq.host, old.host) || mq.port != old.port || strcmp(mq.user, old.user) ||
            strcmp(mq.pass, old.pass) || strcmp(mq.prefix, old.prefix) || mq.allow_profile != old.allow_profile)
            Storage.saveMqttConfig(mq);
    }

    bool wx_no_coords = false;   // marcado sin coordenadas válidas: se guarda, pero se avisa
    if (changed(SEC_WX)) {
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
    bool pin_missing = false;   // marcado sin PIN guardado ni escrito: no se activa
    if (changed(SEC_SEG)) {
        control_screen_set_writable(lv_obj_has_state(s_cb_inv_write, LV_STATE_CHECKED));
        const char* np = lv_textarea_get_text(s_ta_inv_pin);
        if (!lv_obj_has_state(s_cb_inv_pin, LV_STATE_CHECKED)) control_screen_set_pin("");
        else if (strlen(np) == 4)                              control_screen_set_pin(np);
        else if (!control_screen_has_pin())                    pin_missing = true;

        // Contraseña de acceso web (solo si se escribió algo)
        const char* ap = lv_textarea_get_text(s_ta_admin_pass);
        if (strlen(ap) > 0) Storage.saveAdminPassword(ap);
    }

    if (needs_restart) {
        show_busy(LV_SYMBOL_OK " Guardado. Reiniciando...");
        Store.flush();
        delay(1200);
        ESP.restart();
        return;
    }
    load_saved();                   // los campos muestran lo guardado (saneado): se va la barra inferior
    if (pin_missing)       ui_toast_error("Guardado, pero sin PIN: escribe 4 cifras para activarlo");
    else if (wx_no_coords) ui_toast_error("Guardado. El tiempo necesita una localidad (o latitud y longitud)");
    else                   ui_toast_show(LV_SYMBOL_OK " Guardado");
}

// ── Descartar: volver a lo guardado (con confirmación) ────────────────────
static void discard_now() {
    close_ssid_list();
    kb_hide();
    load_saved();
    ui_toast_show("Cambios descartados");
}

static void discard_btn_cb(lv_event_t*) {
    char b[200];
    dirty_list(s_dirty, b, sizeof b);
    lv_obj_t* mbox = lv_msgbox_create(nullptr);
    lv_msgbox_add_title(mbox, "Descartar los cambios");
    lv_msgbox_add_text(mbox, b);
    lv_obj_t* no  = lv_msgbox_add_footer_button(mbox, "Cancelar");
    lv_obj_t* yes = lv_msgbox_add_footer_button(mbox, "Descartar");
    ui_msgbox_scale(mbox);
    lv_obj_add_event_cb(no, msgbox_close_cb, LV_EVENT_CLICKED, mbox);
    lv_obj_add_event_cb(yes, [](lv_event_t* e) {
        lv_msgbox_close((lv_obj_t*)lv_event_get_user_data(e));
        discard_now();
    }, LV_EVENT_CLICKED, mbox);
}

// ── Aviso al salir de Configuración con cambios ───────────────────────────
static void leave_warn() {
    char b[200];
    dirty_list(s_dirty, b, sizeof b);
    lv_obj_t* mbox = lv_msgbox_create(nullptr);
    lv_msgbox_add_title(mbox, LV_SYMBOL_WARNING " Tienes cambios sin guardar");
    lv_msgbox_add_text(mbox, b + strlen("Sin guardar: "));
    lv_obj_t* back = lv_msgbox_add_footer_button(mbox, "Volver");
    lv_obj_t* disc = lv_msgbox_add_footer_button(mbox, "Descartar");
    lv_obj_t* save = lv_msgbox_add_footer_button(mbox, s_dirty_rst ? "Guardar y reiniciar" : "Guardar");
    ui_msgbox_scale(mbox);
    lv_obj_add_event_cb(back, [](lv_event_t* e) {
        lv_msgbox_close((lv_obj_t*)lv_event_get_user_data(e));
        if (s_go_config) s_go_config();
    }, LV_EVENT_CLICKED, mbox);
    lv_obj_add_event_cb(disc, [](lv_event_t* e) {
        lv_msgbox_close((lv_obj_t*)lv_event_get_user_data(e));
        discard_now();
    }, LV_EVENT_CLICKED, mbox);
    lv_obj_add_event_cb(save, [](lv_event_t* e) {
        lv_msgbox_close((lv_obj_t*)lv_event_get_user_data(e));
        if (first_invalid_rule() && s_go_config) s_go_config();   // para ver el campo que falla
        save_btn_cb(nullptr);
    }, LV_EVENT_CLICKED, mbox);
}

// ═════════════════════════════════════════════════════════════════════════
// Sección «Sistema»: actualizaciones: información del sistema y firmware desde GitHub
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
static lv_obj_t* s_upd_indoor = nullptr;                 // sonda de temperatura y humedad (opcional)
static lv_obj_t* s_upd_status = nullptr;
static lv_obj_t* s_upd_dd = nullptr;
static lv_obj_t* s_upd_btn_check = nullptr;
static lv_obj_t* s_upd_btn_inst = nullptr;
static lv_obj_t* s_upd_inst_lbl = nullptr;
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
    IndoorData in;
    if (indoor_get(in)) snprintf(b, sizeof(b), "%.1f C, humedad %.0f %%", (double)in.temp_c, (double)in.rh_pct);
    else                snprintf(b, sizeof(b), "No detectada");
    lv_label_set_text(s_upd_indoor, b);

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
        ui_flag_on(lv_obj_get_parent(s_upd_dd), LV_OBJ_FLAG_HIDDEN);   // su fila no ocupa sitio
        ui_flag_on(s_upd_dd, LV_OBJ_FLAG_HIDDEN);
        ui_flag_on(s_upd_btn_inst, LV_OBJ_FLAG_HIDDEN);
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
    ui_flag_off(lv_obj_get_parent(s_upd_dd), LV_OBJ_FLAG_HIDDEN);
    ui_flag_off(s_upd_dd, LV_OBJ_FLAG_HIDDEN);
    ui_flag_off(s_upd_btn_inst, LV_OBJ_FLAG_HIDDEN);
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
// Menú y navegación entre subpáginas
// ═════════════════════════════════════════════════════════════════════════
#define MENU_COLS      3
#define MENU_ROWS      3
#define MENU_GAP       SX(6)
#define MENU_PAD       SX(7)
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

static bool checked(lv_obj_t* o) { return lv_obj_has_state(o, LV_STATE_CHECKED); }

// Estado de la conexión con el inversor: «Conectado, hace 5 s» / «Sin respuesta» / «Conectando...»
static lv_color_t inv_state_text(char* b, size_t n) {
    if (!lv_textarea_get_text(ta_logger_ip)[0]) { snprintf(b, n, "Sin configurar"); return C_WARN; }
    const uint32_t now = millis();
    if (!s_last_energy_ms) {
        snprintf(b, n, now < 60000 ? "Conectando..." : "Sin respuesta");
        return now < 60000 ? C_MUTED : C_ERR;
    }
    const uint32_t age = (now - s_last_energy_ms) / 1000;
    if (age < 60) { snprintf(b, n, "Conectado, hace %u s", (unsigned)age); return C_OK; }
    if (age < 3600) snprintf(b, n, "Sin respuesta (hace %u min)", (unsigned)(age / 60));
    else            snprintf(b, n, "Sin respuesta (hace %u h)", (unsigned)(age / 3600));
    return C_ERR;
}

// Resumen de cada tarjeta, pensado para contestar «¿está bien?». Lee los widgets en vivo: refleja
// también lo editado y aún sin guardar.
static void menu_update_summaries() {
    char b[64];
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

    const lv_color_t ic = inv_state_text(b, sizeof b);
    menu_set_summary(SEC_INV, b, ic);

    {
        unsigned wh = (unsigned)atoi(lv_textarea_get_text(s_ta_bat_cap_w));
        if (checked(s_cb_bat_auto) && g_batt_cap_wh > 0) wh = (unsigned)g_batt_cap_wh;
        snprintf(b, sizeof b, "Bater\xC3\xAD\x61 %u,%u kWh", wh / 1000, (wh % 1000) / 100);
        menu_set_summary(SEC_INST, b, C_MUTED);
    }
    snprintf(b, sizeof b, "Brillo %d %%%s", (int)lv_slider_get_value(s_slider_bl_op),
             checked(s_cb_clock) ? ", reloj en reposo" : "");
    menu_set_summary(SEC_PANT, b, C_MUTED);

    if (!checked(s_cb_wx))  menu_set_summary(SEC_WX, "Desactivado", C_MUTED);
    else if (s_wx_place[0]) menu_set_summary(SEC_WX, s_wx_place, C_MUTED);
    else {
        float la, lo;
        const bool ok = wx_parse_coord(lv_textarea_get_text(s_ta_wx_lat), -90.f, 90.f, &la) &&
                        wx_parse_coord(lv_textarea_get_text(s_ta_wx_lon), -180.f, 180.f, &lo) && wx_valid_coords(la, lo);
        menu_set_summary(SEC_WX, ok ? "Coordenadas a mano" : "Falta la localidad", ok ? C_MUTED : C_WARN);
    }

    {
        const bool tg = lv_textarea_get_text(s_ta_tg_token)[0] != '\0';
        const bool mq = checked(s_cb_mq);
        const int n = 1 + checked(s_cb_tg_solar) + checked(s_cb_tg_grid) + checked(s_cb_tg_logger) + checked(s_cb_tg_report);
        if (tg) snprintf(b, sizeof b, "Telegram activo, %d avisos%s", n, mq ? "; MQTT" : "");
        else    snprintf(b, sizeof b, mq ? "Solo MQTT (sin Telegram)" : "Sin configurar");
        menu_set_summary(SEC_AVISOS, b, tg || mq ? C_OK : C_MUTED);
    }

    {
        const bool pw = !Storage.loadAdminPassword().isEmpty();
        const bool pin = control_screen_has_pin(), wr = control_screen_writable();
        if (!pw) menu_set_summary(SEC_SEG, "Sin clave web", C_WARN);
        else {
            snprintf(b, sizeof b, "Clave web%s%s", pin ? " y PIN" : "", wr ? "" : "; inversor solo consulta");
            menu_set_summary(SEC_SEG, b, C_OK);
        }
    }

    {
        FwStatus st; fw_update_status(st);
        if (st.state == FwState::AVAILABLE) {
            snprintf(b, sizeof b, "Hay una versi\xC3\xB3n nueva: %s", st.latest);
            menu_set_summary(SEC_SYS, b, C_OK);
        } else {
            snprintf(b, sizeof b, "Versi\xC3\xB3n %s", APP_VERSION);
            menu_set_summary(SEC_SYS, b, C_MUTED);
        }
    }
    inverter_view_summary(b, sizeof(b));
    menu_set_summary(SEC_BATT, b, C_MUTED);

    // Un campo inválido en una sección prevalece sobre su resumen normal
    for (int i = 0; i < SEC_N; i++)
        if (bad[i]) menu_set_summary(i, LV_SYMBOL_WARNING " Revisar", C_ERR);
}

static void show_menu() {
    s_cur_sec = -1;
    close_ssid_list();
    kb_hide();
    for (int i = 0; i < SEC_N; i++) {
        ui_flag_on(s_sec[i], LV_OBJ_FLAG_HIDDEN);
        ui_flag_off(s_menu_btn[i], LV_OBJ_FLAG_HIDDEN);
    }
    menu_update_summaries();
    lv_label_set_text(s_title_lbl, LV_SYMBOL_SETTINGS "  Configuraci\xC3\xB3n");
    lv_obj_set_style_text_color(s_title_lbl, C_MUTED, 0);
    ui_flag_off(s_title_lbl, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_scroll_to_y(s_body, 0, LV_ANIM_OFF);
}

static void wx_show_results();            // sección «Tiempo» (más abajo)
static void inv_state_paint();

static void show_section(int idx) {
    if (idx < 0 || idx >= SEC_N) return;
    s_cur_sec = idx;
    if (idx == SEC_BATT) { inverter_view_request_read(false); inverter_view_refresh(); }   // al abrirla, datos recientes
    close_ssid_list();
    kb_hide();
    for (int i = 0; i < SEC_N; i++) {
        ui_flag_on(s_menu_btn[i], LV_OBJ_FLAG_HIDDEN);
        if (i != idx) ui_flag_on(s_sec[i], LV_OBJ_FLAG_HIDDEN);
    }
    ui_flag_off(s_sec[idx], LV_OBJ_FLAG_HIDDEN);
    char t[48];
    snprintf(t, sizeof(t), LV_SYMBOL_LEFT "  %s", SEC_TITLE[idx]);
    lv_label_set_text(s_title_lbl, t);
    lv_obj_set_style_text_color(s_title_lbl, C_ACCENT, 0);
    ui_flag_on(s_title_lbl, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_update_layout(s_sec[idx]);   // las coordenadas de una sección oculta no se calculan hasta mostrarla
    lv_obj_scroll_to_y(s_body, 0, LV_ANIM_OFF);
    if (idx == SEC_SYS) { upd_refresh(); }
    if (idx == SEC_WX) wx_show_results();
    if (idx == SEC_WIFI) s_last_net_refresh = millis() - 10000;   // IP y señal en el siguiente tick
    if (idx == SEC_INV) inv_state_paint();
    if (idx == SEC_INST) bat_auto_refresh_text();
}

static void menu_btn_cb(lv_event_t* e) {
    show_section((int)(intptr_t)lv_event_get_user_data(e));
}

// Hijos de cada tarjeta: 0 = icono, 1 = título, 2 = resumen, 3 = punto de cambios
static void layout_menu(int body_h) {
    const int cell_w = (SCREEN_WIDTH - 2 * SX(10) - (MENU_COLS - 1) * MENU_GAP) / MENU_COLS;
    const int cell_h = (body_h - MENU_Y0 - SY(4) - (MENU_ROWS - 1) * MENU_GAP) / MENU_ROWS;   // 3 filas sin desplazar
    const int inner  = cell_w - 2 * MENU_PAD;
    const int icon_w = FONT_NORMAL_SIZE + SX(8);
    const int line_s = lv_font_get_line_height(&FONT_SMALL);
    for (int i = 0; i < SEC_N; i++) {
        lv_obj_t* b = s_menu_btn[i];
        if (!b) continue;
        const int col = i % MENU_COLS, row = i / MENU_COLS;
        lv_obj_set_pos(b, SX(10) + col * (cell_w + MENU_GAP), MENU_Y0 + row * (cell_h + MENU_GAP));
        lv_obj_set_size(b, cell_w, cell_h);
        lv_obj_t* ic = lv_obj_get_child(b, 0);
        lv_obj_t* tl = lv_obj_get_child(b, 1);
        lv_obj_t* sm = lv_obj_get_child(b, 2);
        // Título en una o dos líneas; si ni así cabe, en la letra pequeña. El resumen, hasta dos líneas
        // si sobra sitio. Todo el bloque centrado en vertical.
        const lv_font_t* tf = &FONT_NORMAL;
        lv_point_t ts;
        lv_text_get_size(&ts, SEC_TITLE[i], tf, 0, 0, inner - icon_w, LV_TEXT_FLAG_NONE);
        if (ts.y > 2 * lv_font_get_line_height(tf)) {
            tf = &FONT_SMALL;
            lv_text_get_size(&ts, SEC_TITLE[i], tf, 0, 0, inner - icon_w, LV_TEXT_FLAG_NONE);
        }
        lv_obj_set_style_text_font(tl, tf, 0);
        lv_obj_set_size(tl, inner - icon_w, ts.y);
        const int sum_lines = (cell_h - ts.y - SY(8)) >= 2 * line_s ? 2 : 1;
        lv_obj_set_size(sm, inner - icon_w, sum_lines * line_s);
        const int block = ts.y + SY(2) + sum_lines * line_s;
        const int y0 = (cell_h - block) / 2;
        lv_obj_set_pos(ic, 0, y0 + (lv_font_get_line_height(tf) - lv_font_get_line_height(&FONT_NORMAL)) / 2);
        lv_obj_set_pos(tl, icon_w, y0);
        lv_obj_set_pos(sm, icon_w, y0 + ts.y + SY(2));
    }
}

static void build_menu(lv_obj_t* parent) {
    const int icon_w = FONT_NORMAL_SIZE + SX(8);
    for (int i = 0; i < SEC_N; i++) {
        lv_obj_t* b = lv_obj_create(parent);
        s_menu_btn[i] = b;
        lv_obj_set_style_bg_color(b, C_TILE, 0);
        lv_obj_set_style_bg_opa(b, LV_OPA_COVER, 0);
        lv_obj_set_style_bg_color(b, C_TILE_PRESS, LV_STATE_PRESSED);
        lv_obj_set_style_border_width(b, 0, 0);
        lv_obj_set_style_radius(b, UI_RADIUS, 0);
        lv_obj_set_style_pad_hor(b, MENU_PAD, 0);
        lv_obj_set_style_pad_ver(b, 0, 0);
        ui_flag_off(b, LV_OBJ_FLAG_SCROLLABLE);
        ui_flag_on(b, LV_OBJ_FLAG_CLICKABLE);
        lv_obj_add_event_cb(b, menu_btn_cb, LV_EVENT_CLICKED, (void*)(intptr_t)i);

        // [icono] título / resumen debajo. Son hijos directos de la tarjeta (los simuladores de capturas
        // la localizan por el texto del título).
        lv_obj_t* ic = mk_text(b, &FONT_NORMAL, lv_color_hex(SEC_COLOR[i]), SEC_ICON[i]);
        lv_obj_set_width(ic, icon_w);
        lv_obj_t* tl = mk_text(b, &FONT_NORMAL, C_WHITE, SEC_TITLE[i]);
        lv_label_set_long_mode(tl, LV_LABEL_LONG_WRAP);
        s_menu_sum[i] = mk_text(b, &FONT_SMALL, C_MUTED, "");
        lv_label_set_long_mode(s_menu_sum[i], LV_LABEL_LONG_DOT);

        // Punto ámbar arriba a la derecha: la sección tiene cambios sin guardar
        lv_obj_t* d = lv_obj_create(b);
        lv_obj_remove_style_all(d);
        lv_obj_set_size(d, SS(9), SS(9));
        lv_obj_set_style_radius(d, LV_RADIUS_CIRCLE, 0);
        lv_obj_set_style_bg_color(d, lv_color_hex(0xF59E0B), 0);
        lv_obj_set_style_bg_opa(d, LV_OPA_COVER, 0);
        ui_flag_on(d, LV_OBJ_FLAG_IGNORE_LAYOUT);
        lv_obj_align(d, LV_ALIGN_TOP_RIGHT, MENU_PAD - SS(6), SS(5));
        ui_flag_off(d, LV_OBJ_FLAG_CLICKABLE);
        ui_flag_on(d, LV_OBJ_FLAG_HIDDEN);
        s_menu_dot[i] = d;
    }
    layout_menu(CFG_BODY_FULL_H);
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

// El campo de búsqueda vacío enseña la localidad guardada, en blanco como un valor, o el ejemplo en gris.
// Va como texto de fondo: al escribir desaparece, y no cuenta como búsqueda ni como cambio sin guardar.
static void wx_show_place() {
    const char* t = s_wx_place[0] ? s_wx_place : "Ej.: Vigo";
    if (!strcmp(lv_textarea_get_placeholder_text(s_ta_wx_q), t)) return;   // se llama cada 300 ms
    lv_textarea_set_placeholder_text(s_ta_wx_q, t);
    lv_obj_set_style_text_color(s_ta_wx_q, s_wx_place[0] ? C_WHITE : C_MUTED, LV_PART_TEXTAREA_PLACEHOLDER);
}

// Estado sin búsqueda en curso: la localidad elegida, coordenadas a mano o nada
static void wx_status_idle() {
    wx_show_place();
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
    snprintf(b, sizeof b, "%.4f", (double)p->lat); ta_set_value(s_ta_wx_lat, b);
    snprintf(b, sizeof b, "%.4f", (double)p->lon); ta_set_value(s_ta_wx_lon, b);
    s_wx_setting = false;
    strlcpy(s_wx_place, p->name, sizeof s_wx_place);
    lv_textarea_set_text(s_ta_wx_q, "");                  // deja ver la localidad elegida
    lv_obj_add_state(s_cb_wx, LV_STATE_CHECKED);          // quien busca su localidad quiere ver el tiempo
    ui_flag_on(s_wx_list, LV_OBJ_FLAG_HIDDEN);       // (sin borrar: este botón está dentro; se vacía en la próxima búsqueda)
    wx_status_idle();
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
        if (ui_flag_is(s_wx_list, LV_OBJ_FLAG_HIDDEN)) wx_status_idle();
        return;
    }
    s_wx_seq = seq;
    lv_obj_clean(s_wx_list);
    if (st == WxGeoState::FAILED) {
        ui_flag_on(s_wx_list, LV_OBJ_FLAG_HIDDEN);
        wx_set_status(LV_SYMBOL_WARNING " No se pudo buscar (\xC2\xBFsin Internet?)", C_ERR);
        return;
    }
    if (n == 0) {
        ui_flag_on(s_wx_list, LV_OBJ_FLAG_HIDDEN);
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
    ui_flag_off(s_wx_list, LV_OBJ_FLAG_HIDDEN);
}

static void wx_search() {
    const char* q = lv_textarea_get_text(s_ta_wx_q);
    while (*q == ' ') q++;
    kb_hide();
    if (!*q) { ui_toast_error("Escribe el nombre de tu localidad"); return; }
    if (WiFi.status() != WL_CONNECTED) { ui_toast_error("Sin conexi\xC3\xB3n WiFi: no se puede buscar"); return; }
    if (!wx_geo_search(q)) { ui_toast_error("Ya hay una b\xC3\xBAsqueda en curso"); return; }
    lv_obj_clean(s_wx_list);
    ui_flag_on(s_wx_list, LV_OBJ_FLAG_HIDDEN);
    wx_show_results();
}

// Latitud o longitud editadas a mano: la localidad guardada deja de corresponder
static void wx_coord_edit_cb(lv_event_t*) {
    if (s_wx_setting || !s_wx_place[0]) return;
    s_wx_place[0] = '\0';
    wx_status_idle();
}

static void build_weather_section(lv_obj_t* body) {
    lv_obj_t* sec = make_section(body);
    s_sec[SEC_WX] = sec;

    s_cb_wx = check_row(sec, "Mostrar el tiempo (inicio y reloj)");

    // Localidad [campo][Buscar]: la búsqueda no es un ajuste (no cuenta como cambio sin guardar)
    const int BTN_W = SX(80);
    lv_obj_t* row;
    s_ta_wx_q = field_row(sec, "Localidad", CFG_FW - BTN_W - SX(6), false, "Ej.: Vigo", 40, &row);
    ui_flag_on(s_ta_wx_q, CFG_NOT_SETTING);
    lv_obj_add_event_cb(s_ta_wx_q, [](lv_event_t*) { wx_search(); }, LV_EVENT_READY, nullptr);   // «OK» del teclado
    s_btn_wx_q = mk_button(row, "Buscar", C_BTN, [](lv_event_t*) { wx_search(); });
    lv_obj_set_pos(s_btn_wx_q, CFG_IW - BTN_W, 0);
    lv_obj_set_size(s_btn_wx_q, BTN_W, CFG_FIELD_H);

    s_lbl_wx_st = mk_text(sec, &FONT_SMALL, C_MUTED, "");
    lv_obj_set_width(s_lbl_wx_st, lv_pct(100));
    lv_label_set_long_mode(s_lbl_wx_st, LV_LABEL_LONG_WRAP);

    s_wx_list = lv_obj_create(sec);
    lv_obj_remove_style_all(s_wx_list);
    lv_obj_set_size(s_wx_list, lv_pct(100), LV_SIZE_CONTENT);
    lv_obj_set_flex_flow(s_wx_list, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_style_pad_row(s_wx_list, SY(4), 0);
    ui_flag_off(s_wx_list, LV_OBJ_FLAG_SCROLLABLE);
    ui_flag_off(s_wx_list, LV_OBJ_FLAG_CLICKABLE);
    ui_flag_on(s_wx_list, LV_OBJ_FLAG_HIDDEN);

    // Latitud, longitud y potencia pico (con la que se estima la producción del día)
    s_ta_wx_lat = field_row(sec, "Latitud", SX(110), false, "40.4168", 9);
    add_rule(s_ta_wx_lat, valid_wx_lat, "Latitud: entre -90 y 90, con punto (ej. 40.4168)", "-0123456789.");
    lv_obj_add_event_cb(s_ta_wx_lat, wx_coord_edit_cb, LV_EVENT_VALUE_CHANGED, nullptr);
    s_ta_wx_lon = field_row(sec, "Longitud", SX(110), false, "-3.7038", 9);
    add_rule(s_ta_wx_lon, valid_wx_lon, "Longitud: entre -180 y 180, con punto (ej. -3.7038)", "-0123456789.");
    lv_obj_add_event_cb(s_ta_wx_lon, wx_coord_edit_cb, LV_EVENT_VALUE_CHANGED, nullptr);
    s_ta_wx_kwp = field_row(sec, "Placas kWp", SX(110), false, "0", 9);
    add_rule(s_ta_wx_kwp, valid_wx_kwp, "kWp: potencia pico de las placas, entre 0 y 100 (ej. 6.5)", "0123456789.");
    help_row(sec, "Con los kWp de las placas se estima la producci\xC3\xB3n solar del d\xC3\xAD\x61 (0: no estimar). "
                  "Los datos son de Open-Meteo.");
}

static void inv_state_paint() {
    if (!s_lbl_inv_state) return;
    char b[48];
    const lv_color_t c = inv_state_text(b, sizeof b);
    lv_label_set_text(s_lbl_inv_state, b);
    lv_obj_set_style_text_color(s_lbl_inv_state, c, 0);
}

// ═════════════════════════════════════════════════════════════════════════
// Construcción de las secciones
// ═════════════════════════════════════════════════════════════════════════
// Botón cuadrado al final de una fila de campo (buscar redes, buscar logger)
static lv_obj_t* square_btn(lv_obj_t* row, const char* sym, lv_event_cb_t cb, lv_obj_t** lbl_out) {
    lv_obj_t* b = lv_button_create(row);
    lv_obj_set_pos(b, CFG_IW - CFG_SCAN_BTN_W, 0);
    lv_obj_set_size(b, CFG_SCAN_BTN_W, CFG_FIELD_H);
    lv_obj_set_style_bg_color(b, lv_color_hex(0x21262D), 0);
    lv_obj_set_style_border_color(b, C_ACCENT, 0);
    lv_obj_set_style_border_width(b, 1, 0);
    lv_obj_set_style_radius(b, 6, 0);
    lv_obj_set_style_shadow_width(b, 0, 0);
    lv_obj_add_event_cb(b, cb, LV_EVENT_CLICKED, nullptr);
    lv_obj_t* l = mk_text(b, &FONT_NORMAL, C_ACCENT, sym);
    lv_obj_center(l);
    if (lbl_out) *lbl_out = l;
    return b;
}

static lv_obj_t* style_dropdown(lv_obj_t* dd) {
    lv_obj_set_style_bg_color(dd, lv_color_hex(0x21262D), 0);
    lv_obj_set_style_text_color(dd, C_WHITE, 0);
    lv_obj_set_style_text_font(dd, &FONT_SMALL, 0);
    lv_obj_set_style_border_color(dd, C_ACCENT, 0);
    lv_obj_set_style_border_width(dd, 1, 0);
    lv_obj_set_style_pad_ver(dd, 4, 0);
    lv_obj_t* list = lv_dropdown_get_list(dd);
    lv_obj_set_style_bg_color(list, C_LIST, 0);
    lv_obj_set_style_text_color(list, C_WHITE, 0);
    lv_obj_set_style_text_font(list, &FONT_SMALL, 0);
    lv_obj_set_style_border_color(list, C_ACCENT, 0);
    return dd;
}

static const int SCAN_FIELD_W = CFG_FW - CFG_SCAN_BTN_W - SX(6);   // campo con botón de búsqueda al lado

static void build_wifi_section(lv_obj_t* body) {
    lv_obj_t* sec = make_section(body);
    s_sec[SEC_WIFI] = sec;

    lv_obj_t* r;
    ta_ssid = field_row(sec, "SSID", SCAN_FIELD_W, false, "Nombre red WiFi", 32, &r);
    scan_btn = square_btn(r, LV_SYMBOL_REFRESH, scan_btn_cb, &scan_btn_lbl);
    ta_pass = field_row(sec, "Contrase\xC3\xB1\x61", CFG_FW, true, "Contrase\xC3\xB1\x61 WiFi", 63);
    add_rule(ta_pass, valid_wifi_pass, "Clave WiFi: vac\xC3\xAD\x61 (red abierta) o de 8 a 63 caracteres");

    lbl_ip   = info_row(sec, "IP del equipo");
    lbl_rssi = info_row(sec, "Se\xC3\xB1\x61l WiFi");

    s_ta_mdns = field_row(sec, "mDNS", CFG_FW, false, MDNS_HOSTNAME, 31);
    add_rule(s_ta_mdns, valid_mdns, "mDNS: letras, n\xC3\xBAmeros y guiones (m\xC3\xA1x. 31), sin guion al principio ni al final",
             "abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789-");
    help_row(sec, "Nombre en la red: con \"deye\" se abre en http://deye.local");

    // Zona horaria (DEYE-74): un cambio reinicia, porque los epochs de medianoche del
    // histórico y de la caché se calculan con la zona vigente al arrancar
    r = sec_row(sec, CFG_FIELD_H);
    row_label(r, "Zona horaria");
    s_dd_tz = style_dropdown(lv_dropdown_create(r));
    {
        String opts;
        for (size_t i = 0; i < TZ_PRESET_COUNT; i++) { if (i) opts += "\n"; opts += TZ_PRESETS[i].label; }
        lv_dropdown_set_options(s_dd_tz, opts.c_str());
    }
    lv_obj_set_pos(s_dd_tz, CFG_LBL_W, 0);
    lv_obj_set_size(s_dd_tz, CFG_FW, CFG_FIELD_H);
    // Al tocarlo, antes de abrirse, se sube hasta arriba del área desplazable: así la lista cabe
    // hacia abajo (el hueco de debajo permite subirla también en las pantallas pequeñas)
    lv_obj_add_event_cb(s_dd_tz, [](lv_event_t* e) {
        lv_obj_t* dd = (lv_obj_t*)lv_event_get_target(e);
        if (lv_dropdown_is_open(dd)) return;
        lv_area_t a, b;
        lv_obj_get_coords(dd, &a);
        lv_obj_get_coords(s_body, &b);
        lv_obj_scroll_to_y(s_body, lv_obj_get_scroll_y(s_body) + (a.y1 - b.y1) - SY(4), LV_ANIM_OFF);
        lv_obj_update_layout(s_body);
    }, LV_EVENT_PRESSED, nullptr);
    help_row(sec, "Cambiar la WiFi, el nombre mDNS o la zona horaria reinicia el equipo al guardar.");
    sec_row(sec, SY(90));                   // hueco para que la lista de zonas se abra hacia abajo
}

static void build_inverter_section(lv_obj_t* body) {
    lv_obj_t* sec = make_section(body);
    s_sec[SEC_INV] = sec;

    lv_obj_t* r;
    ta_logger_ip = field_row(sec, "IP del logger", SCAN_FIELD_W, false, "192.168.1.xxx", 15, &r);
    add_rule(ta_logger_ip, valid_logger_ip, "IP del logger no v\xC3\xA1lida (ej. 192.168.1.50)", "0123456789.");
    lv_obj_t* r_ip = r;
    ta_logger_serial = field_row(sec, "N\xC3\xBAm. de serie", CFG_FW, false, "Decimal (etiqueta)", 10);
    add_rule(ta_logger_serial, valid_logger_serial, "N\xC3\xBAm. de serie: solo d\xC3\xADgitos, de 1 a 4294967295", "0123456789");
    // Botón de autodetección de la IP del logger (verifica con el serie si es válido)
    logger_scan_button(r_ip, CFG_IW - CFG_SCAN_BTN_W, 0, CFG_SCAN_BTN_W, ta_logger_ip, ta_logger_serial);
    help_row(sec, "El n\xC3\xBAmero de serie est\xC3\xA1 en la etiqueta del datalogger. Con \xC3\xA9l, la lupa busca el "
                  "logger en la red y comprueba que responde.");
    s_lbl_inv_state = info_row(sec, "Estado");
}

static lv_obj_t* num_field(lv_obj_t* sec, const char* label, const char* ph, int max_len, bool (*ok)(const char*),
                           const char* hint, const char* chars) {
    lv_obj_t* ta = field_row(sec, label, SX(110), false, ph, max_len);
    add_rule(ta, ok, hint, chars);
    return ta;
}

static void build_install_section(lv_obj_t* body) {
    lv_obj_t* sec = make_section(body);
    s_sec[SEC_INST] = sec;

    s_ta_inv_max_w  = num_field(sec, "Inversor (W)", "6000", 5, valid_capacity,
                                "Potencia del inversor: n\xC3\xBAmero entre 1 y 65535", "0123456789");
    s_ta_grid_max_w = num_field(sec, "Red (W)", "6000", 5, valid_capacity,
                                "Potencia de red: n\xC3\xBAmero entre 1 y 65535", "0123456789");
    help_row(sec, "Potencias m\xC3\xA1ximas: dan la escala de las barras del panel de inicio.");
    heading(sec, "Bater\xC3\xAD\x61");
    s_ta_bat_cap_w  = num_field(sec, "Capacidad (Wh)", "16000", 5, valid_capacity,
                                "Capacidad de la bater\xC3\xAD\x61: n\xC3\xBAmero entre 1 y 65535", "0123456789");
    // Capacidad que el instalador configuró en el inversor (reg. 204): si se activa, manda sobre la manual
    s_cb_bat_auto = check_row(sec, "");
    s_ta_bat_vnom = num_field(sec, "Tensi\xC3\xB3n nom. (V)", "51.2", 5, valid_battery_voltage,
                              "Tensi\xC3\xB3n nominal: entre 10 y 100 V (p. ej. 51.2)", "0123456789.");
    help_row(sec, "El inversor da la capacidad en Ah; con la tensi\xC3\xB3n nominal se pasa a Wh "
                  "(51,2 V en las bater\xC3\xAD\x61s LiFePO4 de 16 celdas).");
}

static void build_screen_section(lv_obj_t* body) {
    lv_obj_t* sec = make_section(body);
    s_sec[SEC_PANT] = sec;

    s_slider_bl_op   = slider_row(sec, "Al tocarla",   10, 100, 1, "%", "Brillo al tocarla",   C_BTN);
    s_slider_bl_norm = slider_row(sec, "En reposo",     0, 100, 1, "%", "Brillo en reposo",    C_BTN);
    s_slider_bl_red  = slider_row(sec, "Reducido",      0, 100, 1, "%", "Brillo reducido",     C_BTN);
    help_row(sec, "Brillo con la pantalla en uso, en reposo de d\xC3\xAD\x61 y reducido (de noche o tras la espera).");

    s_cb_bl_inact = check_row(sec, "Reducir el brillo si no se toca");
    s_slider_bl_inact = slider_row(sec, "Espera", 1, 18, 10, "s", "Espera sin tocar", C_BTN);

    s_cb_bl_night = check_row(sec, LV_SYMBOL_MOON " Horario nocturno");
    {
        // Horas tocables (selector de rueda) y, debajo, el deslizador de rango
        lv_obj_t* r = sec_row(sec, CFG_SL_ROW_H);
        row_label(r, "De noche");
        auto hour = [&](int x) {
            lv_obj_t* v = mk_text(r, &FONT_SMALL, C_WHITE, "");
            lv_obj_set_size(v, CFG_VAL_W, FONT_SMALL_SIZE + SY(10));
            lv_obj_set_style_pad_top(v, SY(4), 0);
            ui_picker_style_value(v);
            lv_obj_align(v, LV_ALIGN_LEFT_MID, x, 0);
            return v;
        };
        s_lbl_night_from = hour(CFG_LBL_W);
        lv_obj_t* a = mk_text(r, &FONT_SMALL, C_MUTED, "a");
        lv_obj_align(a, LV_ALIGN_LEFT_MID, CFG_LBL_W + CFG_VAL_W + SX(8), 0);
        s_lbl_night_to = hour(CFG_LBL_W + CFG_VAL_W + SX(24));
        lv_obj_add_event_cb(s_lbl_night_from, [](lv_event_t*) {
            const int end = lv_slider_get_left_value(s_slider_bl_night);
            ui_picker_open("Empieza la noche", end + 1, 23, 1, lv_slider_get_value(s_slider_bl_night), "h",
                           [](int v, int) { night_set(v, lv_slider_get_left_value(s_slider_bl_night)); }, 0);
        }, LV_EVENT_CLICKED, nullptr);
        lv_obj_add_event_cb(s_lbl_night_to, [](lv_event_t*) {
            const int start = lv_slider_get_value(s_slider_bl_night);
            ui_picker_open("Acaba la noche", 0, start - 1, 1, lv_slider_get_left_value(s_slider_bl_night), "h",
                           [](int v, int) { night_set(lv_slider_get_value(s_slider_bl_night), v); }, 0);
        }, LV_EVENT_CLICKED, nullptr);

        lv_obj_t* rs = sec_row(sec, SS(16) + SY(10));
        s_slider_bl_night = lv_slider_create(rs);
        lv_obj_set_size(s_slider_bl_night, CFG_IW - SX(22), SS(16));
        lv_obj_align(s_slider_bl_night, LV_ALIGN_LEFT_MID, SX(8), 0);
        lv_slider_set_mode(s_slider_bl_night, LV_SLIDER_MODE_RANGE);
        lv_slider_set_range(s_slider_bl_night, 0, 23);
        // Fondo oscuro = noche; indicador claro = franja de día entre los botones
        lv_obj_set_style_bg_color(s_slider_bl_night, lv_color_hex(0x1A237E), LV_PART_MAIN);
        lv_obj_set_style_bg_opa(s_slider_bl_night, LV_OPA_COVER,             LV_PART_MAIN);
        lv_obj_set_style_bg_color(s_slider_bl_night, lv_color_hex(0xB0BEC5), LV_PART_INDICATOR);
        lv_obj_set_style_bg_opa(s_slider_bl_night, LV_OPA_COVER,             LV_PART_INDICATOR);
        lv_obj_set_style_bg_color(s_slider_bl_night, lv_color_hex(0xFFB300), LV_PART_KNOB);
        lv_obj_set_style_pad_all(s_slider_bl_night, SX(4),                   LV_PART_KNOB);
        lv_obj_add_event_cb(s_slider_bl_night, [](lv_event_t*) { night_paint(); }, LV_EVENT_VALUE_CHANGED, nullptr);
    }
    help_row(sec, "Entre esas horas, sin tocar la pantalla, se usa el brillo reducido.");

    s_cb_clock = check_row(sec, "Reloj grande en reposo");

    heading(sec, LV_SYMBOL_CHART " Gr\xC3\xA1\x66ica");
    cb_autoscale = check_row(sec, "Escala autom\xC3\xA1tica");
    slider_kw_global = slider_row(sec, "M\xC3\xA1ximo", 1, 20, 1, "kW", "M\xC3\xA1ximo de la gr\xC3\xA1\x66ica", C_BTN);
    help_row(sec, "Sin escala autom\xC3\xA1tica, la gr\xC3\xA1\x66ica del d\xC3\xAD\x61 va de 0 a ese m\xC3\xA1ximo.");
}

static void build_alerts_section(lv_obj_t* body) {
    lv_obj_t* sec = make_section(body);
    s_sec[SEC_AVISOS] = sec;
    TelegramConfig tgcfg{};

    heading(sec, LV_SYMBOL_BELL " Telegram");
    s_ta_tg_token = field_row(sec, "Token del bot", CFG_FW, false, "123456:ABC...", sizeof(tgcfg.token) - 1);
    add_rule(s_ta_tg_token, valid_tg_token, "Token de Telegram no v\xC3\xA1lido (formato 123456789:AAH...)");
    s_ta_tg_chatid = field_row(sec, "Chat ID", CFG_FW, false, "-100123456789", sizeof(tgcfg.chat_id) - 1);
    add_rule(s_ta_tg_chatid, valid_tg_chat, "Chat ID: un n\xC3\xBAmero (ej. -100123456789)", "-0123456789");
    s_slider_tg_warn = slider_row(sec, "Aviso bater\xC3\xAD\x61", 5, 95, 1, "%", "Aviso de bater\xC3\xAD\x61 baja",
                                  lv_color_hex(0xF5C518));
    s_slider_tg_thr  = slider_row(sec, "Cr\xC3\xADtico", 5, 50, 1, "%", "Bater\xC3\xAD\x61 cr\xC3\xADtica",
                                  lv_color_hex(0xE74C3C));

    // Avisos de: Solar · Red · Logger (tres columnas) e informe diario + Probar
    {
        lv_obj_t* r = sec_row(sec, FONT_SMALL_SIZE + SY(10));
        s_cb_tg_solar  = check_row(r, "Solar");
        s_cb_tg_grid   = check_row(r, "Red");
        s_cb_tg_logger = check_row(r, "Logger");
        lv_obj_align(s_cb_tg_solar,  LV_ALIGN_LEFT_MID, 0, 0);
        lv_obj_align(s_cb_tg_grid,   LV_ALIGN_LEFT_MID, CFG_IW / 3, 0);
        lv_obj_align(s_cb_tg_logger, LV_ALIGN_LEFT_MID, CFG_IW * 2 / 3, 0);
    }
    {
        lv_obj_t* r = sec_row(sec, CFG_BTN_H + SY(4));
        char t[40]; snprintf(t, sizeof t, "Informe diario (%02d:00)", TUNE_DAILY_REPORT_HOUR);
        s_cb_tg_report = check_row(r, t);
        lv_obj_align(s_cb_tg_report, LV_ALIGN_LEFT_MID, 0, 0);
        lv_obj_t* bt = mk_button(r, LV_SYMBOL_BELL " Probar", lv_color_hex(0x2D7D46), [](lv_event_t*) {
            Telegram.enqueueAlert(AlertType::TEST);
            ui_toast_show("Mensaje de prueba enviado a la cola de Telegram");
        });
        lv_obj_set_style_pad_hor(bt, SX(12), 0);
        lv_obj_set_size(bt, LV_SIZE_CONTENT, CFG_BTN_H);
        lv_obj_align(bt, LV_ALIGN_RIGHT_MID, 0, 0);
    }
    help_row(sec, "La bater\xC3\xAD\x61 siempre avisa; las casillas a\xC3\xB1\x61\x64\x65n los avisos de producci\xC3\xB3n solar, "
                  "cortes de red y fallos del logger.");

    heading(sec, LV_SYMBOL_UPLOAD " Home Assistant (MQTT)");
    s_cb_mq = check_row(sec, "Publicar los datos por MQTT");
    s_ta_mq_host = field_row(sec, "Servidor", CFG_FW, false, "192.168.1.10", sizeof(MqttConfig::host) - 1);
    s_ta_mq_port = field_row(sec, "Puerto", SX(110), false, "1883", 5);
    add_rule(s_ta_mq_port, valid_mq_port, "Puerto MQTT: n\xC3\xBAmero entre 1 y 65535", "0123456789");
    s_ta_mq_user = field_row(sec, "Usuario", CFG_FW, false, "(opcional)", sizeof(MqttConfig::user) - 1);
    s_ta_mq_pass = field_row(sec, "Contrase\xC3\xB1\x61", CFG_FW, true, "", sizeof(MqttConfig::pass) - 1);
    s_ta_mq_pref = field_row(sec, "Prefijo", CFG_FW, false, "deye", sizeof(MqttConfig::prefix) - 1);
    add_rule(s_ta_mq_pref, valid_mq_pref, "Prefijo MQTT: letras, n\xC3\xBAmeros, - y _ (sin espacios ni / al principio)");
    s_cb_mq_prof = check_row(sec, "Home Assistant puede cambiar el perfil del inversor");
    help_row(sec, "Home Assistant encuentra los sensores solo (autodescubrimiento). La contrase\xC3\xB1\x61 vac\xC3\xAD\x61 "
                  "conserva la guardada.");
}

static void build_security_section(lv_obj_t* body) {
    lv_obj_t* sec = make_section(body);
    s_sec[SEC_SEG] = sec;

    heading(sec, "Acceso web");
    s_lbl_pw_st = mk_text(sec, &FONT_SMALL, C_OK, "");
    s_ta_admin_pass = field_row(sec, "Nueva clave", CFG_FW, true, "Nueva contrase\xC3\xB1\x61 web...", 63);
    add_rule(s_ta_admin_pass, valid_admin_pass, "La clave web debe tener al menos 8 caracteres");
    help_row(sec, "Sin clave, la web no deja cambiar ajustes, actualizar ni borrar datos (usuario \"admin\").");

    heading(sec, "Pantalla Control");
    s_cb_inv_write = check_row(sec, "Permitir cambios en el inversor");
    help_row(sec, "Apagado, Control solo consulta: no escribe nada en el inversor.");
    s_cb_inv_pin = check_row(sec, "Pedir PIN para aplicar cambios y perfiles");
    s_ta_inv_pin = field_row(sec, "PIN", SX(110), true, "4 cifras", 4);
    add_rule(s_ta_inv_pin, valid_pin_field, "PIN: 4 cifras", "0123456789");
}

static void build_system_section(lv_obj_t* body) {
    lv_obj_t* sec = make_section(body);
    s_sec[SEC_SYS] = sec;
    const int BW = CFG_IW * 38 / 100;                           // ancho de los botones

    // [Buscar | estado de la consulta]
    lv_obj_t* r = sec_row(sec, CFG_FIELD_H);
    s_upd_btn_check = mk_button(r, LV_SYMBOL_REFRESH " Buscar", C_BTN, upd_check_cb);
    lv_obj_set_size(s_upd_btn_check, BW, CFG_FIELD_H);
    s_upd_status = mk_text(r, &FONT_SMALL, C_MUTED, "");
    lv_obj_set_pos(s_upd_status, BW + SX(10), 0);
    lv_obj_set_size(s_upd_status, CFG_IW - BW - SX(10), CFG_FIELD_H);
    lv_label_set_long_mode(s_upd_status, LV_LABEL_LONG_WRAP);

    // [versión a instalar | Instalar] (aparece tras una consulta correcta); se abre hacia arriba
    r = sec_row(sec, CFG_FIELD_H);
    s_upd_dd = style_dropdown(lv_dropdown_create(r));
    ui_flag_on(s_upd_dd, CFG_NOT_SETTING);
    lv_dropdown_set_options(s_upd_dd, " ");
    lv_dropdown_set_dir(s_upd_dd, LV_DIR_TOP);
    lv_obj_set_size(s_upd_dd, CFG_IW - BW - SX(8), CFG_FIELD_H);
    lv_obj_add_event_cb(s_upd_dd, upd_dd_cb, LV_EVENT_VALUE_CHANGED, nullptr);
    ui_flag_on(s_upd_dd, LV_OBJ_FLAG_HIDDEN);
    s_upd_btn_inst = mk_button(r, LV_SYMBOL_DOWNLOAD " Instalar", lv_color_hex(0x2D7D46), upd_install_cb, &s_upd_inst_lbl);
    lv_obj_set_pos(s_upd_btn_inst, CFG_IW - BW, 0);
    lv_obj_set_size(s_upd_btn_inst, BW, CFG_FIELD_H);
    ui_flag_on(s_upd_btn_inst, LV_OBJ_FLAG_HIDDEN);
    lv_obj_t* r_dd = r;

    heading(sec, "Equipo");
    s_upd_ver   = info_row(sec, "Versi\xC3\xB3n");
    s_upd_env   = info_row(sec, "Placa");
    s_upd_model = info_row(sec, "Modelo datos");
    s_upd_up    = info_row(sec, "En marcha");
    s_upd_mem   = info_row(sec, "RAM libre");
    s_upd_fs    = info_row(sec, "Almacenam.");
    s_upd_indoor = info_row(sec, "Sonda interior");
    // La fila de la versión a instalar solo ocupa sitio cuando hay lista
    ui_flag_on(r_dd, LV_OBJ_FLAG_HIDDEN);

    heading(sec, "Mantenimiento");
    r = sec_row(sec, CFG_FIELD_H);
    lv_obj_t* rst = mk_button(r, LV_SYMBOL_LOOP " Reiniciar el equipo", lv_color_hex(0x30363D), restart_btn_cb);
    lv_obj_set_size(rst, lv_pct(100), CFG_FIELD_H);
    help_row(sec, "Borra todas las medidas guardadas (5 min, horarias y diarias). Pide confirmaci\xC3\xB3n dos veces.");
    r = sec_row(sec, CFG_FIELD_H);
    lv_obj_t* wipe = mk_button(r, LV_SYMBOL_TRASH " Borrar todo el historial", lv_color_hex(0x7D2020), data_wipe_btn_cb);
    lv_obj_set_size(wipe, lv_pct(100), CFG_FIELD_H);
}

static void build_battery_section(lv_obj_t* body) {
    lv_obj_t* sec = make_section(body);
    s_sec[SEC_BATT] = sec;
    lv_obj_set_layout(sec, LV_LAYOUT_NONE);          // inverter_view pinta con posiciones absolutas
    lv_obj_t* go = mk_button(sec, LV_SYMBOL_EDIT " Cambiar en Control", C_BTN, [](lv_event_t*) {
        if (s_go_control) s_go_control();
    });
    lv_obj_set_style_pad_hor(go, SX(10), 0);
    lv_obj_set_size(go, LV_SIZE_CONTENT, INV_VIEW_BTN_H);
    lv_obj_set_pos(go, 0, 0);
    lv_obj_set_height(sec, inverter_view_build(sec, 0) + CFG_SEC_PAD * 2);
}

// ═════════════════════════════════════════════════════════════════════════
// Inicialización
// ═════════════════════════════════════════════════════════════════════════
void config_screen_init(lv_obj_t* parent) {
    s_cfg_parent = parent;
    lv_obj_set_style_bg_color(parent, C_BG, 0);
    lv_obj_set_style_bg_opa(parent, LV_OPA_COVER, 0);

    // ── Barras fijas arriba y abajo; en medio, el área desplazable ────────
    ui_flag_off(parent, LV_OBJ_FLAG_SCROLLABLE);
    s_body = lv_obj_create(parent);
    lv_obj_remove_style_all(s_body);
    lv_obj_set_pos(s_body, 0, CFG_TOP_H);
    lv_obj_set_size(s_body, SCREEN_WIDTH, CFG_BODY_FULL_H);
    lv_obj_set_style_pad_bottom(s_body, SY(8), 0);
    lv_obj_set_scroll_dir(s_body, LV_DIR_VER);
    lv_obj_set_scrollbar_mode(s_body, LV_SCROLLBAR_MODE_ACTIVE);
    lv_obj_set_style_bg_color(s_body, C_MUTED, LV_PART_SCROLLBAR);
    lv_obj_set_style_bg_opa(s_body, LV_OPA_60, LV_PART_SCROLLBAR);
    lv_obj_set_style_width(s_body, SS(3), LV_PART_SCROLLBAR);
    lv_obj_set_style_radius(s_body, SS(2), LV_PART_SCROLLBAR);
    lv_obj_set_style_pad_right(s_body, SS(2), LV_PART_SCROLLBAR);
    lv_obj_t* const body = s_body;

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

    // ── Secciones (en el orden del menú) ──────────────────────────────────
    build_wifi_section(body);
    build_inverter_section(body);
    build_install_section(body);
    build_screen_section(body);
    build_weather_section(body);
    build_alerts_section(body);
    build_security_section(body);
    build_system_section(body);
    build_battery_section(body);

    // ── Barra inferior: Descartar · secciones con cambios · Guardar ───────
    // Solo con cambios sin guardar; encima de los puntos de página.
    s_bar = lv_obj_create(parent);
    lv_obj_remove_style_all(s_bar);
    lv_obj_set_pos(s_bar, 0, SCREEN_HEIGHT - CFG_BOT_H + SY(2));
    lv_obj_set_size(s_bar, SCREEN_WIDTH, CFG_BTN_H);
    ui_flag_off(s_bar, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_t* disc = mk_button(s_bar, LV_SYMBOL_CLOSE " Descartar", lv_color_hex(0x30363D), discard_btn_cb);
    lv_obj_set_style_pad_hor(disc, SX(10), 0);
    lv_obj_set_size(disc, LV_SIZE_CONTENT, CFG_BTN_H);
    lv_obj_set_pos(disc, SX(10), 0);
    s_btn_save = mk_button(s_bar, LV_SYMBOL_SAVE " Guardar", C_BTN, save_btn_cb, &s_save_lbl);
    lv_obj_set_style_pad_hor(s_btn_save, SX(16), 0);
    lv_obj_set_size(s_btn_save, LV_SIZE_CONTENT, CFG_BTN_H);
    lv_obj_align(s_btn_save, LV_ALIGN_TOP_RIGHT, -SX(10), 0);
    lbl_status = mk_text(s_bar, &FONT_SMALL, C_WARN, "");
    lv_obj_set_y(lbl_status, (CFG_BTN_H - lv_font_get_line_height(&FONT_SMALL)) / 2);
    lv_label_set_long_mode(lbl_status, LV_LABEL_LONG_DOT);
    lv_obj_set_style_text_align(lbl_status, LV_TEXT_ALIGN_CENTER, 0);
    ui_flag_on(s_bar, LV_OBJ_FLAG_HIDDEN);

    // ── Teclado ────────────────────────────────────────────────────────────
    // Anclado a la capa superior para no desplazarse con el área desplazable
    kb = lv_keyboard_create(lv_layer_top());
    lv_obj_set_size(kb, SCREEN_WIDTH, SY(140));
    ui_keyboard_style(kb);
    lv_obj_align(kb, LV_ALIGN_BOTTOM_MID, 0, 0);
    ui_flag_on(kb, LV_OBJ_FLAG_HIDDEN);
    lv_obj_add_event_cb(kb, kb_event_cb, LV_EVENT_READY,  nullptr);
    lv_obj_add_event_cb(kb, kb_event_cb, LV_EVENT_CANCEL, nullptr);
    kb_hide();

    // ── Menú, valores guardados y huella de «sin cambios» ──────────────────
    build_menu(body);
    load_saved();
    show_menu();
}

void config_screen_set_nav(void (*go_config)(), void (*go_control)()) {
    s_go_config = go_config;
    s_go_control = go_control;
}

void config_screen_set_active(bool active) {
    if (s_active && !active) {
        close_ssid_list();
        kb_hide();                                   // el teclado vive en la capa superior: se vería en otra pantalla
        dirty_poll();
        if (s_dirty) leave_warn();
    }
    s_active = active;
}

// ═════════════════════════════════════════════════════════════════════════
// Refresco periódico
// ═════════════════════════════════════════════════════════════════════════
void config_screen_tick() {
    static uint32_t s_sec_tick = 0, s_dirty_tick = 0;
    const uint32_t now = millis();

    // Última lectura buena del inversor (para el estado de la conexión)
    if (g_energy_seq != s_seen_energy_seq) { s_seen_energy_seq = g_energy_seq; s_last_energy_ms = now ? now : 1; }

    if (now - s_dirty_tick >= 300) {
        s_dirty_tick = now;
        dirty_poll();
        // Ajustes guardados desde la web, Telegram o el redescubrimiento: se traen a los campos, salvo que
        // haya algo a medio editar (entonces, al guardar o descartar)
        if (!s_dirty && Storage.configVersion() != s_cfg_ver) load_saved();
    }

    // Sección abierta con datos que cambian solos
    if (s_cur_sec == SEC_SYS && now - s_sec_tick >= 500)  { s_sec_tick = now; upd_refresh(); }
    if (s_cur_sec == SEC_INV && now - s_sec_tick >= 1000) { s_sec_tick = now; inv_state_paint(); }
    if (s_cur_sec == SEC_INST && now - s_sec_tick >= 1000) { s_sec_tick = now; bat_auto_refresh_text(); }
    if (s_cur_sec == SEC_BATT && now - s_sec_tick >= 1000) { s_sec_tick = now; inverter_view_tick(); }
    if (s_cur_sec == SEC_WX && now - s_sec_tick >= 300)   { s_sec_tick = now; wx_show_results(); }

    if (now - s_last_net_refresh < 5000) return;
    s_last_net_refresh = now;
    if (s_cur_sec < 0) menu_update_summaries();   // conexión con el inversor, objetivo de la batería, WiFi…

    if (WiFi.status() == WL_CONNECTED) {
        lv_label_set_text(lbl_ip, WiFi.localIP().toString().c_str());
        int32_t rssi = WiFi.RSSI();
        const char* qual = rssi > -60 ? "Buena" : rssi > -75 ? "Regular" : "D\xC3\xA9\x62il";
        char buf[32]; snprintf(buf, sizeof(buf), "%s (%d dBm)", qual, (int)rssi);
        lv_label_set_text(lbl_rssi, buf);
        lv_obj_set_style_text_color(lbl_rssi, rssi_color(rssi), 0);
    } else {
        lv_label_set_text(lbl_ip,   "Sin conexi\xC3\xB3n");
        lv_label_set_text(lbl_rssi, "--");
        lv_obj_set_style_text_color(lbl_rssi, C_ERR, 0);
    }
}
