#pragma once
#include <lvgl.h>
#include "weather_logic.h"

LV_FONT_DECLARE(lv_font_wx_14)
LV_FONT_DECLARE(lv_font_wx_22)
LV_FONT_DECLARE(lv_font_wx_28)
LV_FONT_DECLARE(lv_font_wx_32)
LV_FONT_DECLARE(lv_font_wx_42)
LV_FONT_DECLARE(lv_font_wx_48)
LV_FONT_DECLARE(lv_font_wx_72)

// «Insignia» del tiempo: icono en su color + temperatura (y, si se pide, máxima/mínima de hoy).
// Es un contenedor transparente con dos etiquetas en fila; se oculta sola si no hay datos.
lv_obj_t* wx_badge_create(lv_obj_t* parent, const lv_font_t* font, lv_color_t text_color);
// true si hay datos y queda visible
bool wx_badge_set(lv_obj_t* badge, const WxData* w, bool with_range);
// Lo mismo con la sonda interior («casa 22° 45%»): ocupa el sitio del tiempo cuando está desactivado
bool wx_badge_set_indoor(lv_obj_t* badge, bool with_humidity);

// Panel de previsión (hoy y mañana) sobre lv_layer_top(); se cierra al tocarlo.
void weather_popup_open();
