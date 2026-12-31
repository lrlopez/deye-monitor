#include "logger_search.h"
#include <Arduino.h>
#include <string.h>
#include "config.h"

static struct {
    volatile bool running;
    volatile bool done;
    uint32_t      hint;
    char          ip[16];               // vacía: buscar en toda la red
    LoggerFound   res[LOGGER_SEARCH_MAX];
    int           n;
} s_job;                                // la tarea escribe; el hilo LVGL solo lee con `done`

static void search_task(void*) {
    // El redescubrimiento automático se retira al ver esta búsqueda: esperar a que suelte los sockets y el stick
    for (int i = 0; i < 200 && logger_discover_running(); i++) vTaskDelay(pdMS_TO_TICKS(50));
    char ips[LOGGER_SEARCH_MAX][16];
    int n = 1;
    if (s_job.ip[0]) strlcpy(ips[0], s_job.ip, sizeof(ips[0]));
    else             n = logger_scan(ips, LOGGER_SEARCH_MAX);
    for (int i = 0; i < n; i++) {
        logger_probe(ips[i], s_job.hint, MODBUS_UNIT_ID, s_job.res[i]);
        if (s_job.res[i].status == LOGGER_OK) continue;
        // El stick atiende una conexión a la vez: si otro equipo lo estaba consultando, a la segunda contesta
        vTaskDelay(pdMS_TO_TICKS(1000));
        LoggerFound again;
        logger_probe(ips[i], s_job.hint, MODBUS_UNIT_ID, again);
        if (again.status > s_job.res[i].status) s_job.res[i] = again;
    }
    s_job.n = n;
    s_job.done = true;
    s_job.running = false;
    vTaskDelete(nullptr);
}

bool logger_search_running() { return s_job.running; }

bool logger_search_start(uint32_t serial_hint, const char* ip) {
    if (s_job.running) return false;
    s_job.hint = serial_hint;
    strlcpy(s_job.ip, ip ? ip : "", sizeof(s_job.ip));
    s_job.n = 0;
    s_job.done = false;
    s_job.running = true;
    if (xTaskCreatePinnedToCore(search_task, "logger_scan", 8192, nullptr, 1, nullptr, 0) != pdPASS) {
        s_job.running = false;
        return false;
    }
    return true;
}

bool logger_search_take(LoggerFound* out, int* n) {
    if (!s_job.done || s_job.running) return false;
    s_job.done = false;
    int m = 0;
    for (int st = LOGGER_OK; st >= LOGGER_NO_REPLY; st--)
        for (int i = 0; i < s_job.n; i++) {
            if (s_job.res[i].status != st) continue;
            // Un equipo cualquiera con ese puerto abierto: solo si no hay nada mejor
            if (st <= LOGGER_NO_SERIAL && m > 0 && out[0].status > LOGGER_NO_SERIAL) continue;
            out[m++] = s_job.res[i];
        }
    *n = m;
    return true;
}
