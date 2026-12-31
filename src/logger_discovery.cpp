#include "logger_discovery.h"
#include "solarman.h"
#include "solarman_proto.h"
#include "config.h"
#include "tuning.h"
#include "safe_serial.h"
#include <Arduino.h>
#include <WiFi.h>
#include <WiFiUdp.h>
#include <lwip/sockets.h>
#include <lwip/etharp.h>
#include <lwip/netif.h>
#include <lwip/tcpip.h>
#include <errno.h>
#include <fcntl.h>

static const uint16_t DISCOVERY_PORT   = 48899;
static const uint16_t DISCOVERY_LOCAL  = 48898;
static const uint32_t DISCOVERY_WAIT_MS = 2000;
static const int      MAX_CANDIDATES   = 4;

// Barrido TCP de respaldo: algunos loggers no contestan al descubrimiento UDP (ni por broadcast ni
// por unicast) pero sí aceptan conexiones en el 8899. Se prueban en lotes pequeños porque lwIP solo
// tiene 16 sockets y los comparten el servidor web, Telegram y MQTT.
static const int      TCP_BATCH        = 6;
// Cuando contesta, el stick lo hace en menos de 130 ms, pero con otro equipo consultándolo dejó sin
// respuesta casi la mitad de los barridos (medido en una JC1060P470 el 2026-12-30), y lwIP no repite la
// conexión hasta pasados segundos. Por eso se insiste en las direcciones que existen (responden al ARP) y
// callan en el puerto y, si no sale nada, se repite el barrido.
static const uint32_t TCP_WAIT_MS      = 250;
static const int      SILENT_MAX       = 12;
static const int      SILENT_TRIES     = 6;
static const uint32_t SILENT_WAIT_MS   = 400;
static const uint32_t SILENT_PAUSE_MS  = 400;

// ── ¿Responde al ARP? ─────────────────────────────────────────────────────
// La tabla ARP solo se puede mirar desde la tarea de lwIP. Es pequeña (10 entradas): hay que preguntar
// justo después de probar la dirección.
struct ArpQuery { const uint32_t* hosts; int n; bool* alive; SemaphoreHandle_t done; };

static void arp_query_cb(void* arg) {
    ArpQuery* q = (ArpQuery*)arg;
    for (int i = 0; i < q->n; i++) {
        ip4_addr_t ip;
        ip.addr = htonl(q->hosts[i]);
        struct eth_addr* mac = nullptr;
        const ip4_addr_t* found = nullptr;
        q->alive[i] = netif_default && etharp_find_addr(netif_default, &ip, &mac, &found) >= 0;
    }
    xSemaphoreGive(q->done);
}

static void arp_alive(const uint32_t* hosts, int n, bool* alive) {
    for (int i = 0; i < n; i++) alive[i] = false;
    ArpQuery q = { hosts, n, alive, xSemaphoreCreateBinary() };
    if (!q.done) return;
    if (tcpip_callback(arp_query_cb, &q) == ERR_OK) xSemaphoreTake(q.done, portMAX_DELAY);
    vSemaphoreDelete(q.done);
}

enum TcpProbe : uint8_t { TCP_SILENT, TCP_REFUSED, TCP_OPEN };

// Intenta conectar a la vez con las `n` direcciones (<= TCP_BATCH). Devuelve cuántas se han podido probar
// (menos de `n` si faltan sockets).
static int tcp_try(const uint32_t* hosts, int n, uint32_t wait_ms, TcpProbe* res) {
    int fds[TCP_BATCH];
    int cnt = 0, pending = 0;
    for (; cnt < n; cnt++) {
        int fd = socket(AF_INET, SOCK_STREAM, 0);
        if (fd < 0) break;                           // sin sockets libres
        fcntl(fd, F_SETFL, fcntl(fd, F_GETFL, 0) | O_NONBLOCK);
        sockaddr_in sa = {};
        sa.sin_family = AF_INET;
        sa.sin_port = htons(LOGGER_PORT);
        sa.sin_addr.s_addr = htonl(hosts[cnt]);
        res[cnt] = TCP_SILENT;
        if (connect(fd, (sockaddr*)&sa, sizeof(sa)) < 0 && errno != EINPROGRESS) { close(fd); fd = -1; }
        else pending++;
        fds[cnt] = fd;
    }
    const uint32_t t0 = millis();
    bool done[TCP_BATCH] = {};
    while (pending > 0 && millis() - t0 < wait_ms) {
        fd_set w;
        FD_ZERO(&w);
        int maxfd = -1;
        for (int i = 0; i < cnt; i++)
            if (fds[i] >= 0 && !done[i]) { FD_SET(fds[i], &w); if (fds[i] > maxfd) maxfd = fds[i]; }
        timeval tv = { 0, 50000 };
        if (select(maxfd + 1, nullptr, &w, nullptr, &tv) <= 0) continue;
        for (int i = 0; i < cnt; i++) {
            if (fds[i] < 0 || done[i] || !FD_ISSET(fds[i], &w)) continue;
            int err = 1;
            socklen_t el = sizeof(err);
            getsockopt(fds[i], SOL_SOCKET, SO_ERROR, &err, &el);
            res[i] = err == 0 ? TCP_OPEN : err == ECONNREFUSED || err == ECONNRESET ? TCP_REFUSED : TCP_SILENT;
            done[i] = true;
            pending--;
        }
    }
    for (int i = 0; i < cnt; i++) if (fds[i] >= 0) close(fds[i]);
    return cnt;
}

static void add_ip(char (*ips)[16], int* n, int max, uint32_t host) {
    if (*n >= max) return;
    snprintf(ips[(*n)++], 16, "%u.%u.%u.%u", (unsigned)((host >> 24) & 255), (unsigned)((host >> 16) & 255),
             (unsigned)((host >> 8) & 255), (unsigned)(host & 255));
}

static bool cancelled(bool (*cancel)()) { return cancel && cancel(); }

// Devuelve cuántas IP de la subred local aceptan una conexión TCP al puerto del logger (<= max).
static int logger_scan_tcp(char (*ips)[16], int max, bool (*cancel)()) {
    const uint32_t self = ntohl((uint32_t)WiFi.localIP());
    uint32_t first, last;
    if (!solarman_scan_range(self, ntohl((uint32_t)WiFi.subnetMask()), &first, &last)) return 0;

    int n = 0, n_silent = 0;
    uint32_t silent[SILENT_MAX];
    uint32_t h = first;
    while (h <= last && n < max && !cancelled(cancel)) {
        uint32_t hosts[TCP_BATCH];
        TcpProbe res[TCP_BATCH];
        bool alive[TCP_BATCH];
        int want = 0;
        for (uint32_t k = h; k <= last && want < TCP_BATCH; k++) if (k != self) hosts[want++] = k;
        if (want == 0) break;
        const int cnt = tcp_try(hosts, want, TCP_WAIT_MS, res);
        if (cnt == 0) break;                         // ni un socket disponible: no insistir
        arp_alive(hosts, cnt, alive);
        for (int i = 0; i < cnt; i++) {
            if (res[i] == TCP_OPEN) add_ip(ips, &n, max, hosts[i]);
            else if (res[i] == TCP_SILENT && alive[i] && n_silent < SILENT_MAX) silent[n_silent++] = hosts[i];
        }
        h = hosts[cnt - 1] + 1;
    }
    if (n > 0 || n_silent == 0) return n;

    APP_LOGI("Discovery", "%d equipo(s) sin respuesta en el puerto %u: se insiste", n_silent, (unsigned)LOGGER_PORT);
    for (int t = 0; t < SILENT_TRIES && n == 0 && !cancelled(cancel); t++) {
        vTaskDelay(pdMS_TO_TICKS(SILENT_PAUSE_MS));
        for (int b = 0; b < n_silent; b += TCP_BATCH) {
            TcpProbe res[TCP_BATCH];
            const int left = n_silent - b;
            const int cnt = tcp_try(silent + b, left < TCP_BATCH ? left : TCP_BATCH, SILENT_WAIT_MS, res);
            for (int i = 0; i < cnt; i++) if (res[i] == TCP_OPEN) add_ip(ips, &n, max, silent[b + i]);
        }
        if (n) APP_LOGI("Discovery", "encontrado al insistir (%d de %d)", t + 1, SILENT_TRIES);
    }
    return n;
}

int logger_scan(char (*ips)[16], int max, int passes, bool (*cancel)()) {
    int n = 0;
    WiFiUDP udp;
    if (!udp.begin(DISCOVERY_LOCAL)) {
        DBGSERIAL.println("[Discovery] No se pudo abrir el socket UDP");
        return 0;
    }

    // Sondas habituales según el módulo WiFi del stick (la primera es la de la app de Solarman)
    static const char* PROBES[] = { "WIFIKIT-214028-READ", "WIFI-KIT", "HF-A11ASSISTHREAD" };
    for (const char* p : PROBES) {
        udp.beginPacket(WiFi.broadcastIP(), DISCOVERY_PORT);
        udp.write((const uint8_t*)p, strlen(p));
        udp.endPacket();
    }

    uint32_t t0 = millis();
    while (millis() - t0 < DISCOVERY_WAIT_MS && n < max && !cancelled(cancel)) {
        int len = udp.parsePacket();
        if (len <= 0) { vTaskDelay(pdMS_TO_TICKS(20)); continue; }
        char buf[64];
        int r = udp.read((uint8_t*)buf, sizeof(buf) - 1);
        if (r <= 0) continue;
        buf[r] = '\0';
        char ip[16];
        if (!solarman_parse_discovery_reply(buf, r, ip, sizeof(ip))) {
            DBGSERIAL.printf("[Discovery] Respuesta ignorada de %s: %.*s\n",
                             udp.remoteIP().toString().c_str(), r, buf);
            continue;
        }
        bool dup = false;
        for (int i = 0; i < n; i++) if (strcmp(ips[i], ip) == 0) dup = true;
        if (!dup) strcpy(ips[n++], ip);
    }
    udp.stop();
    DBGSERIAL.printf("[Discovery] UDP: %d candidato(s)\n", n);
    if (n == 0) {
        // Hay loggers que no contestan al UDP (comprobado con un LSW-3 real): buscar el puerto 8899 abierto
        for (int pass = 1; pass <= passes && n == 0 && WiFi.status() == WL_CONNECTED && !cancelled(cancel); pass++) {
            n = logger_scan_tcp(ips, max, cancel);
            APP_LOGI("Discovery", "Barrido TCP %u (%d de %d): %d candidato(s)", (unsigned)LOGGER_PORT, pass, passes, n);
        }
    }
    return n;
}

bool logger_verify(const char* ip, uint32_t serial, uint8_t unit_id) {
    if (serial == 0) return false;
    SolarmanClient probe(ip, LOGGER_PORT, serial, unit_id);
    EnergyData e{};
    return probe.fetchEnergyData(e) && e.valid;
}

uint32_t logger_read_serial(const char* ip, uint8_t unit_id) {
    WiFiClient client;
    client.setTimeout((TUNE_LOGGER_TIMEOUT_MS + 999) / 1000);
    if (!client.connect(ip, LOGGER_PORT, TUNE_LOGGER_TIMEOUT_MS)) return 0;
    uint8_t frame[SOLARMAN_FRAME_LEN];
    const int len = solarman_build_frame(frame, unit_id, 0, 1, 184, 1);   // lectura (FC 03) del SOC
    client.write(frame, len);

    uint8_t resp[SOLARMAN_HEADER_LEN];
    int got = 0;
    const uint32_t t0 = millis();
    while (got < (int)sizeof(resp) && millis() - t0 < TUNE_LOGGER_TIMEOUT_MS) {
        const int n = client.available() > 0 ? client.read(resp + got, sizeof(resp) - got) : 0;
        if (n > 0) { got += n; continue; }
        if (!client.connected()) break;
        vTaskDelay(pdMS_TO_TICKS(5));
    }
    client.stop();
    const uint32_t serial = solarman_frame_serial(resp, got);
    APP_LOGI("Discovery", "%s: serie %lu", ip, (unsigned long)serial);
    return serial;
}

void logger_probe(const char* ip, uint32_t serial_hint, uint8_t unit_id, LoggerFound& out) {
    out = LoggerFound();
    strlcpy(out.ip, ip, sizeof(out.ip));
    out.serial = serial_hint;

    auto try_serial = [&](uint32_t serial) {
        SolarmanClient probe(ip, LOGGER_PORT, serial, unit_id);
        EnergyData e{};
        if (!probe.fetchEnergyData(e) || !e.valid) return false;
        out.serial = serial;
        out.status = LOGGER_OK;
        out.soc    = e.batt_soc;
        out.pv_w   = e.pv_power;
        return true;
    };

    if (serial_hint && try_serial(serial_hint)) return;
    const uint32_t found = logger_read_serial(ip, unit_id);
    if (found == 0) {
        WiFiClient client;                       // ¿hay algo escuchando o la IP no es de nadie?
        if (client.connect(ip, LOGGER_PORT, TUNE_LOGGER_TIMEOUT_MS)) out.status = LOGGER_NO_SERIAL;
        client.stop();
        return;
    }
    out.serial = found;
    out.status = LOGGER_NO_DATA;
    // Si coincide con el que ya ha fallado se prueba otra vez: el stick atiende una conexión a la vez y
    // la primera lectura puede perderse
    try_serial(found);
}

static bool discover(uint32_t serial, uint8_t unit_id, char* ip_out, size_t ip_out_size, bool (*cancel)()) {
    if (serial == 0 || ip_out_size < 16) return false;

    char cand[MAX_CANDIDATES][16];
    const int n_cand = logger_scan(cand, MAX_CANDIDATES, 1, cancel);

    // Verificar cada candidato con una lectura real firmada con nuestro nº de serie
    for (int i = 0; i < n_cand && !cancelled(cancel); i++) {
        if (logger_verify(cand[i], serial, unit_id)) {
            strncpy(ip_out, cand[i], ip_out_size - 1);
            ip_out[ip_out_size - 1] = '\0';
            DBGSERIAL.printf("[Discovery] Logger encontrado: %s\n", ip_out);
            return true;
        }
    }
    return false;
}

static volatile bool s_discovering = false;
bool logger_discover_running() { return s_discovering; }

bool logger_discover(uint32_t serial, uint8_t unit_id, char* ip_out, size_t ip_out_size, bool (*cancel)()) {
    s_discovering = true;          // antes de mirar `cancel`: así una de las dos búsquedas ve siempre a la otra
    const bool ok = !cancelled(cancel) && discover(serial, unit_id, ip_out, ip_out_size, cancel);
    s_discovering = false;
    return ok;
}
