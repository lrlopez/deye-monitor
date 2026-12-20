#include "inverter_view.h"
#include <Arduino.h>
#include <time.h>
#include "app_state.h"
#include "inv_config.h"
#include "ui_constants.h"
#include "config.h"
#include "tuning.h"

// Sin caracteres fuera de las fuentes del proyecto (ASCII + acentos españoles + iconos): nada de «·» ni «…».

#define IV_W        (CFG_SECTION_W - CFG_SEC_PAD * 2)
#define IV_ROW_H    (FONT_SMALL_SIZE + SY(6))
#define IV_BAR_H    SY(52)
#define IV_KEY_W    (IV_W * 46 / 100)

static const lv_color_t IV_TRACK = lv_color_hex(0x21262D);

enum { INFO_CAP, INFO_CHG, INFO_DIS, INFO_GRID, INFO_SOC, INFO_MODE, INFO_PEAK, INFO_N };

static lv_obj_t* s_head  = nullptr;               // «Objetivo 25% hasta las 16:00»
static lv_obj_t* s_sub   = nullptr;               // «Sin carga desde la red - 6000 W»
static lv_obj_t* s_bar   = nullptr;               // línea temporal de 24 h
// El tramo que cruza la medianoche se dibuja en dos piezas, de ahí la séptima
static lv_obj_t* s_seg[INV_TOU_SLOTS + 1]     = {};
static lv_obj_t* s_seg_lbl[INV_TOU_SLOTS + 1] = {};
static lv_obj_t* s_hour[INV_TOU_SLOTS]        = {};
static lv_obj_t* s_now   = nullptr;
static lv_obj_t* s_day[7] = {};
static lv_obj_t* s_cell[INV_TOU_SLOTS][4] = {};
static lv_obj_t* s_info[INFO_N] = {};
static lv_obj_t* s_foot  = nullptr;
static uint32_t  s_sig   = 0;                     // firma de lo pintado, para no repintar sin cambios
static lv_obj_t* s_btn   = nullptr;               // «Actualizar»
static uint32_t  s_req_ms     = 0;                // millis() de la última lectura pedida (0 = ninguna)
static uint32_t  s_req_cfg_ms = 0;                // g_inv_cfg_ms cuando se pidió
static bool      s_user_wait  = false;            // pedida con el botón: se indica en el pie hasta que llega
static bool      s_user_fail  = false;            // no llegó a tiempo
static uint32_t  s_wr_seq     = 0;                // última escritura vista (g_inv_write_seq)

static lv_obj_t* mk_label(lv_obj_t* p, int x, int y, const lv_font_t* f, lv_color_t col, const char* txt = "") {
    lv_obj_t* l = lv_label_create(p);
    lv_obj_set_pos(l, x, y);
    lv_obj_set_style_text_font(l, f, 0);
    lv_obj_set_style_text_color(l, col, 0);
    lv_label_set_text(l, txt);
    return l;
}

static lv_obj_t* mk_box(lv_obj_t* p, int x, int y, int w, int h, lv_color_t bg, int radius) {
    lv_obj_t* o = lv_obj_create(p);
    lv_obj_remove_style_all(o);
    lv_obj_set_pos(o, x, y);
    lv_obj_set_size(o, w, h);
    lv_obj_set_style_bg_color(o, bg, 0);
    lv_obj_set_style_bg_opa(o, LV_OPA_COVER, 0);
    lv_obj_set_style_radius(o, radius, 0);
    lv_obj_remove_flag(o, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_remove_flag(o, LV_OBJ_FLAG_CLICKABLE);   // el gesto de desplazamiento llega a la pantalla
    return o;
}

static void show(lv_obj_t* o, bool v) {
    if (v) lv_obj_remove_flag(o, LV_OBJ_FLAG_HIDDEN); else lv_obj_add_flag(o, LV_OBJ_FLAG_HIDDEN);
}

int inverter_view_build(lv_obj_t* sec) {
    int y = FONT_SMALL_SIZE + SY(8);              // debajo del título de la sección

    // «Actualizar», a la altura del título de la sección: vuelve a leer la configuración del inversor
    s_btn = lv_button_create(sec);
    lv_obj_set_style_pad_hor(s_btn, SX(10), 0);
    lv_obj_set_size(s_btn, LV_SIZE_CONTENT, FONT_SMALL_SIZE + SY(10));
    lv_obj_align(s_btn, LV_ALIGN_TOP_RIGHT, 0, -SY(4));
    lv_obj_set_style_bg_color(s_btn, lv_color_hex(0x21262D), 0);
    lv_obj_set_style_border_color(s_btn, C_ACCENT, 0);
    lv_obj_set_style_border_width(s_btn, 1, 0);
    lv_obj_set_style_shadow_width(s_btn, 0, 0);
    lv_obj_set_style_radius(s_btn, 6, 0);
    lv_obj_set_style_bg_opa(s_btn, LV_OPA_50, LV_STATE_DISABLED);
    lv_obj_add_event_cb(s_btn, [](lv_event_t*) { inverter_view_request_read(true); }, LV_EVENT_CLICKED, nullptr);
    lv_obj_t* bl = mk_label(s_btn, 0, 0, &FONT_SMALL, C_ACCENT, LV_SYMBOL_REFRESH " Actualizar");
    lv_obj_center(bl);

    s_head = mk_label(sec, 0, y, &FONT_NORMAL, C_WHITE);
    y += FONT_NORMAL_SIZE + SY(5);
    s_sub  = mk_label(sec, 0, y, &FONT_SMALL, C_MUTED);
    y += FONT_SMALL_SIZE + SY(8);

    // ── Línea temporal: cada columna es un tramo y su altura, el SOC objetivo ─────────────────
    s_bar = mk_box(sec, 0, y, IV_W, IV_BAR_H, IV_TRACK, SS(4));
    for (int i = 0; i <= INV_TOU_SLOTS; i++) {
        s_seg[i]     = mk_box(s_bar, 0, 0, 1, 1, C_RUN, 0);
        s_seg_lbl[i] = mk_label(s_bar, 0, 0, &FONT_SMALL, C_WHITE);
    }
    const int now_y = FONT_SMALL_SIZE + SY(6);    // por debajo de los porcentajes, para no taparlos
    s_now = mk_box(s_bar, 0, now_y, SS(2), IV_BAR_H - now_y, C_WHITE, 0);
    y += IV_BAR_H + SY(2);
    for (int i = 0; i < INV_TOU_SLOTS; i++) s_hour[i] = mk_label(sec, 0, y, &FONT_SMALL, C_MUTED);
    y += FONT_SMALL_SIZE + SY(10);

    // ── Días en que se aplica ─────────────────────────────────────────────────────────────────
    static const char* const DAY[7] = { "L", "M", "X", "J", "V", "S", "D" };
    const int D = FONT_SMALL_SIZE + SY(8);
    mk_label(sec, 0, y + SY(3), &FONT_SMALL, C_MUTED, "Días activos");
    for (int i = 0; i < 7; i++) {
        s_day[i] = mk_box(sec, IV_KEY_W + i * (D + SX(5)), y, D, D, IV_TRACK, LV_RADIUS_CIRCLE);
        lv_obj_set_style_border_color(s_day[i], C_WHITE, 0);
        lv_obj_center(mk_label(s_day[i], 0, 0, &FONT_SMALL, C_WHITE, DAY[i]));
    }
    y += D + SY(10);

    // ── Tabla de tramos ───────────────────────────────────────────────────────────────────────
    static const char* const HDR[4] = { "Tramo", "Carga de red", "Potencia", "Objetivo" };
    const int CX[4] = { 0, IV_W * 30 / 100, IV_W * 60 / 100, IV_W * 82 / 100 };
    for (int c = 0; c < 4; c++) mk_label(sec, CX[c], y, &FONT_SMALL, C_MUTED, HDR[c]);
    y += IV_ROW_H;
    for (int i = 0; i < INV_TOU_SLOTS; i++) {
        for (int c = 0; c < 4; c++) s_cell[i][c] = mk_label(sec, CX[c], y, &FONT_SMALL, C_WHITE);
        y += IV_ROW_H;
    }
    y += SY(6);

    // ── Batería y modo de trabajo ─────────────────────────────────────────────────────────────
    static const char* const KEY[INFO_N] = { "Capacidad", "Carga máxima", "Descarga máxima", "Carga de red",
                                             "Apagado/baja/reinicio", "Modo", "Límite de red" };
    for (int i = 0; i < INFO_N; i++) {
        mk_label(sec, 0, y, &FONT_SMALL, C_MUTED, KEY[i]);
        s_info[i] = mk_label(sec, IV_KEY_W, y, &FONT_SMALL, C_WHITE, "--");
        y += IV_ROW_H;
    }
    y += SY(6);
    s_foot = mk_label(sec, 0, y, &FONT_SMALL, C_MUTED);
    y += FONT_SMALL_SIZE + SY(6);

    s_sig = 0;
    return y;
}

// Copia de lo publicado por solarmanTask. Devuelve false si el mutex está ocupado.
static bool snapshot(InvConfig& c, uint32_t& ms) {
    if (!g_mutex || xSemaphoreTake(g_mutex, pdMS_TO_TICKS(20)) != pdTRUE) return false;
    c = g_inv_cfg; ms = g_inv_cfg_ms;
    xSemaphoreGive(g_mutex);
    return true;
}

// Coloca una pieza de la línea temporal entre dos minutos del día
static void put_piece(int k, const InvTouSlot& s, int from, int to, bool active, bool dim, bool grid) {
    const int x0 = from * IV_W / 1440, x1 = to * IV_W / 1440;
    const int h  = LV_MAX(IV_BAR_H * s.soc / 100, SS(2));
    const int w  = LV_MAX(x1 - x0 - 1, 1);        // 1 px de separación entre tramos
    lv_obj_set_pos(s_seg[k], x0, IV_BAR_H - h);
    lv_obj_set_size(s_seg[k], w, h);
    lv_obj_set_style_bg_color(s_seg[k], grid ? lv_color_hex(0x2D7D46) : C_RUN, 0);
    lv_obj_set_style_bg_opa(s_seg[k], active ? LV_OPA_COVER : dim ? LV_OPA_20 : LV_OPA_50, 0);
    show(s_seg[k], true);

    char b[8]; snprintf(b, sizeof(b), "%u%%", (unsigned)s.soc);
    lv_label_set_text(s_seg_lbl[k], b);
    lv_obj_set_style_text_color(s_seg_lbl[k], active ? C_WHITE : C_MUTED2, 0);
    lv_obj_update_layout(s_seg_lbl[k]);
    const int lw = lv_obj_get_width(s_seg_lbl[k]);
    lv_obj_set_pos(s_seg_lbl[k], x0 + (w - lw) / 2, SY(3));
    show(s_seg_lbl[k], lw <= w);
}

static void paint_timeline(const InvConfig& c, int active, bool day_on) {
    int k = 0;
    for (int i = 0; i < INV_TOU_SLOTS; i++) {
        const InvTouSlot& s = c.slot[i];
        const int len = inv_tou_len_min(c, i), a = s.start_min;
        const bool grid = s.grid_charge && c.grid_charge;
        show(s_hour[i], len > 0);
        if (len == 0) continue;
        const int end = a + len;
        put_piece(k++, s, a, LV_MIN(end, 1440), i == active, !day_on, grid);
        if (end > 1440) put_piece(k++, s, 0, end - 1440, i == active, !day_on, grid);

        char b[8];
        if (a % 60) snprintf(b, sizeof(b), "%d:%02d", a / 60, a % 60);
        else        snprintf(b, sizeof(b), "%dh", a / 60);
        lv_label_set_text(s_hour[i], b);
        lv_obj_update_layout(s_hour[i]);
        lv_obj_set_x(s_hour[i], LV_MIN(a * IV_W / 1440, IV_W - lv_obj_get_width(s_hour[i])));
    }
    for (; k <= INV_TOU_SLOTS; k++) { show(s_seg[k], false); show(s_seg_lbl[k], false); }
}

void inverter_view_refresh() {
    if (!s_head) return;
    InvConfig c; uint32_t ms;
    if (!snapshot(c, ms)) return;

    struct tm t;
    const bool have_time = getLocalTime(&t, 0);
    const int  minute    = have_time ? t.tm_hour * 60 + t.tm_min : -1;
    const int32_t  age_ms  = ms ? (int32_t)(millis() - ms) : 0;   // `ms` puede ir 1 ms por delante (|1)
    const uint32_t age_min = age_ms > 0 ? (uint32_t)age_ms / 60000UL : 0;
    const uint32_t sig = (ms * 31u + (uint32_t)(minute + 1) * 2654435761u + (have_time ? t.tm_wday : 7) * 97u + age_min * 7919u) | 1u;
    if (sig == s_sig) return;
    s_sig = sig;

    char b[80];
    if (!c.valid) {
        lv_label_set_text(s_head, "Sin datos del inversor");
        lv_label_set_text(s_sub, "La configuración se lee al conectar con el datalogger.");
        for (int i = 0; i <= INV_TOU_SLOTS; i++) { show(s_seg[i], false); show(s_seg_lbl[i], false); }
        for (int i = 0; i < INV_TOU_SLOTS; i++) show(s_hour[i], false);
        show(s_now, false);
        return;
    }

    const bool day_on = have_time ? inv_tou_day_on(c, t.tm_wday) : c.tou_enabled;
    const int  active = have_time ? inv_tou_active(c, t.tm_wday, minute) : -1;

    // ── Tramo vigente ─────────────────────────────────────────────────────
    if (active >= 0) {
        const InvTouSlot& s = c.slot[active];
        const int end = inv_tou_end_min(c, active);
        const bool grid = s.grid_charge && c.grid_charge;
        snprintf(b, sizeof(b), "Objetivo %u%% hasta las %02d:%02d", (unsigned)s.soc, end / 60, end % 60);
        lv_label_set_text(s_head, b);
        snprintf(b, sizeof(b), "%s - %u W", grid ? LV_SYMBOL_CHARGE " Cargando desde la red si hace falta"
                                                 : "Sin carga desde la red", (unsigned)s.power_w);
        lv_label_set_text(s_sub, b);
    } else {
        lv_label_set_text(s_head, !c.tou_enabled ? "Programación desactivada"
                                  : have_time    ? "Hoy no se aplica la programación" : "Esperando la hora...");
        lv_label_set_text(s_sub, "");
    }

    paint_timeline(c, active, day_on);
    show(s_now, have_time);
    if (have_time) lv_obj_set_x(s_now, LV_MIN(minute * IV_W / 1440, IV_W - SS(2)));

    // ── Días (bit 0 = lunes) ──────────────────────────────────────────────
    for (int i = 0; i < 7; i++) {
        const bool on = c.tou_enabled && ((c.days >> i) & 1);
        lv_obj_set_style_bg_color(s_day[i], on ? C_ACCENT : IV_TRACK, 0);
        lv_obj_set_style_text_color(lv_obj_get_child(s_day[i], 0), on ? C_WHITE : C_MUTED, 0);
        lv_obj_set_style_border_width(s_day[i], (have_time && (t.tm_wday + 6) % 7 == i) ? LV_MAX(SS(1), 1) : 0, 0);
    }

    // ── Tabla ─────────────────────────────────────────────────────────────
    for (int i = 0; i < INV_TOU_SLOTS; i++) {
        const InvTouSlot& s = c.slot[i];
        const bool used = inv_tou_len_min(c, i) > 0;
        inv_tou_range(c, i, b, sizeof(b));
        lv_label_set_text(s_cell[i][0], used ? b : "Sin usar");
        lv_label_set_text(s_cell[i][1], !used ? "" : s.grid_charge ? "Sí" : "No");
        snprintf(b, sizeof(b), "%u W", (unsigned)s.power_w);
        lv_label_set_text(s_cell[i][2], used ? b : "");
        snprintf(b, sizeof(b), "%u%%", (unsigned)s.soc);
        lv_label_set_text(s_cell[i][3], used ? b : "");
        const lv_color_t col = i == active ? C_RUN : used ? C_WHITE : C_MUTED;
        for (int k = 0; k < 4; k++) lv_obj_set_style_text_color(s_cell[i][k], col, 0);
    }

    // ── Batería y modo (los nombres de los modos, como en el menú del inversor) ────────────────
    static const char* const MODE[3] = { "Selling first", "Zero export to load", "Zero export to CT" };
    snprintf(b, sizeof(b), "%u Ah", (unsigned)c.cap_ah);            lv_label_set_text(s_info[INFO_CAP], b);
    snprintf(b, sizeof(b), "%u A",  (unsigned)c.max_charge_a);      lv_label_set_text(s_info[INFO_CHG], b);
    snprintf(b, sizeof(b), "%u A",  (unsigned)c.max_discharge_a);   lv_label_set_text(s_info[INFO_DIS], b);
    if (c.grid_charge) snprintf(b, sizeof(b), "Activada, %u A", (unsigned)c.grid_charge_a);
    else               snprintf(b, sizeof(b), "Desactivada");
    lv_label_set_text(s_info[INFO_GRID], b);
    snprintf(b, sizeof(b), "%u%% / %u%% / %u%%", (unsigned)c.soc_shutdown, (unsigned)c.soc_low, (unsigned)c.soc_restart);
    lv_label_set_text(s_info[INFO_SOC], b);
    lv_label_set_text(s_info[INFO_MODE], MODE[c.mode]);
    // Grid Peak Shaving: importación máxima de la red (carga de batería + casa)
    if (c.peak_shave) snprintf(b, sizeof(b), "Activado, %u W", (unsigned)c.peak_shave_w);
    else              snprintf(b, sizeof(b), "Desactivado (%u W)", (unsigned)c.peak_shave_w);
    lv_label_set_text(s_info[INFO_PEAK], b);

    if (age_min == 0) snprintf(b, sizeof(b), "Leído hace menos de 1 min. Se cambia en Control.");
    else if (age_min < 120) snprintf(b, sizeof(b), "Leído hace %u min. Se cambia en Control.", (unsigned)age_min);
    else snprintf(b, sizeof(b), "Leído hace %u h. Se cambia en Control.", (unsigned)(age_min / 60));
    lv_label_set_text(s_foot, b);
    // Más del doble del periodo sin una lectura buena: los datos pueden estar anticuados
    lv_obj_set_style_text_color(s_foot, age_min > 2 * TUNE_INV_CFG_PERIOD_MS / 60000UL ? C_WARN : C_MUTED, 0);
    if (s_user_wait) {
        lv_label_set_text(s_foot, LV_SYMBOL_LOOP " Leyendo del inversor...");
        lv_obj_set_style_text_color(s_foot, C_WARN, 0);
    } else if (s_user_fail) {
        lv_label_set_text(s_foot, LV_SYMBOL_WARNING " No se pudo leer ahora: se muestra la \xC3\xBAltima lectura.");
        lv_obj_set_style_text_color(s_foot, C_ERR, 0);
    }
}

void inverter_view_request_read(bool user) {
    uint32_t cfg_ms = 0;
    if (g_mutex && xSemaphoreTake(g_mutex, pdMS_TO_TICKS(20)) == pdTRUE) {
        cfg_ms = g_inv_cfg_ms;
        s_wr_seq = g_inv_write_seq;
        xSemaphoreGive(g_mutex);
    }
    g_inv_cfg_req = true;                         // solarmanTask la lee en su próxima conexión (≤ 5 s)
    s_req_ms = millis() | 1;
    s_req_cfg_ms = cfg_ms;
    if (user) {
        s_user_wait = true;
        s_user_fail = false;
        if (s_btn) lv_obj_add_state(s_btn, LV_STATE_DISABLED);
        s_sig = 0;                                // repintar el pie ya
        inverter_view_refresh();
    }
}

void inverter_view_tick() {
    uint32_t cfg_ms = 0, wr_seq = 0;
    InvWriteStatus wr = INV_WR_IDLE;
    if (g_mutex && xSemaphoreTake(g_mutex, pdMS_TO_TICKS(20)) == pdTRUE) {
        cfg_ms = g_inv_cfg_ms; wr_seq = g_inv_write_seq; wr = g_inv_write_result.status;
        xSemaphoreGive(g_mutex);
    } else {
        return;
    }
    // Lectura pedida con el botón: llegó (otra lectura buena) o se agotó el tiempo
    if (s_user_wait) {
        const bool arrived = cfg_ms != s_req_cfg_ms;
        const bool late    = millis() - s_req_ms > TUNE_INV_VIEW_READ_TIMEOUT_MS;
        if (arrived || late) {
            s_user_wait = false;
            s_user_fail = !arrived;
            if (s_btn) lv_obj_remove_state(s_btn, LV_STATE_DISABLED);
            s_sig = 0;
        }
    }
    if (s_user_fail && cfg_ms != s_req_cfg_ms) { s_user_fail = false; s_sig = 0; }   // llegó más tarde
    // Se acaba de aplicar algo (Control, un perfil, la web, Telegram o Home Assistant): la escritura ya
    // relee, pero se pide otra lectura para mostrar lo que el inversor tiene de verdad tras guardarlo
    if (wr_seq != s_wr_seq) {
        s_wr_seq = wr_seq;
        if (wr != INV_WR_PENDING && wr != INV_WR_IDLE) inverter_view_request_read(false);
    }
    // Abierta mucho rato: relectura periódica (cambios hechos en el panel del inversor)
    if (s_req_ms && millis() - s_req_ms > TUNE_INV_VIEW_REREAD_MS) inverter_view_request_read(false);
    inverter_view_refresh();
}

bool inverter_view_summary(char* out, size_t n) {
    InvConfig c; uint32_t ms;
    if (!snapshot(c, ms) || !c.valid) { snprintf(out, n, "Sin datos"); return false; }
    struct tm t;
    const int a = getLocalTime(&t, 0) ? inv_tou_active(c, t.tm_wday, t.tm_hour * 60 + t.tm_min) : -1;
    if (a >= 0) snprintf(out, n, "Objetivo %u%%", (unsigned)c.slot[a].soc);
    else        snprintf(out, n, "%u Ah", (unsigned)c.cap_ah);
    return true;
}
