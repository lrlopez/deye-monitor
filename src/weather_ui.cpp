#include "weather_ui.h"
#include <stdio.h>
#include "config.h"
#include "ui_constants.h"
#include "storage.h"
#include "weather.h"
#include "indoor_sensor.h"

lv_obj_t* wx_badge_create(lv_obj_t* parent, const lv_font_t* font, lv_color_t text_color)
{
    lv_obj_t* b = lv_obj_create(parent);
    lv_obj_set_size(b, LV_SIZE_CONTENT, LV_SIZE_CONTENT);
    lv_obj_set_style_bg_opa(b, LV_OPA_TRANSP, 0);
    lv_obj_set_style_border_width(b, 0, 0);
    lv_obj_set_style_pad_all(b, 0, 0);
    lv_obj_set_style_pad_column(b, lv_font_get_line_height(font) / 4, 0);
    ui_flag_off(b, LV_OBJ_FLAG_SCROLLABLE);
    ui_flag_off(b, LV_OBJ_FLAG_CLICKABLE);   // quien la quiera táctil lo activa
    lv_obj_set_flex_flow(b, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(b, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    for (int i = 0; i < 2; i++) {
        lv_obj_t* l = lv_label_create(b);
        lv_obj_set_style_text_font(l, font, 0);
        lv_obj_set_style_text_color(l, text_color, 0);
        lv_label_set_text(l, "");
    }
    ui_flag_on(b, LV_OBJ_FLAG_HIDDEN);
    return b;
}

bool wx_badge_set(lv_obj_t* badge, const WxData* w, bool with_range)
{
    if (!badge) return false;
    if (!w || !w->valid) { ui_flag_on(badge, LV_OBJ_FLAG_HIDDEN); return false; }
    lv_obj_t* icon = lv_obj_get_child(badge, 0);
    lv_obj_t* temp = lv_obj_get_child(badge, 1);
    lv_label_set_text(icon, wx_icon(w->code, w->is_day));
    lv_obj_set_style_text_color(icon, lv_color_hex(wx_color(w->code, w->is_day)), 0);
    char t[32];
    if (with_range && w->day[0].valid)
        snprintf(t, sizeof t, "%d" WX_DEG " (%d/%d)", wx_round_temp(w->temp),
                 wx_round_temp(w->day[0].tmax), wx_round_temp(w->day[0].tmin));
    else
        snprintf(t, sizeof t, "%d" WX_DEG, wx_round_temp(w->temp));
    lv_label_set_text(temp, t);
    ui_flag_off(badge, LV_OBJ_FLAG_HIDDEN);
    return true;
}

bool wx_badge_set_indoor(lv_obj_t* badge, bool with_humidity)
{
    IndoorData in;
    if (!badge || !indoor_get(in)) return false;
    lv_obj_t* icon = lv_obj_get_child(badge, 0);
    lv_label_set_text(icon, LV_SYMBOL_HOME);
    lv_obj_set_style_text_color(icon, C_MUTED2, 0);   // gris: la casa morada es el consumo
    lv_obj_t* txt = lv_obj_get_child(badge, 1);
    if (with_humidity) lv_label_set_text_fmt(txt, "%d" WX_DEG " %d%%", wx_round_temp(in.temp_c), wx_round_temp(in.rh_pct));
    else               lv_label_set_text_fmt(txt, "%d" WX_DEG, wx_round_temp(in.temp_c));
    ui_flag_off(badge, LV_OBJ_FLAG_HIDDEN);
    return true;
}

// ── Panel de previsión ────────────────────────────────────────────────────
static lv_obj_t* s_pop = nullptr;

static void pop_close_cb(lv_event_t*)
{
    if (s_pop) { lv_obj_delete_async(s_pop); s_pop = nullptr; }
}

static lv_obj_t* pop_label(lv_obj_t* parent, const lv_font_t* font, lv_color_t col, const char* txt)
{
    lv_obj_t* l = lv_label_create(parent);
    lv_obj_set_style_text_font(l, font, 0);
    lv_obj_set_style_text_color(l, col, 0);
    lv_label_set_text(l, txt);
    return l;
}

static lv_obj_t* pop_column(lv_obj_t* parent)
{
    lv_obj_t* c = lv_obj_create(parent);
    lv_obj_set_size(c, LV_PCT(48), LV_SIZE_CONTENT);
    lv_obj_set_style_bg_color(c, C_BG, 0);
    lv_obj_set_style_bg_opa(c, LV_OPA_COVER, 0);
    lv_obj_set_style_border_color(c, C_BORDER, 0);
    lv_obj_set_style_border_width(c, 1, 0);
    lv_obj_set_style_radius(c, SS(6), 0);
    lv_obj_set_style_pad_all(c, SS(6), 0);
    lv_obj_set_style_pad_row(c, SY(2), 0);
    ui_flag_off(c, LV_OBJ_FLAG_SCROLLABLE);
    ui_flag_off(c, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_set_flex_flow(c, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_flex_align(c, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    return c;
}

static void pop_day(lv_obj_t* parent, const char* title, const WxDay& d, float kwp, bool new_row)
{
    lv_obj_t* c = pop_column(parent);
    if (new_row) ui_flag_on(c, LV_OBJ_FLAG_FLEX_IN_NEW_TRACK);
    pop_label(c, &FONT_SMALL, C_MUTED, title);
    if (!d.valid) { pop_label(c, &FONT_NORMAL, C_MUTED, "Sin datos"); return; }
    lv_obj_t* row = lv_obj_create(c);
    lv_obj_set_size(row, LV_SIZE_CONTENT, LV_SIZE_CONTENT);
    lv_obj_set_style_bg_opa(row, LV_OPA_TRANSP, 0);
    lv_obj_set_style_border_width(row, 0, 0);
    lv_obj_set_style_pad_all(row, 0, 0);
    lv_obj_set_style_pad_column(row, SX(8), 0);
    ui_flag_off(row, LV_OBJ_FLAG_SCROLLABLE);
    ui_flag_off(row, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_set_flex_flow(row, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(row, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    pop_label(row, &FONT_WX_LARGE, lv_color_hex(wx_color(d.code, true)), wx_icon(d.code, true));
    char t[64];
    snprintf(t, sizeof t, "%d" WX_DEG " / %d" WX_DEG, wx_round_temp(d.tmax), wx_round_temp(d.tmin));
    pop_label(row, &FONT_WX, C_WHITE, t);
    pop_label(c, &FONT_SMALL, C_WHITE, wx_text(d.code));
    if (d.rain_pct >= 0) {
        snprintf(t, sizeof t, "Lluvia: %d %%", d.rain_pct);
        pop_label(c, &FONT_SMALL, d.rain_pct >= 50 ? C_RUN : C_MUTED2, t);
    }
    const float kwh = wx_pv_estimate_kwh(d.rad_mj, kwp);
    if (kwh >= 0) {
        snprintf(t, sizeof t, LV_SYMBOL_CHARGE " Solar: ~%.1f kWh", (double)kwh);
        pop_label(c, &FONT_SMALL, C_WARN, t);
    } else if (d.rad_mj >= 0) {
        snprintf(t, sizeof t, "Sol: %.1f kWh/m2", (double)(d.rad_mj / 3.6f));
        pop_label(c, &FONT_SMALL, C_WARN, t);
    }
}

void weather_popup_open()
{
    WxData w; uint32_t age = 0;
    if (!weather_get(w, &age)) return;
    if (s_pop) return;
    const WeatherConfig cfg = Storage.loadWeatherConfig();

    s_pop = lv_obj_create(lv_layer_top());
    lv_obj_set_size(s_pop, SCREEN_WIDTH, SCREEN_HEIGHT);
    lv_obj_set_pos(s_pop, 0, 0);
    lv_obj_set_style_bg_color(s_pop, C_OVERLAY, 0);
    lv_obj_set_style_bg_opa(s_pop, LV_OPA_70, 0);
    lv_obj_set_style_border_width(s_pop, 0, 0);
    lv_obj_set_style_radius(s_pop, 0, 0);
    ui_flag_off(s_pop, LV_OBJ_FLAG_SCROLLABLE);
    ui_flag_on(s_pop, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_add_event_cb(s_pop, pop_close_cb, LV_EVENT_CLICKED, nullptr);

    lv_obj_t* p = lv_obj_create(s_pop);
    lv_obj_set_size(p, SCREEN_WIDTH - SX(40), LV_SIZE_CONTENT);
    lv_obj_center(p);
    lv_obj_set_style_bg_color(p, C_CARD, 0);
    lv_obj_set_style_bg_opa(p, LV_OPA_COVER, 0);
    lv_obj_set_style_border_color(p, C_BORDER, 0);
    lv_obj_set_style_border_width(p, 1, 0);
    lv_obj_set_style_radius(p, SS(8), 0);
    lv_obj_set_style_pad_all(p, SS(10), 0);
    lv_obj_set_style_pad_row(p, SY(6), 0);
    ui_flag_off(p, LV_OBJ_FLAG_SCROLLABLE);
    ui_flag_off(p, LV_OBJ_FLAG_CLICKABLE);   // el toque llega al fondo y cierra
    lv_obj_set_flex_flow(p, LV_FLEX_FLOW_ROW_WRAP);
    lv_obj_set_flex_align(p, LV_FLEX_ALIGN_SPACE_BETWEEN, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_START);

    // Ahora: icono grande, temperatura y descripción
    lv_obj_t* now = wx_badge_create(p, &FONT_WX_LARGE, C_WHITE);
    wx_badge_set(now, &w, false);
    char t[64];
    snprintf(t, sizeof t, "%s", wx_text(w.code));
    // La descripción se queda con el resto de la fila (la antigüedad del dato va al pie). Para LVGL un
    // objeto con flex_grow mide 0 al repartir las filas: por eso HOY empieza fila a la fuerza; si no, se
    // colaba en esta y la descripción quedaba con una letra por línea.
    lv_obj_t* desc = pop_label(p, &FONT_NORMAL, C_WHITE, t);
    lv_obj_set_flex_grow(desc, 1);
    lv_obj_set_style_pad_left(desc, SX(10), 0);

    pop_day(p, "HOY", w.day[0], cfg.kwp, true);
    pop_day(p, "MA\xC3\x91\x41NA", w.day[1], cfg.kwp, false);

    IndoorData in;
    if (indoor_get(in)) {      // fila propia, a todo el ancho
        snprintf(t, sizeof t, "Interior: %.1f" WX_DEG ", humedad %.0f %%", (double)in.temp_c, (double)in.rh_pct);
        lv_obj_t* li = pop_label(p, &FONT_WX, C_WHITE, t);
        lv_obj_set_width(li, LV_PCT(100));
        lv_obj_set_style_text_align(li, LV_TEXT_ALIGN_CENTER, 0);
    }

    if (age < 120) snprintf(t, sizeof t, "Open-Meteo.com, ahora  -  toca para cerrar");
    else           snprintf(t, sizeof t, "Open-Meteo.com, hace %u min  -  toca para cerrar", (unsigned)(age / 60));
    lv_obj_t* foot = pop_label(p, &FONT_SMALL, C_MUTED, t);
    lv_obj_set_width(foot, LV_PCT(100));
    lv_obj_set_style_text_align(foot, LV_TEXT_ALIGN_CENTER, 0);
}
