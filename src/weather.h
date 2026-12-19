#pragma once
#include <stdint.h>
#include "weather_logic.h"

// Tiempo actual y previsión de hoy y mañana (Open-Meteo), para la barra superior del inicio,
// su panel de previsión y el reloj en reposo. Una tarea propia (núcleo 0) consulta cada
// TUNE_WX_PERIOD_MS si está activado (Configuración → Pantalla o /admin) y hay ubicación.

void weather_start();

// Copia de los últimos datos. false si está desactivado, sin datos o caducados (TUNE_WX_STALE_MS).
// `age_s`: segundos desde la consulta (opcional).
bool weather_get(WxData& out, uint32_t* age_s = nullptr);

// Sube cada vez que cambian los datos o el ajuste (para repintar solo entonces)
uint32_t weather_seq();

// Pedir una consulta ya (p. ej. al guardar la ubicación)
void weather_refresh();
