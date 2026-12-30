#pragma once
#include <lvgl.h>

// Botón «buscar logger» para los campos IP / serie del datalogger (Configuración → Inversor).
//
// Al pulsarlo lanza la búsqueda en segundo plano (logger_search) y, mientras tanto, muestra un icono
// de espera. Cada candidato se comprueba con una lectura real, con el serie escrito en el campo si
// vale o, si no, con el que anuncia el propio stick. Un único resultado se rellena directamente (IP y
// serie); varios se ofrecen en una lista.
//
// Requiere WiFi conectada. Se llama desde el hilo LVGL.
//
// Crea el botón en (x, y) con ancho w y lo devuelve; `ta_ip` recibe la IP elegida
// (con lv_textarea_set_text, así se dispara la validación del campo) y `ta_serial`
// puede ser nullptr.
lv_obj_t* logger_scan_button(lv_obj_t* parent, int x, int y, int w,
                             lv_obj_t* ta_ip, lv_obj_t* ta_serial);
