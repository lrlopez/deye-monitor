#pragma once
#include <lvgl.h>

// Contenido de Configuración → «Batería»: lo que el inversor tiene configurado (batería, modo de trabajo y
// programación horaria) y el tramo vigente. Solo lectura (se cambia en la pantalla Control). Los datos los lee solarmanTask (g_inv_cfg).

// Crea los widgets dentro de la tarjeta de la sección, por debajo de su título. Devuelve la altura que
// necesita el contenido (sin contar el relleno de la tarjeta).
int  inverter_view_build(lv_obj_t* section);

// Repinta si ha cambiado algo (datos nuevos, minuto, antigüedad). Barata: se puede llamar cada segundo.
void inverter_view_refresh();

// Resumen de una línea para el menú. Devuelve false si aún no se ha leído la configuración.
bool inverter_view_summary(char* out, size_t n);
