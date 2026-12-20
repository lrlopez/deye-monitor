#pragma once
#include <stdio.h>
#include <string.h>
#include <ArduinoJson.h>
#include "weather_logic.h"

// Lectura de la respuesta del geocodificador de Open-Meteo (búsqueda de localidades), aparte de
// weather_logic.h (ruta de la consulta y nombres) para que la interfaz y el simulador no dependan de
// ArduinoJson. Probada en nativo; la E/S está en weather_geo.cpp.

// Lee hasta `max` resultados con nombre y coordenadas válidas. Devuelve cuántos (0: sin resultados),
// o -1 si la respuesta no es JSON. `doc` deja elegir dónde reserva ArduinoJson (en el equipo, PSRAM).
inline int wx_geo_parse(const char* json, size_t len, WxPlace* out, int max, JsonDocument& doc) {
    JsonDocument filter;                                   // sin los códigos postales, que ocupan mucho
    JsonObject f = filter["results"][0].to<JsonObject>();
    f["name"] = true; f["latitude"] = true; f["longitude"] = true;
    f["admin1"] = true; f["admin2"] = true; f["country"] = true;
    if (deserializeJson(doc, json, len, DeserializationOption::Filter(filter))) return -1;
    if (!doc.is<JsonObject>()) return -1;                  // p. ej. una página de error HTML
    JsonArrayConst res = doc["results"];
    int k = 0;
    for (JsonObjectConst r : res) {
        if (k >= max) break;
        const char* name = r["name"];
        if (!name || !*name || !r["latitude"].is<float>() || !r["longitude"].is<float>()) continue;
        const float lat = r["latitude"], lon = r["longitude"];
        if (!wx_valid_coords(lat, lon)) continue;
        wx_geo_label(out[k].name, sizeof out[k].name, name, r["admin2"], r["admin1"], r["country"]);
        out[k].lat = lat;
        out[k].lon = lon;
        k++;
    }
    return k;
}

inline int wx_geo_parse(const char* json, size_t len, WxPlace* out, int max) {
    JsonDocument doc;
    return wx_geo_parse(json, len, out, max, doc);
}
