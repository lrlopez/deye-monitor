#pragma once
#include <lvgl.h>

// Asistente de primer arranque (DEYE-59).
//
// Un equipo recién flasheado no tiene WiFi ni datalogger configurados. El asistente lo resuelve
// escribiendo lo menos posible:
//   1. WiFi: lista de redes ya buscada; al tocar una se pide su contraseña y se prueba en el momento.
//   2. Inversor: se busca solo en la red, con su número de serie; a mano si no aparece.
//   3. Clave de la web de administración (se puede dejar para luego).
//   4. Resumen, guardar y reiniciar.
// Se puede omitir; en ese caso no vuelve a salir (todo sigue disponible en Configuración).
//
// Todo se llama desde el hilo LVGL.

// true si hay que lanzarlo: el asistente no se ha completado/omitido Y no hay WiFi
// configurada. Si el equipo ya venía configurado lo da por completado y devuelve false.
bool wizard_should_run();

// Crea el asistente sobre lv_layer_top()
void wizard_start();

bool wizard_active();
