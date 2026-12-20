#pragma once
#include <lvgl.h>
#include "ui_constants.h"

// Letra de las teclas a la escala de la placa. LVGL usa la fuente de su tema (14 px) en cualquier
// resolución: en la Guition de 7" (1024×600) las letras se veían diminutas en teclas de 85×77 px.
// En la Sunton FONT_NORMAL ya es la de 14 px, así que allí no cambia nada.
inline void ui_keyboard_style(lv_obj_t* kb) {
    lv_obj_set_style_text_font(kb, &FONT_NORMAL, LV_PART_ITEMS);
}
