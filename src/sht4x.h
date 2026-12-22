#pragma once
#include <stdint.h>
#include <stddef.h>
#include <math.h>

// Protocolo del SHT40 (Sensirion SHT4x), sin dependencias de Arduino para probarlo en
// `pio test -e native`. El bus lo maneja indoor_sensor.cpp.
//
// Medida: escribir 0xFD (precisión alta), esperar ≤ 8,3 ms y leer 6 bytes:
//   T_msb T_lsb CRC  HR_msb HR_lsb CRC

static const uint8_t SHT4X_ADDR        = 0x44;
static const uint8_t SHT4X_CMD_MEASURE = 0xFD;
static const size_t  SHT4X_REPLY_LEN   = 6;

// CRC-8 de Sensirion: polinomio 0x31, inicio 0xFF, sin reflejar
inline uint8_t sht4x_crc8(const uint8_t* d, size_t n) {
    uint8_t c = 0xFF;
    for (size_t i = 0; i < n; i++) {
        c ^= d[i];
        for (int b = 0; b < 8; b++) c = (uint8_t)((c & 0x80) ? (c << 1) ^ 0x31 : c << 1);
    }
    return c;
}

// Convierte la respuesta. false (y no toca nada) si falla alguno de los dos CRC: con un cable largo
// los bits alterados son posibles, y una lectura perdida se nota menos que una falsa.
inline bool sht4x_parse(const uint8_t r[SHT4X_REPLY_LEN], float* temp_c, float* rh_pct) {
    if (sht4x_crc8(r, 2) != r[2] || sht4x_crc8(r + 3, 2) != r[5]) return false;
    const float t  = -45.f + 175.f * (float)((r[0] << 8) | r[1]) / 65535.f;
    float       rh =  -6.f + 125.f * (float)((r[3] << 8) | r[4]) / 65535.f;
    if (rh < 0.f)   rh = 0.f;          // el datasheet pide acotarla: cerca de los extremos se sale
    if (rh > 100.f) rh = 100.f;
    *temp_c = t; *rh_pct = rh;
    return true;
}

// Lectura en una sola palabra (centésimas), para publicarla entre núcleos sin mutex: escribir o leer
// 32 bits alineados es atómico. INDOOR_NONE = sin dato (HR imposible).
static const uint32_t INDOOR_NONE = 0xFFFFFFFFu;

inline uint32_t indoor_pack(float temp_c, float rh_pct) {
    const int16_t  t = (int16_t)lroundf(temp_c * 100.f);
    const uint16_t h = (uint16_t)lroundf(rh_pct * 100.f);
    return ((uint32_t)(uint16_t)t << 16) | h;
}

inline bool indoor_unpack(uint32_t v, float* temp_c, float* rh_pct) {
    if (v == INDOOR_NONE) return false;
    *temp_c = (float)(int16_t)(v >> 16) / 100.f;
    *rh_pct = (float)(v & 0xFFFFu) / 100.f;
    return true;
}
