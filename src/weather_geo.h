#pragma once
#include "weather_logic.h"

// Búsqueda de localidades desde la pantalla táctil (Configuración → Tiempo), con el geocodificador de
// Open-Meteo por HTTP. Cada búsqueda corre en una tarea propia y breve (núcleo 0) que termina al acabar;
// la pantalla consulta el estado con wx_geo_status() mientras la sección está abierta.

enum class WxGeoState : uint8_t { IDLE, BUSY, DONE, FAILED };

// Lanza una búsqueda. false si ya hay una en curso, el texto está vacío o no hay WiFi.
bool wx_geo_search(const char* query);

// Estado de la última búsqueda. Con DONE copia hasta `max` resultados en `out` y su número en `*n`
// (0 = sin resultados). `seq` sube con cada búsqueda terminada, para repintar solo entonces.
WxGeoState wx_geo_status(WxPlace* out, int max, int* n, uint32_t* seq);
