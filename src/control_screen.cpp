#include "control_screen.h"
#include <Arduino.h>
#include <stdarg.h>
#include "app_state.h"
#include "inv_config.h"
#include "inv_profile.h"
#include "pin_lock.h"
#include "storage.h"
#include "tuning.h"
#include "ui_constants.h"
#include "config.h"

// Sin caracteres fuera de las fuentes del proyecto (ASCII + acentos españoles + iconos): nada de «·», «…»
// ni «→» (la flecha de «actual → nuevo» es LV_SYMBOL_RIGHT).

extern volatile bool g_ota_active;   // main.cpp: actualización de firmware en curso

// ── Geometría ─────────────────────────────────────────────────────────────
#define CT_DOTS_H    SS(16)                                  // barra de los puntos de paginación
#define CT_FOOT_H    (FONT_NORMAL_SIZE + SY(16))
#define CT_FOOT_Y    (SCREEN_HEIGHT - CT_DOTS_H - CT_FOOT_H)
#define CT_BODY_Y    (NAV_H + SY(2))
#define CT_BODY_H    (CT_FOOT_Y - CT_BODY_Y)
#define CT_ROW_H     (FONT_NORMAL_SIZE + FONT_SMALL_SIZE + SY(12))
#define CT_PAD       SX(10)
#define CT_BTN_W     SX(40)
#define CT_BTN_H     (FONT_NORMAL_SIZE + SY(12))
#define CT_VAL_W     SX(76)
#define CT_DD_W      SX(196)
#define CT_TAB_W     SX(74)

static const lv_color_t CT_ROW_BG = lv_color_hex(0x161B22);

// ── Filas editables ───────────────────────────────────────────────────────
enum RowKind : uint8_t { RK_STEP, RK_LIST, RK_SWITCH };
enum { TAB_PROF = 0, TAB_MODE, TAB_BATT, TAB_TOU, TAB_N };

struct RowDef {
    uint8_t     tab;
    uint32_t    field;          // INV_F_*
    RowKind     kind;
    const char* label;
    const char* unit;           // RK_STEP
    int         min, max, step; // RK_STEP
    const char* opts;           // RK_LIST: opciones separadas por '\n'
    const char* hint;           // explicación (RK_LIST: una por opción, separadas por '\n')
};

static const RowDef ROWS[] = {
    { TAB_MODE, INV_F_MODE, RK_LIST, "Modo de trabajo", nullptr, 0, 2, 1,
      "Selling first\nZero export to load\nZero export to CT",
      "Vende a la red lo que sobra\nSin vertido, solo la salida LOAD\nSin vertido, según la pinza CT" },
    { TAB_MODE, INV_F_PATTERN, RK_LIST, "Prioridad del sol", nullptr, 0, 1, 1,
      "Batería primero\nCargas primero",
      "El sol carga primero la batería\nEl sol alimenta primero la casa" },
    { TAB_MODE, INV_F_SOLAR_SELL, RK_SWITCH, "Vender excedente solar", nullptr, 0, 1, 1, nullptr,
      "Exporta a la red lo que sobra del sol" },
    { TAB_MODE, INV_F_SELL_W, RK_STEP, "Venta máxima", "W", 0, TUNE_INV_MAX_W, 100, nullptr,
      "Tope de lo que se vende a la red" },
    { TAB_MODE, INV_F_PEAK, RK_SWITCH, "Limitar la importación", nullptr, 0, 1, 1, nullptr,
      "Grid Peak Shaving: casa y batería juntas" },
    { TAB_MODE, INV_F_PEAK_W, RK_STEP, "Importación máxima", "W", 0, TUNE_INV_MAX_PEAK_W, 100, nullptr,
      "Lo más que se toma de la red" },
    { TAB_BATT, INV_F_CHG_A, RK_STEP, "Carga máxima", "A", 0, TUNE_INV_MAX_BATT_A, 5, nullptr,
      "Al cargar la batería" },
    { TAB_BATT, INV_F_DIS_A, RK_STEP, "Descarga máxima", "A", 0, TUNE_INV_MAX_BATT_A, 5, nullptr,
      "Lo que puede entregar la batería" },
    { TAB_BATT, INV_F_SOC_SHUT, RK_STEP, "Apagado", "%", TUNE_INV_MIN_SOC, 100, 1, nullptr,
      "Por debajo, deja de usar la batería" },
    { TAB_BATT, INV_F_SOC_LOW, RK_STEP, "Batería baja", "%", TUNE_INV_MIN_SOC, 100, 1, nullptr,
      "Nivel de aviso de batería baja" },
    { TAB_BATT, INV_F_SOC_RESTART, RK_STEP, "Reinicio", "%", TUNE_INV_MIN_SOC, 100, 1, nullptr,
      "Tras un apagado, vuelve a usarla aquí" },
    { TAB_BATT, INV_F_GRID_CHARGE, RK_SWITCH, "Cargar desde la red", nullptr, 0, 1, 1, nullptr,
      "En los tramos marcados del horario" },
    { TAB_BATT, INV_F_GRID_A, RK_STEP, "Corriente desde la red", "A", 0, TUNE_INV_MAX_BATT_A, 5, nullptr,
      "Al cargar la batería con la red" },
    { TAB_BATT, INV_F_GRID_SOC, RK_STEP, "Cargar con la red bajo", "%", TUNE_INV_MIN_SOC, 100, 1, nullptr,
      "Por debajo, empieza a cargar con la red" },
};
static const int ROW_N = (int)(sizeof(ROWS) / sizeof(ROWS[0]));

static int get_val(const InvConfig& c, uint32_t f) {
    switch (f) {
        case INV_F_MODE:        return c.mode;
        case INV_F_PATTERN:     return c.energy_pattern;
        case INV_F_SOLAR_SELL:  return c.solar_sell;
        case INV_F_SELL_W:      return c.max_sell_w;
        case INV_F_CHG_A:       return c.max_charge_a;
        case INV_F_DIS_A:       return c.max_discharge_a;
        case INV_F_SOC_SHUT:    return c.soc_shutdown;
        case INV_F_SOC_LOW:     return c.soc_low;
        case INV_F_SOC_RESTART: return c.soc_restart;
        case INV_F_GRID_CHARGE: return c.grid_charge;
        case INV_F_GRID_A:      return c.grid_charge_a;
        case INV_F_GRID_SOC:    return c.grid_charge_soc;
        case INV_F_PEAK:        return c.peak_shave;
        case INV_F_PEAK_W:      return c.peak_shave_w;
        default:                return 0;
    }
}

static void set_val(InvConfig& c, uint32_t f, int v) {
    switch (f) {
        case INV_F_MODE:        c.mode            = (uint8_t)v;  break;
        case INV_F_PATTERN:     c.energy_pattern  = (uint8_t)v;  break;
        case INV_F_SOLAR_SELL:  c.solar_sell      = v != 0;      break;
        case INV_F_SELL_W:      c.max_sell_w      = (uint16_t)v; break;
        case INV_F_CHG_A:       c.max_charge_a    = (uint16_t)v; break;
        case INV_F_DIS_A:       c.max_discharge_a = (uint16_t)v; break;
        case INV_F_SOC_SHUT:    c.soc_shutdown    = (uint8_t)v;  break;
        case INV_F_SOC_LOW:     c.soc_low         = (uint8_t)v;  break;
        case INV_F_SOC_RESTART: c.soc_restart     = (uint8_t)v;  break;
        case INV_F_GRID_CHARGE: c.grid_charge     = v != 0;      break;
        case INV_F_GRID_A:      c.grid_charge_a   = (uint16_t)v; break;
        case INV_F_GRID_SOC:    c.grid_charge_soc = (uint8_t)v;  break;
        case INV_F_PEAK:        c.peak_shave      = v != 0;      break;
        case INV_F_PEAK_W:      c.peak_shave_w    = (uint16_t)v; break;
        default: break;
    }
}

static const RowDef* row_of(uint32_t f) {
    for (int i = 0; i < ROW_N; i++) if (ROWS[i].field == f) return &ROWS[i];
    return nullptr;
}

// Línea `idx` (0..) de un texto separado por '\n'
static void nth_line(const char* s, int idx, char* out, size_t n) {
    out[0] = '\0';
    if (!s) return;
    for (int k = 0; k < idx && *s; k++) { s = strchr(s, '\n'); if (!s) return; s++; }
    size_t i = 0;
    while (s[i] && s[i] != '\n' && i + 1 < n) { out[i] = s[i]; i++; }
    out[i] = '\0';
}

// Valor tal como se lee: «40 A», «Zero export to CT», «Sí»
static void fmt_val(const RowDef& r, int v, char* out, size_t n) {
    if (r.kind == RK_LIST)        nth_line(r.opts, v, out, n);
    else if (r.kind == RK_SWITCH) snprintf(out, n, "%s", v ? "Sí" : "No");
    else                          snprintf(out, n, "%d %s", v, r.unit);
}

// ── Estado ────────────────────────────────────────────────────────────────
static lv_obj_t* s_tile     = nullptr;
static lv_obj_t* s_tab[TAB_N] = {};
static lv_obj_t* s_status   = nullptr;   // «Leído hace 2 min» en la barra superior
static lv_obj_t* s_body     = nullptr;   // contenedor con desplazamiento vertical
static lv_obj_t* s_empty    = nullptr;   // «Sin datos del inversor»
static lv_obj_t* s_foot_lbl = nullptr;
static lv_obj_t* s_btn_a    = nullptr;   // Descartar / Deshacer
static lv_obj_t* s_btn_b    = nullptr;   // Revisar

struct RowUi { lv_obj_t* box; lv_obj_t* lbl; lv_obj_t* hint; lv_obj_t* ctl; lv_obj_t* val; lv_obj_t* minus; lv_obj_t* plus; };
static RowUi s_row[sizeof(ROWS) / sizeof(ROWS[0])] = {};

static bool      s_active   = false;
static bool      s_writable = false;
static int       s_cur_tab  = TAB_MODE;
static InvConfig s_base     = InvConfig();   // última lectura publicada (g_inv_cfg)
static uint32_t  s_base_ms  = 0;
static InvConfig s_draft    = InvConfig();   // valores editados (solo cuentan los campos de s_touched)
static uint32_t  s_touched  = 0;
static uint32_t  s_last_paint = 0;

// Deshacer: los valores de antes de la última aplicación y los campos que tocó
static bool      s_undo_ok     = false;
static InvConfig s_undo_cfg    = InvConfig();
static uint32_t  s_undo_fields = 0;

// Capa de revisión / progreso / resultado
enum OvState : uint8_t { OV_NONE, OV_REVIEW, OV_APPLYING, OV_RESULT };
static lv_obj_t* s_ov       = nullptr;
static lv_obj_t* s_ov_title = nullptr;
static lv_obj_t* s_ov_warn  = nullptr;
static lv_obj_t* s_ov_body  = nullptr;
static lv_obj_t* s_ov_spin  = nullptr;
static lv_obj_t* s_ov_btn[3] = {};
static OvState   s_ov_state = OV_NONE;
static bool      s_ov_is_undo = false;   // la revisión abierta es un «Deshacer»

static bool      s_waiting   = false;    // escritura pedida, sin resultado aún
static uint32_t  s_wait_seq  = 0;
static uint32_t  s_wait_ms   = 0;
static uint32_t  s_last_apply_ms = 0;
static InvConfig s_sent_cfg  = InvConfig();
static InvConfig s_sent_base = InvConfig();   // la lectura sobre la que se revisó (para contar cambios)
static uint32_t  s_sent_fields = 0;
static InvWriteResult s_result;

// Perfiles (pestaña «Perfiles»)
static InvProfile s_prof[INV_PROF_MAX];
static uint8_t    s_prof_state[INV_PROF_MAX] = {};
static int8_t     s_prof_active  = -1;   // último aplicado y verificado (NVS)
static int        s_prof_pending = -1;   // el que se está revisando o aplicando
static void build_profiles();
static void paint_profiles();
static void build_prof_menu();
static void build_name_dlg();
static void build_pin_pad();
static char      s_pin[5]   = "";          // PIN de 4 cifras; "" si no hay
static PinLock   s_pin_lock = PinLock();
static void pin_gate(void (*then)(int), int arg);
static void prof_menu_open(int i);
static void name_dlg_open(int i);

// Lo que se aplicaría ahora: la lectura con los campos editados encima
static InvConfig target_cfg() { return inv_config_merge(s_base, s_draft, s_touched); }
static uint32_t  changes()    { return s_base.valid ? inv_config_diff(s_base, target_cfg()) & s_touched : 0; }

static int count_bits(uint32_t v) { int n = 0; while (v) { n += v & 1; v >>= 1; } return n; }

// Cambios para contarlos a la persona: el horario cuenta por interruptor, días y tramos
static int count_changes(const InvConfig& from, const InvConfig& to, uint32_t ch) {
    return count_bits(ch & ~INV_F_TOU) + ((ch & INV_F_TOU) ? inv_tou_changes(from, to) : 0);
}

// Motivo de una validación fallida, en una frase. `field` recibe la fila a señalar.
static void check_text(const InvCfgCheck& k, char* out, size_t n, uint32_t* field) {
    uint32_t f = inv_reg_field(k.reg);
    switch (k.err) {
        case INV_CFG_ERR_RANGE: {
            const RowDef* r = row_of(f);
            const int sl = inv_reg_slot(k.reg);
            if (k.reg == 293 && r) snprintf(out, n, "%s: al menos %d W con el límite activado", r->label, TUNE_INV_MIN_PEAK_W);
            else if (r && r->kind == RK_STEP) snprintf(out, n, "%s: entre %d y %d %s", r->label, r->min, r->max, r->unit);
            else if (sl >= 0) snprintf(out, n, "Tramo %d: valor fuera de rango", sl + 1);
            else snprintf(out, n, "Valor fuera de rango (registro %u)", (unsigned)k.reg);
            break;
        }
        case INV_CFG_ERR_SOC_ORDER:
            snprintf(out, n, "Debe ser apagado < batería baja < reinicio"); f = INV_F_SOC_LOW; break;
        case INV_CFG_ERR_GRID_A:
            snprintf(out, n, "La corriente desde la red supera la carga máxima"); f = INV_F_GRID_A; break;
        case INV_CFG_ERR_SLOT_SOC:
            snprintf(out, n, "Tramo %d: objetivo por debajo del apagado", inv_reg_slot(k.reg) + 1);
            f = INV_F_SOC_SHUT | INV_F_TOU; break;
        case INV_CFG_ERR_SLOT_ORDER:
        case INV_CFG_ERR_SLOT_TIME:
            snprintf(out, n, "Tramo %d: las horas deben ir en orden", inv_reg_slot(k.reg) + 1); f = INV_F_TOU; break;
        case INV_CFG_ERR_NOT_VALID:
            snprintf(out, n, "Sin datos del inversor"); f = 0; break;
        default:
            snprintf(out, n, "Valor no válido"); f = 0; break;
    }
    if (field) *field = f;
}

// ── Widgets auxiliares ────────────────────────────────────────────────────
static lv_obj_t* mk_label(lv_obj_t* p, const lv_font_t* f, lv_color_t col, const char* txt = "") {
    lv_obj_t* l = lv_label_create(p);
    lv_obj_set_style_text_font(l, f, 0);
    lv_obj_set_style_text_color(l, col, 0);
    lv_label_set_text(l, txt);
    return l;
}

// El tema aclara en gris lo desactivado; aquí se marca con colores propios (en solo consulta, los valores
// deben seguir leyéndose bien)
static void no_grey(lv_obj_t* o) {
    lv_obj_set_style_recolor_opa(o, LV_OPA_TRANSP, LV_STATE_DISABLED);
    lv_obj_set_style_recolor_opa(o, LV_OPA_TRANSP, LV_PART_INDICATOR | LV_STATE_DISABLED);
    lv_obj_set_style_recolor_opa(o, LV_OPA_TRANSP, LV_PART_KNOB | LV_STATE_DISABLED);
}

static lv_obj_t* mk_btn(lv_obj_t* p, int w, int h, const char* txt, lv_color_t bg) {
    lv_obj_t* b = lv_button_create(p);
    lv_obj_set_size(b, w, h);
    lv_obj_set_style_bg_color(b, bg, 0);
    lv_obj_set_style_bg_color(b, C_DISABLED, LV_STATE_DISABLED);
    no_grey(b);
    lv_obj_set_style_radius(b, SS(5), 0);
    lv_obj_set_style_shadow_width(b, 0, 0);
    lv_obj_set_style_border_width(b, 0, 0);
    lv_obj_set_style_pad_all(b, 0, 0);
    lv_obj_set_style_text_color(b, C_WHITE, 0);                      // el texto lo hereda del botón
    lv_obj_set_style_text_color(b, lv_color_hex(0x5A6577), LV_STATE_DISABLED);
    lv_obj_t* l = lv_label_create(b);
    lv_obj_set_style_text_font(l, &FONT_NORMAL, 0);
    lv_label_set_text(l, txt);
    lv_obj_center(l);
    return b;
}

static void btn_text(lv_obj_t* b, const char* txt) { lv_label_set_text(lv_obj_get_child(b, 0), txt); }

static void show(lv_obj_t* o, bool v) {
    if (v) lv_obj_remove_flag(o, LV_OBJ_FLAG_HIDDEN); else lv_obj_add_flag(o, LV_OBJ_FLAG_HIDDEN);
}

static void enable(lv_obj_t* o, bool v) {
    if (v) lv_obj_remove_state(o, LV_STATE_DISABLED); else lv_obj_add_state(o, LV_STATE_DISABLED);
}

static void paint();
static void ov_review(bool undo);

// ── Edición ───────────────────────────────────────────────────────────────
static void edit(int i, int v) {
    const RowDef& r = ROWS[i];
    if (v < r.min) v = r.min;
    if (v > r.max) v = r.max;
    if (!(s_touched & r.field)) s_draft = inv_config_merge(s_draft, s_base, ~s_touched);   // parte de lo leído
    set_val(s_draft, r.field, v);
    if (v == get_val(s_base, r.field)) s_touched &= ~r.field; else s_touched |= r.field;
    paint();
}

static int shown_val(int i) {
    const uint32_t f = ROWS[i].field;
    return get_val((s_touched & f) ? s_draft : s_base, f);
}

// Selector con roller (más abajo): `unit` nulo = minutos del día en HH:MM
typedef void (*PickFn)(int v, int ctx);
static void picker_open(const char* title, int lo, int hi, int step, int cur, const char* unit, PickFn fn, int ctx);

// El número entre − y + se puede tocar para elegir el valor en una lista; con borde cuando se puede
static void val_field(lv_obj_t* l, int x, int y) {
    lv_obj_set_size(l, CT_VAL_W - SX(6), CT_BTN_H);
    lv_obj_set_pos(l, x + SX(3), y);
    lv_obj_set_style_text_align(l, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_set_style_pad_top(l, (CT_BTN_H - FONT_NORMAL_SIZE) / 2 - 1, 0);
    lv_obj_set_style_radius(l, SS(5), 0);
    lv_obj_set_style_border_color(l, C_BORDER, 0);
    lv_obj_set_style_bg_color(l, C_PRESS, LV_STATE_PRESSED);
    lv_obj_set_style_bg_opa(l, LV_OPA_COVER, LV_STATE_PRESSED);
    lv_obj_set_ext_click_area(l, SY(4));
}

static void val_field_enable(lv_obj_t* l, bool on) {
    lv_obj_set_style_border_width(l, on ? 1 : 0, 0);
    if (on) lv_obj_add_flag(l, LV_OBJ_FLAG_CLICKABLE); else lv_obj_remove_flag(l, LV_OBJ_FLAG_CLICKABLE);
}

static void val_cb(lv_event_t* e) {
    const int i = (int)(intptr_t)lv_event_get_user_data(e);
    if (!s_writable || !s_base.valid || s_ov_state != OV_NONE) return;
    const RowDef& r = ROWS[i];
    picker_open(r.label, r.min, r.max, r.step, shown_val(i), r.unit, [](int v, int c) { edit(c, v); }, i);
}

static void step_cb(lv_event_t* e) {
    const int i   = (int)(intptr_t)lv_event_get_user_data(e);
    const int dir = lv_event_get_target_obj(e) == s_row[i].plus ? 1 : -1;
    const int cur = shown_val(i), st = ROWS[i].step;
    // Con paso de 5 A o 100 W, un valor leído fuera de la rejilla (p. ej. 42 A) pasa al múltiplo siguiente
    const int v = (cur % st) ? (dir > 0 ? (cur / st + 1) * st : (cur / st) * st) : cur + dir * st;
    edit(i, v);
}

static void list_cb(lv_event_t* e) {
    const int i = (int)(intptr_t)lv_event_get_user_data(e);
    edit(i, (int)lv_dropdown_get_selected(lv_event_get_target_obj(e)));
}

static void switch_cb(lv_event_t* e) {
    const int i = (int)(intptr_t)lv_event_get_user_data(e);
    edit(i, lv_obj_has_state(lv_event_get_target_obj(e), LV_STATE_CHECKED) ? 1 : 0);
}

// ── Construcción ──────────────────────────────────────────────────────────
static void build_row(int i, int y) {
    const RowDef& r = ROWS[i];
    RowUi& u = s_row[i];
    const int W = SCREEN_WIDTH - 2 * CT_PAD;

    u.box = lv_obj_create(s_body);
    lv_obj_remove_style_all(u.box);
    lv_obj_set_pos(u.box, CT_PAD, y);
    lv_obj_set_size(u.box, W, CT_ROW_H - SY(4));
    lv_obj_set_style_bg_color(u.box, CT_ROW_BG, 0);
    lv_obj_set_style_bg_opa(u.box, LV_OPA_COVER, 0);
    lv_obj_set_style_radius(u.box, SS(6), 0);
    lv_obj_set_style_border_color(u.box, C_ERR, 0);
    lv_obj_remove_flag(u.box, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_remove_flag(u.box, LV_OBJ_FLAG_CLICKABLE);

    const int H = CT_ROW_H - SY(4);
    u.lbl  = mk_label(u.box, &FONT_NORMAL, C_WHITE, r.label);
    lv_obj_set_pos(u.lbl, SX(8), SY(4));
    u.hint = mk_label(u.box, &FONT_SMALL, C_MUTED, "");
    lv_obj_set_pos(u.hint, SX(8), SY(5) + FONT_NORMAL_SIZE);
    lv_label_set_long_mode(u.hint, LV_LABEL_LONG_CLIP);

    void* ud = (void*)(intptr_t)i;
    int ctl_w = 0;
    if (r.kind == RK_STEP) {
        ctl_w = CT_BTN_W * 2 + CT_VAL_W;
        const int x0 = W - SX(6) - ctl_w, by = (H - CT_BTN_H) / 2;
        u.minus = mk_btn(u.box, CT_BTN_W, CT_BTN_H, LV_SYMBOL_MINUS, C_GBTN);
        lv_obj_set_pos(u.minus, x0, by);
        u.val = mk_label(u.box, &FONT_NORMAL, C_WHITE, "--");
        val_field(u.val, x0 + CT_BTN_W, by);
        lv_obj_add_event_cb(u.val, val_cb, LV_EVENT_CLICKED, ud);
        u.plus = mk_btn(u.box, CT_BTN_W, CT_BTN_H, LV_SYMBOL_PLUS, C_GBTN);
        lv_obj_set_pos(u.plus, x0 + CT_BTN_W + CT_VAL_W, by);
        for (lv_obj_t* b : { u.minus, u.plus }) {
            lv_obj_add_event_cb(b, step_cb, LV_EVENT_SHORT_CLICKED, ud);
            lv_obj_add_event_cb(b, step_cb, LV_EVENT_LONG_PRESSED_REPEAT, ud);
        }
        u.ctl = u.plus;
    } else if (r.kind == RK_LIST) {
        ctl_w = CT_DD_W;
        u.ctl = lv_dropdown_create(u.box);
        lv_dropdown_set_options(u.ctl, r.opts);
        lv_obj_set_size(u.ctl, CT_DD_W, CT_BTN_H);
        lv_obj_set_pos(u.ctl, W - SX(6) - CT_DD_W, (H - CT_BTN_H) / 2);
        lv_obj_set_style_text_font(u.ctl, &FONT_SMALL, 0);
        lv_obj_set_style_pad_ver(u.ctl, (CT_BTN_H - FONT_SMALL_SIZE) / 2 - 1, 0);
        lv_obj_set_style_bg_color(u.ctl, C_GBTN, 0);
        lv_obj_set_style_text_color(u.ctl, C_WHITE, 0);
        lv_obj_set_style_border_color(u.ctl, C_BORDER, 0);
        lv_obj_t* list = lv_dropdown_get_list(u.ctl);
        lv_obj_set_style_text_font(list, &FONT_SMALL, 0);
        lv_obj_set_style_bg_color(list, C_LIST, 0);
        lv_obj_set_style_text_color(list, C_WHITE, 0);
        lv_obj_add_event_cb(u.ctl, list_cb, LV_EVENT_VALUE_CHANGED, ud);
        no_grey(u.ctl);
    } else {
        const int sw_w = SX(52), sw_h = SY(26);
        ctl_w = sw_w;
        u.ctl = lv_switch_create(u.box);
        lv_obj_set_size(u.ctl, sw_w, sw_h);
        lv_obj_set_pos(u.ctl, W - SX(10) - sw_w, (H - sw_h) / 2);
        lv_obj_set_style_bg_color(u.ctl, C_GBTN, 0);
        lv_obj_set_style_bg_color(u.ctl, C_ACCENT, LV_PART_INDICATOR | LV_STATE_CHECKED);
        lv_obj_add_event_cb(u.ctl, switch_cb, LV_EVENT_VALUE_CHANGED, ud);
        no_grey(u.ctl);
    }
    lv_obj_set_width(u.hint, W - SX(20) - ctl_w);
}


// ═════════════════════════════════════════════════════════════════════════
// Pestaña «Horario»: interruptor, días, línea de 24 h y los seis tramos
// ═════════════════════════════════════════════════════════════════════════
struct SlotUi { lv_obj_t* box; lv_obj_t* lbl; lv_obj_t* hint; lv_obj_t* btn; };
static lv_obj_t* s_tou        = nullptr;   // contenedor de la pestaña (dentro de s_body)
static RowUi     s_tou_row    = {};        // fila del interruptor general
static lv_obj_t* s_days_box   = nullptr;
static lv_obj_t* s_days_lbl   = nullptr;
static lv_obj_t* s_day_btn[7] = {};
static lv_obj_t* s_tbar       = nullptr;
static lv_obj_t* s_tseg[INV_TOU_SLOTS + 1] = {};   // el tramo que cruza la medianoche va en dos piezas
static lv_obj_t* s_thour[INV_TOU_SLOTS]    = {};
static SlotUi    s_slot[INV_TOU_SLOTS]     = {};
#define CT_TBAR_H  SY(40)

// Horario que se ve: el del borrador si se ha tocado, si no el leído
static const InvConfig& tou_cfg() { return (s_touched & INV_F_TOU) ? s_draft : s_base; }

static void tou_begin() { s_draft = inv_config_merge(s_draft, s_base, ~s_touched); }
static void tou_end() {
    if (inv_config_diff(s_base, s_draft) & INV_F_TOU) s_touched |= INV_F_TOU; else s_touched &= ~INV_F_TOU;
    paint();
}

static void fmt_hhmm(int m, char* out, size_t n) { snprintf(out, n, "%02d:%02d", (m / 60) % 24, m % 60); }

static void slot_ov_open(int i);

static lv_obj_t* mk_box(lv_obj_t* p, int x, int y, int w, int h, lv_color_t bg) {
    lv_obj_t* o = lv_obj_create(p);
    lv_obj_remove_style_all(o);
    lv_obj_set_pos(o, x, y);
    lv_obj_set_size(o, w, h);
    lv_obj_set_style_bg_color(o, bg, 0);
    lv_obj_set_style_bg_opa(o, LV_OPA_COVER, 0);
    lv_obj_set_style_radius(o, SS(6), 0);
    lv_obj_set_style_border_color(o, C_ERR, 0);
    lv_obj_remove_flag(o, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_remove_flag(o, LV_OBJ_FLAG_CLICKABLE);
    return o;
}

static void build_tou() {
    const int W = SCREEN_WIDTH - 2 * CT_PAD, H = CT_ROW_H - SY(4);
    s_tou = lv_obj_create(s_body);
    lv_obj_remove_style_all(s_tou);
    lv_obj_set_pos(s_tou, CT_PAD, SY(4));
    lv_obj_remove_flag(s_tou, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_remove_flag(s_tou, LV_OBJ_FLAG_CLICKABLE);
    int y = 0;

    // Interruptor general (registro 248, bit 0)
    RowUi& u = s_tou_row;
    u.box = mk_box(s_tou, 0, y, W, H, CT_ROW_BG);
    u.lbl = mk_label(u.box, &FONT_NORMAL, C_WHITE, "Programación horaria");
    lv_obj_set_pos(u.lbl, SX(8), SY(4));
    u.hint = mk_label(u.box, &FONT_SMALL, C_MUTED, "Aplica los tramos en los días marcados");
    lv_obj_set_pos(u.hint, SX(8), SY(5) + FONT_NORMAL_SIZE);
    const int sw_w = SX(52), sw_h = SY(26);
    u.ctl = lv_switch_create(u.box);
    lv_obj_set_size(u.ctl, sw_w, sw_h);
    lv_obj_set_pos(u.ctl, W - SX(10) - sw_w, (H - sw_h) / 2);
    lv_obj_set_style_bg_color(u.ctl, C_GBTN, 0);
    lv_obj_set_style_bg_color(u.ctl, C_ACCENT, LV_PART_INDICATOR | LV_STATE_CHECKED);
    no_grey(u.ctl);
    lv_obj_add_event_cb(u.ctl, [](lv_event_t* e) {
        tou_begin();
        s_draft.tou_enabled = lv_obj_has_state(lv_event_get_target_obj(e), LV_STATE_CHECKED);
        tou_end();
    }, LV_EVENT_VALUE_CHANGED, nullptr);
    y += CT_ROW_H;

    // Días (bit 0 = lunes)
    s_days_box = mk_box(s_tou, 0, y, W, H, CT_ROW_BG);
    s_days_lbl = mk_label(s_days_box, &FONT_NORMAL, C_WHITE, "Días");
    lv_obj_set_pos(s_days_lbl, SX(8), (H - FONT_NORMAL_SIZE) / 2 - SY(1));
    static const char* const DAY[7] = { "L", "M", "X", "J", "V", "S", "D" };
    const int D = LV_MIN(H - SY(8), SX(36)), gap = SX(6);
    for (int i = 0; i < 7; i++) {
        lv_obj_t* b = mk_btn(s_days_box, D, D, DAY[i], C_GBTN);
        lv_obj_set_style_radius(b, LV_RADIUS_CIRCLE, 0);
        lv_obj_set_pos(b, W - SX(8) - (7 - i) * D - (6 - i) * gap, (H - D) / 2);
        lv_obj_add_event_cb(b, [](lv_event_t* e) {
            tou_begin();
            s_draft.days ^= (uint8_t)(1u << (int)(intptr_t)lv_event_get_user_data(e));
            tou_end();
        }, LV_EVENT_CLICKED, (void*)(intptr_t)i);
        s_day_btn[i] = b;
    }
    y += CT_ROW_H;

    // Línea temporal: cada columna es un tramo y su altura, el objetivo; verde = carga desde la red
    s_tbar = mk_box(s_tou, 0, y, W, CT_TBAR_H, lv_color_hex(0x21262D));
    for (int k = 0; k <= INV_TOU_SLOTS; k++) {
        s_tseg[k] = mk_box(s_tbar, 0, 0, 1, 1, C_RUN);
        lv_obj_set_style_radius(s_tseg[k], 0, 0);
    }
    y += CT_TBAR_H + SY(2);
    for (int i = 0; i < INV_TOU_SLOTS; i++) {
        s_thour[i] = mk_label(s_tou, &FONT_SMALL, C_MUTED, "");
        lv_obj_set_y(s_thour[i], y);
    }
    y += FONT_SMALL_SIZE + SY(8);

    // Tramos
    for (int i = 0; i < INV_TOU_SLOTS; i++) {
        SlotUi& t = s_slot[i];
        t.box = mk_box(s_tou, 0, y, W, H, CT_ROW_BG);
        lv_obj_add_flag(t.box, LV_OBJ_FLAG_CLICKABLE);
        lv_obj_add_event_cb(t.box, [](lv_event_t* e) { slot_ov_open((int)(intptr_t)lv_event_get_user_data(e)); },
                            LV_EVENT_CLICKED, (void*)(intptr_t)i);
        t.lbl = mk_label(t.box, &FONT_NORMAL, C_WHITE, "");
        lv_obj_set_pos(t.lbl, SX(8), SY(4));
        t.hint = mk_label(t.box, &FONT_SMALL, C_MUTED, "");
        lv_obj_set_pos(t.hint, SX(8), SY(5) + FONT_NORMAL_SIZE);
        lv_obj_set_width(t.hint, W - SX(24) - CT_BTN_W);
        lv_label_set_long_mode(t.hint, LV_LABEL_LONG_CLIP);
        t.btn = mk_btn(t.box, CT_BTN_W, CT_BTN_H, LV_SYMBOL_EDIT, C_GBTN);
        lv_obj_set_pos(t.btn, W - SX(6) - CT_BTN_W, (H - CT_BTN_H) / 2);
        lv_obj_add_event_cb(t.btn, [](lv_event_t* e) { slot_ov_open((int)(intptr_t)lv_event_get_user_data(e)); },
                            LV_EVENT_CLICKED, (void*)(intptr_t)i);
        y += CT_ROW_H;
    }
    lv_obj_set_size(s_tou, W, y);
}

static void tou_piece(int k, const InvTouSlot& sl, int from, int to, bool grid, bool on) {
    const int W = lv_obj_get_width(s_tbar);
    const int x0 = from * W / 1440, x1 = to * W / 1440;
    const int h = LV_MAX(CT_TBAR_H * sl.soc / 100, SS(2));
    lv_obj_set_pos(s_tseg[k], x0, CT_TBAR_H - h);
    lv_obj_set_size(s_tseg[k], LV_MAX(x1 - x0 - 1, 1), h);
    lv_obj_set_style_bg_color(s_tseg[k], grid ? lv_color_hex(0x2D7D46) : C_RUN, 0);
    lv_obj_set_style_bg_opa(s_tseg[k], on ? LV_OPA_COVER : LV_OPA_30, 0);
    show(s_tseg[k], true);
}

// `bad_slot`: tramo a marcar en rojo con `why` (-1 ninguno); `bad_days`: días marcados en rojo
static void paint_tou(int bad_slot, bool bad_days, const char* why) {
    const InvConfig& c = tou_cfg();
    const bool ch_on   = c.tou_enabled != s_base.tou_enabled;
    const bool ch_days = c.days != s_base.days;

    lv_obj_set_style_text_color(s_tou_row.lbl, ch_on ? C_ACCENT2 : C_WHITE, 0);
    if (lv_obj_has_state(s_tou_row.ctl, LV_STATE_CHECKED) != c.tou_enabled) {
        if (c.tou_enabled) lv_obj_add_state(s_tou_row.ctl, LV_STATE_CHECKED);
        else               lv_obj_remove_state(s_tou_row.ctl, LV_STATE_CHECKED);
    }
    enable(s_tou_row.ctl, s_writable);

    lv_obj_set_style_text_color(s_days_lbl, bad_days ? C_ERR : ch_days ? C_ACCENT2 : C_WHITE, 0);
    lv_obj_set_style_border_width(s_days_box, bad_days ? 1 : 0, 0);
    for (int i = 0; i < 7; i++) {
        const bool on = (c.days >> i) & 1;
        lv_obj_set_style_bg_color(s_day_btn[i], on ? C_ACCENT : C_GBTN, 0);
        lv_obj_set_style_bg_color(s_day_btn[i], on ? C_ACCENT : C_GBTN, LV_STATE_DISABLED);
        enable(s_day_btn[i], s_writable);
    }

    // Línea temporal y horas
    char b[96];
    int k = 0;
    const int W = lv_obj_get_width(s_tbar);
    for (int i = 0; i < INV_TOU_SLOTS; i++) {
        const InvTouSlot& sl = c.slot[i];
        const int len = inv_tou_len_min(c, i), a = sl.start_min;
        show(s_thour[i], len > 0);
        if (len == 0) continue;
        const bool grid = sl.grid_charge && c.grid_charge;
        const int end = a + len;
        tou_piece(k++, sl, a, LV_MIN(end, 1440), grid, c.tou_enabled);
        if (end > 1440 && k <= INV_TOU_SLOTS) tou_piece(k++, sl, 0, end - 1440, grid, c.tou_enabled);
        if (a % 60) snprintf(b, sizeof(b), "%d:%02d", a / 60, a % 60); else snprintf(b, sizeof(b), "%dh", a / 60);
        lv_label_set_text(s_thour[i], b);
        lv_obj_update_layout(s_thour[i]);
        lv_obj_set_x(s_thour[i], LV_MIN(a * W / 1440, W - lv_obj_get_width(s_thour[i])));
    }
    for (; k <= INV_TOU_SLOTS; k++) show(s_tseg[k], false);

    // Tramos
    for (int i = 0; i < INV_TOU_SLOTS; i++) {
        const InvTouSlot& sl = c.slot[i];
        const InvTouSlot& was = s_base.slot[i];
        const SlotUi& t = s_slot[i];
        const bool used = inv_tou_len_min(c, i) > 0;
        const bool changed = sl.start_min != was.start_min || sl.power_w != was.power_w || sl.soc != was.soc ||
                             sl.grid_charge != was.grid_charge;
        char r[16];
        inv_tou_range(c, i, r, sizeof(r));
        snprintf(b, sizeof(b), "%d   %s", i + 1, used ? r : "Sin usar");
        lv_label_set_text(t.lbl, b);
        const bool bad = i == bad_slot;
        lv_obj_set_style_text_color(t.lbl, bad ? C_ERR : changed ? C_ACCENT2 : used ? C_WHITE : C_MUTED, 0);
        lv_obj_set_style_border_width(t.box, bad ? 1 : 0, 0);
        if (bad) snprintf(b, sizeof(b), "%s", why);
        else     snprintf(b, sizeof(b), "Objetivo %u %%, %u W%s", (unsigned)sl.soc, (unsigned)sl.power_w,
                          sl.grid_charge ? ", carga con la red" : "");
        lv_label_set_text(t.hint, b);
        lv_obj_set_style_text_color(t.hint, bad ? C_ERR : changed ? C_ACCENT2 : C_MUTED, 0);
        enable(t.btn, s_writable);
        if (s_writable) lv_obj_add_flag(t.box, LV_OBJ_FLAG_CLICKABLE); else lv_obj_remove_flag(t.box, LV_OBJ_FLAG_CLICKABLE);
    }
}

// ── Editor de un tramo (capa propia sobre lv_layer_top) ───────────────────
enum { SL_START = 0, SL_POWER, SL_SOC, SL_N };
static lv_obj_t*  s_sl_ov    = nullptr;
static lv_obj_t*  s_sl_title = nullptr;
static lv_obj_t*  s_sl_sub   = nullptr;
static lv_obj_t*  s_sl_val[SL_N]   = {};
static lv_obj_t*  s_sl_minus[SL_N] = {};
static lv_obj_t*  s_sl_plus[SL_N]  = {};
static lv_obj_t*  s_sl_grid  = nullptr;
static int        s_sl_i     = 0;
static InvTouSlot s_sl       = {};
static int        s_sl_lo = 0, s_sl_hi = 1435;

static void slot_ov_paint() {
    char b[48];
    const InvConfig& c = tou_cfg();
    InvConfig tmp = c; tmp.slot[s_sl_i] = s_sl;
    const int end = inv_tou_end_min(tmp, s_sl_i);
    char e[8]; fmt_hhmm(end, e, sizeof(e));
    snprintf(b, sizeof(b), "Acaba a las %s, cuando empieza el siguiente", e);
    lv_label_set_text(s_sl_sub, b);
    fmt_hhmm(s_sl.start_min, b, sizeof(b));                  lv_label_set_text(s_sl_val[SL_START], b);
    snprintf(b, sizeof(b), "%u W", (unsigned)s_sl.power_w);  lv_label_set_text(s_sl_val[SL_POWER], b);
    snprintf(b, sizeof(b), "%u %%", (unsigned)s_sl.soc);     lv_label_set_text(s_sl_val[SL_SOC], b);
    enable(s_sl_minus[SL_START], s_sl.start_min > s_sl_lo);
    enable(s_sl_plus[SL_START],  s_sl.start_min < s_sl_hi);
    enable(s_sl_minus[SL_POWER], s_sl.power_w > 0);
    enable(s_sl_plus[SL_POWER],  s_sl.power_w < TUNE_INV_MAX_W);
    enable(s_sl_minus[SL_SOC],   s_sl.soc > c.soc_shutdown);
    enable(s_sl_plus[SL_SOC],    s_sl.soc < 100);
    if (lv_obj_has_state(s_sl_grid, LV_STATE_CHECKED) != s_sl.grid_charge) {
        if (s_sl.grid_charge) lv_obj_add_state(s_sl_grid, LV_STATE_CHECKED);
        else                  lv_obj_remove_state(s_sl_grid, LV_STATE_CHECKED);
    }
}

static void slot_step_cb(lv_event_t* e) {
    const int f = (int)(intptr_t)lv_event_get_user_data(e);
    const int dir = lv_event_get_target_obj(e) == s_sl_plus[f] ? 1 : -1;
    const InvConfig& c = tou_cfg();
    // Fuera de la rejilla (p. ej. 42 %), al múltiplo siguiente en la dirección pulsada
    auto stepv = [dir](int cur, int st) { return (cur % st) ? (dir > 0 ? (cur / st + 1) * st : (cur / st) * st) : cur + dir * st; };
    if (f == SL_START) s_sl.start_min = (uint16_t)LV_CLAMP(s_sl_lo, stepv(s_sl.start_min, 5), s_sl_hi);
    if (f == SL_POWER) s_sl.power_w   = (uint16_t)LV_CLAMP(0, stepv(s_sl.power_w, 100), TUNE_INV_MAX_W);
    if (f == SL_SOC)   s_sl.soc       = (uint8_t)LV_CLAMP((int)c.soc_shutdown, stepv(s_sl.soc, 1), 100);
    slot_ov_paint();
}

static void slot_val_cb(lv_event_t* e) {
    const int f = (int)(intptr_t)lv_event_get_user_data(e);
    static const char* const TTL[SL_N] = { "Empieza", "Potencia", "Objetivo de batería" };
    auto set = [](int v, int fld) {
        if (fld == SL_START) s_sl.start_min = (uint16_t)v;
        if (fld == SL_POWER) s_sl.power_w   = (uint16_t)v;
        if (fld == SL_SOC)   s_sl.soc       = (uint8_t)v;
        slot_ov_paint();
    };
    if (f == SL_START) picker_open(TTL[f], s_sl_lo, s_sl_hi, 5, s_sl.start_min, nullptr, set, f);
    if (f == SL_POWER) picker_open(TTL[f], 0, TUNE_INV_MAX_W, 100, s_sl.power_w, "W", set, f);
    if (f == SL_SOC)   picker_open(TTL[f], tou_cfg().soc_shutdown, 100, 1, s_sl.soc, "%", set, f);
}

static void slot_ov_open(int i) {
    if (!s_writable || !s_base.valid || s_ov_state != OV_NONE) return;
    const InvConfig& c = tou_cfg();
    s_sl_i = i;
    s_sl = c.slot[i];
    inv_tou_start_bounds(c, i, s_sl_lo, s_sl_hi);
    char b[24]; snprintf(b, sizeof(b), "Tramo %d", i + 1);
    lv_label_set_text(s_sl_title, b);
    slot_ov_paint();
    show(s_sl_ov, true);
    lv_obj_move_foreground(s_sl_ov);
}

static void build_slot_overlay() {
    s_sl_ov = lv_obj_create(lv_layer_top());
    lv_obj_remove_style_all(s_sl_ov);
    lv_obj_set_size(s_sl_ov, SCREEN_WIDTH, SCREEN_HEIGHT);
    lv_obj_set_style_bg_color(s_sl_ov, C_OVERLAY, 0);
    lv_obj_set_style_bg_opa(s_sl_ov, LV_OPA_60, 0);
    lv_obj_add_flag(s_sl_ov, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_remove_flag(s_sl_ov, LV_OBJ_FLAG_SCROLLABLE);

    const int PW = SX(400), PAD = SX(12), IW = PW - 2 * PAD;
    const int RH = CT_BTN_H + SY(8);
    lv_obj_t* p = lv_obj_create(s_sl_ov);
    lv_obj_set_size(p, PW, LV_SIZE_CONTENT);
    lv_obj_center(p);
    lv_obj_set_style_bg_color(p, C_CARD, 0);
    lv_obj_set_style_border_color(p, C_BORDER, 0);
    lv_obj_set_style_border_width(p, 1, 0);
    lv_obj_set_style_radius(p, UI_RADIUS, 0);
    lv_obj_set_style_pad_all(p, PAD, 0);
    lv_obj_remove_flag(p, LV_OBJ_FLAG_SCROLLABLE);

    int y = 0;
    s_sl_title = mk_label(p, &FONT_NORMAL, C_WHITE, "");
    lv_obj_set_pos(s_sl_title, 0, y);
    y += FONT_NORMAL_SIZE + SY(4);
    s_sl_sub = mk_label(p, &FONT_SMALL, C_MUTED, "");
    lv_obj_set_pos(s_sl_sub, 0, y);
    y += FONT_SMALL_SIZE + SY(8);

    static const char* const LBL[SL_N] = { "Empieza", "Potencia", "Objetivo de batería" };
    for (int f = 0; f < SL_N; f++) {
        lv_obj_t* l = mk_label(p, &FONT_NORMAL, C_WHITE, LBL[f]);
        lv_obj_set_pos(l, 0, y + (CT_BTN_H - FONT_NORMAL_SIZE) / 2 - SY(1));
        const int x0 = IW - CT_BTN_W * 2 - CT_VAL_W;
        s_sl_minus[f] = mk_btn(p, CT_BTN_W, CT_BTN_H, LV_SYMBOL_MINUS, C_GBTN);
        lv_obj_set_pos(s_sl_minus[f], x0, y);
        s_sl_val[f] = mk_label(p, &FONT_NORMAL, C_WHITE, "");
        val_field(s_sl_val[f], x0 + CT_BTN_W, y);
        val_field_enable(s_sl_val[f], true);
        lv_obj_add_event_cb(s_sl_val[f], slot_val_cb, LV_EVENT_CLICKED, (void*)(intptr_t)f);
        s_sl_plus[f] = mk_btn(p, CT_BTN_W, CT_BTN_H, LV_SYMBOL_PLUS, C_GBTN);
        lv_obj_set_pos(s_sl_plus[f], x0 + CT_BTN_W + CT_VAL_W, y);
        for (lv_obj_t* b : { s_sl_minus[f], s_sl_plus[f] }) {
            lv_obj_add_event_cb(b, slot_step_cb, LV_EVENT_SHORT_CLICKED, (void*)(intptr_t)f);
            lv_obj_add_event_cb(b, slot_step_cb, LV_EVENT_LONG_PRESSED_REPEAT, (void*)(intptr_t)f);
        }
        y += RH;
    }
    lv_obj_t* gl = mk_label(p, &FONT_NORMAL, C_WHITE, "Cargar desde la red");
    lv_obj_set_pos(gl, 0, y + (CT_BTN_H - FONT_NORMAL_SIZE) / 2 - SY(1));
    const int sw_w = SX(52), sw_h = SY(26);
    s_sl_grid = lv_switch_create(p);
    lv_obj_set_size(s_sl_grid, sw_w, sw_h);
    lv_obj_set_pos(s_sl_grid, IW - sw_w - SX(4), y + (CT_BTN_H - sw_h) / 2);
    lv_obj_set_style_bg_color(s_sl_grid, C_GBTN, 0);
    lv_obj_set_style_bg_color(s_sl_grid, C_ACCENT, LV_PART_INDICATOR | LV_STATE_CHECKED);
    lv_obj_add_event_cb(s_sl_grid, [](lv_event_t* e) {
        s_sl.grid_charge = lv_obj_has_state(lv_event_get_target_obj(e), LV_STATE_CHECKED);
    }, LV_EVENT_VALUE_CHANGED, nullptr);
    y += RH + SY(6);

    const int bw = SX(118), bh = FONT_NORMAL_SIZE + SY(14);
    lv_obj_t* ok = mk_btn(p, bw, bh, "Aceptar", C_BTN);
    lv_obj_set_pos(ok, IW - bw, y);
    lv_obj_add_event_cb(ok, [](lv_event_t*) {
        show(s_sl_ov, false);
        tou_begin();
        s_draft.slot[s_sl_i] = s_sl;
        tou_end();
    }, LV_EVENT_CLICKED, nullptr);
    lv_obj_t* cancel = mk_btn(p, bw, bh, "Cancelar", C_GBTN);
    lv_obj_set_pos(cancel, IW - 2 * bw - SX(8), y);
    lv_obj_add_event_cb(cancel, [](lv_event_t*) { show(s_sl_ov, false); }, LV_EVENT_CLICKED, nullptr);
    show(s_sl_ov, false);
}

// ── Selector con roller ───────────────────────────────────────────────────
// Lista de lo..hi de `step` en `step`; si el valor actual cae fuera de la rejilla (42 A con paso 5) entra
// también en su sitio, para que Aceptar sin mover el roller no lo cambie.
static const int PK_MAX = 300;                 // 00:00..23:55 de 5 en 5 son 288
static lv_obj_t* s_pk_ov     = nullptr;
static lv_obj_t* s_pk_title  = nullptr;
static lv_obj_t* s_pk_roller = nullptr;
static PickFn    s_pk_fn     = nullptr;
static int       s_pk_ctx    = 0;
static uint16_t  s_pk_vals[PK_MAX];
static int       s_pk_n      = 0;

static void picker_open(const char* title, int lo, int hi, int step, int cur, const char* unit, PickFn fn, int ctx) {
    if (!s_pk_ov || step <= 0 || hi < lo) return;
    char* opts = (char*)lv_malloc(PK_MAX * 12);
    if (!opts) return;
    size_t len = 0;
    int sel = -1;
    s_pk_n = 0;
    auto add = [&](int v) {
        if (s_pk_n >= PK_MAX) return;
        if (v == cur) sel = s_pk_n;
        s_pk_vals[s_pk_n++] = (uint16_t)v;
        if (unit) len += snprintf(opts + len, 12, "%s%d %s", len ? "\n" : "", v, unit);
        else      len += snprintf(opts + len, 12, "%s%02d:%02d", len ? "\n" : "", v / 60, v % 60);
    };
    const bool in_range = cur >= lo && cur <= hi;
    for (int v = lo; v <= hi; v += step) {
        if (in_range && sel < 0 && cur < v) add(cur);
        add(v);
    }
    if (in_range && sel < 0) add(cur);
    if (sel < 0) sel = cur > hi ? s_pk_n - 1 : 0;
    lv_roller_set_options(s_pk_roller, opts, LV_ROLLER_MODE_NORMAL);
    lv_free(opts);
    lv_roller_set_selected(s_pk_roller, (uint32_t)sel, LV_ANIM_OFF);
    lv_label_set_text(s_pk_title, title);
    s_pk_fn = fn;
    s_pk_ctx = ctx;
    show(s_pk_ov, true);
    lv_obj_move_foreground(s_pk_ov);
}

static void build_picker() {
    s_pk_ov = lv_obj_create(lv_layer_top());
    lv_obj_remove_style_all(s_pk_ov);
    lv_obj_set_size(s_pk_ov, SCREEN_WIDTH, SCREEN_HEIGHT);
    lv_obj_set_style_bg_color(s_pk_ov, C_OVERLAY, 0);
    lv_obj_set_style_bg_opa(s_pk_ov, LV_OPA_60, 0);
    lv_obj_add_flag(s_pk_ov, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_remove_flag(s_pk_ov, LV_OBJ_FLAG_SCROLLABLE);

    const int PW = SX(280), PAD = SX(12), IW = PW - 2 * PAD;
    lv_obj_t* p = lv_obj_create(s_pk_ov);
    lv_obj_set_size(p, PW, LV_SIZE_CONTENT);
    lv_obj_center(p);
    lv_obj_set_style_bg_color(p, C_CARD, 0);
    lv_obj_set_style_border_color(p, C_BORDER, 0);
    lv_obj_set_style_border_width(p, 1, 0);
    lv_obj_set_style_radius(p, UI_RADIUS, 0);
    lv_obj_set_style_pad_all(p, PAD, 0);
    lv_obj_remove_flag(p, LV_OBJ_FLAG_SCROLLABLE);

    int y = 0;
    s_pk_title = mk_label(p, &FONT_NORMAL, C_WHITE, "");
    lv_obj_set_width(s_pk_title, IW);
    lv_obj_set_style_text_align(s_pk_title, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_set_pos(s_pk_title, 0, y);
    y += FONT_NORMAL_SIZE + SY(8);

    s_pk_roller = lv_roller_create(p);
    lv_obj_set_width(s_pk_roller, IW);
    lv_obj_set_pos(s_pk_roller, 0, y);
    lv_obj_set_style_text_font(s_pk_roller, &FONT_LARGE, 0);
    lv_obj_set_style_text_line_space(s_pk_roller, SY(6), 0);
    lv_obj_set_style_text_align(s_pk_roller, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_set_style_bg_color(s_pk_roller, C_LIST, 0);
    lv_obj_set_style_text_color(s_pk_roller, C_MUTED, 0);
    lv_obj_set_style_border_color(s_pk_roller, C_BORDER, 0);
    lv_obj_set_style_border_width(s_pk_roller, 1, 0);
    lv_obj_set_style_bg_color(s_pk_roller, C_ACCENT, LV_PART_SELECTED);
    lv_obj_set_style_bg_opa(s_pk_roller, LV_OPA_COVER, LV_PART_SELECTED);
    lv_obj_set_style_text_color(s_pk_roller, C_WHITE, LV_PART_SELECTED);
    lv_obj_set_style_text_font(s_pk_roller, &FONT_LARGE, LV_PART_SELECTED);
    lv_roller_set_options(s_pk_roller, "0", LV_ROLLER_MODE_NORMAL);
    lv_roller_set_visible_row_count(s_pk_roller, SCREEN_HEIGHT >= 400 ? 5 : 3);
    lv_obj_update_layout(s_pk_roller);
    y += lv_obj_get_height(s_pk_roller) + SY(10);

    const int bw = (IW - SX(8)) / 2, bh = FONT_NORMAL_SIZE + SY(14);
    lv_obj_t* cancel = mk_btn(p, bw, bh, "Cancelar", C_GBTN);
    lv_obj_set_pos(cancel, 0, y);
    lv_obj_add_event_cb(cancel, [](lv_event_t*) { show(s_pk_ov, false); }, LV_EVENT_CLICKED, nullptr);
    lv_obj_t* ok = mk_btn(p, bw, bh, "Aceptar", C_BTN);
    lv_obj_set_pos(ok, IW - bw, y);
    lv_obj_add_event_cb(ok, [](lv_event_t*) {
        show(s_pk_ov, false);
        const uint32_t k = lv_roller_get_selected(s_pk_roller);
        if (s_pk_fn && (int)k < s_pk_n) s_pk_fn(s_pk_vals[k], s_pk_ctx);
    }, LV_EVENT_CLICKED, nullptr);
    show(s_pk_ov, false);
}

static void select_tab(int t) {
    s_cur_tab = t;
    for (int k = 0; k < TAB_N; k++) {
        lv_obj_set_style_bg_color(s_tab[k], k == t ? C_ACCENT : C_GBTN, 0);
    }
    int y = SY(4);
    for (int i = 0; i < ROW_N; i++) {
        const bool on = ROWS[i].tab == t;
        show(s_row[i].box, on);
        if (on) { lv_obj_set_y(s_row[i].box, y); y += CT_ROW_H; }
    }
    show(s_tou, t == TAB_TOU);
    paint_profiles();
    lv_obj_scroll_to_y(s_body, 0, LV_ANIM_OFF);
    paint();
}

static void build_overlay();

static void foot_a_cb(lv_event_t*) {
    if (s_ov_state != OV_NONE) return;
    if (changes()) { s_touched = 0; paint(); }            // Descartar
    else if (s_undo_ok) { s_prof_pending = -1; ov_review(true); }   // Deshacer
}

static void foot_b_cb(lv_event_t*) {
    if (s_ov_state == OV_NONE && changes()) { s_prof_pending = -1; ov_review(false); }
}

void control_screen_init(lv_obj_t* tile) {
    s_tile = tile;
    s_writable = Storage.loadInvWritable();
    snprintf(s_pin, sizeof(s_pin), "%s", Storage.loadInvPin().c_str());
    if (!pin_format_ok(s_pin)) s_pin[0] = 0;
    lv_obj_set_style_bg_color(tile, C_BG, 0);
    lv_obj_set_style_bg_opa(tile, LV_OPA_COVER, 0);
    lv_obj_remove_flag(tile, LV_OBJ_FLAG_SCROLLABLE);

    // ── Barra superior: [casa] [Modo][Batería]  ...  leído hace N min ──────
    static const char* const TAB_TXT[TAB_N] = { "Perfiles", "Modo", "Batería", "Horario" };
    for (int k = 0; k < TAB_N; k++) {
        s_tab[k] = mk_btn(tile, CT_TAB_W, NAV_BTN_H, TAB_TXT[k], C_GBTN);
        lv_obj_set_pos(s_tab[k], NAV_PREV_X + k * (CT_TAB_W + SX(4)), (NAV_H - NAV_BTN_H) / 2);
        lv_obj_add_event_cb(s_tab[k], [](lv_event_t* e) {
            select_tab((int)(intptr_t)lv_event_get_user_data(e));
        }, LV_EVENT_CLICKED, (void*)(intptr_t)k);
    }
    s_status = mk_label(tile, &FONT_SMALL, C_MUTED, "");
    lv_obj_align(s_status, LV_ALIGN_TOP_RIGHT, -SX(8), (NAV_H - FONT_SMALL_SIZE) / 2);

    // ── Filas ──────────────────────────────────────────────────────────────
    s_body = lv_obj_create(tile);
    lv_obj_remove_style_all(s_body);
    lv_obj_set_pos(s_body, 0, CT_BODY_Y);
    lv_obj_set_size(s_body, SCREEN_WIDTH, CT_BODY_H);
    lv_obj_set_scroll_dir(s_body, LV_DIR_VER);
    lv_obj_set_scrollbar_mode(s_body, LV_SCROLLBAR_MODE_AUTO);
    for (int i = 0; i < ROW_N; i++) build_row(i, 0);
    build_tou();
    build_profiles();
    s_empty = mk_label(s_body, &FONT_NORMAL, C_MUTED, "Sin datos del inversor todavía.\nSe leen al conectar con el datalogger.");
    lv_obj_set_style_text_align(s_empty, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_align(s_empty, LV_ALIGN_CENTER, 0, 0);

    // ── Pie: estado del borrador y botones ─────────────────────────────────
    lv_obj_t* foot = lv_obj_create(tile);
    lv_obj_remove_style_all(foot);
    lv_obj_set_pos(foot, 0, CT_FOOT_Y);
    lv_obj_set_size(foot, SCREEN_WIDTH, CT_FOOT_H);
    lv_obj_set_style_border_side(foot, LV_BORDER_SIDE_TOP, 0);
    lv_obj_set_style_border_color(foot, C_BORDER, 0);
    lv_obj_set_style_border_width(foot, 1, 0);
    lv_obj_remove_flag(foot, LV_OBJ_FLAG_SCROLLABLE);
    const int bw = SX(100), bh = CT_FOOT_H - SY(8);
    s_btn_b = mk_btn(foot, bw, bh, "Revisar", C_BTN);
    lv_obj_set_pos(s_btn_b, SCREEN_WIDTH - CT_PAD - bw, SY(5));
    lv_obj_add_event_cb(s_btn_b, foot_b_cb, LV_EVENT_CLICKED, nullptr);
    s_btn_a = mk_btn(foot, bw, bh, "Descartar", C_GBTN);
    lv_obj_set_pos(s_btn_a, SCREEN_WIDTH - CT_PAD - 2 * bw - SX(8), SY(5));
    lv_obj_add_event_cb(s_btn_a, foot_a_cb, LV_EVENT_CLICKED, nullptr);
    s_foot_lbl = mk_label(foot, &FONT_SMALL, C_MUTED, "");
    lv_obj_set_pos(s_foot_lbl, CT_PAD, SY(5) + (bh - FONT_SMALL_SIZE) / 2);
    lv_obj_set_width(s_foot_lbl, SCREEN_WIDTH - 2 * CT_PAD - 2 * bw - SX(16));
    lv_label_set_long_mode(s_foot_lbl, LV_LABEL_LONG_DOT);
    lv_obj_set_height(s_foot_lbl, FONT_SMALL_SIZE + SY(4));

    build_overlay();
    build_slot_overlay();
    build_picker();
    build_prof_menu();
    build_name_dlg();
    build_pin_pad();
    select_tab(TAB_PROF);
}

// ── Pintado ───────────────────────────────────────────────────────────────
static void paint() {
    if (!s_tile) return;
    const bool have = s_base.valid;
    show(s_empty, !have);
    for (int i = 0; i < ROW_N; i++) if (ROWS[i].tab == s_cur_tab) show(s_row[i].box, have);
    show(s_tou, have && s_cur_tab == TAB_TOU);

    // Validación del borrador: la fila con el problema, en rojo y con el motivo
    const uint32_t ch = changes();
    InvCfgCheck chk = { INV_CFG_OK, 0 };
    char why[80] = "";
    uint32_t bad = 0;
    if (have && ch) {
        chk = inv_config_validate(target_cfg());
        if (chk.err != INV_CFG_OK) check_text(chk, why, sizeof(why), &bad);
    }

    char b[96];
    for (int i = 0; i < ROW_N; i++) {
        const RowDef& r = ROWS[i];
        const RowUi& u = s_row[i];
        const int v = shown_val(i);
        const bool changed = (ch & r.field) != 0;
        const bool is_bad  = (bad & r.field) != 0;
        lv_obj_set_style_text_color(u.lbl, is_bad ? C_ERR : changed ? C_ACCENT2 : C_WHITE, 0);
        lv_obj_set_style_border_width(u.box, is_bad ? 1 : 0, 0);
        if (is_bad) {
            lv_label_set_text(u.hint, why);
            lv_obj_set_style_text_color(u.hint, C_ERR, 0);
        } else {
            if (changed) {   // de dónde se parte, en vez de la explicación
                char was[40]; fmt_val(r, get_val(s_base, r.field), was, sizeof(was));
                snprintf(b, sizeof(b), "Ahora en el inversor: %s", was);
            } else if (r.kind == RK_LIST) {
                nth_line(r.hint, v, b, sizeof(b));
            } else {
                snprintf(b, sizeof(b), "%s", r.hint);
            }
            lv_label_set_text(u.hint, b);
            lv_obj_set_style_text_color(u.hint, changed ? C_ACCENT2 : C_MUTED, 0);
        }

        if (r.kind == RK_STEP) {
            fmt_val(r, v, b, sizeof(b));
            lv_label_set_text(u.val, b);
            lv_obj_set_style_text_color(u.val, changed ? C_ACCENT2 : C_WHITE, 0);
            enable(u.minus, s_writable && v > r.min);
            enable(u.plus,  s_writable && v < r.max);
            val_field_enable(u.val, s_writable);
        } else if (r.kind == RK_LIST) {
            if ((int)lv_dropdown_get_selected(u.ctl) != v) lv_dropdown_set_selected(u.ctl, (uint32_t)v);
            enable(u.ctl, s_writable);
        } else {
            if (lv_obj_has_state(u.ctl, LV_STATE_CHECKED) != (v != 0)) {
                if (v) lv_obj_add_state(u.ctl, LV_STATE_CHECKED); else lv_obj_remove_state(u.ctl, LV_STATE_CHECKED);
            }
            enable(u.ctl, s_writable);
        }
    }

    int bad_slot = -1;
    if (bad & INV_F_TOU) bad_slot = inv_reg_slot(chk.reg);
    paint_tou(bad_slot, (bad & INV_F_TOU) && chk.reg == 248, why);
    paint_profiles();

    // Pie
    const int n = count_changes(s_base, target_cfg(), ch);
    if (!s_writable) {
        lv_label_set_text(s_foot_lbl, "Solo consulta. Permite los cambios en Configuración > Inversor.");
        lv_obj_set_style_text_color(s_foot_lbl, C_MUTED, 0);
    } else if (s_waiting && s_ov_state == OV_NONE) {
        lv_label_set_text(s_foot_lbl, "Esperando al inversor...");
        lv_obj_set_style_text_color(s_foot_lbl, C_WARN, 0);
    } else if (n && chk.err != INV_CFG_OK) {
        lv_label_set_text(s_foot_lbl, bad ? "Corrige el valor en rojo" : why);
        lv_obj_set_style_text_color(s_foot_lbl, C_ERR, 0);
    } else if (n) {
        snprintf(b, sizeof(b), n == 1 ? "1 cambio sin aplicar" : "%d cambios sin aplicar", n);
        lv_label_set_text(s_foot_lbl, b);
        lv_obj_set_style_text_color(s_foot_lbl, C_ACCENT2, 0);
    } else {
        lv_label_set_text(s_foot_lbl, s_undo_ok ? "Último cambio aplicado." : "Sin cambios.");
        lv_obj_set_style_text_color(s_foot_lbl, C_MUTED, 0);
    }
    lv_obj_set_width(s_foot_lbl, SCREEN_WIDTH - 2 * CT_PAD - (s_writable ? 2 * SX(100) + SX(16) : 0));
    show(s_btn_b, s_writable && n);
    enable(s_btn_b, chk.err == INV_CFG_OK && !s_waiting);
    show(s_btn_a, s_writable && (n || s_undo_ok));
    btn_text(s_btn_a, n ? "Descartar" : LV_SYMBOL_REFRESH " Deshacer");
    enable(s_btn_a, n || !s_waiting);
}

static void paint_status() {
    char b[48];
    if (!s_base_ms) {
        snprintf(b, sizeof(b), "Leyendo...");
    } else {
        const int32_t  age = (int32_t)(millis() - s_base_ms);
        const uint32_t m   = age > 0 ? (uint32_t)age / 60000UL : 0;
        if (m == 0)       snprintf(b, sizeof(b), "Leído ahora");
        else if (m < 120) snprintf(b, sizeof(b), "Leído hace %u min", (unsigned)m);
        else              snprintf(b, sizeof(b), "Leído hace %u h", (unsigned)(m / 60));
    }
    lv_label_set_text(s_status, b);
    lv_obj_align(s_status, LV_ALIGN_TOP_RIGHT, -SX(8), (NAV_H - FONT_SMALL_SIZE) / 2);
}

// ═════════════════════════════════════════════════════════════════════════
// Capa: revisión → aplicando → resultado
// ═════════════════════════════════════════════════════════════════════════
static void ov_close() {
    s_ov_state = OV_NONE;
    show(s_ov, false);
    paint();
}

static void ov_buttons(const char* a, const char* b, const char* c) {
    const char* t[3] = { a, b, c };
    for (int k = 0; k < 3; k++) {
        show(s_ov_btn[k], t[k] != nullptr);
        if (t[k]) btn_text(s_ov_btn[k], t[k]);
    }
}

// Lista «ajuste: actual > nuevo» y avisos de lo que se va a escribir (vs. la última lectura)
static void ov_fill_review() {
    const InvConfig t = target_cfg();
    const uint32_t ch = changes();
    char body[1024] = "", warn[512] = "";
    size_t bl = 0, wl = 0;
    for (int i = 0; i < ROW_N; i++) {
        const RowDef& r = ROWS[i];
        if (!(ch & r.field)) continue;
        char a[32], z[32];
        fmt_val(r, get_val(s_base, r.field), a, sizeof(a));
        fmt_val(r, get_val(t, r.field), z, sizeof(z));
        bl += snprintf(body + bl, bl < sizeof(body) ? sizeof(body) - bl : 0, "%s%s: %s " LV_SYMBOL_RIGHT " %s",
                       bl ? "\n" : "", r.label, a, z);
    }
    auto add_line = [&](const char* fmt, ...) {
        if (bl >= sizeof(body)) return;
        if (bl) body[bl++] = '\n';
        va_list ap; va_start(ap, fmt);
        bl += vsnprintf(body + bl, bl < sizeof(body) ? sizeof(body) - bl : 0, fmt, ap);
        va_end(ap);
    };
    auto add_warn = [&](const char* w) {
        wl += snprintf(warn + wl, wl < sizeof(warn) ? sizeof(warn) - wl : 0, "%s" LV_SYMBOL_WARNING " %s", wl ? "\n" : "", w);
    };
    if (ch & INV_F_TOU) {
        const InvConfig& a = s_base;
        if (a.tou_enabled != t.tou_enabled)
            add_line("Programación horaria: %s " LV_SYMBOL_RIGHT " %s", a.tou_enabled ? "Sí" : "No", t.tou_enabled ? "Sí" : "No");
        if (a.days != t.days) {
            char d0[24], d1[24]; inv_days_text(a.days, d0, sizeof(d0)); inv_days_text(t.days, d1, sizeof(d1));
            add_line("Días: %s " LV_SYMBOL_RIGHT " %s", d0, d1);
        }
        for (int i = 0; i < INV_TOU_SLOTS; i++) {
            const InvTouSlot &x = a.slot[i], &y = t.slot[i];
            char parts[160] = ""; size_t pl = 0;
            auto part = [&](const char* fmt, ...) {
                if (pl) pl += snprintf(parts + pl, pl < sizeof(parts) ? sizeof(parts) - pl : 0, ", ");
                va_list ap; va_start(ap, fmt);
                pl += vsnprintf(parts + pl, pl < sizeof(parts) ? sizeof(parts) - pl : 0, fmt, ap);
                va_end(ap);
            };
            if (x.start_min != y.start_min) {
                char h0[8], h1[8]; fmt_hhmm(x.start_min, h0, sizeof(h0)); fmt_hhmm(y.start_min, h1, sizeof(h1));
                part("empieza %s " LV_SYMBOL_RIGHT " %s", h0, h1);
            }
            if (x.soc != y.soc)                 part("objetivo %u " LV_SYMBOL_RIGHT " %u %%", (unsigned)x.soc, (unsigned)y.soc);
            if (x.power_w != y.power_w)         part("%u " LV_SYMBOL_RIGHT " %u W", (unsigned)x.power_w, (unsigned)y.power_w);
            if (x.grid_charge != y.grid_charge) part("carga con la red: %s", y.grid_charge ? "Sí" : "No");
            if (pl) add_line("Tramo %d: %s", i + 1, parts);
        }
        if (t.tou_enabled && (t.days & 0x7F) == 0) add_warn("Programación activa sin ningún día marcado: no se aplicará.");
        bool warned_grid = false, warned_low = false, warned_off = false;
        for (int i = 0; i < INV_TOU_SLOTS; i++) {
            const InvTouSlot &x = a.slot[i], &y = t.slot[i];
            const bool ch_slot = x.start_min != y.start_min || x.power_w != y.power_w || x.soc != y.soc || x.grid_charge != y.grid_charge;
            if (!ch_slot || inv_tou_len_min(t, i) == 0) continue;
            char w[120];
            if (y.grid_charge && t.grid_charge && !warned_grid) {
                warned_grid = true;
                snprintf(w, sizeof(w), "Tramo %d cargará la batería con la red hasta el %u %%.", i + 1, (unsigned)y.soc);
                add_warn(w);
            }
            if (y.grid_charge && !t.grid_charge && !warned_off) {
                warned_off = true;
                snprintf(w, sizeof(w), "Tramo %d marca carga con la red, pero \"Cargar desde la red\" está desactivado.", i + 1);
                add_warn(w);
            }
            if (y.soc < t.soc_low && !warned_low) {
                warned_low = true;
                snprintf(w, sizeof(w), "Tramo %d deja bajar la batería por debajo del nivel de batería baja.", i + 1);
                add_warn(w);
            }
        }
    }
    if ((ch & INV_F_GRID_CHARGE) && t.grid_charge)
        add_warn("La batería podrá cargarse desde la red en los tramos marcados.");
    if ((ch & (INV_F_SELL_W | INV_F_SOLAR_SELL)) && t.solar_sell && t.max_sell_w == 0)
        add_warn("Venta máxima 0 W con venta de excedente: no se venderá nada.");
    if ((ch & (INV_F_PEAK | INV_F_PEAK_W)) && t.peak_shave) {
        char w[140];
        snprintf(w, sizeof(w), "La casa y la carga de la batería tomarán de la red como mucho %u W; "
                 "si la casa pide más, se usará la batería.", (unsigned)t.peak_shave_w);
        add_warn(w);
    }
    if ((ch & INV_F_DIS_A) && t.max_discharge_a == 0)
        add_warn("Con descarga 0 A la batería no alimentará la casa.");
    if ((ch & INV_F_MODE) && t.mode == 0)
        add_warn("Selling first vierte a la red: comprueba que tu contrato lo permite.");
    if (s_prof_pending >= 0 && s_prof[s_prof_pending].serial && g_cfg.logger_serial &&
        s_prof[s_prof_pending].serial != g_cfg.logger_serial) {
        char w[120];
        snprintf(w, sizeof(w), "Este perfil se creó con otro datalogger (serie %lu).",
                 (unsigned long)s_prof[s_prof_pending].serial);
        add_warn(w);
    }

    lv_label_set_text(s_ov_body, body);
    lv_label_set_text(s_ov_warn, warn);
    show(s_ov_warn, wl > 0);
}

static void ov_review(bool undo) {
    if (!s_writable || !s_base.valid) return;
    s_ov_is_undo = undo;
    if (undo) {   // Deshacer = un borrador con los valores de antes, revisado como cualquier otro
        s_draft = inv_config_merge(s_base, s_undo_cfg, s_undo_fields);
        s_touched = s_undo_fields;
    }
    if (!changes()) {
        if (undo) { s_undo_ok = false; s_touched = 0; }   // ya está como antes
        paint();
        return;
    }
    g_inv_cfg_req = true;   // la lista se rehace si llega una lectura más reciente
    s_ov_state = OV_REVIEW;
    if (s_prof_pending >= 0 && !undo) {
        char t[64]; snprintf(t, sizeof(t), "Aplicar el perfil \"%s\"", s_prof[s_prof_pending].name);
        lv_label_set_text(s_ov_title, t);
    } else {
        lv_label_set_text(s_ov_title, undo ? "Deshacer el último cambio" : "Revisar los cambios");
    }
    lv_obj_set_style_text_color(s_ov_title, C_WHITE, 0);
    show(s_ov_spin, false);
    ov_fill_review();
    ov_buttons("Cancelar", "Aplicar", nullptr);
    show(s_ov, true);
    lv_obj_move_foreground(s_ov);
}

static void ov_apply() {
    if (millis() - s_last_apply_ms < TUNE_INV_WRITE_MIN_GAP_MS && s_last_apply_ms) {
        lv_label_set_text(s_ov_warn, LV_SYMBOL_WARNING " Espera unos segundos entre dos cambios.");
        show(s_ov_warn, true);
        return;
    }
    if (g_ota_active || !g_mutex || xSemaphoreTake(g_mutex, pdMS_TO_TICKS(50)) != pdTRUE) {
        lv_label_set_text(s_ov_warn, LV_SYMBOL_WARNING " Ahora no se puede: inténtalo de nuevo.");
        show(s_ov_warn, true);
        return;
    }
    if (g_inv_write_req || g_inv_write_result.status == INV_WR_PENDING) {   // p. ej. un perfil pedido desde la web
        xSemaphoreGive(g_mutex);
        lv_label_set_text(s_ov_warn, LV_SYMBOL_WARNING " Hay otro cambio en curso: inténtalo en un momento.");
        show(s_ov_warn, true);
        return;
    }
    s_sent_cfg    = target_cfg();
    s_sent_base   = s_base;
    s_sent_fields = changes();
    g_inv_write_target = s_sent_cfg;
    g_inv_write_fields = s_sent_fields;
    s_wait_seq = g_inv_write_seq;
    g_inv_write_req = true;
    xSemaphoreGive(g_mutex);

    s_waiting = true;
    s_wait_ms = s_last_apply_ms = millis() | 1;
    s_ov_state = OV_APPLYING;
    lv_label_set_text(s_ov_title, "Aplicando...");
    lv_obj_set_style_text_color(s_ov_title, C_WHITE, 0);
    lv_label_set_text(s_ov_warn, "");
    show(s_ov_warn, false);
    lv_label_set_text(s_ov_body, "Leyendo el inversor, escribiendo los cambios y comprobándolos. Tarda unos segundos.");
    show(s_ov_spin, true);
    ov_buttons(nullptr, nullptr, nullptr);
}

static void ov_result() {
    const InvWriteResult& r = s_result;
    char b[200];
    const char* title = "";
    lv_color_t col = C_ERR;
    const int n = count_changes(s_sent_base, s_sent_cfg, s_sent_fields);
    const bool wrote = r.status == INV_WR_OK || r.status == INV_WR_PARTIAL;
    if (wrote && r.before_ok) {   // valores de antes, para «Deshacer»
        InvConfig before;
        if (inv_config_parse(r.before, before)) {
            s_undo_cfg = before; s_undo_fields = s_sent_fields; s_undo_ok = true;
        }
    }
    if (s_prof_pending >= 0 && (r.status == INV_WR_OK || r.status == INV_WR_NOCHANGE)) {
        s_prof_active = (int8_t)s_prof_pending;
        Storage.saveActiveProfile(s_prof_active);
    }
    switch (r.status) {
        case INV_WR_OK:
            title = LV_SYMBOL_OK " Aplicado y verificado"; col = C_OK;
            snprintf(b, sizeof(b), n == 1 ? "El inversor ha guardado el cambio: releído y comprobado."
                                          : "El inversor ha guardado los %d cambios: releídos y comprobados.", n);
            s_touched = 0;
            break;
        case INV_WR_NOCHANGE:
            title = LV_SYMBOL_OK " Sin cambios"; col = C_OK;
            snprintf(b, sizeof(b), "El inversor ya tenía estos ajustes. No se ha escrito nada.");
            s_touched = 0;
            break;
        case INV_WR_PARTIAL:
            title = LV_SYMBOL_WARNING " Aplicado en parte"; col = C_WARN;
            snprintf(b, sizeof(b), "Al releer, %u registro%s no coincide%s (el primero, el %u). Reintenta o deshaz el cambio.",
                     (unsigned)r.bad, r.bad == 1 ? "" : "s", r.bad == 1 ? "" : "n", (unsigned)r.first_bad);
            break;
        case INV_WR_REJECTED: {
            title = LV_SYMBOL_CLOSE " No aplicado";
            char why[80]; check_text(r.check, why, sizeof(why), nullptr);
            snprintf(b, sizeof(b), "%s. No se ha escrito nada.", r.check.err != INV_CFG_OK ? why : "Cambio no permitido");
            break;
        }
        default:
            title = LV_SYMBOL_CLOSE " No aplicado";
            snprintf(b, sizeof(b), r.blocks ? "Se envió, pero no se pudo comprobar al releer. Revisa los valores en unos minutos."
                                            : "El datalogger no respondió. No se ha cambiado nada.");
            break;
    }
    s_ov_state = OV_RESULT;
    lv_label_set_text(s_ov_title, title);
    lv_obj_set_style_text_color(s_ov_title, col, 0);
    lv_label_set_text(s_ov_body, b);
    lv_label_set_text(s_ov_warn, "");
    show(s_ov_warn, false);
    show(s_ov_spin, false);
    if (r.status == INV_WR_PARTIAL)      ov_buttons("Cerrar", "Reintentar", LV_SYMBOL_REFRESH " Deshacer");
    else if (r.status == INV_WR_FAILED)  ov_buttons("Cerrar", "Reintentar", nullptr);
    else                                 ov_buttons("Cerrar", nullptr, nullptr);
    show(s_ov, true);
    lv_obj_move_foreground(s_ov);
}

static void ov_btn_cb(lv_event_t* e) {
    const int k = (int)(intptr_t)lv_event_get_user_data(e);
    switch (s_ov_state) {
        case OV_REVIEW:
            if (k == 0) { if (s_ov_is_undo || s_prof_pending >= 0) s_touched = 0; s_prof_pending = -1; ov_close(); }
            else        pin_gate([](int) { ov_apply(); }, 0);
            break;
        case OV_APPLYING:   // solo aparece «Cerrar» si el logger tarda: se sigue esperando por detrás
            ov_close();
            break;
        case OV_RESULT:
            if (k == 0)      { if (s_prof_pending >= 0) s_touched = 0;
                               s_prof_pending = -1; ov_close(); }
            else if (k == 1) { s_draft = inv_config_merge(s_base, s_sent_cfg, s_sent_fields); s_touched = s_sent_fields; ov_review(false); }
            else             { s_touched = 0; s_prof_pending = -1; ov_review(true); }
            break;
        default: break;
    }
}

static void build_overlay() {
    s_ov = lv_obj_create(lv_layer_top());
    lv_obj_remove_style_all(s_ov);
    lv_obj_set_size(s_ov, SCREEN_WIDTH, SCREEN_HEIGHT);
    lv_obj_set_style_bg_color(s_ov, C_OVERLAY, 0);
    lv_obj_set_style_bg_opa(s_ov, LV_OPA_60, 0);
    lv_obj_add_flag(s_ov, LV_OBJ_FLAG_CLICKABLE);   // tapa la pantalla de detrás
    lv_obj_remove_flag(s_ov, LV_OBJ_FLAG_SCROLLABLE);

    const int PW = SX(420), PAD = SX(12);
    lv_obj_t* p = lv_obj_create(s_ov);
    lv_obj_set_width(p, PW);
    lv_obj_set_height(p, LV_SIZE_CONTENT);
    lv_obj_set_style_max_height(p, SCREEN_HEIGHT - SY(16), 0);
    lv_obj_center(p);
    lv_obj_set_style_bg_color(p, C_CARD, 0);
    lv_obj_set_style_border_color(p, C_BORDER, 0);
    lv_obj_set_style_border_width(p, 1, 0);
    lv_obj_set_style_radius(p, UI_RADIUS, 0);
    lv_obj_set_style_pad_all(p, PAD, 0);
    lv_obj_set_style_pad_row(p, SY(8), 0);
    lv_obj_set_flex_flow(p, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_flex_align(p, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);

    s_ov_title = mk_label(p, &FONT_NORMAL, C_WHITE, "");
    lv_obj_set_width(s_ov_title, LV_PCT(100));
    s_ov_warn = mk_label(p, &FONT_SMALL, C_WARN, "");
    lv_obj_set_width(s_ov_warn, LV_PCT(100));
    lv_label_set_long_mode(s_ov_warn, LV_LABEL_LONG_WRAP);
    s_ov_body = mk_label(p, &FONT_SMALL, C_WHITE, "");
    lv_obj_set_width(s_ov_body, LV_PCT(100));
    lv_label_set_long_mode(s_ov_body, LV_LABEL_LONG_WRAP);
    lv_obj_set_style_text_line_space(s_ov_body, SY(4), 0);
    s_ov_spin = lv_spinner_create(p);
    lv_obj_set_size(s_ov_spin, SS(36), SS(36));
    lv_obj_set_style_arc_width(s_ov_spin, SS(4), 0);
    lv_obj_set_style_arc_width(s_ov_spin, SS(4), LV_PART_INDICATOR);
    lv_obj_set_style_arc_color(s_ov_spin, C_RUN, LV_PART_INDICATOR);

    lv_obj_t* row = lv_obj_create(p);
    lv_obj_remove_style_all(row);
    lv_obj_set_size(row, LV_PCT(100), LV_SIZE_CONTENT);
    lv_obj_set_flex_flow(row, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(row, LV_FLEX_ALIGN_END, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_column(row, SX(8), 0);
    lv_obj_set_style_pad_top(row, SY(4), 0);
    static const lv_color_t BG[3] = { C_GBTN, C_BTN, C_GBTN };
    for (int k = 0; k < 3; k++) {
        s_ov_btn[k] = mk_btn(row, SX(118), FONT_NORMAL_SIZE + SY(14), "", BG[k]);
        lv_obj_add_event_cb(s_ov_btn[k], ov_btn_cb, LV_EVENT_CLICKED, (void*)(intptr_t)k);
    }
    show(s_ov, false);
}

// ═════════════════════════════════════════════════════════════════════════
// Pestaña «Perfiles»: tarjetas, menú de cada perfil y diálogo de nombre
// ═════════════════════════════════════════════════════════════════════════
struct CardUi { lv_obj_t* box; lv_obj_t* name; lv_obj_t* sum; lv_obj_t* edit; };
static lv_obj_t* s_pv       = nullptr;   // contenedor de la pestaña (dentro de s_body)
static lv_obj_t* s_pv_head  = nullptr;   // perfil aplicado / ayuda
static CardUi    s_card[INV_PROF_MAX] = {};
static lv_obj_t* s_card_new = nullptr;
#define CT_SUM_LH  (lv_font_get_line_height(&FONT_SMALL) + SY(2))
#define CT_CARD_H  (lv_font_get_line_height(&FONT_NORMAL) + 3 * CT_SUM_LH + SY(16))

static void prof_reload() {
    Storage.loadProfiles(s_prof, s_prof_state);
    s_prof_active = Storage.loadActiveProfile();
    if (s_prof_active >= INV_PROF_MAX || (s_prof_active >= 0 && s_prof_state[s_prof_active] != StorageManager::PROF_OK))
        s_prof_active = -1;
}

static int prof_count() {
    int n = 0;
    for (int i = 0; i < INV_PROF_MAX; i++) if (s_prof_state[i] != StorageManager::PROF_EMPTY) n++;
    return n;
}

// Tocar un perfil: borrador = sus valores (solo sus grupos) y la misma revisión que un cambio a mano
static void prof_review(int i) {
    if (!s_base.valid || s_ov_state != OV_NONE || s_waiting || changes()) return;
    const InvProfile& p = s_prof[i];
    const uint32_t f = inv_profile_fields(p);
    s_draft   = inv_config_merge(s_base, p.cfg, f);
    s_touched = f;
    s_prof_pending = i;
    const InvCfgCheck chk = inv_config_validate(target_cfg());
    if (!changes() || chk.err != INV_CFG_OK) {   // nada que revisar: se explica en la misma capa
        char why[80] = "", b[200];
        if (chk.err != INV_CFG_OK) {
            check_text(chk, why, sizeof(why), nullptr);
            snprintf(b, sizeof(b), "%s. Revisa el perfil o vuelve a guardarlo con los ajustes actuales.", why);
            lv_label_set_text(s_ov_title, LV_SYMBOL_CLOSE " No se puede aplicar");
            lv_obj_set_style_text_color(s_ov_title, C_ERR, 0);
        } else {
            snprintf(b, sizeof(b), "El inversor ya tiene los ajustes de \"%s\".", p.name);
            lv_label_set_text(s_ov_title, LV_SYMBOL_OK " Sin cambios");
            lv_obj_set_style_text_color(s_ov_title, C_OK, 0);
            s_prof_active = (int8_t)i;
            Storage.saveActiveProfile(s_prof_active);
        }
        s_touched = 0;
        s_prof_pending = -1;
        s_result = InvWriteResult();
        s_ov_state = OV_RESULT;
        lv_label_set_text(s_ov_body, b);
        show(s_ov_warn, false);
        show(s_ov_spin, false);
        ov_buttons("Cerrar", nullptr, nullptr);
        show(s_ov, true);
        lv_obj_move_foreground(s_ov);
        paint();
        return;
    }
    ov_review(false);
}

static void card_cb(lv_event_t* e) {
    const int i = (int)(intptr_t)lv_event_get_user_data(e);
    if (s_prof_state[i] == StorageManager::PROF_OK && s_writable) prof_review(i);
    else pin_gate(prof_menu_open, i);
}

static void build_profiles() {
    const int W = SCREEN_WIDTH;
    const int CW = (W - 3 * CT_PAD) / 2;
    s_pv = lv_obj_create(s_body);
    lv_obj_remove_style_all(s_pv);
    lv_obj_set_size(s_pv, W, LV_SIZE_CONTENT);
    lv_obj_remove_flag(s_pv, LV_OBJ_FLAG_SCROLLABLE);
    s_pv_head = mk_label(s_pv, &FONT_SMALL, C_MUTED, "");
    lv_obj_set_pos(s_pv_head, CT_PAD, SY(4));
    lv_obj_set_width(s_pv_head, W - 2 * CT_PAD);
    lv_label_set_long_mode(s_pv_head, LV_LABEL_LONG_WRAP);

    const int EW = SX(40), EH = FONT_NORMAL_SIZE + SY(10);
    for (int i = 0; i < INV_PROF_MAX; i++) {
        CardUi& c = s_card[i];
        c.box = mk_box(s_pv, 0, 0, CW, CT_CARD_H, CT_ROW_BG);
        lv_obj_add_flag(c.box, LV_OBJ_FLAG_CLICKABLE);
        lv_obj_set_style_bg_color(c.box, C_PRESS, LV_STATE_PRESSED);
        lv_obj_set_style_border_color(c.box, C_OK, 0);
        lv_obj_add_event_cb(c.box, card_cb, LV_EVENT_CLICKED, (void*)(intptr_t)i);
        c.name = mk_label(c.box, &FONT_NORMAL, C_WHITE, "");
        lv_obj_set_pos(c.name, SX(8), SY(6));
        lv_obj_set_width(c.name, CW - EW - SX(20));
        lv_label_set_long_mode(c.name, LV_LABEL_LONG_DOT);
        c.sum = mk_label(c.box, &FONT_SMALL, C_MUTED, "");
        lv_obj_set_pos(c.sum, SX(8), SY(8) + lv_font_get_line_height(&FONT_NORMAL));
        lv_obj_set_width(c.sum, CW - SX(16));
        lv_obj_set_height(c.sum, 3 * CT_SUM_LH);
        lv_label_set_long_mode(c.sum, LV_LABEL_LONG_CLIP);
        lv_obj_set_style_text_line_space(c.sum, SY(2), 0);
        c.edit = mk_btn(c.box, EW, EH, LV_SYMBOL_EDIT, C_GBTN);
        lv_obj_set_pos(c.edit, CW - EW - SX(6), SY(4));
        lv_obj_add_event_cb(c.edit, [](lv_event_t* e) {
            pin_gate(prof_menu_open, (int)(intptr_t)lv_event_get_user_data(e));
        }, LV_EVENT_CLICKED, (void*)(intptr_t)i);
    }
    s_card_new = mk_box(s_pv, 0, 0, CW, CT_CARD_H, C_BG);
    lv_obj_add_flag(s_card_new, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_set_style_border_color(s_card_new, C_BORDER, 0);
    lv_obj_set_style_border_width(s_card_new, 1, 0);
    lv_obj_set_style_bg_color(s_card_new, C_PRESS, LV_STATE_PRESSED);
    lv_obj_t* l = mk_label(s_card_new, &FONT_NORMAL, C_RUN, LV_SYMBOL_PLUS " Nuevo perfil");
    lv_obj_align(l, LV_ALIGN_CENTER, 0, -FONT_SMALL_SIZE / 2 - SY(2));
    l = mk_label(s_card_new, &FONT_SMALL, C_MUTED, "con los ajustes actuales");
    lv_obj_align(l, LV_ALIGN_CENTER, 0, FONT_NORMAL_SIZE / 2 + SY(2));
    lv_obj_add_event_cb(s_card_new, [](lv_event_t*) { pin_gate(name_dlg_open, -1); }, LV_EVENT_CLICKED, nullptr);
    prof_reload();
}

static void paint_profiles() {
    if (!s_pv) return;
    show(s_pv, s_base.valid && s_cur_tab == TAB_PROF);
    if (s_cur_tab != TAB_PROF) return;

    // Cabecera: perfil aplicado (y si sigue en el inversor), o ayuda
    char b[200];
    lv_color_t hc = C_MUTED;
    const bool draft = changes() != 0;
    const int n = prof_count();
    if (draft) {
        snprintf(b, sizeof(b), "Hay cambios sin aplicar en las otras pestañas: aplícalos o descártalos antes de usar un perfil.");
        hc = C_ACCENT2;
    } else if (s_prof_active >= 0) {
        const InvProfile& a = s_prof[s_prof_active];
        if (inv_profile_matches(s_base, a)) {
            snprintf(b, sizeof(b), LV_SYMBOL_OK " En uso: \"%s\". Toca otro perfil para revisar y aplicar sus cambios.", a.name);
            hc = C_OK;
        } else {
            snprintf(b, sizeof(b), LV_SYMBOL_WARNING " \"%s\" se aplicó, pero el inversor ya no tiene sus ajustes: se han cambiado desde fuera.", a.name);
            hc = C_WARN;
        }
    } else if (n == 0) {
        snprintf(b, sizeof(b), "Guarda los ajustes actuales del inversor como perfil para volver a ellos con dos toques.");
    } else {
        snprintf(b, sizeof(b), "Toca un perfil para revisar y aplicar sus cambios.");
    }
    if (!s_writable && !draft) snprintf(b, sizeof(b), "Solo consulta: puedes guardar perfiles, pero no aplicarlos.");
    lv_label_set_text(s_pv_head, b);
    lv_obj_set_style_text_color(s_pv_head, hc, 0);
    lv_obj_update_layout(s_pv_head);

    const int CW = (SCREEN_WIDTH - 3 * CT_PAD) / 2;
    int k = 0;
    const int y0 = SY(4) + lv_obj_get_height(s_pv_head) + SY(6);
    auto place = [&](lv_obj_t* o) {
        lv_obj_set_pos(o, CT_PAD + (k % 2) * (CW + CT_PAD), y0 + (k / 2) * (CT_CARD_H + SY(8)));
        k++;
    };
    for (int i = 0; i < INV_PROF_MAX; i++) {
        CardUi& c = s_card[i];
        const uint8_t st = s_prof_state[i];
        show(c.box, st != StorageManager::PROF_EMPTY);
        if (st == StorageManager::PROF_EMPTY) continue;
        place(c.box);
        if (st == StorageManager::PROF_BAD) {
            lv_label_set_text(c.name, "Perfil dañado");
            lv_obj_set_style_text_color(c.name, C_ERR, 0);
            lv_label_set_text(c.sum, "No se puede leer ni aplicar.\nBórralo y vuelve a crearlo.");
            lv_obj_set_style_border_width(c.box, 0, 0);
            continue;
        }
        const InvProfile& p = s_prof[i];
        const bool on = inv_profile_matches(s_base, p);
        if (on) snprintf(b, sizeof(b), LV_SYMBOL_OK " %s", p.name);
        else    snprintf(b, sizeof(b), "%s", p.name);
        lv_label_set_text(c.name, b);
        lv_obj_set_style_text_color(c.name, on ? C_OK : C_WHITE, 0);
        lv_obj_set_style_border_width(c.box, on ? 1 : 0, 0);
        inv_profile_summary(p, b, sizeof(b));
        lv_label_set_text(c.sum, b);
        lv_obj_set_style_bg_opa(c.box, draft && s_writable ? LV_OPA_50 : LV_OPA_COVER, 0);
    }
    show(s_card_new, n < INV_PROF_MAX);
    if (n < INV_PROF_MAX) place(s_card_new);
}

// ── Menú de un perfil ─────────────────────────────────────────────────────
enum PmAct : uint8_t { PM_NONE, PM_EDIT, PM_UPDATE, PM_DELETE, PM_CANCEL, PM_DO_UPDATE, PM_DO_DELETE };
static lv_obj_t* s_pm       = nullptr;
static lv_obj_t* s_pm_title = nullptr;
static lv_obj_t* s_pm_body  = nullptr;
static lv_obj_t* s_pm_btn[4] = {};
static PmAct     s_pm_act[4] = {};
static int       s_pm_i     = -1;

static void pm_set(const char* title, const char* body, const PmAct* acts, const char* const* txt, int n) {
    lv_label_set_text(s_pm_title, title);
    lv_label_set_text(s_pm_body, body);
    show(s_pm_body, body[0] != 0);
    for (int k = 0; k < 4; k++) {
        show(s_pm_btn[k], k < n);
        if (k >= n) continue;
        s_pm_act[k] = acts[k];
        btn_text(s_pm_btn[k], txt[k]);
        const bool danger = acts[k] == PM_DO_DELETE, main = acts[k] == PM_DO_UPDATE;
        lv_obj_set_style_bg_color(s_pm_btn[k], danger ? lv_color_hex(0xB3261E) : main ? C_BTN : C_GBTN, 0);
    }
}

static void prof_menu_open(int i) {
    if (s_ov_state != OV_NONE) return;
    s_pm_i = i;
    char t[64];
    if (s_prof_state[i] == StorageManager::PROF_BAD) {
        static const PmAct a[] = { PM_DELETE, PM_CANCEL };
        static const char* const x[] = { LV_SYMBOL_TRASH " Borrar", "Cancelar" };
        pm_set("Perfil dañado", "", a, x, 2);
    } else {
        snprintf(t, sizeof(t), "%s", s_prof[i].name);
        static const PmAct a[] = { PM_EDIT, PM_UPDATE, PM_DELETE, PM_CANCEL };
        static const char* const x[] = { LV_SYMBOL_EDIT " Nombre y grupos", LV_SYMBOL_DOWNLOAD " Guardar los ajustes actuales",
                                         LV_SYMBOL_TRASH " Borrar", "Cancelar" };
        pm_set(t, "", a, x, s_base.valid ? 4 : 3);
        if (!s_base.valid) {   // sin lectura no hay «ajustes actuales» que guardar
            static const PmAct a2[] = { PM_EDIT, PM_DELETE, PM_CANCEL };
            static const char* const x2[] = { LV_SYMBOL_EDIT " Nombre y grupos", LV_SYMBOL_TRASH " Borrar", "Cancelar" };
            pm_set(t, "", a2, x2, 3);
        }
    }
    show(s_pm, true);
    lv_obj_move_foreground(s_pm);
}

static void pm_btn_cb(lv_event_t* e) {
    const int k = (int)(intptr_t)lv_event_get_user_data(e);
    const int i = s_pm_i;
    if (i < 0) { show(s_pm, false); return; }
    char t[64], b[200];
    switch (s_pm_act[k]) {
        case PM_EDIT:
            show(s_pm, false);
            name_dlg_open(i);
            break;
        case PM_UPDATE: {
            snprintf(t, sizeof(t), "Guardar en \"%s\"", s_prof[i].name);
            snprintf(b, sizeof(b), "El perfil pasará a tener los ajustes que tiene ahora el inversor en sus grupos. "
                                   "Los valores que guarda ahora se perderán.");
            static const PmAct a[] = { PM_DO_UPDATE, PM_CANCEL };
            static const char* const x[] = { "Guardar", "Cancelar" };
            pm_set(t, b, a, x, 2);
            break;
        }
        case PM_DELETE: {
            snprintf(t, sizeof(t), "Borrar \"%s\"", s_prof_state[i] == StorageManager::PROF_OK ? s_prof[i].name : "perfil dañado");
            static const PmAct a[] = { PM_DO_DELETE, PM_CANCEL };
            static const char* const x[] = { LV_SYMBOL_TRASH " Borrar", "Cancelar" };
            pm_set(t, "El perfil se borrará de este equipo. El inversor no cambia.", a, x, 2);
            break;
        }
        case PM_DO_UPDATE: {
            InvProfile p = inv_profile_from(s_base, s_prof[i].name, s_prof[i].groups, g_cfg.logger_serial);
            Storage.saveProfile(i, p);
            prof_reload();
            show(s_pm, false);
            paint();
            break;
        }
        case PM_DO_DELETE:
            Storage.deleteProfile(i);
            prof_reload();
            show(s_pm, false);
            paint();
            break;
        default:
            show(s_pm, false);
            break;
    }
}

static lv_obj_t* mk_panel(lv_obj_t* parent, int w) {
    lv_obj_t* p = lv_obj_create(parent);
    lv_obj_set_width(p, w);
    lv_obj_set_height(p, LV_SIZE_CONTENT);
    lv_obj_center(p);
    lv_obj_set_style_bg_color(p, C_CARD, 0);
    lv_obj_set_style_border_color(p, C_BORDER, 0);
    lv_obj_set_style_border_width(p, 1, 0);
    lv_obj_set_style_radius(p, UI_RADIUS, 0);
    lv_obj_set_style_pad_all(p, SX(12), 0);
    lv_obj_set_style_pad_row(p, SY(8), 0);
    lv_obj_set_flex_flow(p, LV_FLEX_FLOW_COLUMN);
    lv_obj_remove_flag(p, LV_OBJ_FLAG_SCROLLABLE);
    return p;
}

static lv_obj_t* mk_cover() {
    lv_obj_t* o = lv_obj_create(lv_layer_top());
    lv_obj_remove_style_all(o);
    lv_obj_set_size(o, SCREEN_WIDTH, SCREEN_HEIGHT);
    lv_obj_set_style_bg_color(o, C_OVERLAY, 0);
    lv_obj_set_style_bg_opa(o, LV_OPA_60, 0);
    lv_obj_add_flag(o, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_remove_flag(o, LV_OBJ_FLAG_SCROLLABLE);
    return o;
}

static void build_prof_menu() {
    s_pm = mk_cover();
    lv_obj_t* p = mk_panel(s_pm, SX(340));
    s_pm_title = mk_label(p, &FONT_NORMAL, C_WHITE, "");
    lv_obj_set_width(s_pm_title, LV_PCT(100));
    lv_label_set_long_mode(s_pm_title, LV_LABEL_LONG_DOT);
    s_pm_body = mk_label(p, &FONT_SMALL, C_MUTED, "");
    lv_obj_set_width(s_pm_body, LV_PCT(100));
    lv_label_set_long_mode(s_pm_body, LV_LABEL_LONG_WRAP);
    for (int k = 0; k < 4; k++) {
        s_pm_btn[k] = mk_btn(p, LV_PCT(100), FONT_NORMAL_SIZE + SY(14), "", C_GBTN);
        lv_obj_add_event_cb(s_pm_btn[k], pm_btn_cb, LV_EVENT_CLICKED, (void*)(intptr_t)k);
    }
    show(s_pm, false);
}

// ── Diálogo de nombre y grupos (perfil nuevo o existente) ─────────────────
static lv_obj_t* s_nd       = nullptr;
static lv_obj_t* s_nd_title = nullptr;
static lv_obj_t* s_nd_ta    = nullptr;
static lv_obj_t* s_nd_err   = nullptr;
static lv_obj_t* s_nd_cb[3] = {};
static lv_obj_t* s_nd_kb    = nullptr;
static int       s_nd_i     = -1;   // -1: perfil nuevo

static void name_dlg_close() { show(s_nd, false); }

static void name_dlg_save() {
    // Nombre sin espacios a los lados
    char name[INV_PROF_NAME_LEN * 2 + 1];
    snprintf(name, sizeof(name), "%s", lv_textarea_get_text(s_nd_ta));
    char* a = name;
    while (*a == ' ') a++;
    int l = (int)strlen(a);
    while (l > 0 && a[l - 1] == ' ') a[--l] = 0;
    uint8_t g = 0;
    for (int k = 0; k < 3; k++) if (lv_obj_has_state(s_nd_cb[k], LV_STATE_CHECKED)) g |= (uint8_t)(1u << k);
    const char* err = !*a ? "Escribe un nombre." : !g ? "Marca al menos un grupo." : nullptr;
    int slot = s_nd_i;
    if (!err && slot < 0) {
        for (int i = 0; i < INV_PROF_MAX && slot < 0; i++) if (s_prof_state[i] == StorageManager::PROF_EMPTY) slot = i;
        if (slot < 0) err = "No caben más perfiles.";
        else if (!s_base.valid) err = "Sin datos del inversor todavía.";
    }
    if (err) { lv_label_set_text(s_nd_err, err); show(s_nd_err, true); return; }
    InvProfile p = s_nd_i < 0 ? inv_profile_from(s_base, a, g, g_cfg.logger_serial)
                              : inv_profile_from(s_prof[slot].cfg, a, g, s_prof[slot].serial);
    if (s_nd_i >= 0) p.missing = s_prof[slot].missing;   // un perfil v1 sigue sin el límite de importación
    if (!Storage.saveProfile(slot, p)) { lv_label_set_text(s_nd_err, "No se pudo guardar."); show(s_nd_err, true); return; }
    prof_reload();
    name_dlg_close();
    paint();
}

static void name_dlg_open(int i) {
    if (s_ov_state != OV_NONE) return;
    if (i < 0 && (!s_base.valid || prof_count() >= INV_PROF_MAX)) return;
    s_nd_i = i;
    lv_label_set_text(s_nd_title, i < 0 ? "Nuevo perfil con los ajustes actuales" : "Nombre y grupos");
    lv_textarea_set_text(s_nd_ta, i < 0 ? "" : s_prof[i].name);
    const uint8_t g = i < 0 ? INV_G_ALL : s_prof[i].groups;
    for (int k = 0; k < 3; k++) {
        if (g & (1u << k)) lv_obj_add_state(s_nd_cb[k], LV_STATE_CHECKED);
        else               lv_obj_remove_state(s_nd_cb[k], LV_STATE_CHECKED);
    }
    show(s_nd_err, false);
    show(s_nd, true);
    lv_obj_move_foreground(s_nd);
    lv_obj_add_state(s_nd_ta, LV_STATE_FOCUSED);
}

static void build_name_dlg() {
    s_nd = mk_cover();
    lv_obj_set_style_bg_color(s_nd, C_BG, 0);
    lv_obj_set_style_bg_opa(s_nd, LV_OPA_COVER, 0);
    const int PAD = SX(10), BW = SX(100), BH = FONT_NORMAL_SIZE + SY(12);
    lv_obj_t* save = mk_btn(s_nd, BW, BH, "Guardar", C_BTN);
    lv_obj_set_pos(save, SCREEN_WIDTH - PAD - BW, SY(6));
    lv_obj_add_event_cb(save, [](lv_event_t*) { name_dlg_save(); }, LV_EVENT_CLICKED, nullptr);
    lv_obj_t* cancel = mk_btn(s_nd, BW, BH, "Cancelar", C_GBTN);
    lv_obj_set_pos(cancel, SCREEN_WIDTH - PAD - 2 * BW - SX(8), SY(6));
    lv_obj_add_event_cb(cancel, [](lv_event_t*) { name_dlg_close(); }, LV_EVENT_CLICKED, nullptr);
    s_nd_title = mk_label(s_nd, &FONT_SMALL, C_WHITE, "");
    lv_obj_set_pos(s_nd_title, PAD, SY(6) + (BH - FONT_SMALL_SIZE) / 2);
    lv_obj_set_width(s_nd_title, SCREEN_WIDTH - 2 * PAD - 2 * BW - SX(16));
    lv_label_set_long_mode(s_nd_title, LV_LABEL_LONG_WRAP);

    int y = SY(12) + BH;
    s_nd_ta = lv_textarea_create(s_nd);
    lv_textarea_set_one_line(s_nd_ta, true);
    lv_textarea_set_max_length(s_nd_ta, INV_PROF_NAME_LEN);
    lv_textarea_set_placeholder_text(s_nd_ta, "Nombre, p. ej. Invierno");
    lv_obj_set_style_text_font(s_nd_ta, &FONT_NORMAL, 0);
    lv_obj_set_pos(s_nd_ta, PAD, y);
    lv_obj_set_width(s_nd_ta, SCREEN_WIDTH - 2 * PAD);
    y += FONT_NORMAL_SIZE + SY(22);

    static const char* const G[3] = { "Modo", "Batería", "Horario" };
    const int cw = SX(110);
    for (int k = 0; k < 3; k++) {
        s_nd_cb[k] = lv_checkbox_create(s_nd);
        lv_checkbox_set_text(s_nd_cb[k], G[k]);
        lv_obj_set_style_text_font(s_nd_cb[k], &FONT_NORMAL, 0);
        lv_obj_set_style_text_color(s_nd_cb[k], C_WHITE, 0);
        lv_obj_set_pos(s_nd_cb[k], PAD + k * cw, y);
    }
    s_nd_err = mk_label(s_nd, &FONT_SMALL, C_ERR, "");
    lv_obj_set_pos(s_nd_err, PAD + 3 * cw, y + SY(4));
    lv_obj_set_width(s_nd_err, SCREEN_WIDTH - 2 * PAD - 3 * cw);
    lv_label_set_long_mode(s_nd_err, LV_LABEL_LONG_WRAP);
    y += FONT_NORMAL_SIZE + SY(14);

    s_nd_kb = lv_keyboard_create(s_nd);
    lv_obj_set_size(s_nd_kb, SCREEN_WIDTH, SCREEN_HEIGHT - y);
    lv_obj_align(s_nd_kb, LV_ALIGN_BOTTOM_MID, 0, 0);
    lv_keyboard_set_textarea(s_nd_kb, s_nd_ta);
    lv_obj_add_event_cb(s_nd_kb, [](lv_event_t*) { name_dlg_save(); }, LV_EVENT_READY, nullptr);
    lv_obj_add_event_cb(s_nd_kb, [](lv_event_t*) { name_dlg_close(); }, LV_EVENT_CANCEL, nullptr);
    show(s_nd, false);
}

// ═════════════════════════════════════════════════════════════════════════
// PIN opcional (Configuración → Inversor): se pide antes de aplicar y de cambiar perfiles
// ═════════════════════════════════════════════════════════════════════════
static lv_obj_t* s_pp       = nullptr;
static lv_obj_t* s_pp_dots  = nullptr;
static lv_obj_t* s_pp_msg   = nullptr;
static lv_obj_t* s_pp_kp    = nullptr;
static char      s_pp_buf[5] = "";
static void    (*s_pp_then)(int) = nullptr;   // lo que se pidió, para hacerlo al acertar
static int       s_pp_arg   = 0;

static void pp_dots() {
    char d[12] = "";
    const int n = (int)strlen(s_pp_buf);
    for (int k = 0; k < 4; k++) strcat(d, k < n ? "* " : "_ ");
    lv_label_set_text(s_pp_dots, d);
}

static void pp_paint(const char* msg, lv_color_t col) {
    pp_dots();
    lv_label_set_text(s_pp_msg, msg);
    lv_obj_set_style_text_color(s_pp_msg, col, 0);
}

static void pp_close() { show(s_pp, false); s_pp_buf[0] = 0; s_pp_then = nullptr; }

static void pp_locked_msg() {
    char m[64];
    const uint32_t s = (pin_lock_left_ms(s_pin_lock, millis()) + 999) / 1000;
    snprintf(m, sizeof(m), "Demasiados intentos. Espera %u s.", (unsigned)s);
    pp_paint(m, C_ERR);
}

static void pp_key_cb(lv_event_t* e) {
    lv_obj_t* kp = (lv_obj_t*)lv_event_get_target(e);
    const char* t = lv_buttonmatrix_get_button_text(kp, lv_buttonmatrix_get_selected_button(kp));
    if (!t) return;
    if (!strcmp(t, "Cancelar")) { pp_close(); return; }
    const size_t n = strlen(s_pp_buf);
    if (!strcmp(t, LV_SYMBOL_BACKSPACE)) { if (n) s_pp_buf[n - 1] = 0; pp_dots(); return; }
    if (pin_lock_left_ms(s_pin_lock, millis())) { pp_locked_msg(); return; }
    if (n >= 4 || t[0] < '0' || t[0] > '9') return;
    s_pp_buf[n] = t[0]; s_pp_buf[n + 1] = 0;
    if (n + 1 < 4) { pp_dots(); return; }
    const PinResult r = pin_try(s_pin_lock, s_pp_buf, s_pin, millis(), TUNE_INV_PIN_UNLOCK_MS,
                                TUNE_INV_PIN_MAX_FAILS, TUNE_INV_PIN_LOCK_MS);
    s_pp_buf[0] = 0;
    if (r == PIN_OK) {
        void (*then)(int) = s_pp_then; const int arg = s_pp_arg;
        pp_close();
        if (then) then(arg);
    } else if (r == PIN_LOCKED) {
        pp_locked_msg();
    } else {
        pp_paint("PIN incorrecto.", C_ERR);
    }
}

// Hace `then(arg)` ya si no hay PIN o sigue desbloqueado; si no, lo pide antes
static void pin_gate(void (*then)(int), int arg) {
    if (pin_unlocked(s_pin_lock, s_pin, millis())) { then(arg); return; }
    s_pp_then = then; s_pp_arg = arg; s_pp_buf[0] = 0;
    if (pin_lock_left_ms(s_pin_lock, millis())) pp_locked_msg(); else pp_paint("Escribe el PIN para continuar.", C_MUTED);
    show(s_pp, true);
    lv_obj_move_foreground(s_pp);
}

static void build_pin_pad() {
    s_pp = lv_obj_create(lv_layer_top());
    lv_obj_remove_style_all(s_pp);
    lv_obj_set_size(s_pp, SCREEN_WIDTH, SCREEN_HEIGHT);
    lv_obj_set_style_bg_color(s_pp, C_OVERLAY, 0);
    lv_obj_set_style_bg_opa(s_pp, LV_OPA_70, 0);
    lv_obj_add_flag(s_pp, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_remove_flag(s_pp, LV_OBJ_FLAG_SCROLLABLE);

    const int PW = SX(300);
    lv_obj_t* p = lv_obj_create(s_pp);
    lv_obj_set_size(p, PW, SCREEN_HEIGHT - SY(16));
    lv_obj_center(p);
    lv_obj_set_style_bg_color(p, C_CARD, 0);
    lv_obj_set_style_border_color(p, C_BORDER, 0);
    lv_obj_set_style_border_width(p, 1, 0);
    lv_obj_set_style_radius(p, UI_RADIUS, 0);
    lv_obj_set_style_pad_all(p, SX(8), 0);
    lv_obj_remove_flag(p, LV_OBJ_FLAG_SCROLLABLE);

    lv_obj_t* t = mk_label(p, &FONT_NORMAL, C_WHITE, LV_SYMBOL_EYE_CLOSE " PIN de Control");
    lv_obj_align(t, LV_ALIGN_TOP_LEFT, 0, 0);
    s_pp_dots = mk_label(p, &FONT_NORMAL, C_WHITE, "");
    lv_obj_align(s_pp_dots, LV_ALIGN_TOP_RIGHT, 0, 0);
    s_pp_msg = mk_label(p, &FONT_SMALL, C_MUTED, "");
    lv_obj_align(s_pp_msg, LV_ALIGN_TOP_LEFT, 0, lv_font_get_line_height(&FONT_NORMAL) + SY(2));

    static const char* const MAP[] = { "1", "2", "3", "\n", "4", "5", "6", "\n", "7", "8", "9", "\n",
                                       LV_SYMBOL_BACKSPACE, "0", "Cancelar", "" };
    s_pp_kp = lv_buttonmatrix_create(p);
    lv_buttonmatrix_set_map(s_pp_kp, MAP);
    const int top = lv_font_get_line_height(&FONT_NORMAL) + lv_font_get_line_height(&FONT_SMALL) + SY(8);
    lv_obj_set_size(s_pp_kp, PW - SX(16), SCREEN_HEIGHT - SY(16) - SX(16) - top);
    lv_obj_align(s_pp_kp, LV_ALIGN_BOTTOM_MID, 0, 0);
    lv_obj_set_style_text_font(s_pp_kp, &FONT_NORMAL, 0);
    lv_obj_set_style_bg_opa(s_pp_kp, LV_OPA_TRANSP, 0);
    lv_obj_set_style_border_width(s_pp_kp, 0, 0);
    lv_obj_set_style_pad_all(s_pp_kp, 0, 0);
    lv_obj_set_style_pad_gap(s_pp_kp, SS(6), 0);
    lv_obj_set_style_bg_color(s_pp_kp, C_GBTN, LV_PART_ITEMS);
    lv_obj_set_style_text_color(s_pp_kp, C_WHITE, LV_PART_ITEMS);
    lv_obj_set_style_shadow_width(s_pp_kp, 0, LV_PART_ITEMS);
    lv_obj_set_style_bg_color(s_pp_kp, C_ACCENT, LV_PART_ITEMS | LV_STATE_PRESSED);
    lv_obj_add_event_cb(s_pp_kp, pp_key_cb, LV_EVENT_VALUE_CHANGED, nullptr);
    show(s_pp, false);
}

// ═════════════════════════════════════════════════════════════════════════
void control_screen_set_active(bool active) {
    if (active && !s_active) g_inv_cfg_req = true;   // datos recientes al entrar
    if (!active && s_active) pin_relock(s_pin_lock);   // al salir de la pantalla se vuelve a pedir
    s_active = active;
}

void control_screen_set_writable(bool on) {
    if (on == s_writable) return;
    s_writable = on;
    Storage.saveInvWritable(on);
    if (!on) s_touched = 0;
    paint();
}

bool control_screen_writable() { return s_writable; }

void control_screen_set_pin(const char* pin) {
    snprintf(s_pin, sizeof(s_pin), "%s", pin_format_ok(pin) ? pin : "");
    Storage.saveInvPin(s_pin);
    pin_relock(s_pin_lock);
}

bool control_screen_has_pin() { return s_pin[0] != 0; }

static volatile bool s_prof_dirty = false;
void control_screen_profiles_changed() { s_prof_dirty = true; }

void control_screen_tick() {
    if (!s_tile) return;
    if (s_prof_dirty && s_ov_state == OV_NONE && s_prof_pending < 0) {
        s_prof_dirty = false;
        prof_reload();
        paint();
    }
    bool new_cfg = false, got_result = false;
    if (g_mutex && xSemaphoreTake(g_mutex, 0) == pdTRUE) {
        if (g_inv_cfg_ms != s_base_ms) { s_base = g_inv_cfg; s_base_ms = g_inv_cfg_ms; new_cfg = true; }
        if (s_waiting && g_inv_write_seq != s_wait_seq) {
            s_wait_seq = g_inv_write_seq;
            if (g_inv_write_result.status != INV_WR_PENDING && g_inv_write_result.status != INV_WR_IDLE) {
                s_result = g_inv_write_result;
                got_result = true;
            }
        }
        xSemaphoreGive(g_mutex);
    }

    if (got_result) {
        s_waiting = false;
        ov_result();   // también si se cerró el aviso mientras se esperaba: el resultado se enseña siempre
        paint();
    } else if (s_waiting && s_ov_state == OV_APPLYING && millis() - s_wait_ms > TUNE_INV_WRITE_WAIT_MS &&
               lv_obj_has_flag(s_ov_btn[0], LV_OBJ_FLAG_HIDDEN)) {
        lv_label_set_text(s_ov_body, "El datalogger aún no ha contestado. Se aplicará en cuanto conteste y "
                                     "verás aquí el resultado.");
        ov_buttons("Cerrar", nullptr, nullptr);
    }

    if (new_cfg) {
        paint();
        paint_status();
        if (s_ov_state == OV_REVIEW) {   // lectura más reciente: rehacer la lista (o cerrarla si ya no hay nada)
            if (changes()) ov_fill_review(); else ov_close();
        }
    }
    if (millis() - s_last_paint >= 1000) { s_last_paint = millis(); paint_status(); }
}
