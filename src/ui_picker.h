#pragma once
#include <lvgl.h>

// Selector de valor con rueda (lv_roller) en una capa modal sobre lv_layer_top(): título, la lista de
// lo..hi de `step` en `step` y Cancelar/Aceptar. Lo usan Control (al tocar el valor entre − y +) y
// Configuración (al tocar el valor de un deslizador). Si `cur` cae fuera de la rejilla (42 A con paso 5),
// entra también en su sitio, para que Aceptar sin mover la rueda no lo cambie.
// `unit` nulo = minutos del día en HH:MM. Aceptar llama a `fn(valor, ctx)`.
typedef void (*UiPickFn)(int v, int ctx);
void ui_picker_open(const char* title, int lo, int hi, int step, int cur, const char* unit, UiPickFn fn, int ctx);

// Da a una etiqueta de valor el aspecto de «se puede tocar» (borde, fondo al pulsar, zona ampliada).
void ui_picker_style_value(lv_obj_t* label);
