#pragma once
#include <lvgl.h>

// Contenido de Configuración → «Batería del inversor»: lo que el inversor tiene configurado (batería, modo de trabajo y
// programación horaria) y el tramo vigente. Solo lectura (se cambia en la pantalla Control). Los datos los lee solarmanTask (g_inv_cfg).

// Alto de la fila de botones de arriba («Actualizar» a la derecha; Configuración pone «Cambiar en Control»
// a la izquierda, con el mismo alto).
#define INV_VIEW_BTN_H  (FONT_SMALL_SIZE + SY(12))

// Crea los widgets dentro de `section` (posiciones absolutas), empezando en y0 con la fila de botones.
// Devuelve la y final que ocupa el contenido.
int  inverter_view_build(lv_obj_t* section, int y0);

// Pide a solarmanTask una lectura nueva de la configuración. `user`: pulsado «Actualizar» (el pie dice
// «Leyendo...» hasta que llega o se agota TUNE_INV_VIEW_READ_TIMEOUT_MS).
void inverter_view_request_read(bool user);

// Cada segundo con la sección abierta: relee tras una escritura (Control, perfiles, remoto) y cada
// TUNE_INV_VIEW_REREAD_MS, sigue la lectura pedida y repinta.
void inverter_view_tick();

// Repinta si ha cambiado algo (datos nuevos, minuto, antigüedad). Barata: se puede llamar cada segundo.
void inverter_view_refresh();

// Resumen de una línea para el menú. Devuelve false si aún no se ha leído la configuración.
bool inverter_view_summary(char* out, size_t n);
