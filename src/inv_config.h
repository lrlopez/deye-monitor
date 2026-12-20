#pragma once
#include <stdint.h>
#include <stdio.h>
#include "tuning.h"
#include "bat_capacity.h"

// Configuración del inversor (lectura y, con lista blanca, escritura): batería, modo de trabajo y programación horaria («time of
// use»). Lógica pura, sin dependencias de Arduino; probada en `pio test -e native`.
//
// Registros verificados el 2026-12-19 en un SUN-6K-SG05 real contra los ajustes que muestra el inversor
// (mapa Deye MONOFÁSICO; los trifásicos usan otro). Todo cabe en una sola lectura de 76 registros.
//   204 capacidad (Ah) · 210/211 A máx. de carga/descarga · 217/218/219 % apagado/reinicio/batería baja
//   230 A de carga desde la red · 232 carga desde la red (bit 0) · 244 modo de trabajo
//   248 programación: bit 0 = activada, bits 1..7 = lunes..domingo
//   250-255 hora de inicio (HHMM) · 256-261 potencia (W) · 268-273 SOC objetivo (%)
//   274-279 opciones del tramo: bit 0 = cargar desde la red (bit 2 activo y sin identificar: no es «Gen»)
//   243 patrón de energía · 245 W máx. de venta · 247 vender excedente solar (bit 0); verificados el
//   2026-12-19 con fotos del panel (Work Mode: Load First, Max Sell Power 3500, Solar Sell marcado)
//   229 % de inicio de la carga desde la red (Battery Setting 2: Grid Charge, Start 30 %). Ojo: la columna
//   del generador (226/227) tenía los mismos valores (30 %, 40 A); el orden sigue el mapa de ha-solarman.
//   280 funciones especiales: bit 8 = «Grid Peak Shaving» (límite de importación de la red) · 293 su
//   potencia (W). Verificado el 2026-12-20 con foto del panel (Work Mode: Grid Peak Shaving marcado,
//   3500 W) frente a la lectura 280 = 0x2100, 293 = 3500. Coincide con kellerza/sunsynk (280 & 0xF00,
//   on = 0x100) y con un usuario que pasaba de 0x2000 a 0x2100 al activarlo. Solo se toca el bit 8.

constexpr uint16_t INV_CFG_BASE  = 204;
constexpr uint16_t INV_CFG_COUNT = 90;     // 204..293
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
    uint8_t    grid_charge_soc;  // % por debajo del cual empieza a cargar desde la red
    uint8_t    soc_shutdown, soc_low, soc_restart;
    bool       grid_charge;  // interruptor general de carga desde la red
    uint8_t    mode;         // 0 vender primero · 1 sin excedentes (carga) · 2 sin excedentes (CT)
    uint8_t    energy_pattern;   // 0 batería primero · 1 cargas primero (Load First)
    uint16_t   max_sell_w;       // potencia máxima de venta a la red
    bool       solar_sell;       // vender el excedente solar
    bool       peak_shave;       // límite de importación de la red («Grid Peak Shaving», 280 bit 8)
    uint16_t   peak_shave_w;     // ese límite (293)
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

// Interpreta el bloque 204..293. Devuelve false (y out.valid = false) si algún valor es imposible: es lo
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
    out.grid_charge_soc = (uint8_t)(INV_R(229) > 255 ? 255 : INV_R(229));   // fuera de rango: lo frena validate
    if (INV_R(244) > 2 || !bat_cap_ah_valid(out.cap_ah)) return false;
    out.mode            = (uint8_t)INV_R(244);
    // Sin rechazo aquí: un valor raro no debe ocultar la configuración; inv_config_validate() lo frena al escribir
    out.energy_pattern  = (uint8_t)(INV_R(243) & 0xFF);
    out.max_sell_w      = INV_R(245);
    out.solar_sell      = INV_R(247) & 1;
    out.peak_shave      = (INV_R(280) >> 8) & 1;
    out.peak_shave_w    = INV_R(293);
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

// ══ Escritura (fase 1 del plan de control; aún sin pantalla que la use) ══════════════════════════════
// Todo cambio sale de un InvConfig y del bloque 204..293 leído JUSTO ANTES en bruto:
//   inv_config_validate()  ¿se puede escribir este InvConfig? (rangos + reglas cruzadas)
//   inv_config_encode()    InvConfig → registros, sobre el bloque leído (conserva los bits desconocidos)
//   inv_config_plan()      registros cambiados → bloques contiguos para FC 16, interruptores al final
//   inv_config_mismatch()  relectura: ¿quedó cada registro escribible como se pidió?
// Solo se escribe lo de la lista blanca (inv_reg_rule): verificado en un SUN-6K-SG05 el 2026-12-19.
// Todo lo demás del bloque (tensiones, capacidad, generador, 206 exportación cero) es solo lectura.

struct InvRegRule {
    uint16_t reg;
    uint16_t mask;      // bits que DeyeRT puede cambiar; el resto se conserva tal como se leyó
    uint16_t min, max;  // rango del valor enmascarado
    bool     sw;        // interruptor: se escribe después del contenido
};

// Lista blanca. Las horas (250-255) se comprueban aparte (HHMM). Los SOC de tramo, contra el de apagado.
inline const InvRegRule* inv_reg_rule(uint16_t reg) {
    static const InvRegRule R[] = {
        { 210, 0xFFFF, 0, TUNE_INV_MAX_BATT_A, false },      // A máx. de carga
        { 211, 0xFFFF, 0, TUNE_INV_MAX_BATT_A, false },      // A máx. de descarga
        { 217, 0xFFFF, TUNE_INV_MIN_SOC, 100, false },       // % apagado
        { 218, 0xFFFF, TUNE_INV_MIN_SOC, 100, false },       // % reinicio
        { 219, 0xFFFF, TUNE_INV_MIN_SOC, 100, false },       // % batería baja
        { 229, 0xFFFF, TUNE_INV_MIN_SOC, 100, false },       // % de inicio de la carga desde la red
        { 230, 0xFFFF, 0, TUNE_INV_MAX_BATT_A, false },      // A de carga desde la red
        { 232, 0x0001, 0, 1, true },                         // carga desde la red (bit 0)
        { 243, 0xFFFF, 0, 1, true },                         // patrón de energía
        { 244, 0xFFFF, 0, 2, true },                         // modo de trabajo
        { 245, 0xFFFF, 0, TUNE_INV_MAX_W, false },           // W máx. de venta
        { 247, 0x0001, 0, 1, true },                         // vender excedente solar (bit 0)
        { 248, 0x00FF, 0, 0xFF, true },                      // programación: activada + días
        { 250, 0xFFFF, 0, 2359, false }, { 251, 0xFFFF, 0, 2359, false }, { 252, 0xFFFF, 0, 2359, false },
        { 253, 0xFFFF, 0, 2359, false }, { 254, 0xFFFF, 0, 2359, false }, { 255, 0xFFFF, 0, 2359, false },
        { 256, 0xFFFF, 0, TUNE_INV_MAX_W, false }, { 257, 0xFFFF, 0, TUNE_INV_MAX_W, false },
        { 258, 0xFFFF, 0, TUNE_INV_MAX_W, false }, { 259, 0xFFFF, 0, TUNE_INV_MAX_W, false },
        { 260, 0xFFFF, 0, TUNE_INV_MAX_W, false }, { 261, 0xFFFF, 0, TUNE_INV_MAX_W, false },
        { 268, 0xFFFF, 0, 100, false }, { 269, 0xFFFF, 0, 100, false }, { 270, 0xFFFF, 0, 100, false },
        { 271, 0xFFFF, 0, 100, false }, { 272, 0xFFFF, 0, 100, false }, { 273, 0xFFFF, 0, 100, false },
        // Opciones del tramo: solo el bit 0 (cargar desde la red). El bit 2, activo y sin identificar, se conserva.
        { 274, 0x0001, 0, 1, false }, { 275, 0x0001, 0, 1, false }, { 276, 0x0001, 0, 1, false },
        { 277, 0x0001, 0, 1, false }, { 278, 0x0001, 0, 1, false }, { 279, 0x0001, 0, 1, false },
        { 280, 0x0100, 0, 0x0100, true },                    // límite de importación (bit 8); el resto se conserva
        { 293, 0xFFFF, 0, TUNE_INV_MAX_PEAK_W, false },      // ese límite en W
    };
    for (unsigned i = 0; i < sizeof(R) / sizeof(R[0]); i++)
        if (R[i].reg == reg) return &R[i];
    return nullptr;
}

enum InvCfgError : uint8_t {
    INV_CFG_OK = 0,
    INV_CFG_ERR_NOT_VALID,    // el InvConfig no viene de una lectura buena
    INV_CFG_ERR_RANGE,        // un valor fuera de su rango (reg indica cuál)
    INV_CFG_ERR_SOC_ORDER,    // no se cumple apagado < batería baja < reinicio
    INV_CFG_ERR_GRID_A,       // carga desde la red por encima de la carga máxima
    INV_CFG_ERR_SLOT_TIME,    // hora de tramo imposible
    INV_CFG_ERR_SLOT_ORDER,   // las horas no siguen el orden del día (se permite una vuelta por medianoche)
    INV_CFG_ERR_SLOT_SOC,     // SOC de tramo por debajo del de apagado
};

struct InvCfgCheck {
    InvCfgError err;
    uint16_t    reg;          // registro del problema; 0 si no aplica a uno solo
};

// ¿Se puede escribir? Comprueba el InvConfig completo, no solo lo que cambia: un perfil guardado con
// otras reglas se vuelve a validar al aplicarlo.
inline InvCfgCheck inv_config_validate(const InvConfig& c) {
    InvCfgCheck r = { INV_CFG_OK, 0 };
    if (!c.valid) { r.err = INV_CFG_ERR_NOT_VALID; return r; }
    struct { uint16_t reg; uint16_t v; } vals[] = {
        { 210, c.max_charge_a }, { 211, c.max_discharge_a }, { 230, c.grid_charge_a },
        { 217, c.soc_shutdown }, { 218, c.soc_restart }, { 219, c.soc_low }, { 244, c.mode },
        { 243, c.energy_pattern }, { 245, c.max_sell_w }, { 229, c.grid_charge_soc },
        { 293, c.peak_shave_w },
    };
    for (unsigned i = 0; i < sizeof(vals) / sizeof(vals[0]); i++) {
        const InvRegRule* rule = inv_reg_rule(vals[i].reg);
        if (!rule || vals[i].v < rule->min || vals[i].v > rule->max) {
            r.err = INV_CFG_ERR_RANGE; r.reg = vals[i].reg; return r;
        }
    }
    if (!(c.soc_shutdown < c.soc_low && c.soc_low < c.soc_restart)) {
        r.err = INV_CFG_ERR_SOC_ORDER; r.reg = 219; return r;
    }
    if (c.grid_charge_a > c.max_charge_a) { r.err = INV_CFG_ERR_GRID_A; r.reg = 230; return r; }
    if (c.peak_shave && c.peak_shave_w < TUNE_INV_MIN_PEAK_W) { r.err = INV_CFG_ERR_RANGE; r.reg = 293; return r; }
    if (c.days > 0x7F) { r.err = INV_CFG_ERR_RANGE; r.reg = 248; return r; }
    int descents = 0, bad_order = 0;
    for (int i = 0; i < INV_TOU_SLOTS; i++) {
        const InvTouSlot& s = c.slot[i];
        if (s.start_min >= 1440) { r.err = INV_CFG_ERR_SLOT_TIME; r.reg = (uint16_t)(250 + i); return r; }
        if (s.power_w > TUNE_INV_MAX_W) { r.err = INV_CFG_ERR_RANGE; r.reg = (uint16_t)(256 + i); return r; }
        if (s.soc > 100) { r.err = INV_CFG_ERR_RANGE; r.reg = (uint16_t)(268 + i); return r; }
        if (s.soc < c.soc_shutdown) { r.err = INV_CFG_ERR_SLOT_SOC; r.reg = (uint16_t)(268 + i); return r; }
        if (c.slot[(i + 1) % INV_TOU_SLOTS].start_min < s.start_min) {
            // Se señala el primer salto atrás a mitad de la lista (el del último al primero es la medianoche)
            if (i + 1 < INV_TOU_SLOTS && !bad_order) bad_order = i + 1;
            descents++;
        }
    }
    // Los tramos recorren el día en orden: como mucho un salto atrás, el que cruza la medianoche
    if (descents > 1) { r.err = INV_CFG_ERR_SLOT_ORDER; r.reg = (uint16_t)(250 + bad_order); return r; }
    return r;
}

// Cambia en `base` (el bloque 204..293 leído) solo los bits escribibles, con los valores de `c`, y deja
// el resultado en `out`. Lo que DeyeRT no edita (capacidad, tensiones, bits desconocidos) sale igual que
// entró. Una hora que ya equivale a la pedida (2400 frente a 00:00) no se reescribe.
// Devuelve false si `c` no pasa inv_config_validate(): entonces `out` no se toca.
inline bool inv_config_encode(const InvConfig& c, const uint16_t* base, uint16_t* out) {
    if (inv_config_validate(c).err != INV_CFG_OK) return false;
    for (int i = 0; i < INV_CFG_COUNT; i++) out[i] = base[i];
    #define INV_W(n, v) out[(n) - INV_CFG_BASE] = (uint16_t)(v)
    #define INV_B(n)    base[(n) - INV_CFG_BASE]
    INV_W(210, c.max_charge_a);
    INV_W(211, c.max_discharge_a);
    INV_W(217, c.soc_shutdown);
    INV_W(218, c.soc_restart);
    INV_W(219, c.soc_low);
    INV_W(229, c.grid_charge_soc);
    INV_W(230, c.grid_charge_a);
    INV_W(232, (INV_B(232) & ~0x0001u) | (c.grid_charge ? 1u : 0u));
    INV_W(243, c.energy_pattern);
    INV_W(244, c.mode);
    INV_W(245, c.max_sell_w);
    INV_W(247, (INV_B(247) & ~0x0001u) | (c.solar_sell ? 1u : 0u));
    INV_W(280, (INV_B(280) & ~0x0100u) | (c.peak_shave ? 0x0100u : 0u));
    INV_W(293, c.peak_shave_w);
    INV_W(248, (INV_B(248) & ~0x00FFu) | ((unsigned)(c.days & 0x7F) << 1) | (c.tou_enabled ? 1u : 0u));
    for (int i = 0; i < INV_TOU_SLOTS; i++) {
        const InvTouSlot& s = c.slot[i];
        if (inv_hhmm_to_min(INV_B(250 + i)) != (int)s.start_min)
            INV_W(250 + i, (s.start_min / 60) * 100 + s.start_min % 60);
        INV_W(256 + i, s.power_w);
        INV_W(268 + i, s.soc);
        INV_W(274 + i, (INV_B(274 + i) & ~0x0001u) | (s.grid_charge ? 1u : 0u));
    }
    #undef INV_W
    #undef INV_B
    return true;
}

// Bloque de registros contiguos para una escritura FC 16
struct InvWriteBlock { uint16_t start, count; };
constexpr int INV_MAX_WRITE_BLOCKS = 16;

// Registros que cambian de `cur` a `target` → bloques contiguos, como mucho `max`. Primero el contenido
// (corrientes, potencias, SOC, tramos) y después los interruptores (carga desde la red, patrón, modo,
// venta de excedente, programación): si la
// escritura se corta a medias, el inversor sigue con los interruptores de antes.
// Devuelve el número de bloques (0 = nada que escribir) o -1 si cambia un registro fuera de la lista
// blanca, si cambia un bit que no se puede tocar o si un valor queda fuera de su rango. Con -1 no se
// escribe nada.
inline int inv_config_plan(const uint16_t* cur, const uint16_t* target, InvWriteBlock* blocks, int max) {
    for (int i = 0; i < INV_CFG_COUNT; i++) {
        if (cur[i] == target[i]) continue;
        const InvRegRule* rule = inv_reg_rule((uint16_t)(INV_CFG_BASE + i));
        if (!rule) return -1;
        if ((cur[i] & ~rule->mask) != (target[i] & ~rule->mask)) return -1;
        const uint16_t v = target[i] & rule->mask;
        if (v < rule->min || v > rule->max) return -1;
        if (rule->reg >= 250 && rule->reg <= 255 && inv_hhmm_to_min(v) < 0) return -1;
    }
    int n = 0;
    for (int pass = 0; pass < 2; pass++) {
        const bool want_sw = (pass == 1);
        int run = -1;                       // índice donde empieza el bloque abierto
        for (int i = 0; i <= INV_CFG_COUNT; i++) {
            bool take = false;
            if (i < INV_CFG_COUNT && cur[i] != target[i])
                take = (inv_reg_rule((uint16_t)(INV_CFG_BASE + i))->sw == want_sw);
            if (take && run < 0) run = i;
            if (!take && run >= 0) {
                if (n >= max) return -1;
                blocks[n].start = (uint16_t)(INV_CFG_BASE + run);
                blocks[n].count = (uint16_t)(i - run);
                n++;
                run = -1;
            }
        }
    }
    return n;
}

// Relectura: número de registros de la lista blanca que no tienen en `read` el valor de `target`;
// en `first` (si no es nulo) el primero de ellos, o 0.
inline int inv_config_mismatch(const uint16_t* target, const uint16_t* read, uint16_t* first) {
    int bad = 0;
    if (first) *first = 0;
    for (int i = 0; i < INV_CFG_COUNT; i++) {
        const uint16_t reg = (uint16_t)(INV_CFG_BASE + i);
        if (!inv_reg_rule(reg) || target[i] == read[i]) continue;
        if (first && bad == 0) *first = reg;
        bad++;
    }
    return bad;
}

// Campos editables, por grupos de la interfaz. Una escritura lleva solo los que la persona cambió y se
// fusiona con una lectura recién hecha (inv_config_merge): así no se deshace lo que alguien haya cambiado en
// el panel del inversor mientras tanto.
enum : uint32_t {
    INV_F_MODE        = 1u << 0,    // 244
    INV_F_PATTERN     = 1u << 1,    // 243
    INV_F_SELL_W      = 1u << 2,    // 245
    INV_F_SOLAR_SELL  = 1u << 3,    // 247
    INV_F_CHG_A       = 1u << 4,    // 210
    INV_F_DIS_A       = 1u << 5,    // 211
    INV_F_SOC_SHUT    = 1u << 6,    // 217
    INV_F_SOC_LOW     = 1u << 7,    // 219
    INV_F_SOC_RESTART = 1u << 8,    // 218
    INV_F_GRID_CHARGE = 1u << 9,    // 232
    INV_F_GRID_A      = 1u << 10,   // 230
    INV_F_GRID_SOC    = 1u << 11,   // 229
    INV_F_TOU         = 1u << 12,   // 248 y 250-279: interruptor, días y los seis tramos
    INV_F_PEAK        = 1u << 13,   // 280 (bit 8)
    INV_F_PEAK_W      = 1u << 14,   // 293
    INV_F_ALL         = (1u << 15) - 1,
};

// `cur` con los campos `f` tomados de `edit`. El resultado conserva valid y lo no editable (capacidad) de `cur`.
inline InvConfig inv_config_merge(const InvConfig& cur, const InvConfig& edit, uint32_t f) {
    InvConfig o = cur;
    if (f & INV_F_MODE)        o.mode            = edit.mode;
    if (f & INV_F_PATTERN)     o.energy_pattern  = edit.energy_pattern;
    if (f & INV_F_SELL_W)      o.max_sell_w      = edit.max_sell_w;
    if (f & INV_F_SOLAR_SELL)  o.solar_sell      = edit.solar_sell;
    if (f & INV_F_CHG_A)       o.max_charge_a    = edit.max_charge_a;
    if (f & INV_F_DIS_A)       o.max_discharge_a = edit.max_discharge_a;
    if (f & INV_F_SOC_SHUT)    o.soc_shutdown    = edit.soc_shutdown;
    if (f & INV_F_SOC_LOW)     o.soc_low         = edit.soc_low;
    if (f & INV_F_SOC_RESTART) o.soc_restart     = edit.soc_restart;
    if (f & INV_F_GRID_CHARGE) o.grid_charge     = edit.grid_charge;
    if (f & INV_F_GRID_A)      o.grid_charge_a   = edit.grid_charge_a;
    if (f & INV_F_GRID_SOC)    o.grid_charge_soc = edit.grid_charge_soc;
    if (f & INV_F_PEAK)        o.peak_shave      = edit.peak_shave;
    if (f & INV_F_PEAK_W)      o.peak_shave_w    = edit.peak_shave_w;
    if (f & INV_F_TOU) {
        o.tou_enabled = edit.tou_enabled;
        o.days        = edit.days;
        for (int i = 0; i < INV_TOU_SLOTS; i++) o.slot[i] = edit.slot[i];
    }
    return o;
}

// Campos editables en los que difieren `a` y `b`
inline uint32_t inv_config_diff(const InvConfig& a, const InvConfig& b) {
    uint32_t f = 0;
    if (a.mode            != b.mode)            f |= INV_F_MODE;
    if (a.energy_pattern  != b.energy_pattern)  f |= INV_F_PATTERN;
    if (a.max_sell_w      != b.max_sell_w)      f |= INV_F_SELL_W;
    if (a.solar_sell      != b.solar_sell)      f |= INV_F_SOLAR_SELL;
    if (a.max_charge_a    != b.max_charge_a)    f |= INV_F_CHG_A;
    if (a.max_discharge_a != b.max_discharge_a) f |= INV_F_DIS_A;
    if (a.soc_shutdown    != b.soc_shutdown)    f |= INV_F_SOC_SHUT;
    if (a.soc_low         != b.soc_low)         f |= INV_F_SOC_LOW;
    if (a.soc_restart     != b.soc_restart)     f |= INV_F_SOC_RESTART;
    if (a.grid_charge     != b.grid_charge)     f |= INV_F_GRID_CHARGE;
    if (a.grid_charge_a   != b.grid_charge_a)   f |= INV_F_GRID_A;
    if (a.grid_charge_soc != b.grid_charge_soc) f |= INV_F_GRID_SOC;
    if (a.peak_shave      != b.peak_shave)      f |= INV_F_PEAK;
    if (a.peak_shave_w    != b.peak_shave_w)    f |= INV_F_PEAK_W;
    bool tou = a.tou_enabled != b.tou_enabled || a.days != b.days;
    for (int i = 0; i < INV_TOU_SLOTS && !tou; i++) {
        const InvTouSlot &x = a.slot[i], &y = b.slot[i];
        tou = x.start_min != y.start_min || x.power_w != y.power_w || x.soc != y.soc ||
              x.grid_charge != y.grid_charge;
    }
    if (tou) f |= INV_F_TOU;
    return f;
}

// Campo de la interfaz al que corresponde un registro (para señalar el que falla); 0 si ninguno
inline uint32_t inv_reg_field(uint16_t reg) {
    switch (reg) {
        case 244: return INV_F_MODE;        case 243: return INV_F_PATTERN;
        case 245: return INV_F_SELL_W;      case 247: return INV_F_SOLAR_SELL;
        case 210: return INV_F_CHG_A;       case 211: return INV_F_DIS_A;
        case 217: return INV_F_SOC_SHUT;    case 219: return INV_F_SOC_LOW;
        case 218: return INV_F_SOC_RESTART; case 232: return INV_F_GRID_CHARGE;
        case 230: return INV_F_GRID_A;      case 229: return INV_F_GRID_SOC;
        case 280: return INV_F_PEAK;        case 293: return INV_F_PEAK_W;
        default:  return (reg >= 248 && reg <= 279) ? INV_F_TOU : 0;
    }
}

// Días de la programación como letras («L M X J V»), «Todos» o «Ninguno»
inline void inv_days_text(uint8_t days, char* out, size_t n) {
    static const char* const D[7] = { "L", "M", "X", "J", "V", "S", "D" };
    days &= 0x7F;
    if (days == 0x7F) { snprintf(out, n, "Todos"); return; }
    if (days == 0)    { snprintf(out, n, "Ninguno"); return; }
    size_t l = 0;
    out[0] = '\0';
    for (int i = 0; i < 7; i++)
        if ((days >> i) & 1) l += snprintf(out + l, l < n ? n - l : 0, "%s%s", l ? " " : "", D[i]);
}

// Margen para la hora de inicio del tramo `i` (en minutos, paso de 5) sin desordenar el día: entre el
// inicio del anterior y el del siguiente. El primero puede empezar desde las 00:00 y el último llegar a
// las 23:55. Si el horario leído ya cruza la medianoche a mitad de la lista, no hay margen coherente:
// entonces se deja todo el día y la validación decide.
inline void inv_tou_start_bounds(const InvConfig& c, int i, int& lo, int& hi) {
    lo = i > 0 ? c.slot[i - 1].start_min : 0;
    hi = i < INV_TOU_SLOTS - 1 ? c.slot[i + 1].start_min : 1435;
    if (lo > hi) { lo = 0; hi = 1435; }
    lo = (lo + 4) / 5 * 5;
    hi = hi / 5 * 5;
    if (lo > hi) { lo = 0; hi = 1435; }
}

// Cuántos ajustes del horario difieren: interruptor, días y cada tramo cuentan uno
inline int inv_tou_changes(const InvConfig& a, const InvConfig& b) {
    int n = (a.tou_enabled != b.tou_enabled) + (a.days != b.days);
    for (int i = 0; i < INV_TOU_SLOTS; i++) {
        const InvTouSlot &x = a.slot[i], &y = b.slot[i];
        n += x.start_min != y.start_min || x.power_w != y.power_w || x.soc != y.soc || x.grid_charge != y.grid_charge;
    }
    return n;
}

// Tramo al que se refiere un registro del horario (250-279); -1 si ninguno
inline int inv_reg_slot(uint16_t reg) {
    if (reg >= 250 && reg <= 279) {
        const int k = (reg - 250) % 6;
        return (reg >= 262 && reg <= 267) ? -1 : k;   // 262-267: tensiones, no se editan
    }
    return -1;
}

// Resultado de una escritura completa (lectura, escritura FC 16 y relectura) en SolarmanClient
enum InvWriteStatus : uint8_t {
    INV_WR_IDLE = 0,
    INV_WR_PENDING,     // pedida, a la espera de la próxima conexión con el logger
    INV_WR_OK,          // escrita y verificada por relectura
    INV_WR_NOCHANGE,    // el inversor ya tenía esos valores: no se escribió nada
    INV_WR_PARTIAL,     // escrita, pero la relectura no coincide en `bad` registros (tras un reintento)
    INV_WR_REJECTED,    // no pasó la validación (check) o el plan: no se escribió nada
    INV_WR_FAILED,      // sin respuesta, excepción Modbus o lectura imposible
};

struct InvWriteResult {
    InvWriteStatus status;
    InvCfgCheck    check;                    // motivo si REJECTED por validación
    uint8_t        blocks;                   // bloques FC 16 enviados
    uint8_t        bad;                      // registros que no coinciden tras la relectura
    uint16_t       first_bad;                // el primero de ellos
    bool           before_ok;                // `before` contiene la lectura previa a la escritura
    uint16_t       before[INV_CFG_COUNT];    // para «Deshacer»: el bloque tal como estaba
};
