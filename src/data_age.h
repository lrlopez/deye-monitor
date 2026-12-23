#pragma once
#include <stdint.h>
#include <stdio.h>
#include "tuning.h"

// Antigüedad de la última lectura buena del inversor (g_energy_ms), con el mismo criterio en la
// pantalla, la web, Telegram y MQTT. Sin dependencias de Arduino: probada en nativo.
struct DataAge {
    bool     have;    // ha habido alguna lectura desde el arranque
    bool     stale;   // sin lectura, o con más de TUNE_STALE_LOST_MS
    uint32_t sec;
};

inline DataAge data_age(uint32_t now_ms, uint32_t last_ms) {
    if (last_ms == 0) return DataAge{false, true, 0};
    const uint32_t ms = now_ms - last_ms;
    return DataAge{true, ms >= (uint32_t)TUNE_STALE_LOST_MS, ms / 1000};
}

// "45 s", "3 min", "2 h 05 min"
inline void format_age(char* buf, size_t n, uint32_t sec) {
    if (sec < 60)        snprintf(buf, n, "%u s", (unsigned)sec);
    else if (sec < 3600) snprintf(buf, n, "%u min", (unsigned)(sec / 60));
    else                 snprintf(buf, n, "%u h %02u min", (unsigned)(sec / 3600), (unsigned)((sec % 3600) / 60));
}
