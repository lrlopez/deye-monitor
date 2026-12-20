#include "weather_geo.h"
#include "weather_geo_parse.h"
#include <Arduino.h>
#include <WiFi.h>
#include <HTTPClient.h>
#include <esp_heap_caps.h>
#include "tuning.h"
#include "safe_serial.h"

// La actualización por OTA necesita toda la RAM interna que haya: mientras dura, no se busca.
extern volatile bool g_ota_request;
extern volatile bool g_ota_active;

namespace {
// ArduinoJson y la respuesta, en PSRAM: no fragmentan la RAM interna (la que decide si cabe el TLS
// de la actualización desde GitHub)
struct PsramJsonAllocator : ArduinoJson::Allocator {
    void* allocate(size_t n) override { return heap_caps_malloc(n, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT); }
    void deallocate(void* p) override { heap_caps_free(p); }
    void* reallocate(void* p, size_t n) override { return heap_caps_realloc(p, n, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT); }
};
PsramJsonAllocator s_alloc;

SemaphoreHandle_t   s_mx    = nullptr;
volatile WxGeoState s_state = WxGeoState::IDLE;
volatile uint32_t   s_seq   = 0;
char                s_query[64];
WxPlace             s_res[WX_GEO_MAX];
int                 s_n = 0;
}  // namespace

// Lee el cuerpo entero en `buf` (capacidad `cap`, deja sitio para el '\0'). -1 si no cabe o falla.
static int read_body(HTTPClient& http, char* buf, size_t cap) {
    WiFiClient* in = http.getStreamPtr();
    const int total = http.getSize();          // -1 sin Content-Length
    size_t len = 0;
    const uint32_t t0 = millis();
    while (in && (in->connected() || in->available()) && millis() - t0 < 8000) {
        const int avail = in->available();
        if (avail <= 0) { vTaskDelay(pdMS_TO_TICKS(10)); continue; }
        if (len >= cap - 1) return -1;
        const int r = in->read((uint8_t*)buf + len, min((size_t)avail, cap - 1 - len));
        if (r > 0) len += r;
        if (total > 0 && len >= (size_t)total) break;
    }
    buf[len] = '\0';
    return (int)len;
}

static void geo_task(void*) {
    WxPlace res[WX_GEO_MAX];
    int n = -1;
    char path[200];
    char* body = (char*)heap_caps_malloc(TUNE_WX_GEO_BODY_MAX, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (!body) body = (char*)malloc(TUNE_WX_GEO_BODY_MAX);     // sin PSRAM
    if (body && wx_geo_build_path(path, sizeof path, s_query) > 0) {
        WiFiClient net;
        HTTPClient http;
        http.setTimeout(8000);
        http.setConnectTimeout(5000);
        http.useHTTP10(true);                  // sin «chunked»: el cuerpo llega tal cual
        if (http.begin(net, "geocoding-api.open-meteo.com", 80, path)) {
            const int code = http.GET();
            if (code == 200) {
                const int len = read_body(http, body, TUNE_WX_GEO_BODY_MAX);
                if (len >= 0) {
                    JsonDocument doc(&s_alloc);
                    n = wx_geo_parse(body, (size_t)len, res, WX_GEO_MAX, doc);
                }
                if (n < 0) APP_LOGW("Tiempo", "Geocodificador: respuesta no v\xC3\xA1lida (%d bytes)", len);
            } else {
                APP_LOGW("Tiempo", "Geocodificador: HTTP %d", code);
            }
            http.end();
        }
    }
    if (body) heap_caps_free(body);

    xSemaphoreTake(s_mx, portMAX_DELAY);
    s_n = n < 0 ? 0 : n;
    memcpy(s_res, res, sizeof(WxPlace) * (size_t)s_n);
    s_state = n < 0 ? WxGeoState::FAILED : WxGeoState::DONE;
    s_seq = s_seq + 1;
    xSemaphoreGive(s_mx);
    APP_LOGI("Tiempo", "B\xC3\xBAsqueda de \"%s\": %d resultados", s_query, n);
    vTaskDelete(nullptr);
}

bool wx_geo_search(const char* query) {
    if (!s_mx) s_mx = xSemaphoreCreateMutex();
    if (!s_mx || s_state == WxGeoState::BUSY || !query || !*query) return false;
    if (WiFi.status() != WL_CONNECTED || g_ota_request || g_ota_active) return false;
    strlcpy(s_query, query, sizeof s_query);
    s_state = WxGeoState::BUSY;
    if (xTaskCreatePinnedToCore(geo_task, "wx_geo", TUNE_WX_GEO_STACK, nullptr, 1, nullptr, 0) != pdPASS) {
        s_state = WxGeoState::FAILED;
        s_seq = s_seq + 1;
        return false;
    }
    return true;
}

WxGeoState wx_geo_status(WxPlace* out, int max, int* n, uint32_t* seq) {
    if (n) *n = 0;
    if (seq) *seq = s_seq;
    if (!s_mx) return WxGeoState::IDLE;
    if (xSemaphoreTake(s_mx, pdMS_TO_TICKS(20)) != pdTRUE) return WxGeoState::BUSY;
    const WxGeoState st = s_state;
    if (st == WxGeoState::DONE && out && n) {
        const int k = s_n < max ? s_n : max;
        memcpy(out, s_res, sizeof(WxPlace) * (size_t)k);
        *n = k;
    }
    if (seq) *seq = s_seq;
    xSemaphoreGive(s_mx);
    return st;
}
