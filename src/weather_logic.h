#pragma once
#include <stdint.h>
#include <stddef.h>
#include <stdio.h>
#include <string.h>
#include <math.h>
#include <stdlib.h>

// Tiempo en la pantalla de inicio y en el reloj en reposo (lógica pura, probada en nativo).
//
// Fuente: Open-Meteo (https://open-meteo.com), gratis y sin clave. Se consulta por HTTP, no HTTPS:
// la respuesta no es sensible y así no hace falta TLS (en la Sunton la RAM interna libre no da
// para dos sesiones TLS a la vez). Los códigos de tiempo son los WMO que usa Open-Meteo.
//
// Los iconos son de Font Awesome 5 Solid, en las fuentes src/fonts/lv_font_wx_<N>.c
// (tools/fonts/gen_weather_fonts.sh), que caen en la Montserrat del mismo tamaño para el resto.

#define WX_ICON_SUN        "\xEF\x86\x85"
#define WX_ICON_MOON       "\xEF\x86\x86"
#define WX_ICON_CLOUD_SUN  "\xEF\x9B\x84"
#define WX_ICON_CLOUD_MOON "\xEF\x9B\x83"
#define WX_ICON_CLOUD      "\xEF\x83\x82"
#define WX_ICON_FOG        "\xEF\x9D\x9F"
#define WX_ICON_RAIN       "\xEF\x9C\xBD"
#define WX_ICON_SHOWERS    "\xEF\x9D\x80"
#define WX_ICON_SNOW       "\xEF\x8B\x9C"
#define WX_ICON_STORM      "\xEF\x83\xA7"
#define WX_ICON_SUN_RAIN   "\xEF\x9D\x83"
#define WX_ICON_MOON_RAIN  "\xEF\x9C\xBC"
#define WX_DEG             "\xC2\xB0"

struct WxDay {
    bool    valid = false;
    uint8_t code = 0;
    float   tmax = 0, tmin = 0;
    int     rain_pct = -1;      // probabilidad máxima de lluvia; -1 = sin dato
    float   rad_mj = -1;        // radiación de onda corta del día sobre suelo horizontal (MJ/m²); <0 = sin dato
    float   poa_mj = -1;        // la misma, sobre el plano de las placas (inclinación y orientación); <0 = sin dato
};

struct WxData {
    bool     valid = false;
    float    temp = 0;          // temperatura actual
    uint8_t  code = 0;          // código WMO actual
    bool     is_day = true;
    WxDay    day[2];            // hoy y mañana
};

// Coordenadas plausibles (0,0 se toma como «sin configurar»)
inline bool wx_valid_coords(float lat, float lon) {
    if (isnan(lat) || isnan(lon)) return false;
    if (lat < -90 || lat > 90 || lon < -180 || lon > 180) return false;
    return !(fabsf(lat) < 0.0001f && fabsf(lon) < 0.0001f);
}

// Texto de una coordenada: hasta 4 decimales (~11 m) y en formato válido para strtof
inline bool wx_parse_coord(const char* s, float lo, float hi, float* out) {
    if (!s || !*s) return false;
    char* end = nullptr;
    const float v = strtof(s, &end);
    while (end && (*end == ' ')) end++;
    if (!end || *end || isnan(v) || v < lo || v > hi) return false;
    if (out) *out = v;
    return true;
}

// ── Plano de las placas ──
// Inclinación en grados (0 = tumbadas, 90 = verticales) y orientación como la pide Open-Meteo: 0 = sur,
// -90 = este, 90 = oeste, 180 = norte. En los ajustes se elige entre ocho rumbos.
#define WX_TILT_DEFAULT 30      // lo habitual en un tejado; sin configurar se supone 30° al sur
#define WX_AZ_COUNT     8
#define WX_AZ_OPTIONS   "Sur\nSureste\nEste\nNoreste\nNorte\nNoroeste\nOeste\nSuroeste"

inline int wx_az_deg(int idx) {
    static const int16_t kDeg[WX_AZ_COUNT] = {0, -45, -90, -135, 180, 135, 90, 45};
    return (idx >= 0 && idx < WX_AZ_COUNT) ? kDeg[idx] : 0;
}

// Rumbo más cercano a unos grados cualesquiera (p. ej. de una copia editada a mano)
inline int wx_az_index(int deg) {
    int d = (-deg) % 360;                 // la lista gira de sur a este: grados negativos de Open-Meteo
    if (d < 0) d += 360;
    return ((d + 22) / 45) % WX_AZ_COUNT;
}

inline int wx_build_path(char* out, size_t n, float lat, float lon, int tilt, int azimuth) {
    return snprintf(out, n,
        "/v1/forecast?latitude=%.4f&longitude=%.4f"
        "&current=temperature_2m,weather_code,is_day"
        "&daily=weather_code,temperature_2m_max,temperature_2m_min,precipitation_probability_max,shortwave_radiation_sum"
        "&hourly=global_tilted_irradiance&tilt=%d&azimuth=%d"
        "&timezone=auto&forecast_days=2", (double)lat, (double)lon, tilt, azimuth);
}

// Icono para un código WMO (de día o de noche)
inline const char* wx_icon(uint8_t code, bool is_day) {
    switch (code) {
        case 0: case 1:           return is_day ? WX_ICON_SUN : WX_ICON_MOON;
        case 2:                   return is_day ? WX_ICON_CLOUD_SUN : WX_ICON_CLOUD_MOON;
        case 3:                   return WX_ICON_CLOUD;
        case 45: case 48:         return WX_ICON_FOG;
        case 65: case 67: case 81: case 82: return WX_ICON_SHOWERS;
        case 80:                  return is_day ? WX_ICON_SUN_RAIN : WX_ICON_MOON_RAIN;
        case 71: case 73: case 75: case 77: case 85: case 86: return WX_ICON_SNOW;
        case 95: case 96: case 99: return WX_ICON_STORM;
        default:
            if (code >= 51 && code <= 67) return WX_ICON_RAIN;
            return WX_ICON_CLOUD;
    }
}

// Color del icono (RGB 0xRRGGBB)
inline uint32_t wx_color(uint8_t code, bool is_day) {
    if (code <= 1) return is_day ? 0xFFC83D : 0xC9D1D9;
    if (code == 2) return is_day ? 0xFFD66B : 0xB0BEC5;
    if (code == 95 || code == 96 || code == 99) return 0xF5A623;
    if ((code >= 71 && code <= 77) || code == 85 || code == 86) return 0xE6F0FF;
    if ((code >= 51 && code <= 67) || (code >= 80 && code <= 82)) return 0x4A9EFF;
    return 0x9AA4AF;   // nubes y niebla
}

// Descripción breve en español (sin caracteres que falten en las fuentes)
inline const char* wx_text(uint8_t code) {
    switch (code) {
        case 0:  return "Despejado";
        case 1:  return "Casi despejado";
        case 2:  return "Nubes y claros";
        case 3:  return "Nublado";
        case 45: case 48: return "Niebla";
        case 51: case 53: case 55: return "Llovizna";
        case 56: case 57: return "Llovizna helada";
        case 61: return "Lluvia d\xC3\xA9\x62il";
        case 63: return "Lluvia";
        case 65: return "Lluvia fuerte";
        case 66: case 67: return "Lluvia helada";
        case 71: case 73: return "Nieve";
        case 75: return "Nieve fuerte";
        case 77: return "Granizo fino";
        case 80: case 81: return "Chubascos";
        case 82: return "Chubascos fuertes";
        case 85: case 86: return "Chubascos de nieve";
        case 95: return "Tormenta";
        case 96: case 99: return "Tormenta con granizo";
    }
    return "Variable";
}

// Producción solar prevista (kWh) a partir de la radiación del día: MJ/m² → kWh/m² (÷3,6) por la
// potencia pico de los paneles y un rendimiento global de la instalación. <0 si no hay datos.
static const float WX_PERFORMANCE_RATIO = 0.8f;
inline float wx_pv_estimate_kwh(float rad_mj, float kwp) {
    if (rad_mj < 0 || !(kwp > 0)) return -1;
    return rad_mj / 3.6f * kwp * WX_PERFORMANCE_RATIO;
}
// La radiación que cuenta es la que llega a las placas: en invierno, con el sol bajo, unas placas inclinadas
// al sur reciben en un día despejado casi el doble que el suelo. La horizontal queda solo de respaldo.
inline float wx_pv_estimate_kwh(const WxDay& d, float kwp) {
    return wx_pv_estimate_kwh(d.poa_mj >= 0 ? d.poa_mj : d.rad_mj, kwp);
}

// Temperatura redondeada a grados enteros (sin «-0»)
inline int wx_round_temp(float t) {
    const long r = lroundf(t);
    return r == 0 ? 0 : (int)r;
}

// ── Búsqueda de localidades (geocodificador de Open-Meteo; ver weather_geo.h y weather_geo_parse.h) ──
#define WX_GEO_MAX      6       // resultados que se piden y se muestran
#define WX_PLACE_LEN    48      // nombre guardado (con el terminador), igual que WeatherConfig::place

struct WxPlace {
    char  name[WX_PLACE_LEN];   // «Vigo, Pontevedra, España»
    float lat;
    float lon;
};

// ¿Es un nombre de localidad admisible? Vacío vale. Se rechazan los caracteres de control, las comillas dobles,
// la barra invertida y el UTF-8 incorrecto: las copias de configuración hechas con la 4.12.0 traen en su lugar
// un trozo del propio fichero («_kwp": 5.5,…»).
inline bool wx_place_valid(const char* s) {
    if (!s) return false;
    const unsigned char* p = (const unsigned char*)s;
    while (*p) {
        const unsigned char c = *p++;
        if (c < 0x20 || c == 0x7F || c == '"' || c == '\\') return false;
        if (c < 0x80) continue;
        const int extra = (c >= 0xC2 && c <= 0xDF) ? 1 : (c & 0xF0) == 0xE0 ? 2 : (c >= 0xF0 && c <= 0xF4) ? 3 : 0;
        if (!extra) return false;
        // Segundo byte: ni formas más largas de lo debido, ni sustitutos UTF-16, ni más allá de U+10FFFF
        if ((c == 0xE0 && p[0] < 0xA0) || (c == 0xED && p[0] > 0x9F) ||
            (c == 0xF0 && p[0] < 0x90) || (c == 0xF4 && p[0] > 0x8F)) return false;
        for (int i = 0; i < extra; i++, p++)
            if ((*p & 0xC0) != 0x80) return false;      // también corta en el '\0'
    }
    return true;
}

// Copia `src` en `dst` (capacidad `n`) sin partir un carácter UTF-8 por la mitad
inline void wx_utf8_copy(char* dst, size_t n, const char* src) {
    if (!n) return;
    size_t i = 0;
    if (src) {
        while (src[i] && i < n - 1) i++;
        if (src[i]) while (i > 0 && ((unsigned char)src[i] & 0xC0) == 0x80) i--;   // no dejar media letra
        memcpy(dst, src, i);
    }
    dst[i] = '\0';
}

// Ruta de la consulta con el texto codificado para URL. Devuelve la longitud, o -1 si no cabe o
// el texto está vacío (solo espacios).
inline int wx_geo_build_path(char* out, size_t n, const char* query) {
    while (query && *query == ' ') query++;
    if (!query || !*query) return -1;
    size_t len = strlen(query);
    while (len && query[len - 1] == ' ') len--;
    int w = snprintf(out, n, "/v1/search?count=%d&language=es&format=json&name=", WX_GEO_MAX);
    if (w < 0 || (size_t)w >= n) return -1;
    static const char kHexDigits[] = "0123456789ABCDEF";   // («HEX» es una macro de Arduino)
    for (size_t i = 0; i < len; i++) {
        const unsigned char c = (unsigned char)query[i];
        const bool plain = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') ||
                           c == '-' || c == '_' || c == '.' || c == '~';
        if (plain) {
            if ((size_t)w + 1 >= n) return -1;
            out[w++] = (char)c;
        } else {
            if ((size_t)w + 3 >= n) return -1;
            out[w++] = '%'; out[w++] = kHexDigits[c >> 4]; out[w++] = kHexDigits[c & 15];
        }
    }
    out[w] = '\0';
    return w;
}

// Nombre para la lista: «localidad, provincia (o región), país», recortado a WX_PLACE_LEN
inline void wx_geo_label(char* out, size_t n, const char* name, const char* admin2, const char* admin1,
                         const char* country) {
    const char* region = (admin2 && *admin2) ? admin2 : admin1;
    if (region && name && !strcmp(region, name)) region = nullptr;   // «Madrid, Madrid» no aporta nada
    char b[160];
    snprintf(b, sizeof b, "%s%s%s%s%s", name ? name : "",
             (region && *region) ? ", " : "", (region && *region) ? region : "",
             (country && *country) ? ", " : "", (country && *country) ? country : "");
    wx_utf8_copy(out, n, b);
}
