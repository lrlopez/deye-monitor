#pragma once
#include <Arduino.h>
#include <Preferences.h>
#include "solarman.h"
#include "inv_profile.h"

// ── Configuración de red e inversor ──────────────────────────────────────
struct AppConfig {
    char     wifi_ssid[64];
    char     wifi_pass[64];
    char     logger_ip[24];
    uint32_t logger_serial;
    char     mdns_hostname[32];
    uint16_t inv_max_w;    // W  — potencia pico del inversor (default INV_MAX_W_DEF)
    uint16_t grid_max_w;   // W  — potencia máxima de red     (default GRID_MAX_W_DEF)
    uint16_t bat_cap_w;    // Wh — capacidad de la batería a mano (default BAT_CAP_W_DEF)
    bool     bat_cap_auto; // true: usar la capacidad que el inversor tiene configurada (reg. 204, Ah) si se lee
    uint16_t bat_vnom_dv;  // décimas de V — tensión nominal para pasar Ah a Wh (default 512 = 51,2 V)
};

// ── Estado de sesión persistido en NVS ───────────────────────────────────
// Se guarda tras cada poll exitoso. Al arrancar, permite recuperar
// el día y la hora que no se registraron si el ESP32 estaba apagado.
struct SessionState {
    uint32_t last_record_epoch;
    bool     valid;
    bool     solar_active;  // persisted to avoid duplicate alerts after reboot
};

// ── Config de la gráfica ──────────────────────────────────────────────────
struct ChartConfig {
    bool    autoscale;
    uint8_t max_kw;
};

struct BacklightConfig {
    uint8_t  op_pct;              // 10–100, default 100 — brillo mientras se opera
    uint8_t  normal_pct;          // 0–100,  default 70  — brillo diurno en reposo
    uint8_t  reduced_pct;         // 0–100,  default 10  — brillo nocturno en reposo
    bool     inactivity_enabled;  // default true
    uint8_t  inactivity_div10;    // 1–18 (×10 = 10–180 s), default 6
    bool     night_enabled;       // default true
    uint8_t  night_start_h;       // 0–23, default 0
    uint8_t  night_end_h;         // 0–23, default 8
};

// Cuántos días guardamos 
constexpr uint8_t DAILY_HISTORY_SIZE = 90;

struct TelegramConfig {
    char    token[64];
    char    chat_id[32];
    uint8_t batt_threshold;   // % — alerta crítica si SOC < este valor (default 20)
    uint8_t batt_warn;        // % — aviso si SOC < este valor (default 25)
    bool    notify_solar;     // notificar inicio/fin de producción
    bool    notify_grid;      // notificar corte/restauración de red
    bool    notify_logger;    // notificar fallo de comunicación
    bool    notify_report;    // informe diario a las TUNE_DAILY_REPORT_HOUR (DEYE-71; desactivado por defecto)
};

// ── MQTT / Home Assistant (DEYE-30) ───────────────────────────────────────
// Tiempo en la pantalla de inicio y en el reloj (Open-Meteo)
struct WeatherConfig {
    bool  enabled = false;
    float lat = 0, lon = 0;   // 0,0 = sin ubicación
    float kwp = 0;            // potencia pico de los paneles, para la producción prevista; 0 = no mostrarla
    char  place[48] = {};     // localidad elegida en la búsqueda («Vigo, Pontevedra, España»); "" = coordenadas a mano
    uint8_t tilt = 30;        // inclinación de las placas en grados (WX_TILT_DEFAULT)
    int16_t azimuth = 0;      // orientación: 0 = sur, -90 = este, 90 = oeste, 180 = norte (wx_az_deg)
};

struct MqttConfig {
    bool     enabled;
    char     host[64];
    uint16_t port;        // por defecto 1883
    char     user[32];
    char     pass[64];
    char     prefix[32];  // prefijo de los topics propios; por defecto "deye"
    bool     allow_profile;  // HA puede elegir el perfil del inversor (selector); apagado por defecto
};

class StorageManager {
public:
    static StorageManager& instance() {
        static StorageManager s;
        return s;
    }

    // ── Config ────────────────────────────────────────────────────────────
    void      loadConfig(AppConfig& out);
    void      saveConfig(const AppConfig& cfg);
    // Sube después de cada guardado de un ajuste que se pueda cambiar fuera de la pantalla (web, Telegram,
    // redescubrimiento del datalogger). Con ella la pantalla sabe que lo que enseña ya no es lo guardado.
    uint32_t  configVersion() const { return _cfg_ver; }

    // ── Histórico diario ──────────────────────────────────────────────────
    // Añade o sobreescribe el registro del día indicado por timestamp.
    // Uso futuro desde la tarea de red al finalizar cada día.
    void           saveChartConfig(const ChartConfig& cfg);
    ChartConfig    loadChartConfig();

    // ── Configuración Telegram ────────────────────────────────────────────
    void           saveTelegramConfig(const TelegramConfig& cfg);
    TelegramConfig loadTelegramConfig();

    // ── Estado de la sesión ───────────────────────────────────────────────
    void        saveSessionState(const SessionState& s);
    bool        loadSessionState(SessionState& s);
    
    // ── Brillo de la pantalla ─────────────────────────────────────────────
    void            saveBacklightConfig(const BacklightConfig& cfg);
    BacklightConfig loadBacklightConfig();

    // ── Contraseña de administración web ─────────────────────────────────
    void   saveAdminPassword(const char* password);
    String loadAdminPassword();

    // ── Vista del dashboard (DEYE-50): 0 = tarjetas, 1 = flujo de energía ──
    uint8_t loadDashView();
    void    saveDashView(uint8_t view);

    // ── Asistente de primer arranque (DEYE-59) ─────────────────────────────
    // true cuando se completó u omitió (o cuando el equipo ya venía configurado)
    bool    loadWizardDone();
    void    saveWizardDone(bool done);

    // ── MQTT (DEYE-30): sin caché; solo lo lee la tarea MQTT al (re)conectar y la web ──
    MqttConfig loadMqttConfig();
    void       saveMqttConfig(const MqttConfig& cfg);

    // ── Zona horaria (DEYE-74): índice en TZ_PRESETS (tz_presets.h); 0 = España/Europa central ──
    uint8_t loadTimezone();
    void    saveTimezone(uint8_t idx);

    // ── Modo reloj en reposo (DEYE-54): activado por defecto ───────────────
    WeatherConfig loadWeatherConfig();
    void    saveWeatherConfig(const WeatherConfig& c);
    uint32_t weatherConfigVersion() const { return _wx_ver; }   // sube con cada cambio
    bool    loadClockMode();
    void    saveClockMode(bool enabled);

    // ── Permitir cambios en el inversor desde la pantalla Control: apagado por defecto ──
    // Solo se cambia desde la pantalla táctil (no entra en la exportación de configuración de la web).
    bool    loadInvWritable();
    void    saveInvWritable(bool enabled);
    String  loadInvPin();                      // PIN de 4 cifras de la pantalla Control; "" si no hay
    void    saveInvPin(const char* pin);       // "" lo quita

    // Perfiles del inversor (espacio NVS «prof», claves p0..p7, blob de inv_profile.h).
    // state[i]: 0 hueco libre, 1 perfil válido, 2 dañado (CRC o versión). Devuelve cuántos no están libres.
    enum : uint8_t { PROF_EMPTY = 0, PROF_OK = 1, PROF_BAD = 2 };
    int     loadProfiles(InvProfile* out, uint8_t* state);
    bool    saveProfile(int i, const InvProfile& p);
    void    deleteProfile(int i);
    int8_t  loadActiveProfile();               // último perfil aplicado y verificado; -1 si ninguno
    void    saveActiveProfile(int8_t i);
    uint32_t profilesVersion() const { return _prof_ver; }   // sube con cada cambio de perfiles o del activo

    // ── Pistas de uso ya mostradas (DEYE-56): una máscara de bits ──────────
    // Cada pista se enseña una sola vez; el bit lo marca quien la muestra.
    uint8_t loadHints();
    void    saveHints(uint8_t bits);

    // ── LittleFS montado correctamente alguna vez (DEYE-10) ───────────────
    // Distingue "primer arranque" (formatear sin preguntar) de "el sistema de
    // ficheros ya existía y ahora no monta" (no borrar sin confirmación).
    bool loadFsKnownGood();
    void saveFsKnownGood();   // no escribe en NVS si ya estaba marcado

private:
    StorageManager() = default;
private:
    volatile uint32_t _prof_ver = 1;
    volatile uint32_t _wx_ver = 1;
    volatile uint32_t _cfg_ver = 1;
};

// Acceso global
#define Storage StorageManager::instance()
