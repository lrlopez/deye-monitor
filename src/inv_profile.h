#pragma once
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include "inv_config.h"

// Perfiles de configuración del inversor (fase 4): una «foto» con nombre de los ajustes de uno o varios
// grupos (modo, batería, horario) que se aplica desde la pantalla Control con la misma revisión que un
// cambio a mano. Se guardan en NVS (Storage, espacio «prof», claves p0..p7) como un blob de tamaño fijo
// con versión y CRC32; este fichero es la parte pura (formato, grupos, resumen), probada en nativo.

constexpr int     INV_PROF_MAX      = 8;
constexpr int     INV_PROF_NAME_LEN = 20;     // bytes, sin el terminador (UTF-8: «ñ» cuenta 2)
constexpr uint8_t INV_PROF_VERSION  = 1;

enum : uint8_t {
    INV_G_MODE = 1u << 0,   // 244, 243, 245, 247
    INV_G_BATT = 1u << 1,   // 210, 211, 217-219, 229, 230, 232
    INV_G_TOU  = 1u << 2,   // 248, 250-279
    INV_G_ALL  = 7,
};

// Campos INV_F_* que tocan los grupos marcados
inline uint32_t inv_group_fields(uint8_t g) {
    uint32_t f = 0;
    if (g & INV_G_MODE) f |= INV_F_MODE | INV_F_PATTERN | INV_F_SELL_W | INV_F_SOLAR_SELL;
    if (g & INV_G_BATT) f |= INV_F_CHG_A | INV_F_DIS_A | INV_F_SOC_SHUT | INV_F_SOC_LOW | INV_F_SOC_RESTART |
                             INV_F_GRID_CHARGE | INV_F_GRID_A | INV_F_GRID_SOC;
    if (g & INV_G_TOU)  f |= INV_F_TOU;
    return f;
}

struct InvProfile {
    char      name[INV_PROF_NAME_LEN + 1];
    uint8_t   groups;     // INV_G_*: lo que el perfil cambia; el resto se queda como esté
    uint32_t  serial;     // serie del datalogger con el que se creó (aviso si se aplica en otro)
    InvConfig cfg;        // solo cuentan los campos de inv_group_fields(groups)
};

// ── Formato del blob (v1, little-endian, 104 bytes) ─────────────────────────────────────────────
//   0 versión · 1 grupos · 2..21 nombre (relleno con ceros) · 22..25 serie
//   26.. 37 valores uint16: modo, patrón, venta W, vender excedente, carga A, descarga A, apagado %,
//        batería baja %, reinicio %, carga red (0/1), A de red, % inicio de red, programación (bit 0) +
//        días (bits 1..7), y por tramo: inicio (min), W, SOC %, carga con red (0/1)
//   100..103 CRC32 de los bytes 0..99
constexpr int INV_PROF_VALS = 13 + 4 * INV_TOU_SLOTS;
constexpr int INV_PROF_BLOB = 26 + 2 * INV_PROF_VALS + 4;

inline uint32_t inv_prof_crc32(const uint8_t* d, int n) {
    uint32_t c = 0xFFFFFFFFu;
    for (int i = 0; i < n; i++) {
        c ^= d[i];
        for (int k = 0; k < 8; k++) c = (c >> 1) ^ (0xEDB88320u & (0u - (c & 1u)));
    }
    return ~c;
}

inline void inv_prof_vals(const InvConfig& c, uint16_t* v) {
    int k = 0;
    v[k++] = c.mode;          v[k++] = c.energy_pattern; v[k++] = c.max_sell_w; v[k++] = c.solar_sell ? 1 : 0;
    v[k++] = c.max_charge_a;  v[k++] = c.max_discharge_a;
    v[k++] = c.soc_shutdown;  v[k++] = c.soc_low;        v[k++] = c.soc_restart;
    v[k++] = c.grid_charge ? 1 : 0; v[k++] = c.grid_charge_a; v[k++] = c.grid_charge_soc;
    v[k++] = (uint16_t)((c.tou_enabled ? 1 : 0) | ((c.days & 0x7F) << 1));
    for (int i = 0; i < INV_TOU_SLOTS; i++) {
        v[k++] = c.slot[i].start_min; v[k++] = c.slot[i].power_w;
        v[k++] = c.slot[i].soc;       v[k++] = c.slot[i].grid_charge ? 1 : 0;
    }
}

// Devuelve los bytes escritos (INV_PROF_BLOB) o 0 si no caben
inline int inv_profile_encode(const InvProfile& p, uint8_t* out, int n) {
    if (n < INV_PROF_BLOB) return 0;
    memset(out, 0, INV_PROF_BLOB);
    out[0] = INV_PROF_VERSION;
    out[1] = p.groups & INV_G_ALL;
    for (int i = 0; i < INV_PROF_NAME_LEN && p.name[i]; i++) out[2 + i] = (uint8_t)p.name[i];
    for (int i = 0; i < 4; i++) out[22 + i] = (uint8_t)(p.serial >> (8 * i));
    uint16_t v[INV_PROF_VALS] = {};
    inv_prof_vals(p.cfg, v);
    for (int i = 0; i < INV_PROF_VALS; i++) { out[26 + 2 * i] = (uint8_t)v[i]; out[27 + 2 * i] = (uint8_t)(v[i] >> 8); }
    const uint32_t crc = inv_prof_crc32(out, INV_PROF_BLOB - 4);
    for (int i = 0; i < 4; i++) out[INV_PROF_BLOB - 4 + i] = (uint8_t)(crc >> (8 * i));
    return INV_PROF_BLOB;
}

// false si el blob no es de esta versión, está dañado (CRC) o trae valores imposibles. Los rangos de
// escritura no se comprueban aquí: inv_config_validate() los vuelve a mirar al aplicar.
inline bool inv_profile_decode(const uint8_t* b, int n, InvProfile& p) {
    p = InvProfile();
    if (n != INV_PROF_BLOB || b[0] != INV_PROF_VERSION) return false;
    uint32_t crc = 0;
    for (int i = 0; i < 4; i++) crc |= (uint32_t)b[INV_PROF_BLOB - 4 + i] << (8 * i);
    if (crc != inv_prof_crc32(b, INV_PROF_BLOB - 4)) return false;
    p.groups = b[1];
    if (p.groups == 0 || (p.groups & ~INV_G_ALL)) return false;
    memcpy(p.name, b + 2, INV_PROF_NAME_LEN);
    p.name[INV_PROF_NAME_LEN] = 0;
    if (!p.name[0]) return false;
    for (int i = 0; i < 4; i++) p.serial |= (uint32_t)b[22 + i] << (8 * i);
    uint16_t v[INV_PROF_VALS] = {};
    for (int i = 0; i < INV_PROF_VALS; i++) v[i] = (uint16_t)(b[26 + 2 * i] | (b[27 + 2 * i] << 8));
    InvConfig& c = p.cfg;
    int k = 0;
    c.mode = (uint8_t)v[k++]; c.energy_pattern = (uint8_t)v[k++]; c.max_sell_w = v[k++]; c.solar_sell = v[k++] != 0;
    c.max_charge_a = v[k++]; c.max_discharge_a = v[k++];
    if (v[k] > 100 || v[k + 1] > 100 || v[k + 2] > 100 || v[k + 5] > 100) return false;
    c.soc_shutdown = (uint8_t)v[k++]; c.soc_low = (uint8_t)v[k++]; c.soc_restart = (uint8_t)v[k++];
    c.grid_charge = v[k++] != 0; c.grid_charge_a = v[k++]; c.grid_charge_soc = (uint8_t)v[k++];
    c.tou_enabled = (v[k] & 1) != 0; c.days = (uint8_t)((v[k] >> 1) & 0x7F); k++;
    for (int i = 0; i < INV_TOU_SLOTS; i++) {
        if (v[k] >= 1440 || v[k + 2] > 100) return false;
        c.slot[i].start_min = v[k++]; c.slot[i].power_w = v[k++];
        c.slot[i].soc = (uint8_t)v[k++]; c.slot[i].grid_charge = v[k++] != 0;
    }
    if (c.mode > 2) return false;
    c.valid = true;
    return true;
}

// Instantánea de los ajustes actuales con nombre y grupos
inline InvProfile inv_profile_from(const InvConfig& cur, const char* name, uint8_t groups, uint32_t serial) {
    InvProfile p = InvProfile();
    snprintf(p.name, sizeof(p.name), "%s", name ? name : "");
    // No dejar un carácter UTF-8 a medias al recortar
    int n = (int)strlen(p.name);
    int s = n;
    while (s > 0 && ((uint8_t)p.name[s - 1] & 0xC0) == 0x80) s--;          // inicio del último carácter
    if (s > 0) {
        const uint8_t lead = (uint8_t)p.name[s - 1];
        const int need = lead >= 0xF0 ? 4 : lead >= 0xE0 ? 3 : lead >= 0xC0 ? 2 : 1;
        if (n - (s - 1) < need) p.name[s - 1] = 0;
    }
    p.groups = groups & INV_G_ALL;
    p.serial = serial;
    p.cfg = cur;
    p.cfg.valid = true;
    return p;
}

// ¿El inversor tiene ya los valores del perfil (en sus grupos)?
inline bool inv_profile_matches(const InvConfig& cur, const InvProfile& p) {
    return cur.valid && (inv_config_diff(cur, p.cfg) & inv_group_fields(p.groups)) == 0;
}

// Resumen de una línea por grupo, para la tarjeta del perfil
inline void inv_profile_summary(const InvProfile& p, char* out, size_t n) {
    static const char* const MODE[3] = { "Selling first", "Zero export to load", "Zero export to CT" };
    const InvConfig& c = p.cfg;
    size_t l = 0;
    out[0] = 0;
    if (p.groups & INV_G_MODE) {
        l += snprintf(out + l, l < n ? n - l : 0, "%s%s", c.mode <= 2 ? MODE[c.mode] : "?",
                      c.solar_sell ? ", vende" : "");
    }
    if (p.groups & INV_G_BATT) {
        l += snprintf(out + l, l < n ? n - l : 0, "%sBatería %u/%u A, %u-%u %%%s", l ? "\n" : "",
                      (unsigned)c.max_charge_a, (unsigned)c.max_discharge_a, (unsigned)c.soc_shutdown,
                      (unsigned)c.soc_restart, c.grid_charge ? ", red" : "");
    }
    if (p.groups & INV_G_TOU) {
        if (!c.tou_enabled) {
            l += snprintf(out + l, l < n ? n - l : 0, "%sHorario desactivado", l ? "\n" : "");
        } else {
            char d[24]; inv_days_text(c.days, d, sizeof(d));
            int grid = 0;
            for (int i = 0; i < INV_TOU_SLOTS; i++) if (c.slot[i].grid_charge && inv_tou_len_min(c, i) > 0) grid++;
            if (grid && c.grid_charge)
                l += snprintf(out + l, l < n ? n - l : 0, "%sHorario %s, %d con red", l ? "\n" : "", d, grid);
            else
                l += snprintf(out + l, l < n ? n - l : 0, "%sHorario %s", l ? "\n" : "", d);
        }
    }
}
