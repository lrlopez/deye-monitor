#include "mqtt_client.h"
#include <WiFi.h>
#include <PubSubClient.h>
#include "app_state.h"
#include "config.h"
#include "storage.h"
#include "solarman.h"
#include "mqtt_ha.h"
#include "safe_serial.h"
#include "inv_remote.h"
#include "indoor_sensor.h"
#include "data_age.h"

static volatile bool s_connected = false;
bool mqtt_connected() { return s_connected; }

static const uint32_t RECONNECT_MS = 15000;   // entre intentos de conexión
static const uint32_t MIN_PUBLISH_MS = 5000;  // entre publicaciones de estado
static const uint32_t HEARTBEAT_MS = 60000;   // republicar aunque no haya lectura nueva

// Publica el descubrimiento de `count` sensores (retained). false si alguna publicación falla.
static bool publish_discovery(PubSubClient& c, const char* node, const char* prefix,
                              const MqttSensor* sensors, size_t count) {
    char topic[96], payload[768];
    for (size_t i = 0; i < count; i++) {
        mqtt_discovery_topic(topic, sizeof topic, node, sensors[i].key);
        if (mqtt_discovery_payload(payload, sizeof payload, node, prefix, sensors[i], APP_VERSION) < 0) return false;
        if (!c.publish(topic, payload, true)) return false;
    }
    return true;
}

static bool publish_state(PubSubClient& c, const char* prefix) {
    EnergyData e{};
    DailyStats d{};
    if (g_mutex && xSemaphoreTake(g_mutex, pdMS_TO_TICKS(200)) == pdTRUE) {
        e = g_energy; d = g_daily; xSemaphoreGive(g_mutex);
    }
    if (!e.valid) return true;   // aún sin datos: nada que publicar

    MqttState s;
    s.pv_w = (int)e.pv_power; s.grid_w = (int)e.grid_power; s.batt_w = (int)e.batt_power;
    s.batt_soc = (int)e.batt_soc; s.load_w = (int)e.load_power; s.batt_v = e.batt_voltage_v;
    if (inv_temp_available(d)) s.temp_c = d.inv_temp_c;
    if (d.valid) {
        s.daily_valid = true;
        s.pv_kwh = d.pv_kwh; s.load_kwh = d.load_kwh; s.import_kwh = d.import_kwh;
        s.export_kwh = d.export_kwh; s.chg_kwh = d.batt_charge_kwh; s.dis_kwh = d.batt_discharge_kwh;
    }
    IndoorData in;
    if (indoor_get(in)) { s.in_temp_c = in.temp_c; s.in_rh = in.rh_pct; }
    char topic[64], payload[448];
    snprintf(topic, sizeof topic, "%s/state", prefix);
    if (mqtt_state_payload(payload, sizeof payload, s) < 0) return false;
    return c.publish(topic, payload, false);
}

// Comunicación con el inversor (retained): con "offline", Home Assistant da las lecturas en vivo por
// no disponibles en vez de repetir el último valor. `published`: -1 = nada en esta conexión.
static bool publish_live(PubSubClient& c, const char* prefix, int8_t& published) {
    uint32_t ms = 0;
    if (!g_mutex || xSemaphoreTake(g_mutex, pdMS_TO_TICKS(200)) != pdTRUE) return false;
    ms = g_energy_ms;
    xSemaphoreGive(g_mutex);
    const int8_t live = data_age(millis(), ms).stale ? 0 : 1;
    if (live == published) return true;
    char topic[64];
    snprintf(topic, sizeof topic, "%s/live", prefix);
    if (!c.publish(topic, live ? "online" : "offline", true)) return false;
    published = live;
    return true;
}

// ── Selector del perfil del inversor (fase 5) ─────────────────────────────
static char s_prof_cmd_topic[64];
static volatile bool s_prof_force = false;   // republicar el estado (tras una orden, aunque falle)

static void on_message(char* topic, byte* payload, unsigned int len) {
    if (strcmp(topic, s_prof_cmd_topic) != 0) return;
    if (!Storage.loadMqttConfig().allow_profile) { APP_LOGW("MQTT", "Orden de perfil ignorada: no permitida en /admin"); return; }
    char q[INV_PROF_NAME_LEN + 8];
    const unsigned n = len < sizeof(q) - 1 ? len : sizeof(q) - 1;
    memcpy(q, payload, n); q[n] = 0;
    s_prof_force = true;   // HA vuelve al estado real si la orden no se aplica
    if (strcmp(q, MQTT_PROFILE_CUSTOM) == 0) return;
    static InvRemoteProfiles pr;
    inv_remote_profiles(pr);
    const int i = inv_profile_find(pr.p, pr.ok, q);
    if (i < 0) { APP_LOGW("MQTT", "Perfil desconocido: %s", q); return; }
    char detail[160];
    const InvRemoteErr e = inv_remote_apply(i, IR_FROM_MQTT, detail, sizeof(detail));
    if (e != IR_OK) APP_LOGW("MQTT", "Perfil %s: %s %s", q, inv_remote_err_text(e), detail);
}

// Publica (retained) el descubrimiento del selector y su estado cuando cambian. Con `allow` falso
// borra la entidad (carga vacía retenida). `force` repite todo (conexión nueva).
static bool publish_profile(PubSubClient& c, const char* node, const char* prefix, bool allow, bool force) {
    static uint32_t s_disc_key = 0, s_state_key = 0;
    static bool s_had = false;
    if (force) { s_disc_key = s_state_key = 0; s_had = true; }
    char topic[96];
    mqtt_profile_select_topic(topic, sizeof topic, node);
    if (!allow) {
        if (s_had) {
            if (!c.publish(topic, "", true)) return false;
            char st[64];
            snprintf(st, sizeof st, "%s/inv_profile", prefix);
            c.publish(st, "", true);
        }
        s_had = false; s_disc_key = s_state_key = 0;
        return true;
    }
    static InvRemoteProfiles pr;
    inv_remote_profiles(pr);
    const char* names[INV_PROF_MAX];
    int count = 0;
    uint32_t h = 2166136261u;                    // FNV-1a de los nombres
    for (int i = 0; i < INV_PROF_MAX; i++) {
        if (!pr.ok[i]) continue;
        names[count++] = pr.p[i].name;
        for (const char* p = pr.p[i].name; *p; ++p) h = (h ^ (uint8_t)*p) * 16777619u;
        h = (h ^ 0xFFu) * 16777619u;
    }
    h |= 1;
    if (h != s_disc_key) {
        static char payload[1024];
        if (mqtt_profile_select_payload(payload, sizeof payload, node, prefix, names, count, APP_VERSION) < 0) return false;
        if (!c.publish(topic, payload, true)) return false;
        s_disc_key = h; s_state_key = 0; s_had = true;
    }
    if (!pr.cfg_valid) return true;              // sin lectura del inversor: nada que decir aún
    const char* st = pr.in_use >= 0 && pr.ok[pr.in_use] ? pr.p[pr.in_use].name : MQTT_PROFILE_CUSTOM;
    uint32_t sk = 2166136261u;
    for (const char* p = st; *p; ++p) sk = (sk ^ (uint8_t)*p) * 16777619u;
    sk |= 1;
    if (sk != s_state_key || s_prof_force) {
        snprintf(topic, sizeof topic, "%s/inv_profile", prefix);
        if (!c.publish(topic, st, true)) return false;
        s_state_key = sk; s_prof_force = false;
    }
    return true;
}

static void mqtt_task(void*) {
    WiFiClient net;
    PubSubClient client(net);
    client.setBufferSize(1280);   // el descubrimiento del selector de perfiles lleva los nombres
    client.setCallback(on_message);
    client.setSocketTimeout(5);

    MqttConfig cfg{};
    char applied_key[200] = "";      // huella de la configuración con la que se conectó
    uint32_t last_cfg_ms = 0, last_try_ms = 0, last_pub_ms = 0;
    uint32_t seen_seq = 0;
    bool need_discovery = true;
    bool indoor_announced = false;   // en esta conexión
    bool prof_force = true;
    int8_t live_published = -1;
    uint32_t last_prof_ms = 0;

    for (;;) {
        const uint32_t now = millis();

        if (last_cfg_ms == 0 || now - last_cfg_ms > 5000) {
            cfg = Storage.loadMqttConfig();
            last_cfg_ms = now ? now : 1;
        }
        char key[200];
        snprintf(key, sizeof key, "%d|%s|%u|%s|%s|%s", (int)cfg.enabled, cfg.host, (unsigned)cfg.port,
                 cfg.user, cfg.pass, cfg.prefix);   // allow_profile se aplica sin reconectar
        if (strcmp(key, applied_key) != 0) {            // configuración nueva: reconectar
            if (client.connected()) client.disconnect();
            s_connected = false;
            applied_key[0] = '\0';
            last_try_ms = 0;
        }

        const bool usable = cfg.enabled && cfg.host[0] && mqtt_valid_prefix(cfg.prefix) &&
                            WiFi.status() == WL_CONNECTED;
        if (!usable) {
            if (client.connected()) client.disconnect();
            s_connected = false;
            vTaskDelay(pdMS_TO_TICKS(2000));
            continue;
        }

        if (!client.connected()) {
            s_connected = false;
            if (last_try_ms == 0 || now - last_try_ms >= RECONNECT_MS) {
                last_try_ms = now ? now : 1;
                client.setServer(cfg.host, cfg.port);
                char node[40];
                strlcpy(node, g_cfg.mdns_hostname[0] ? g_cfg.mdns_hostname : MDNS_HOSTNAME, sizeof node);
                char cid[64], status[64];
                snprintf(cid, sizeof cid, "deye-%s", node);
                snprintf(status, sizeof status, "%s/status", cfg.prefix);
                APP_LOGI("MQTT", "Conectando a %s:%u...", cfg.host, (unsigned)cfg.port);
                const bool ok = cfg.user[0]
                    ? client.connect(cid, cfg.user, cfg.pass, status, 0, true, "offline")
                    : client.connect(cid, nullptr, nullptr, status, 0, true, "offline");
                if (ok) {
                    client.publish(status, "online", true);
                    snprintf(s_prof_cmd_topic, sizeof s_prof_cmd_topic, "%s/inv_profile/set", cfg.prefix);
                    client.subscribe(s_prof_cmd_topic);   // las órdenes se ignoran si no está permitido
                    prof_force = true;
                    need_discovery = true;
                    indoor_announced = false;
                    live_published = -1;
                    strlcpy(applied_key, key, sizeof applied_key);
                    seen_seq = 0;                       // publicar el estado enseguida
                    last_pub_ms = 0;
                    s_connected = true;
                    APP_LOGI("MQTT", "Conectado");
                } else {
                    APP_LOGW("MQTT", "No se pudo conectar (rc=%d)", client.state());
                    strlcpy(applied_key, key, sizeof applied_key);   // no reintentar en bucle por cambio de config
                }
            }
            vTaskDelay(pdMS_TO_TICKS(500));
            continue;
        }

        client.loop();

        if (need_discovery) {
            need_discovery = !publish_discovery(client, g_cfg.mdns_hostname[0] ? g_cfg.mdns_hostname : MDNS_HOSTNAME,
                                                cfg.prefix, MQTT_SENSORS, MQTT_SENSOR_COUNT);
            if (need_discovery) APP_LOGW("MQTT", "Descubrimiento HA incompleto: se reintentará");
        }
        // La sonda interior se anuncia al detectarla (si luego se quita, sus valores pasan a null)
        IndoorData in;
        if (!indoor_announced && !need_discovery && indoor_get(in))
            indoor_announced = publish_discovery(client, g_cfg.mdns_hostname[0] ? g_cfg.mdns_hostname : MDNS_HOSTNAME,
                                                 cfg.prefix, MQTT_INDOOR_SENSORS, MQTT_INDOOR_COUNT);

        if (prof_force || s_prof_force || now - last_prof_ms >= 2000) {
            const char* node = g_cfg.mdns_hostname[0] ? g_cfg.mdns_hostname : MDNS_HOSTNAME;
            if (publish_profile(client, node, cfg.prefix, cfg.allow_profile, prof_force)) prof_force = false;
            last_prof_ms = now ? now : 1;
        }

        const uint32_t seq = g_energy_seq;
        if ((seq != seen_seq && now - last_pub_ms >= MIN_PUBLISH_MS) || now - last_pub_ms >= HEARTBEAT_MS) {
            if (publish_state(client, cfg.prefix)) { seen_seq = seq; last_pub_ms = now ? now : 1; }
        }
        publish_live(client, cfg.prefix, live_published);   // tras el estado: al volver, el valor ya es el nuevo
        vTaskDelay(pdMS_TO_TICKS(250));
    }
}

void mqtt_start() {
    xTaskCreatePinnedToCore(mqtt_task, "mqtt", 8192, nullptr, 1, nullptr, 0);
}
