#pragma once
#include <lvgl.h>

void config_screen_init(lv_obj_t* parent);
void config_screen_tick();   // llamar desde loop(): IP/señal, estado del inversor y cambios sin guardar

// Cómo ir a otras pantallas: a Configuración (volver desde el aviso de cambios sin guardar) y a Control
// (botón «Cambiar en Control» de Batería del inversor).
void config_screen_set_nav(void (*go_config)(), void (*go_control)());

// Llamar al cambiar de pantalla: al salir de Configuración con cambios sin guardar, avisa.
void config_screen_set_active(bool active);
