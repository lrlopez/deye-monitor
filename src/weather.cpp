#include "weather.h"
#include "weather_parse.h"
#include <Arduino.h>
#include <WiFi.h>
#include <HTTPClient.h>
#include <esp_heap_caps.h>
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

// La actualización desde GitHub (TLS) necesita toda la RAM interna que haya: mientras dura, no se consulta.
extern volatile bool g_fw_tls_busy;
extern volatile bool g_ota_request;
extern volatile bool g_ota_active;

// ArduinoJson reserva en PSRAM: el documento son decenas de trozos pequeños que, en RAM interna, la
// fragmentaban cada 30 min (y el mayor bloque libre es lo que decide si cabe el TLS de la actualización).
namespace {
struct PsramJsonAllocator : ArduinoJson::Allocator {
    void* allocate(size_t n) override { return heap_caps_malloc(n, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT); }
    void deallocate(void* p) override { heap_caps_free(p); }
    void* reallocate(void* p, size_t n) override { return heap_caps_realloc(p, n, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT); }
};
PsramJsonAllocator s_json_alloc;
char* s_body = nullptr;                 // respuesta, en PSRAM (reservada una vez)
}  // namespace

static bool fetch(const WeatherConfig& cfg) {
    if (!s_body) s_body = (char*)heap_caps_malloc(TUNE_WX_BODY_MAX + 1, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (!s_body) s_body = (char*)malloc(TUNE_WX_BODY_MAX + 1);     // sin PSRAM
    if (!s_body) return false;
    char path[400];
    wx_build_path(path, sizeof path, cfg.lat, cfg.lon, cfg.tilt, cfg.azimuth);
    WiFiClient net;
    HTTPClient http;
    http.setTimeout(8000);
    http.setConnectTimeout(5000);
    http.useHTTP10(true);              // sin «chunked»: el cuerpo se lee tal cual del socket hasta que se cierra
    if (!http.begin(net, "api.open-meteo.com", 80, path)) return false;
    const int code = http.GET();
    if (code != 200) {
        APP_LOGW("Tiempo", "Open-Meteo respondi\xC3\xB3 %d", code);
        http.end();
        return false;
    }
    // Directamente al búfer de PSRAM, sin String (RAM interna) ni el búfer temporal de getString()
    WiFiClient* in = http.getStreamPtr();
    const int total = http.getSize();  // -1 si el servidor no manda Content-Length
    size_t len = 0;
    bool overflow = false;
    const uint32_t t0 = millis();
    while (in && (in->connected() || in->available()) && millis() - t0 < 8000) {
        const int avail = in->available();
        if (avail <= 0) { vTaskDelay(pdMS_TO_TICKS(10)); continue; }
        if (len >= TUNE_WX_BODY_MAX) { overflow = true; break; }
        const int r = in->read((uint8_t*)s_body + len, min((size_t)avail, (size_t)TUNE_WX_BODY_MAX - len));
        if (r > 0) len += r;
        if (total > 0 && len >= (size_t)total) break;
    }
    http.end();
    s_body[len] = '\0';
    if (overflow) {
        APP_LOGW("Tiempo", "Respuesta demasiado grande (> %u bytes)", (unsigned)TUNE_WX_BODY_MAX);
        return false;
    }
    WxData d;
    bool ok;
    {
        JsonDocument doc(&s_json_alloc);
        ok = wx_parse(s_body, len, d, doc);
    }
    if (!ok) {
        APP_LOGW("Tiempo", "Respuesta no v\xC3\xA1lida (%u bytes)", (unsigned)len);
        return false;
    }
    if (xSemaphoreTake(s_mx, pdMS_TO_TICKS(200)) == pdTRUE) {
        s_data = d;
        s_data_ms = millis() | 1;
        xSemaphoreGive(s_mx);
    }
    s_seq++;
    APP_LOGI("Tiempo", "Radiaci\xC3\xB3n de hoy: %.1f MJ/m2 en horizontal, %.1f en las placas (%d grados, azimut %d)",
             (double)d.day[0].rad_mj, (double)d.day[0].poa_mj, (int)cfg.tilt, (int)cfg.azimuth);
    APP_LOGI("Tiempo", "%.1f grados, c\xC3\xB3\x64igo WMO %u (%u bytes, pila libre %u B)", (double)d.temp,
             (unsigned)d.code, (unsigned)len, (unsigned)uxTaskGetStackHighWaterMark(nullptr));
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
                            time(nullptr) > 1700000000 && !g_fw_tls_busy && !g_ota_request && !g_ota_active;
        const uint32_t now = millis();
        if (usable && (s_force || next_ms == 0 || (int32_t)(now - next_ms) >= 0)) {
            s_force = false;
            const bool ok = fetch(cfg);
            next_ms = (now + (ok ? TUNE_WX_PERIOD_MS : TUNE_WX_RETRY_MS)) | 1;
        }
        vTaskDelay(pdMS_TO_TICKS(1000));
    }
}

void weather_start() {
    if (!s_mx) s_mx = xSemaphoreCreateMutex();
    s_enabled = Storage.loadWeatherConfig().enabled;
    xTaskCreatePinnedToCore(weather_task, "weather", TUNE_WX_STACK, nullptr, 1, nullptr, 0);
}
