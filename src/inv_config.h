#pragma once
#include <stdint.h>
#include <stdio.h>
#include "tuning.h"
#include "bat_capacity.h"

// Configuración del inversor (SOLO LECTURA): batería, modo de trabajo y programación horaria («time of
// use»). Lógica pura, sin dependencias de Arduino; probada en `pio test -e native`.
//
// Registros verificados el 2026-12-19 en un SUN-6K-SG05 real contra los ajustes que muestra el inversor
// (mapa Deye MONOFÁSICO; los trifásicos usan otro). Todo cabe en una sola lectura de 76 registros.
//   204 capacidad (Ah) · 210/211 A máx. de carga/descarga · 217/218/219 % apagado/reinicio/batería baja
//   230 A de carga desde la red · 232 carga desde la red (bit 0) · 244 modo de trabajo
//   248 programación: bit 0 = activada, bits 1..7 = lunes..domingo
//   250-255 hora de inicio (HHMM) · 256-261 potencia (W) · 268-273 SOC objetivo (%)
//   274-279 opciones del tramo: bit 0 = cargar desde la red

constexpr uint16_t INV_CFG_BASE  = 204;
constexpr uint16_t INV_CFG_COUNT = 76;     // 204..279
constexpr int      INV_TOU_SLOTS = 6;

struct InvTouSlot {
    uint16_t start_min;      // minuto del día en que empieza; acaba donde empieza el siguiente
    uint16_t power_w;
    uint8_t  soc;            // % objetivo: hasta ahí carga (con red) o descarga
    bool     grid_charge;
};

struct InvConfig {
    bool       valid;        // false: sin leer o con valores no verosímiles
    uint16_t   cap_ah;
    uint16_t   max_charge_a, max_discharge_a, grid_charge_a;
    uint8_t    soc_shutdown, soc_low, soc_restart;
    bool       grid_charge;  // interruptor general de carga desde la red
    uint8_t    mode;         // 0 vender primero · 1 sin excedentes (carga) · 2 sin excedentes (CT)
    bool       tou_enabled;
    uint8_t    days;         // bit 0 = lunes … bit 6 = domingo
    InvTouSlot slot[INV_TOU_SLOTS];
};

// HHMM → minuto del día; -1 si no es una hora. 2400 equivale a las 00:00.
inline int inv_hhmm_to_min(uint16_t v) {
    if (v == 2400) return 0;
    const int h = v / 100, m = v % 100;
    return (h <= 23 && m <= 59) ? h * 60 + m : -1;
}

// Interpreta el bloque 204..279. Devuelve false (y out.valid = false) si algún valor es imposible: es lo
// que cabe esperar de un modelo con otro mapa de registros.
inline bool inv_config_parse(const uint16_t* r, InvConfig& out) {
    out = InvConfig();
    #define INV_R(n) r[(n) - INV_CFG_BASE]
    out.cap_ah          = INV_R(204);
    out.max_charge_a    = INV_R(210);
    out.max_discharge_a = INV_R(211);
    out.grid_charge_a   = INV_R(230);
    if (INV_R(217) > 100 || INV_R(218) > 100 || INV_R(219) > 100) return false;
    out.soc_shutdown    = (uint8_t)INV_R(217);
    out.soc_restart     = (uint8_t)INV_R(218);
    out.soc_low         = (uint8_t)INV_R(219);
    out.grid_charge     = INV_R(232) & 1;
    if (INV_R(244) > 2 || !bat_cap_ah_valid(out.cap_ah)) return false;
    out.mode            = (uint8_t)INV_R(244);
    out.tou_enabled     = INV_R(248) & 1;
    out.days            = (uint8_t)((INV_R(248) >> 1) & 0x7F);
    for (int i = 0; i < INV_TOU_SLOTS; i++) {
        const int start = inv_hhmm_to_min(INV_R(250 + i));
        if (start < 0 || INV_R(268 + i) > 100) return false;
        out.slot[i].start_min   = (uint16_t)start;
        out.slot[i].power_w     = INV_R(256 + i);
        out.slot[i].soc         = (uint8_t)INV_R(268 + i);
        out.slot[i].grid_charge = INV_R(274 + i) & 1;
    }
    #undef INV_R
    out.valid = true;
    return true;
}

// ¿Se aplica la programación ese día? `wday` como en struct tm (0 = domingo)
inline bool inv_tou_day_on(const InvConfig& c, int wday) {
    return c.tou_enabled && ((c.days >> ((wday + 6) % 7)) & 1);
}

// Minuto en que acaba un tramo (inicio del siguiente; menor que el suyo si cruza la medianoche)
inline int inv_tou_end_min(const InvConfig& c, int i) {
    return c.slot[(i + 1) % INV_TOU_SLOTS].start_min;
}

// Duración de un tramo en minutos. 0 = sin usar (misma hora que el siguiente).
inline int inv_tou_len_min(const InvConfig& c, int i) {
    const int d = inv_tou_end_min(c, i) - (int)c.slot[i].start_min;
    return d >= 0 ? d : d + 1440;
}

// Tramo al que pertenece un minuto del día, sin mirar si la programación se aplica
inline int inv_tou_slot_at(const InvConfig& c, int minute) {
    for (int i = 0; i < INV_TOU_SLOTS; i++) {
        int off = minute - (int)c.slot[i].start_min;
        if (off < 0) off += 1440;
        if (off < inv_tou_len_min(c, i)) return i;
    }
    return 0;   // los seis empiezan a la misma hora: un único tramo de todo el día
}

// Tramo vigente, o -1 si no hay configuración, la programación está apagada o hoy no se aplica
inline int inv_tou_active(const InvConfig& c, int wday, int minute) {
    return (c.valid && inv_tou_day_on(c, wday)) ? inv_tou_slot_at(c, minute) : -1;
}

// Hasta dónde va a descargar o cargar la batería, para estimar el tiempo restante.
struct BattLimits { uint8_t floor, target; };

// - Descarga: hasta el SOC del tramo vigente (por debajo el inversor tira de la red) y, si la batería ya
//   está en él o por debajo (p. ej. en un corte de red), hasta el de apagado.
// - Carga: hasta el SOC del tramo si este carga desde la red y aún no se ha llegado; con sol, al 100 %.
// `slot` = inv_tou_active(); -1 si no hay tramo vigente.
inline BattLimits inv_batt_limits(const InvConfig& c, int slot, int soc) {
    BattLimits l;
    l.floor  = c.valid ? c.soc_shutdown : (uint8_t)TUNE_BATT_MIN_SOC;
    l.target = 100;
    if (!c.valid || slot < 0) return l;
    const InvTouSlot& s = c.slot[slot];
    if (soc > s.soc && s.soc > l.floor) l.floor = s.soc;
    if (soc < s.soc && s.grid_charge && c.grid_charge) l.target = s.soc;
    return l;
}

// "12:00-16:00"; el final del día se escribe 24:00
inline void inv_tou_range(const InvConfig& c, int i, char* out, size_t n) {
    const int a = c.slot[i].start_min;
    int b = inv_tou_end_min(c, i);
    if (b == 0) b = 1440;
    snprintf(out, n, "%02d:%02d-%02d:%02d", a / 60, a % 60, b / 60, b % 60);
}
