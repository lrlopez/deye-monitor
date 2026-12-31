#pragma once
#include <math.h>
#include <ArduinoJson.h>
#include "weather_logic.h"

// Lectura de la respuesta de Open-Meteo, aparte de weather_logic.h para que la interfaz
// (y el simulador de capturas) no dependan de ArduinoJson. Probada en nativo.

// Radiación del día `date` («AAAA-MM-DD») sobre el plano de las placas, en MJ/m². Open-Meteo solo la da por
// horas (media en W/m² de la hora anterior), así que se suma. -1 si faltan horas. Se agrupa por la fecha y no
// por la posición, para no depender de cuántas horas traiga el día del cambio de hora.
inline float wx_sum_tilted_mj(JsonObjectConst hourly, const char* date) {
    if (hourly.isNull() || !date || strlen(date) != 10) return -1;
    JsonArrayConst t = hourly["time"], g = hourly["global_tilted_irradiance"];
    if (t.isNull() || g.isNull() || t.size() != g.size()) return -1;
    float wh = 0;
    int n = 0;
    JsonArrayConst::iterator v = g.begin();
    for (JsonVariantConst ts : t) {
        const char* s = ts | "";
        if (!strncmp(s, date, 10)) {
            if (!(*v).is<float>()) return -1;
            const float w = (*v).as<float>();
            if (w > 0) wh += w;
            n++;
        }
        ++v;
    }
    return n >= 23 ? wh * 0.0036f : -1;       // 23 h: día del cambio de hora de primavera
}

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
        w.poa_mj = wx_sum_tilted_mj(doc["hourly"], d["time"][i] | "");
    }
    out.valid = true;
    return true;
}

inline bool wx_parse(const char* json, size_t len, WxData& out) {
    JsonDocument doc;
    return wx_parse(json, len, out, doc);
}
