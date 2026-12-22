#include "indoor_sensor.h"
#include <Arduino.h>
#include <Wire.h>
#include "config.h"
#include "sht4x.h"
#include "tuning.h"
#include "safe_serial.h"

static volatile uint32_t s_value = INDOOR_NONE;   // indoor_pack(): lo escribe loop(), lo lee cualquier tarea

static bool     s_waiting = false;    // medida pedida, resultado pendiente
static uint32_t s_t_ms    = 0;        // cuándo se pidió la medida o terminó el último intento
static uint32_t s_wait_ms = 0;        // cuánto esperar desde s_t_ms
static uint8_t  s_fails   = 0;        // seguidos

static bool bus_begin()
{
    if (!Wire1.begin(INDOOR_SDA, INDOOR_SCL, TUNE_INDOOR_I2C_HZ)) return false;
    Wire1.setTimeOut(TUNE_INDOOR_I2C_TIMEOUT_MS);   // corto: se llama desde el hilo de la pantalla
    return true;
}

void indoor_begin()
{
    if (!bus_begin()) APP_LOGW("Sonda", "No se pudo abrir el bus I2C (SDA %d, SCL %d)", INDOOR_SDA, INDOOR_SCL);
    s_t_ms = millis();
    s_wait_ms = 0;
}

static void finish(bool ok)
{
    s_waiting = false;
    s_t_ms = millis();
    if (ok) { s_fails = 0; s_wait_ms = TUNE_INDOOR_PERIOD_MS; return; }

    s_wait_ms = TUNE_INDOOR_RETRY_MS;
    if (s_fails < 255) s_fails++;
    if (s_fails == TUNE_INDOOR_LOST_FAILS && s_value != INDOOR_NONE) {
        s_value = INDOOR_NONE;
        APP_LOGW("Sonda", "La sonda interior ha dejado de responder");
        // Desenchufada a mitad de un byte puede dejar el bus ocupado: volver a abrirlo lo libera
        Wire1.end();
        bus_begin();
    }
}

void indoor_tick()
{
    if (millis() - s_t_ms < s_wait_ms) return;

    if (!s_waiting) {
        // Primero solo la dirección: sin sonda, el Arduino 3 (Guition) registraría un error por cada orden
        Wire1.beginTransmission(SHT4X_ADDR);
        if (Wire1.endTransmission() != 0) { finish(false); return; }
        Wire1.beginTransmission(SHT4X_ADDR);
        Wire1.write(SHT4X_CMD_MEASURE);
        if (Wire1.endTransmission() != 0) { finish(false); return; }
        s_waiting = true;
        s_t_ms = millis();
        s_wait_ms = 15;            // la conversión dura 8,3 ms como mucho
        return;
    }

    uint8_t r[SHT4X_REPLY_LEN] = {};
    float t, rh;
    bool ok = Wire1.requestFrom((uint8_t)SHT4X_ADDR, (uint8_t)SHT4X_REPLY_LEN) == SHT4X_REPLY_LEN;
    for (size_t i = 0; ok && i < SHT4X_REPLY_LEN; i++) r[i] = (uint8_t)Wire1.read();
    ok = ok && sht4x_parse(r, &t, &rh);
    if (ok) {
        if (s_value == INDOOR_NONE) APP_LOGI("Sonda", "Sonda interior SHT40: %.1f grados, %.0f %%", (double)t, (double)rh);
        s_value = indoor_pack(t, rh);
    }
    finish(ok);
}

bool indoor_get(IndoorData& out)
{
    return indoor_unpack(s_value, &out.temp_c, &out.rh_pct);
}
