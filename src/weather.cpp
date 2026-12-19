#include "weather.h"
#include "weather_parse.h"
#include <Arduino.h>
#include <WiFi.h>
#include <HTTPClient.h>
#include "storage.h"
#include "tuning.h"
#include "safe_serial.h"

static SemaphoreHandle_t s_mx = nullptr;
static WxData   s_data;
static uint32_t s_data_ms = 0;          // millis() de la última consulta buena (0 = nunca)
static volatile uint32_t s_seq = 1;
static volatile bool s_enabled = false;
static volatile bool s_force = false;

uint32_t weather_seq() { return s_seq; }
void weather_refresh() { s_force = true; }

bool weather_get(WxData& out, uint32_t* age_s) {
    out = WxData();
    if (!s_enabled || !s_mx) return false;
    if (xSemaphoreTake(s_mx, pdMS_TO_TICKS(50)) != pdTRUE) return false;
    const bool ok = s_data.valid && s_data_ms && millis() - s_data_ms < TUNE_WX_STALE_MS;
    if (ok) out = s_data;
    if (age_s) *age_s = s_data_ms ? (millis() - s_data_ms) / 1000 : 0;
    xSemaphoreGive(s_mx);
    return ok;
}

static bool fetch(float lat, float lon) {
    char path[320];
    wx_build_path(path, sizeof path, lat, lon);
    WiFiClient net;
    HTTPClient http;
    http.setTimeout(8000);
    http.setConnectTimeout(5000);
    if (!http.begin(net, "api.open-meteo.com", 80, path)) return false;
    const int code = http.GET();
    if (code != 200) {
        APP_LOGW("Tiempo", "Open-Meteo respondi\xC3\xB3 %d", code);
        http.end();
        return false;
    }
    const String body = http.getString();
    http.end();
    WxData d;
    if (!wx_parse(body.c_str(), body.length(), d)) {
        APP_LOGW("Tiempo", "Respuesta no v\xC3\xA1lida (%u bytes)", (unsigned)body.length());
        return false;
    }
    if (xSemaphoreTake(s_mx, pdMS_TO_TICKS(200)) == pdTRUE) {
        s_data = d;
        s_data_ms = millis() | 1;
        xSemaphoreGive(s_mx);
    }
    s_seq++;
    APP_LOGI("Tiempo", "%.1f grados, c\xC3\xB3\x64igo WMO %u", (double)d.temp, (unsigned)d.code);
    return true;
}

static void weather_task(void*) {
    uint32_t cfg_ver = 0, next_ms = 0;
    WeatherConfig cfg;
    for (;;) {
        const uint32_t v = Storage.weatherConfigVersion();
        if (v != cfg_ver) {
            const bool loc_changed = cfg.lat != Storage.loadWeatherConfig().lat || cfg.lon != Storage.loadWeatherConfig().lon;
            cfg = Storage.loadWeatherConfig();
            cfg_ver = v;
            if (s_enabled != cfg.enabled) { s_enabled = cfg.enabled; s_seq++; }
            if (loc_changed && xSemaphoreTake(s_mx, pdMS_TO_TICKS(200)) == pdTRUE) {
                s_data = WxData(); s_data_ms = 0;   // otra ubicación: lo anterior ya no vale
                xSemaphoreGive(s_mx);
                s_seq++;
            }
            next_ms = 0;                             // consultar ya con el ajuste nuevo
        }
        const bool usable = cfg.enabled && wx_valid_coords(cfg.lat, cfg.lon) && WiFi.status() == WL_CONNECTED &&
                            time(nullptr) > 1700000000;
        const uint32_t now = millis();
        if (usable && (s_force || next_ms == 0 || (int32_t)(now - next_ms) >= 0)) {
            s_force = false;
            const bool ok = fetch(cfg.lat, cfg.lon);
            next_ms = (now + (ok ? TUNE_WX_PERIOD_MS : TUNE_WX_RETRY_MS)) | 1;
        }
        vTaskDelay(pdMS_TO_TICKS(1000));
    }
}

void weather_start() {
    if (!s_mx) s_mx = xSemaphoreCreateMutex();
    s_enabled = Storage.loadWeatherConfig().enabled;
    xTaskCreatePinnedToCore(weather_task, "weather", 8192, nullptr, 1, nullptr, 0);
}
