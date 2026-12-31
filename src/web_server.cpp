#include <WebServer.h>
#include <Update.h>
#include <WiFi.h>
#include <LittleFS.h>
#include <time.h>
#include <ArduinoJson.h>
#include "web_server.h"
#include "config.h"
#include "storage.h"
#include "control_screen.h"
#include "data_store.h"
#include "psram_cache.h"
#include "web_assets_chartjs.h"
#include "web_alerts.h"
#include "fw_update.h"
#include "fw_env_marker.h"
#include "clock_mode.h"
#include "weather_logic.h"
#include "input_validators.h"
#include "weather.h"
#include "indoor_sensor.h"
#include "battery_estimate.h"
#include "bat_capacity.h"
#include "mqtt_client.h"
#include "mqtt_ha.h"
#include "time_utils.h"
#include "inv_remote.h"
#include "data_age.h"
#include "app_state.h"
#include "backlight.h"
#include "telegram.h"

extern uint32_t      g_uptime_start;   // main.cpp: millis() en el arranque
extern uint32_t      g_energy_ms;      // main.cpp: millis() de la última lectura buena (bajo el mutex de los datos)
extern volatile uint32_t g_batt_eta;   // main.cpp: autonomía estimada de la batería (DEYE-33)
extern volatile uint16_t g_batt_cap_ah;   // main.cpp: capacidad configurada en el inversor (reg. 204, Ah; 0 = sin leer)
extern volatile uint32_t g_batt_cap_wh;   // main.cpp: capacidad efectiva en uso (Wh)
extern volatile uint32_t g_ota_up_done, g_ota_up_total;   // main.cpp: avance de la subida manual
extern volatile bool g_ota_cancel;   // main.cpp: retira el overlay OTA si la actualización falla

// Con Content-Length desconocido, un trozo vacío ("0\r\n\r\n") es el final de la respuesta: un
// sendContent("") con un ajuste sin valor cortaba la página ahí (/admin sin localidad en Tiempo).
// Aquí los trozos vacíos se ignoran; el cierre lo envía la librería al terminar cada petición.
class PageServer : public WebServer {
public:
    using WebServer::WebServer;
    void sendContent(const String& s) { if (s.length()) WebServer::sendContent(s); }
    void sendContent(const char* p, size_t n) { if (n) WebServer::sendContent(p, n); }
};

static PageServer         server(80);
static SemaphoreHandle_t  s_mutex   = nullptr;
static const EnergyData*  s_energy  = nullptr;
static const DailyStats*  s_daily   = nullptr;
static bool               s_ota_authed = false;
static bool               s_ota_started = false;   // la subida en curso ha abierto Update (si no, no se toca: puede ser de otra)

// ─────────────────────────────────────────────────────────────────────────────
// Rate-limit de autenticación — contador global (dispositivo de un solo
// admin en LAN, no hace falta trackear por IP) con backoff exponencial:
// a partir del 3er fallo consecutivo, cada fallo adicional dobla la espera
// hasta un máximo de 5 minutos. Se resetea con un login correcto. No
// persiste entre reinicios — un reinicio ya requiere acceso físico u OTA.
// ─────────────────────────────────────────────────────────────────────────────
static uint8_t  s_auth_fail_count    = 0;
static uint32_t s_auth_lockout_until = 0;

static uint32_t auth_lockout_duration_ms(uint8_t fails) {
    if (fails < 3) return 0;
    uint32_t secs = 1UL << min((int)(fails - 3), 8);   // 1,2,4,...,256 s
    if (secs > 300) secs = 300;                        // tope 5 min
    return secs * 1000UL;
}

static bool auth_is_locked_out() {
    return s_auth_lockout_until != 0 && millis() < s_auth_lockout_until;
}

static void auth_record_failure() {
    if (s_auth_fail_count < 255) s_auth_fail_count++;
    uint32_t dur = auth_lockout_duration_ms(s_auth_fail_count);
    if (dur > 0) s_auth_lockout_until = millis() + dur;
}

static void auth_record_success() {
    s_auth_fail_count    = 0;
    s_auth_lockout_until = 0;
}

static bool auth_send_lockout_response() {
    uint32_t remaining_s = (s_auth_lockout_until - millis() + 999) / 1000;
    char buf[16]; snprintf(buf, sizeof(buf), "%lu", (unsigned long)remaining_s);
    server.sendHeader("Retry-After", buf);
    server.send(429, "text/plain",
        "Demasiados intentos fallidos. Espera " + String(buf) + " s e inténtalo de nuevo.");
    return false;
}

// ─────────────────────────────────────────────────────────────────────────────
// Auth helper – devuelve true si el acceso está permitido.
// Exige HTTP Basic Auth con usuario "admin". Si no hay contraseña en NVS el
// acceso se DENIEGA (403) hasta que se defina desde la pantalla táctil.
// ─────────────────────────────────────────────────────────────────────────────
static bool admin_password_missing() {
    return Storage.loadAdminPassword().isEmpty();
}

// DEYE-20: sin contraseña de administración las rutas sensibles (config, OTA,
// importar/borrar datos, reinicio) quedan bloqueadas en vez de abiertas.
// La contraseña solo puede crearse desde la pantalla táctil (Config → Acceso web).
static void send_password_required_response() {
    server.send(403, "text/plain; charset=utf-8",
        "Acceso bloqueado: no hay contraseña de administración.\n"
        "Defínela desde la pantalla táctil (Config > Acceso web) y recarga.");
}

// Respuesta de denegación coherente: 403 informativo si no hay contraseña
// (un prompt de Basic Auth no serviría de nada), 401 en caso contrario.
static void send_auth_denied_response() {
    if (admin_password_missing()) {
        send_password_required_response();
        return;
    }
    server.requestAuthentication(BASIC_AUTH, "Deye Admin",
        "Acceso restringido. Configure la contraseña desde la pantalla táctil.");
}

static bool check_auth() {
    String pw = Storage.loadAdminPassword();
    if (pw.isEmpty()) {
        send_password_required_response();
        return false;
    }
    if (auth_is_locked_out()) return auth_send_lockout_response();
    if (server.authenticate("admin", pw.c_str())) {
        auth_record_success();
        return true;
    }
    auth_record_failure();
    server.requestAuthentication(BASIC_AUTH, "Deye Admin",
        "Acceso restringido. Configure la contraseña desde la pantalla táctil.");
    return false;
}

// ─────────────────────────────────────────────────────────────────────────────
// Mitigación CSRF — HTTP Basic Auth no protege por sí solo: el navegador
// reenvía las credenciales cacheadas también en peticiones disparadas desde
// OTRA web (p.ej. un <form> oculto apuntando a /update). Si el navegador
// indica Origin o Referer, deben apuntar a este mismo dispositivo. Las
// peticiones sin ninguno de los dos (curl, scripts) se permiten — no pueden
// llevar credenciales cacheadas de un navegador ajenas a quien las envía.
// ─────────────────────────────────────────────────────────────────────────────
static bool same_origin_request() {
    String host = server.hostHeader();
    if (host.isEmpty()) return true;   // sin Host no podemos comparar

    String origin = server.header("Origin");
    if (origin.length() > 0) return origin.indexOf(host) >= 0;

    String referer = server.header("Referer");
    if (referer.length() > 0) return referer.indexOf(host) >= 0;

    return true;
}

static bool check_same_origin() {
    if (same_origin_request()) return true;
    DBGSERIAL.println("[Web] Petición rechazada: Origin/Referer no coincide (posible CSRF)");
    server.send(403, "text/plain", "Forbidden: cross-origin request");
    return false;
}

void webserver_set_data(SemaphoreHandle_t mutex,
                        const EnergyData* energy,
                        const DailyStats* daily) {
    s_mutex  = mutex;
    s_energy = energy;
    s_daily  = daily;
}

// ═════════════════════════════════════════════════════════════════════════
// Ruta GET /   →  Dashboard con 4 indicadores de arco SVG (estilo pantalla)
// ═════════════════════════════════════════════════════════════════════════
static const char* s_req_tag = "?";   // ruta de la petición en curso, para el diagnóstico de RAM (DEYE-80)
static IPAddress   s_req_ip;          // quién la hizo (para saber si es el navegador de alguien o un cliente automático)
static char        s_req_args[64];    // parámetros de la consulta, recortados
#define REQ_TAG() do { s_req_tag = __func__; s_req_ip = server.client().remoteIP(); \
                       String _a; for (int _i = 0; _i < server.args() && _a.length() < 60; _i++) \
                           _a += server.argName(_i) + "=" + server.arg(_i) + " "; \
                       snprintf(s_req_args, sizeof(s_req_args), "%s", _a.c_str()); } while (0)

static void handle_root() {
    REQ_TAG();
    AppConfig cfg{}; Storage.loadConfig(cfg);

    server.setContentLength(CONTENT_LENGTH_UNKNOWN);
    server.sendHeader("Content-Type", "text/html; charset=utf-8");
    server.send(200);

    // ── HEAD + CSS ────────────────────────────────────────────────────────
    server.sendContent(R"=EOF=(<!DOCTYPE html><html lang="es"><head>
<meta charset="UTF-8">
<meta name="viewport" content="width=device-width,initial-scale=1">
<title>Deye Monitor</title>
<style>
:root{--bg:#0d1117;--card:#161b22;--bd:#21262d;--accent:#4a9eff;
      --ok:#2ecc71;--warn:#f5c518;--err:#e74c3c;--muted:#6e7681;--wh:#eaeaea}
*{box-sizing:border-box;margin:0;padding:0}
body{background:var(--bg);color:var(--wh);font-family:system-ui,sans-serif;
     padding-bottom:8px}
/* Barra superior */
#topbar{background:var(--card);border-bottom:1px solid var(--bd);
        padding:5px 12px;display:flex;align-items:center;
        justify-content:space-between;font-size:.78rem;gap:8px}
#tb-clock{font-variant-numeric:tabular-nums}
#tb-ac{font-size:.95rem;font-weight:700}
.dot{display:inline-block;width:7px;height:7px;border-radius:50%;
     background:var(--muted);margin-right:4px;vertical-align:middle;
     transition:background .3s}
/* Tarjetas 2×2 — layout vertical */
.cards{display:grid;grid-template-columns:1fr 1fr;gap:8px;padding:8px}
.card{background:var(--card);border:1px solid var(--bd);border-radius:10px;
      display:flex;flex-direction:column;align-items:center;
      padding:8px 8px 10px;gap:4px;min-width:0;overflow:hidden}
.ct{font-size:.6rem;text-transform:uppercase;letter-spacing:.07em;
    color:var(--muted);align-self:flex-start}
.aw{width:calc(50vw - 28px);height:calc(50vw - 28px);max-width:150px;max-height:150px}
.aw svg{display:block;width:100%;height:100%}
.csub{font-size:.65rem;color:var(--muted);text-align:center;
      white-space:nowrap;overflow:hidden;text-overflow:ellipsis;width:100%}
@media(min-width:700px){
  .cards{grid-template-columns:repeat(4,1fr)}
  .aw{width:calc(25vw - 28px);height:calc(25vw - 28px);max-width:220px;max-height:220px}
}
/* Sección diaria */
hr{border:none;border-top:1px solid var(--bd);margin:0 8px}
.dw{padding:10px 8px 4px}
.dw h2{font-size:.7rem;text-transform:uppercase;letter-spacing:.07em;
        color:var(--muted);text-align:center;margin-bottom:8px}
/* «Hoy» ocupa todo el ancho, igual que las tarjetas: los tres KPI y los dos donuts se reparten el
   espacio (antes tenían un ancho máximo y quedaban centrados con hueco a los lados). */
.kpis{display:grid;grid-template-columns:repeat(3,1fr);gap:8px;margin-bottom:10px}
.kpi{text-align:center;min-width:0}
.kpi-v{font-size:1.2rem;font-weight:700}
.kpi-l{font-size:.58rem;text-transform:uppercase;letter-spacing:.06em;color:var(--muted)}
.donut-row{display:flex;gap:8px;flex-wrap:wrap}
.donut-box{display:flex;flex-direction:column;align-items:center;gap:4px;
           flex:1 1 140px;min-width:0}
.donut-box svg{display:block;width:100%;max-width:220px;height:auto}
.donut-box h3{font-size:.68rem;text-transform:uppercase;
              letter-spacing:.06em;color:var(--muted)}
.leg{display:grid;grid-template-columns:1fr 1fr;gap:2px 8px;
     margin-top:4px;font-size:.67rem;width:100%;max-width:240px}
.li{display:flex;align-items:center;gap:4px}
.ld{width:7px;height:7px;border-radius:2px;flex-shrink:0}
footer{text-align:center;color:var(--muted);font-size:.7rem;
       padding:10px 8px;border-top:1px solid var(--bd);margin-top:6px}
footer a{color:var(--accent);text-decoration:none}
</style>
<link rel="manifest" href="/manifest.json">
<meta name="theme-color" content="#0d1117">
<meta name="apple-mobile-web-app-capable" content="yes">
<meta name="apple-mobile-web-app-status-bar-style" content="black-translucent">
<link rel="apple-touch-icon" href="/icon.svg">
</head><body>)=EOF=");

    // ── BARRA SUPERIOR ────────────────────────────────────────────────────
    server.sendContent(R"=EOF=(
<div id="topbar">
  <span id="tb-clock">--:--:--</span>
  <a href="#" id="tb-wx" title="Previsi&oacute;n de hoy y ma&ntilde;ana" style="display:none;
     color:var(--wh);text-decoration:none;font-size:.85rem"></a>
  <span id="tb-in" title="Temperatura y humedad interiores" style="display:none;font-size:.85rem"></span>
  <span>&#9889;&thinsp;<span id="tb-ac" style="color:var(--muted)">--%</span>
    <span style="font-size:.62rem;color:var(--muted)">autocon.</span></span>
  <a href="#" id="tb-notif" title="Notificaciones del navegador" style="display:none;
     color:var(--muted);text-decoration:none;font-size:.85rem">&#128276;</a>
  <span><span class="dot" id="tb-dot"></span><span id="tb-txt" style="color:var(--muted)">--</span></span>
</div>
<div id="wx-pop" style="display:none;background:var(--card);border-bottom:1px solid var(--bd);
     padding:8px 12px;font-size:.8rem"></div>)=EOF=");

    // ── TARJETAS 2×2 ─────────────────────────────────────────────────────
    // Geometría: r=52, cx=cy=60, viewBox 120×120
    //   C    = 2π×52 = 326.73
    //   ARC  = 0.75×C = 245.05  (270°)
    //   GAP  = 81.68
    //   THIRD = ARC/3 = 81.68   (franjas batería)
    //   transform="rotate(135 60 60)" → arranca a las 7 en punto
    server.sendContent(R"=EOF=(
<div class="cards">

<!-- ☀ Solar -->
<div class="card">
  <div class="ct">&#9728; Solar</div>
  <div class="aw"><svg viewBox="0 0 120 120">
    <circle cx="60" cy="60" r="52" fill="none" stroke="#21262d" stroke-width="10"
      stroke-dasharray="245.05 81.68" stroke-linecap="butt" transform="rotate(135 60 60)"/>
    <circle id="a-pv" cx="60" cy="60" r="52" fill="none" stroke="#f5c518" stroke-width="10"
      stroke-dasharray="0 326.73" stroke-linecap="butt" transform="rotate(135 60 60)"
      style="transition:stroke-dasharray .5s"/>
    <text x="60" y="55" text-anchor="middle" fill="#eaeaea" font-size="20" font-weight="700"
      font-family="system-ui" id="a-pv-t">--</text>
    <text x="60" y="72" text-anchor="middle" fill="#eaeaea" font-size="12"
      font-family="system-ui">W</text>
  </svg></div>
  <div class="csub" id="pv-sub">PV1: -- &nbsp; PV2: --</div>
</div>

<!-- ⇄ Red (bipolar: azul=importar / verde=exportar) -->
<div class="card">
  <div class="ct">&#8644; Red</div>
  <div class="aw"><svg viewBox="0 0 120 120">
    <circle cx="60" cy="60" r="52" fill="none" stroke="#21262d" stroke-width="10"
      stroke-dasharray="245.05 81.68" stroke-linecap="butt" transform="rotate(135 60 60)"/>
    <circle id="a-gimp" cx="60" cy="60" r="52" fill="none" stroke="#4a9eff" stroke-width="10"
      stroke-dasharray="0 326.73" stroke-linecap="butt" transform="rotate(135 60 60)"
      style="transition:stroke-dasharray .5s,stroke-dashoffset .5s"/>
    <circle id="a-gexp" cx="60" cy="60" r="52" fill="none" stroke="#2ecc71" stroke-width="10"
      stroke-dasharray="0 326.73" stroke-linecap="butt" transform="rotate(135 60 60)"
      style="transition:stroke-dasharray .5s,stroke-dashoffset .5s"/>
    <text x="60" y="55" text-anchor="middle" fill="#eaeaea" font-size="20" font-weight="700"
      font-family="system-ui" id="a-gv-t">--</text>
    <text x="60" y="72" text-anchor="middle" fill="#eaeaea" font-size="12"
      font-family="system-ui" id="a-gu-t">W</text>
  </svg></div>
  <div class="csub" id="grid-sub">--</div>
</div>

<!-- 🔋 Batería (degradado multi-segmento rojo→amarillo→verde + máscara gris) -->
<div class="card">
  <div class="ct">&#128267; Bater&iacute;a</div>
  <div class="aw"><svg viewBox="0 0 120 120">
)=EOF=");

    // ── Degradado batería: 24 segmentos rojo→amarillo→verde ──────────────────
    // Un linearGradient SVG no funciona en arcos de 270° (no monótono en 2D).
    // Se generan N segmentos de arco, cada uno con su color interpolado.
    {
        static const int   N       = 24;
        static const float SEG_LEN = 245.05f / N;   // ~10.21 px por segmento
        static const float GAP     = 326.73f - SEG_LEN;
        char sb[220];
        for (int i = 0; i < N; i++) {
            float t = (float)i / (N - 1);           // 0.0 → 1.0 a lo largo del arco
            uint8_t r, g, b;
            if (t <= 0.5f) {
                float u = t * 2.0f;                 // rojo → amarillo
                r = (uint8_t)(231 + (245 - 231) * u + 0.5f);
                g = (uint8_t)( 76 + (197 -  76) * u + 0.5f);
                b = (uint8_t)( 60 - ( 60 -  24) * u + 0.5f);
            } else {
                float u = (t - 0.5f) * 2.0f;       // amarillo → verde
                r = (uint8_t)(245 - (245 -  46) * u + 0.5f);
                g = (uint8_t)(197 + (204 - 197) * u + 0.5f);
                b = (uint8_t)( 24 + (113 -  24) * u + 0.5f);
            }
            snprintf(sb, sizeof(sb),
                "    <circle cx=\"60\" cy=\"60\" r=\"52\" fill=\"none\" stroke=\"#%02x%02x%02x\""
                " stroke-width=\"10\" stroke-dasharray=\"%.2f %.2f\""
                " stroke-linecap=\"butt\" transform=\"rotate(135 60 60)\""
                " stroke-dashoffset=\"%.2f\"/>\n",
                r, g, b, SEG_LEN, GAP, -i * SEG_LEN);
            server.sendContent(sb);
        }
    }

    server.sendContent(R"=EOF=(    <circle id="a-bm" cx="60" cy="60" r="52" fill="none" stroke="#21262d" stroke-width="11"
      stroke-dasharray="245.05 81.68" stroke-linecap="butt" transform="rotate(135 60 60)"/>
    <text x="60" y="60" text-anchor="middle" dominant-baseline="middle" fill="#eaeaea"
      font-size="24" font-weight="700" font-family="system-ui" id="a-soc-t">--%</text>
  </svg></div>
  <div class="csub" id="batt-sub">--</div>
</div>

<!-- 🏠 Carga -->
<div class="card">
  <div class="ct">&#127968; Carga</div>
  <div class="aw"><svg viewBox="0 0 120 120">
    <circle cx="60" cy="60" r="52" fill="none" stroke="#21262d" stroke-width="10"
      stroke-dasharray="245.05 81.68" stroke-linecap="butt" transform="rotate(135 60 60)"/>
    <circle id="a-ld" cx="60" cy="60" r="52" fill="none" stroke="#bb6bd9" stroke-width="10"
      stroke-dasharray="0 326.73" stroke-linecap="butt" transform="rotate(135 60 60)"
      style="transition:stroke-dasharray .5s"/>
    <text x="60" y="55" text-anchor="middle" fill="#eaeaea" font-size="20" font-weight="700"
      font-family="system-ui" id="a-ld-t">--</text>
    <text x="60" y="72" text-anchor="middle" fill="#eaeaea" font-size="12"
      font-family="system-ui">W</text>
  </svg></div>
  <div class="csub">Consumo actual</div>
</div>

</div>)=EOF=");

    // ── SECCIÓN DIARIA (donuts) ───────────────────────────────────────────
    server.sendContent(R"=EOF=(
<hr>
<div class="dw">
  <h2>Hoy</h2>
  <div class="kpis">
    <div class="kpi">
      <div class="kpi-v" id="kpi-autosuf" style="color:#2ecc71">--%</div>
      <div class="kpi-l">Autosuficiencia</div>
    </div>
    <div class="kpi">
      <div class="kpi-v" id="kpi-autocon" style="color:#f5c518">--%</div>
      <div class="kpi-l">Autoconsumo</div>
    </div>
    <div class="kpi">
      <div class="kpi-v" id="kpi-co2" style="color:#4a9eff">-- kg</div>
      <div class="kpi-l">CO2 ahorrado</div>
    </div>
  </div>
  <div class="donut-row">
    <div class="donut-box">
      <h3>Consumo</h3>
      <svg width="110" height="110" viewBox="0 0 110 110">
        <circle cx="55" cy="55" r="42" fill="none" stroke="#21262d" stroke-width="16"/>
        <circle id="dc-pv"  cx="55" cy="55" r="42" fill="none" stroke="#2ecc71"
          stroke-width="16" stroke-dasharray="0 264" stroke-linecap="butt"
          transform="rotate(-90 55 55)" style="transition:stroke-dasharray .6s"/>
        <circle id="dc-dis" cx="55" cy="55" r="42" fill="none" stroke="#4a9eff"
          stroke-width="16" stroke-dasharray="0 264" stroke-linecap="butt"
          transform="rotate(-90 55 55)" style="transition:stroke-dasharray .6s"/>
        <circle id="dc-imp" cx="55" cy="55" r="42" fill="none" stroke="#bb6bd9"
          stroke-width="16" stroke-dasharray="0 264" stroke-linecap="butt"
          transform="rotate(-90 55 55)" style="transition:stroke-dasharray .6s"/>
        <text x="55" y="51" text-anchor="middle" fill="#eaeaea" font-size="12"
          font-weight="700" font-family="system-ui"><tspan id="dc-total">--</tspan></text>
        <text x="55" y="64" text-anchor="middle" fill="#6e7681"
          font-size="9" font-family="system-ui">kWh</text>
      </svg>
      <div class="leg">
        <div class="li"><div class="ld" style="background:#2ecc71"></div>
          <span style="color:#6e7681">Solar dir.</span></div>
        <div class="li" style="justify-content:flex-end">
          <span id="dl-con-pv" style="color:#2ecc71">--</span></div>
        <div class="li"><div class="ld" style="background:#4a9eff"></div>
          <span style="color:#6e7681">Descarga</span></div>
        <div class="li" style="justify-content:flex-end">
          <span id="dl-con-dis" style="color:#4a9eff">--</span></div>
        <div class="li"><div class="ld" style="background:#bb6bd9"></div>
          <span style="color:#6e7681">Import.</span></div>
        <div class="li" style="justify-content:flex-end">
          <span id="dl-con-imp" style="color:#bb6bd9">--</span></div>
      </div>
    </div>
    <div class="donut-box">
      <h3>Producci&oacute;n</h3>
      <svg width="110" height="110" viewBox="0 0 110 110">
        <circle cx="55" cy="55" r="42" fill="none" stroke="#21262d" stroke-width="16"/>
        <circle id="dp-lod" cx="55" cy="55" r="42" fill="none" stroke="#f5c518"
          stroke-width="16" stroke-dasharray="0 264" stroke-linecap="butt"
          transform="rotate(-90 55 55)" style="transition:stroke-dasharray .6s"/>
        <circle id="dp-chg" cx="55" cy="55" r="42" fill="none" stroke="#4a9eff"
          stroke-width="16" stroke-dasharray="0 264" stroke-linecap="butt"
          transform="rotate(-90 55 55)" style="transition:stroke-dasharray .6s"/>
        <circle id="dp-exp" cx="55" cy="55" r="42" fill="none" stroke="#e88080"
          stroke-width="16" stroke-dasharray="0 264" stroke-linecap="butt"
          transform="rotate(-90 55 55)" style="transition:stroke-dasharray .6s"/>
        <text x="55" y="51" text-anchor="middle" fill="#eaeaea" font-size="12"
          font-weight="700" font-family="system-ui"><tspan id="dp-total">--</tspan></text>
        <text x="55" y="64" text-anchor="middle" fill="#6e7681"
          font-size="9" font-family="system-ui">kWh</text>
      </svg>
      <div class="leg">
        <div class="li"><div class="ld" style="background:#f5c518"></div>
          <span style="color:#6e7681">Autocon.</span></div>
        <div class="li" style="justify-content:flex-end">
          <span id="dl-pro-lod" style="color:#f5c518">--</span></div>
        <div class="li"><div class="ld" style="background:#4a9eff"></div>
          <span style="color:#6e7681">Carga bat.</span></div>
        <div class="li" style="justify-content:flex-end">
          <span id="dl-pro-chg" style="color:#4a9eff">--</span></div>
        <div class="li"><div class="ld" style="background:#e88080"></div>
          <span style="color:#6e7681">Export.</span></div>
        <div class="li" style="justify-content:flex-end">
          <span id="dl-pro-exp" style="color:#e88080">--</span></div>
      </div>
    </div>
  </div>
</div>

<footer>
  <a href="/chart">&#128200; Gr&aacute;fica</a> &nbsp;|&nbsp;
  <a href="/admin">&#9881; Admin</a> &nbsp;|&nbsp;
  <a href="/update">&#8593; Firmware</a> &nbsp;|&nbsp;
  <a href="/control">&#127899; Control</a> &nbsp;|&nbsp;
  <a href="#" id="csv-toggle">&#128229; CSV</a> &nbsp;|&nbsp;
  <span id="app-ver" style="color:var(--muted)">v--</span>
  <div id="csv-panel" style="display:none;justify-content:center;align-items:center;
       gap:8px;flex-wrap:wrap;padding-top:10px">
    <input type="date" id="csv-from" style="background:var(--card);color:var(--wh);
           border:1px solid var(--bd);border-radius:6px;padding:4px 6px;font-size:.75rem">
    <span style="color:var(--muted)">&#8594;</span>
    <input type="date" id="csv-to" style="background:var(--card);color:var(--wh);
           border:1px solid var(--bd);border-radius:6px;padding:4px 6px;font-size:.75rem">
    <a href="#" id="csv-download" style="color:var(--accent);text-decoration:none;
       font-size:.75rem">&#11015; Descargar</a>
    <span style="color:var(--muted)">&nbsp;|&nbsp;</span>
    <input type="month" id="csv-month" style="background:var(--card);color:var(--wh);
           border:1px solid var(--bd);border-radius:6px;padding:4px 6px;font-size:.75rem">
    <a href="#" id="csv-month-dl" style="color:var(--accent);text-decoration:none;
       font-size:.75rem">&#11015; Mes completo</a>
  </div>
</footer>)=EOF=");

    // ── JS: constantes desde AppConfig + lógica ───────────────────────────
    {
        char buf[128];
        snprintf(buf, sizeof(buf),
                 "\n<script>const IM=%u,GM=%u,C=326.73,ARC=245.05,HALF=122.52,CO2F=%.3f;\n",
                 (unsigned)cfg.inv_max_w, (unsigned)cfg.grid_max_w, (double)TUNE_CO2_KG_PER_KWH);
        server.sendContent(buf);
    }
    server.sendContent(R"=EOF=(
const CD=2*Math.PI*42;

function ip(id){return document.getElementById(id);}

function setArc(id,f){
  const l=Math.max(0,Math.min(ARC,f*ARC));
  ip(id).setAttribute('stroke-dasharray',l.toFixed(2)+' '+(C-l).toFixed(2));
}

function setBatt(soc){
  const filled=(soc/100)*ARC;
  const rest=ARC-filled;
  const bm=ip('a-bm');
  bm.setAttribute('stroke-dasharray',rest.toFixed(2)+' '+(C-rest).toFixed(2));
  bm.setAttribute('stroke-dashoffset',(-filled).toFixed(2));
}

function setGrid(gw){
  const imp=ip('a-gimp'), exp=ip('a-gexp');
  const zero='0 '+C.toFixed(2);
  if(gw>0){
    const l=Math.min(HALF,(gw/GM)*HALF);
    imp.setAttribute('stroke-dasharray',l.toFixed(2)+' '+(C-l).toFixed(2));
    imp.setAttribute('stroke-dashoffset',(-HALF).toFixed(2));
    exp.setAttribute('stroke-dasharray',zero);
  } else if(gw<0){
    const l=Math.min(HALF,(-gw/GM)*HALF);
    exp.setAttribute('stroke-dasharray',l.toFixed(2)+' '+(C-l).toFixed(2));
    exp.setAttribute('stroke-dashoffset',(-(HALF-l)).toFixed(2));
    imp.setAttribute('stroke-dasharray',zero);
  } else {
    imp.setAttribute('stroke-dasharray',zero);
    exp.setAttribute('stroke-dasharray',zero);
  }
}

function setDonut(ids,vals,total){
  let off=0;
  ids.forEach((id,i)=>{
    const el=ip(id);
    const frac=total>0?Math.max(0,vals[i])/total:0;
    const len=frac*CD;
    el.style.strokeDasharray=len.toFixed(2)+' '+(CD-len).toFixed(2);
    el.setAttribute('transform','rotate('+((-90+off*360).toFixed(1))+' 55 55)');
    off+=frac;
  });
}

function fmt(v){return v.toFixed(2)+' kWh';}

// Tiempo: icono según el código WMO (como en la pantalla del equipo)
function wxIcon(c,day){
  if(c<=1)return day?'\u2600\ufe0f':'\ud83c\udf19';
  if(c==2)return day?'\u26c5':'\u2601\ufe0f';
  if(c==3)return '\u2601\ufe0f';
  if(c==45||c==48)return '\ud83c\udf2b\ufe0f';
  if(c>=95)return '\u26c8\ufe0f';
  if((c>=71&&c<=77)||c==85||c==86)return '\u2744\ufe0f';
  if(c>=80)return '\ud83c\udf26\ufe0f';
  return '\ud83c\udf27\ufe0f';
}
function wxDay(t,x){
  if(!x)return '<div style="flex:1"><b>'+t+'</b><br>Sin datos</div>';
  let s='<div style="flex:1;background:var(--bg);border:1px solid var(--bd);border-radius:8px;padding:6px 8px">'+
    '<div style="color:var(--muted);font-size:.7rem">'+t+'</div>'+
    '<div style="font-size:1rem">'+wxIcon(x.code,true)+' '+Math.round(x.tmax)+'\xb0 / '+Math.round(x.tmin)+'\xb0</div>'+
    '<div>'+x.text+'</div>';
  if(x.rain_pct>=0)s+='<div style="color:'+(x.rain_pct>=50?'var(--accent)':'var(--muted)')+'">Lluvia: '+x.rain_pct+' %</div>';
  if(x.pv_kwh>=0)s+='<div style="color:var(--warn)">&#9889; Solar: ~'+x.pv_kwh.toFixed(1)+' kWh</div>';
  else if(x.rad_kwh_m2>=0)s+='<div style="color:var(--warn)">Sol: '+x.rad_kwh_m2.toFixed(1)+' kWh/m\xb2</div>';
  return s+'</div>';
}
function showWx(w){
  const a=ip('tb-wx'), p=ip('wx-pop');
  if(!w){a.style.display='none';p.style.display='none';return;}
  a.style.display='';
  a.textContent=wxIcon(w.code,w.is_day)+' '+Math.round(w.temp)+'\xb0';
  const age=w.age_s<120?'ahora':'hace '+Math.floor(w.age_s/60)+' min';
  p.innerHTML='<div style="margin-bottom:6px">'+wxIcon(w.code,w.is_day)+' <b>'+Math.round(w.temp)+'\xb0</b> '+w.text+
    ' <span style="color:var(--muted);font-size:.7rem">\xb7 actualizado '+age+' \xb7 Open-Meteo</span></div>'+
    '<div style="display:flex;gap:8px">'+wxDay('HOY',w.days[0])+wxDay('MA\xd1ANA',w.days[1])+'</div>';
}
document.addEventListener('DOMContentLoaded',function(){
  ip('tb-wx').addEventListener('click',function(e){e.preventDefault();
    const p=ip('wx-pop');p.style.display=p.style.display==='none'?'':'none';});
});

async function refresh(){
  try{
    const res=await fetch('/api/data');
    if(!res.ok) throw new Error(res.status);
    const d=await res.json();
    const l=d.live, day=d.daily;

    // Solar
    ip('a-pv-t').textContent=l.pv_w;
    ip('pv-sub').innerHTML='PV1: '+l.pv1_w+' W &nbsp; PV2: '+l.pv2_w+' W';
    setArc('a-pv',l.pv_w/IM);

    // Red
    const gw=l.grid_w;
    const gcol=gw>0?'#4a9eff':gw<0?'#2ecc71':'#6e7681';
    const gtxt=gw>0?'Importando':gw<0?'Exportando':'En reposo';
    const gvt=ip('a-gv-t'), gut=ip('a-gu-t');
    gvt.textContent=(gw>0?'+':'')+gw;
    ip('grid-sub').textContent=gtxt;
    setGrid(gw);

    // Batería
    const soc=l.batt_soc, bw=l.batt_w;
    ip('a-soc-t').textContent=soc+'%';
    // DEYE-33: autonomía estimada (modo 1 = hasta vaciarse, 2 = hasta llenarse)
    let eta='';
    if(l.batt_eta_mode>0){
      const m=l.batt_eta_min, t=m<60?m+' min':Math.floor(m/60)+' h '+String(m%60).padStart(2,'0')+' min';
      const part=l.batt_eta_soc>0&&l.batt_eta_soc<100;   // carga hasta el objetivo del tramo, no hasta llenarse
      eta=' \xb7 '+(l.batt_eta_mode===1?'quedan ':part?'al '+l.batt_eta_soc+' % en ':'llena en ')+t;
    }
    ip('batt-sub').textContent=Math.abs(bw)+' W \xb7 '+(bw<0?'Cargando':bw>0?'Descargando':'En reposo')+eta;
    // Tensión de batería y temperatura del inversor (DEYE-36) en una línea aparte: no caben en la de arriba
    let ex=ip('batt-extra');
    if(!ex){ex=document.createElement('div');ex.id='batt-extra';ex.className=ip('batt-sub').className;ip('batt-sub').after(ex);}
    ex.textContent=(l.batt_v>0?l.batt_v.toFixed(1)+' V':'')+(l.batt_v>0&&l.temp_c!=null?' \xb7 ':'')+(l.temp_c!=null?'inversor '+l.temp_c.toFixed(0)+' \xb0C':'');
    setBatt(soc);

    // Carga
    ip('a-ld-t').textContent=l.load_w;
    setArc('a-ld',l.load_w/IM);

    // ── Autoconsumo instantáneo (barra superior) ───────────────────────────
    const pv=l.pv_w;
    if(pv>10){
      const ex=gw<0?-gw:0;
      const ac=Math.min(100,Math.round((pv-ex)/pv*100));
      const ae=ip('tb-ac');
      ae.textContent=ac+'%';
      ae.style.color=ac>=80?'#2ecc71':ac>=50?'#f5c518':'#e74c3c';
    } else {
      ip('tb-ac').textContent='--%';
      ip('tb-ac').style.color='var(--muted)';
    }

    // ── Tiempo (opcional) ─────────────────────────────────────────────────
    showWx(d.weather);
    // ── Sonda interior (opcional) ─────────────────────────────────────────
    ip('tb-in').style.display=d.indoor?'':'none';
    if(d.indoor)ip('tb-in').textContent='\ud83c\udfe0 '+d.indoor.temp.toFixed(1)+'\xb0 '+d.indoor.rh+'%';

    // ── Donuts diarios ────────────────────────────────────────────────────
    if(day&&day.valid){
      const pvDir=Math.max(0,day.load_kwh-day.batt_discharge_kwh-day.import_kwh);
      const pvLd=Math.max(0,day.pv_kwh-day.export_kwh-day.batt_charge_kwh);
      setDonut(['dc-pv','dc-dis','dc-imp'],
               [pvDir,day.batt_discharge_kwh,day.import_kwh],day.load_kwh);
      setDonut(['dp-lod','dp-chg','dp-exp'],
               [pvLd,day.batt_charge_kwh,day.export_kwh],day.pv_kwh);
      ip('dc-total').textContent=day.load_kwh.toFixed(1);
      ip('dp-total').textContent=day.pv_kwh.toFixed(1);
      ip('dl-con-pv').textContent=fmt(pvDir);
      ip('dl-con-dis').textContent=fmt(day.batt_discharge_kwh);
      ip('dl-con-imp').textContent=fmt(day.import_kwh);
      ip('dl-pro-lod').textContent=fmt(pvLd);
      ip('dl-pro-chg').textContent=fmt(day.batt_charge_kwh);
      ip('dl-pro-exp').textContent=fmt(day.export_kwh);
      const asuf=day.load_kwh>0.01?
        Math.max(0,Math.min(100,(day.load_kwh-day.import_kwh)/day.load_kwh*100)):0;
      const acon=day.pv_kwh>0.01?
        Math.max(0,Math.min(100,(day.pv_kwh-day.export_kwh)/day.pv_kwh*100)):0;
      ip('kpi-autosuf').textContent=asuf.toFixed(0)+'%';
      ip('kpi-autocon').textContent=acon.toFixed(0)+'%';
      ip('kpi-co2').textContent=(day.pv_kwh*CO2F).toFixed(1)+' kg';
    }

    // Sin comunicación con el inversor: valores atenuados y su antigüedad, como en la pantalla
    dim(l.stale);
    if(l.stale){
      ip('tb-ac').textContent='--%';
      ip('tb-ac').style.color='var(--muted)';
      ip('tb-dot').style.background='#e74c3c';
      ip('tb-txt').textContent=l.age_s==null?'Sin datos del inversor':'Sin datos hace '+fmtAge(l.age_s);
    } else {
      ip('tb-dot').style.background='#2ecc71';
      ip('tb-txt').textContent='Actualizado '+new Date().toLocaleTimeString('es-ES');
    }

  }catch(err){
    dim(true);
    ip('tb-dot').style.background='#e74c3c';
    ip('tb-txt').textContent='Error';
  }
}
function dim(on){document.querySelector('.cards').style.opacity=on?'.45':'';}
function fmtAge(s){
  return s<60?s+' s':s<3600?Math.floor(s/60)+' min':
    Math.floor(s/3600)+' h '+String(Math.floor(s%3600/60)).padStart(2,'0')+' min';
}

function clock(){
  ip('tb-clock').textContent=new Date().toLocaleTimeString('es-ES');
}

refresh();
fetch('/api/status').then(r=>r.json()).then(s=>{
  if(s.version) ip('app-ver').textContent='v'+s.version;
}).catch(()=>{});
setInterval(refresh,5000);
setInterval(clock,1000);
(function(){
  function fmt(d){return d.getFullYear().toString()+'-'+
    String(d.getMonth()+1).padStart(2,'0')+'-'+
    String(d.getDate()).padStart(2,'0');}
  function fmtCompact(s){return s.replace(/-/g,'');}

  var to=new Date(),from=new Date(to);
  from.setDate(from.getDate()-29);
  var elFrom=ip('csv-from'), elTo=ip('csv-to');
  elFrom.value=fmt(from);
  elTo.value=fmt(to);
  elFrom.max=elTo.max=fmt(to);

  function updateHref(){
    ip('csv-download').href='/api/export?from='+fmtCompact(elFrom.value)
                            +'&to='+fmtCompact(elTo.value);
  }
  updateHref();
  elFrom.addEventListener('change',updateHref);
  elTo.addEventListener('change',updateHref);

  // DEYE-38: mes natural completo (por defecto, el actual)
  var elMonth=ip('csv-month');
  elMonth.value=fmt(to).slice(0,7);
  elMonth.max=elMonth.value;
  function updateMonth(){
    ip('csv-month-dl').href='/api/export?month='+elMonth.value.replace('-','');
  }
  updateMonth();
  elMonth.addEventListener('change',updateMonth);

  ip('csv-toggle').addEventListener('click',function(e){
    e.preventDefault();
    var p=ip('csv-panel');
    p.style.display=(p.style.display==='none')?'flex':'none';
  });
})();

// ── Notificaciones del navegador mientras el dashboard está abierto ───────
// No es Web Push real (no hace falta service worker ni claves VAPID): solo
// funciona con esta pestaña abierta (puede estar en segundo plano), pero
// cubre el caso de uso principal sin criptografía nueva en el firmware.
(function(){
  var btn = ip('tb-notif');
  if (!('Notification' in window)) return;   // navegador sin soporte
  btn.style.display = 'inline';

  function updateIcon(){
    var p = Notification.permission;
    btn.style.color = p==='granted' ? '#2ecc71' : p==='denied' ? '#e74c3c' : 'var(--muted)';
  }
  updateIcon();

  btn.addEventListener('click', function(e){
    e.preventDefault();
    if (Notification.permission === 'default') {
      Notification.requestPermission().then(updateIcon);
    } else if (Notification.permission === 'denied') {
      alert('Las notificaciones están bloqueadas para este sitio — actívalas desde los ajustes del navegador.');
    } else {
      new Notification('Deye Monitor', {body:'Notificaciones activas', icon:'/icon.svg'});
    }
  });

  var lastAlertId = null;   // null = aún no se ha hecho el primer sondeo
  function pollAlerts(){
    var url = '/api/alerts' + (lastAlertId!==null ? ('?since_id='+lastAlertId) : '');
    fetch(url).then(function(r){return r.json();}).then(function(d){
      if (lastAlertId === null) { lastAlertId = d.last_id; return; } // no avisar del histórico al abrir
      if (d.last_id < lastAlertId) { lastAlertId = 0; pollAlerts(); return; } // el equipo se ha reiniciado: los id vuelven a empezar
      (d.alerts||[]).forEach(function(a){
        lastAlertId = a.id;
        if (Notification.permission === 'granted')
          new Notification('Deye Monitor', {body:a.text, icon:'/icon.svg', tag:'deye-'+a.id});
      });
    }).catch(function(){});
  }
  pollAlerts();
  setInterval(pollAlerts, 15000);
})();
</script></body></html>)=EOF=");
}

// ═════════════════════════════════════════════════════════════════════════
// Control remoto del inversor (fase 5): /control y /api/inv/* tras la contraseña de administración.
// Solo aplica perfiles guardados en la pantalla, con las mismas comprobaciones (inv_remote.cpp).
// ═════════════════════════════════════════════════════════════════════════
static void send_inv_json(int code, JsonDocument& d) {
    String out;
    serializeJson(d, out);
    server.sendHeader("Cache-Control", "no-store");
    server.send(code, "application/json", out);
}

static const char* inv_err_code(InvRemoteErr e) {
    switch (e) {
        case IR_OK: return "ok";            case IR_NOCHANGE: return "nochange";
        case IR_DISABLED: return "disabled"; case IR_NOPROF: return "noprof";
        case IR_NODATA: return "nodata";    case IR_BUSY: return "busy";
        case IR_WAIT: return "wait";        case IR_INVALID: return "invalid";
    }
    return "?";
}

static void inv_state_json(JsonObject o) {
    InvRemoteState st;
    inv_remote_state(st);
    o["id"]      = st.id;
    o["pending"] = st.pending;
    o["profile"] = st.prof;
    o["name"]    = st.name;
    o["origin"]  = st.origin == IR_FROM_WEB ? "web" : st.origin == IR_FROM_TELEGRAM ? "telegram"
                 : st.origin == IR_FROM_MQTT ? "mqtt" : "";
    if (st.id && !st.pending) {
        char t[160];
        inv_remote_result_text(st.result, t, sizeof(t));
        o["result"] = t;
        o["ok"] = st.result.status == INV_WR_OK || st.result.status == INV_WR_NOCHANGE;
    }
}

static void handle_inv_profiles() {
    REQ_TAG();
    if (!check_auth()) return;
    static InvRemoteProfiles pr;   // ~1 KiB: fuera de la pila de la tarea web
    inv_remote_profiles(pr);
    JsonDocument d;
    d["writable"]  = Storage.loadInvWritable();
    d["cfg_valid"] = pr.cfg_valid;
    d["in_use"]    = pr.in_use;
    d["active"]    = pr.active;
    JsonArray a = d["profiles"].to<JsonArray>();
    for (int i = 0; i < INV_PROF_MAX; i++) {
        if (!pr.ok[i]) continue;
        JsonObject o = a.add<JsonObject>();
        o["n"]      = i + 1;
        o["name"]   = pr.p[i].name;
        o["groups"] = pr.p[i].groups;
        char s[160];
        inv_profile_summary(pr.p[i], s, sizeof(s));
        o["summary"] = s;
    }
    inv_state_json(d["state"].to<JsonObject>());
    send_inv_json(200, d);
}

static void handle_inv_preview() {
    REQ_TAG();
    if (!check_auth()) return;
    const int i = server.arg("p").toInt() - 1;
    static char txt[1024];
    const InvRemoteErr e = inv_remote_preview(i, txt, sizeof(txt));
    JsonDocument d;
    d["code"]    = inv_err_code(e);
    d["message"] = inv_remote_err_text(e);
    d["changes"] = txt;
    send_inv_json(200, d);
}

static void handle_inv_apply() {
    REQ_TAG();
    if (!check_auth()) return;
    if (!check_same_origin()) return;
    const int i = server.arg("p").toInt() - 1;
    char detail[160];
    const InvRemoteErr e = inv_remote_apply(i, IR_FROM_WEB, detail, sizeof(detail));
    JsonDocument d;
    d["code"]    = inv_err_code(e);
    d["message"] = inv_remote_err_text(e);
    d["detail"]  = detail;
    inv_state_json(d["state"].to<JsonObject>());
    send_inv_json(e == IR_OK || e == IR_NOCHANGE ? 200 : 409, d);
}

static void handle_inv_status() {
    REQ_TAG();
    if (!check_auth()) return;
    JsonDocument d;
    inv_state_json(d.to<JsonObject>());
    send_inv_json(200, d);
}

static void handle_control_get() {
    REQ_TAG();
    if (!check_auth()) return;
    static const char CONTROL_PAGE_HTML[] PROGMEM = R"=CTL=(<!DOCTYPE html><html lang="es"><head>
<meta charset="UTF-8">
<meta name="viewport" content="width=device-width,initial-scale=1">
<title>Deye – Control</title>
<meta name="theme-color" content="#0d1117">
<link rel="icon" href="/icon.svg" type="image/svg+xml">
<style>
  body{background:#0d1117;color:#eaeaea;font-family:system-ui,sans-serif;margin:0;
       display:flex;flex-direction:column;align-items:center;gap:14px;padding:20px 16px}
  h1{color:#4a9eff;font-size:1.2rem;margin:4px 0}
  .card{background:#161b22;border:1px solid #21262d;border-radius:10px;padding:16px 20px;
        width:min(520px,calc(100vw - 32px));box-sizing:border-box;display:flex;flex-direction:column;gap:8px}
  .card.use{border-color:#2ecc71}
  .card h2{margin:0;font-size:1rem;display:flex;justify-content:space-between;gap:8px}
  .tag{font-size:.75rem;color:#2ecc71;font-weight:600}
  .sum{color:#8b949e;font-size:.85rem;line-height:1.35}
  pre{background:#0d1117;border:1px solid #30363d;border-radius:6px;padding:10px;margin:0;
      white-space:pre-wrap;font-size:.85rem;color:#c9d1d9}
  button{background:#1f6feb;color:#fff;border:none;border-radius:6px;padding:9px 14px;font-size:.95rem;cursor:pointer}
  button:hover{background:#388bfd}
  button.go{background:#238636} button.go:hover{background:#2ea043}
  button.no{background:#30363d}
  button:disabled{opacity:.5;cursor:default}
  .btns{display:flex;gap:10px;flex-wrap:wrap}
  #msg{width:min(520px,calc(100vw - 32px));color:#c9d1d9;font-size:.9rem;line-height:1.4}
  #msg.warn{color:#f5c518} #msg.ok{color:#2ecc71}
  a{color:#4a9eff;font-size:.85rem}
  #list{display:flex;flex-direction:column;gap:12px}
</style></head><body>
<h1>&#127899; Control del inversor</h1>
<div id="msg">Cargando&hellip;</div>
<div id="list"></div>
<div class="sep"><a href="/">Inicio</a> &nbsp;|&nbsp; <a href="/admin">Administraci&oacute;n</a></div>
<script>
let D=null,open=0,wait=0;
const $=id=>document.getElementById(id);
function esc(s){return String(s).replace(/[&<>"]/g,c=>({'&':'&amp;','<':'&lt;','>':'&gt;','"':'&quot;'}[c]));}
function msg(t,c){const m=$('msg');m.textContent=t;m.className=c||'';}
async function load(){
  try{D=await getJ('/api/inv/profiles',{cache:'no-store'});}catch(e){msg('No se pudo leer la lista de perfiles. Reintentando…','warn');return false;}
  draw();
  const h=+location.hash.slice(1);if(h&&!open)prev(h);   // /control#2 abre la revisión del perfil 2
  return true;
}
async function getJ(u,o){
  const r=await fetch(u,o);
  return r.json();
}
function draw(){
  const s=D.state||{};
  if(!D.writable) msg('Los cambios en el inversor no están permitidos. Actívalos en la pantalla: Configuración > Seguridad.','warn');
  else if(!D.cfg_valid) msg('Aún no se ha leído la configuración del inversor.','warn');
  else if(s.pending) msg('Aplicando «'+s.name+'»: esperando al inversor…');
  else if(s.id&&s.result) msg('Último cambio remoto, «'+s.name+'»: '+s.result,s.ok?'ok':'warn');
  else msg(D.profiles.length?'Elige un perfil para ver qué cambiaría antes de aplicarlo.':'No hay perfiles. Créalos en la pantalla: Control > Perfiles.');
  let h='';
  for(const p of D.profiles){
    const use=p.n-1===D.in_use;
    h+='<div class="card'+(use?' use':'')+'" id="c'+p.n+'"><h2><span>'+esc(p.name)+'</span>'+(use?'<span class="tag">EN USO</span>':'')+'</h2>'+
       '<div class="sum">'+esc(p.summary).replace(/\n/g,'<br>')+'</div>'+
       '<div id="pv'+p.n+'"></div><div class="btns" id="b'+p.n+'"><button onclick="prev('+p.n+')" '+(D.writable&&!s.pending?'':'disabled')+'>Revisar cambios</button></div></div>';
  }
  $('list').innerHTML=h;
}
async function prev(n){
  open=n;
  let j;
  try{j=await getJ('/api/inv/preview?p='+n,{cache:'no-store'});}
  catch(e){msg('Sin respuesta del equipo. Vuelve a pulsar «Revisar cambios».','warn');return;}
  const el=$('pv'+n);
  if(j.code==='ok'||j.code==='busy'){
    $('b'+n).style.display='none';
    el.innerHTML='<pre>'+esc(j.changes)+'</pre><div class="btns" style="margin-top:8px"><button class="go" onclick="apply('+n+')">Aplicar</button><button class="no" onclick="open=0;draw()">Cancelar</button></div>';
  }else{
    el.innerHTML='<pre>'+esc(j.message+(j.changes&&j.code==='invalid'?'\n'+j.changes:''))+'</pre>';
  }
}
async function apply(n){
  document.querySelectorAll('button').forEach(b=>b.disabled=true);
  let j;
  try{j=await getJ('/api/inv/apply?p='+n,{method:'POST'});}
  catch(e){lost();return;}      // no se sabe si llegó: lo dirá el estado cuando vuelva la conexión
  if(j.code==='ok'){msg('Pedido. Esperando al inversor…');poll();}
  else{msg(j.message+(j.detail?' '+j.detail:''),j.code==='nochange'?'ok':'warn');setTimeout(poll,1500);}
}
function lost(){msg('Sin conexión con el equipo. Reintentando…','warn');setTimeout(poll,3000);}
// Sigue hasta que el equipo termina y la lista se vuelve a dibujar (con los botones activos)
async function poll(){
  let s;
  try{s=await getJ('/api/inv/status',{cache:'no-store'});}catch(e){lost();return;}
  if(s.pending){msg('Pedido. Esperando al inversor…');setTimeout(poll,2000);return;}
  if(!await load())lost();
}
load();setInterval(()=>{if(D&&!(D.state||{}).pending)return;load();},5000);
</script></body></html>)=CTL=";
    server.send_P(200, "text/html; charset=utf-8", CONTROL_PAGE_HTML);
}

// ═════════════════════════════════════════════════════════════════════════
// Ruta GET /update  →  Formulario de subida OTA
// ═════════════════════════════════════════════════════════════════════════
static void handle_update_get() {
    REQ_TAG();
    s_ota_authed = false;   // invalidar cualquier sesión OTA anterior
    if (!check_auth()) return;
    // DEYE-40: literal en flash enviado con send_P (antes se copiaba a un String)
    static const char OTA_PAGE_HTML[] PROGMEM = R"(<!DOCTYPE html><html lang="es"><head>
<meta charset="UTF-8">
<meta name="viewport" content="width=device-width,initial-scale=1">
<title>Deye – Firmware</title>
<meta name="theme-color" content="#0d1117">
<link rel="icon" href="/icon.svg" type="image/svg+xml">
<style>
  body{background:#0d1117;color:#eaeaea;font-family:system-ui,sans-serif;
       display:flex;flex-direction:column;align-items:center;
       justify-content:center;min-height:100vh;gap:16px}
  h1{color:#4a9eff;font-size:1.2rem}
  form{background:#161b22;border:1px solid #21262d;border-radius:10px;
       padding:28px;display:flex;flex-direction:column;gap:14px;min-width:300px}
  input[type=file]{color:#eaeaea}
  button{background:#1f6feb;color:#fff;border:none;border-radius:6px;
         padding:10px;font-size:1rem;cursor:pointer}
  button:hover{background:#388bfd}
  #progress{width:100%;background:#21262d;border-radius:6px;height:12px;display:none}
  #bar{height:12px;border-radius:6px;background:#2ecc71;width:0%;transition:width .3s}
  #msg{color:#6e7681;font-size:.85rem;text-align:center}
  a{color:#4a9eff;font-size:.8rem}
  .card{background:#161b22;border:1px solid #21262d;border-radius:10px;
        padding:22px 28px;display:flex;flex-direction:column;gap:10px;
        width:min(440px,calc(100vw - 32px));box-sizing:border-box}
  form{width:min(440px,calc(100vw - 32px));box-sizing:border-box}
  .card h2{margin:0;font-size:1rem;color:#eaeaea}
  .row{display:flex;justify-content:space-between;gap:16px;font-size:.9rem;color:#6e7681}
  .row b{color:#eaeaea;font-weight:600}
  #gh-msg{color:#c9d1d9;font-size:.9rem;line-height:1.35}
  #gh-prog{width:100%;background:#21262d;border-radius:6px;height:12px;display:none}
  #gh-bar{height:12px;border-radius:6px;background:#2ecc71;width:0%;transition:width .3s}
  .btns{display:flex;gap:10px;flex-wrap:wrap}
  button:disabled{opacity:.5;cursor:default}
  #gh-install{background:#238636}
  #gh-install:hover{background:#2ea043}
  .sep{color:#6e7681;font-size:.8rem}
  #gh-sel{background:#0d1117;color:#eaeaea;border:1px solid #30363d;border-radius:6px;padding:8px;
          font-size:.95rem;width:100%;margin-top:4px}
  #gh-note{color:#6e7681;font-size:.8rem;line-height:1.35;margin-top:6px}
  #gh-note.warn{color:#f5c518}
</style></head><body>
<h1>&#8593; Actualización de Firmware</h1>
<div class="card" id="gh">
  <h2>&#8681; Actualizar desde GitHub</h2>
  <div class="row"><span>Versión instalada</span><b id="gh-cur">&ndash;</b></div>
  <div class="row"><span>Placa</span><b id="gh-env">&ndash;</b></div>
  <div class="row"><span>Modelo de datos</span><b id="gh-model">&ndash;</b></div>
  <div class="row" id="gh-lat-row" style="display:none"><span>Última versión</span><b id="gh-lat">&ndash;</b></div>
  <div id="gh-msg">Pulsa «Buscar» para consultar las últimas versiones publicadas.</div>
  <div id="gh-prog"><div id="gh-bar"></div></div>
  <div id="gh-pick" style="display:none">
    <label for="gh-sel" class="sep">Versión a instalar</label>
    <select id="gh-sel" onchange="ghPicked();"></select>
    <div id="gh-note"></div>
  </div>
  <div class="btns">
    <button type="button" id="gh-check" onclick="ghCheck();">Buscar actualización</button>
    <button type="button" id="gh-install" style="display:none" onclick="ghInstall();">Instalar</button>
  </div>
  <a id="gh-notes" href="#" target="_blank" rel="noopener" style="display:none">Ver notas de la versión en GitHub</a>
</div>
<div class="card" id="sys">
  <h2>&#9881; Sistema</h2>
  <div class="row"><span>Tiempo en marcha</span><b id="sy-up">&ndash;</b></div>
  <div class="row"><span>Modelo de datos</span><b id="sy-model">&ndash;</b></div>
  <div class="row"><span>Memoria libre (m&iacute;n.)</span><b id="sy-heap">&ndash;</b></div>
  <div class="row"><span>Mayor bloque libre</span><b id="sy-block">&ndash;</b></div>
  <div class="row"><span>PSRAM libre</span><b id="sy-psram">&ndash;</b></div>
  <div class="row"><span>Almacenamiento usado</span><b id="sy-fs">&ndash;</b></div>
  <div class="row"><span>WiFi</span><b id="sy-wifi">&ndash;</b></div>
</div>
<div class="sep">&mdash; o sube el fichero a mano &mdash;</div>
<form id="frm" enctype="multipart/form-data">
  <label>Selecciona el fichero <code>.bin</code></label>
  <input type="file" id="fw" accept=".bin" required>
  <div id="progress"><div id="bar"></div></div>
  <div id="msg">Elige un fichero y pulsa Actualizar</div>
  <button type="button" id="up-btn" onclick="upload();">&#8593; Actualizar</button>
</form>
<a href="/">&#8592; Volver al dashboard</a>
<script>
function sysFmtUp(s){const d=Math.floor(s/86400),h=Math.floor(s%86400/3600),m=Math.floor(s%3600/60);
  return (d?d+' d ':'')+h+' h '+m+' min';}
function sysLoad(){
  fetch('/api/status').then(r=>r.json()).then(j=>{
    const $=id=>document.getElementById(id);
    $('sy-up').textContent=sysFmtUp(j.uptime_s);
    $('sy-model').textContent=j.data_model;
    $('sy-heap').textContent=j.heap_free_kb+' KiB ('+j.heap_min_kb+' KiB)';
    $('sy-block').textContent=j.heap_block_kb+' KiB';
    $('sy-psram').textContent=Math.round(j.psram_free_kb/1024*10)/10+' MiB';
    $('sy-fs').textContent=Math.round(j.fs_used_kb/1024*10)/10+' / '+Math.round(j.fs_total_kb/1024*10)/10+' MiB';
    $('sy-wifi').textContent=j.wifi_rssi+' dBm · '+j.ip;
  }).catch(()=>{});
}
sysLoad();setInterval(sysLoad,10000);
function upload(){
  const f=document.getElementById('fw').files[0];
  if(!f){alert('Elige un fichero .bin');return;}
  const btn=document.getElementById('up-btn');
  btn.disabled=true;                             // un segundo envío chocaría con este
  document.getElementById('bar').style.background='#2ecc71';
  const fd=new FormData();fd.append('firmware',f);
  const xhr=new XMLHttpRequest();
  xhr.open('POST','/update');
  xhr.upload.onprogress=e=>{
    if(e.lengthComputable){
      const p=Math.round(e.loaded/e.total*100);
      document.getElementById('progress').style.display='block';
      document.getElementById('bar').style.width=p+'%';
      document.getElementById('msg').textContent='Subiendo… '+p+'%';
    }
  };
  xhr.onload=()=>{
    if(xhr.status===200){
      document.getElementById('msg').textContent=
        'OK – el dispositivo se está reiniciando. Esta página se recargará sola.';
      ghWaitReboot();
    } else {
      document.getElementById('msg').textContent='Error: '+xhr.responseText;
      document.getElementById('bar').style.background='#e74c3c';
      btn.disabled=false;
    }
  };
  xhr.onerror=()=>{
    document.getElementById('msg').textContent='Error de red.';
    document.getElementById('bar').style.background='#e74c3c';
    btn.disabled=false;
  };
  xhr.send(fd);
}

// ── Actualización desde GitHub ──────────────────────────────────────────
const $=id=>document.getElementById(id);
let ghLast=null, ghArmed=false, ghTimer=null, ghBusy=false;
async function ghFetch(path,method){
  const r=await fetch(path,{method:method||'GET',cache:'no-store'});
  if(!r.ok) throw new Error((await r.text())||('HTTP '+r.status));
  return r.json();
}
let ghSig='';
function ghSelTag(){ return $('gh-sel').value; }
function ghSelRel(){ const t=ghSelTag(); return ((ghLast&&ghLast.releases)||[]).find(r=>r.tag===t); }
function ghFill(s){
  const rs=s.releases||[], sig=JSON.stringify(rs);
  if(sig===ghSig) return;                       // sin cambios: se respeta la elección en curso
  ghSig=sig;
  const sel=$('gh-sel'), keep=sel.value;
  sel.innerHTML='';
  rs.forEach(r=>{
    const o=document.createElement('option'); o.value=r.tag;
    o.textContent=r.tag+(r.installed?' · instalada':r.cmp<0?' · anterior':' · más nueva')+(r.pre?' · pre-release':'');
    sel.appendChild(o);
  });
  sel.value=rs.some(r=>r.tag===keep)?keep:(s.latest||(rs[0]&&rs[0].tag)||'');
}
function ghPicked(){ ghArmed=false; if(ghLast) ghRender(ghLast); }
function ghRender(s){
  ghLast=s;
  $('gh-cur').textContent=s.current;
  $('gh-env').textContent=s.env||'desconocida';
  $('gh-model').textContent=s.data_model;
  $('gh-lat-row').style.display=s.latest?'flex':'none';
  $('gh-lat').textContent=s.latest||'';
  const n=$('gh-notes'); n.style.display=s.notes_url?'inline':'none'; if(s.notes_url) n.href=s.notes_url;
  const msg=$('gh-msg'), chk=$('gh-check'), ins=$('gh-install'), pr=$('gh-prog');
  pr.style.display='none'; ins.style.display='none'; chk.disabled=false;
  // Selector de versión: cuando hay lista y no se está consultando ni instalando
  const rs=s.releases||[], idle=(s.state==='uptodate'||s.state==='available'||s.state==='error');
  $('gh-pick').style.display=(rs.length&&idle)?'block':'none';
  if(rs.length&&idle){
    ghFill(s);
    const r=ghSelRel(), note=$('gh-note');
    if(r){
      ins.style.display='inline-block';
      const what=r.installed?'Reinstalar '+r.tag:(r.cmp<0?'Volver a '+r.tag:'Instalar '+r.tag);
      ins.textContent=ghArmed?'Confirmar: '+what.toLowerCase()+' y reiniciar':what;
      note.className=r.cmp<0?'warn':'';
      note.textContent=Math.round(r.size/1024)+' KiB'+(r.has_digest?' · verificada con SHA-256':'')+
        (r.cmp<0?'. Versión anterior: solo se instala si su modelo de datos no es inferior al de este equipo ('+s.data_model+').':'.');
    }
  }
  switch(s.state){
  case 'checking':
    msg.textContent='Consultando GitHub…'; chk.disabled=true; break;
  case 'uptodate':
    msg.textContent='Ya tienes la última versión ('+s.current+'). Puedes elegir otra abajo.'; break;
  case 'available':
    msg.textContent='Hay una versión nueva: '+s.latest+'.'; break;
  case 'downloading':
    msg.textContent='Descargando e instalando '+(s.target||'')+'… no apagues el dispositivo.';
    chk.disabled=true; pr.style.display='block';
    $('gh-bar').style.width=(s.size?Math.round(s.done/s.size*100):0)+'%'; break;
  case 'installed':
    msg.textContent='Instalado. El dispositivo se está reiniciando…';
    chk.disabled=true; pr.style.display='block'; $('gh-bar').style.width='100%';
    ghWaitReboot(); return;
  case 'error':
    ghBusy=false; msg.textContent='Error: '+s.error; break;
  default:
    msg.textContent='Pulsa «Buscar» para consultar las últimas versiones publicadas.';
  }
}
async function ghPoll(){
  clearTimeout(ghTimer);
  try{
    const s=await ghFetch('/api/fw/status');
    // Solo se vuelve a «idle» al arrancar: se instaló y reinició sin que llegáramos a ver «installed»
    if(ghBusy&&s.state==='idle'){ location.reload(); return; }
    ghRender(s);
    if(s.state==='checking'||s.state==='downloading') ghTimer=setTimeout(ghPoll,s.state==='downloading'?700:1000);
  }catch(e){
    // Durante la consulta o la descarga un fallo puntual de red no debe cortar el seguimiento
    if(ghBusy||(ghLast&&ghLast.state==='checking')){ ghTimer=setTimeout(ghPoll,1500); }
    else{ $('gh-msg').textContent='Sin respuesta del dispositivo ('+e.message+')'; $('gh-check').disabled=false; }
  }
}
async function ghCheck(){
  ghArmed=false; clearTimeout(ghTimer); $('gh-check').disabled=true;
  try{ ghRender(await ghFetch('/api/fw/check','POST')); ghTimer=setTimeout(ghPoll,800); }
  catch(e){ $('gh-msg').textContent='Error: '+e.message; $('gh-check').disabled=false; }
}
async function ghInstall(){
  // Doble confirmación: el primer clic arma el botón, el segundo instala
  if(!ghArmed){
    ghArmed=true; ghRender(ghLast);
    setTimeout(()=>{ if(ghArmed){ ghArmed=false; if(ghLast) ghRender(ghLast); } },8000);
    return;
  }
  ghArmed=false; ghBusy=true; $('gh-install').disabled=true;
  try{ ghRender(await ghFetch('/api/fw/install?tag='+encodeURIComponent(ghSelTag()),'POST')); ghTimer=setTimeout(ghPoll,700); }
  catch(e){ ghBusy=false; if(ghLast) ghRender(ghLast); $('gh-msg').textContent='Error: '+e.message; }
  $('gh-install').disabled=false;                // si se está instalando, ghRender ya lo ha ocultado
}
function ghWaitReboot(){
  // Esperar a que el dispositivo vuelva a responder y recargar con la versión nueva
  ghBusy=false;
  const t0=Date.now();
  const probe=()=>fetch('/api/status',{cache:'no-store'}).then(r=>{
    if(r.ok) location.reload(); else throw 0;
  }).catch(()=>{ if(Date.now()-t0<120000) setTimeout(probe,2000); });
  setTimeout(probe,6000);
}
ghPoll();
</script></body></html>)";

    server.send_P(200, "text/html; charset=utf-8", OTA_PAGE_HTML);
}

static void handle_chart() {
    REQ_TAG();
    // Página servida en chunks para no agotar el heap del ESP32
    server.setContentLength(CONTENT_LENGTH_UNKNOWN);
    server.sendHeader("Content-Type", "text/html; charset=utf-8");
    server.send(200);

    // ── HEAD + estilos ────────────────────────────────────────────────────
    server.sendContent(R"=EOF=(<!DOCTYPE html><html lang="es"><head>
<meta charset="UTF-8">
<meta name="viewport" content="width=device-width,initial-scale=1">
<title>Deye – Gráfica diaria</title>
<script src="/assets/chart.js"></script>
<script src="/assets/chart-annotation.js"></script>
<style>
:root{
  --bg:#0d1117;--card:#161b22;--muted:#6e7681;--white:#eaeaea;
  --pv:#f5c518;--grid:#4a9eff;--batt:#2ecc71;--load:#bb6bd9;
  --soc:#1a56db;--exp:#e88080;--ok:#2ecc71;--err:#e74c3c;
  --border:#21262d;--accent:#4a9eff
}
*{box-sizing:border-box;margin:0;padding:0}
body{background:var(--bg);color:var(--white);font-family:system-ui,sans-serif;
     min-height:100vh;display:flex;flex-direction:column}
header{background:var(--card);border-bottom:1px solid var(--border);
       padding:10px 16px;display:flex;align-items:center;gap:12px;flex-wrap:wrap}
header h1{font-size:1rem;color:var(--white);flex:1}
.nav-bar{display:flex;align-items:center;gap:8px}
.nav-btn{background:var(--border);border:none;color:var(--accent);
         padding:6px 14px;border-radius:6px;cursor:pointer;font-size:.9rem;
         transition:background .2s}
.nav-btn:hover{background:#2d333b}
.nav-btn:disabled{opacity:.4;cursor:default}
#date-lbl{font-size:.95rem;color:var(--white);min-width:140px;text-align:center}
.today-badge{background:var(--accent);color:#fff;border-radius:4px;
             font-size:.7rem;padding:2px 6px;margin-left:4px}
main{flex:1;padding:12px 16px;display:flex;flex-direction:column;gap:12px}
.chart-card{background:var(--card);border:1px solid var(--border);
            border-radius:10px;padding:12px}
.chart-card h2{font-size:.75rem;text-transform:uppercase;letter-spacing:.06em;
               color:var(--muted);margin-bottom:10px}
.chart-wrap{position:relative;height:260px}
.no-data-overlay{
  display:none;position:absolute;inset:0;
  align-items:center;justify-content:center;flex-direction:column;gap:8px;
  background:rgba(13,17,23,.65);border-radius:6px;pointer-events:none}
.no-data-overlay.visible{display:flex}
.no-data-icon{font-size:2.2rem;opacity:.35}
.no-data-txt{color:var(--muted);font-size:.85rem}
.donut-row{display:flex;gap:12px;flex-wrap:wrap}
.donut-box{display:flex;flex-direction:column;align-items:center;gap:6px;
           background:var(--card);border:1px solid var(--border);
           border-radius:10px;padding:12px;flex:1 1 180px;min-width:0}
.donut-box svg{display:block;width:100%;max-width:220px;height:auto}
.donut-box h3{font-size:.7rem;text-transform:uppercase;letter-spacing:.06em;
              color:var(--muted)}
.leg{display:grid;grid-template-columns:1fr 1fr;gap:2px 10px;
     margin-top:4px;font-size:.7rem;width:100%}
.leg-item{display:flex;align-items:center;gap:4px}
.leg-dot{width:8px;height:8px;border-radius:2px;flex-shrink:0}
footer{text-align:center;color:var(--muted);font-size:.7rem;
       padding:10px;border-top:1px solid var(--border)}
footer a{color:var(--accent);text-decoration:none}
#status{position:fixed;bottom:28px;right:12px;
        background:var(--card);border:1px solid var(--border);
        border-radius:6px;padding:4px 10px;font-size:.7rem;color:var(--muted)}
#status-dot{display:inline-block;width:7px;height:7px;border-radius:50%;
            background:var(--muted);margin-right:5px;transition:background .3s}
</style>
<link rel="manifest" href="/manifest.json">
<meta name="theme-color" content="#0d1117">
<meta name="apple-mobile-web-app-capable" content="yes">
<meta name="apple-mobile-web-app-status-bar-style" content="black-translucent">
<link rel="apple-touch-icon" href="/icon.svg">
</head><body>)=EOF=");

    // ── HEADER ────────────────────────────────────────────────────────────
    server.sendContent(R"=EOF=(
<header>
  <h1>&#128200; Gr&aacute;fica diaria</h1>
  <div class="nav-bar">
    <button class="nav-btn" id="btn-prev" onclick="changeDay(-1)">&#8592;</button>
    <span id="date-lbl">--</span>
    <button class="nav-btn" id="btn-next" onclick="changeDay(1)" disabled>&#8594;</button>
  </div>
  <a href="/" class="nav-btn">&#8592; Dashboard</a>
</header>
<main>

<!-- Gráfica de potencias -->
<div class="chart-card">
  <h2>&#9889; Potencias (W)</h2>
  <div class="chart-wrap">
    <canvas id="chart-pwr"></canvas>
    <div id="no-data-pwr" class="no-data-overlay">
      <span class="no-data-icon">&#128202;</span>
      <span class="no-data-txt">Sin datos para este d&iacute;a</span>
    </div>
  </div>
</div>

<!-- Gráfica de SOC -->
<div class="chart-card">
  <h2>&#128267; Estado bater&iacute;a (%)</h2>
  <div class="chart-wrap" style="height:120px">
    <canvas id="chart-soc"></canvas>
    <div id="no-data-soc" class="no-data-overlay"></div>
  </div>
</div>

<!-- Donuts -->
<div class="donut-row">
  <div class="donut-box">
    <h3>Consumo</h3>
    <svg viewBox="0 0 110 110">
      <circle cx="55" cy="55" r="42" fill="none" stroke="#21262d" stroke-width="16"/>
      <circle id="dc-pv" cx="55" cy="55" r="42" fill="none" stroke="#2ecc71"
              stroke-width="16" stroke-dasharray="0 264" transform="rotate(-90 55 55)"
              style="transition:stroke-dasharray .6s"/>
      <circle id="dc-dis" cx="55" cy="55" r="42" fill="none" stroke="#4a9eff"
              stroke-width="16" stroke-dasharray="0 264" transform="rotate(-90 55 55)"
              style="transition:stroke-dasharray .6s"/>
      <circle id="dc-imp" cx="55" cy="55" r="42" fill="none" stroke="#bb6bd9"
              stroke-width="16" stroke-dasharray="0 264" transform="rotate(-90 55 55)"
              style="transition:stroke-dasharray .6s"/>
      <text x="55" y="51" text-anchor="middle" fill="#eaeaea"
            font-size="12" font-weight="700" font-family="system-ui">
        <tspan id="dc-total">--</tspan></text>
      <text x="55" y="64" text-anchor="middle" fill="#6e7681"
            font-size="9" font-family="system-ui">kWh</text>
    </svg>
    <div class="leg">
      <div class="leg-item"><div class="leg-dot" style="background:#2ecc71"></div>
        <span style="color:#6e7681">Solar dir.</span></div>
      <div class="leg-item" style="justify-content:flex-end">
        <span id="dl-pv" style="color:#2ecc71">--</span></div>
      <div class="leg-item"><div class="leg-dot" style="background:#4a9eff"></div>
        <span style="color:#6e7681">Descarga</span></div>
      <div class="leg-item" style="justify-content:flex-end">
        <span id="dl-dis" style="color:#4a9eff">--</span></div>
      <div class="leg-item"><div class="leg-dot" style="background:#bb6bd9"></div>
        <span style="color:#6e7681">Import.</span></div>
      <div class="leg-item" style="justify-content:flex-end">
        <span id="dl-imp" style="color:#bb6bd9">--</span></div>
    </div>
  </div>
  <div class="donut-box">
    <h3>Producci&oacute;n</h3>
    <svg viewBox="0 0 110 110">
      <circle cx="55" cy="55" r="42" fill="none" stroke="#21262d" stroke-width="16"/>
      <circle id="dp-lod" cx="55" cy="55" r="42" fill="none" stroke="#f5c518"
              stroke-width="16" stroke-dasharray="0 264" transform="rotate(-90 55 55)"
              style="transition:stroke-dasharray .6s"/>
      <circle id="dp-chg" cx="55" cy="55" r="42" fill="none" stroke="#1a56db"
              stroke-width="16" stroke-dasharray="0 264" transform="rotate(-90 55 55)"
              style="transition:stroke-dasharray .6s"/>
      <circle id="dp-exp" cx="55" cy="55" r="42" fill="none" stroke="#e88080"
              stroke-width="16" stroke-dasharray="0 264" transform="rotate(-90 55 55)"
              style="transition:stroke-dasharray .6s"/>
      <text x="55" y="51" text-anchor="middle" fill="#eaeaea"
            font-size="12" font-weight="700" font-family="system-ui">
        <tspan id="dp-total">--</tspan></text>
      <text x="55" y="64" text-anchor="middle" fill="#6e7681"
            font-size="9" font-family="system-ui">kWh</text>
    </svg>
    <div class="leg">
      <div class="leg-item"><div class="leg-dot" style="background:#f5c518"></div>
        <span style="color:#6e7681">Autocon.</span></div>
      <div class="leg-item" style="justify-content:flex-end">
        <span id="dl-lod" style="color:#f5c518">--</span></div>
      <div class="leg-item"><div class="leg-dot" style="background:#1a56db"></div>
        <span style="color:#6e7681">Carga bat.</span></div>
      <div class="leg-item" style="justify-content:flex-end">
        <span id="dl-chg" style="color:#1a56db">--</span></div>
      <div class="leg-item"><div class="leg-dot" style="background:#e88080"></div>
        <span style="color:#6e7681">Export.</span></div>
      <div class="leg-item" style="justify-content:flex-end">
        <span id="dl-exp" style="color:#e88080">--</span></div>
    </div>
  </div>
</div>
</main>

<footer>
  <a href="/">&#8592; Dashboard</a> &nbsp;|&nbsp;
  <a href="/admin">&#9881; Admin</a> &nbsp;|&nbsp;
  <a href="/update">&#8593; Firmware</a>
</footer>
<div id="status"><span id="status-dot"></span><span id="status-txt">Cargando...</span></div>)=EOF=");

    // ── SCRIPT ────────────────────────────────────────────────────────────
    server.sendContent(R"=EOF=(<script>
// ── Constantes ────────────────────────────────────────────────────────────
const CIRC     = 2 * Math.PI * 42;   // r=42
const REFRESH  = 30000;              // ms entre refrescos cuando es hoy
const COLORS   = {
  pv:'#f5c518', grid:'#4a9eff', batt:'#2ecc71', load:'#bb6bd9', soc:'#1a56db'
};

// ── Estado ────────────────────────────────────────────────────────────────
let currentDate = todayStr();   // YYYYMMDD
let lastTs      = 0;            // último timestamp recibido (para incrementales)
let refreshTimer = null;
let midnightTimer = null;

// ── Helpers de fecha ──────────────────────────────────────────────────────
function todayStr() {
  const d = new Date();
  return d.getFullYear().toString()
    + String(d.getMonth()+1).padStart(2,'0')
    + String(d.getDate()).padStart(2,'0');
}

function addDays(dateStr, n) {
  const d = new Date(
    parseInt(dateStr.slice(0,4)),
    parseInt(dateStr.slice(4,6))-1,
    parseInt(dateStr.slice(6,8))
  );
  d.setDate(d.getDate() + n);
  return d.getFullYear().toString()
    + String(d.getMonth()+1).padStart(2,'0')
    + String(d.getDate()).padStart(2,'0');
}

function isToday(dateStr) { return dateStr === todayStr(); }

function fmtDate(dateStr) {
  const MESES = ['Enero','Febrero','Marzo','Abril','Mayo','Junio',
                 'Julio','Agosto','Sept.','Octubre','Nov.','Dic.'];
  const d = new Date(
    parseInt(dateStr.slice(0,4)),
    parseInt(dateStr.slice(4,6))-1,
    parseInt(dateStr.slice(6,8))
  );
  const dias = ['Dom','Lun','Mar','Mié','Jue','Vie','Sáb'];
  return `${dias[d.getDay()]} ${d.getDate()} ${MESES[d.getMonth()]}`;
}

function tsToTime(ts) {
  const d = new Date(ts * 1000);
  return String(d.getHours()).padStart(2,'0') + ':' +
         String(d.getMinutes()).padStart(2,'0');
}

// ── Donut SVG ─────────────────────────────────────────────────────────────
function setDonut(ids, vals, total) {
  let offset = 0;
  ids.forEach((id, i) => {
    const el = document.getElementById(id);
    const frac = total > 0 ? Math.max(0, vals[i]) / total : 0;
    const len  = frac * CIRC;
    el.style.strokeDasharray = `${len.toFixed(2)} ${(CIRC-len).toFixed(2)}`;
    el.setAttribute('transform', `rotate(${(-90 + offset*360).toFixed(1)} 55 55)`);
    offset += frac;
  });
}

function updateDonuts(daily) {
  const pvDirect  = Math.max(0, daily.load - daily.bdis - daily.imp);
  const pvToLoad  = Math.max(0, daily.pv   - daily.exp  - daily.bchg);
  const conVals   = [pvDirect,  daily.bdis, daily.imp];
  const proVals   = [pvToLoad,  daily.bchg, daily.exp];

  setDonut(['dc-pv','dc-dis','dc-imp'], conVals, daily.load);
  setDonut(['dp-lod','dp-chg','dp-exp'], proVals, daily.pv);

  document.getElementById('dc-total').textContent = daily.load.toFixed(1);
  document.getElementById('dp-total').textContent = daily.pv.toFixed(1);

  const fmt = v => v.toFixed(2) + ' kWh';
  document.getElementById('dl-pv').textContent  = fmt(pvDirect);
  document.getElementById('dl-dis').textContent = fmt(daily.bdis);
  document.getElementById('dl-imp').textContent = fmt(daily.imp);
  document.getElementById('dl-lod').textContent = fmt(pvToLoad);
  document.getElementById('dl-chg').textContent = fmt(daily.bchg);
  document.getElementById('dl-exp').textContent = fmt(daily.exp);
}

// ── Charts.js ─────────────────────────────────────────────────────────────
const commonOpts = {
  responsive: true, maintainAspectRatio: false, animation: false,
  interaction: { mode:'index', intersect:false },
  plugins: { legend:{ labels:{ color:'#6e7681', boxWidth:12, font:{size:11} } },
             tooltip:{ backgroundColor:'#1c2128', titleColor:'#eaeaea',
                       bodyColor:'#eaeaea', borderColor:'#30363d', borderWidth:1 } },
  scales: {
    x: { ticks:{ color:'#6e7681', maxRotation:0, font:{size:10},
                 maxTicksLimit:13 },
         grid:{ color:'#21262d' } }
  }
};

// Gráfica de potencias
const pwrChart = new Chart(document.getElementById('chart-pwr'), {
  type: 'line',
  data: {
    labels: [],
    datasets: [
      { label:'PV',    data:[], borderColor:COLORS.pv,
        backgroundColor:COLORS.pv+'22', fill:true,
        borderWidth:1.5, pointRadius:0, tension:0.3 },
      { label:'Red',   data:[], borderColor:COLORS.grid,
        backgroundColor:COLORS.grid+'22', fill:true,
        borderWidth:1.5, pointRadius:0, tension:0.3 },
      { label:'Bat',   data:[], borderColor:COLORS.batt,
        backgroundColor:COLORS.batt+'22', fill:true,
        borderWidth:1.5, pointRadius:0, tension:0.3 },
      { label:'Carga', data:[], borderColor:COLORS.load,
        backgroundColor:COLORS.load+'22', fill:true,
        borderWidth:1.5, pointRadius:0, tension:0.3 },
    ]
  },
  options: {
    ...commonOpts,
    scales: {
      ...commonOpts.scales,
      y: { ticks:{ color:'#6e7681', font:{size:10},
                   callback: v => v >= 1000 ? (v/1000).toFixed(1)+'k' : v },
           grid:{ color:'#21262d' },
           // Línea de cero destacada
           afterDataLimits(scale) {
             const max = Math.max(scale.max, 100);
             const min = Math.min(scale.min, -100);
             scale.max = max; scale.min = min;
           }
      }
    },
    plugins: {
      ...commonOpts.plugins,
      tooltip: {
        ...commonOpts.plugins.tooltip
      },
      annotation: {
        annotations: {
          zeroLine: {
            type:'line', yMin:0, yMax:0,
            borderColor:'#4a9eff44', borderWidth:1, borderDash:[4,4]
          }
        }
      }
    }
  }
});

// Gráfica de SOC
const socChart = new Chart(document.getElementById('chart-soc'), {
  type: 'line',
  data: {
    labels: [],
    datasets: [{
      label:'SOC %', data:[], borderColor:COLORS.soc,
      backgroundColor:COLORS.soc+'33', fill:true,
      borderWidth:2, pointRadius:0, tension:0.3
    }]
  },
  options: {
    ...commonOpts,
    scales: {
      ...commonOpts.scales,
      y: { min:0, max:100,
           ticks:{ color:'#6e7681', font:{size:10},
                   callback: v => v + '%' },
           grid:{ color:'#21262d' } }
    }
  }
});

// ── Sin datos ─────────────────────────────────────────────────────────────
function showNoData(visible) {
  document.getElementById('no-data-pwr').classList.toggle('visible', visible);
  document.getElementById('no-data-soc').classList.toggle('visible', visible);
}

// ── Carga de datos ────────────────────────────────────────────────────────
function appendData(records) {
  if (!records || records.length === 0) return;

  records.forEach(r => {
    const label = tsToTime(r.t);
    pwrChart.data.labels.push(label);
    pwrChart.data.datasets[0].data.push(r.pv);
    pwrChart.data.datasets[1].data.push(r.grid);
    // batería: positivo = descargando, negativo = cargando (RAW del inversor)
    pwrChart.data.datasets[2].data.push(r.batt);
    pwrChart.data.datasets[3].data.push(r.load);

    socChart.data.labels.push(label);
    socChart.data.datasets[0].data.push(r.soc);

    lastTs = r.t;
  });

  pwrChart.update('none');   // sin animación para incrementales
  socChart.update('none');
}

let viewGen = 0;   // cambia con cada día mostrado: lo que llegue de una vista anterior se descarta

async function loadDay(dateStr, incremental = false) {
  const gen = viewGen;
  try {
    let url = `/api/history?date=${dateStr}&granularity=5min`;
    if (incremental && lastTs > 0) url += `&from_ts=${lastTs}`;

    const res = await fetch(url);
    if (!res.ok) throw new Error(`HTTP ${res.status}`);
    const data = await res.json();
    if (gen !== viewGen) return;   // mientras llegaba se ha cambiado de día

    if (!incremental) {
      // Carga completa: limpiar y rellenar desde cero
      pwrChart.data.labels   = [];
      socChart.data.labels   = [];
      pwrChart.data.datasets.forEach(ds => ds.data = []);
      socChart.data.datasets[0].data = [];
      lastTs = 0;
      // Renderizar vacío ahora; appendData lo rellena si hay datos
      pwrChart.update('none');
      socChart.update('none');
    }

    const hasRecords = data.records && data.records.length > 0;
    appendData(data.records);

    // "Sin datos" aparece solo en cargas completas; se quita en cuanto llega algo (p. ej. tras medianoche)
    if (hasRecords) showNoData(false);
    else if (!incremental) showNoData(true);

    // Actualizar donuts siempre (también en incrementales)
    if (data.daily) {
      updateDonuts({
        pv:   data.daily.pv,
        exp:  data.daily.exp,
        imp:  data.daily.imp,
        load: data.daily.load,
        bchg: data.daily.bchg,
        bdis: data.daily.bdis,
      });
    }

    // Status
    const isInc = incremental && data.new_records > 0;
    document.getElementById('status-dot').style.background = '#2ecc71';
    document.getElementById('status-txt').textContent =
      isInc
        ? `+${data.new_records} nuevos · ${new Date().toLocaleTimeString('es-ES')}`
        : `Actualizado ${new Date().toLocaleTimeString('es-ES')}`;

  } catch(err) {
    if (gen !== viewGen) return;
    document.getElementById('status-dot').style.background = '#e74c3c';
    document.getElementById('status-txt').textContent = 'Error: ' + err.message;
  }
}

// ── Navegación ────────────────────────────────────────────────────────────
function updateNav() {
  const today  = todayStr();
  const isHoy  = isToday(currentDate);
  const prev   = addDays(currentDate, -1);
  // Limitar a 90 días atrás (capacidad del histórico)
  const minDate = addDays(today, -90);

  document.getElementById('date-lbl').innerHTML =
    fmtDate(currentDate) + (isHoy ? '<span class="today-badge">hoy</span>' : '');
  document.getElementById('btn-prev').disabled = currentDate <= minDate;
  document.getElementById('btn-next').disabled = isHoy;
}

function stopTimers() {
  clearInterval(refreshTimer);
  clearTimeout(midnightTimer);
}

// Muestra un día desde cero. Si es hoy, programa el refresco, salvo que entretanto se haya pedido otro
// día (con dos pulsaciones rápidas quedaban dos refrescos y uno devolvía la vista a hoy).
async function showDay(dateStr) {
  stopTimers();
  const gen = ++viewGen;
  currentDate = dateStr;
  lastTs = 0;
  updateNav();
  await loadDay(currentDate, false);
  if (gen === viewGen && isToday(currentDate)) scheduleRefresh();
}

function changeDay(delta) { showDay(addDays(currentDate, delta)); }

// ── Refresco incremental (solo cuando es hoy) ─────────────────────────────
function scheduleRefresh() {
  stopTimers();
  refreshTimer = setInterval(() => {
    // Era hoy y ha cambiado el día (00:00) → pasar al nuevo automáticamente
    const today = todayStr();
    if (currentDate !== today) showDay(today);
    else loadDay(currentDate, true);
  }, REFRESH);

  // Timer adicional exacto a medianoche para no depender del intervalo
  scheduleMidnight();
}

function scheduleMidnight() {
  const now  = new Date();
  const mdn  = new Date(now);
  mdn.setHours(24, 0, 5, 0);   // 00:00:05 del día siguiente
  const msUntil = mdn - now;
  midnightTimer = setTimeout(() => {
    // Mostrar el nuevo día automáticamente
    const newDay = todayStr();
    if (currentDate !== newDay) showDay(newDay);
  }, msUntil);
}

// ── Inicio ────────────────────────────────────────────────────────────────
updateNav();
// Si el último día con datos 5-min no es hoy, navegar a él directamente (viewGen: aún no se ha elegido otro)
fetch('/api/latest_date').then(r => r.json()).then(d => d.date).catch(() => null)
  .then(date => { if (viewGen === 0) showDay(date || currentDate); });
</script></body></html>)=EOF=");
}

// ═════════════════════════════════════════════════════════════════════════
// Ruta POST /update  →  Recepción del .bin y flasheo
// ═════════════════════════════════════════════════════════════════════════
// ═════════════════════════════════════════════════════════════════════════
// Actualización desde GitHub: /api/fw/status (GET), /api/fw/check y
// /api/fw/install (POST). Las tres exigen contraseña de administración; las
// POST, además, que la petición venga de esta misma página (anti-CSRF). La
// consulta y la descarga corren en tareas propias (fw_update.cpp): estos
// handlers solo las lanzan y devuelven el estado.
// ═════════════════════════════════════════════════════════════════════════
static void send_fw_status() {
    FwStatus st;
    fw_update_status(st);
    JsonDocument d;
    d["state"]      = fw_state_name(st.state);
    d["env"]        = st.env;
    d["current"]    = st.current;
    d["latest"]     = st.latest;
    d["notes_url"]  = st.notes_url;
    d["asset"]      = st.asset;
    d["size"]       = st.size;
    d["done"]       = st.done;
    d["has_digest"] = st.has_digest;
    d["error"]      = st.error;
    d["data_model"] = st.data_model;
    d["target"]     = st.target;
    FwReleaseInfo ri[FW_MAX_RELEASES];
    const int nr = fw_update_releases(ri, FW_MAX_RELEASES);
    JsonArray ra = d["releases"].to<JsonArray>();
    for (int i = 0; i < nr; i++) {
        JsonObject o = ra.add<JsonObject>();
        o["tag"]        = ri[i].tag;
        o["pre"]        = ri[i].prerelease;
        o["installed"]  = ri[i].installed;
        o["cmp"]        = (int)ri[i].cmp;
        o["size"]       = ri[i].size;
        o["has_digest"] = ri[i].has_digest;
    }
    String out;
    serializeJson(d, out);
    server.sendHeader("Cache-Control", "no-store");
    server.send(200, "application/json", out);
}

static void handle_fw_status() {
    if (!check_auth()) return;
    send_fw_status();
}

static void handle_fw_check() {
    if (!check_auth()) return;
    if (!check_same_origin()) return;
    if (!fw_update_check_async()) {
        server.send(409, "text/plain", "Ya hay una operación de actualización en curso");
        return;
    }
    send_fw_status();
}

static void handle_fw_install() {
    if (!check_auth()) return;
    if (!check_same_origin()) return;
    // ?tag=vX.Y.Z elige la versión (una de las que lista /api/fw/status); sin él, la última estable
    const String tag = server.arg("tag");
    if (!fw_update_install_async(tag.c_str())) {
        server.send(409, "text/plain",
                    "No hay una versión disponible para instalar, la etiqueta no es de la lista o hay otra operación en curso");
        return;
    }
    send_fw_status();
}

static void handle_update_post() {
    if (!s_ota_authed) {
        send_auth_denied_response();
        return;
    }
    s_ota_authed = false;           // vale para una sola subida: un POST posterior sin fichero no la hereda
    if (!s_ota_started || Update.hasError()) return;   // handle_upload() ya ha respondido
    server.sendHeader("Connection", "close");
    server.send(200, "text/plain", "OK");
    Store.flush();
    delay(500);
    ESP.restart();
}

static FwEnvScanner s_ota_env("");     // comprobación de placa de la subida en curso
static FwModelScanner s_ota_model;     // y de su modelo de datos (no se baja de modelo)
static bool s_ota_model_bad = false;   // la subida en curso es de un modelo inferior (ya se ha dejado de escribir)

static void handle_upload() {
    HTTPUpload& upload = server.upload();

    if (upload.status == UPLOAD_FILE_START) {
        // Verificar autenticación y origen antes de iniciar la actualización
        if (!same_origin_request()) {
            DBGSERIAL.println("[OTA] Rechazado: Origin/Referer no coincide (posible CSRF)");
            s_ota_authed = false;
            return;
        }
        String pw = Storage.loadAdminPassword();
        if (pw.isEmpty()) {
            DBGSERIAL.println("[OTA] Rechazado: sin contraseña de administración");
            s_ota_authed = false;
        } else if (auth_is_locked_out()) {
            DBGSERIAL.println("[OTA] Rechazado: demasiados intentos fallidos");
            s_ota_authed = false;
            auth_send_lockout_response();
            return;
        } else if (server.authenticate("admin", pw.c_str())) {
            auth_record_success();
            s_ota_authed = true;
        } else {
            auth_record_failure();
            s_ota_authed = false;
        }
        if (!s_ota_authed) {
            DBGSERIAL.println("[OTA] Rechazado: acceso denegado");
            return;
        }
        DBGSERIAL.printf("[OTA] Inicio: %s (%u bytes)\n",
                      upload.filename.c_str(), upload.totalSize);
        // Pedir overlay OTA a Core 1 y esperar confirmación antes de tocar flash
        extern volatile bool g_ota_request;
        extern volatile bool g_ota_active;
        s_ota_started = false;
        if (g_ota_request || g_ota_active) {
            DBGSERIAL.println("[OTA] Rechazado: hay otra actualización en curso");
            return;                 // se responde al terminar de recibir (UPLOAD_FILE_END)
        }
        g_ota_up_done  = 0;
        // La petición trae además las cabeceras del formulario (unos cientos de bytes): no se nota en el %
        g_ota_up_total = server.clientContentLength() > 0 ? server.clientContentLength() : 0;
        g_ota_request = true;
        uint32_t t0 = millis();
        while (!g_ota_active && (millis() - t0 < 1500)) delay(10);
        s_ota_env = FwEnvScanner(fw_env_marker() + FW_ENV_MARK_PREFIX_LEN);
        s_ota_model = FwModelScanner();
        s_ota_model_bad = false;
        s_ota_started = Update.begin(UPDATE_SIZE_UNKNOWN);
        if (!s_ota_started) {
            DBGSERIAL.print("[OTA] Error al iniciar: ");
            Update.printError(DBGSERIAL);
            g_ota_cancel = true;    // descongelar la pantalla (antes quedaba congelada hasta reiniciar)
        }

    } else if (upload.status == UPLOAD_FILE_WRITE) {
        if (!s_ota_authed || !s_ota_started) return;
        if (s_ota_model_bad) return;          // ya rechazada: se sigue recibiendo, pero no se escribe más
        if (Update.write(upload.buf, upload.currentSize) != upload.currentSize) {
            DBGSERIAL.print("[OTA] Error escribiendo: ");
            Update.printError(DBGSERIAL);
        }
        g_ota_up_done = upload.totalSize;
        s_ota_env.feed(upload.buf, upload.currentSize);
        s_ota_model.feed(upload.buf, upload.currentSize);
        if (s_ota_model.found() > 0 && !fw_model_allows(s_ota_model.found(), fw_data_model()))
            s_ota_model_bad = true;

    } else if (upload.status == UPLOAD_FILE_END) {
        if (!s_ota_authed) return;
        if (!s_ota_started) {
            server.send(409, "text/plain", "No se ha podido iniciar la actualización (¿hay otra en curso?). No se ha instalado nada.");
            return;
        }
        // La imagen debe ser de esta placa: el chip y la cabecera no distinguen las dos JC1060P470.
        // Se decide ANTES de Update.end(), que es lo que la deja como próximo arranque.
        if (s_ota_env.result() == FwEnvCheck::MISMATCH) {
            DBGSERIAL.printf("[OTA] Rechazado: el binario es del entorno «%s», este equipo es «%s»\n",
                             s_ota_env.foreign(), FW_ENV_NAME);
            Update.abort();
            g_ota_cancel = true;
            server.send(409, "text/plain",
                        String("Binario de otra placa («") + s_ota_env.foreign() +
                        "»). Este equipo es «" + FW_ENV_NAME + "»: no se ha instalado nada.");
            return;
        }
        if (s_ota_env.result() == FwEnvCheck::NOT_FOUND)
            DBGSERIAL.println("[OTA] Aviso: el binario no trae marca de placa (firmware anterior a 4.4.2)");
        // Modelo de datos: no se baja de modelo (la imagen sin marca cuenta como el de referencia)
        if (s_ota_model_bad || !fw_model_allows(s_ota_model.effective(), fw_data_model())) {
            DBGSERIAL.printf("[OTA] Rechazado: modelo de datos %d < %d instalado\n",
                             s_ota_model.effective(), fw_data_model());
            Update.abort();
            g_ota_cancel = true;
            server.send(409, "text/plain",
                        String("Esa versión usa un modelo de datos más antiguo (") + s_ota_model.effective() +
                        ") que el instalado (" + fw_data_model() + "): no se puede volver atrás. No se ha instalado nada.");
            return;
        }
        if (Update.end(true)) {
            DBGSERIAL.printf("[OTA] Completado: %u bytes. Reiniciando.\n",
                          upload.totalSize);
        } else {
            DBGSERIAL.print("[OTA] Error al finalizar: ");
            Update.printError(DBGSERIAL);
            g_ota_cancel = true;    // descongelar la pantalla
            server.send(500, "text/plain",
                        String("Error OTA: ") + Update.errorString());
        }

    } else if (upload.status == UPLOAD_FILE_ABORTED) {
        // Conexión cortada a mitad de la subida: aquí no se llama a handle_update_post(). Sin esto la
        // pantalla quedaba congelada y las subidas siguientes fallaban hasta reiniciar.
        if (!s_ota_authed) return;
        s_ota_authed = false;
        if (!s_ota_started) return;
        s_ota_started = false;
        DBGSERIAL.println("[OTA] Subida interrumpida: no se ha instalado nada");
        Update.abort();
        g_ota_cancel = true;
    }
}

// ── HTML escape: sustituye &, <, >, ", ' para evitar XSS en atributos ────
static String html_escape(const char* s) {
    String out;
    while (*s) {
        switch (*s) {
            case '&':  out += "&amp;";  break;
            case '<':  out += "&lt;";   break;
            case '>':  out += "&gt;";   break;
            case '"':  out += "&quot;"; break;
            case '\'': out += "&#39;";  break;
            default:   out += *s;       break;
        }
        ++s;
    }
    return out;
}

static String sanitize_mdns(const String& s) {
    String out;
    out.reserve(s.length());
    for (size_t i = 0; i < s.length(); i++) {
        char c = s[i];
        if (c >= 'A' && c <= 'Z') c += 32;
        if ((c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '-') out += c;
    }
    while (out.length() && out[0] == '-') out.remove(0, 1);
    while (out.length() && out[out.length()-1] == '-') out.remove(out.length()-1);
    return out;
}

static bool is_valid_ipv4(const String& s) {
    int octets = 0;
    int val = 0;
    int digits = 0;
    for (size_t i = 0; i <= s.length(); i++) {
        char c = (i < s.length()) ? s[i] : '.';
        if (c == '.') {
            if (digits == 0 || val > 255) return false;
            octets++;
            val = 0;
            digits = 0;
        } else if (c >= '0' && c <= '9') {
            val = val * 10 + (c - '0');
            digits++;
            if (digits > 3) return false;
        } else {
            return false;
        }
    }
    return octets == 4;
}

// ═════════════════════════════════════════════════════════════════════════
// Ruta GET /admin  →  Panel de administración (protegido por contraseña)
// ═════════════════════════════════════════════════════════════════════════
// Lo guardado difiere de lo que el equipo usa desde que arrancó (g_cfg): WiFi, datalogger o nombre mDNS.
// Son los ajustes que se pueden cambiar por la web y solo se leen al arrancar.
static bool restart_pending() {
    AppConfig c{}; Storage.loadConfig(c);
    return strcmp(c.wifi_ssid, g_cfg.wifi_ssid) || strcmp(c.wifi_pass, g_cfg.wifi_pass) ||
           strcmp(c.mdns_hostname, g_cfg.mdns_hostname) || strcmp(c.logger_ip, g_cfg.logger_ip) ||
           c.logger_serial != g_cfg.logger_serial;
}

static void handle_admin_get() {
    if (!check_auth()) return;

    AppConfig       cfg   = {}; Storage.loadConfig(cfg);
    ChartConfig     ccfg  = Storage.loadChartConfig();
    TelegramConfig  tgcfg = Storage.loadTelegramConfig();
    BacklightConfig blcfg = Storage.loadBacklightConfig();
    bool saved = server.hasArg("saved");

    server.setContentLength(CONTENT_LENGTH_UNKNOWN);
    server.sendHeader("Content-Type", "text/html; charset=utf-8");
    server.send(200);

    // ── HEAD + CSS + JS ───────────────────────────────────────────────────
    server.sendContent(R"=EOF=(<!DOCTYPE html><html lang="es"><head>
<meta charset="UTF-8"><meta name="viewport" content="width=device-width,initial-scale=1">
<title>Admin – Deye Monitor</title>
<style>
:root{--bg:#0d1117;--card:#161b22;--accent:#4a9eff;--ok:#2ecc71;
      --warn:#f5c518;--muted:#6e7681;--white:#eaeaea;--border:#21262d}
*{box-sizing:border-box;margin:0;padding:0}
body{background:var(--bg);color:var(--white);font-family:system-ui,sans-serif;
     padding:16px;max-width:700px;margin:0 auto 60px}
h1{font-size:1.05rem;color:var(--accent);margin-bottom:14px;text-align:center}
.card{background:var(--card);border:1px solid var(--border);border-radius:10px;
      padding:14px;margin-bottom:10px}
.card h2{font-size:.72rem;text-transform:uppercase;letter-spacing:.08em;
         color:var(--accent);margin-bottom:12px}
.row{display:flex;align-items:center;gap:8px;margin-bottom:9px}
.lbl{min-width:140px;font-size:.8rem;color:var(--muted);flex-shrink:0}
input[type=text],input[type=number],select{background:#21262d;border:1px solid var(--border);
                 border-radius:6px;color:var(--white);padding:6px 10px;font-size:.85rem;flex:1}
input[type=range]{flex:1;accent-color:var(--accent)}
output{min-width:52px;font-size:.8rem;color:var(--white);font-family:monospace}
.cb-row{display:flex;align-items:center;gap:8px;margin-bottom:8px}
.cb-row label{font-size:.85rem;color:var(--white)}
input[type=checkbox]{accent-color:var(--accent);width:15px;height:15px}
.info{font-size:.8rem;color:var(--muted)}
.banner{padding:9px 13px;border-radius:8px;margin-bottom:12px;font-size:.85rem}
.ok-b{background:#1a3a2a;border:1px solid var(--ok);color:var(--ok)}
.warn-b{background:#2d1f0e;border:1px solid var(--warn);color:var(--warn)}
.actions{display:flex;gap:10px;margin-top:14px}
.btn{border:none;border-radius:6px;padding:9px 18px;font-size:.9rem;
     cursor:pointer;flex:1;font-weight:600}
.btn-save{background:#1f6feb;color:#fff}.btn-save:hover{background:#388bfd}
.btn-rst{background:#2d1f0e;color:#f5c518;border:1px solid #5a3e10}
.btn-danger{background:#2d0e0e;color:#e74c3c;border:1px solid #5a1010}
a.back{color:var(--accent);font-size:.8rem;display:block;text-align:center;
       margin-top:14px;text-decoration:none}
</style>
<script>
function fmtPct(v){return(+v)+'%';}
function fmtKW(v){return(+v)+' kW';}
function fmtS10(v){return(+v*10)+'s';}
function fmtH(v){v=+v;return(v<10?'0':'')+v+'h';}
</script>
</head><body>)=EOF=");

    // ── Helpers locales ──────────────────────────────────────────────────
    // Envía un campo de rango: etiqueta, nombre, min, max, valor actual, fn formato, unidad
    auto send_range = [](const char* lbl, const char* name,
                         int mn, int mx, int val, const char* fn,
                         int disp, const char* unit) {
        server.sendContent("<div class='row'><span class='lbl'>");
        server.sendContent(lbl);
        server.sendContent("</span><input type='range' name='");
        server.sendContent(name);
        char b[40]; snprintf(b, sizeof(b), "' min='%d' max='%d' value='%d'", mn, mx, val);
        server.sendContent(b);
        server.sendContent(" oninput='this.nextElementSibling.textContent=");
        server.sendContent(fn);
        server.sendContent("(this.value)'><output>");
        char v[12]; snprintf(v, sizeof(v), "%d%s", disp, unit);
        server.sendContent(v);
        server.sendContent("</output></div>");
    };
    // Envía un checkbox
    auto send_cb = [](const char* name, const char* id,
                      bool chk, const char* lbl) {
        server.sendContent("<div class='cb-row'><input type='checkbox' name='");
        server.sendContent(name);
        server.sendContent("' id='");
        server.sendContent(id);
        server.sendContent("'");
        if (chk) server.sendContent(" checked");
        server.sendContent("><label for='");
        server.sendContent(id);
        server.sendContent("'>");
        server.sendContent(lbl);
        server.sendContent("</label></div>");
    };

    // ── Título + banner ───────────────────────────────────────────────────
    server.sendContent("<h1>&#9881; Administraci&oacute;n &ndash; Deye Monitor</h1>");
    if (saved)
        server.sendContent("<div class='banner ok-b'>&#10003; Configuraci&oacute;n guardada.</div>");
    if (restart_pending())
        server.sendContent("<div class='banner warn-b'>&#9888; Hay cambios en la WiFi, el datalogger o el nombre mDNS "
                           "que se aplicar&aacute;n al reiniciar (bot&oacute;n al final de la p&aacute;gina).</div>");

    server.sendContent("<form method='post' action='/admin'>");

    // ── Red ───────────────────────────────────────────────────────────────
    {
        String _s = "<div class='card'><h2>&#128267; WiFi y red</h2>"
                    "<p class='info'>WiFi: <strong style='color:var(--white)'>";
        _s += html_escape(cfg.wifi_ssid);
        _s += "</strong> &mdash; Configurable desde la pantalla t&aacute;ctil.</p>"
              "<div class='row'><span class='lbl'>Nombre mDNS</span>"
              "<input type='text' name='mdns_host' value='";
        _s += html_escape(cfg.mdns_hostname);
        _s += "' maxlength='31' placeholder='inversor'></div>"
              "<p class='info'>Accede al dispositivo en la red como <strong style='color:var(--white)'>";
        _s += html_escape(cfg.mdns_hostname);
        _s += "</strong>.local &mdash; Requiere reinicio para aplicar.</p></div>";
        server.sendContent(_s);
    }

    // ── Inversor ──────────────────────────────────────────────────────────
    {
        String _s = "<div class='card'><h2>&#128268; Inversor / Datalogger</h2>"
                    "<div class='row'><span class='lbl'>IP Logger</span>"
                    "<input type='text' name='logger_ip' value='";
        _s += html_escape(cfg.logger_ip);
        _s += "' maxlength='23'></div>"
              "<div class='row'><span class='lbl'>N&ordm; Serie (decimal)</span>"
              "<input type='text' name='logger_serial' value='";
        char _b[12]; snprintf(_b, sizeof(_b), "%lu", (unsigned long)cfg.logger_serial);
        _s += _b;
        _s += "' maxlength='15'></div>";
        // Capacidad del inversor (reg. 204): lo leído y su conversión a Wh, o «aún sin leer»
        char _cap[96];
        if (g_batt_cap_ah > 0)
            snprintf(_cap, sizeof(_cap), " (inversor: %u Ah &rarr; %lu Wh)", (unsigned)g_batt_cap_ah,
                     (unsigned long)((uint32_t)g_batt_cap_ah * cfg.bat_vnom_dv / 10u));
        else
            snprintf(_cap, sizeof(_cap), " (a&uacute;n sin leer del inversor)");
        char _n[1000];
        snprintf(_n, sizeof(_n),
            "<div class='row'><span class='lbl'>Inv. m&aacute;x. W</span>"
            "<input type='number' name='inv_max_w' min='1' max='65535' value='%u'></div>"
            "<div class='row'><span class='lbl'>Red m&aacute;x. W</span>"
            "<input type='number' name='grid_max_w' min='1' max='65535' value='%u'></div>"
            "<div class='row'><span class='lbl'>Cap. bat. Wh</span>"
            "<input type='number' name='bat_cap_w' min='1' max='65535' value='%u'></div>"
            "<div class='row'><span class='lbl'>Cap. del inversor</span>"
            "<label><input type='checkbox' name='bat_cap_auto' value='1'%s> Usar la capacidad configurada en el inversor%s</label></div>"
            "<div class='row'><span class='lbl'>Tensi&oacute;n nominal V</span>"
            "<input type='number' name='bat_vnom' min='10' max='100' step='0.1' value='%u.%u'></div>"
            "</div>",
            (unsigned)cfg.inv_max_w, (unsigned)cfg.grid_max_w, (unsigned)cfg.bat_cap_w,
            cfg.bat_cap_auto ? " checked" : "", _cap,
            (unsigned)(cfg.bat_vnom_dv / 10), (unsigned)(cfg.bat_vnom_dv % 10));
        _s += _n;
        server.sendContent(_s);
    }

    // ── Gráfica ───────────────────────────────────────────────────────────
    server.sendContent("<div class='card'><h2>&#128200; Gr&aacute;fica</h2>");
    send_cb("ch_auto", "cha", ccfg.autoscale, "Autoescalado");
    send_range("M&aacute;x kW", "ch_kw", 1, 20, ccfg.max_kw, "fmtKW",
               ccfg.max_kw, " kW");
    server.sendContent("</div>");

    // ── Telegram ──────────────────────────────────────────────────────────
    {
        String _s = "<div class='card'><h2>&#128276; Telegram</h2>"
                    "<div class='row'><span class='lbl'>Bot Token</span>"
                    "<input type='text' name='tg_token' value='";
        _s += html_escape(tgcfg.token);
        _s += "' maxlength='63'></div>"
              "<div class='row'><span class='lbl'>Chat ID</span>"
              "<input type='text' name='tg_chatid' value='";
        _s += html_escape(tgcfg.chat_id);
        _s += "' maxlength='31'></div>";
        server.sendContent(_s);
    }
    send_range("Aviso bater&iacute;a", "tg_bwarn", 5, 95,
               tgcfg.batt_warn, "fmtPct",
               tgcfg.batt_warn, "%");
    send_range("Alerta cr&iacute;tica", "tg_batt", 5, 50,
               tgcfg.batt_threshold, "fmtPct",
               tgcfg.batt_threshold, "%");
    send_cb("tg_solar", "tgs", tgcfg.notify_solar,
            "Notificar inicio/fin solar");
    send_cb("tg_grid",  "tgg", tgcfg.notify_grid,
            "Notificar corte/restauraci&oacute;n red");
    send_cb("tg_log",   "tgl", tgcfg.notify_logger,
            "Notificar fallo logger");
    send_cb("tg_rep",   "tgr", tgcfg.notify_report,
            "Informe diario a las 21:00");
    server.sendContent("</div>");

    // ── MQTT / Home Assistant (DEYE-30) ───────────────────────────────────
    {
        const MqttConfig mq = Storage.loadMqttConfig();
        String _s = "<div class='card'><h2>&#128225; MQTT / Home Assistant</h2>";
        server.sendContent(_s);
        send_cb("mq_on", "mqo", mq.enabled, "Publicar en MQTT (con autodescubrimiento de Home Assistant)");
        _s = "<div class='row'><span class='lbl'>Broker</span>"
             "<input type='text' name='mq_host' placeholder='192.168.1.10' maxlength='63' value='";
        _s += html_escape(mq.host);
        _s += "'></div><div class='row'><span class='lbl'>Puerto</span>"
              "<input type='number' name='mq_port' min='1' max='65535' value='";
        _s += String((unsigned)mq.port);
        _s += "'></div><div class='row'><span class='lbl'>Usuario</span>"
              "<input type='text' name='mq_user' maxlength='31' value='";
        _s += html_escape(mq.user);
        _s += "'></div><div class='row'><span class='lbl'>Contrase&ntilde;a</span>"
              "<input type='password' name='mq_pass' maxlength='63' autocomplete='new-password' placeholder='";
        _s += mq.pass[0] ? "(guardada: dejar vac&iacute;o para conservarla)" : "(sin contrase&ntilde;a)";
        _s += "'></div><div class='row'><span class='lbl'>Prefijo</span>"
              "<input type='text' name='mq_pref' maxlength='31' value='";
        _s += html_escape(mq.prefix);
        _s += "'></div>";
        server.sendContent(_s);
        send_cb("mq_clearpass", "mqc", false, "Borrar la contrase&ntilde;a guardada");
        send_cb("mq_prof", "mqp", mq.allow_profile,
                "Permitir que Home Assistant cambie el perfil del inversor (selector; requiere tambi&eacute;n "
                "&laquo;Permitir cambios en el inversor&raquo; en la pantalla)");
        _s = "<div class='row'><span class='lbl'>Estado</span><span>";
        _s += mqtt_connected() ? "conectado" : "desconectado";
        _s += "</span></div></div>";
        server.sendContent(_s);
    }

    // ── Pantalla ──────────────────────────────────────────────────────────
    server.sendContent("<div class='card'><h2>&#128261; Pantalla</h2>");
    send_range("Brillo operaci\xC3\xB3n", "bl_op",   10, 100,
               blcfg.op_pct,      "fmtPct", blcfg.op_pct,      "%");
    send_range("Brillo diurno",   "bl_norm",   0, 100,
               blcfg.normal_pct,  "fmtPct", blcfg.normal_pct,  "%");
    send_range("Brillo reducido", "bl_red",    0, 100,
               blcfg.reduced_pct, "fmtPct", blcfg.reduced_pct, "%");
    send_cb("bl_inact", "bli", blcfg.inactivity_enabled,
            "Reducir brillo con inactividad");
    send_range("Tiempo espera", "bl_isecs", 1, 18,
               blcfg.inactivity_div10, "fmtS10",
               blcfg.inactivity_div10 * 10, "s");
    send_cb("bl_night", "bln", blcfg.night_enabled,
            "Horario nocturno");
    // Inicio y fin de noche usan fmtH (padding con cero)
    server.sendContent("<div class='row'><span class='lbl'>Inicio noche</span>"
        "<input type='range' name='bl_nstart' min='0' max='23' value='");
    { char b[4]; snprintf(b, sizeof(b), "%d", (int)blcfg.night_start_h);
      server.sendContent(b); }
    server.sendContent("' oninput='this.nextElementSibling.textContent=fmtH(this.value)'>"
        "<output>");
    { char b[6]; snprintf(b, sizeof(b), "%02dh", (int)blcfg.night_start_h);
      server.sendContent(b); }
    server.sendContent("</output></div>"
        "<div class='row'><span class='lbl'>Fin noche</span>"
        "<input type='range' name='bl_nend' min='0' max='23' value='");
    { char b[4]; snprintf(b, sizeof(b), "%d", (int)blcfg.night_end_h);
      server.sendContent(b); }
    server.sendContent("' oninput='this.nextElementSibling.textContent=fmtH(this.value)'>"
        "<output>");
    { char b[6]; snprintf(b, sizeof(b), "%02dh", (int)blcfg.night_end_h);
      server.sendContent(b); }
    server.sendContent("</output></div>");
    // DEYE-54: reloj grande cuando la pantalla está en reposo
    send_cb("clock_mode", "clk", clock_mode_enabled(), "Reloj en reposo");
    server.sendContent("</div>");

    // ── Tiempo (Open-Meteo) ───────────────────────────────────────────────
    // La búsqueda de la ciudad la hace el navegador contra el geocodificador de Open-Meteo;
    // el equipo solo guarda las coordenadas.
    {
        const WeatherConfig wc = Storage.loadWeatherConfig();
        server.sendContent("<div class='card'><h2>&#9925; Tiempo</h2>"
            "<p class='info' style='margin-bottom:10px'>Icono y temperatura en la barra del inicio y en el reloj en reposo; "
            "al tocarlos, la previsi&oacute;n de hoy y ma&ntilde;ana. Datos de "
            "<a href='https://open-meteo.com/' target='_blank' rel='noopener'>Open-Meteo</a>.</p>");
        send_cb("wx_on", "wxon", wc.enabled, "Mostrar el tiempo");
        char b[16];
        const bool have = wx_valid_coords(wc.lat, wc.lon);
        server.sendContent("<div class='row'><span class='lbl'>Buscar ciudad</span>"
            "<input type='text' id='wx_q' placeholder='Madrid' style='flex:1'>"
            "<button type='button' class='btn btn-save' style='flex:0' onclick='wxFind()'>Buscar</button></div>"
            "<div id='wx_res' style='display:flex;flex-wrap:wrap'></div>"
            "<p class='info' id='wx_pl'>");
        // Localidad elegida (aquí o en la pantalla); al cambiar las coordenadas a mano se olvida
        server.sendContent(wc.place[0] ? "Localidad: " : (have ? "Coordenadas escritas a mano" : ""));
        if (wc.place[0]) server.sendContent(html_escape(wc.place));
        server.sendContent("</p><input type='hidden' name='wx_place' id='wx_place' value='");
        server.sendContent(html_escape(wc.place));
        server.sendContent("'>"
            "<div class='row'><span class='lbl'>Latitud</span>"
            "<input type='text' name='wx_lat' id='wx_lat' maxlength='9' placeholder='40.4168' oninput='wxHand()' value='");
        if (have) { snprintf(b, sizeof(b), "%.4f", (double)wc.lat); server.sendContent(b); }
        server.sendContent("'></div><div class='row'><span class='lbl'>Longitud</span>"
            "<input type='text' name='wx_lon' id='wx_lon' maxlength='9' placeholder='-3.7038' oninput='wxHand()' value='");
        if (have) { snprintf(b, sizeof(b), "%.4f", (double)wc.lon); server.sendContent(b); }
        server.sendContent("'></div><div class='row'><span class='lbl'>Placas (kWp)</span>"
            "<input type='text' name='wx_kwp' maxlength='5' placeholder='0' value='");
        if (wc.kwp > 0) { snprintf(b, sizeof(b), "%.1f", (double)wc.kwp); server.sendContent(b); }
        server.sendContent("'></div><div class='row'><span class='lbl'>Inclinaci&oacute;n (&deg;)</span>"
            "<input type='number' name='wx_tilt' min='0' max='90' value='");
        snprintf(b, sizeof(b), "%u", (unsigned)wc.tilt);
        server.sendContent(b);
        server.sendContent("'></div><div class='row'><span class='lbl'>Orientaci&oacute;n</span>"
            "<select name='wx_az' style='flex:1'>");
        {
            const char* names = WX_AZ_OPTIONS;      // separados por '\n', como los quiere el desplegable de LVGL
            for (int i = 0; i < WX_AZ_COUNT; i++) {
                const int len = (int)strcspn(names, "\n");
                char o[64];
                snprintf(o, sizeof(o), "<option value='%d'%s>%.*s</option>", wx_az_deg(i),
                         wx_az_deg(i) == wc.azimuth ? " selected" : "", len, names);
                server.sendContent(o);
                names += len + (names[len] ? 1 : 0);
            }
        }
        server.sendContent("</select></div>"
            "<p class='info'>Con la potencia pico de las placas, su inclinaci&oacute;n (0: tumbadas) y hacia d&oacute;nde "
            "miran se estima la producci&oacute;n del d&iacute;a a partir de la radiaci&oacute;n prevista "
            "(0 kWp: no estimar).</p></div>"
            "<script>"
            "function wxHand(){document.getElementById('wx_place').value='';"
            "document.getElementById('wx_pl').textContent='Coordenadas escritas a mano';}"
            "function wxFind(){var q=document.getElementById('wx_q').value.trim();"
            "var r=document.getElementById('wx_res');if(!q)return;r.textContent='Buscando...';"
            "fetch('https://geocoding-api.open-meteo.com/v1/search?count=5&language=es&name='+encodeURIComponent(q))"
            ".then(function(x){return x.json();}).then(function(j){r.textContent='';"
            "if(!j.results||!j.results.length){r.textContent='Sin resultados';return;}"
            "j.results.forEach(function(c){var a=document.createElement('button');a.type='button';"
            "a.className='btn btn-rst';a.style.margin='0 6px 6px 0';a.style.flex='0 0 auto';"
            "a.textContent=c.name+(c.admin1?', '+c.admin1:'')+(c.country?' ('+c.country+')':'');"
            "a.onclick=function(){document.getElementById('wx_lat').value=c.latitude.toFixed(4);"
            "document.getElementById('wx_lon').value=c.longitude.toFixed(4);r.textContent='';"
            "var n=c.name+((c.admin2||c.admin1)&&(c.admin2||c.admin1)!=c.name?', '+(c.admin2||c.admin1):'')+(c.country?', '+c.country:'');"
            "document.getElementById('wx_place').value=n.substring(0,47);"
            "document.getElementById('wx_pl').textContent='Localidad: '+n;};"
            "r.appendChild(a);});})"
            ".catch(function(){r.textContent='No se pudo buscar (sin Internet en el navegador)';});}"
            "</script>");
    }

    // ── Botón guardar ─────────────────────────────────────────────────────
    server.sendContent("<div class='actions'>"
        "<button type='submit' class='btn btn-save'>&#128190; Guardar cambios</button>"
        "</div></form>");

    // ── Copia de seguridad de la configuración ──────────────────────────────
    server.sendContent(
        "<div class='card'><h2>&#128190; Copia de seguridad</h2>"
        "<p class='info'>Incluye WiFi, inversor, Telegram, MQTT y pantalla — "
        "&uacute;til antes de una actualizaci&oacute;n o al sustituir el "
        "dispositivo. El fichero contiene credenciales en claro: gu&aacute;rdalo "
        "en un sitio seguro. La contrase&ntilde;a de este panel no se incluye "
        "(solo se cambia desde la pantalla t&aacute;ctil).</p>"
        "<div class='actions'>"
        "<a class='btn btn-save' style='text-decoration:none;text-align:center' "
        "href='/api/config/export'>&#11015; Descargar copia</a>"
        "</div>"
        "<div class='row' style='margin-top:10px'>"
        "<input type='file' id='cfg_file' accept='application/json' style='flex:1'>"
        "</div>"
        "<div class='actions'>"
        "<button type='button' class='btn btn-rst' onclick='importConfig()'>"
        "&#11014; Restaurar copia</button>"
        "</div>"
        "<p class='info' id='cfg_import_msg'></p></div>"
        "<script>"
        "function importConfig(){"
        "var f=document.getElementById('cfg_file').files[0];"
        "if(!f){alert('Elige primero un fichero .json');return;}"
        "if(!confirm('Esto sobrescribe la configuración actual (excepto la "
        "contraseña de este panel). ¿Continuar?'))return;"
        "var r=new FileReader();"
        "r.onload=function(){"
        "var m=document.getElementById('cfg_import_msg');"
        "fetch('/api/config/import',{method:'POST',body:r.result})"
        ".then(function(res){return res.text().then(function(t){"
        "if(!res.ok){m.textContent='Error: '+t;m.style.color='#e74c3c';}"
        "else if(t==='RESTART'){m.textContent='Restaurada. Pulsa «Reiniciar dispositivo», al final de la página, "
        "para aplicar la WiFi, el datalogger y el nombre mDNS.';m.style.color='var(--warn)';}"
        "else{m.textContent='Restaurada. Recarga la página para ver los "
        "valores nuevos.';m.style.color='var(--ok)';}"
        "});}).catch(function(){m.textContent='Error de red: comprueba la conexión y vuelve a intentarlo.';"
        "m.style.color='#e74c3c';});"
        "};"
        "r.readAsText(f);"
        "}"
        "</script>");

    // ── Copia de seguridad de datos históricos ──────────────────────────────
    server.sendContent(
        "<div class='card'><h2>&#128194; Copia de seguridad de datos hist&oacute;ricos</h2>"
        "<p class='info'>Descarga TODO el historial registrado en flash (medidas "
        "de 5 min, horarias y diarias) para restaurarlo en otro dispositivo con "
        "el mismo firmware. Solo compatible entre dispositivos con la misma "
        "versi&oacute;n de formato de almacenamiento.</p>"
        "<div class='actions'>"
        "<a class='btn btn-save' style='text-decoration:none;text-align:center' "
        "href='/api/data/export'>&#11015; Descargar datos</a>"
        "</div>"
        "<div class='row' style='margin-top:10px'>"
        "<input type='file' id='data_file' accept='.bin,application/octet-stream' "
        "style='flex:1'>"
        "</div>"
        "<div id='data_progress' style='display:none;width:100%;background:#21262d;"
        "border-radius:6px;height:10px;margin-top:8px'>"
        "<div id='data_bar' style='height:10px;border-radius:6px;"
        "background:#1f6feb;width:0%'></div></div>"
        "<div class='actions'>"
        "<button type='button' class='btn btn-rst' onclick='importData()'>"
        "&#11014; Restaurar datos</button>"
        "</div>"
        "<p class='info' id='data_import_msg'></p></div>"
        "<script>"
        "function importData(){"
        "var f=document.getElementById('data_file').files[0];"
        "if(!f){alert('Elige primero un fichero .bin');return;}"
        "if(!confirm('Esto SUSTITUYE TODO el historial actual por el del "
        "fichero, y el dispositivo se reiniciará para aplicarlo. Esta acción "
        "no se puede deshacer. ¿Continuar?'))return;"
        "var m=document.getElementById('data_import_msg');"
        "var prog=document.getElementById('data_progress'),"
        "bar=document.getElementById('data_bar');"
        "prog.style.display='block';"
        "var fd=new FormData();fd.append('data',f);"
        "var xhr=new XMLHttpRequest();"
        "xhr.open('POST','/api/data/import');"
        "xhr.upload.onprogress=function(e){"
        "if(e.lengthComputable)bar.style.width=Math.round(e.loaded/e.total*100)+'%';"
        "};"
        "xhr.onload=function(){"
        "if(xhr.status===200){m.textContent='Restaurando y reiniciando el "
        "dispositivo…';m.style.color='var(--ok)';}"
        "else{m.textContent='Error: '+xhr.responseText;m.style.color='#e74c3c';}"
        "};"
        "xhr.onerror=function(){m.textContent='Error de red.';"
        "m.style.color='#e74c3c';};"
        "xhr.send(fd);"
        "}"
        "</script>");

    // ── Zona de peligro: borrar todo el historial ───────────────────────────
    // Permite dejar sitio para importar una copia completa en un dispositivo
    // que ya tiene datos propios (evita el problema de espacio duplicado que
    // tendría fusionar dos historiales de 730 días en la misma flash).
    server.sendContent(
        "<div class='card'><h2>&#9888; Borrar historial</h2>"
        "<p class='info'>Elimina TODAS las medidas de 5 min, horarias y diarias "
        "guardadas en este dispositivo. &Uacute;til para dejar sitio antes de "
        "importar una copia completa de otro dispositivo. La configuraci&oacute;n "
        "(WiFi, inversor, Telegram...) no se ve afectada. Esta acci&oacute;n no "
        "se puede deshacer.</p>"
        "<form method='post' action='/api/data/wipe' "
        // DEYE-58: acción irreversible → confirmación en DOS pasos
        "onsubmit=\"return confirm('Esto BORRA TODO el historial registrado en "
        "este dispositivo de forma permanente. ¿Continuar?') &amp;&amp; "
        "confirm('CONFIRMACIÓN FINAL: el historial no se podrá recuperar. "
        "¿Borrarlo definitivamente?');\">"
        "<div class='actions'>"
        "<button type='submit' class='btn btn-danger'>&#128465; Borrar todo el "
        "historial</button>"
        "</div></form></div>");

    // ── Reiniciar (formulario independiente, con confirmación) ─────────────
    server.sendContent("<form method='post' action='/api/restart' "
        "onsubmit=\"return confirm('¿Reiniciar el dispositivo ahora?');\">"
        "<div class='actions'>"
        "<button type='submit' class='btn btn-rst'>&#9851; Reiniciar dispositivo</button>"
        "</div></form>");

    server.sendContent("<a class='back' href='/control'>&#127899; Control del inversor (perfiles)</a> &nbsp; "
        "<a class='back' href='/'>&#8592; Volver al dashboard</a>"
        "</body></html>");
}

// ═════════════════════════════════════════════════════════════════════════
// Ruta POST /admin  →  Guarda la configuración recibida del formulario
// ═════════════════════════════════════════════════════════════════════════
static void handle_admin_post() {
    if (!check_auth()) return;
    if (!check_same_origin()) return;

    // ── Red ───────────────────────────────────────────────────────────────
    AppConfig cfg{}; Storage.loadConfig(cfg);   // preservar WiFi y mDNS
    String mdns = sanitize_mdns(server.arg("mdns_host"));
    if (mdns.length() > 0 && mdns.length() < sizeof(cfg.mdns_hostname))
        mdns.toCharArray(cfg.mdns_hostname, sizeof(cfg.mdns_hostname));

    // ── Inversor ──────────────────────────────────────────────────────────
    String lip = server.arg("logger_ip");
    if (lip.length() > 0 && lip.length() < sizeof(cfg.logger_ip) && is_valid_ipv4(lip))
        lip.toCharArray(cfg.logger_ip, sizeof(cfg.logger_ip));
    String lser = server.arg("logger_serial");
    if (!lser.isEmpty())
        cfg.logger_serial = (uint32_t)strtoul(lser.c_str(), nullptr, 10);
    { int v = server.arg("inv_max_w").toInt();  if (v >= 1 && v <= 65535) cfg.inv_max_w  = (uint16_t)v; }
    { int v = server.arg("grid_max_w").toInt(); if (v >= 1 && v <= 65535) cfg.grid_max_w = (uint16_t)v; }
    { int v = server.arg("bat_cap_w").toInt();  if (v >= 1 && v <= 65535) cfg.bat_cap_w  = (uint16_t)v; }
    cfg.bat_cap_auto = server.hasArg("bat_cap_auto");
    { int dv = (int)(server.arg("bat_vnom").toFloat() * 10.0f + 0.5f);
      if (bat_vnom_dv_valid((uint16_t)dv)) cfg.bat_vnom_dv = (uint16_t)dv; }

    // ── Gráfica ───────────────────────────────────────────────────────────
    ChartConfig ccfg{};
    ccfg.autoscale = server.hasArg("ch_auto");
    int ch_kw = server.arg("ch_kw").toInt();
    ccfg.max_kw = (uint8_t)(ch_kw < 1 ? 1 : ch_kw > 20 ? 20 : ch_kw);

    // ── Telegram ──────────────────────────────────────────────────────────
    TelegramConfig tgcfg{};
    server.arg("tg_token") .toCharArray(tgcfg.token,   sizeof(tgcfg.token)   - 1);
    server.arg("tg_chatid").toCharArray(tgcfg.chat_id, sizeof(tgcfg.chat_id) - 1);
    int tw = server.arg("tg_bwarn").toInt();
    tgcfg.batt_warn      = (uint8_t)(tw < 5 ? 5 : tw > 95 ? 95 : tw);
    int tb = server.arg("tg_batt").toInt();
    tgcfg.batt_threshold = (uint8_t)(tb < 5 ? 5 : tb > 50 ? 50 : tb);
    tgcfg.notify_solar   = server.hasArg("tg_solar");
    tgcfg.notify_grid    = server.hasArg("tg_grid");
    tgcfg.notify_logger  = server.hasArg("tg_log");
    tgcfg.notify_report  = server.hasArg("tg_rep");

    // ── MQTT (DEYE-30) ────────────────────────────────────────────────────
    {
        MqttConfig mq = Storage.loadMqttConfig();   // conserva la contraseña si el campo llega vacío
        mq.enabled = server.hasArg("mq_on");
        server.arg("mq_host").toCharArray(mq.host, sizeof(mq.host) - 1);
        const int mp = server.arg("mq_port").toInt();
        mq.port = (uint16_t)((mp >= 1 && mp <= 65535) ? mp : 1883);
        server.arg("mq_user").toCharArray(mq.user, sizeof(mq.user) - 1);
        if (server.arg("mq_pass").length() > 0)
            server.arg("mq_pass").toCharArray(mq.pass, sizeof(mq.pass) - 1);
        if (server.hasArg("mq_clearpass")) mq.pass[0] = '\0';
        mq.allow_profile = server.hasArg("mq_prof");
        String pref = server.arg("mq_pref"); pref.trim();
        if (mqtt_valid_prefix(pref.c_str())) strlcpy(mq.prefix, pref.c_str(), sizeof(mq.prefix));
        Storage.saveMqttConfig(mq);
    }

    // ── Pantalla ──────────────────────────────────────────────────────────
    auto clamp = [](int v, int lo, int hi) { return v < lo ? lo : v > hi ? hi : v; };
    BacklightConfig blcfg{};
    blcfg.op_pct             = (uint8_t)clamp(server.arg("bl_op").toInt(),     10, 100);
    blcfg.normal_pct         = (uint8_t)clamp(server.arg("bl_norm").toInt(),    0, 100);
    blcfg.reduced_pct        = (uint8_t)clamp(server.arg("bl_red").toInt(),     0, 100);
    blcfg.inactivity_enabled = server.hasArg("bl_inact");
    blcfg.inactivity_div10   = (uint8_t)clamp(server.arg("bl_isecs").toInt(),   1,  18);
    blcfg.night_enabled      = server.hasArg("bl_night");
    blcfg.night_start_h      = (uint8_t)clamp(server.arg("bl_nstart").toInt(),  0,  23);
    blcfg.night_end_h        = (uint8_t)clamp(server.arg("bl_nend").toInt(),    0,  23);

    // ── Persistir ─────────────────────────────────────────────────────────
    Storage.saveConfig(cfg);
    Storage.saveChartConfig(ccfg);
    Storage.saveTelegramConfig(tgcfg);
    Telegram.setCredentials(tgcfg.token, tgcfg.chat_id);   // sin reiniciar, como desde la pantalla
    Backlight.setConfig(blcfg);                            // guarda en NVS y aplica
    clock_mode_set_enabled(server.hasArg("clock_mode"));
    {
        WeatherConfig wc = Storage.loadWeatherConfig();
        float v;
        wc.enabled = server.hasArg("wx_on");
        wc.lat = wx_parse_coord(server.arg("wx_lat").c_str(), -90.f, 90.f, &v)   ? v : 0.f;
        wc.lon = wx_parse_coord(server.arg("wx_lon").c_str(), -180.f, 180.f, &v) ? v : 0.f;
        wc.kwp = wx_parse_coord(server.arg("wx_kwp").c_str(), 0.f, 100.f, &v)    ? v : 0.f;
        if (wx_parse_coord(server.arg("wx_tilt").c_str(), 0.f, 90.f, &v)) wc.tilt = (uint8_t)lroundf(v);
        if (server.hasArg("wx_az")) wc.azimuth = (int16_t)wx_az_deg(wx_az_index((int)server.arg("wx_az").toInt()));
        wx_utf8_copy(wc.place, sizeof wc.place, server.arg("wx_place").c_str());
        Storage.saveWeatherConfig(wc);
    }

    server.sendHeader("Location", "/admin?saved=1");
    server.send(303, "text/plain", "Guardado");
}

// ═════════════════════════════════════════════════════════════════════════
// GET /api/config/export → descarga toda la configuración en un JSON
// POST /api/config/import → restaura la configuración desde ese JSON
//
// La contraseña de administración (web_pass) se excluye deliberadamente:
// solo puede establecerse desde la pantalla táctil (ver check_auth arriba),
// y permitir restaurarla desde la web rompería esa garantía.
// ═════════════════════════════════════════════════════════════════════════
static void handle_config_export() {
    if (!check_auth()) return;

    AppConfig       cfg   = {}; Storage.loadConfig(cfg);
    ChartConfig     ccfg  = Storage.loadChartConfig();
    TelegramConfig  tgcfg = Storage.loadTelegramConfig();
    BacklightConfig blcfg = Storage.loadBacklightConfig();

    JsonDocument doc;
    doc["config_version"]      = 1;
    doc["wifi_ssid"]           = cfg.wifi_ssid;
    doc["wifi_pass"]           = cfg.wifi_pass;
    doc["logger_ip"]           = cfg.logger_ip;
    doc["logger_serial"]       = cfg.logger_serial;
    doc["mdns_hostname"]       = cfg.mdns_hostname;
    doc["inv_max_w"]           = cfg.inv_max_w;
    doc["grid_max_w"]          = cfg.grid_max_w;
    doc["bat_cap_w"]           = cfg.bat_cap_w;
    doc["bat_cap_auto"]        = cfg.bat_cap_auto;
    doc["bat_vnom_dv"]         = cfg.bat_vnom_dv;
    doc["chart_autoscale"]     = ccfg.autoscale;
    doc["chart_max_kw"]        = ccfg.max_kw;
    doc["tg_token"]            = tgcfg.token;
    doc["tg_chat_id"]          = tgcfg.chat_id;
    doc["tg_batt_threshold"]   = tgcfg.batt_threshold;
    doc["tg_batt_warn"]        = tgcfg.batt_warn;
    doc["tg_notify_solar"]     = tgcfg.notify_solar;
    doc["tg_notify_grid"]      = tgcfg.notify_grid;
    doc["tg_notify_logger"]    = tgcfg.notify_logger;
    doc["tg_notify_report"]    = tgcfg.notify_report;
    doc["bl_op_pct"]           = blcfg.op_pct;
    doc["bl_normal_pct"]       = blcfg.normal_pct;
    doc["bl_reduced_pct"]      = blcfg.reduced_pct;
    doc["bl_inactivity_enabled"] = blcfg.inactivity_enabled;
    doc["bl_inactivity_div10"] = blcfg.inactivity_div10;
    doc["bl_night_enabled"]    = blcfg.night_enabled;
    doc["bl_night_start_h"]    = blcfg.night_start_h;
    doc["bl_night_end_h"]      = blcfg.night_end_h;
    doc["ui_clock_mode"]       = clock_mode_enabled();
    // (const char*) obligatorio en las cadenas de un objeto const: ArduinoJson toma un «const char[N]» por un
    // literal y guarda solo el puntero, que aquí ya no valdría al escribir el fichero (salían trozos de la pila).
    {
        const WeatherConfig wc = Storage.loadWeatherConfig();
        doc["wx_on"]  = wc.enabled;
        doc["wx_lat"] = wc.lat;
        doc["wx_lon"] = wc.lon;
        doc["wx_kwp"] = wc.kwp;
        doc["wx_tilt"] = wc.tilt;
        doc["wx_az"] = wc.azimuth;
        doc["wx_place"] = (const char*)wc.place;
    }
    {
        const MqttConfig mq = Storage.loadMqttConfig();
        doc["mq_on"]   = mq.enabled;
        doc["mq_host"] = (const char*)mq.host;
        doc["mq_port"] = mq.port;
        doc["mq_user"] = (const char*)mq.user;
        doc["mq_pass"] = (const char*)mq.pass;
        doc["mq_pref"] = (const char*)mq.prefix;
        doc["mq_prof"] = mq.allow_profile;
    }

    // Perfiles del inversor (pantalla Control): el blob de inv_profile.h en hexadecimal, con su CRC
    {
        static InvProfile prof[INV_PROF_MAX];   // ~1 KiB: fuera de la pila de la tarea web
        uint8_t st[INV_PROF_MAX];
        Storage.loadProfiles(prof, st);
        JsonArray arr = doc["inv_profiles"].to<JsonArray>();
        for (int i = 0; i < INV_PROF_MAX; i++) {
            if (st[i] != StorageManager::PROF_OK) continue;
            uint8_t b[INV_PROF_BLOB];
            const int sz = inv_profile_encode(prof[i], b, sizeof(b));   // v1 o v2
            if (!sz) continue;
            char hex[2 * INV_PROF_BLOB + 1];
            for (int k = 0; k < sz; k++) snprintf(hex + 2 * k, 3, "%02x", b[k]);
            JsonObject o = arr.add<JsonObject>();
            o["slot"] = i;
            o["name"] = prof[i].name;   // informativo; manda el blob
            o["blob"] = hex;
        }
        doc["inv_profile_active"] = Storage.loadActiveProfile();
    }

    String out;
    serializeJsonPretty(doc, out);

    server.sendHeader("Content-Disposition",
                      "attachment; filename=\"deye_config_backup.json\"");
    server.send(200, "application/json", out);
}

static void handle_config_import() {
    if (!check_auth()) return;
    if (!check_same_origin()) return;

    if (!server.hasArg("plain")) {
        server.send(400, "text/plain", "Falta el cuerpo JSON");
        return;
    }

    JsonDocument doc;
    DeserializationError err = deserializeJson(doc, server.arg("plain"));
    if (err) {
        server.send(400, "text/plain", String("JSON inválido: ") + err.c_str());
        return;
    }

    // ── Red / inversor (mismas validaciones que handle_admin_post) ─────────
    AppConfig cfg{}; Storage.loadConfig(cfg);
    if (doc["wifi_ssid"].is<const char*>())
        strncpy(cfg.wifi_ssid, doc["wifi_ssid"] | "", sizeof(cfg.wifi_ssid) - 1);
    if (doc["wifi_pass"].is<const char*>())
        strncpy(cfg.wifi_pass, doc["wifi_pass"] | "", sizeof(cfg.wifi_pass) - 1);
    if (doc["mdns_hostname"].is<const char*>()) {
        String mdns = sanitize_mdns(String((const char*)(doc["mdns_hostname"] | "")));
        if (mdns.length() > 0 && mdns.length() < sizeof(cfg.mdns_hostname))
            mdns.toCharArray(cfg.mdns_hostname, sizeof(cfg.mdns_hostname));
    }
    if (doc["logger_ip"].is<const char*>()) {
        String lip = doc["logger_ip"] | "";
        if (lip.length() > 0 && lip.length() < sizeof(cfg.logger_ip) && is_valid_ipv4(lip))
            lip.toCharArray(cfg.logger_ip, sizeof(cfg.logger_ip));
    }
    if (doc["logger_serial"].is<uint32_t>()) cfg.logger_serial = doc["logger_serial"];
    if (doc["inv_max_w"].is<int>()) {
        int v = doc["inv_max_w"]; if (v >= 1 && v <= 65535) cfg.inv_max_w = (uint16_t)v;
    }
    if (doc["grid_max_w"].is<int>()) {
        int v = doc["grid_max_w"]; if (v >= 1 && v <= 65535) cfg.grid_max_w = (uint16_t)v;
    }
    if (doc["bat_cap_w"].is<int>()) {
        int v = doc["bat_cap_w"]; if (v >= 1 && v <= 65535) cfg.bat_cap_w = (uint16_t)v;
    }
    if (doc["bat_cap_auto"].is<bool>()) cfg.bat_cap_auto = doc["bat_cap_auto"].as<bool>();
    if (doc["bat_vnom_dv"].is<int>()) {
        int v = doc["bat_vnom_dv"]; if (bat_vnom_dv_valid((uint16_t)v)) cfg.bat_vnom_dv = (uint16_t)v;
    }

    // ── Gráfica ───────────────────────────────────────────────────────────
    ChartConfig ccfg = Storage.loadChartConfig();
    if (doc["chart_autoscale"].is<bool>()) ccfg.autoscale = doc["chart_autoscale"];
    if (doc["chart_max_kw"].is<int>()) {
        int v = doc["chart_max_kw"];
        ccfg.max_kw = (uint8_t)(v < 1 ? 1 : v > 20 ? 20 : v);
    }

    // ── Telegram ──────────────────────────────────────────────────────────
    TelegramConfig tgcfg = Storage.loadTelegramConfig();
    if (doc["tg_token"].is<const char*>())
        strncpy(tgcfg.token, doc["tg_token"] | "", sizeof(tgcfg.token) - 1);
    if (doc["tg_chat_id"].is<const char*>())
        strncpy(tgcfg.chat_id, doc["tg_chat_id"] | "", sizeof(tgcfg.chat_id) - 1);
    if (doc["tg_batt_warn"].is<int>()) {
        int v = doc["tg_batt_warn"]; tgcfg.batt_warn = (uint8_t)(v < 5 ? 5 : v > 95 ? 95 : v);
    }
    if (doc["tg_batt_threshold"].is<int>()) {
        int v = doc["tg_batt_threshold"]; tgcfg.batt_threshold = (uint8_t)(v < 5 ? 5 : v > 50 ? 50 : v);
    }
    if (doc["tg_notify_solar"].is<bool>())  tgcfg.notify_solar  = doc["tg_notify_solar"];
    if (doc["tg_notify_grid"].is<bool>())   tgcfg.notify_grid   = doc["tg_notify_grid"];
    if (doc["tg_notify_logger"].is<bool>()) tgcfg.notify_logger = doc["tg_notify_logger"];
    if (doc["tg_notify_report"].is<bool>()) tgcfg.notify_report = doc["tg_notify_report"];

    // ── Pantalla ──────────────────────────────────────────────────────────
    auto clamp = [](int v, int lo, int hi) { return v < lo ? lo : v > hi ? hi : v; };
    BacklightConfig blcfg = Storage.loadBacklightConfig();
    if (doc["bl_op_pct"].is<int>())      blcfg.op_pct      = (uint8_t)clamp(doc["bl_op_pct"],      10, 100);
    if (doc["bl_normal_pct"].is<int>())  blcfg.normal_pct  = (uint8_t)clamp(doc["bl_normal_pct"],   0, 100);
    if (doc["bl_reduced_pct"].is<int>()) blcfg.reduced_pct = (uint8_t)clamp(doc["bl_reduced_pct"],  0, 100);
    if (doc["bl_inactivity_enabled"].is<bool>()) blcfg.inactivity_enabled = doc["bl_inactivity_enabled"];
    if (doc["bl_inactivity_div10"].is<int>())
        blcfg.inactivity_div10 = (uint8_t)clamp(doc["bl_inactivity_div10"], 1, 18);
    if (doc["bl_night_enabled"].is<bool>()) blcfg.night_enabled = doc["bl_night_enabled"];
    if (doc["bl_night_start_h"].is<int>())  blcfg.night_start_h = (uint8_t)clamp(doc["bl_night_start_h"], 0, 23);
    if (doc["bl_night_end_h"].is<int>())    blcfg.night_end_h   = (uint8_t)clamp(doc["bl_night_end_h"],   0, 23);

    // ── Persistir ─────────────────────────────────────────────────────────
    Storage.saveConfig(cfg);
    Storage.saveChartConfig(ccfg);
    Storage.saveTelegramConfig(tgcfg);
    Telegram.setCredentials(tgcfg.token, tgcfg.chat_id);
    Backlight.setConfig(blcfg);
    if (doc["ui_clock_mode"].is<bool>()) clock_mode_set_enabled(doc["ui_clock_mode"]);
    {
        WeatherConfig wc = Storage.loadWeatherConfig();
        if (doc["wx_on"].is<bool>()) wc.enabled = doc["wx_on"];
        if (doc["wx_lat"].is<float>() && doc["wx_lon"].is<float>()) {
            const float la = doc["wx_lat"], lo = doc["wx_lon"];
            if (la >= -90.f && la <= 90.f && lo >= -180.f && lo <= 180.f) {
                wc.lat = la; wc.lon = lo;
                const char* pl = doc["wx_place"] | "";   // copias anteriores: sin nombre, o (4.12.0) con basura
                wx_utf8_copy(wc.place, sizeof wc.place, wx_place_valid(pl) ? pl : "");
            }
        }
        if (doc["wx_kwp"].is<float>()) {
            const float k = doc["wx_kwp"];
            if (k >= 0.f && k <= 100.f) wc.kwp = k;
        }
        if (doc["wx_tilt"].is<int>()) wc.tilt = (uint8_t)clamp(doc["wx_tilt"], 0, 90);
        if (doc["wx_az"].is<int>())   wc.azimuth = (int16_t)wx_az_deg(wx_az_index(doc["wx_az"].as<int>()));
        Storage.saveWeatherConfig(wc);
    }

    // MQTT (las copias anteriores no lo traen: se conserva lo que haya). La tarea MQTT lo recoge en ≤5 s.
    if (doc["mq_host"].is<const char*>()) {
        MqttConfig mq = Storage.loadMqttConfig();
        mq.enabled = doc["mq_on"] | mq.enabled;
        // Una cadena con caracteres de control viene de una copia dañada: se conserva la que hubiera
        auto cadena = [&](const char* k, char* dst, size_t n) {
            if (!doc[k].is<const char*>()) return;
            const char* v = doc[k] | "";
            if (!iv_has_control(v)) strlcpy(dst, v, n);
        };
        cadena("mq_host", mq.host, sizeof mq.host);
        const int mp = doc["mq_port"] | (int)mq.port;
        if (mp >= 1 && mp <= 65535) mq.port = (uint16_t)mp;
        cadena("mq_user", mq.user, sizeof mq.user);
        cadena("mq_pass", mq.pass, sizeof mq.pass);
        const char* pref = doc["mq_pref"] | "";
        if (mqtt_valid_prefix(pref)) strlcpy(mq.prefix, pref, sizeof mq.prefix);
        mq.allow_profile = doc["mq_prof"] | mq.allow_profile;
        Storage.saveMqttConfig(mq);
    }

    // Perfiles: si la copia los trae, sustituyen a los de este equipo (los dañados o de otra versión se omiten).
    if (doc["inv_profiles"].is<JsonArrayConst>()) {
        static InvProfile got[INV_PROF_MAX];   // fuera de la pila de la tarea web
        bool have[INV_PROF_MAX] = {};
        for (JsonObjectConst o : doc["inv_profiles"].as<JsonArrayConst>()) {
            const int i = o["slot"] | -1;
            const char* hex = o["blob"] | "";
            const int sz = (int)strlen(hex) / 2;   // v2 (INV_PROF_BLOB) o v1 (INV_PROF_BLOB_V1)
            if (i < 0 || i >= INV_PROF_MAX || (int)strlen(hex) != 2 * sz ||
                (sz != INV_PROF_BLOB && sz != INV_PROF_BLOB_V1)) continue;
            uint8_t b[INV_PROF_BLOB];
            bool ok = true;
            for (int k = 0; k < sz && ok; k++) {
                unsigned v;
                ok = sscanf(hex + 2 * k, "%2x", &v) == 1;
                b[k] = (uint8_t)v;
            }
            if (ok && inv_profile_decode(b, sz, got[i])) have[i] = true;
        }
        for (int i = 0; i < INV_PROF_MAX; i++) {
            if (have[i]) Storage.saveProfile(i, got[i]); else Storage.deleteProfile(i);
        }
        const int act = doc["inv_profile_active"] | -1;
        Storage.saveActiveProfile((int8_t)(act >= 0 && act < INV_PROF_MAX && have[act] ? act : -1));
        control_screen_profiles_changed();   // la pantalla los vuelve a leer en su próximo tick
    }

    server.send(200, "text/plain", restart_pending() ? "RESTART" : "OK");   // lo interpreta importConfig()
}

// ═════════════════════════════════════════════════════════════════════════
// GET /api/data/export  → descarga TODO el histórico (raw/hourly/daily) en
//                          un fichero binario, para restaurarlo en otro
//                          dispositivo con /api/data/import
//
// Formato del contenedor (todo little-endian, como el resto del firmware):
//   [4B]  magic del contenedor "DYB1"
//   [4B]  DataStore::MAGIC del dispositivo origen
//   [1B]  DataStore::VERSION del dispositivo origen
//   [4B]  capacidad raw   (registros)
//   [4B]  capacidad hourly
//   [4B]  capacidad daily
//   Después, 5 veces (mismo orden que DataStore::getBackupPaths):
//     [4B tamaño][tamaño bytes] — meta2.bin, day_idx.bin, raw.bin, hrly.bin, day.bin
//
// Se transfieren los ficheros tal cual (no un dump reinterpretado registro a
// registro): más rápido, no requiere miles de escrituras individuales en el
// dispositivo destino, y preserva el formato exacto. Por eso el destino debe
// tener la misma versión de formato y capacidad — se valida en la importación
// antes de escribir nada (ver DataStore::isCompatibleBackup).
// ═════════════════════════════════════════════════════════════════════════
static const uint32_t DATA_BACKUP_MAGIC = 0x31425944;  // "DYB1" little-endian

static void handle_data_export() {
    if (!check_auth()) return;

    Store.flush();   // la meta en flash puede ir hasta 1 h por detrás de los registros
    const char* paths[DataStore::BACKUP_FILE_COUNT];
    Store.getBackupPaths(paths);

    server.setContentLength(CONTENT_LENGTH_UNKNOWN);
    server.sendHeader("Content-Type", "application/octet-stream");
    server.sendHeader("Content-Disposition",
                      "attachment; filename=\"deye_data_backup.bin\"");
    server.send(200);

    uint32_t container_magic = DATA_BACKUP_MAGIC;
    uint32_t ds_magic   = Store.getFormatMagic();
    uint8_t  ds_version = Store.getFormatVersion();
    uint32_t raw_cap    = Store.getRawCapacity();
    uint32_t hrly_cap   = Store.getHourlyCapacity();
    uint32_t day_cap    = Store.getDailyCapacity();

    uint8_t hdr[21];
    memcpy(hdr,      &container_magic, 4);
    memcpy(hdr + 4,  &ds_magic,        4);
    hdr[8] = ds_version;
    memcpy(hdr + 9,  &raw_cap,  4);
    memcpy(hdr + 13, &hrly_cap, 4);
    memcpy(hdr + 17, &day_cap,  4);
    server.sendContent((const char*)hdr, sizeof(hdr));

    uint8_t buf[1024];
    for (uint8_t i = 0; i < DataStore::BACKUP_FILE_COUNT; i++) {
        File f = LittleFS.open(paths[i], "r");
        uint32_t sz = f ? (uint32_t)f.size() : 0;
        server.sendContent((const char*)&sz, 4);
        while (f && f.available()) {
            size_t n = f.read(buf, sizeof(buf));
            if (n == 0) break;
            server.sendContent((const char*)buf, n);
        }
        if (f) f.close();
    }
}

// ═════════════════════════════════════════════════════════════════════════
// POST /api/data/import → sube un fichero generado por /api/data/export.
//
// Se escribe en ficheros temporales ("<ruta>.new") sin tocar los reales
// mientras el dispositivo sigue funcionando (DataStore mantiene los suyos
// abiertos permanentemente). Si todo se recibe y valida correctamente, se
// deja un marcador ("/data_import_pending") y se reinicia: el intercambio
// de ficheros ocurre en main.cpp, ANTES de Store.begin(), momento en el que
// ningún fichero está abierto y el intercambio es seguro.
// ═════════════════════════════════════════════════════════════════════════
enum class DataImportPhase : uint8_t { HEADER, SECTION_LEN, SECTION_DATA, DONE, ERR };

static bool            s_data_import_authed = false;
static DataImportPhase s_di_phase = DataImportPhase::HEADER;
static uint8_t         s_di_scratch[21];
static uint16_t        s_di_scratch_len = 0;
static uint8_t         s_di_section_idx = 0;
static uint32_t        s_di_section_remaining = 0;
static File             s_di_file;
static const char*     s_di_error = nullptr;

static String di_temp_path(uint8_t idx) {
    const char* paths[DataStore::BACKUP_FILE_COUNT];
    Store.getBackupPaths(paths);
    return String(paths[idx]) + ".new";
}

static void di_cleanup_temp_files() {
    for (uint8_t i = 0; i < DataStore::BACKUP_FILE_COUNT; i++)
        LittleFS.remove(di_temp_path(i));
}

static void di_reset() {
    s_di_phase = DataImportPhase::HEADER;
    s_di_scratch_len = 0;
    s_di_section_idx = 0;
    s_di_section_remaining = 0;
    s_di_error = nullptr;
    if (s_di_file) s_di_file.close();
    di_cleanup_temp_files();   // por si quedó algo de un intento anterior fallido
}

// Sección completa: cierra su temporal y pasa a la siguiente, o termina si era la última. Se llama en
// cuanto se recibe el último byte: tras la última sección ya no llegan más datos que lo provoquen.
static void di_end_section() {
    if (s_di_file) s_di_file.close();
    s_di_section_idx++;
    s_di_phase = s_di_section_idx >= DataStore::BACKUP_FILE_COUNT ? DataImportPhase::DONE
                                                                  : DataImportPhase::SECTION_LEN;
}

static void di_fail(const char* why) {
    DBGSERIAL.printf("[DataImport] Error: %s\n", why);
    s_di_error = why;
    s_di_phase = DataImportPhase::ERR;
    if (s_di_file) s_di_file.close();
}

static void di_process(const uint8_t* buf, size_t len) {
    if (s_di_phase == DataImportPhase::ERR || s_di_phase == DataImportPhase::DONE) return;

    size_t pos = 0;
    while (pos < len && s_di_phase != DataImportPhase::DONE) {   // lo que sobre tras la última sección se ignora
        if (s_di_phase == DataImportPhase::HEADER) {
            size_t need = sizeof(s_di_scratch) - s_di_scratch_len;
            size_t take = min(need, len - pos);
            memcpy(s_di_scratch + s_di_scratch_len, buf + pos, take);
            s_di_scratch_len += take; pos += take;
            if (s_di_scratch_len < sizeof(s_di_scratch)) return;   // esperar más datos

            uint32_t container_magic, ds_magic, raw_cap, hrly_cap, day_cap;
            memcpy(&container_magic, s_di_scratch,      4);
            memcpy(&ds_magic,        s_di_scratch + 4,  4);
            uint8_t ds_version = s_di_scratch[8];
            memcpy(&raw_cap,  s_di_scratch + 9,  4);
            memcpy(&hrly_cap, s_di_scratch + 13, 4);
            memcpy(&day_cap,  s_di_scratch + 17, 4);

            if (container_magic != DATA_BACKUP_MAGIC) {
                di_fail("el fichero no es una copia de seguridad de datos válida");
                return;
            }
            if (!Store.isCompatibleBackup(ds_magic, ds_version, raw_cap, hrly_cap, day_cap)) {
                di_fail("copia de seguridad incompatible (versión de firmware distinta)");
                return;
            }
            s_di_scratch_len = 0;
            s_di_phase = DataImportPhase::SECTION_LEN;
            continue;
        }

        if (s_di_phase == DataImportPhase::SECTION_LEN) {
            size_t need = 4 - s_di_scratch_len;
            size_t take = min(need, len - pos);
            memcpy(s_di_scratch + s_di_scratch_len, buf + pos, take);
            s_di_scratch_len += take; pos += take;
            if (s_di_scratch_len < 4) return;

            memcpy(&s_di_section_remaining, s_di_scratch, 4);
            s_di_scratch_len = 0;

            // Comprobación de espacio libre ANTES de escribir: los ficheros
            // ".new" conviven temporalmente con los reales hasta el
            // intercambio en el próximo arranque, así que hace falta espacio
            // libre adicional (no solo el que ya usan los ficheros actuales).
            // Margen de seguridad para las operaciones COW de LittleFS —
            // sin él, un historial casi lleno en ambos dispositivos puede
            // agotar la partición de 8 MiB a mitad de la escritura.
            static constexpr uint32_t FREE_SPACE_MARGIN = 128UL * 1024;
            uint32_t free_space = LittleFS.totalBytes() - LittleFS.usedBytes();
            if (s_di_section_remaining + FREE_SPACE_MARGIN > free_space) {
                DBGSERIAL.printf("[DataImport] Sin espacio: necesita %lu B (+%lu margen), libres %lu B\n",
                              (unsigned long)s_di_section_remaining,
                              (unsigned long)FREE_SPACE_MARGIN,
                              (unsigned long)free_space);
                di_fail("espacio insuficiente en flash — borra historial existente antes de importar");
                return;
            }

            s_di_file = LittleFS.open(di_temp_path(s_di_section_idx), "w");
            if (!s_di_file) { di_fail("no se pudo crear fichero temporal"); return; }
            s_di_phase = DataImportPhase::SECTION_DATA;
            if (s_di_section_remaining == 0) di_end_section();   // sección vacía
            continue;
        }

        if (s_di_phase == DataImportPhase::SECTION_DATA) {
            size_t take = min((size_t)s_di_section_remaining, len - pos);
            if (s_di_file.write(buf + pos, take) != take) {
                di_fail("error escribiendo fichero temporal");
                return;
            }
            pos += take; s_di_section_remaining -= take;
            if (s_di_section_remaining == 0) di_end_section();
            continue;
        }
    }
}

static void handle_data_import_upload() {
    HTTPUpload& upload = server.upload();

    if (upload.status == UPLOAD_FILE_START) {
        if (!same_origin_request()) {
            DBGSERIAL.println("[DataImport] Rechazado: Origin/Referer no coincide (posible CSRF)");
            s_data_import_authed = false;
            return;
        }
        String pw = Storage.loadAdminPassword();
        if (pw.isEmpty()) {
            s_data_import_authed = false;
        } else if (auth_is_locked_out()) {
            s_data_import_authed = false;
            auth_send_lockout_response();
            return;
        } else if (server.authenticate("admin", pw.c_str())) {
            auth_record_success();
            s_data_import_authed = true;
        } else {
            auth_record_failure();
            s_data_import_authed = false;
        }
        if (!s_data_import_authed) return;
        di_reset();

    } else if (upload.status == UPLOAD_FILE_WRITE) {
        if (!s_data_import_authed) return;
        di_process(upload.buf, upload.currentSize);

    } else if (upload.status == UPLOAD_FILE_ABORTED) {
        if (!s_data_import_authed) return;
        s_data_import_authed = false;
        di_reset();   // cierra y borra los temporales: ocupan tanto como el histórico
    }
    // UPLOAD_FILE_END: la validación final y la respuesta las hace
    // handle_data_import_post(), que se llama justo después.
}

static void handle_data_import_post() {
    if (!s_data_import_authed) {
        send_auth_denied_response();
        return;
    }
    s_data_import_authed = false;   // vale para una sola subida: un POST posterior sin fichero no la hereda
    if (s_di_phase != DataImportPhase::DONE) {
        if (s_di_file) s_di_file.close();
        di_cleanup_temp_files();
        server.send(400, "text/plain",
            String("Error: ") + (s_di_error ? s_di_error : "copia de seguridad incompleta"));
        return;
    }

    File marker = LittleFS.open("/data_import_pending", "w");
    if (marker) marker.close();

    DBGSERIAL.println("[DataImport] Copia de seguridad válida — reiniciando para aplicarla");
    server.sendHeader("Connection", "close");
    server.send(200, "text/plain", "OK");
    delay(500);
    ESP.restart();
}

// ═════════════════════════════════════════════════════════════════════════
// Ruta POST /api/data/wipe  →  Borra todo el histórico y reinicia
// ═════════════════════════════════════════════════════════════════════════
// El borrado real se hace en main.cpp ANTES de Store.begin(), igual que la
// restauración de una copia de seguridad — en ese punto ningún fichero de
// datos está abierto todavía, así que borrar ahí es seguro.
static void handle_data_wipe() {
    if (!check_auth()) return;
    if (!check_same_origin()) return;

    File marker = LittleFS.open("/data_wipe_pending", "w");
    if (marker) marker.close();

    DBGSERIAL.println("[DataWipe] Borrado de historial solicitado — reiniciando para aplicarlo");
    server.sendHeader("Connection", "close");
    server.send(200, "text/plain", "OK");
    delay(500);
    ESP.restart();
}

// ═════════════════════════════════════════════════════════════════════════
// Ruta POST /api/restart  →  Reinicia el dispositivo
// ═════════════════════════════════════════════════════════════════════════
static void handle_restart() {
    if (!check_auth()) return;
    if (!check_same_origin()) return;
    server.send(200, "text/html; charset=utf-8",
        "<!DOCTYPE html><html><head><meta charset='UTF-8'>"
        "<meta http-equiv='refresh' content='6;url=/'>"
        "<title>Reiniciando...</title></head>"
        "<body style='background:#0d1117;color:#eaeaea;font-family:system-ui;"
        "text-align:center;padding:40px'>"
        "<h2 style='color:#4a9eff'>Reiniciando dispositivo...</h2>"
        "<p style='color:#6e7681;margin-top:10px'>"
        "La p&aacute;gina se redirigir&aacute; al dashboard en 6 segundos.</p>"
        "</body></html>");
    Store.flush();
    delay(500);
    ESP.restart();
}

// ═════════════════════════════════════════════════════════════════════════
// Ruta GET /api/data  →  JSON para integraciones externas
// ═════════════════════════════════════════════════════════════════════════
static void handle_api_data() {
    REQ_TAG();
    EnergyData e{};
    uint32_t e_ms = 0;
    if (s_mutex && xSemaphoreTake(s_mutex, pdMS_TO_TICKS(200)) == pdTRUE) {
        if (s_energy) { e = *s_energy; e_ms = g_energy_ms; }
        xSemaphoreGive(s_mutex);
    }
    // Sin comunicación con el inversor se siguen dando los últimos valores, con su antigüedad
    const DataAge ea = data_age(millis(), e_ms);
    char age_json[12] = "null";
    if (ea.have) snprintf(age_json, sizeof(age_json), "%lu", (unsigned long)ea.sec);

    // ── Daily: fuente primaria = fetchDailyStats() vía g_daily ──────────────
    // El caché solo tiene los totales grabados al cierre de cada hora,
    // por lo que al inicio del día está a cero aunque el inversor ya acumule.
    DailyStats d{};
    time_t now; time(&now);
    struct tm tm_now; localtime_r(&now, &tm_now);
    tm_now.tm_hour = 0; tm_now.tm_min = 0;
    tm_now.tm_sec  = 0; tm_now.tm_isdst = -1;
    uint32_t today_ep = (uint32_t)mktime(&tm_now);

    if (s_daily && s_mutex &&
        xSemaphoreTake(s_mutex, pdMS_TO_TICKS(100)) == pdTRUE) {
        d = *s_daily;
        xSemaphoreGive(s_mutex);
    }
    // Fallback a caché si todavía no hay datos vivos
    if (!d.valid) {
        DailyRecord dr{};
        if (Cache.getDaily(today_ep, dr)) d = daily_record_to_stats(dr);
    }

    const BatteryEta eta = battery_eta_unpack(g_batt_eta);
    // DEYE-36: temperatura del inversor leída del último bloque diario (null si no hay dato verosímil)
    char temp_json[16] = "null";
    if (s_daily && s_mutex && xSemaphoreTake(s_mutex, pdMS_TO_TICKS(200)) == pdTRUE) {
        if (inv_temp_available(*s_daily)) snprintf(temp_json, sizeof(temp_json), "%.1f", (double)s_daily->inv_temp_c);
        xSemaphoreGive(s_mutex);
    }
    // Tiempo (si está activado y hay datos): null en otro caso
    static char wx_json[512];   // estático: fuera de la pila de la tarea web (una sola tarea lo usa)
    strcpy(wx_json, "null");
    {
        WxData w; uint32_t age = 0;
        if (weather_get(w, &age)) {
            const float kwp = Storage.loadWeatherConfig().kwp;
            int n = snprintf(wx_json, sizeof(wx_json),
                R"({"temp":%.1f,"code":%u,"is_day":%s,"text":"%s","age_s":%lu,"days":[)",
                (double)w.temp, (unsigned)w.code, w.is_day ? "true" : "false", wx_text(w.code),
                (unsigned long)age);
            for (int i = 0; i < 2 && n > 0 && n < (int)sizeof(wx_json); i++) {
                const WxDay& dd = w.day[i];
                if (!dd.valid) { n += snprintf(wx_json + n, sizeof(wx_json) - n, "%snull", i ? "," : ""); continue; }
                n += snprintf(wx_json + n, sizeof(wx_json) - n,
                    R"(%s{"code":%u,"text":"%s","tmax":%.1f,"tmin":%.1f,"rain_pct":%d,"rad_kwh_m2":%.2f,"pv_kwh":%.1f})",
                    i ? "," : "", (unsigned)dd.code, wx_text(dd.code), (double)dd.tmax, (double)dd.tmin,
                    dd.rain_pct, (double)(dd.rad_mj >= 0 ? dd.rad_mj / 3.6f : -1.f),
                    (double)wx_pv_estimate_kwh(dd, kwp));
            }
            if (n > 0 && n < (int)sizeof(wx_json) - 3) strcat(wx_json, "]}");
            else strcpy(wx_json, "null");
        }
    }
    // Sonda interior: null si no hay o no responde
    char in_json[40] = "null";
    IndoorData in;
    if (indoor_get(in)) snprintf(in_json, sizeof(in_json), R"({"temp":%.1f,"rh":%.0f})", (double)in.temp_c, (double)in.rh_pct);
    static char json[1280];     // ídem
    snprintf(json, sizeof(json),
        R"({"live":{"pv_w":%d,"pv1_w":%d,"pv2_w":%d,)"
        R"("grid_w":%d,"batt_w":%d,"batt_soc":%d,"load_w":%d,)"
        R"("batt_eta_mode":%d,"batt_eta_min":%u,"batt_eta_soc":%u,"batt_v":%.1f,"temp_c":%s,"age_s":%s,"stale":%s},)"
        R"("daily":{"pv_kwh":%.2f,"export_kwh":%.2f,"import_kwh":%.2f,)"
        R"("load_kwh":%.2f,"batt_charge_kwh":%.2f,"batt_discharge_kwh":%.2f,)"
        R"("valid":%s},"weather":%s,"indoor":%s})",
        (int)e.pv_power, (int)e.pv1_power, (int)e.pv2_power,
        (int)e.grid_power, (int)e.batt_power, (int)e.batt_soc, (int)e.load_power,
        (int)eta.mode, (unsigned)eta.minutes, (unsigned)eta.soc, (double)e.batt_voltage_v, temp_json,
        age_json, ea.stale ? "true" : "false",
        d.pv_kwh, d.export_kwh, d.import_kwh,
        d.load_kwh, d.batt_charge_kwh, d.batt_discharge_kwh,
        d.valid ? "true" : "false", wx_json, in_json);

    DBGSERIAL.printf("[API] daily valid=%d pv=%.2f load=%.2f cache_day=%lu\n",
          d.valid, d.pv_kwh, d.load_kwh,
          (unsigned long)today_ep);

    server.send(200, "application/json", json);
}

// ── Helper: epoch desde string YYYYMMDD ───────────────────────────────────
static uint32_t parse_date(const String& s) {
    if (s.length() != 8) return 0;
    for (int i = 0; i < 8; i++) if (!isdigit(s[i])) return 0;
    int y = s.substring(0,4).toInt();
    int m = s.substring(4,6).toInt();
    int d = s.substring(6,8).toInt();
    if (y < 2020 || y > 2150 || m < 1 || m > 12 || d < 1 || d > 31) return 0;
    struct tm tm{};
    tm.tm_year = y - 1900; tm.tm_mon = m - 1; tm.tm_mday = d; tm.tm_isdst = -1;
    return (uint32_t)mktime(&tm);
}

static String epoch_to_date(uint32_t ep) {
    time_t t = (time_t)ep;
    struct tm tm; localtime_r(&t, &tm);
    char buf[16];
    snprintf(buf, sizeof(buf), "%04d-%02d-%02d",
             tm.tm_year+1900, tm.tm_mon+1, tm.tm_mday);
    return String(buf);
}

// ── GET /api/status ───────────────────────────────────────────────────────
static void handle_status() {
    REQ_TAG();
    char json[768];
    snprintf(json, sizeof(json),
        "{\"version\":\"" APP_VERSION "\","
        "\"raw\":{\"count\":%lu,\"capacity\":%lu},"
        "\"hourly\":{\"count\":%lu,\"capacity\":%lu},"
        "\"daily\":{\"count\":%lu,\"capacity\":%lu},"
        "\"psram_free_kb\":%lu,"
        "\"uptime_s\":%lu,\"heap_free_kb\":%lu,\"heap_min_kb\":%lu,\"heap_block_kb\":%lu,"
        "\"fs_total_kb\":%lu,\"fs_used_kb\":%lu,"
        "\"wifi_rssi\":%d,\"ip\":\"%s\",\"data_model\":%d,\"fw_env\":\"" FW_ENV_NAME "\","
        "\"bat_cap_ah\":%u,\"bat_cap_wh\":%lu}",
        (unsigned long)Store.getRawCount(),
        (unsigned long)Store.getRawCapacity(),
        (unsigned long)Store.getHourlyCount(),
        (unsigned long)Store.getHourlyCapacity(),
        (unsigned long)Store.getDailyCount(),
        (unsigned long)Store.getDailyCapacity(),
        (unsigned long)ESP.getFreePsram() / 1024,
        (unsigned long)((millis() - g_uptime_start) / 1000),
        (unsigned long)ESP.getFreeHeap() / 1024,
        (unsigned long)ESP.getMinFreeHeap() / 1024,
        (unsigned long)ESP.getMaxAllocHeap() / 1024,
        (unsigned long)LittleFS.totalBytes() / 1024,
        (unsigned long)LittleFS.usedBytes() / 1024,
        (int)WiFi.RSSI(),
        WiFi.localIP().toString().c_str(),
        fw_data_model(),
        (unsigned)g_batt_cap_ah, (unsigned long)g_batt_cap_wh);

    server.send(200, "application/json", json);
}

// ── GET /api/latest_date ──────────────────────────────────────────────────
static void handle_latest_date() {
    REQ_TAG();
    uint32_t ep = Store.getLastRawDayEpoch();
    char json[48];
    if (ep == 0) {
        snprintf(json, sizeof(json), "{\"date\":null}");
    } else {
        time_t t = (time_t)ep;
        struct tm tm; localtime_r(&t, &tm);
        snprintf(json, sizeof(json), "{\"date\":\"%04d%02d%02d\"}",
                 tm.tm_year + 1900, tm.tm_mon + 1, tm.tm_mday);
    }
    server.send(200, "application/json", json);
}

// ── GET /api/alerts?since_id=N ────────────────────────────────────────────
// Alertas del sistema (batería, solar, red, logger) desde el id indicado.
// El dashboard lo sondea para mostrar notificaciones del navegador mientras
// la pestaña está abierta (ver WebAlerts en web_alerts.h) — no requiere
// autenticación, mismo nivel de exposición que /api/data.
static void handle_alerts() {
    REQ_TAG();
    uint32_t since_id = 0;
    if (server.hasArg("since_id")) since_id = (uint32_t)server.arg("since_id").toInt();

    WebAlertEntry entries[16];
    uint32_t n = WebAlerts_getSince(since_id, entries, 16);

    JsonDocument doc;
    doc["last_id"] = WebAlerts_lastId();
    JsonArray arr = doc["alerts"].to<JsonArray>();
    char text[48];
    for (uint32_t i = 0; i < n; i++) {
        JsonObject o = arr.add<JsonObject>();
        o["id"]    = entries[i].id;
        o["ts"]    = entries[i].timestamp;
        o["level"] = WebAlerts_level(entries[i].type);
        o["text"]  = WebAlerts_text(entries[i], text, sizeof(text));
    }

    String out;
    serializeJson(doc, out);
    server.send(200, "application/json", out);
}

// ── GET /api/history ──────────────────────────────────────────────────────
// Agrupa piezas pequeñas en bloques de ~1,2 KiB antes de enviarlas. Cada sendContent() son tres
// escrituras TCP (cabecera del chunk, datos, CRLF) y cada una retiene memoria interna de lwIP hasta que
// el navegador la confirma: una llamada de la gráfica costaba ~14 KiB de RAM interna y fragmentaba (DEYE-80).
struct ChunkBuf {
    String s;
    ChunkBuf() { s.reserve(1400); }
    void add(const char* t) { s += t; if (s.length() >= 1200) flush(); }
    void flush() { if (s.length()) { server.sendContent(s); s = ""; } }
};

static void handle_history() {
    REQ_TAG();
    ChunkBuf cb;
    String date_s  = server.arg("date");
    String from_s  = server.arg("from");
    String to_s    = server.arg("to");
    String gran    = server.arg("granularity");
    if (gran == "") gran = "hourly";

    // ── Rango de fechas (para granularity=daily) ──────────────────────────
    if (gran == "daily" && from_s.length() == 8 && to_s.length() == 8) {
        uint32_t from_ep = parse_date(from_s);
        uint32_t to_ep   = parse_date(to_s);
        if (!from_ep || !to_ep || to_ep < from_ep) {
            server.send(400, "application/json", "{\"error\":\"bad range\"}");
            return;
        }
        if (local_days_between(from_ep, to_ep) > 366u) {
            server.send(400, "application/json", "{\"error\":\"range too large (max 366 days)\"}");
            return;
        }

        server.setContentLength(CONTENT_LENGTH_UNKNOWN);
        server.sendHeader("Content-Type", "application/json");
        server.send(200);
        server.sendContent("{\"from\":\"" + from_s + "\",\"to\":\"" + to_s +
                            "\",\"granularity\":\"daily\",\"records\":[");

        bool first = true;
        for (uint32_t d = from_ep; d <= to_ep; d = next_local_midnight(d)) {
            DailyRecord dr{};
            if (!Cache.getDaily(d, dr)) continue;
            DailyStats ds = daily_record_to_stats(dr);

            char buf[256];
            snprintf(buf, sizeof(buf),
                "%s{\"date\":\"%s\","
                "\"pv\":%.2f,\"export\":%.2f,\"import\":%.2f,"
                "\"load\":%.2f,\"bchg\":%.2f,\"bdis\":%.2f,"
                "\"soc_start\":%d,\"soc_end\":%d,\"complete\":%s}",
                first ? "" : ",",
                epoch_to_date(d).c_str(),
                ds.pv_kwh, ds.export_kwh, ds.import_kwh,
                ds.load_kwh, ds.batt_charge_kwh, ds.batt_discharge_kwh,
                dr.soc_start, dr.soc_end,
                (dr.flags & 0x02) ? "true" : "false");   // bit1 = día completo
            cb.add(buf);
            first = false;
        }
        cb.flush();
        server.sendContent("]}");
        return;
    }

    // ── Día concreto ──────────────────────────────────────────────────────
    uint32_t dep = 0;
    if (date_s.length() == 8) {
        dep = parse_date(date_s);
    } else {
        // Por defecto: hoy
        time_t now; time(&now);
        struct tm tm; localtime_r(&now, &tm);
        tm.tm_hour = 0; tm.tm_min = 0; tm.tm_sec = 0; tm.tm_isdst = -1;
        dep = (uint32_t)mktime(&tm);
        date_s = epoch_to_date(dep);
        date_s.replace("-", "");
    }
    if (!dep) { server.send(400, "application/json", "{\"error\":\"bad date\"}"); return; }

    // Copia de trabajo del día (4,5 KiB en PSRAM; una sola tarea la usa)
    static Record5Min* s_day_copy = nullptr;
    if (gran == "5min" && !s_day_copy) {
        s_day_copy = (Record5Min*)heap_caps_malloc(RECS_PER_DAY * sizeof(Record5Min), MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
        if (!s_day_copy) { server.send(503, "application/json", "{\"error\":\"no memory\"}"); return; }
    }

    server.setContentLength(CONTENT_LENGTH_UNKNOWN);
    server.sendHeader("Content-Type", "application/json");
    server.send(200);

    if (gran == "5min") {
        // from_ts: solo devolver registros con timestamp > from_ts
        // Si no se especifica, devolver todos
        uint32_t from_ts = 0;
        if (server.hasArg("from_ts"))
            from_ts = (uint32_t)server.arg("from_ts").toInt();

        // El mutex de la caché solo se retiene mientras se copia: enviar con él tomado dejaba la
        // pantalla esperando a la red (con un cliente que no lee, hasta que saltaba el watchdog).
        const Record5Min* recs = s_day_copy;
        uint32_t count_out = 0;
        DailyRecord dr{};
        DailyStats daily{};
        Cache.lock();
        const Record5Min* cached = Cache.getRawDay(dep, count_out);
        if (!cached) count_out = 0;
        if (count_out > (uint32_t)RECS_PER_DAY) count_out = RECS_PER_DAY;
        if (count_out) memcpy(s_day_copy, cached, count_out * sizeof(Record5Min));
        if (Cache.getDaily(dep, dr)) daily = daily_record_to_stats(dr);
        Cache.unlock();

        uint32_t first_idx = 0;
        if (from_ts > 0) {
            while (first_idx < count_out && recs[first_idx].timestamp <= from_ts)
                first_idx++;
        }
        uint32_t send_count = count_out - first_idx;

        char hdr[256];
        snprintf(hdr, sizeof(hdr),
            "{\"date\":\"%s\",\"granularity\":\"5min\","
            "\"from_ts\":%lu,\"new_records\":%lu,"
            "\"daily\":{\"pv\":%.2f,\"exp\":%.2f,\"imp\":%.2f,"
            "\"load\":%.2f,\"bchg\":%.2f,\"bdis\":%.2f},"
            "\"records\":[",
            epoch_to_date(dep).c_str(),
            (unsigned long)from_ts,
            (unsigned long)send_count,
            daily.pv_kwh, daily.export_kwh, daily.import_kwh,
            daily.load_kwh, daily.batt_charge_kwh, daily.batt_discharge_kwh);
        server.sendContent(hdr);

        for (uint32_t i = first_idx; i < count_out; i++) {
            const Record5Min& r = recs[i];
            char buf[128];
            snprintf(buf, sizeof(buf),
                "%s{\"t\":%lu,\"pv\":%d,\"grid\":%d,"
                "\"batt\":%d,\"load\":%d,\"soc\":%d}",
                i > first_idx ? "," : "",
                (unsigned long)r.timestamp,
                r.pv_w, r.grid_w, r.batt_w, r.load_w, r.soc);
            cb.add(buf);
        }
        cb.flush();
        server.sendContent("]}");
    } else {
        // ── hourly (default) ──────────────────────────────────────────────
        // Copiar los datos hourly mientras se mantiene el lock para evitar
        // que pushHourly() modifique el buffer durante el envío HTTP.
        HourlyRecord hr_local[24]{};
        bool hr_valid = false;
        DailyRecord dr{};
        DailyStats  daily{};
        Cache.lock();
        const HourlyRecord* hr = Cache.getHourly(dep);
        if (hr) { memcpy(hr_local, hr, 24 * sizeof(HourlyRecord)); hr_valid = true; }
        if (Cache.getDaily(dep, dr)) daily = daily_record_to_stats(dr);
        Cache.unlock();

        char hdr[256];
        snprintf(hdr, sizeof(hdr),
            "{\"date\":\"%s\",\"granularity\":\"hourly\","
            "\"daily\":{\"pv\":%.2f,\"exp\":%.2f,\"imp\":%.2f,"
            "\"load\":%.2f,\"bchg\":%.2f,\"bdis\":%.2f},"
            "\"records\":[",
            epoch_to_date(dep).c_str(),
            daily.pv_kwh, daily.export_kwh, daily.import_kwh,
            daily.load_kwh, daily.batt_charge_kwh, daily.batt_discharge_kwh);
        server.sendContent(hdr);

        bool first = true;
        if (hr_valid) {
            for (int h = 0; h < 24; h++) {
                if (!(hr_local[h].flags & 0x01) || hr_local[h].sample_count == 0) continue;
                char buf[160];
                snprintf(buf, sizeof(buf),
                    "%s{\"h\":%d,\"pv_w\":%d,\"grid_w\":%d,"
                    "\"batt_w\":%d,\"load_w\":%d,\"soc\":%d,\"n\":%d}",
                    first ? "" : ",",
                    h,
                    hr_local[h].avg_pv_w, hr_local[h].avg_grid_w,
                    hr_local[h].avg_batt_w, hr_local[h].avg_load_w,
                    hr_local[h].soc_end, hr_local[h].sample_count);
                cb.add(buf);
                first = false;
            }
        }
        cb.flush();
        server.sendContent("]}");
    }
}

// ═════════════════════════════════════════════════════════════════════════
// Tarea FreeRTOS
// ═════════════════════════════════════════════════════════════════════════
void webserver_task(void* /*pv*/) {
    for (;;) {
        // Diagnóstico de RAM interna (DEYE-80): una petición que baja el mínimo histórico o el mayor
        // bloque libre queda registrada con su ruta. Solo se mide el bloque (recorre el montón) si la
        // vuelta ha trabajado de verdad (> 3 ms); el resto del tiempo handleClient() no hace nada.
        const uint32_t min0 = ESP.getMinFreeHeap(), free0 = ESP.getFreeHeap();
        const uint32_t t0   = micros();
        s_req_tag = "?"; s_req_args[0] = '\0'; s_req_ip = IPAddress();
        server.handleClient();
        if (micros() - t0 > 3000) {
            const uint32_t min1 = ESP.getMinFreeHeap(), free1 = ESP.getFreeHeap();
            static uint32_t s_block = 0;
            const uint32_t blk = ESP.getMaxAllocHeap();
            if (min1 + 4096 <= min0 || (s_block && blk + 8192 <= s_block))
                APP_LOGI("Web", "%s [%s] desde %s: %u ms, libre %u→%u B, bloque %u→%u B, mínimo %u→%u B",
                         s_req_tag, s_req_args, s_req_ip.toString().c_str(),
                         (unsigned)((micros() - t0) / 1000), (unsigned)free0, (unsigned)free1,
                         (unsigned)s_block, (unsigned)blk, (unsigned)min0, (unsigned)min1);
            s_block = blk;
        }
        vTaskDelay(pdMS_TO_TICKS(2));   // cede CPU; 2 ms de latencia máxima
    }
}

// ═════════════════════════════════════════════════════════════════════════
// PWA: manifest.json e icono SVG
// ═════════════════════════════════════════════════════════════════════════
// ── GET /api/export?from=YYYYMMDD&to=YYYYMMDD ─────────────────────────────
// Descarga un CSV con los totales diarios del rango solicitado (máx 366 días)
static void handle_export_csv() {
    REQ_TAG();
    String from_s = server.arg("from");
    String to_s   = server.arg("to");

    // DEYE-38: ?month=YYYYMM exporta el mes natural completo (primer y último día)
    const String month_s = server.arg("month");
    if (month_s.length() > 0) {
        if (month_s.length() != 6) { server.send(400, "text/plain", "Parametro month invalido (YYYYMM)"); return; }
        from_s = month_s + "01";
        const uint32_t first = parse_date(from_s);
        if (!first) { server.send(400, "text/plain", "Parametro month invalido (YYYYMM)"); return; }
        struct tm tm_l; time_t tt = (time_t)first; localtime_r(&tt, &tm_l);
        tm_l.tm_mon += 1; tm_l.tm_mday = 0; tm_l.tm_hour = 12; tm_l.tm_isdst = -1;   // día 0 del mes siguiente = último día de este
        mktime(&tm_l);
        char last[12];
        snprintf(last, sizeof(last), "%04d%02d%02d", tm_l.tm_year + 1900, tm_l.tm_mon + 1, tm_l.tm_mday);
        to_s = last;
    }

    uint32_t from_ep = parse_date(from_s);
    uint32_t to_ep   = parse_date(to_s);

    if (!from_ep || !to_ep || to_ep < from_ep) {
        server.send(400, "text/plain", "Parametros invalidos (from/to YYYYMMDD o month YYYYMM)");
        return;
    }
    if (local_days_between(from_ep, to_ep) > 366u) {
        server.send(400, "text/plain", "Rango maximo 366 dias");
        return;
    }

    String fname = month_s.length() ? ("deye_" + month_s + ".csv")
                                    : ("deye_" + from_s + "_" + to_s + ".csv");
    server.setContentLength(CONTENT_LENGTH_UNKNOWN);
    server.sendHeader("Content-Type", "text/csv");
    server.sendHeader("Content-Disposition",
                      "attachment; filename=\"" + fname + "\"");
    server.send(200);

    server.sendContent(
        "fecha,pv_kwh,export_kwh,import_kwh,"
        "load_kwh,bchg_kwh,bdis_kwh,soc_inicio,soc_fin\r\n");

    // Las filas se agrupan en bloques de ~1,2 KiB. Enviar cada fila con sendContent() son tres escrituras
    // TCP pequeñas (cabecera del chunk, fila, CRLF) y cada una ocupa memoria interna de lwIP hasta que
    // el navegador la confirma: 175 días hundían el mínimo de RAM interna de 149 KiB a 32 KiB (DEYE-80).
    String block;
    block.reserve(1400);
    // Día a día por medianoche local (no d += 86400: el domingo de cambio de hora dura 23/25 h)
    for (uint32_t d = from_ep; d <= to_ep; d = next_local_midnight(d)) {
        DailyRecord dr{};
        if (!Cache.getDaily(d, dr)) continue;
        DailyStats ds = daily_record_to_stats(dr);
        char row[128];
        snprintf(row, sizeof(row),
                 "%s,%.2f,%.2f,%.2f,%.2f,%.2f,%.2f,%d,%d\r\n",
                 epoch_to_date(d).c_str(),
                 ds.pv_kwh, ds.export_kwh, ds.import_kwh,
                 ds.load_kwh, ds.batt_charge_kwh, ds.batt_discharge_kwh,
                 dr.soc_start, dr.soc_end);
        block += row;
        if (block.length() >= 1200) { server.sendContent(block); block = ""; }
    }
    server.sendContent(block);
}

static void handle_manifest() {
    server.send(200, "application/manifest+json",
        R"({"name":"Deye Monitor","short_name":"Deye","start_url":"/",)"
        R"("display":"standalone","theme_color":"#0d1117",)"
        R"("background_color":"#0d1117",)"
        R"("icons":[{"src":"/icon.svg","sizes":"any","type":"image/svg+xml"}]})");
}

static void handle_icon() {
    server.send(200, "image/svg+xml",
        R"(<svg xmlns="http://www.w3.org/2000/svg" viewBox="0 0 96 96">)"
        R"(<rect width="96" height="96" rx="18" fill="#0d1117"/>)"
        R"(<polygon points="54,12 28,52 50,52 42,84 68,44 46,44" fill="#f5c518"/>)"
        R"(</svg>)");
}

// ═════════════════════════════════════════════════════════════════════════
// Chart.js y su plugin de anotaciones, servidos desde el propio firmware
// (ver web_assets_chartjs.h) en vez de cargarlos de un CDN externo — /chart
// funciona así sin conexión a internet. Cache-Control moderado: el
// contenido solo cambia con una actualización de firmware.
// ═════════════════════════════════════════════════════════════════════════
// DEYE-40: send_P, NO send(). WebServer::send(code, type, const char*) construye un
// String con TODO el contenido (los ~235 KiB de chart.js en el heap, en cada
// petición; el propio framework avisa: «Use send_P for long arrays»). send_P
// escribe directamente desde la flash al socket, sin copia.
static void handle_chartjs() {
    REQ_TAG();
    server.sendHeader("Cache-Control", "public, max-age=86400");
    server.send_P(200, "application/javascript", CHARTJS_UMD_MIN_JS);
}

static void handle_chartjs_annotation() {
    REQ_TAG();
    server.sendHeader("Cache-Control", "public, max-age=86400");
    server.send_P(200, "application/javascript", CHARTJS_ANNOTATION_MIN_JS);
}

void webserver_begin() {
    // Necesario para que server.header("Origin"/"Referer") devuelva algo —
    // por defecto el WebServer de Arduino no captura cabeceras arbitrarias.
    static const char* csrf_headers[] = {"Origin", "Referer"};
    server.collectHeaders(csrf_headers, 2);

    server.on("/",              HTTP_GET,  handle_root);
    server.on("/manifest.json", HTTP_GET,  handle_manifest);
    server.on("/icon.svg",      HTTP_GET,  handle_icon);
    server.on("/assets/chart.js",            HTTP_GET, handle_chartjs);
    server.on("/assets/chart-annotation.js", HTTP_GET, handle_chartjs_annotation);
    server.on("/update",        HTTP_GET,  handle_update_get);
    server.on("/api/data", HTTP_GET,  handle_api_data);
    server.on("/update",   HTTP_POST, handle_update_post, handle_upload);
    server.on("/api/fw/status",  HTTP_GET,  handle_fw_status);
    server.on("/api/fw/check",   HTTP_POST, handle_fw_check);
    server.on("/api/fw/install", HTTP_POST, handle_fw_install);
    server.on("/api/history",     HTTP_GET, handle_history);
    server.on("/api/latest_date", HTTP_GET, handle_latest_date);
    server.on("/api/alerts",      HTTP_GET, handle_alerts);
    server.on("/api/status",      HTTP_GET, handle_status);
    server.on("/chart",           HTTP_GET, handle_chart);
    server.on("/admin",           HTTP_GET,  handle_admin_get);
    server.on("/admin",           HTTP_POST, handle_admin_post);
    server.on("/api/config/export", HTTP_GET,  handle_config_export);
    server.on("/api/config/import", HTTP_POST, handle_config_import);
    server.on("/api/data/export",   HTTP_GET,  handle_data_export);
    server.on("/api/data/import",   HTTP_POST, handle_data_import_post, handle_data_import_upload);
    server.on("/api/data/wipe",     HTTP_POST, handle_data_wipe);
    server.on("/api/restart",     HTTP_POST, handle_restart);
    server.on("/api/export",      HTTP_GET,  handle_export_csv);
    server.on("/control",         HTTP_GET,  handle_control_get);
    server.on("/api/inv/profiles", HTTP_GET,  handle_inv_profiles);
    server.on("/api/inv/preview",  HTTP_GET,  handle_inv_preview);
    server.on("/api/inv/apply",    HTTP_POST, handle_inv_apply);
    server.on("/api/inv/status",   HTTP_GET,  handle_inv_status);
    server.onNotFound([]() {
        server.send(404, "text/plain", "Not found");
    });
    server.begin();
    DBGSERIAL.println("[Web] Servidor en http://" + WiFi.localIP().toString());

    xTaskCreatePinnedToCore(webserver_task, "webserver",
                             8192, nullptr, 1, nullptr, 0);
}