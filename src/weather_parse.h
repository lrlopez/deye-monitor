#pragma once
#include <math.h>
#include <ArduinoJson.h>
#include "weather_logic.h"

// Lectura de la respuesta de Open-Meteo, aparte de weather_logic.h para que la interfaz
// (y el simulador de capturas) no dependan de ArduinoJson. Probada en nativo.

// Interpreta la respuesta de Open-Meteo. false si falta lo esencial (tiempo actual).
// `doc` deja elegir dónde reserva ArduinoJson (en el equipo, PSRAM: ver weather.cpp).
inline bool wx_parse(const char* json, size_t len, WxData& out, JsonDocument& doc) {
    out = WxData();
    if (deserializeJson(doc, json, len)) return false;
    JsonObjectConst cur = doc["current"];
    if (cur.isNull() || !cur["temperature_2m"].is<float>() || !cur["weather_code"].is<int>()) return false;
    out.temp   = cur["temperature_2m"].as<float>();
    out.code   = (uint8_t)cur["weather_code"].as<int>();
    out.is_day = cur["is_day"].is<int>() ? cur["is_day"].as<int>() != 0 : true;
    JsonObjectConst d = doc["daily"];
    for (int i = 0; i < 2 && !d.isNull(); i++) {
        JsonVariantConst c = d["weather_code"][i], hi = d["temperature_2m_max"][i], lo = d["temperature_2m_min"][i];
        if (!c.is<int>() || !hi.is<float>() || !lo.is<float>()) continue;
        WxDay& w = out.day[i];
        w.valid = true;
        w.code  = (uint8_t)c.as<int>();
        w.tmax  = hi.as<float>();
        w.tmin  = lo.as<float>();
        JsonVariantConst r = d["precipitation_probability_max"][i], s = d["shortwave_radiation_sum"][i];
        if (r.is<int>() || r.is<float>()) w.rain_pct = (int)lroundf(r.as<float>());
        if (s.is<float>()) w.rad_mj = s.as<float>();
    }
    out.valid = true;
    return true;
}

inline bool wx_parse(const char* json, size_t len, WxData& out) {
    JsonDocument doc;
    return wx_parse(json, len, out, doc);
}
