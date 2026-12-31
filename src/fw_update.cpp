#include "fw_update.h"
#include "wifi_rx_pool.h"
#include "fw_update_logic.h"
#include "fw_update_ca.h"
#include "fw_env_marker.h"
#include "fw_range.h"
#include "config.h"
#include "data_store.h"
#include "safe_serial.h"
#include "tuning.h"

#include <WiFi.h>
#include <WiFiClientSecure.h>
#include <HTTPClient.h>
#include <Update.h>
#include <mbedtls/sha256.h>
#include <mbedtls/x509.h>
#include <time.h>
#include <memory>

// Protocolo con main.cpp (hilo LVGL): congelar el render mientras se escribe la
// flash (en las P4 la escritura compite con el DMA del display) y, si algo falla,
// descongelar y retirar el overlay.
extern volatile bool g_ota_request;
extern volatile bool g_ota_active;
extern volatile bool g_ota_cancel;

// Mientras vale true, el bot de Telegram cierra su conexión TLS y no abre otra: la consulta a GitHub
// también necesita RAM interna para su handshake (la instalación ya lo hace con g_ota_request).
volatile bool g_fw_tls_busy = false;

// Marca del entorno dentro del binario: la buscan las imágenes recibidas para rechazar la de otra placa.
static const char kFwEnvMarker[] __attribute__((used)) = FW_ENV_MARK_PREFIX FW_ENV_NAME;
const char* fw_env_marker() { return kFwEnvMarker; }

// Marca del modelo de datos («DEYE_DATA_MODEL:<n>»): la buscan las imágenes recibidas para impedir bajar de modelo.
#define FW_STR2(x) #x
#define FW_STR(x)  FW_STR2(x)
static const char kFwModelMarker[] __attribute__((used)) = FW_MODEL_MARK_PREFIX FW_STR(DATA_MODEL_VERSION);
const char* fw_model_marker() { return kFwModelMarker; }
int fw_data_model() { return DATA_MODEL_VERSION; }

static const uint32_t TIME_VALID_EPOCH = 1700000000UL;

static String url_host(const String& url);

// ── Raíces de confianza ───────────────────────────────────────────────────
// Se carga un solo grupo por conexión (cada raíz cuesta RAM interna). Si el certificado no valida, se repite con
// el otro: así un cambio de entidad certificadora en GitHub no deja a las placas sin actualizaciones.
static uint8_t s_ca_grupo = 0;      // el último que validó (0: Let's Encrypt, 1: las demás)

static const char* grupo_cas() { return s_ca_grupo ? FW_CAS_OTRAS : FW_CAS_LETSENCRYPT; }

// true si hay que repetir la conexión con el otro grupo (una vez por conexión: `probado` lo recuerda)
static bool probar_otro_grupo(int tls_err, bool& probado) {
    if (tls_err != MBEDTLS_ERR_X509_CERT_VERIFY_FAILED || probado) return false;
    probado = true;
    s_ca_grupo ^= 1;
    APP_LOGW("FwUpdate", "Certificado no válido con ese grupo de raíces: se prueba con el otro");
    return true;
}

// RAM interna para un handshake TLS (umbrales en tuning.h). Se mide desde la propia tarea, con su pila ya
// reservada; si no llega, el error dice cuánto hay y cuánto hace falta.
static bool tls_memory_ok();

// ── Estado compartido ─────────────────────────────────────────────────────
namespace {
struct Shared {
    SemaphoreHandle_t mtx;
    FwStatus   st;
    FwReleaseList list;        // resultado de la última consulta (de la más nueva a la más antigua)
    FwRelease  rel;            // la que se va a instalar (elegida en fw_update_install_async)
    bool       rel_ok = false;
    volatile bool busy = false;
    Shared() : mtx(xSemaphoreCreateMutex()) {
        memset(&st, 0, sizeof(st));
        st.state = FwState::IDLE;
        fw_copy(st.env, sizeof(st.env), FW_ENV_NAME);
        fw_copy(st.current, sizeof(st.current), APP_VERSION);
        st.data_model = DATA_MODEL_VERSION;
    }
};
Shared& S() { static Shared s; return s; }       // inicialización thread-safe (C++11)

struct Lock {
    Lock()  { xSemaphoreTake(S().mtx, portMAX_DELAY); }
    ~Lock() { xSemaphoreGive(S().mtx); }
};
}  // namespace

const char* fw_state_name(FwState s) {
    switch (s) {
    case FwState::IDLE:        return "idle";
    case FwState::CHECKING:    return "checking";
    case FwState::UP_TO_DATE:  return "uptodate";
    case FwState::AVAILABLE:   return "available";
    case FwState::DOWNLOADING: return "downloading";
    case FwState::INSTALLED:   return "installed";
    case FwState::ERROR:       return "error";
    }
    return "idle";
}

void fw_update_status(FwStatus& out) {
    Lock l;
    out = S().st;
}

static void set_state(FwState s) {
    Lock l;
    S().st.state = s;
    if (s != FwState::ERROR) S().st.error[0] = '\0';
}

static void fail(const char* fmt, ...) __attribute__((format(printf, 1, 2)));
static void fail(const char* fmt, ...) {
    char msg[96];
    va_list ap; va_start(ap, fmt);
    vsnprintf(msg, sizeof(msg), fmt, ap);
    va_end(ap);
    APP_LOGW("FwUpdate", "%s", msg);
    Lock l;
    S().st.state = FwState::ERROR;
    fw_copy(S().st.error, sizeof(S().st.error), msg);
}

static bool tls_memory_ok() {
    const uint32_t blk = ESP.getMaxAllocHeap(), freeb = ESP.getFreeHeap();
    if (blk >= TUNE_FW_TLS_MIN_BLOCK && freeb >= TUNE_FW_TLS_MIN_FREE) return true;
    fail("RAM insuficiente para TLS: bloque %u KiB (mín. %u), libre %u KiB (mín. %u)",
         (unsigned)(blk / 1024), (unsigned)(TUNE_FW_TLS_MIN_BLOCK / 1024),
         (unsigned)(freeb / 1024), (unsigned)(TUNE_FW_TLS_MIN_FREE / 1024));
    return false;
}

// ── Consulta ──────────────────────────────────────────────────────────────
namespace {
// Hace que el bot de Telegram cierre su conexión TLS (su RAM interna hace falta para la de GitHub) y
// le deja volver en cualquier salida. Hay que crearlo ANTES de tls_memory_ok().
struct TlsGuard {
    TlsGuard()  { g_fw_tls_busy = true; vTaskDelay(pdMS_TO_TICKS(2000)); }   // da tiempo a cerrar su TLS
    ~TlsGuard() { g_fw_tls_busy = false; }
    TlsGuard(const TlsGuard&) = delete;
    TlsGuard& operator=(const TlsGuard&) = delete;
};

// Cuerpo de la respuesta de GitHub en PSRAM, terminado en NUL. A diferencia de String (que descarta en
// silencio lo que no consigue reservar), anota el fallo de memoria y cuenta lo recibido.
class BodySink : public Stream {
public:
    static constexpr size_t LIMIT = 400000;
    BodySink() = default;
    BodySink(const BodySink&) = delete;
    BodySink& operator=(const BodySink&) = delete;
    ~BodySink() { if (_b) heap_caps_free(_b); }

    size_t write(const uint8_t* d, size_t n) override {
        if (_failed || n == 0) return _failed ? 0 : n;
        if (_len + n > LIMIT) { _failed = true; return 0; }
        if (_len + n + 1 > _cap) {
            size_t cap = _cap ? _cap : 32768;
            while (cap < _len + n + 1) cap *= 2;
            uint8_t* nb = (uint8_t*)heap_caps_realloc(_b, cap, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
            if (!nb) { _failed = true; _nomem = true; return 0; }
            _b = nb; _cap = cap;
        }
        memcpy(_b + _len, d, n);
        _len += n;
        _b[_len] = '\0';
        return n;
    }
    size_t write(uint8_t c) override { return write(&c, 1); }
    int available() override { return 0; }
    int read() override { return -1; }
    int peek() override { return -1; }

    const char* c_str() const { return _b ? (const char*)_b : ""; }
    size_t size() const { return _len; }
    bool memoryFailed() const { return _nomem; }

private:
    uint8_t* _b = nullptr;
    size_t   _len = 0, _cap = 0;
    bool     _failed = false, _nomem = false;
};
}  // namespace

static void do_check() {
    {
        Lock l;
        FwStatus& st = S().st;
        st.state = FwState::CHECKING;
        st.error[0] = '\0'; st.latest[0] = '\0'; st.notes_url[0] = '\0'; st.asset[0] = '\0';
        st.size = 0; st.done = 0; st.has_digest = false;
        st.target[0] = '\0'; st.n_releases = 0;
        S().rel_ok = false;
        S().list = FwReleaseList();
    }

    if (!FW_ENV_NAME[0])                 { fail("Este firmware no sabe qué binario le corresponde"); return; }
    if (WiFi.status() != WL_CONNECTED)   { fail("Sin conexión WiFi"); return; }
    if (time(nullptr) < (time_t)TIME_VALID_EPOCH) {
        fail("Reloj sin sincronizar: hace falta para validar el certificado TLS"); return;
    }

    TlsGuard tls_guard;
    if (!tls_memory_ok()) return;

    // Las últimas releases (no solo la última): se elige versión. Cada una pesa varios KiB por la lista de
    // assets, así que el cuerpo va a PSRAM (String grande) y se filtra al interpretarlo.
    static const char kUrl[] = "https://api.github.com/repos/" FW_UPDATE_REPO "/releases?per_page=6";   // ~15 KiB por release (≈90 KiB)
    // Hasta 2 intentos: la primera consulta tras el arranque devolvía a veces un JSON incompleto («respuesta no
    // válida») y la segunda iba bien. El cuerpo se recibe en un búfer propio (BodySink) que cuenta lo recibido y
    // avisa si falla la memoria, en vez de dejar que String lo trunque en silencio.
    std::unique_ptr<FwReleaseList> list(new FwReleaseList());
    bool parsed = false, otro_grupo = false;
    for (int attempt = 1; !parsed; attempt++) {
        BodySink body;
        int code = 0, expected = 0, got = 0;
        {
            WiFiClientSecure client;
            client.setCACert(grupo_cas());
            client.setTimeout(15);
            APP_LOGI("FwUpdate", "Consultando GitHub, intento %d (heap libre %u, mayor bloque %u)", attempt,
                     (unsigned)ESP.getFreeHeap(), (unsigned)ESP.getMaxAllocHeap());
            HTTPClient http;
            http.setTimeout(15000);
            http.setUserAgent("DeyeMonitor/" APP_VERSION);
            if (!http.begin(client, kUrl)) {
                fail("No se pudo iniciar la conexión"); return;
            }
            http.addHeader("Accept", "application/vnd.github+json");
            code = http.GET();
            if (code == 200) {
                expected = http.getSize();            // -1 si va por trozos (chunked)
                if (expected > (int)BodySink::LIMIT) { http.end(); fail("Respuesta de GitHub demasiado grande"); return; }
                got = http.writeToStream(&body);
            } else if (code < 0) {
                char tls[80] = {0};
                const int tls_err = client.lastError(tls, sizeof(tls));
                http.end();
                if (probar_otro_grupo(tls_err, otro_grupo)) { attempt--; continue; }
                fail("Conexión con GitHub fallida: %s%s%s (heap libre %u KiB)", HTTPClient::errorToString(code).c_str(),
                     tls[0] ? " / " : "", tls, (unsigned)(ESP.getFreeHeap() / 1024));
                return;
            }
            http.end();
        }
        if (code == 403 || code == 429) { fail("GitHub limita las consultas; reinténtalo más tarde"); return; }
        if (code == 404)                { fail("No hay ninguna release publicada"); return; }
        if (code != 200)                { fail("GitHub respondió HTTP %d", code); return; }

        parsed = fw_parse_release_list(body.c_str(), FW_ENV_NAME, *list);
        if (!parsed) {
            APP_LOGW("FwUpdate", "Intento %d: %s; recibidos %u B de %d, writeToStream=%d%s, heap libre %u, bloque %u",
                     attempt, list->error, (unsigned)body.size(), expected, got,
                     body.memoryFailed() ? ", SIN MEMORIA para el cuerpo" : "",
                     (unsigned)ESP.getFreeHeap(), (unsigned)ESP.getMaxAllocHeap());
            if (attempt >= 2) {
                fail("%s (recibidos %u de %d B%s)", list->error, (unsigned)body.size(), expected,
                     body.memoryFailed() ? ", sin memoria" : "");
                return;
            }
            vTaskDelay(pdMS_TO_TICKS(1000));
        }
    }

    const int li = fw_list_latest(*list);
    const FwRelease rel = list->rel[li];
    const bool newer = fw_is_newer(APP_VERSION, rel.tag);
    APP_LOGI("FwUpdate", "%d releases; última %s (instalada %s) -> %s", list->n, rel.tag, APP_VERSION,
             newer ? "hay actualización" : "al día");
    Lock l;
    S().list = *list;
    S().rel = rel;
    S().rel_ok = true;
    FwStatus& st = S().st;
    st.n_releases = list->n;
    fw_copy(st.latest, sizeof(st.latest), rel.tag);
    fw_copy(st.notes_url, sizeof(st.notes_url), rel.html_url);
    fw_copy(st.asset, sizeof(st.asset), rel.asset_name);
    st.size = rel.asset_size;
    st.has_digest = rel.has_digest;
    st.state = newer ? FwState::AVAILABLE : FwState::UP_TO_DATE;
}

// ── Escritura en la partición OTA ─────────────────────────────────────────
// Sumidero para HTTPClient::writeToStream(): recibe el cuerpo ya descodificado
// (con o sin chunked), comprueba la cabecera del primer bloque, lo escribe en la
// partición OTA, calcula el SHA-256 y publica el progreso.
namespace {
class UpdateSink : public Stream {
public:
    UpdateSink() : _env(fw_env_marker() + FW_ENV_MARK_PREFIX_LEN) { mbedtls_sha256_init(&_ctx); mbedtls_sha256_starts(&_ctx, 0); }
    ~UpdateSink() { mbedtls_sha256_free(&_ctx); }

    size_t write(const uint8_t* b, size_t n) override {
        if (_failed || n == 0) return _failed ? 0 : n;
        if (_written == 0 && !fw_looks_like_esp_image(b, n)) {
            _failed = true; _why = "El fichero descargado no es una imagen de firmware";
            return 0;
        }
        if (Update.write(const_cast<uint8_t*>(b), n) != n) {
            _failed = true; _why = Update.errorString();
            return 0;
        }
        mbedtls_sha256_update(&_ctx, b, n);
        _env.feed(b, n);
        _model.feed(b, n);
        if (_model.found() > 0 && !fw_model_allows(_model.found(), DATA_MODEL_VERSION)) {
            // Se corta en cuanto aparece la marca: no hace falta descargar el resto de una imagen que no se instalará
            snprintf(_msg, sizeof(_msg), "Modelo de datos %d < %d instalado: no se puede bajar a esa versión",
                     _model.found(), DATA_MODEL_VERSION);
            _failed = true; _why = _msg;
            return 0;
        }
        _written += n;
        S().st.done = _written;          // escritura de 32 bits: no necesita el mutex
        if (_written - _logged >= 262144) {
            _logged = _written;
            APP_LOGI("FwUpdate", "%u bytes, heap libre %u (mín %u)", (unsigned)_written,
                     (unsigned)ESP.getFreeHeap(), (unsigned)ESP.getMinFreeHeap());
        }
#if TUNE_FW_CHUNK_DELAY_MS > 0
        vTaskDelay(pdMS_TO_TICKS(TUNE_FW_CHUNK_DELAY_MS));   // deja que la WiFi vacíe su cola
#endif
        return n;
    }
    size_t write(uint8_t c) override { return write(&c, 1); }
    int available() override { return 0; }
    int read() override { return -1; }
    int peek() override { return -1; }

    bool        failed()  const { return _failed; }
    const char* why()     const { return _why; }
    uint32_t    written() const { return _written; }
    void finish(uint8_t out[32]) { mbedtls_sha256_finish(&_ctx, out); }
    const FwEnvScanner& env() const { return _env; }
    const FwModelScanner& model() const { return _model; }

private:
    mbedtls_sha256_context _ctx;
    FwEnvScanner _env;
    FwModelScanner _model;
    char        _msg[96] = {0};
    uint32_t    _written = 0;
    uint32_t    _logged  = 0;
    bool        _failed  = false;
    const char* _why     = "";
};
}  // namespace

static String url_host(const String& url) {
    int s = url.indexOf("://");
    s = (s < 0) ? 0 : s + 3;
    int e = s;
    while (e < (int)url.length() && url[e] != '/' && url[e] != ':' && url[e] != '?') ++e;
    return url.substring(s, e);
}

// ── Instalación ───────────────────────────────────────────────────────────
static void do_install() {
    FwRelease rel;
    {
        Lock l;
        if (!S().rel_ok) { return; }
        rel = S().rel;
        S().st.state = FwState::DOWNLOADING;
        S().st.error[0] = '\0';
        S().st.done = 0;
        S().st.size = rel.asset_size;
        fw_copy(S().st.target, sizeof(S().st.target), rel.tag);
    }
    // El modelo se lee de la propia marca: así el enlazador no puede descartarla por no estar referenciada
    APP_LOGI("FwUpdate", "Instalando %s (instalada %s, modelo de datos %s)", rel.tag, APP_VERSION,
             fw_model_marker() + FW_MODEL_MARK_PREFIX_LEN);

    if (WiFi.status() != WL_CONNECTED)         { fail("Sin conexión WiFi"); return; }
    TlsGuard tls_guard;
    if (!tls_memory_ok()) return;

    // Congelar el render y esperar a que el hilo LVGL confirme el overlay antes de
    // tocar la flash (mismo protocolo que la subida manual)
    g_ota_request = true;
    uint32_t t0 = millis();
    while (!g_ota_active && millis() - t0 < 2500) vTaskDelay(pdMS_TO_TICKS(10));

    auto abort_install = [&](bool update_started) {
        if (update_started) Update.abort();
        g_ota_cancel = true;               // descongela la UI y retira el overlay
    };

    // Las redirecciones (github.com -> release-assets.githubusercontent.com) se siguen a mano: cada
    // salto abre una conexión nueva, libera la anterior ANTES y solo carga un grupo de
    // raíces. En la Sunton (poca RAM interna) el apretón TLS con todas las raíces cargadas y la
    // conexión previa viva se quedaba sin memoria y se veía como «Certificate verification failed».
    //
    // En las Guition se pide por trozos (Range, TUNE_FW_RANGE_BYTES) sobre la misma conexión: así nunca hay más de
    // un trozo de camino, ocupando RAM interna, mientras se escribe la flash. Con 0 se pide el fichero entero.
    const char* kHdr[] = {"Location", "Content-Range"};
    std::unique_ptr<WiFiClientSecure> client;
    std::unique_ptr<HTTPClient> http;
    // Conecta desde github.com (la dirección final va firmada y caduca) y pide el trozo que empieza en `done`, o el
    // fichero entero si no `trozos`
    auto abrir = [&](uint32_t done, bool trozos) -> int {
        String url = rel.asset_url;
        int code = 0;
        bool otro_grupo = false;
        for (int hop = 0; hop < 4; ++hop) {
            if (http) http->end();
            http.reset(); client.reset();
            client.reset(new WiFiClientSecure());
            client->setCACert(grupo_cas());
            client->setTimeout(20);
            http.reset(new HTTPClient());
            http->setTimeout(20000);
            http->setUserAgent("DeyeMonitor/" APP_VERSION);
            http->setFollowRedirects(HTTPC_DISABLE_FOLLOW_REDIRECTS);
            http->collectHeaders(kHdr, sizeof(kHdr) / sizeof(kHdr[0]));
            APP_LOGI("FwUpdate", "Conectando a %s (heap libre %u, mayor bloque %u)", url_host(url).c_str(),
                     (unsigned)ESP.getFreeHeap(), (unsigned)ESP.getMaxAllocHeap());
            if (!http->begin(*client, url)) {
                return HTTPC_ERROR_NOT_CONNECTED;
            }
            if (trozos) fw_range_request(*http, done, rel.asset_size, TUNE_FW_RANGE_BYTES);
            code = http->GET();
            if (code == 301 || code == 302 || code == 303 || code == 307 || code == 308) {
                url = http->header("Location");
                otro_grupo = false;
                if (url.length()) continue;
            }
            if (code < 0) {
                char e[8];
                if (probar_otro_grupo(client->lastError(e, sizeof(e)), otro_grupo)) { --hop; continue; }
            }
            break;
        }
        return code;
    };

    int code = abrir(0, true);
    if (TUNE_FW_RANGE_BYTES > 0 && code > 0 && code != 200 && code != 206) {
        APP_LOGW("FwUpdate", "HTTP %d al pedir el primer trozo: se descarga entero", code);
        code = abrir(0, false);
    }
    bool por_trozos = TUNE_FW_RANGE_BYTES > 0 && code == 206;
    if (code != 200 && !por_trozos) {
        char tls[80] = {0};
        if (code < 0) client->lastError(tls, sizeof(tls));
        http->end();
        abort_install(false);
        if (code < 0) fail("Descarga fallida: %s%s%s (heap libre %u KiB)", HTTPClient::errorToString(code).c_str(),
                           tls[0] ? " / " : "", tls, (unsigned)(ESP.getFreeHeap() / 1024));
        else          fail("La descarga devolvió HTTP %d", code);
        return;
    }
    const int len = por_trozos ? -1 : http->getSize();
    if (len > 0 && (uint32_t)len != rel.asset_size) {
        http->end(); abort_install(false);
        fail("El tamaño descargado (%d) no coincide con el publicado (%u)", len, (unsigned)rel.asset_size);
        return;
    }
    if (!Update.begin(rel.asset_size)) {
        http->end(); abort_install(false);
        fail("No se puede iniciar la actualización: %s", Update.errorString());
        return;
    }

    UpdateSink sink;
    int w = 0;
    FwRangeResult rr = {FwRangeFail::NONE, code};
    if (por_trozos) {
        APP_LOGI("FwUpdate", "Descarga por trozos de %u B", (unsigned)TUNE_FW_RANGE_BYTES);
        // Corte, dirección caducada (403) o respuesta que no es la pedida: se entra otra vez por github.com
        rr = fw_range_download(http, code, rel.asset_size, TUNE_FW_RANGE_BYTES, TUNE_FW_RANGE_RETRIES, sink,
            [&](uint32_t done) { return abrir(done, true); },
            [&](int fallos, const FwRangeResult& f) {
                APP_LOGW("FwUpdate", "Trozo en %u: fallo %d, HTTP %d, «%s», %d B. Se reanuda (%d de %d)",
                         (unsigned)sink.written(), (int)f.fail, f.code, http->header("Content-Range").c_str(),
                         http->getSize(), fallos, TUNE_FW_RANGE_RETRIES);
                vTaskDelay(pdMS_TO_TICKS(1000 * fallos));
            });
        if (sink.written() == 0 && (rr.fail == FwRangeFail::HTTP || rr.fail == FwRangeFail::RESPUESTA)) {
            APP_LOGW("FwUpdate", "El servidor no sirve trozos (HTTP %d, «%s», %d B): se descarga entero", rr.code,
                     http->header("Content-Range").c_str(), http->getSize());
            rr.code = code = abrir(0, false);
            const int n = http->getSize();
            rr.fail = code < 0 ? FwRangeFail::RED : code != 200 ? FwRangeFail::HTTP
                    : (n > 0 && (uint32_t)n != rel.asset_size) ? FwRangeFail::RESPUESTA : FwRangeFail::NONE;
            por_trozos = rr.fail != FwRangeFail::NONE;
        }
    }
    if (!por_trozos) {
        w = http->writeToStream(&sink);
        if (w < 0) rr.fail = FwRangeFail::RED;
    }
    http->end();
    wifi_rx_pool_log();

    if (sink.failed()) { abort_install(true); fail("%s", sink.why()); return; }
    if (w < 0 || sink.written() != rel.asset_size) {
        abort_install(true);
        char motivo[32];
        if (rr.fail == FwRangeFail::HTTP)           snprintf(motivo, sizeof(motivo), "HTTP %d", rr.code);
        else if (rr.fail == FwRangeFail::RESPUESTA) fw_copy(motivo, sizeof(motivo), "respuesta inesperada");
        else if (rr.code < 0) snprintf(motivo, sizeof(motivo), "%s", HTTPClient::errorToString(rr.code).c_str());
        else                                        fw_copy(motivo, sizeof(motivo), "conexión cortada");
        fail("Descarga incompleta: %s (%u de %u bytes)", motivo, (unsigned)sink.written(), (unsigned)rel.asset_size);
        return;
    }

    // La imagen debe ser de esta placa (el nombre del asset ya lo garantiza; esto lo comprueba en el binario)
    if (sink.env().result() == FwEnvCheck::MISMATCH) {
        abort_install(true);
        fail("El binario descargado es de otra placa (%s)", sink.env().foreign());
        return;
    }
    if (sink.env().result() == FwEnvCheck::NOT_FOUND)
        APP_LOGW("FwUpdate", "El binario no trae marca de placa (firmware anterior a 4.4.2)");

    // Modelo de datos: igual o superior al instalado (sin marca = modelo de referencia). Si fuera inferior
    // ya habría cortado la descarga en write(); esto cubre la imagen SIN marca sobre un modelo más nuevo.
    APP_LOGI("FwUpdate", "Modelo de datos de la imagen: %d%s (instalado %d)", sink.model().effective(),
             sink.model().found() ? "" : " (sin marca)", DATA_MODEL_VERSION);
    if (!fw_model_allows(sink.model().effective(), DATA_MODEL_VERSION)) {
        abort_install(true);
        fail("Modelo de datos %d < %d instalado: no se puede bajar a esa versión",
             sink.model().effective(), DATA_MODEL_VERSION);
        return;
    }

    // Verificar el hash ANTES de activar la imagen
    uint8_t digest[32];
    sink.finish(digest);
    if (rel.has_digest) {
        if (!fw_sha256_equals_hex(digest, rel.sha256)) {
            abort_install(true); fail("El SHA-256 del binario no coincide con el publicado"); return;
        }
    } else {
        APP_LOGW("FwUpdate", "La release no publica SHA-256: solo se confía en TLS");
    }

    if (!Update.end(true)) {     // valida la imagen y la marca como siguiente arranque
        abort_install(false);
        fail("Error al finalizar: %s", Update.errorString());
        return;
    }

    APP_LOGI("FwUpdate", "Instalado %s (%u bytes). Reiniciando.", rel.tag, (unsigned)sink.written());
    set_state(FwState::INSTALLED);
    Store.flush();
    vTaskDelay(pdMS_TO_TICKS(2500));        // da tiempo a que la página muestre el resultado
    ESP.restart();
}

// ── Tareas ────────────────────────────────────────────────────────────────
static void check_task(void*)   { do_check();   S().busy = false; vTaskDelete(nullptr); }
static void install_task(void*) { do_install(); S().busy = false; vTaskDelete(nullptr); }

static bool spawn(TaskFunction_t fn, const char* name) {
    if (S().busy) return false;
    S().busy = true;
    // 16 KiB: handshake TLS + ArduinoJson (mismo orden que la tarea de Telegram)
    if (xTaskCreatePinnedToCore(fn, name, 16384, nullptr, 1, nullptr, 0) != pdPASS) {
        S().busy = false;
        return false;
    }
    return true;
}

bool fw_update_check_async() { return spawn(check_task, "fw_check"); }

bool fw_update_install_async(const char* tag) {
    {
        Lock l;
        // Tras un error de instalación (p. ej. modelo de datos incompatible) la lista sigue vigente: se puede elegir otra
        const FwState s = S().st.state;
        if (!S().rel_ok || (s != FwState::AVAILABLE && s != FwState::UP_TO_DATE && s != FwState::ERROR)) return false;
        if (S().busy) return false;
        const int i = (tag && *tag) ? fw_list_find(S().list, tag) : fw_list_latest(S().list);
        if (i < 0) return false;
        S().rel = S().list.rel[i];
        fw_copy(S().st.target, sizeof(S().st.target), S().rel.tag);
    }
    return spawn(install_task, "fw_install");
}

int fw_update_releases(FwReleaseInfo* out, int max) {
    Lock l;
    const FwVersion cur = fw_parse_version(APP_VERSION);
    int n = 0;
    for (; n < S().list.n && n < max; n++) {
        const FwRelease& r = S().list.rel[n];
        FwReleaseInfo& o = out[n];
        memset(&o, 0, sizeof(o));
        fw_copy(o.tag, sizeof(o.tag), r.tag);
        o.prerelease = r.prerelease;
        o.size = r.asset_size;
        o.has_digest = r.has_digest;
        const int c = (cur.valid) ? fw_compare(fw_parse_version(r.tag), cur) : 1;
        o.cmp = (int8_t)c;
        o.installed = (cur.valid && c == 0);
    }
    return n;
}
