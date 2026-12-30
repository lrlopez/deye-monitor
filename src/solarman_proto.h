#pragma once
#include <stdint.h>
#include <string.h>

// Lógica pura del protocolo SolarmanV5 + Modbus RTU (sin dependencias de
// Arduino/WiFi) para poder probarla en nativo (`pio test -e native`).

static constexpr int SOLARMAN_FRAME_LEN  = 36;   // petición FC03 completa
// 11 (cabecera V5) + 14 (inner header respuesta) + 3 (unit, FC, byte_count)
static constexpr int SOLARMAN_DATA_OFFSET = 28;

inline uint16_t solarman_crc16(const uint8_t* data, uint8_t len) {
    uint16_t crc = 0xFFFF;
    for (uint8_t i = 0; i < len; i++) {
        crc ^= data[i];
        for (uint8_t b = 0; b < 8; b++)
            crc = (crc & 1) ? (crc >> 1) ^ 0xA001 : (crc >> 1);
    }
    return crc;
}

//  [A5] [len_lo len_hi] [10 45] [seq_lo seq_hi] [serial x4 LE]
//  Payload: inner header (0x02 + 14 ceros) + Modbus RTU FC03 (8 B)
//  [checksum = suma buf[1..]] [15]
// `buf` debe tener al menos SOLARMAN_FRAME_LEN bytes. Devuelve la longitud.
inline int solarman_build_frame(uint8_t* buf, uint8_t unitId, uint32_t serial,
                                uint16_t seq, uint16_t startReg, uint16_t count) {
    uint8_t mb[8];
    mb[0] = unitId;
    mb[1] = 0x03;
    mb[2] = (startReg >> 8) & 0xFF;
    mb[3] =  startReg       & 0xFF;
    mb[4] = (count    >> 8) & 0xFF;
    mb[5] =  count          & 0xFF;
    uint16_t crc = solarman_crc16(mb, 6);
    mb[6] = crc & 0xFF;
    mb[7] = (crc >> 8) & 0xFF;

    const uint16_t payloadLen = 15 + sizeof(mb);   // 23
    int i = 0;
    buf[i++] = 0xA5;
    buf[i++] = payloadLen & 0xFF;
    buf[i++] = (payloadLen >> 8) & 0xFF;
    buf[i++] = 0x10;
    buf[i++] = 0x45;
    buf[i++] = seq & 0xFF;
    buf[i++] = (seq >> 8) & 0xFF;
    buf[i++] = serial        & 0xFF;
    buf[i++] = (serial >>  8) & 0xFF;
    buf[i++] = (serial >> 16) & 0xFF;
    buf[i++] = (serial >> 24) & 0xFF;
    buf[i++] = 0x02;
    memset(&buf[i], 0x00, 14);
    i += 14;
    memcpy(&buf[i], mb, sizeof(mb));
    i += sizeof(mb);
    uint8_t cs = 0;
    for (int j = 1; j < i; j++) cs += buf[j];
    buf[i++] = cs;
    buf[i++] = 0x15;
    return i;
}

enum class SolarmanParse : uint8_t { OK = 0, SHORT, BAD_FRAME, BAD_FC, BAD_CRC, EXCEPTION };

// Longitud esperada de la respuesta a una lectura de `count` registros.
inline int solarman_expected_len(uint16_t count) {
    return SOLARMAN_DATA_OFFSET + count * 2 + 4;   // +2 CRC Modbus +1 checksum +1 0x15
}

// Longitud TOTAL de la trama V5 según su propia cabecera (A5 + len LE + ...):
// 11 bytes de cabecera + payload + checksum + 0x15. Devuelve 0 si aún no han
// llegado los 3 primeros bytes o el inicio no es 0xA5.
inline int solarman_frame_total_len(const uint8_t* r, int n) {
    if (n < 3 || r[0] != 0xA5) return 0;
    return (int)(r[1] | (r[2] << 8)) + 13;
}

// Cabecera V5: A5 + longitud (2) + control (2) + secuencia (2) + nº de serie (4, LE)
static constexpr int SOLARMAN_HEADER_LEN = 11;

// Nº de serie del datalogger que firma una trama, o 0 si no es una trama V5 o aún no ha llegado entera
// la cabecera. Vale también para las respuestas de error, que es como se averigua sin conocerlo.
inline uint32_t solarman_frame_serial(const uint8_t* r, int n) {
    if (n < SOLARMAN_HEADER_LEN || r[0] != 0xA5) return 0;
    return (uint32_t)r[7] | ((uint32_t)r[8] << 8) | ((uint32_t)r[9] << 16) | ((uint32_t)r[10] << 24);
}

// true si la respuesta es una excepción Modbus (FC con el bit 7 activo, p.ej.
// 0x83). Sirve para abortar de inmediato en vez de esperar el timeout: la
// trama de excepción es más corta que la esperada.
inline bool solarman_frame_is_exception(const uint8_t* r, int n) {
    return n >= SOLARMAN_DATA_OFFSET - 1 && r[0] == 0xA5 &&
           (r[SOLARMAN_DATA_OFFSET - 2] & 0x80);
}

// Valida la respuesta y extrae los `count` registros (big-endian) a `values`.
inline SolarmanParse solarman_parse_response(const uint8_t* resp, int received,
                                             uint16_t count, uint16_t* values) {
    if (solarman_frame_is_exception(resp, received)) return SolarmanParse::EXCEPTION;
    if (received < solarman_expected_len(count)) return SolarmanParse::SHORT;
    if (resp[0] != 0xA5 || resp[received - 1] != 0x15) return SolarmanParse::BAD_FRAME;
    if (resp[SOLARMAN_DATA_OFFSET - 2] != 0x03) return SolarmanParse::BAD_FC;

    // CRC Modbus: unit_id + FC + byte_count + datos, LSB primero tras los datos
    const int mb_start    = SOLARMAN_DATA_OFFSET - 3;
    const int mb_data_len = 3 + count * 2;
    uint16_t crc_recv = (uint16_t)resp[mb_start + mb_data_len]
                      | ((uint16_t)resp[mb_start + mb_data_len + 1] << 8);
    if (crc_recv != solarman_crc16(&resp[mb_start], (uint8_t)mb_data_len))
        return SolarmanParse::BAD_CRC;

    for (uint16_t r = 0; r < count; r++) {
        int pos = SOLARMAN_DATA_OFFSET + r * 2;
        values[r] = ((uint16_t)resp[pos] << 8) | resp[pos + 1];
    }
    return SolarmanParse::OK;
}

// ── Escritura: FC 16 (write multiple registers) ───────────────────────────
// Deye se escribe con FC 16 incluso para un solo registro (FC 06 está sin verificar en el SG05).
// Petición: cabecera V5 (11) + inner header (15) + Modbus [unit 10 start count bytes datos… CRC]
// (9 + 2·n) + checksum + 0x15. Respuesta: cabecera (11) + inner header (14) + [unit 10 start count CRC]
// (8) + checksum + 0x15 = 35 bytes.
static constexpr int SOLARMAN_WRITE_MAX_REGS  = 32;
static constexpr int SOLARMAN_WRITE_RESP_LEN  = 35;

inline int solarman_write_frame_len(uint16_t count) {
    return 11 + 15 + 9 + count * 2 + 2;
}

// `buf` debe tener al menos solarman_write_frame_len(count) bytes. Devuelve la longitud, o 0 si
// `count` es 0 o pasa de SOLARMAN_WRITE_MAX_REGS.
inline int solarman_build_write_frame(uint8_t* buf, uint8_t unitId, uint32_t serial, uint16_t seq,
                                      uint16_t startReg, uint16_t count, const uint16_t* values) {
    if (count == 0 || count > SOLARMAN_WRITE_MAX_REGS) return 0;
    uint8_t mb[9 + SOLARMAN_WRITE_MAX_REGS * 2];
    int m = 0;
    mb[m++] = unitId;
    mb[m++] = 0x10;
    mb[m++] = (startReg >> 8) & 0xFF;
    mb[m++] =  startReg       & 0xFF;
    mb[m++] = (count    >> 8) & 0xFF;
    mb[m++] =  count          & 0xFF;
    mb[m++] = (uint8_t)(count * 2);
    for (uint16_t r = 0; r < count; r++) {
        mb[m++] = (values[r] >> 8) & 0xFF;
        mb[m++] =  values[r]       & 0xFF;
    }
    const uint16_t crc = solarman_crc16(mb, (uint8_t)m);
    mb[m++] = crc & 0xFF;
    mb[m++] = (crc >> 8) & 0xFF;

    const uint16_t payloadLen = (uint16_t)(15 + m);
    int i = 0;
    buf[i++] = 0xA5;
    buf[i++] = payloadLen & 0xFF;
    buf[i++] = (payloadLen >> 8) & 0xFF;
    buf[i++] = 0x10;
    buf[i++] = 0x45;
    buf[i++] = seq & 0xFF;
    buf[i++] = (seq >> 8) & 0xFF;
    buf[i++] = serial        & 0xFF;
    buf[i++] = (serial >>  8) & 0xFF;
    buf[i++] = (serial >> 16) & 0xFF;
    buf[i++] = (serial >> 24) & 0xFF;
    buf[i++] = 0x02;
    memset(&buf[i], 0x00, 14);
    i += 14;
    memcpy(&buf[i], mb, m);
    i += m;
    uint8_t cs = 0;
    for (int j = 1; j < i; j++) cs += buf[j];
    buf[i++] = cs;
    buf[i++] = 0x15;
    return i;
}

// Valida la respuesta a una escritura FC 16: eco de la dirección y del número de registros con CRC
// correcto. Una excepción Modbus (FC 0x90) devuelve EXCEPTION. Que el logger conteste OK no prueba que el
// inversor haya guardado el valor: hay que releer.
inline SolarmanParse solarman_parse_write_response(const uint8_t* resp, int received,
                                                   uint16_t startReg, uint16_t count) {
    if (solarman_frame_is_exception(resp, received)) return SolarmanParse::EXCEPTION;
    if (received < SOLARMAN_WRITE_RESP_LEN) return SolarmanParse::SHORT;
    if (resp[0] != 0xA5 || resp[received - 1] != 0x15) return SolarmanParse::BAD_FRAME;
    const int mb = SOLARMAN_DATA_OFFSET - 3;        // unit id
    if (resp[mb + 1] != 0x10) return SolarmanParse::BAD_FC;
    const uint16_t crc_recv = (uint16_t)resp[mb + 6] | ((uint16_t)resp[mb + 7] << 8);
    if (crc_recv != solarman_crc16(&resp[mb], 6)) return SolarmanParse::BAD_CRC;
    const uint16_t s = ((uint16_t)resp[mb + 2] << 8) | resp[mb + 3];
    const uint16_t n = ((uint16_t)resp[mb + 4] << 8) | resp[mb + 5];
    if (s != startReg || n != count) return SolarmanParse::BAD_FRAME;
    return SolarmanParse::OK;
}

// ── Descubrimiento del logger (UDP 48899) ─────────────────────────────────
// Los sticks Solarman responden a un broadcast con "IP,MAC,SERIAL" (texto
// ASCII). Solo se usa la IP: el candidato siempre se VERIFICA después con una
// lectura Modbus real usando nuestro nº de serie, así que un formato de
// respuesta inesperado simplemente no produce candidato.
inline bool solarman_is_valid_ipv4(const char* s) {
    int octets = 0, val = 0, digits = 0;
    for (const char* p = s;; p++) {
        char c = *p;
        if (c == '.' || c == '\0') {
            if (digits == 0 || val > 255) return false;
            octets++; val = 0; digits = 0;
            if (c == '\0') break;
        } else if (c >= '0' && c <= '9') {
            val = val * 10 + (c - '0');
            if (++digits > 3) return false;
        } else {
            return false;
        }
    }
    return octets == 4;
}

// Extrae la IP (campo antes de la primera coma) de la respuesta. `out` debe
// tener >= 16 bytes. Devuelve false si no es una IPv4 válida.
inline bool solarman_parse_discovery_reply(const char* reply, int len, char* out, int out_size) {
    int n = 0;
    while (n < len && reply[n] != ',' && reply[n] != '\0' && reply[n] != '\r' && reply[n] != '\n') n++;
    if (n == 0 || n >= out_size || n > 15) return false;
    memcpy(out, reply, n);
    out[n] = '\0';
    return solarman_is_valid_ipv4(out);
}

// Rango de hosts (orden de host, ambos incluidos) que recorre el barrido TCP de respaldo cuando el
// logger no contesta al descubrimiento UDP: la subred del equipo, recortada como mucho a su /24
// (un /16 serían 65.000 conexiones). Devuelve false si no hay hosts que probar (/31, /32 o sin IP).
inline bool solarman_scan_range(uint32_t local, uint32_t mask, uint32_t* first, uint32_t* last) {
    if (local == 0) return false;
    if (mask < 0xFFFFFF00u) mask = 0xFFFFFF00u;
    const uint32_t net = local & mask;
    const uint32_t bcast = net | ~mask;
    if (bcast - net < 3) return false;
    *first = net + 1;
    *last  = bcast - 1;
    return true;
}
