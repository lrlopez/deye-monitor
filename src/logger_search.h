#pragma once
#include <stdint.h>
#include "logger_discovery.h"

// Búsqueda (o comprobación de una IP) del datalogger en una tarea aparte, para usarla desde el hilo
// LVGL sin bloquearlo. La comparten el asistente de primer arranque y Configuración → Inversor.
// Solo hay una búsqueda a la vez.

#define LOGGER_SEARCH_MAX 4

// Lanza la búsqueda. `serial_hint`: nº de serie que se prueba primero (0 = ninguno; se averigua).
// `ip`: comprobar solo esa dirección (nullptr = buscar en toda la red). Devuelve false si ya hay una
// en marcha o no hay memoria. Requiere WiFi conectada.
bool logger_search_start(uint32_t serial_hint, const char* ip = nullptr);

bool logger_search_running();

// true UNA vez cuando la búsqueda ha terminado: copia los resultados, los mejores primero. Los
// equipos que aceptan la conexión pero no parecen un datalogger solo se incluyen si no hay otros.
bool logger_search_take(LoggerFound* out, int* n);
