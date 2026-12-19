#pragma once
#include <Arduino.h>
#include <freertos/semphr.h>
#include "solarman.h"
#include "storage.h"

// Estado global compartido entre main.cpp (setup/loop, hilo LVGL en Core 1) y las
// tareas de red (Core 0). Definido en main.cpp.

extern AppConfig         g_cfg;            // cargada desde NVS en setup()
extern SemaphoreHandle_t g_mutex;          // protege g_energy, g_daily y sus contadores
extern EnergyData        g_energy;
extern DailyStats        g_daily;
// Contadores de secuencia: se incrementan SIEMPRE bajo g_mutex al publicar un
// dato nuevo. loop() recuerda el último visto y copia el dato bajo el mutex
// (DEYE-11).
// Autonomía estimada de la batería (battery_estimate.h, DEYE-33), empaquetada con
// battery_eta_pack(). La calcula solarmanTask tras cada lectura buena; 0 = sin estimación.
extern volatile uint32_t g_batt_eta;
// Capacidad de la batería: lo que el inversor tiene configurado (reg. 204, Ah; 0 = sin leer) y la efectiva
// en Wh que se está usando (la del inversor o la manual, ver bat_capacity.h). La publica solarmanTask.
extern volatile uint16_t g_batt_cap_ah;
extern volatile uint32_t g_batt_cap_wh;
// Configuración leída del inversor (inv_config.h) y millis() de esa lectura (0 = ninguna). Las publica
// solarmanTask bajo g_mutex. La pantalla pone g_inv_cfg_req a true para pedir una lectura inmediata.
extern InvConfig         g_inv_cfg;
extern uint32_t          g_inv_cfg_ms;
extern volatile bool     g_inv_cfg_req;
extern uint32_t          g_energy_seq;
extern uint32_t          g_daily_seq;
extern volatile bool     g_wifi_connected;

// Serializa las escrituras en flash de Core 0 con el volcado al display de
// Core 1 (en las placas P4 ambos compiten por la PSRAM/flash). nullptr en la
// Sunton, donde no hace falta.
extern SemaphoreHandle_t g_flash_display_mutex;

// Toma g_flash_display_mutex mientras viva el objeto (no hace nada si es nullptr)
class FlashGuard {
public:
    FlashGuard()  { if (g_flash_display_mutex) xSemaphoreTake(g_flash_display_mutex, portMAX_DELAY); }
    ~FlashGuard() { if (g_flash_display_mutex) xSemaphoreGive(g_flash_display_mutex); }
    FlashGuard(const FlashGuard&) = delete;
    FlashGuard& operator=(const FlashGuard&) = delete;
};
