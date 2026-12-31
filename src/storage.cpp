#include "storage.h"
#include "config.h"   // fallbacks de compilación
#include "tz_presets.h"
#include "bat_capacity.h"
#include "weather_logic.h"

// ── Namespaces NVS ────────────────────────────────────────────────────────
// Preferences::getString() registra un error («nvs_get_str len fail … NOT_FOUND») cada vez que la
// clave no existe aún, y las opcionales (MQTT, Telegram…) no existen hasta que se configuran.
static String nvs_str(Preferences& p, const char* key, const char* def) {
    return p.isKey(key) ? p.getString(key, def) : String(def);
}

static const char* NS_CFG    = "cfg";
static const char* NS_PROF   = "prof";
static const char* NS_HIST_D = "hist_d";
static const char* NS_HIST_H = "hist_h";

// ── Claves config ─────────────────────────────────────────────────────────
static const char* K_SSID    = "ssid";
static const char* K_PASS    = "pass";
static const char* K_LIP     = "lip";
static const char* K_LSERIAL = "lserial";
static const char* K_MDNS    = "mdns_host";

// ── Claves histórico ──────────────────────────────────────────────────────
static const char* K_META    = "meta";
// Los registros se guardan como "rXX" donde XX es el índice (00-89)
// Ejemplo: "r00", "r01", ..., "r89"
static const char* K_SESSION = "session";

// ═════════════════════════════════════════════════════════════════════════
// Config
// ═════════════════════════════════════════════════════════════════════════

static void readConfigNvs(AppConfig& out) {
    Preferences p;
    p.begin(NS_CFG, /*readOnly=*/true);

    // Fallback a los #define de config.h si no hay valor guardado
    String ssid = nvs_str(p, K_SSID,    WIFI_SSID);
    String pass = nvs_str(p, K_PASS,    WIFI_PASS);
    String lip  = nvs_str(p, K_LIP,     LOGGER_IP);
    String mdns = nvs_str(p, K_MDNS,    MDNS_HOSTNAME);
    out.logger_serial = p.getULong(K_LSERIAL, LOGGER_SERIAL);

    ssid.toCharArray(out.wifi_ssid,      sizeof(out.wifi_ssid));
    pass.toCharArray(out.wifi_pass,      sizeof(out.wifi_pass));
    lip.toCharArray(out.logger_ip,       sizeof(out.logger_ip));
    mdns.toCharArray(out.mdns_hostname,  sizeof(out.mdns_hostname));

    out.inv_max_w  = p.getUShort("inv_max_w",  INV_MAX_W_DEF);
    out.grid_max_w = p.getUShort("grid_max_w", GRID_MAX_W_DEF);
    out.bat_cap_w  = p.getUShort("bat_cap_w",  BAT_CAP_W_DEF);
    out.bat_cap_auto = p.getBool("bat_auto",   true);
    out.bat_vnom_dv  = p.getUShort("bat_vnom", BAT_VNOM_DV_DEF);
    if (!bat_vnom_dv_valid(out.bat_vnom_dv)) out.bat_vnom_dv = BAT_VNOM_DV_DEF;

    p.end();
    DBGSERIAL.printf("[NVS] Config cargada: SSID=%s  IP=%s  Serial=%lu  mDNS=%s\n",
                  out.wifi_ssid, out.logger_ip,
                  (unsigned long)out.logger_serial, out.mdns_hostname);
}

static void writeConfigNvs(const AppConfig& cfg) {
    Preferences p;
    p.begin(NS_CFG, /*readOnly=*/false);
    p.putString(K_SSID,    cfg.wifi_ssid);
    p.putString(K_PASS,    cfg.wifi_pass);
    p.putString(K_LIP,     cfg.logger_ip);
    p.putULong(K_LSERIAL,  cfg.logger_serial);
    p.putString(K_MDNS,    cfg.mdns_hostname);
    p.putUShort("inv_max_w",  cfg.inv_max_w);
    p.putUShort("grid_max_w", cfg.grid_max_w);
    p.putUShort("bat_cap_w",  cfg.bat_cap_w);
    p.putBool("bat_auto",     cfg.bat_cap_auto);
    p.putUShort("bat_vnom",   cfg.bat_vnom_dv);
    p.end();
    DBGSERIAL.println("[NVS] Config guardada");
}

// ── Config gráfica ────────────────────────────────────────────────────────
static void writeChartConfigNvs(const ChartConfig& cfg) {
    Preferences p;
    p.begin(NS_CFG, false);
    p.putBool("ch_auto", cfg.autoscale);
    p.putUChar("ch_kw",  cfg.max_kw);
    p.end();
}

static ChartConfig readChartConfigNvs() {
    Preferences p;
    p.begin(NS_CFG, true);
    ChartConfig cfg;
    cfg.autoscale = p.getBool("ch_auto",  CHART_AUTOSCALE_DEF);
    cfg.max_kw    = p.getUChar("ch_kw",   CHART_MAX_KW_DEF);
    p.end();
    return cfg;
}

void StorageManager::saveSessionState(const SessionState& s) {
    Preferences p;
    p.begin(NS_CFG, false);
    p.putBytes(K_SESSION, &s, sizeof(s));
    p.end();
}

bool StorageManager::loadSessionState(SessionState& s) {
    Preferences p;
    p.begin(NS_CFG, true);
    bool ok = (p.getBytesLength(K_SESSION) == sizeof(SessionState));
    if (ok) p.getBytes(K_SESSION, &s, sizeof(s));
    p.end();
    return ok && s.valid;
}

static void writeTelegramConfigNvs(const TelegramConfig& cfg) {
    Preferences p;
    p.begin(NS_CFG, false);
    p.putString("tg_token",  cfg.token);
    p.putString("tg_chatid", cfg.chat_id);
    p.putUChar("tg_batt",    cfg.batt_threshold);
    p.putUChar("tg_bwarn",   cfg.batt_warn);
    p.putBool("tg_solar",    cfg.notify_solar);
    p.putBool("tg_grid",     cfg.notify_grid);
    p.putBool("tg_logger",   cfg.notify_logger);
    p.putBool("tg_report",   cfg.notify_report);
    p.end();
}

static TelegramConfig readTelegramConfigNvs() {
    TelegramConfig cfg{};
    Preferences p;
    p.begin(NS_CFG, true);
    String tok = nvs_str(p, "tg_token",  "");
    String cid = nvs_str(p, "tg_chatid", "");
    tok.toCharArray(cfg.token,   sizeof(cfg.token)   - 1);
    cid.toCharArray(cfg.chat_id, sizeof(cfg.chat_id) - 1);
    cfg.batt_threshold = p.getUChar("tg_batt",  20);
    cfg.batt_warn      = p.getUChar("tg_bwarn", 25);
    cfg.notify_solar   = p.getBool("tg_solar",  true);
    cfg.notify_grid    = p.getBool("tg_grid",   true);
    cfg.notify_logger  = p.getBool("tg_logger", true);
    cfg.notify_report  = p.getBool("tg_report", false);
    p.end();
    return cfg;
}

static void writeBacklightConfigNvs(const BacklightConfig& cfg) {
    Preferences p; p.begin(NS_CFG, false);
    p.putUChar("bl_op",    cfg.op_pct);
    p.putUChar("bl_norm",   cfg.normal_pct);
    p.putUChar("bl_red",    cfg.reduced_pct);
    p.putBool ("bl_inact",  cfg.inactivity_enabled);
    p.putUChar("bl_isecs",  cfg.inactivity_div10);
    p.putBool ("bl_night",  cfg.night_enabled);
    p.putUChar("bl_nstart", cfg.night_start_h);
    p.putUChar("bl_nend",   cfg.night_end_h);
    p.end();
}

static BacklightConfig readBacklightConfigNvs() {
    BacklightConfig cfg{};
    Preferences p; p.begin(NS_CFG, true);
    cfg.op_pct             = p.getUChar("bl_op",    100);
    cfg.normal_pct         = p.getUChar("bl_norm",   70);
    cfg.reduced_pct        = p.getUChar("bl_red",    10);
    cfg.inactivity_enabled = p.getBool ("bl_inact",  true);
    cfg.inactivity_div10   = p.getUChar("bl_isecs",  6);
    cfg.night_enabled      = p.getBool ("bl_night",  true);
    cfg.night_start_h      = p.getUChar("bl_nstart", 0);
    cfg.night_end_h        = p.getUChar("bl_nend",   8);
    p.end();
    return cfg;
}

static void writeAdminPasswordNvs(const char* password) {
    Preferences p;
    p.begin(NS_CFG, false);
    p.putString("web_pass", password);
    p.end();
}

static String readAdminPasswordNvs() {
    Preferences p;
    p.begin(NS_CFG, true);
    String s = nvs_str(p, "web_pass", "");
    p.end();
    return s;
}

uint8_t StorageManager::loadDashView() {
    Preferences p;
    p.begin(NS_CFG, true);
    uint8_t v = p.getUChar("dash_view", 0);
    p.end();
    return v > 1 ? 0 : v;
}

void StorageManager::saveDashView(uint8_t view) {
    if (loadDashView() == view) return;       // no gastar ciclos de NVS si no cambia
    Preferences p;
    p.begin(NS_CFG, false);
    p.putUChar("dash_view", view);
    p.end();
}

bool StorageManager::loadWizardDone() {
    Preferences p;
    p.begin(NS_CFG, true);
    bool v = p.getBool("wiz_done", false);
    p.end();
    return v;
}

void StorageManager::saveWizardDone(bool done) {
    if (loadWizardDone() == done) return;
    Preferences p;
    p.begin(NS_CFG, false);
    p.putBool("wiz_done", done);
    p.end();
}

MqttConfig StorageManager::loadMqttConfig() {
    MqttConfig c{};
    Preferences p;
    p.begin(NS_CFG, true);
    c.enabled = p.getBool("mq_on", false);
    nvs_str(p, "mq_host", "").toCharArray(c.host,   sizeof(c.host)   - 1);
    c.port    = p.getUShort("mq_port", 1883);
    nvs_str(p, "mq_user", "").toCharArray(c.user,   sizeof(c.user)   - 1);
    nvs_str(p, "mq_pass", "").toCharArray(c.pass,   sizeof(c.pass)   - 1);
    nvs_str(p, "mq_pref", "deye").toCharArray(c.prefix, sizeof(c.prefix) - 1);
    c.allow_profile = p.getBool("mq_prof", false);
    p.end();
    if (c.port == 0) c.port = 1883;
    if (!c.prefix[0]) strcpy(c.prefix, "deye");
    return c;
}

void StorageManager::saveMqttConfig(const MqttConfig& c) {
    Preferences p;
    p.begin(NS_CFG, false);
    p.putBool("mq_on", c.enabled);
    p.putString("mq_host", c.host);
    p.putUShort("mq_port", c.port);
    p.putString("mq_user", c.user);
    p.putString("mq_pass", c.pass);
    p.putString("mq_pref", c.prefix);
    p.putBool("mq_prof", c.allow_profile);
    p.end();
    _cfg_ver++;
}

uint8_t StorageManager::loadTimezone() {
    Preferences p;
    p.begin(NS_CFG, true);
    uint8_t v = p.getUChar("tz_idx", 0);
    p.end();
    return (uint8_t)tz_clamp_index(v);
}

void StorageManager::saveTimezone(uint8_t idx) {
    if (loadTimezone() == idx) return;
    Preferences p;
    p.begin(NS_CFG, false);
    p.putUChar("tz_idx", idx);
    p.end();
}

WeatherConfig StorageManager::loadWeatherConfig() {
    WeatherConfig c;
    Preferences p;
    p.begin(NS_CFG, true);
    c.enabled = p.getBool("wx_on", false);
    c.lat     = p.getFloat("wx_lat", 0);
    c.lon     = p.getFloat("wx_lon", 0);
    c.kwp     = p.getFloat("wx_kwp", 0);
    c.tilt    = p.getUChar("wx_tilt", WX_TILT_DEFAULT);
    if (c.tilt > 90) c.tilt = WX_TILT_DEFAULT;
    c.azimuth = (int16_t)wx_az_deg(wx_az_index(p.getShort("wx_az", 0)));
    strlcpy(c.place, nvs_str(p, "wx_place", "").c_str(), sizeof(c.place));
    if (!wx_place_valid(c.place)) c.place[0] = '\0';   // basura de una copia de la 4.12.0: quedan las coordenadas
    p.end();
    return c;
}

void StorageManager::saveWeatherConfig(const WeatherConfig& c) {
    const WeatherConfig o = loadWeatherConfig();
    if (o.enabled == c.enabled && o.lat == c.lat && o.lon == c.lon && o.kwp == c.kwp &&
        o.tilt == c.tilt && o.azimuth == c.azimuth &&
        !strcmp(o.place, c.place)) return;
    Preferences p;
    p.begin(NS_CFG, false);
    p.putBool("wx_on", c.enabled);
    p.putFloat("wx_lat", c.lat);
    p.putFloat("wx_lon", c.lon);
    p.putFloat("wx_kwp", c.kwp);
    p.putUChar("wx_tilt", c.tilt);
    p.putShort("wx_az", c.azimuth);
    if (c.place[0]) p.putString("wx_place", c.place); else p.remove("wx_place");
    p.end();
    _wx_ver++;
    _cfg_ver++;
}

bool StorageManager::loadClockMode() {
    Preferences p;
    p.begin(NS_CFG, true);
    bool v = p.getBool("ui_clock", true);
    p.end();
    return v;
}

void StorageManager::saveClockMode(bool enabled) {
    if (loadClockMode() == enabled) return;
    Preferences p;
    p.begin(NS_CFG, false);
    p.putBool("ui_clock", enabled);
    p.end();
    _cfg_ver++;
}

bool StorageManager::loadInvWritable() {
    Preferences p;
    p.begin(NS_CFG, true);
    bool v = p.getBool("inv_wr", false);
    p.end();
    return v;
}

void StorageManager::saveInvWritable(bool enabled) {
    if (loadInvWritable() == enabled) return;
    Preferences p;
    p.begin(NS_CFG, false);
    p.putBool("inv_wr", enabled);
    p.end();
}

String StorageManager::loadInvPin() {
    Preferences p;
    p.begin(NS_CFG, true);
    String v = nvs_str(p, "inv_pin", "");
    p.end();
    return v;
}

void StorageManager::saveInvPin(const char* pin) {
    if (loadInvPin() == pin) return;
    Preferences p;
    p.begin(NS_CFG, false);
    if (pin && *pin) p.putString("inv_pin", pin);
    else if (p.isKey("inv_pin")) p.remove("inv_pin");
    p.end();
}

// ── Perfiles del inversor ─────────────────────────────────────────────────
// Se abre en escritura también para leer: en solo lectura, un espacio aún no creado registra un error.
int StorageManager::loadProfiles(InvProfile* out, uint8_t* state) {
    Preferences p;
    int n = 0;
    const bool open = p.begin(NS_PROF, false);
    for (int i = 0; i < INV_PROF_MAX; i++) {
        out[i] = InvProfile();
        state[i] = PROF_EMPTY;
        if (!open) continue;
        char key[4]; snprintf(key, sizeof(key), "p%d", i);
        if (!p.isKey(key)) continue;
        uint8_t b[INV_PROF_BLOB];
        const size_t len = p.getBytesLength(key);
        // v2 (INV_PROF_BLOB) o v1 (INV_PROF_BLOB_V1, sin el límite de importación)
        const bool ok = (len == sizeof(b) || len == (size_t)INV_PROF_BLOB_V1) && p.getBytes(key, b, len) == len &&
                        inv_profile_decode(b, (int)len, out[i]);
        state[i] = ok ? PROF_OK : PROF_BAD;
        n++;
    }
    if (open) p.end();
    return n;
}

bool StorageManager::saveProfile(int i, const InvProfile& prof) {
    if (i < 0 || i >= INV_PROF_MAX) return false;
    uint8_t b[INV_PROF_BLOB];
    const int sz = inv_profile_encode(prof, b, sizeof(b));
    if (!sz) return false;
    Preferences p;
    if (!p.begin(NS_PROF, false)) return false;
    char key[4]; snprintf(key, sizeof(key), "p%d", i);
    const bool ok = p.putBytes(key, b, (size_t)sz) == (size_t)sz;
    p.end();
    _prof_ver++;
    return ok;
}

void StorageManager::deleteProfile(int i) {
    if (i < 0 || i >= INV_PROF_MAX) return;
    Preferences p;
    if (!p.begin(NS_PROF, false)) return;
    char key[4]; snprintf(key, sizeof(key), "p%d", i);
    if (p.isKey(key)) p.remove(key);
    if (p.getChar("active", -1) == i) p.remove("active");
    p.end();
    _prof_ver++;
}

int8_t StorageManager::loadActiveProfile() {
    Preferences p;
    if (!p.begin(NS_PROF, false)) return -1;
    const int8_t v = p.isKey("active") ? p.getChar("active", -1) : -1;
    p.end();
    return v;
}

void StorageManager::saveActiveProfile(int8_t i) {
    if (loadActiveProfile() == i) return;
    Preferences p;
    if (!p.begin(NS_PROF, false)) return;
    if (i < 0) { if (p.isKey("active")) p.remove("active"); }
    else       p.putChar("active", i);
    p.end();
    _prof_ver++;
}

uint8_t StorageManager::loadHints() {
    Preferences p;
    p.begin(NS_CFG, true);
    uint8_t v = p.getUChar("ui_hints", 0);
    p.end();
    return v;
}

void StorageManager::saveHints(uint8_t bits) {
    if (loadHints() == bits) return;
    Preferences p;
    p.begin(NS_CFG, false);
    p.putUChar("ui_hints", bits);
    p.end();
}

bool StorageManager::loadFsKnownGood() {
    Preferences p;
    p.begin(NS_CFG, true);
    bool ok = p.getBool("fs_ok", false);
    p.end();
    return ok;
}

void StorageManager::saveFsKnownGood() {
    if (loadFsKnownGood()) return;
    Preferences p;
    p.begin(NS_CFG, false);
    p.putBool("fs_ok", true);
    p.end();
}

// ═════════════════════════════════════════════════════════════════════════
// Caché en RAM de la configuración (DEYE-43, DEYE-22)
// ═════════════════════════════════════════════════════════════════════════
// Antes cada loadXxx() abría Preferences y leía NVS: la tarea de red recargaba
// la config de Telegram cada 60 s y cada petición web protegida releía la
// contraseña. Ahora la primera lectura puebla la caché y las siguientes
// devuelven una copia desde RAM. Cualquier save* la invalida; la siguiente
// lectura vuelve a NVS, así la caché nunca difiere de lo realmente guardado
// (p.ej. cadenas truncadas al guardar). Se llama desde varias tareas
// (red, Telegram, web, LVGL), de ahí el mutex.
namespace {
struct ConfigCache {
    SemaphoreHandle_t mtx;
    bool cfg_ok = false, chart_ok = false, tg_ok = false, bl_ok = false, pw_ok = false;
    AppConfig       cfg{};
    ChartConfig     chart{};
    TelegramConfig  tg{};
    BacklightConfig bl{};
    String          pw;
    ConfigCache() : mtx(xSemaphoreCreateMutex()) {}
};
ConfigCache& cache() { static ConfigCache c; return c; }   // inicialización thread-safe (C++11)

struct CacheLock {
    CacheLock()  { xSemaphoreTake(cache().mtx, portMAX_DELAY); }
    ~CacheLock() { xSemaphoreGive(cache().mtx); }
};
}  // namespace

void StorageManager::loadConfig(AppConfig& out) {
    CacheLock l; ConfigCache& c = cache();
    if (!c.cfg_ok) { readConfigNvs(c.cfg); c.cfg_ok = true; }
    out = c.cfg;
}
void StorageManager::saveConfig(const AppConfig& cfg) {
    CacheLock l; writeConfigNvs(cfg); cache().cfg_ok = false; _cfg_ver++;
}

ChartConfig StorageManager::loadChartConfig() {
    CacheLock l; ConfigCache& c = cache();
    if (!c.chart_ok) { c.chart = readChartConfigNvs(); c.chart_ok = true; }
    return c.chart;
}
void StorageManager::saveChartConfig(const ChartConfig& cfg) {
    CacheLock l; writeChartConfigNvs(cfg); cache().chart_ok = false; _cfg_ver++;
}

TelegramConfig StorageManager::loadTelegramConfig() {
    CacheLock l; ConfigCache& c = cache();
    if (!c.tg_ok) { c.tg = readTelegramConfigNvs(); c.tg_ok = true; }
    return c.tg;
}
void StorageManager::saveTelegramConfig(const TelegramConfig& cfg) {
    CacheLock l; writeTelegramConfigNvs(cfg); cache().tg_ok = false; _cfg_ver++;
}

BacklightConfig StorageManager::loadBacklightConfig() {
    CacheLock l; ConfigCache& c = cache();
    if (!c.bl_ok) { c.bl = readBacklightConfigNvs(); c.bl_ok = true; }
    return c.bl;
}
void StorageManager::saveBacklightConfig(const BacklightConfig& cfg) {
    CacheLock l; writeBacklightConfigNvs(cfg); cache().bl_ok = false; _cfg_ver++;
}

String StorageManager::loadAdminPassword() {
    CacheLock l; ConfigCache& c = cache();
    if (!c.pw_ok) { c.pw = readAdminPasswordNvs(); c.pw_ok = true; }
    return c.pw;
}
void StorageManager::saveAdminPassword(const char* password) {
    CacheLock l; writeAdminPasswordNvs(password); cache().pw_ok = false;
}