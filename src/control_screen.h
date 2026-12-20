#pragma once
#include <lvgl.h>

// Pantalla «Control» (tile entre Perfil de energía y Configuración): edita en vivo el modo de trabajo y la
// batería del inversor, el horario y perfiles guardados. Los cambios son un borrador; «Revisar» enseña la lista exacta (actual y nuevo) y
// «Aplicar» la manda a solarmanTask (g_inv_write_*), que escribe, relee y publica el resultado. Tras
// aplicar queda «Deshacer» con los valores de antes (en RAM: se pierde al reiniciar).
// Sin «Permitir cambios en el inversor» (Configuración → Seguridad) la pantalla es de solo consulta.

void control_screen_init(lv_obj_t* tile);
void control_screen_tick();                  // desde loop(): barata si no hay nada nuevo
void control_screen_set_active(bool active); // la tile está a la vista
void control_screen_set_writable(bool on);   // cambia «Permitir cambios en el inversor»
bool control_screen_writable();
void control_screen_profiles_changed();
void control_screen_set_pin(const char* pin);  // PIN de 4 cifras para aplicar y cambiar perfiles; "" lo quita
bool control_screen_has_pin();   // otra tarea (importación web) cambió los perfiles en NVS
