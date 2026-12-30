#include "setup_wizard.h"
#include <WiFi.h>
#include "ui_constants.h"
#include "ui_keyboard.h"
#include "ui_toast.h"
#include "ui_dialog.h"
#include "storage.h"
#include "data_store.h"
#include "config.h"
#include "input_validators.h"
#include "logger_search.h"
#include "wifi_attempt.h"

// Estructura: una cabecera, un cuerpo que se reconstruye entero al cambiar algo (render()) y un pie
// con Atrás/Siguiente. Encima, cuando hacen falta, dos capas a pantalla completa: la de escribir un
// dato (entry_*) y la de espera (busy_*). Un único temporizador (tick_cb) sigue lo que va en segundo
// plano: búsqueda de redes, conexión y búsqueda del datalogger.

enum Step { ST_WELCOME = 0, ST_WIFI, ST_LOGGER, ST_WEB, ST_SUMMARY };
#define STEPS_SHOWN 4                     // la bienvenida no cuenta: «Paso 1 de 4» es el WiFi

#define WZ_HDR_H    SY(34)
#define WZ_FOOT_H   (CFG_FIELD_H + SY(10))
#define WZ_MARGIN   SX(10)
#define WZ_W        (SCREEN_WIDTH - 2 * WZ_MARGIN)
#define WZ_BODY_H   (SCREEN_HEIGHT - WZ_HDR_H - WZ_FOOT_H)
#define WZ_KB_H     SY(150)
#define WZ_BTN_H    (FONT_SMALL_SIZE + SY(16))      // botones secundarios del cuerpo

// ── Estado ────────────────────────────────────────────────────────────────
static lv_obj_t *s_ov = nullptr, *s_body, *s_lbl_title, *s_lbl_step, *s_btn_back, *s_btn_next, *s_lbl_next;
static lv_obj_t* s_kb = nullptr;
static lv_timer_t* s_timer = nullptr;
static int s_step = ST_WELCOME;
// Un solo paso, abierto desde Configuración: el resultado se entrega a quien lo pidió, sin guardarlo
static WizardWifiCb   s_wifi_cb   = nullptr;
static WizardLoggerCb s_logger_cb = nullptr;
static bool single() { return s_wifi_cb || s_logger_cb; }

// Lo que se guardará al terminar
static struct {
    char        ssid[33];
    char        pass[64];
    LoggerFound logger;
    bool        has_logger;
    char        web[64];
} s_d;

// Redes encontradas
struct Net { char ssid[33]; int8_t rssi; bool open; };
#define NET_MAX 16
static Net  s_net[NET_MAX];
static int  s_net_n = 0;
enum ScanState { SC_RUNNING, SC_DONE, SC_ERROR };
static ScanState s_scan;
static uint8_t   s_scan_tries;

// Conexión en curso
static bool        s_connecting = false;
static char        s_try_ssid[33], s_try_pass[64];
static bool        s_try_open;
static WifiAttempt s_attempt;
static volatile uint32_t s_ev_count  = 0;      // desconexiones avisadas por el driver (otra tarea)
static volatile uint8_t  s_ev_reason = 0;
static uint32_t    s_ev_seen = 0;

// Datalogger
enum LogState { LG_IDLE, LG_SEARCH, LG_LIST, LG_NONE };
static LogState    s_lg = LG_IDLE;
static bool        s_lg_restart  = false;      // había otra búsqueda en marcha: repetir cuando acabe
static bool        s_lg_checking = false;      // comprobación de una IP escrita a mano (capa de espera)
static LoggerFound s_found[LOGGER_SEARCH_MAX];
static int         s_found_n = 0, s_sel = -1;
static int         s_pending = -1;             // resultado al que le falta el número de serie
static uint32_t    s_man_serial = 0;

static void render();
static void go(int step);
static void close_wizard();
static void wifi_done();

bool wizard_active() { return s_ov != nullptr; }

bool wizard_should_run() {
    if (Storage.loadWizardDone()) return false;
    AppConfig c{};
    Storage.loadConfig(c);
    if (c.wifi_ssid[0] != '\0') {          // ya venía configurado: no molestar
        Storage.saveWizardDone(true);
        return false;
    }
    return true;
}

static bool wifi_up() { return WiFi.status() == WL_CONNECTED; }
// Conectado a la red elegida (y no a otra anterior)
static bool wifi_ready() { return s_d.ssid[0] && wifi_up(); }

// ── Widgets básicos ───────────────────────────────────────────────────────
static lv_obj_t* mk_label(lv_obj_t* p, int x, int y, int w, const char* txt,
                          const lv_font_t* font, lv_color_t col, bool wrap = false) {
    lv_obj_t* l = lv_label_create(p);
    lv_obj_set_pos(l, x, y);
    if (w > 0) lv_obj_set_width(l, w);
    if (wrap) lv_label_set_long_mode(l, LV_LABEL_LONG_WRAP);
    lv_obj_set_style_text_font(l, font, 0);
    lv_obj_set_style_text_color(l, col, 0);
    lv_label_set_text(l, txt);
    return l;
}

static lv_obj_t* mk_btn(lv_obj_t* p, int x, int y, int w, lv_color_t bg, const char* txt,
                        lv_event_cb_t cb, lv_obj_t** lbl_out = nullptr) {
    lv_obj_t* b = lv_btn_create(p);
    lv_obj_set_pos(b, x, y);
    lv_obj_set_size(b, w, CFG_FIELD_H);
    lv_obj_set_style_bg_color(b, bg, 0);
    lv_obj_set_style_radius(b, 6, 0);
    lv_obj_set_style_shadow_width(b, 0, 0);
    lv_obj_add_event_cb(b, cb, LV_EVENT_CLICKED, nullptr);
    lv_obj_t* l = lv_label_create(b);
    lv_label_set_text(l, txt);
    lv_obj_set_style_text_font(l, &FONT_NORMAL, 0);
    lv_obj_center(l);
    if (lbl_out) *lbl_out = l;
    return b;
}

// Botón secundario del cuerpo: más bajo, contorno azul y letra pequeña. Ancho según el texto
static lv_obj_t* mk_small_btn(lv_obj_t* p, const char* txt, lv_event_cb_t cb) {
    lv_obj_t* l;
    lv_obj_t* b = mk_btn(p, 0, 0, LV_SIZE_CONTENT, C_GBTN, txt, cb, &l);
    lv_obj_set_height(b, WZ_BTN_H);
    lv_obj_set_style_border_color(b, C_ACCENT, 0);
    lv_obj_set_style_border_width(b, 1, 0);
    lv_obj_set_style_pad_hor(b, SX(10), 0);
    lv_obj_set_style_text_font(l, &FONT_SMALL, 0);
    lv_obj_set_style_text_color(l, C_RUN, 0);
    return b;
}

static lv_obj_t* mk_box(lv_obj_t* p, int x, int y, int w, int h) {
    lv_obj_t* o = lv_obj_create(p);
    lv_obj_remove_style_all(o);
    lv_obj_set_pos(o, x, y);
    lv_obj_set_size(o, w, h);
    ui_flag_off(o, LV_OBJ_FLAG_SCROLLABLE);
    return o;
}

static lv_obj_t* mk_layer() {
    lv_obj_t* o = mk_box(lv_layer_top(), 0, 0, SCREEN_WIDTH, SCREEN_HEIGHT);
    lv_obj_set_style_bg_color(o, C_BG, 0);
    lv_obj_set_style_bg_opa(o, LV_OPA_COVER, 0);
    ui_flag_on(o, LV_OBJ_FLAG_CLICKABLE);       // no deja pasar toques a lo de debajo
    return o;
}

static lv_obj_t* mk_spinner(lv_obj_t* p, int size) {
    lv_obj_t* s = lv_spinner_create(p);
    lv_obj_set_size(s, size, size);
    lv_obj_set_style_arc_width(s, size / 8, LV_PART_MAIN);
    lv_obj_set_style_arc_width(s, size / 8, LV_PART_INDICATOR);
    lv_obj_set_style_arc_color(s, C_GBTN, LV_PART_MAIN);
    lv_obj_set_style_arc_color(s, C_RUN, LV_PART_INDICATOR);
    return s;
}

// Columna desplazable de tarjetas tocables
static lv_obj_t* mk_list(lv_obj_t* p, int y, int h) {
    lv_obj_t* l = mk_box(p, 0, y, WZ_W, h);
    ui_flag_on(l, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_scroll_dir(l, LV_DIR_VER);
    lv_obj_set_flex_flow(l, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_style_pad_row(l, SY(5), 0);
    // Barra siempre a la vista cuando hay más de lo que cabe: sin ella no se nota que la lista sigue
    lv_obj_set_scrollbar_mode(l, LV_SCROLLBAR_MODE_AUTO);
    lv_obj_set_style_pad_right(l, SX(8), 0);
    lv_obj_set_style_width(l, SX(3), LV_PART_SCROLLBAR);
    lv_obj_set_style_radius(l, SX(2), LV_PART_SCROLLBAR);
    lv_obj_set_style_bg_color(l, C_MUTED, LV_PART_SCROLLBAR);
    lv_obj_set_style_bg_opa(l, LV_OPA_COVER, LV_PART_SCROLLBAR);
    return l;
}

static lv_obj_t* mk_card(lv_obj_t* list, int h, lv_event_cb_t cb, int idx) {
    lv_obj_t* c = mk_box(list, 0, 0, LV_PCT(100), h);
    lv_obj_set_style_bg_color(c, C_TILE, 0);
    lv_obj_set_style_bg_opa(c, LV_OPA_COVER, 0);
    lv_obj_set_style_bg_color(c, C_TILE_PRESS, LV_STATE_PRESSED);
    lv_obj_set_style_radius(c, UI_RADIUS, 0);
    lv_obj_set_style_pad_hor(c, SX(10), 0);
    ui_flag_on(c, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_add_event_cb(c, cb, LV_EVENT_CLICKED, (void*)(intptr_t)idx);
    return c;
}

// ── Capa de espera ────────────────────────────────────────────────────────
static lv_obj_t* s_busy = nullptr;

static void busy_close() {
    if (s_busy) { lv_obj_delete(s_busy); s_busy = nullptr; }
}

static void busy_open(const char* text, lv_event_cb_t cancel) {
    busy_close();
    s_busy = mk_layer();
    lv_obj_align(mk_spinner(s_busy, SY(56)), LV_ALIGN_CENTER, 0, -SY(44));
    lv_obj_t* l = mk_label(s_busy, 0, 0, WZ_W, text, &FONT_NORMAL, C_WHITE, true);
    lv_obj_set_style_text_align(l, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_align(l, LV_ALIGN_CENTER, 0, SY(18));
    lv_obj_align(mk_btn(s_busy, 0, 0, SX(120), C_GBTN, "Cancelar", cancel), LV_ALIGN_BOTTOM_MID, 0, -SY(16));
}

// ── Teclado de texto con fila de números ──────────────────────────────────
// Las claves WiFi mezclan letras y cifras: con el teclado de LVGL hay que cambiar de modo a cada paso.
// Va en los modos de usuario para no alterar los teclados de Configuración y Control.
#define KB_LOWER LV_KEYBOARD_MODE_USER_1
#define KB_UPPER LV_KEYBOARD_MODE_USER_2
static const char* const KB_MAP_LOWER[] = {
    "1", "2", "3", "4", "5", "6", "7", "8", "9", "0", "\n",
    "q", "w", "e", "r", "t", "y", "u", "i", "o", "p", "\n",
    "a", "s", "d", "f", "g", "h", "j", "k", "l", "\xC3\xB1", "\n",
    "ABC", "z", "x", "c", "v", "b", "n", "m", LV_SYMBOL_BACKSPACE, "\n",
    "1#", "-", LV_SYMBOL_LEFT, " ", LV_SYMBOL_RIGHT, ".", LV_SYMBOL_OK, "" };
static const char* const KB_MAP_UPPER[] = {
    "1", "2", "3", "4", "5", "6", "7", "8", "9", "0", "\n",
    "Q", "W", "E", "R", "T", "Y", "U", "I", "O", "P", "\n",
    "A", "S", "D", "F", "G", "H", "J", "K", "L", "\xC3\x91", "\n",
    "abc", "Z", "X", "C", "V", "B", "N", "M", LV_SYMBOL_BACKSPACE, "\n",
    "1#", "_", LV_SYMBOL_LEFT, " ", LV_SYMBOL_RIGHT, ".", LV_SYMBOL_OK, "" };
#define KB_K(w)  (lv_buttonmatrix_ctrl_t)((int)LV_BUTTONMATRIX_CTRL_POPOVER | (w))
#define KB_C(w)  (lv_buttonmatrix_ctrl_t)((int)LV_KEYBOARD_CTRL_BUTTON_FLAGS | (w))
#define KB_ROW   KB_K(2), KB_K(2), KB_K(2), KB_K(2), KB_K(2), KB_K(2), KB_K(2), KB_K(2), KB_K(2), KB_K(2)
static const lv_buttonmatrix_ctrl_t KB_CTRL[] = {
    KB_ROW, KB_ROW, KB_ROW,
    KB_C(3), KB_K(2), KB_K(2), KB_K(2), KB_K(2), KB_K(2), KB_K(2), KB_K(2), KB_C(3),
    KB_C(3), KB_K(2), KB_C(2), (lv_buttonmatrix_ctrl_t)6, KB_C(2), KB_K(2), KB_C(3) };

static void kb_value_cb(lv_event_t* e) {
    const uint32_t id = lv_buttonmatrix_get_selected_button(s_kb);
    const char* t = id == LV_BUTTONMATRIX_BUTTON_NONE ? nullptr : lv_buttonmatrix_get_button_text(s_kb, id);
    if (t && !strcmp(t, "ABC"))      lv_keyboard_set_mode(s_kb, KB_UPPER);
    else if (t && !strcmp(t, "abc")) lv_keyboard_set_mode(s_kb, KB_LOWER);
    else lv_keyboard_def_event_cb(e);
}

// ── Capa para escribir un dato ────────────────────────────────────────────
enum Entry { EN_SSID, EN_PASS, EN_SERIAL, EN_IP, EN_WEB };
static lv_obj_t *s_en = nullptr, *s_en_ta, *s_en_msg;
static Entry s_en_kind;

static void entry_accept(const char* text);

static void entry_close() {
    if (s_kb) { lv_keyboard_set_textarea(s_kb, nullptr); ui_flag_on(s_kb, LV_OBJ_FLAG_HIDDEN); }
    if (s_en) { lv_obj_delete(s_en); s_en = nullptr; }
}

static void entry_error(const char* msg) {
    lv_label_set_text(s_en_msg, msg);
    lv_obj_set_style_text_color(s_en_msg, C_ERR, 0);
    lv_obj_set_style_border_color(s_en_ta, C_ERR, LV_PART_MAIN);
    lv_obj_set_style_border_width(s_en_ta, 2, LV_PART_MAIN);
}

static void entry_ok_cb(lv_event_t*) {
    if (!s_en) return;
    // Copia: al aceptar se destruye el campo
    char t[64];
    strlcpy(t, lv_textarea_get_text(s_en_ta), sizeof(t));
    entry_accept(t);
}
static void entry_cancel_cb(lv_event_t*) { entry_close(); }

static void entry_open(Entry kind, const char* title, const char* initial, const char* ok, const char* help,
                       const char* error = nullptr) {
    entry_close();
    s_en_kind = kind;
    s_en = mk_layer();
    const bool numeric = kind == EN_SERIAL || kind == EN_IP;
    const bool secret  = kind == EN_PASS || kind == EN_WEB;
    const int  bw_ok = SX(94), bw_no = SX(92), gap = SX(6), y = SY(26);

    lv_obj_t* t = mk_label(s_en, WZ_MARGIN, SY(5), WZ_W, title, &FONT_NORMAL, C_WHITE);
    lv_label_set_long_mode(t, LV_LABEL_LONG_DOT);
    lv_obj_set_height(t, lv_font_get_line_height(&FONT_NORMAL));

    s_en_ta = lv_textarea_create(s_en);
    lv_obj_set_pos(s_en_ta, WZ_MARGIN, y);
    lv_obj_set_size(s_en_ta, WZ_W - bw_ok - bw_no - 2 * gap, CFG_FIELD_H);
    lv_textarea_set_one_line(s_en_ta, true);
    lv_textarea_set_max_length(s_en_ta, kind == EN_SSID ? 32 : kind == EN_SERIAL ? 10 : kind == EN_IP ? 15 : 63);
    if (numeric) lv_textarea_set_accepted_chars(s_en_ta, kind == EN_IP ? "0123456789." : "0123456789");
    lv_obj_set_style_bg_color(s_en_ta, C_GBTN, LV_PART_MAIN);
    lv_obj_set_style_bg_opa(s_en_ta, LV_OPA_COVER, LV_PART_MAIN);
    lv_obj_set_style_border_color(s_en_ta, C_ACCENT, LV_PART_MAIN);
    lv_obj_set_style_border_width(s_en_ta, 1, LV_PART_MAIN);
    lv_obj_set_style_text_color(s_en_ta, C_WHITE, LV_PART_MAIN);
    lv_obj_set_style_text_font(s_en_ta, &FONT_NORMAL, LV_PART_MAIN);
    lv_obj_set_style_pad_ver(s_en_ta, (CFG_FIELD_H - lv_font_get_line_height(&FONT_NORMAL)) / 2 - 1, LV_PART_MAIN);
    lv_obj_set_style_pad_hor(s_en_ta, SX(8), LV_PART_MAIN);
    // Cursor: una línea blanca (mismo ajuste que la pantalla Configuración)
    const lv_style_selector_t cur = (lv_style_selector_t)LV_PART_CURSOR | LV_STATE_FOCUSED;
    lv_obj_set_style_border_width(s_en_ta, 0, LV_PART_CURSOR);
    lv_obj_set_style_bg_opa(s_en_ta, LV_OPA_TRANSP, cur);
    lv_obj_set_style_border_side(s_en_ta, LV_BORDER_SIDE_LEFT, cur);
    lv_obj_set_style_border_color(s_en_ta, C_WHITE, cur);
    lv_obj_set_style_border_width(s_en_ta, 2, cur);
    lv_textarea_set_text(s_en_ta, initial);

    mk_btn(s_en, SCREEN_WIDTH - WZ_MARGIN - bw_ok - gap - bw_no, y, bw_no, C_GBTN, "Cancelar", entry_cancel_cb);
    mk_btn(s_en, SCREEN_WIDTH - WZ_MARGIN - bw_ok, y, bw_ok, C_BTN, ok, entry_ok_cb);

    int msg_y = y + CFG_FIELD_H + SY(8);
    if (secret) {
        // La clave web se crea aquí: se ve al escribirla, en vez de pedirla dos veces
        const bool shown = kind == EN_WEB;
        lv_textarea_set_password_mode(s_en_ta, !shown);
        lv_obj_t* cb = lv_checkbox_create(s_en);
        lv_checkbox_set_text(cb, "Mostrar la contrase\xC3\xB1\x61");
        lv_obj_set_pos(cb, WZ_MARGIN, msg_y);
        lv_obj_set_style_text_font(cb, &FONT_SMALL, 0);
        lv_obj_set_style_text_color(cb, C_WHITE, 0);
        lv_obj_set_ext_click_area(cb, SY(6));
        if (shown) lv_obj_add_state(cb, LV_STATE_CHECKED);
        lv_obj_add_event_cb(cb, [](lv_event_t* e) {
            lv_textarea_set_password_mode(s_en_ta, !lv_obj_has_state((lv_obj_t*)lv_event_get_target(e), LV_STATE_CHECKED));
        }, LV_EVENT_VALUE_CHANGED, nullptr);
        msg_y += FONT_SMALL_SIZE + SY(10);
    }
    s_en_msg = mk_label(s_en, WZ_MARGIN, msg_y, WZ_W, help, &FONT_SMALL, C_MUTED2, true);
    if (error) entry_error(error);

    lv_keyboard_set_mode(s_kb, numeric ? LV_KEYBOARD_MODE_NUMBER : KB_LOWER);
    lv_keyboard_set_textarea(s_kb, s_en_ta);        // deja el campo con el foco (cursor visible)
    ui_flag_off(s_kb, LV_OBJ_FLAG_HIDDEN);
    lv_obj_move_foreground(s_kb);
}

// ── Paso WiFi ─────────────────────────────────────────────────────────────
static void wifi_event_cb(arduino_event_id_t event, arduino_event_info_t info) {   // tarea de eventos
    if (event != ARDUINO_EVENT_WIFI_STA_DISCONNECTED) return;
    s_ev_reason = info.wifi_sta_disconnected.reason;
    s_ev_count  = s_ev_count + 1;
}

static void scan_start() {
    WiFi.scanDelete();
    WiFi.scanNetworks(/*async=*/true, /*show_hidden=*/false);
    s_scan = SC_RUNNING;
}

// Redes por señal, sin nombres vacíos ni repetidos (varios puntos de acceso de la misma red)
static void scan_collect(int n) {
    s_net_n = 0;
    for (int i = 0; i < n; i++) {
        const String name = WiFi.SSID(i);
        const int rssi = WiFi.RSSI(i);
        if (name.length() == 0) continue;
        int k = 0;
        while (k < s_net_n && !name.equals(s_net[k].ssid)) k++;
        if (k < s_net_n) {                                  // repetida: se queda la de más señal
            if (rssi <= s_net[k].rssi) continue;
            for (; k + 1 < s_net_n; k++) s_net[k] = s_net[k + 1];
            s_net_n--;
        }
        int pos = s_net_n;
        while (pos > 0 && s_net[pos - 1].rssi < rssi) pos--;
        if (pos >= NET_MAX) continue;
        if (s_net_n == NET_MAX) s_net_n--;
        for (int j = s_net_n; j > pos; j--) s_net[j] = s_net[j - 1];
        strlcpy(s_net[pos].ssid, name.c_str(), sizeof(s_net[pos].ssid));
        s_net[pos].rssi = (int8_t)rssi;
        s_net[pos].open = WiFi.encryptionType(i) == WIFI_AUTH_OPEN;
        s_net_n++;
    }
    WiFi.scanDelete();
}

static void ask_password(const char* error = nullptr) {
    char title[64];
    snprintf(title, sizeof(title), "Contrase\xC3\xB1\x61 de %s", s_try_ssid);
    entry_open(EN_PASS, title, s_try_pass, "Conectar",
               "Distingue may\xC3\xBAsculas y min\xC3\xBAsculas. D\xC3\xA9jala vac\xC3\xAD\x61 si la red es abierta.", error);
}

static void wifi_begin() {
    WiFi.begin(s_try_ssid, s_try_pass);
}

static void connect_start() {
    char b[80];
    snprintf(b, sizeof(b), "Conectando a %s...", s_try_ssid);
    busy_open(b, [](lv_event_t*) { s_connecting = false; busy_close(); });
    WiFi.setAutoReconnect(false);          // los reintentos los decide s_attempt
    // (en P4, disconnect() antes de la primera conexión puede fallar: solo si ya hay una)
    if (wifi_up()) WiFi.disconnect();
    s_d.ssid[0] = '\0';
    s_ev_seen = s_ev_count;
    s_attempt.start(millis());
    s_connecting = true;
    wifi_begin();
}

static void connect_tick() {
    if (wifi_up() && WiFi.SSID().equals(s_try_ssid)) {
        s_connecting = false;
        busy_close();
        WiFi.setAutoReconnect(true);
        strlcpy(s_d.ssid, s_try_ssid, sizeof(s_d.ssid));
        strlcpy(s_d.pass, s_try_pass, sizeof(s_d.pass));
        s_lg = LG_IDLE;                    // otra red: hay que volver a buscar el datalogger
        s_d.has_logger = false;
        wifi_done();
        return;
    }
    if (s_ev_count != s_ev_seen) {
        s_ev_seen = s_ev_count;
        s_attempt.on_disconnect(s_ev_reason);
    }
    const WifiAct act = s_attempt.tick(millis());
    if (act == WA_BEGIN) wifi_begin();
    if (act != WA_FAIL) return;

    s_connecting = false;
    busy_close();
    const char* why =
        s_attempt.fail == WF_PASSWORD  ? "La contrase\xC3\xB1\x61 no es correcta. Rev\xC3\xADsala y vuelve a intentarlo." :
        s_attempt.fail == WF_NOT_FOUND ? "No se encuentra la red. Acerca el equipo al router y vuelve a intentarlo." :
                                         "No se ha podido conectar. Revisa la contrase\xC3\xB1\x61 y la cobertura.";
    if (s_try_open) { render(); ui_toast_error(why); }
    else ask_password(why);
}

static void net_cb(lv_event_t* e) {
    const int i = (int)(intptr_t)lv_event_get_user_data(e);
    if (i < 0) {                                              // «Otra red»
        entry_open(EN_SSID, "Nombre de la red", "", "Seguir",
                   "Escr\xC3\xAD\x62\x65lo igual que en el router, con sus may\xC3\xBAsculas y min\xC3\xBAsculas.");
        return;
    }
    if (wifi_ready() && !strcmp(s_net[i].ssid, s_d.ssid)) { wifi_done(); return; }   // ya conectada
    const bool same = !strcmp(s_try_ssid, s_net[i].ssid);
    strlcpy(s_try_ssid, s_net[i].ssid, sizeof(s_try_ssid));
    if (!same || s_net[i].open) s_try_pass[0] = '\0';         // si se repite, conserva lo escrito
    s_try_open = s_net[i].open;
    if (s_try_open) connect_start();
    else            ask_password();
}

static void render_wifi() {
    const int top = WZ_BTN_H + SY(8);
    const char* head = s_scan == SC_RUNNING ? "Buscando redes..." :
                       s_scan == SC_ERROR   ? "No se ha podido buscar redes" :
                       s_net_n == 0         ? "No se ha encontrado ninguna red" : "Toca tu red WiFi";
    mk_label(s_body, 0, (WZ_BTN_H - lv_font_get_line_height(&FONT_NORMAL)) / 2, WZ_W, head, &FONT_NORMAL,
             s_scan == SC_ERROR ? C_ERR : C_WHITE);
    if (s_scan == SC_RUNNING) {
        lv_obj_align(mk_spinner(s_body, SY(50)), LV_ALIGN_CENTER, 0, 0);
        return;
    }
    lv_obj_align(mk_small_btn(s_body, LV_SYMBOL_REFRESH " Buscar otra vez",
                              [](lv_event_t*) { s_scan_tries = 0; scan_start(); render(); }), LV_ALIGN_TOP_RIGHT, 0, 0);

    lv_obj_t* list = mk_list(s_body, top, WZ_BODY_H - top - SY(4));
    const int lh = lv_font_get_line_height(&FONT_NORMAL);
    for (int i = -1; i < s_net_n; i++) {
        const int k = i + 1 < s_net_n ? i + 1 : -1;           // las redes y, la última, «otra red»
        lv_obj_t* c = mk_card(list, CFG_FIELD_H, net_cb, k);
        const bool cur = k >= 0 && wifi_ready() && !strcmp(s_net[k].ssid, s_d.ssid);
        const int  rssi = k >= 0 ? s_net[k].rssi : 0;
        const lv_color_t col = rssi > -60 ? C_OK : (rssi > -75 ? C_WARN : C_ERR);
        lv_obj_align(mk_label(c, 0, 0, 0, k >= 0 ? LV_SYMBOL_WIFI : LV_SYMBOL_EDIT, &FONT_NORMAL,
                              k >= 0 ? col : C_RUN), LV_ALIGN_LEFT_MID, 0, 0);
        lv_obj_t* name = mk_label(c, 0, 0, WZ_W - SX(170), k >= 0 ? s_net[k].ssid : "Otra red (oculta)",
                                  &FONT_NORMAL, cur ? C_OK : C_WHITE);
        lv_label_set_long_mode(name, LV_LABEL_LONG_DOT);
        lv_obj_set_height(name, lh);
        lv_obj_align(name, LV_ALIGN_LEFT_MID, SX(28), 0);
        if (k < 0) break;
        char info[48];
        snprintf(info, sizeof(info), "%s%s", cur ? "Conectada" : s_net[k].open ? "Abierta, " : "",
                 cur ? "" : rssi > -60 ? "se\xC3\xB1\x61l buena" : rssi > -75 ? "se\xC3\xB1\x61l justa" : "se\xC3\xB1\x61l d\xC3\xA9\x62il");
        if (info[0] == 's') info[0] = 'S';
        lv_obj_align(mk_label(c, 0, 0, 0, info, &FONT_SMALL, cur ? C_OK : C_MUTED), LV_ALIGN_RIGHT_MID, 0, 0);
    }
}

// ── Paso Inversor ─────────────────────────────────────────────────────────
static void select_logger(int i) {
    s_sel = i;
    s_d.has_logger = i >= 0;
    if (i >= 0) s_d.logger = s_found[i];
}

static void logger_search_all() {
    select_logger(-1);
    s_found_n = 0;
    s_pending = -1;
    s_lg = LG_NONE;
    if (!wifi_up()) return;
    s_lg_restart = logger_search_running();       // la de otra red o una comprobación cancelada
    if (s_lg_restart || logger_search_start(0)) s_lg = LG_SEARCH;
}

static void logger_check(const char* ip, uint32_t serial) {
    if (!wifi_up() || !logger_search_start(serial, ip)) {
        ui_toast_error(wifi_up() ? "Espera a que termine la b\xC3\xBAsqueda en curso" : "Se ha perdido la conexi\xC3\xB3n WiFi");
        return;
    }
    char b[64];
    snprintf(b, sizeof(b), "Comprobando %s...", ip);
    s_lg_checking = true;
    busy_open(b, [](lv_event_t*) { s_lg_checking = false; busy_close(); });
}

static void logger_tick() {
    LoggerFound res[LOGGER_SEARCH_MAX];
    int n = 0;
    if (!logger_search_take(res, &n)) return;
    if (!s_lg_checking && s_lg != LG_SEARCH) return;          // comprobación cancelada
    if (s_lg_restart) { logger_search_all(); return; }
    if (s_lg_checking) { s_lg_checking = false; busy_close(); }
    memcpy(s_found, res, sizeof(s_found));
    s_found_n = n;
    s_pending = -1;
    s_lg = n ? LG_LIST : LG_NONE;
    // Con uno solo y completo no hay nada que elegir
    select_logger(n == 1 && res[0].serial ? 0 : -1);
    if (s_step == ST_LOGGER) render();
}

static void ask_serial() {
    char t[12] = "";
    const uint32_t sn = s_man_serial ? s_man_serial : (s_sel >= 0 ? s_found[s_sel].serial : 0);
    if (sn) snprintf(t, sizeof(t), "%lu", (unsigned long)sn);
    entry_open(EN_SERIAL, "N\xC3\xBAmero de serie del stick WiFi", t, "Seguir",
               "Est\xC3\xA1 en la etiqueta del stick conectado al inversor y en la app de Solarman. Suele tener 10 cifras.");
}

static void found_cb(lv_event_t* e) {
    const int i = (int)(intptr_t)lv_event_get_user_data(e);
    if (s_found[i].serial == 0) { s_pending = i; ask_serial(); return; }
    select_logger(i);
    render();
}

static void render_logger() {
    if (s_lg == LG_SEARCH) {
        lv_obj_align(mk_spinner(s_body, SY(50)), LV_ALIGN_TOP_MID, 0, SY(24));
        lv_obj_t* a = mk_label(s_body, 0, SY(88), WZ_W, "Buscando el inversor en tu red...", &FONT_NORMAL, C_WHITE);
        char t[112];
        snprintf(t, sizeof(t), LV_SYMBOL_WIFI " Conectado a %s\nPuede tardar hasta un minuto. No tienes que hacer nada.", s_d.ssid);
        lv_obj_t* b = mk_label(s_body, 0, SY(88) + FONT_NORMAL_SIZE + SY(10), WZ_W, t, &FONT_SMALL, C_MUTED2, true);
        lv_obj_set_style_text_align(a, LV_TEXT_ALIGN_CENTER, 0);
        lv_obj_set_style_text_align(b, LV_TEXT_ALIGN_CENTER, 0);
        return;
    }
    const int lh = lv_font_get_line_height(&FONT_NORMAL), sh = lv_font_get_line_height(&FONT_SMALL);
    const int btn_y = WZ_BODY_H - WZ_BTN_H - SY(6);
    if (s_lg == LG_NONE) {
        mk_label(s_body, 0, SY(6), WZ_W, "No se ha encontrado el inversor", &FONT_NORMAL, C_WHITE);
        mk_label(s_body, 0, SY(6) + lh + SY(8), WZ_W,
                 "Comprueba que el stick WiFi del inversor est\xC3\xA1 encendido y conectado a la misma red "
                 "que este equipo. Tambi\xC3\xA9n puedes escribir sus datos a mano.", &FONT_SMALL, C_MUTED2, true);
    } else {
        const char* head = s_found_n > 1 && s_sel < 0 ? "Elige tu inversor" :
                           s_sel >= 0 && s_found[s_sel].status == LOGGER_OK ? "Inversor encontrado" :
                           s_sel >= 0 ? "Revisa la conexi\xC3\xB3n" : "Falta un dato";
        mk_label(s_body, 0, SY(4), WZ_W, head, &FONT_NORMAL, C_WHITE);
        const int y = SY(4) + lh + SY(6);
        lv_obj_t* list = mk_list(s_body, y, btn_y - y - SY(6));
        for (int i = 0; i < s_found_n; i++) {
            const LoggerFound& f = s_found[i];
            lv_obj_t* c = mk_card(list, lh + sh + SY(18), found_cb, i);
            const bool sel = i == s_sel;
            lv_obj_set_style_border_width(c, sel ? 2 : 0, 0);
            lv_obj_set_style_border_color(c, f.status == LOGGER_OK ? C_OK : C_WARN, 0);
            char b[96];
            if (f.serial) snprintf(b, sizeof(b), "%s  (serie %lu)", f.ip, (unsigned long)f.serial);
            else          snprintf(b, sizeof(b), "%s", f.ip);
            mk_label(c, 0, SY(7), 0, b, &FONT_NORMAL, C_WHITE);
            if (f.status == LOGGER_OK)
                snprintf(b, sizeof(b), LV_SYMBOL_OK " Responde: bater\xC3\xAD\x61 al %d %%, placas %d W", (int)f.soc, (int)f.pv_w);
            else
                snprintf(b, sizeof(b), LV_SYMBOL_WARNING " %s",
                         !f.serial                   ? "Toca aqu\xC3\xAD para escribir su n\xC3\xBAmero de serie" :
                         f.status == LOGGER_NO_REPLY ? "No responde. Revisa la direcci\xC3\xB3n IP" :
                         f.status == LOGGER_NO_SERIAL ? "Contesta, pero no parece el stick del inversor" :
                                                       "El stick contesta, pero el inversor no da datos");
            mk_label(c, 0, SY(9) + lh, 0, b, &FONT_SMALL, f.status == LOGGER_OK ? C_OK : C_WARN);
        }
    }
    lv_obj_t* a = mk_small_btn(s_body, LV_SYMBOL_REFRESH " Buscar otra vez",
                               [](lv_event_t*) { logger_search_all(); render(); });
    lv_obj_set_pos(a, 0, btn_y);
    lv_obj_t* m = mk_small_btn(s_body, LV_SYMBOL_EDIT " Escribir los datos",
                               [](lv_event_t*) { s_pending = -1; ask_serial(); });
    lv_obj_update_layout(a);
    lv_obj_set_pos(m, lv_obj_get_width(a) + SX(8), btn_y);
}

// ── Aceptar lo escrito ────────────────────────────────────────────────────
static void entry_accept(const char* t) {
    switch (s_en_kind) {
    case EN_SSID:
        if (!t[0]) { entry_error("Escribe el nombre de la red"); return; }
        strlcpy(s_try_ssid, t, sizeof(s_try_ssid));
        s_try_pass[0] = '\0';
        s_try_open = false;
        ask_password();
        break;
    case EN_PASS:
        if (!valid_wifi_pass(t)) { entry_error("Las contrase\xC3\xB1\x61s WiFi tienen entre 8 y 63 caracteres"); return; }
        strlcpy(s_try_pass, t, sizeof(s_try_pass));
        entry_close();
        connect_start();
        break;
    case EN_SERIAL:
        if (!valid_logger_serial(t)) { entry_error("Escribe el n\xC3\xBAmero de serie, solo cifras"); return; }
        s_man_serial = (uint32_t)strtoul(t, nullptr, 10);
        if (s_pending >= 0) {                                  // ya se sabía la IP
            entry_close();
            logger_check(s_found[s_pending].ip, s_man_serial);
            break;
        }
        {   // La IP empieza casi siempre como la de este equipo
            char ip[20] = "";
            if (s_sel >= 0) strlcpy(ip, s_found[s_sel].ip, sizeof(ip));
            else {
                strlcpy(ip, WiFi.localIP().toString().c_str(), sizeof(ip));
                char* dot = strrchr(ip, '.');
                if (dot) dot[1] = '\0';
            }
            entry_open(EN_IP, "Direcci\xC3\xB3n IP del stick WiFi", ip, "Probar",
                       "La ver\xC3\xA1s en la lista de dispositivos conectados de tu router.");
        }
        break;
    case EN_IP:
        if (!valid_logger_ip(t)) { entry_error("La direcci\xC3\xB3n no es v\xC3\xA1lida. Ejemplo: 192.168.1.50"); return; }
        entry_close();
        logger_check(t, s_man_serial);
        break;
    case EN_WEB:
        if (!t[0] || !valid_admin_pass(t)) { entry_error("Necesita al menos 8 caracteres"); return; }
        strlcpy(s_d.web, t, sizeof(s_d.web));
        entry_close();
        render();
        break;
    }
}

// ── Resto de pasos ────────────────────────────────────────────────────────
static void render_welcome() {
    mk_label(s_body, 0, SY(10), WZ_W, "Bienvenido", &FONT_LARGE, C_WHITE);
    const int y = SY(10) + FONT_LARGE_SIZE + SY(12);
    mk_label(s_body, 0, y, WZ_W,
             "Vamos a conectar este monitor a tu WiFi y a tu inversor Deye. Se tarda un par de minutos.",
             &FONT_NORMAL, C_MUTED, true);
    mk_label(s_body, 0, WZ_BODY_H - 2 * lv_font_get_line_height(&FONT_SMALL) - SY(10), WZ_W,
             "Ten a mano la contrase\xC3\xB1\x61 de tu WiFi. Tiene que ser la misma red a la que est\xC3\xA1 "
             "conectado el inversor, de 2,4 GHz.", &FONT_SMALL, C_MUTED2, true);
}

static void render_web() {
    const int lh = lv_font_get_line_height(&FONT_NORMAL);
    const bool set = s_d.web[0] != '\0';
    mk_label(s_body, 0, SY(6), WZ_W, set ? LV_SYMBOL_OK " Clave creada" : "Protege la administraci\xC3\xB3n web",
             &FONT_NORMAL, set ? C_OK : C_WHITE);
    mk_label(s_body, 0, SY(6) + lh + SY(8), WZ_W,
             "Con esta clave podr\xC3\xA1s cambiar ajustes y actualizar el equipo desde el navegador. Sin ella, "
             "esas p\xC3\xA1ginas quedan bloqueadas; los datos se ven igual. Puedes crearla m\xC3\xA1s tarde en "
             "Configuraci\xC3\xB3n > Seguridad.", &FONT_SMALL, C_MUTED2, true);
    mk_btn(s_body, 0, WZ_BODY_H - CFG_FIELD_H - SY(8), SX(170), set ? C_GBTN : C_BTN,
                         set ? "Cambiar la clave" : "Crear clave", [](lv_event_t*) {
        entry_open(EN_WEB, "Clave de la web (usuario: admin)", s_d.web, "Aceptar",
                   "Al menos 8 caracteres. An\xC3\xB3tala: no se puede consultar despu\xC3\xA9s.");
    });
}

static void render_summary() {
    AppConfig cfg{};
    Storage.loadConfig(cfg);
    char logger[64], web[96];
    if (s_d.has_logger)
        snprintf(logger, sizeof(logger), "%s, serie %lu", s_d.logger.ip, (unsigned long)s_d.logger.serial);
    else strlcpy(logger, "Sin configurar", sizeof(logger));
    snprintf(web, sizeof(web), "http://%s.local", cfg.mdns_hostname);
    const struct { const char* k; const char* v; lv_color_t c; } rows[] = {
        { "Red WiFi",         s_d.ssid, C_OK },
        { "Inversor",         logger, !s_d.has_logger ? C_WARN : s_d.logger.status == LOGGER_OK ? C_OK : C_WARN },
        { "Clave web",        s_d.web[0] ? "Creada" : "Sin crear", s_d.web[0] ? C_OK : C_MUTED2 },
        { "P\xC3\xA1gina web",    web, C_WHITE },
    };
    const int rh = lv_font_get_line_height(&FONT_NORMAL) + SY(12);
    int y = SY(6);
    for (const auto& r : rows) {
        mk_label(s_body, 0, y, SX(130), r.k, &FONT_NORMAL, C_MUTED);
        lv_obj_t* v = mk_label(s_body, SX(135), y, WZ_W - SX(135), r.v, &FONT_NORMAL, r.c);
        lv_label_set_long_mode(v, LV_LABEL_LONG_DOT);
        lv_obj_set_height(v, lv_font_get_line_height(&FONT_NORMAL));
        y += rh;
    }
    mk_label(s_body, 0, y + SY(6), WZ_W,
             s_d.has_logger ? "Al guardar, el equipo se reinicia y empieza a mostrar tus datos."
                            : "Al guardar, el equipo se reinicia. Para ver datos, a\xC3\xB1\x61\x64\x65 el inversor en Configuraci\xC3\xB3n.",
             &FONT_SMALL, C_MUTED2, true);
}

// ── Navegación ────────────────────────────────────────────────────────────
static void set_next(const char* txt, bool primary) {
    if (!txt) { ui_flag_on(s_btn_next, LV_OBJ_FLAG_HIDDEN); return; }
    ui_flag_off(s_btn_next, LV_OBJ_FLAG_HIDDEN);
    lv_label_set_text(s_lbl_next, txt);
    lv_obj_set_style_bg_color(s_btn_next, primary ? C_BTN : C_GBTN, 0);
}

static void wifi_done() {
    if (!s_wifi_cb) { go(ST_LOGGER); return; }
    const WizardWifiCb cb = s_wifi_cb;
    close_wizard();
    cb(s_d.ssid, s_d.pass);
}

static void render() {
    static const char* const TITLES[] = { "", "Red WiFi", "Inversor", "Clave web", "Resumen" };
    lv_obj_clean(s_body);
    lv_label_set_text(s_lbl_title, s_step == ST_WELCOME ? LV_SYMBOL_SETTINGS "  Configuraci\xC3\xB3n inicial" : TITLES[s_step]);
    if (s_step == ST_WELCOME || single()) lv_label_set_text(s_lbl_step, "");
    else lv_label_set_text_fmt(s_lbl_step, "Paso %d de %d", s_step, STEPS_SHOWN);
    if (s_step == ST_WELCOME) ui_flag_on(s_btn_back, LV_OBJ_FLAG_HIDDEN);
    else                      ui_flag_off(s_btn_back, LV_OBJ_FLAG_HIDDEN);

    static const char* const NEXT  = "Siguiente " LV_SYMBOL_RIGHT;
    static const char* const LATER = "Dejar para luego";
    if (single()) {
        lv_label_set_text(lv_obj_get_child(s_btn_back, 0), "Cancelar");
        if (s_wifi_cb) { render_wifi(); set_next(nullptr, true); }
        else { render_logger(); set_next(s_d.has_logger ? "Usar este" : nullptr, true); }
        return;
    }
    switch (s_step) {
    case ST_WELCOME: render_welcome(); set_next("Empezar " LV_SYMBOL_RIGHT, true); break;
    case ST_WIFI:    render_wifi();    set_next(wifi_ready() ? NEXT : nullptr, true); break;
    case ST_LOGGER:  render_logger();  set_next(s_d.has_logger ? NEXT : LATER, s_d.has_logger); break;
    case ST_WEB:     render_web();     set_next(s_d.web[0] ? NEXT : LATER, s_d.web[0] != '\0'); break;
    default:         render_summary(); set_next("Guardar y reiniciar", true); break;
    }
}

static void go(int step) {
    s_step = step;
    if (step == ST_LOGGER && s_lg == LG_IDLE) logger_search_all();
    render();
}

static void close_wizard() {
    if (s_timer) { lv_timer_delete(s_timer); s_timer = nullptr; }
    s_connecting = s_lg_checking = false;
    busy_close();
    entry_close();
    if (s_kb) { lv_obj_delete(s_kb); s_kb = nullptr; }
    if (s_ov) { lv_obj_delete(s_ov); s_ov = nullptr; }
    s_wifi_cb = nullptr;
    s_logger_cb = nullptr;
    WiFi.setAutoReconnect(true);
}

// Guarda la configuración, marca el asistente como completado y reinicia
static void finish_and_restart() {
    AppConfig cfg{};
    Storage.loadConfig(cfg);                     // conserva mDNS y capacidades por defecto
    strlcpy(cfg.wifi_ssid, s_d.ssid, sizeof(cfg.wifi_ssid));
    strlcpy(cfg.wifi_pass, s_d.pass, sizeof(cfg.wifi_pass));
    if (s_d.has_logger) {
        strlcpy(cfg.logger_ip, s_d.logger.ip, sizeof(cfg.logger_ip));
        cfg.logger_serial = s_d.logger.serial;
    }
    Storage.saveConfig(cfg);
    if (s_d.web[0]) Storage.saveAdminPassword(s_d.web);
    Storage.saveWizardDone(true);

    lv_obj_clean(s_body);
    ui_flag_on(s_btn_back, LV_OBJ_FLAG_HIDDEN);
    ui_flag_on(s_btn_next, LV_OBJ_FLAG_HIDDEN);
    lv_obj_center(mk_label(s_body, 0, 0, 0, LV_SYMBOL_OK " Guardado. Reiniciando...", &FONT_NORMAL, C_OK));
    lv_refr_now(nullptr);
    Store.flush();
    delay(1200);
    ESP.restart();
}

static void next_cb(lv_event_t*) {
    if (s_logger_cb) {
        const WizardLoggerCb cb = s_logger_cb;
        close_wizard();
        cb(s_d.logger.ip, s_d.logger.serial);
        return;
    }
    if (s_step == ST_SUMMARY) finish_and_restart();
    else go(s_step + 1);
}
void wizard_restore_wifi() {
    AppConfig c{};
    Storage.loadConfig(c);
    if (!c.wifi_ssid[0] || (wifi_up() && WiFi.SSID().equals(c.wifi_ssid))) return;
    if (wifi_up()) WiFi.disconnect();
    WiFi.begin(c.wifi_ssid, c.wifi_pass);
}

static void back_cb(lv_event_t*) {
    if (single()) {
        const bool wifi = s_wifi_cb != nullptr;
        close_wizard();
        if (wifi) wizard_restore_wifi();       // por si se había probado otra red
        return;
    }
    if (s_step > ST_WELCOME) go(s_step - 1);
}

static void skip_confirm_no_cb(lv_event_t* e)  { lv_msgbox_close((lv_obj_t*)lv_event_get_user_data(e)); }
static void skip_confirm_yes_cb(lv_event_t* e) {
    lv_msgbox_close((lv_obj_t*)lv_event_get_user_data(e));
    Storage.saveWizardDone(true);              // no volver a ofrecerlo
    close_wizard();
    if (wifi_up()) WiFi.disconnect();          // la conexión del paso WiFi, que no se ha guardado
}

static void skip_cb(lv_event_t*) {
    lv_obj_t* mbox = lv_msgbox_create(nullptr);   // modal en layer_top
    lv_msgbox_add_title(mbox, "Omitir el asistente");
    lv_msgbox_add_text(mbox, "No se guardar\xC3\xA1 nada de lo que hayas puesto y el asistente no volver\xC3\xA1 a salir. "
                             "Podr\xC3\xA1s hacerlo todo desde la pantalla Configuraci\xC3\xB3n.");
    lv_obj_t* no  = lv_msgbox_add_footer_button(mbox, "Seguir aqu\xC3\xAD");
    lv_obj_t* yes = lv_msgbox_add_footer_button(mbox, "Omitir");
    ui_msgbox_scale(mbox);
    lv_obj_add_event_cb(no,  skip_confirm_no_cb,  LV_EVENT_CLICKED, mbox);
    lv_obj_add_event_cb(yes, skip_confirm_yes_cb, LV_EVENT_CLICKED, mbox);
}

// ── Segundo plano ─────────────────────────────────────────────────────────
static void scan_tick() {
    const int n = WiFi.scanComplete();
    if (n == WIFI_SCAN_RUNNING) return;
    if (n < 0) {                                   // el driver no ha podido empezar: insistir un poco
        if (++s_scan_tries < 4) { scan_start(); return; }
        s_scan = SC_ERROR;
    } else {
        scan_collect(n);
        s_scan = SC_DONE;
    }
    if (s_step == ST_WIFI) render();
}

static void tick_cb(lv_timer_t*) {
    if (s_scan == SC_RUNNING && !s_connecting) scan_tick();
    logger_tick();
    if (s_connecting) connect_tick();
}

// ── Construcción ──────────────────────────────────────────────────────────
static void open_at(int step) {
    s_step = step;
    s_d = {};
    s_try_ssid[0] = s_try_pass[0] = '\0';
    s_lg = LG_IDLE;
    s_found_n = 0;
    s_sel = s_pending = -1;
    s_man_serial = 0;
    static bool s_ev_hooked = false;
    if (!s_ev_hooked) { WiFi.onEvent(wifi_event_cb); s_ev_hooked = true; }

    s_ov = mk_layer();
    s_lbl_title = mk_label(s_ov, WZ_MARGIN, SY(7), 0, "", &FONT_NORMAL, C_WHITE);
    // A la derecha, junto a «Omitir»: centrado chocaba con el título en 480 px
    s_lbl_step = mk_label(s_ov, SCREEN_WIDTH - WZ_MARGIN - SX(70) - SX(100), SY(9), SX(90), "",
                          &FONT_SMALL, C_MUTED);
    lv_obj_set_style_text_align(s_lbl_step, LV_TEXT_ALIGN_RIGHT, 0);
    lv_obj_t* skip = mk_label(s_ov, SCREEN_WIDTH - WZ_MARGIN - SX(70), SY(9), SX(70), "Omitir",
                              &FONT_SMALL, C_RUN);
    lv_obj_set_style_text_align(skip, LV_TEXT_ALIGN_RIGHT, 0);
    ui_flag_on(skip, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_set_ext_click_area(skip, SY(10));
    lv_obj_add_event_cb(skip, skip_cb, LV_EVENT_CLICKED, nullptr);
    if (single()) ui_flag_on(skip, LV_OBJ_FLAG_HIDDEN);

    s_body = mk_box(s_ov, WZ_MARGIN, WZ_HDR_H, WZ_W, WZ_BODY_H);

    s_btn_back = mk_btn(s_ov, WZ_MARGIN, SCREEN_HEIGHT - WZ_FOOT_H, SX(110), C_GBTN,
                        LV_SYMBOL_LEFT " Atr\xC3\xA1s", back_cb);
    s_btn_next = mk_btn(s_ov, SCREEN_WIDTH - WZ_MARGIN - SX(190), SCREEN_HEIGHT - WZ_FOOT_H, SX(190), C_BTN,
                        "", next_cb, &s_lbl_next);

    s_kb = lv_keyboard_create(lv_layer_top());
    lv_obj_set_size(s_kb, SCREEN_WIDTH, WZ_KB_H);
    ui_keyboard_style(s_kb);
    lv_obj_align(s_kb, LV_ALIGN_BOTTOM_MID, 0, 0);
    lv_obj_set_style_pad_all(s_kb, SS(3), LV_PART_MAIN);
    lv_obj_set_style_pad_gap(s_kb, SS(3), LV_PART_MAIN);
    lv_keyboard_set_map(s_kb, KB_LOWER, KB_MAP_LOWER, KB_CTRL);
    lv_keyboard_set_map(s_kb, KB_UPPER, KB_MAP_UPPER, KB_CTRL);
    lv_obj_remove_event_cb(s_kb, lv_keyboard_def_event_cb);
    lv_obj_add_event_cb(s_kb, kb_value_cb, LV_EVENT_VALUE_CHANGED, nullptr);
    lv_obj_add_event_cb(s_kb, entry_ok_cb, LV_EVENT_READY, nullptr);
    lv_obj_add_event_cb(s_kb, entry_cancel_cb, LV_EVENT_CANCEL, nullptr);
    ui_flag_on(s_kb, LV_OBJ_FLAG_HIDDEN);

    s_scan = SC_DONE;
    s_timer = lv_timer_create(tick_cb, 200, nullptr);
}

static void scan_begin() {
    s_scan_tries = 0;
    s_net_n = 0;
    // Sin conexión, los reintentos del driver no dejan buscar redes
    if (!wifi_up()) WiFi.setAutoReconnect(false);
    scan_start();
}

void wizard_start() {
    if (s_ov) return;
    open_at(ST_WELCOME);
    scan_begin();                              // ya durante la bienvenida: la lista suele estar lista al llegar
    render();
}

void wizard_open_wifi(WizardWifiCb cb) {
    if (s_ov) return;
    s_wifi_cb = cb;
    open_at(ST_WIFI);
    AppConfig c{};
    Storage.loadConfig(c);
    if (wifi_up() && WiFi.SSID().equals(c.wifi_ssid)) {   // la de ahora sale como «Conectada»
        strlcpy(s_d.ssid, c.wifi_ssid, sizeof(s_d.ssid));
        strlcpy(s_d.pass, c.wifi_pass, sizeof(s_d.pass));
    }
    scan_begin();
    render();
}

void wizard_open_logger(WizardLoggerCb cb) {
    if (s_ov) return;
    s_logger_cb = cb;
    open_at(ST_LOGGER);
    strlcpy(s_d.ssid, WiFi.SSID().c_str(), sizeof(s_d.ssid));
    go(ST_LOGGER);                             // empieza a buscar
}
