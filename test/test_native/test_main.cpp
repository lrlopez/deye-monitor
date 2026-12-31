#include <unity.h>
#include <string>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "solarman_proto.h"
#include "slot_avg.h"
#include "time_utils.h"
#include "ring_index.h"
#include "alerts_logic.h"
#include "daily_tracker.h"
#include "fw_update_logic.h"
#include "fw_env_marker.h"
#include "fw_range.h"
#include "input_validators.h"
#include "tz_presets.h"
#include "energy_metrics.h"
#include "battery_estimate.h"
#include "period_totals.h"
#include "mqtt_ha.h"
#include "weather_parse.h"
#include "weather_geo_parse.h"
#include "bat_capacity.h"
#include "inv_config.h"
#include "inv_profile.h"
#include "pin_lock.h"
#include "sht4x.h"
#include "data_age.h"
#include "wifi_attempt.h"
#include "telegram_retry.h"
#include <ArduinoJson.h>

// Misma zona horaria que config.h (TIMEZONE)
static const char* TZ_SPAIN = "CET-1CEST,M3.5.0,M10.5.0/3";

void setUp(void) {
    setenv("TZ", TZ_SPAIN, 1);
    tzset();
}
void tearDown(void) {}

static uint32_t local_midnight(int y, int m, int d) {
    struct tm t{};
    t.tm_year = y - 1900; t.tm_mon = m - 1; t.tm_mday = d; t.tm_isdst = -1;
    return (uint32_t)mktime(&t);
}

// ── Solarman: CRC Modbus ──────────────────────────────────────────────────
void test_crc_known_vector() {
    // Ejemplo canónico Modbus: 01 03 00 00 00 0A → CRC 0xCDC5 (C5 CD en el cable)
    const uint8_t req[] = {0x01, 0x03, 0x00, 0x00, 0x00, 0x0A};
    TEST_ASSERT_EQUAL_HEX16(0xCDC5, solarman_crc16(req, sizeof(req)));
}

// ── Solarman: construcción de frame ───────────────────────────────────────
void test_build_frame_layout() {
    uint8_t f[64];
    int n = solarman_build_frame(f, 1, 0x11223344u, 0x0102, 169, 23);
    TEST_ASSERT_EQUAL_INT(SOLARMAN_FRAME_LEN, n);
    TEST_ASSERT_EQUAL_HEX8(0xA5, f[0]);
    TEST_ASSERT_EQUAL_HEX8(23, f[1]);          // longitud payload LE
    TEST_ASSERT_EQUAL_HEX8(0, f[2]);
    TEST_ASSERT_EQUAL_HEX8(0x10, f[3]);
    TEST_ASSERT_EQUAL_HEX8(0x45, f[4]);
    TEST_ASSERT_EQUAL_HEX8(0x02, f[5]);        // seq LE
    TEST_ASSERT_EQUAL_HEX8(0x01, f[6]);
    TEST_ASSERT_EQUAL_HEX8(0x44, f[7]);        // serial LE
    TEST_ASSERT_EQUAL_HEX8(0x33, f[8]);
    TEST_ASSERT_EQUAL_HEX8(0x22, f[9]);
    TEST_ASSERT_EQUAL_HEX8(0x11, f[10]);
    TEST_ASSERT_EQUAL_HEX8(0x02, f[11]);       // inner header
    // Modbus: unit=1 FC=03 reg=169 count=23
    TEST_ASSERT_EQUAL_HEX8(0x01, f[26]);
    TEST_ASSERT_EQUAL_HEX8(0x03, f[27]);
    TEST_ASSERT_EQUAL_HEX8(0x00, f[28]);
    TEST_ASSERT_EQUAL_HEX8(169,  f[29]);
    TEST_ASSERT_EQUAL_HEX8(0x00, f[30]);
    TEST_ASSERT_EQUAL_HEX8(23,   f[31]);
    uint16_t crc = solarman_crc16(&f[26], 6);
    TEST_ASSERT_EQUAL_HEX8(crc & 0xFF, f[32]);
    TEST_ASSERT_EQUAL_HEX8(crc >> 8,   f[33]);
    uint8_t cs = 0;
    for (int i = 1; i < 34; i++) cs += f[i];
    TEST_ASSERT_EQUAL_HEX8(cs, f[34]);
    TEST_ASSERT_EQUAL_HEX8(0x15, f[35]);
}

// Respuesta sintética válida con `count` registros (valores vals[]).
static int make_response(uint8_t* r, uint16_t count, const uint16_t* vals) {
    memset(r, 0, 256);
    r[0] = 0xA5;
    r[SOLARMAN_DATA_OFFSET - 3] = 0x01;                  // unit
    r[SOLARMAN_DATA_OFFSET - 2] = 0x03;                  // FC
    r[SOLARMAN_DATA_OFFSET - 1] = (uint8_t)(count * 2);  // byte count
    for (uint16_t i = 0; i < count; i++) {
        r[SOLARMAN_DATA_OFFSET + i * 2]     = vals[i] >> 8;
        r[SOLARMAN_DATA_OFFSET + i * 2 + 1] = vals[i] & 0xFF;
    }
    int mb_start = SOLARMAN_DATA_OFFSET - 3;
    int mb_len = 3 + count * 2;
    uint16_t crc = solarman_crc16(&r[mb_start], (uint8_t)mb_len);
    r[mb_start + mb_len]     = crc & 0xFF;
    r[mb_start + mb_len + 1] = crc >> 8;
    int total = solarman_expected_len(count);
    r[total - 2] = 0x00;     // checksum V5 (no se valida)
    r[total - 1] = 0x15;
    return total;
}

void test_parse_ok_big_endian() {
    uint8_t r[256]; uint16_t vals[3] = {0x0102, 0xFFFF, 0};
    int n = make_response(r, 3, vals);
    uint16_t out[3] = {};
    TEST_ASSERT_EQUAL(SolarmanParse::OK, solarman_parse_response(r, n, 3, out));
    TEST_ASSERT_EQUAL_HEX16(0x0102, out[0]);
    TEST_ASSERT_EQUAL_HEX16(0xFFFF, out[1]);
    TEST_ASSERT_EQUAL_HEX16(0, out[2]);
}

void test_parse_errors() {
    uint8_t r[256]; uint16_t vals[2] = {1, 2}; uint16_t out[2];
    int n = make_response(r, 2, vals);
    TEST_ASSERT_EQUAL(SolarmanParse::SHORT, solarman_parse_response(r, n - 1, 2, out));

    uint8_t b[256]; memcpy(b, r, 256); b[0] = 0x00;
    TEST_ASSERT_EQUAL(SolarmanParse::BAD_FRAME, solarman_parse_response(b, n, 2, out));
    memcpy(b, r, 256); b[n - 1] = 0x00;
    TEST_ASSERT_EQUAL(SolarmanParse::BAD_FRAME, solarman_parse_response(b, n, 2, out));

    memcpy(b, r, 256); b[SOLARMAN_DATA_OFFSET - 2] = 0x83;   // excepción Modbus
    TEST_ASSERT_EQUAL(SolarmanParse::EXCEPTION, solarman_parse_response(b, n, 2, out));

    memcpy(b, r, 256); b[SOLARMAN_DATA_OFFSET - 2] = 0x04;   // FC distinto de 03 sin bit 7
    TEST_ASSERT_EQUAL(SolarmanParse::BAD_FC, solarman_parse_response(b, n, 2, out));

    memcpy(b, r, 256); b[SOLARMAN_DATA_OFFSET] ^= 0x01;      // dato corrupto
    TEST_ASSERT_EQUAL(SolarmanParse::BAD_CRC, solarman_parse_response(b, n, 2, out));
}

// DEYE-07: longitud total anunciada por la propia trama y detección temprana
// de excepciones (no hay que esperar al timeout con una trama corta)
void test_frame_total_len_from_header() {
    uint8_t r[256]; uint16_t vals[3] = {1, 2, 3};
    int n = make_response(r, 3, vals);
    // El campo de longitud (payload) más 13 bytes de cabecera/cola = longitud total
    r[1] = (uint8_t)((n - 13) & 0xFF); r[2] = (uint8_t)((n - 13) >> 8);
    TEST_ASSERT_EQUAL_INT(n, solarman_frame_total_len(r, n));
    TEST_ASSERT_EQUAL_INT(0, solarman_frame_total_len(r, 2));     // aún no hay cabecera
    r[0] = 0x00;
    TEST_ASSERT_EQUAL_INT(0, solarman_frame_total_len(r, n));     // no empieza por A5
}

void test_exception_detected_on_short_frame() {
    uint8_t r[256] = {};
    r[0] = 0xA5;
    r[SOLARMAN_DATA_OFFSET - 2] = 0x83;
    int short_len = SOLARMAN_DATA_OFFSET + 3;   // trama de excepción: mucho más corta que la esperada
    TEST_ASSERT_TRUE(short_len < solarman_expected_len(23));
    uint16_t out[23];
    TEST_ASSERT_TRUE(solarman_frame_is_exception(r, short_len));
    TEST_ASSERT_EQUAL(SolarmanParse::EXCEPTION, solarman_parse_response(r, short_len, 23, out));
    // Con menos bytes de los necesarios para ver el FC todavía no se puede afirmar
    TEST_ASSERT_FALSE(solarman_frame_is_exception(r, SOLARMAN_DATA_OFFSET - 2));
}

// ── Descubrimiento del logger ─────────────────────────────────────────────
void test_ipv4_validation() {
    TEST_ASSERT_TRUE(solarman_is_valid_ipv4("192.168.1.50"));
    TEST_ASSERT_TRUE(solarman_is_valid_ipv4("0.0.0.0"));
    TEST_ASSERT_FALSE(solarman_is_valid_ipv4("192.168.1"));
    TEST_ASSERT_FALSE(solarman_is_valid_ipv4("192.168.1.256"));
    TEST_ASSERT_FALSE(solarman_is_valid_ipv4("192.168.1.1.1"));
    TEST_ASSERT_FALSE(solarman_is_valid_ipv4("192.168..1"));
    TEST_ASSERT_FALSE(solarman_is_valid_ipv4("a.b.c.d"));
    TEST_ASSERT_FALSE(solarman_is_valid_ipv4(""));
}

void test_discovery_reply_parse() {
    char ip[16];
    const char* ok = "192.168.1.77,AABBCCDDEEFF,2712345678";
    TEST_ASSERT_TRUE(solarman_parse_discovery_reply(ok, (int)strlen(ok), ip, sizeof(ip)));
    TEST_ASSERT_EQUAL_STRING("192.168.1.77", ip);

    const char* nl = "10.0.0.5\r\n";
    TEST_ASSERT_TRUE(solarman_parse_discovery_reply(nl, (int)strlen(nl), ip, sizeof(ip)));
    TEST_ASSERT_EQUAL_STRING("10.0.0.5", ip);

    const char* junk = "OK";
    TEST_ASSERT_FALSE(solarman_parse_discovery_reply(junk, 2, ip, sizeof(ip)));
    const char* big = "999.1.1.1,xx";
    TEST_ASSERT_FALSE(solarman_parse_discovery_reply(big, (int)strlen(big), ip, sizeof(ip)));
    const char* longip = "1234567890123456789,xx";
    TEST_ASSERT_FALSE(solarman_parse_discovery_reply(longip, (int)strlen(longip), ip, sizeof(ip)));
    TEST_ASSERT_FALSE(solarman_parse_discovery_reply(",x", 2, ip, sizeof(ip)));
}

// Barrido TCP de respaldo del descubrimiento: rango de hosts de la subred local
// Nº de serie en la cabecera de una trama (asistente: averiguarlo sin conocerlo)
void test_frame_serial() {
    uint8_t f[SOLARMAN_FRAME_LEN];
    const int n = solarman_build_frame(f, 1, 2712345678u, 1, 184, 1);
    TEST_ASSERT_EQUAL_UINT32(2712345678u, solarman_frame_serial(f, n));
    TEST_ASSERT_EQUAL_UINT32(2712345678u, solarman_frame_serial(f, SOLARMAN_HEADER_LEN));   // basta la cabecera
    TEST_ASSERT_EQUAL_UINT32(0, solarman_frame_serial(f, SOLARMAN_HEADER_LEN - 1));
    TEST_ASSERT_EQUAL_UINT32(0, solarman_frame_serial(f, 0));
    f[0] = 'H';                                                                              // otro protocolo
    TEST_ASSERT_EQUAL_UINT32(0, solarman_frame_serial(f, n));
}

// Conexión WiFi del asistente
void test_wifi_attempt_wrong_password() {
    WifiAttempt a;
    a.start(1000);
    TEST_ASSERT_EQUAL(WA_WAIT, a.tick(1200));
    a.on_disconnect(15);                                   // un fallo suelto: reintentar, sin prisa
    TEST_ASSERT_EQUAL(WA_WAIT, a.tick(1400));
    TEST_ASSERT_EQUAL(WA_BEGIN, a.tick(1000 + WIFI_ATTEMPT_RETRY_MS));
    TEST_ASSERT_EQUAL(WA_WAIT, a.tick(2600));              // un solo reintento por aviso
    a.on_disconnect(202);
    TEST_ASSERT_EQUAL(WA_FAIL, a.tick(3000));
    TEST_ASSERT_EQUAL(WF_PASSWORD, a.fail);
}

void test_wifi_attempt_ignores_own_disconnect() {
    WifiAttempt a;
    a.start(1000);
    a.on_disconnect(8);                 // la de la red anterior, que llega ya empezado el intento
    TEST_ASSERT_EQUAL(WA_WAIT, a.tick(1000 + WIFI_ATTEMPT_RETRY_MS));
    TEST_ASSERT_EQUAL(WA_WAIT, a.tick(1000 + 5 * WIFI_ATTEMPT_RETRY_MS));
    a.on_disconnect(2);                 // un fallo de verdad sí se reintenta
    TEST_ASSERT_EQUAL(WA_BEGIN, a.tick(1000 + 6 * WIFI_ATTEMPT_RETRY_MS));
}

// Envíos de Telegram
static HttpReplyWatch tg_reply(const char* text) {
    HttpReplyWatch w;
    w.on_write();
    for (const char* p = text; *p; ++p) w.on_read(*p);
    return w;
}
void test_tg_send_outcome() {
    TEST_ASSERT_EQUAL(SEND_FAILED,  HttpReplyWatch().outcome(false));            // no llegó a conectar
    TEST_ASSERT_EQUAL(SEND_UNKNOWN, tg_reply("").outcome(false));
    TEST_ASSERT_EQUAL(SEND_UNKNOWN, tg_reply("HTTP/1.1 2").outcome(false));
    TEST_ASSERT_EQUAL(SEND_OK,      tg_reply("HTTP/1.1 200 OK\r\n").outcome(false));   // cuerpo cortado
    TEST_ASSERT_EQUAL(SEND_FAILED,  tg_reply("HTTP/1.1 400 Bad Request").outcome(false));
    TEST_ASSERT_EQUAL(SEND_UNKNOWN, tg_reply("resto de otra respuesta 200").outcome(false));
    TEST_ASSERT_EQUAL(SEND_OK,      tg_reply("").outcome(true));
    HttpReplyWatch w = tg_reply("HTTP/1.1 500 Error");                             // segundo envío
    w.on_write();
    for (const char* p = "HTTP/1.1 200 OK"; *p; ++p) w.on_read(*p);
    TEST_ASSERT_EQUAL(SEND_OK, w.outcome(false));
}
void test_tg_retry_limits() {
    SendRetry r;
    TEST_ASSERT_TRUE(r.due(0));
    TEST_ASSERT_FALSE(r.fail(SEND_UNKNOWN, 1000));
    TEST_ASSERT_FALSE(r.due(5999));
    TEST_ASSERT_TRUE(r.due(6000));
    TEST_ASSERT_FALSE(r.fail(SEND_UNKNOWN, 6000));
    TEST_ASSERT_TRUE(r.fail(SEND_UNKNOWN, 16000));               // dos repeticiones como mucho
    r = SendRetry();
    for (int i = 1; i < 13; i++) TEST_ASSERT_FALSE(r.fail(SEND_FAILED, 0));
    TEST_ASSERT_EQUAL_UINT32(300000, r.waitMs());
    TEST_ASSERT_TRUE(r.fail(SEND_FAILED, 0));
}

void test_wifi_attempt_not_found_and_timeout() {
    WifiAttempt a;
    a.start(0);
    a.on_disconnect(201);
    a.on_disconnect(201);
    TEST_ASSERT_EQUAL(WA_FAIL, a.tick(100));
    TEST_ASSERT_EQUAL(WF_NOT_FOUND, a.fail);

    const uint32_t t0 = 0xFFFFF000u;                       // millis() da la vuelta a mitad del intento
    a.start(t0);
    TEST_ASSERT_EQUAL(WF_NONE, a.fail);
    a.on_disconnect(8);                                    // corte de la red anterior: no cuenta como fallo
    a.on_disconnect(8);
    TEST_ASSERT_EQUAL(WA_WAIT, a.tick(t0 + 2000));         // ni corta la conexión nueva
    TEST_ASSERT_EQUAL(WA_BEGIN, a.tick(t0 + WIFI_ATTEMPT_OWN_MS));
    TEST_ASSERT_EQUAL(WA_WAIT, a.tick(t0 + WIFI_ATTEMPT_MAX_MS - 1));
    TEST_ASSERT_EQUAL(WA_FAIL, a.tick(t0 + WIFI_ATTEMPT_MAX_MS));
    TEST_ASSERT_EQUAL(WF_TIMEOUT, a.fail);

    a.start(0);
    a.on_disconnect(204);                                  // un único aviso de clave: es lo más probable
    TEST_ASSERT_EQUAL(WA_FAIL, a.tick(WIFI_ATTEMPT_MAX_MS));
    TEST_ASSERT_EQUAL(WF_PASSWORD, a.fail);
}

void test_scan_range() {
    uint32_t a = 0, b = 0;
    // 192.168.1.102 / 24 -> .1 a .254
    TEST_ASSERT_TRUE(solarman_scan_range(0xC0A80166u, 0xFFFFFF00u, &a, &b));
    TEST_ASSERT_EQUAL_UINT32(0xC0A80101u, a);
    TEST_ASSERT_EQUAL_UINT32(0xC0A801FEu, b);
    // /16 se recorta al /24 del equipo (no 65.000 conexiones)
    TEST_ASSERT_TRUE(solarman_scan_range(0xC0A80566u, 0xFFFF0000u, &a, &b));
    TEST_ASSERT_EQUAL_UINT32(0xC0A80501u, a);
    TEST_ASSERT_EQUAL_UINT32(0xC0A805FEu, b);
    // /25 se respeta: 10.0.0.130 / 255.255.255.128 -> .129 a .254
    TEST_ASSERT_TRUE(solarman_scan_range(0x0A000082u, 0xFFFFFF80u, &a, &b));
    TEST_ASSERT_EQUAL_UINT32(0x0A000081u, a);
    TEST_ASSERT_EQUAL_UINT32(0x0A0000FEu, b);
    // sin IP, /32 y /31: nada que probar
    TEST_ASSERT_FALSE(solarman_scan_range(0, 0xFFFFFF00u, &a, &b));
    TEST_ASSERT_FALSE(solarman_scan_range(0xC0A80166u, 0xFFFFFFFFu, &a, &b));
    TEST_ASSERT_FALSE(solarman_scan_range(0xC0A80166u, 0xFFFFFFFEu, &a, &b));
}

// Regresión: el bloque diario (39 registros) debe caber en el búfer de 256 B
void test_daily_block_fits_buffer() {
    TEST_ASSERT_TRUE(solarman_expected_len(39) <= 256);
}

// ── SlotAverager ──────────────────────────────────────────────────────────
void test_slot_average_basic_and_rounding() {
    SlotAverager s;
    TEST_ASSERT_TRUE(s.empty());
    s.add(100, 10, -500, 300);
    s.add(201, 11, -501, 301);
    TEST_ASSERT_FALSE(s.empty());
    TEST_ASSERT_EQUAL_INT16(151, s.pv());      // 150.5 → 151
    TEST_ASSERT_EQUAL_INT16(11, s.grid());     // 10.5 → 11
    TEST_ASSERT_EQUAL_INT16(-501, s.batt());   // -500.5 → -501 (simétrico)
    TEST_ASSERT_EQUAL_INT16(301, s.load());    // 300.5 → 301
}

void test_slot_average_spike_is_smoothed() {
    // Un pico de 1 muestra de 12 no debe dominar el registro (bug previo: muestra puntual)
    SlotAverager s;
    for (int i = 0; i < 11; i++) s.add(1000, 0, 0, 500);
    s.add(4000, 0, 0, 500);
    TEST_ASSERT_EQUAL_INT16(1250, s.pv());
}

void test_slot_average_clamp_and_reset() {
    SlotAverager s;
    s.add(100000, -100000, 0, 0);
    TEST_ASSERT_EQUAL_INT16(32767, s.pv());
    TEST_ASSERT_EQUAL_INT16(-32767, s.grid());
    s.reset();
    TEST_ASSERT_TRUE(s.empty());
}

// ── time_utils (DST) ──────────────────────────────────────────────────────
void test_next_midnight_normal_day() {
    uint32_t m = local_midnight(2026, 6, 15);
    TEST_ASSERT_EQUAL_UINT32(86400, next_local_midnight(m) - m);
}

void test_next_midnight_spring_forward_is_23h() {
    uint32_t m = local_midnight(2026, 3, 29);   // último domingo de marzo
    TEST_ASSERT_EQUAL_UINT32(82800, next_local_midnight(m) - m);
}

void test_next_midnight_fall_back_is_25h() {
    uint32_t m = local_midnight(2026, 10, 25);  // último domingo de octubre
    TEST_ASSERT_EQUAL_UINT32(90000, next_local_midnight(m) - m);
}

void test_plus_days_crosses_dst() {
    uint32_t m = local_midnight(2026, 3, 25);
    TEST_ASSERT_EQUAL_UINT32(local_midnight(2026, 4, 2),
                             local_midnight_plus_days(m, 8));
    TEST_ASSERT_EQUAL_UINT32(local_midnight(2026, 3, 1),
                             local_midnight_plus_days(local_midnight(2026, 4, 1), -31));
    // Aritmética ingenua de 86400 s daría 1 h de error
    TEST_ASSERT_NOT_EQUAL(m + 8u * 86400u, local_midnight_plus_days(m, 8));
}

void test_days_between_and_offset_across_dst() {
    uint32_t a = local_midnight(2026, 3, 20);
    uint32_t b = local_midnight(2026, 4, 5);    // cruza primavera
    TEST_ASSERT_EQUAL_UINT32(16, local_days_between(a, b));
    TEST_ASSERT_EQUAL_INT(-16, local_day_offset(a, b));
    TEST_ASSERT_EQUAL_INT(16, local_day_offset(b, a));

    uint32_t c = local_midnight(2026, 10, 1);
    uint32_t d = local_midnight(2026, 11, 1);   // cruza otoño
    TEST_ASSERT_EQUAL_UINT32(31, local_days_between(c, d));
    TEST_ASSERT_EQUAL_INT(-31, local_day_offset(c, d));
    TEST_ASSERT_EQUAL_INT(0, local_day_offset(c, c));
}

void test_local_midnight_of_and_hour_start() {
    const uint32_t m = local_midnight(2026, 10, 25);   // día de 25 h
    TEST_ASSERT_EQUAL_UINT32(m, local_midnight_of(m));
    TEST_ASSERT_EQUAL_UINT32(m, local_midnight_of(m + 24 * 3600 + 1800));   // las 23:30
    TEST_ASSERT_EQUAL_UINT32(m + 5 * 3600, local_hour_start(m + 5 * 3600 + 59 * 60 + 59));
    // Las 02:xx ocurren dos veces: son dos horas distintas y consecutivas
    TEST_ASSERT_EQUAL_UINT32(m + 2 * 3600, local_hour_start(m + 2 * 3600 + 1200));
    TEST_ASSERT_EQUAL_UINT32(m + 3 * 3600, local_hour_start(m + 3 * 3600 + 1200));
}

// ── Antigüedad de la última lectura ───────────────────────────────────────
void test_data_age() {
    DataAge a = data_age(5000, 0);
    TEST_ASSERT_FALSE(a.have);
    TEST_ASSERT_TRUE(a.stale);
    a = data_age(10000 + TUNE_STALE_LOST_MS - 1, 10000);
    TEST_ASSERT_TRUE(a.have);
    TEST_ASSERT_FALSE(a.stale);
    a = data_age(10000 + TUNE_STALE_LOST_MS, 10000);
    TEST_ASSERT_TRUE(a.stale);
    TEST_ASSERT_EQUAL_UINT32(TUNE_STALE_LOST_MS / 1000, a.sec);
    a = data_age(4000, 0xFFFFFFFFu - 999);   // millis() ha dado la vuelta
    TEST_ASSERT_EQUAL_UINT32(5, a.sec);
    char b[24];
    format_age(b, sizeof b, 45);   TEST_ASSERT_EQUAL_STRING("45 s", b);
    format_age(b, sizeof b, 720);  TEST_ASSERT_EQUAL_STRING("12 min", b);
    format_age(b, sizeof b, 7500); TEST_ASSERT_EQUAL_STRING("2 h 05 min", b);
}

// ── RingState ─────────────────────────────────────────────────────────────
// Meta atrasada respecto a los registros del fichero (corte de corriente)
void test_ring_recover_tail() {
    uint32_t f[6] = {100, 200, 300, 400, 0, 0};
    auto at = [&f](uint32_t p) { return f[p]; };
    RingState r(6);
    r.commitPush(); r.commitPush();                       // la meta solo conoce 100 y 200
    TEST_ASSERT_EQUAL_UINT32(2, ring_recover_tail(r, 6, at));
    TEST_ASSERT_EQUAL_UINT32(4, r.count);
    TEST_ASSERT_EQUAL_UINT32(0, ring_recover_tail(r, 6, at));   // ya al día

    // Lleno: 700 y 800 pisaron a 100 y 200 después del último guardado; el siguiente (300) es el más antiguo
    uint32_t g[6] = {700, 800, 300, 400, 500, 600};
    auto at2 = [&g](uint32_t p) { return g[p]; };
    RingState q(6);
    for (int i = 0; i < 6; i++) q.commitPush();
    TEST_ASSERT_EQUAL_UINT32(2, ring_recover_tail(q, 6, at2));
    TEST_ASSERT_EQUAL_UINT32(2, q.head);
    TEST_ASSERT_EQUAL_UINT32(800, g[q.phys(q.count - 1)]);

    // Meta perdida: se reconstruye desde cero. Último conocido ilegible: no se toca nada
    RingState z(6);
    TEST_ASSERT_EQUAL_UINT32(4, ring_recover_tail(z, 6, at));
    uint32_t bad[6] = {100, 0, 300, 0, 0, 0};
    RingState w(6);
    w.commitPush(); w.commitPush();
    TEST_ASSERT_EQUAL_UINT32(0, ring_recover_tail(w, 6, [&bad](uint32_t p) { return bad[p]; }));
    TEST_ASSERT_EQUAL_UINT32(2, w.count);
}

void test_ring_fills_then_wraps() {
    RingState r(4);
    for (uint32_t i = 0; i < 4; i++) {
        TEST_ASSERT_EQUAL_UINT32(i, r.nextWritePhys());
        r.commitPush();
    }
    TEST_ASSERT_EQUAL_UINT32(4, r.count);
    TEST_ASSERT_EQUAL_UINT32(0, r.head);
    // Lleno: el siguiente sobrescribe el más antiguo (phys 0) y avanza head
    TEST_ASSERT_EQUAL_UINT32(0, r.nextWritePhys());
    r.commitPush();
    TEST_ASSERT_EQUAL_UINT32(4, r.count);
    TEST_ASSERT_EQUAL_UINT32(1, r.head);
    TEST_ASSERT_EQUAL_UINT32(1, r.nextWritePhys());   // ahora el más antiguo es phys 1
    TEST_ASSERT_EQUAL_UINT32(1, r.phys(0));
    TEST_ASSERT_EQUAL_UINT32(0, r.phys(3));           // el más nuevo está en phys 0
}

void test_ring_logical_phys_roundtrip() {
    RingState r(7);
    for (int i = 0; i < 20; i++) r.commitPush();      // varias vueltas
    for (uint32_t l = 0; l < r.count; l++)
        TEST_ASSERT_EQUAL_UINT32(l, r.logicalOf(r.phys(l)));
}

// Simula el anillo con un array y comprueba que el orden lógico es siempre
// de más antiguo a más reciente, con y sin desbordamiento.
void test_ring_logical_order_matches_insertion() {
    const uint32_t CAP = 5;
    RingState r(CAP);
    uint32_t file[CAP] = {};
    for (uint32_t v = 1; v <= 13; v++) {
        file[r.nextWritePhys()] = v;
        r.commitPush();
        for (uint32_t l = 0; l < r.count; l++)
            TEST_ASSERT_EQUAL_UINT32(v - r.count + 1 + l, file[r.phys(l)]);
    }
}

// ── Índice de días ────────────────────────────────────────────────────────
void test_dayidx_append_find() {
    DayIdxEntry a[4]; uint32_t n = 0;
    TEST_ASSERT_EQUAL_INT(-1, dayidx_find(a, n, 100));
    TEST_ASSERT_TRUE(dayidx_append(a, n, 4, 100, 0));
    TEST_ASSERT_TRUE(dayidx_append(a, n, 4, 200, 288));
    TEST_ASSERT_TRUE(dayidx_append(a, n, 4, 300, 576));
    TEST_ASSERT_EQUAL_INT(0, dayidx_find(a, n, 100));
    TEST_ASSERT_EQUAL_INT(2, dayidx_find(a, n, 300));
    TEST_ASSERT_EQUAL_INT(-1, dayidx_find(a, n, 250));
    TEST_ASSERT_EQUAL_INT(-1, dayidx_find(a, n, 50));
    TEST_ASSERT_EQUAL_INT(-1, dayidx_find(a, n, 999));
    TEST_ASSERT_EQUAL_UINT32(288, a[1].phys_start);
}

void test_dayidx_rejects_duplicates_and_clock_going_back() {
    DayIdxEntry a[4]; uint32_t n = 0;
    dayidx_append(a, n, 4, 200, 0);
    TEST_ASSERT_FALSE(dayidx_append(a, n, 4, 200, 5));   // duplicado
    TEST_ASSERT_FALSE(dayidx_append(a, n, 4, 100, 5));   // retrocede
    TEST_ASSERT_EQUAL_UINT32(1, n);
    TEST_ASSERT_EQUAL_UINT32(0, a[0].phys_start);
}

void test_dayidx_evicts_oldest_when_full() {
    DayIdxEntry a[3]; uint32_t n = 0;
    for (uint32_t d = 1; d <= 5; d++) dayidx_append(a, n, 3, d * 100, d);
    TEST_ASSERT_EQUAL_UINT32(3, n);
    TEST_ASSERT_EQUAL_INT(-1, dayidx_find(a, n, 100));
    TEST_ASSERT_EQUAL_INT(-1, dayidx_find(a, n, 200));
    TEST_ASSERT_EQUAL_INT(0, dayidx_find(a, n, 300));
    TEST_ASSERT_EQUAL_INT(2, dayidx_find(a, n, 500));
}

// Integración: anillo + índice, como hace DataStore::push/readDay
void test_ring_with_dayidx_survives_wrap() {
    const uint32_t PER_DAY = 4, CAP = 10;
    RingState r(CAP);
    DayIdxEntry idx[8]; uint32_t n = 0;
    uint32_t ts[CAP] = {};
    uint32_t t = 0;
    for (uint32_t day = 1; day <= 5; day++)
        for (uint32_t k = 0; k < PER_DAY; k++, t++) {
            uint32_t phys = r.nextWritePhys();
            if (k == 0) dayidx_append(idx, n, 8, day * 1000, phys);
            ts[phys] = day * 1000 + k;
            r.commitPush();
        }
    // 20 registros en un anillo de 10: quedan los días 4 y 5 completos
    int i5 = dayidx_find(idx, n, 5000);
    TEST_ASSERT_TRUE(i5 >= 0);
    uint32_t li = r.logicalOf(idx[i5].phys_start);
    TEST_ASSERT_EQUAL_UINT32(5000, ts[r.phys(li)]);
    TEST_ASSERT_EQUAL_UINT32(5003, ts[r.phys(li + 3)]);
    int i4 = dayidx_find(idx, n, 4000);
    TEST_ASSERT_EQUAL_UINT32(4000, ts[r.phys(r.logicalOf(idx[i4].phys_start))]);
    // El día 3 empezaba en phys 8 (ya sobrescrito parcialmente): su entrada
    // sigue existiendo pero el lector debe parar al salir del rango del día
    TEST_ASSERT_TRUE(dayidx_find(idx, n, 3000) >= 0);
}

// ── Alertas: solar ────────────────────────────────────────────────────────
void test_solar_start_needs_3_consecutive() {
    SolarMonitor m;
    TEST_ASSERT_EQUAL(SolarMonitor::Event::NONE, m.update(100));
    TEST_ASSERT_EQUAL(SolarMonitor::Event::NONE, m.update(100));
    TEST_ASSERT_EQUAL(SolarMonitor::Event::START, m.update(100));
    TEST_ASSERT_TRUE(m.active);
    TEST_ASSERT_EQUAL(SolarMonitor::Event::NONE, m.update(100));   // no repite
}

void test_solar_dip_resets_debounce() {
    SolarMonitor m;
    m.update(100); m.update(100);
    m.update(10);                                   // baja → reinicia
    // Por debajo del umbral de inicio cae en la rama "else" y el contador vuelve a 0
    TEST_ASSERT_EQUAL_UINT8(0, m.debounce);
    TEST_ASSERT_EQUAL(SolarMonitor::Event::NONE, m.update(100));
    TEST_ASSERT_EQUAL(SolarMonitor::Event::NONE, m.update(100));
    TEST_ASSERT_EQUAL(SolarMonitor::Event::START, m.update(100));
}

void test_solar_stop_and_hysteresis() {
    SolarMonitor m; m.active = true;
    // Entre 20 y 50 W no cambia nada (histéresis)
    for (int i = 0; i < 10; i++)
        TEST_ASSERT_EQUAL(SolarMonitor::Event::NONE, m.update(35));
    m.update(5); m.update(5);
    TEST_ASSERT_EQUAL(SolarMonitor::Event::STOP, m.update(5));
    TEST_ASSERT_FALSE(m.active);
    m.active = true; m.resetForNewDay();
    TEST_ASSERT_FALSE(m.active);
}

// ── Alertas: batería ──────────────────────────────────────────────────────
void test_battery_warn_then_recover_with_hysteresis() {
    BatteryMonitor b;   // warn=25, crit=20
    TEST_ASSERT_EQUAL(BatteryMonitor::Event::NONE, b.update(50, 25, 20));
    TEST_ASSERT_EQUAL(BatteryMonitor::Event::WARN_LOW, b.update(24, 25, 20));
    TEST_ASSERT_EQUAL(BatteryMonitor::Event::NONE, b.update(24, 25, 20));   // sin repetir
    TEST_ASSERT_EQUAL(BatteryMonitor::Event::NONE, b.update(29, 25, 20));   // <30: aún no
    TEST_ASSERT_EQUAL(BatteryMonitor::Event::RECOVERED, b.update(30, 25, 20));
    TEST_ASSERT_TRUE(b.state == BatteryMonitor::State::NORMAL);
}

void test_battery_critical_path() {
    BatteryMonitor b;
    TEST_ASSERT_EQUAL(BatteryMonitor::Event::CRITICAL, b.update(10, 25, 20));  // directo
    TEST_ASSERT_EQUAL(BatteryMonitor::Event::NONE, b.update(10, 25, 20));
    // Sube a >= crit+5: pasa a WARN en silencio
    TEST_ASSERT_EQUAL(BatteryMonitor::Event::NONE, b.update(26, 25, 20));
    TEST_ASSERT_TRUE(b.state == BatteryMonitor::State::WARN);
    TEST_ASSERT_EQUAL(BatteryMonitor::Event::RECOVERED, b.update(31, 25, 20));
}

void test_battery_warn_to_critical_and_disabled_levels() {
    BatteryMonitor b;
    b.update(24, 25, 20);                                                   // WARN
    TEST_ASSERT_EQUAL(BatteryMonitor::Event::CRITICAL, b.update(19, 25, 20));
    BatteryMonitor off;                                                     // todo a 0 = desactivado
    TEST_ASSERT_EQUAL(BatteryMonitor::Event::NONE, off.update(1, 0, 0));
    BatteryMonitor only_warn;
    TEST_ASSERT_EQUAL(BatteryMonitor::Event::WARN_LOW, only_warn.update(10, 25, 0));
}

void test_battery_recovery_threshold_clamps_at_100() {
    BatteryMonitor b;
    b.update(90, 98, 0);                         // WARN con warn=98 → rec=100
    TEST_ASSERT_EQUAL(BatteryMonitor::Event::RECOVERED, b.update(100, 98, 0));
}

// ── Alertas: red ──────────────────────────────────────────────────────────
void test_grid_no_outage_before_first_activity() {
    GridMonitor g;
    for (int i = 0; i < 50; i++)
        TEST_ASSERT_EQUAL(GridMonitor::Event::NONE, g.update(0));   // arranque sin red vista
}

void test_grid_outage_after_12_zero_readings_and_restore() {
    GridMonitor g;
    g.update(300);
    for (int i = 0; i < 11; i++)
        TEST_ASSERT_EQUAL(GridMonitor::Event::NONE, g.update(0));
    TEST_ASSERT_EQUAL(GridMonitor::Event::OUTAGE, g.update(0));
    TEST_ASSERT_EQUAL(GridMonitor::Event::NONE, g.update(0));       // no repite
    TEST_ASSERT_EQUAL(GridMonitor::Event::RESTORED, g.update(-150)); // exportando también es "red activa"
    TEST_ASSERT_FALSE(g.outage);
}

void test_grid_blip_resets_debounce() {
    GridMonitor g;
    g.update(300);
    for (int i = 0; i < 11; i++) g.update(0);
    g.update(10);                                                   // vuelve un instante
    for (int i = 0; i < 11; i++)
        TEST_ASSERT_EQUAL(GridMonitor::Event::NONE, g.update(0));
    TEST_ASSERT_EQUAL(GridMonitor::Event::OUTAGE, g.update(0));
}

// ── Alertas: datalogger ───────────────────────────────────────────────────
void test_logger_fail_notifies_once_until_success() {
    LoggerFailMonitor l;
    for (int i = 0; i < 4; i++) TEST_ASSERT_FALSE(l.onFailure());
    TEST_ASSERT_TRUE(l.onFailure());                // 5º fallo
    l.markNotified();
    for (int i = 0; i < 10; i++) TEST_ASSERT_FALSE(l.onFailure());
    l.onSuccess();
    for (int i = 0; i < 4; i++) TEST_ASSERT_FALSE(l.onFailure());
    TEST_ASSERT_TRUE(l.onFailure());                // se rearma tras una lectura OK
}

void test_logger_fail_not_marked_retries_at_wraparound_only() {
    // Si el llamador no marca (Telegram sin configurar), no hay aviso doble
    // en el mismo ciclo de fallos: el umbral solo se cruza una vez.
    LoggerFailMonitor l;
    for (int i = 0; i < 4; i++) l.onFailure();
    TEST_ASSERT_TRUE(l.onFailure());
    TEST_ASSERT_FALSE(l.onFailure());
}

// ── Actualización desde GitHub (fw_update_logic.h) ────────────────────────
// Respuesta real de /releases/latest recortada (campos irrelevantes incluidos a
// propósito para comprobar que el filtro los ignora). Los hashes y tamaños son
// los publicados en la v3.6.0.
static const char* RELEASE_JSON = R"JSON({
 "url":"https://api.github.com/repos/lrlopez/deye-monitor/releases/416054294",
 "html_url":"https://github.com/lrlopez/deye-monitor/releases/tag/v3.6.0",
 "id":416054294,
 "author":{"login":"github-actions[bot]","id":41898282,"type":"Bot"},
 "tag_name":"v3.6.0","name":"Deye Monitor v3.6.0","draft":false,"prerelease":false,
 "assets":[
  {"id":1,"name":"deye_monitor_guition_jc1060p470_v3.6.0.bin","size":2372080,
   "digest":"sha256:8c27c65b8ad58bc3879ab5a0457ef96f0108ee8f439b0b7743633b857f7f1fe5",
   "download_count":3,
   "browser_download_url":"https://github.com/lrlopez/deye-monitor/releases/download/v3.6.0/deye_monitor_guition_jc1060p470_v3.6.0.bin"},
  {"id":2,"name":"deye_monitor_guition_jc4880p443c_v3.6.0.bin","size":2274368,
   "digest":"sha256:3561b838828051e48d8d6bdc6ff7b2f4b136df0dabe52712f6dbc69f8d51b2b9",
   "browser_download_url":"https://github.com/lrlopez/deye-monitor/releases/download/v3.6.0/deye_monitor_guition_jc4880p443c_v3.6.0.bin"},
  {"id":3,"name":"deye_monitor_sunton_4827s043_v3.6.0.bin","size":1869584,
   "digest":"sha256:D698AF512717A7925932E4333BC8D3BCDA25A7D593B560936D9EAC37D024AD9F",
   "browser_download_url":"https://github.com/lrlopez/deye-monitor/releases/download/v3.6.0/deye_monitor_sunton_4827s043_v3.6.0.bin"}
 ],
 "body":"## Qué hay en este release\n..."
})JSON";

void test_fw_version_parse() {
    FwVersion v = fw_parse_version("v3.6.0");
    TEST_ASSERT_TRUE(v.valid);
    TEST_ASSERT_EQUAL_INT(3, v.major); TEST_ASSERT_EQUAL_INT(6, v.minor); TEST_ASSERT_EQUAL_INT(0, v.patch);
    TEST_ASSERT_FALSE(v.prerelease);
    v = fw_parse_version("3.10.12");
    TEST_ASSERT_EQUAL_INT(10, v.minor); TEST_ASSERT_EQUAL_INT(12, v.patch);
    TEST_ASSERT_TRUE(fw_parse_version("v4.0.0-beta.1").prerelease);
    TEST_ASSERT_TRUE(fw_parse_version("3.6").valid);
    TEST_ASSERT_TRUE(fw_parse_version("3.6.0+build5").valid);
    TEST_ASSERT_FALSE(fw_parse_version("").valid);
    TEST_ASSERT_FALSE(fw_parse_version(nullptr).valid);
    TEST_ASSERT_FALSE(fw_parse_version("latest").valid);
    TEST_ASSERT_FALSE(fw_parse_version("3.x.0").valid);
    TEST_ASSERT_FALSE(fw_parse_version("3.6.0abc").valid);
}

// DEYE-35: autosuficiencia, autoconsumo y CO2 evitado
void test_energy_metrics() {
    TEST_ASSERT_FLOAT_WITHIN(0.01f, 75.0f, self_sufficiency_pct(8.0f, 2.0f));
    TEST_ASSERT_FLOAT_WITHIN(0.01f, 100.0f, self_sufficiency_pct(5.0f, 0.0f));
    TEST_ASSERT_FLOAT_WITHIN(0.01f, 0.0f, self_sufficiency_pct(5.0f, 7.0f));    // importa más de lo que consume: tope en 0
    TEST_ASSERT_FLOAT_WITHIN(0.01f, -1.0f, self_sufficiency_pct(0.0f, 0.0f));   // sin consumo: sin dato
    TEST_ASSERT_FLOAT_WITHIN(0.01f, 60.0f, self_consumption_pct(10.0f, 4.0f));
    TEST_ASSERT_FLOAT_WITHIN(0.01f, -1.0f, self_consumption_pct(0.0f, 0.0f));
    TEST_ASSERT_FLOAT_WITHIN(0.001f, 1.5f, co2_avoided_kg(10.0f, 0.15f));
    TEST_ASSERT_FLOAT_WITHIN(0.001f, 0.0f, co2_avoided_kg(-3.0f, 0.15f));
    TEST_ASSERT_FLOAT_WITHIN(0.001f, 10.0f * TUNE_CO2_KG_PER_KWH, co2_avoided_kg(10.0f));
}

// DEYE-33: autonomía estimada de la batería
void test_battery_eta() {
    BatteryEstimator est;
    // 10 kWh, SOC 60 %, descargando 1 kW constante: (60-10)% de 10 kWh = 5 kWh -> 5 h
    BatteryEta e = est.update(60, 1000, 10000);
    TEST_ASSERT_TRUE(e.mode == BatteryEta::Mode::EMPTY);
    TEST_ASSERT_EQUAL_UINT16(300, e.minutes);
    // Cargando 2 kW desde el 50 %: 5 kWh a 2 kW = 2,5 h
    est.reset();
    e = est.update(50, -2000, 10000);
    TEST_ASSERT_TRUE(e.mode == BatteryEta::Mode::FULL);
    TEST_ASSERT_EQUAL_UINT16(150, e.minutes);
    // Reposo (< TUNE_BATT_ETA_MIN_W): sin estimación
    est.reset();
    TEST_ASSERT_TRUE(est.update(50, 40, 10000).mode == BatteryEta::Mode::NONE);
    // Ya en el límite de descarga o llena: sin estimación
    est.reset();
    TEST_ASSERT_TRUE(est.update(TUNE_BATT_MIN_SOC, 1000, 10000).mode == BatteryEta::Mode::NONE);
    est.reset();
    TEST_ASSERT_TRUE(est.update(100, -1000, 10000).mode == BatteryEta::Mode::NONE);
    // Capacidad 0 o estimación absurda (> 48 h)
    est.reset();
    TEST_ASSERT_TRUE(est.update(60, 1000, 0).mode == BatteryEta::Mode::NONE);
    est.reset();
    TEST_ASSERT_TRUE(est.update(100, 150, 60000).mode == BatteryEta::Mode::NONE);
    // La media suaviza picos: tras muchas lecturas de 1 kW, un pico de 5 kW apenas mueve el resultado
    est.reset();
    for (int i = 0; i < 100; i++) est.update(60, 1000, 10000);
    e = est.update(60, 5000, 10000);
    TEST_ASSERT_TRUE(e.minutes > 240 && e.minutes < 300);
    // Un cambio de sentido reinicia la media al valor nuevo
    est.reset();
    for (int i = 0; i < 100; i++) est.update(60, 1000, 10000);
    e = est.update(60, -2000, 10000);
    TEST_ASSERT_TRUE(e.mode == BatteryEta::Mode::FULL);
    TEST_ASSERT_EQUAL_UINT16(120, e.minutes);   // 4 kWh a 2 kW
}

void test_battery_eta_format_and_pack() {
    char b[16];
    battery_eta_format(45, b, sizeof b);  TEST_ASSERT_EQUAL_STRING("45 min", b);
    battery_eta_format(320, b, sizeof b); TEST_ASSERT_EQUAL_STRING("5h20", b);
    battery_eta_format(720, b, sizeof b); TEST_ASSERT_EQUAL_STRING("12h", b);
    BatteryEta e; e.mode = BatteryEta::Mode::FULL; e.minutes = 1234;
    BatteryEta u = battery_eta_unpack(battery_eta_pack(e));
    TEST_ASSERT_TRUE(u.mode == BatteryEta::Mode::FULL);
    TEST_ASSERT_EQUAL_UINT16(1234, u.minutes);
}

// DEYE-32: totales por periodo y variación interanual
void test_period_totals() {
    PeriodTotals t;
    t.add(10, 4, 2, 8, 1, 2);
    t.add(5, 1, 3, 7, 0, 1);
    TEST_ASSERT_EQUAL_INT(2, t.days);
    TEST_ASSERT_FLOAT_WITHIN(0.001f, 15.0f, t.pv);
    TEST_ASSERT_FLOAT_WITHIN(0.001f, 15.0f, t.load);
    TEST_ASSERT_FLOAT_WITHIN(0.01f, 66.67f, t.autosufficiency());   // (15-5)/15
    TEST_ASSERT_FLOAT_WITHIN(0.01f, 66.67f, t.autoconsumption());   // (15-5)/15
    TEST_ASSERT_FLOAT_WITHIN(0.001f, 15.0f * TUNE_CO2_KG_PER_KWH, t.co2_kg());
    TEST_ASSERT_FLOAT_WITHIN(0.01f, 20.0f, period_change_pct(120.0f, 100.0f));
    TEST_ASSERT_FLOAT_WITHIN(0.01f, -50.0f, period_change_pct(50.0f, 100.0f));
    TEST_ASSERT_TRUE(isnan(period_change_pct(50.0f, 0.0f)));
}

// DEYE-30: mensajes MQTT y descubrimiento de Home Assistant
void test_mqtt_payloads() {
    char buf[768];
    // Cada sensor genera un JSON válido con su unique_id y su plantilla de valor
    for (size_t i = 0; i < MQTT_SENSOR_COUNT; i++) {
        const int n = mqtt_discovery_payload(buf, sizeof buf, "inversor", "deye", MQTT_SENSORS[i], "3.7.0");
        TEST_ASSERT_TRUE(n > 0);
        JsonDocument d;
        TEST_ASSERT_TRUE(deserializeJson(d, buf) == DeserializationError::Ok);
        char uid[64]; snprintf(uid, sizeof uid, "inversor_%s", MQTT_SENSORS[i].key);
        TEST_ASSERT_EQUAL_STRING(uid, d["uniq_id"].as<const char*>());
        TEST_ASSERT_EQUAL_STRING("deye/state", d["stat_t"].as<const char*>());
        // Lecturas en vivo: disponibles solo con el equipo Y el inversor en línea; los totales, con el equipo
        if (MQTT_SENSORS[i].live) {
            TEST_ASSERT_TRUE(d["avty_t"].isNull());
            TEST_ASSERT_EQUAL_STRING("deye/status", d["avty"][0]["topic"].as<const char*>());
            TEST_ASSERT_EQUAL_STRING("deye/live", d["avty"][1]["topic"].as<const char*>());
            TEST_ASSERT_EQUAL_STRING("all", d["avty_mode"].as<const char*>());
        } else {
            TEST_ASSERT_EQUAL_STRING("deye/status", d["avty_t"].as<const char*>());
            TEST_ASSERT_TRUE(d["avty"].isNull());
        }
        TEST_ASSERT_EQUAL_INT(strstr(MQTT_SENSORS[i].key, "_kwh") == nullptr, MQTT_SENSORS[i].live);
        TEST_ASSERT_EQUAL_STRING("inversor", d["dev"]["ids"][0].as<const char*>());
        char tpl[64]; snprintf(tpl, sizeof tpl, "{{ value_json.%s }}", MQTT_SENSORS[i].key);
        TEST_ASSERT_EQUAL_STRING(tpl, d["val_tpl"].as<const char*>());
    }
    char topic[96];
    mqtt_discovery_topic(topic, sizeof topic, "inversor", "pv_w");
    TEST_ASSERT_EQUAL_STRING("homeassistant/sensor/inversor/pv_w/config", topic);

    // Estado: con diarios y temperatura
    MqttState s; s.pv_w = 3200; s.grid_w = -1100; s.batt_w = -900; s.batt_soc = 78; s.load_w = 1200;
    s.batt_v = 52.4f; s.temp_c = 41.5f; s.daily_valid = true; s.pv_kwh = 9.8f; s.load_kwh = 8.4f;
    TEST_ASSERT_TRUE(mqtt_state_payload(buf, sizeof buf, s) > 0);
    JsonDocument d;
    TEST_ASSERT_TRUE(deserializeJson(d, buf) == DeserializationError::Ok);
    TEST_ASSERT_EQUAL_INT(-1100, d["grid_w"].as<int>());
    TEST_ASSERT_FLOAT_WITHIN(0.01f, 41.5f, d["temp_c"].as<float>());
    TEST_ASSERT_FLOAT_WITHIN(0.01f, 9.8f, d["pv_kwh"].as<float>());
    // Sin batt_v, temperatura ni diarios: null / ausentes, y sigue siendo JSON válido
    MqttState e;
    TEST_ASSERT_TRUE(mqtt_state_payload(buf, sizeof buf, e) > 0);
    JsonDocument d2;
    TEST_ASSERT_TRUE(deserializeJson(d2, buf) == DeserializationError::Ok);
    TEST_ASSERT_TRUE(d2["temp_c"].isNull());
    TEST_ASSERT_TRUE(d2["batt_v"].isNull());
    TEST_ASSERT_TRUE(d2["pv_kwh"].isNull());
    // Sonda interior: null sin ella, valores con ella, y descubrimiento aparte
    TEST_ASSERT_TRUE(d2["in_temp_c"].isNull());
    TEST_ASSERT_TRUE(d2["in_rh"].isNull());
    s.in_temp_c = 22.44f; s.in_rh = 45.4f;
    TEST_ASSERT_TRUE(mqtt_state_payload(buf, sizeof buf, s) > 0);
    JsonDocument d3;
    TEST_ASSERT_TRUE(deserializeJson(d3, buf) == DeserializationError::Ok);
    TEST_ASSERT_FLOAT_WITHIN(0.01f, 22.4f, d3["in_temp_c"].as<float>());
    TEST_ASSERT_EQUAL_INT(45, d3["in_rh"].as<int>());
    for (size_t i = 0; i < MQTT_INDOOR_COUNT; i++) {
        TEST_ASSERT_TRUE(mqtt_discovery_payload(buf, sizeof buf, "inversor", "deye", MQTT_INDOOR_SENSORS[i], "3.7.0") > 0);
        JsonDocument dd;
        TEST_ASSERT_TRUE(deserializeJson(dd, buf) == DeserializationError::Ok);
        TEST_ASSERT_FALSE(d3[MQTT_INDOOR_SENSORS[i].key].isNull());   // la clave existe en el estado
    }
    // El peor caso cabe en el búfer de publish_state (448)
    MqttState w; w.pv_w = w.grid_w = w.batt_w = w.load_w = -99999; w.batt_soc = 100; w.batt_v = 999.9f; w.temp_c = -99.9f;
    w.daily_valid = true; w.pv_kwh = w.load_kwh = w.import_kwh = w.export_kwh = w.chg_kwh = w.dis_kwh = 9999.99f;
    w.in_temp_c = -40.0f; w.in_rh = 100.0f;
    char pub[448];
    TEST_ASSERT_TRUE(mqtt_state_payload(pub, sizeof pub, w) > 0);
    // Buffer pequeño: error en vez de truncar en silencio, sea cual sea el punto donde se corta
    const int full = mqtt_state_payload(buf, sizeof buf, s);
    for (int k = 1; k <= full; k++) TEST_ASSERT_TRUE(mqtt_state_payload(pub, (size_t)k, s) < 0);

    TEST_ASSERT_TRUE(mqtt_valid_prefix("deye"));
    TEST_ASSERT_TRUE(mqtt_valid_prefix("casa/deye"));
    TEST_ASSERT_FALSE(mqtt_valid_prefix(""));
    TEST_ASSERT_FALSE(mqtt_valid_prefix("/deye"));
    TEST_ASSERT_FALSE(mqtt_valid_prefix("deye/"));
    TEST_ASSERT_FALSE(mqtt_valid_prefix("de#ye"));
    TEST_ASSERT_FALSE(mqtt_valid_prefix("de ye"));
}

// Sonda interior SHT40: CRC, conversión y publicación en 32 bits
void test_sht4x() {
    const uint8_t beef[2] = { 0xBE, 0xEF };
    TEST_ASSERT_EQUAL_HEX8(0x92, sht4x_crc8(beef, 2));          // ejemplo del datasheet

    auto reply = [](uint16_t t, uint16_t h, uint8_t* r) {
        r[0] = (uint8_t)(t >> 8); r[1] = (uint8_t)t; r[2] = sht4x_crc8(r, 2);
        r[3] = (uint8_t)(h >> 8); r[4] = (uint8_t)h; r[5] = sht4x_crc8(r + 3, 2);
    };
    uint8_t r[SHT4X_REPLY_LEN];
    float t = -1, h = -1;
    reply(0x6666, 0x8000, r);                                   // 0,4 de escala: 25 °C; mitad: 56,5 %
    TEST_ASSERT_TRUE(sht4x_parse(r, &t, &h));
    TEST_ASSERT_FLOAT_WITHIN(0.01f, 25.0f, t);
    TEST_ASSERT_FLOAT_WITHIN(0.01f, 56.5f, h);
    reply(0, 0, r);        TEST_ASSERT_TRUE(sht4x_parse(r, &t, &h));   // extremos: humedad acotada
    TEST_ASSERT_FLOAT_WITHIN(0.01f, -45.0f, t); TEST_ASSERT_FLOAT_WITHIN(0.001f, 0.0f, h);
    reply(0xFFFF, 0xFFFF, r); TEST_ASSERT_TRUE(sht4x_parse(r, &t, &h));
    TEST_ASSERT_FLOAT_WITHIN(0.01f, 130.0f, t); TEST_ASSERT_FLOAT_WITHIN(0.001f, 100.0f, h);

    // Cualquier bit alterado se descarta y no toca la lectura anterior
    reply(0x6666, 0x8000, r);
    for (int b = 0; b < 48; b++) {
        r[b / 8] ^= (uint8_t)(1 << (b % 8));
        t = 7; h = 8;
        TEST_ASSERT_FALSE(sht4x_parse(r, &t, &h));
        TEST_ASSERT_EQUAL_FLOAT(7, t); TEST_ASSERT_EQUAL_FLOAT(8, h);
        r[b / 8] ^= (uint8_t)(1 << (b % 8));
    }
    // Bus muerto (todo a 1 o todo a 0)
    memset(r, 0xFF, sizeof r); TEST_ASSERT_FALSE(sht4x_parse(r, &t, &h));
    memset(r, 0x00, sizeof r); TEST_ASSERT_FALSE(sht4x_parse(r, &t, &h));

    // Empaquetado: ida y vuelta (también bajo cero y en los extremos) y sin dato
    const float ts[] = { 22.44f, -0.01f, -45.0f, 130.0f, 0.0f };
    const float hs[] = { 45.4f, 0.0f, 100.0f, 100.0f, 0.0f };
    for (int i = 0; i < 5; i++) {
        const uint32_t v = indoor_pack(ts[i], hs[i]);
        TEST_ASSERT_TRUE(v != INDOOR_NONE);
        TEST_ASSERT_TRUE(indoor_unpack(v, &t, &h));
        TEST_ASSERT_FLOAT_WITHIN(0.006f, ts[i], t);
        TEST_ASSERT_FLOAT_WITHIN(0.006f, hs[i], h);
    }
    TEST_ASSERT_FALSE(indoor_unpack(INDOOR_NONE, &t, &h));
}

// Fase 5: selector de perfil de Home Assistant
void test_mqtt_profile_select() {
    char e[32];
    TEST_ASSERT_EQUAL_INT(13, mqtt_json_escape(e, sizeof e, "a\"b\\c\n"));
    TEST_ASSERT_EQUAL_STRING("a\\\"b\\\\c\\u000a", e);
    char tiny[4];
    TEST_ASSERT_TRUE(mqtt_json_escape(tiny, sizeof tiny, "abcd") < 0);

    char topic[96];
    mqtt_profile_select_topic(topic, sizeof topic, "inversor");
    TEST_ASSERT_EQUAL_STRING("homeassistant/select/inversor/inv_profile/config", topic);

    const char* names[] = { "Invierno", "Ver\"ano" };
    char buf[768];
    const int n = mqtt_profile_select_payload(buf, sizeof buf, "inversor", "deye", names, 2, "4.8.0");
    TEST_ASSERT_TRUE(n > 0);
    TEST_ASSERT_EQUAL_INT((int)strlen(buf), n);
    TEST_ASSERT_NOT_NULL(strstr(buf, "\"ops\":[\"Invierno\",\"Ver\\\"ano\",\"Personalizado\"]"));
    TEST_ASSERT_NOT_NULL(strstr(buf, "\"cmd_t\":\"deye/inv_profile/set\""));
    TEST_ASSERT_NOT_NULL(strstr(buf, "\"stat_t\":\"deye/inv_profile\""));
    TEST_ASSERT_EQUAL_INT(0, mqtt_profile_select_payload(buf, sizeof buf, "x", "d", names, 0, "1") > 0 ? 0 : 1);
    TEST_ASSERT_NOT_NULL(strstr(buf, "\"ops\":[\"Personalizado\"]"));
    char small[120];
    TEST_ASSERT_TRUE(mqtt_profile_select_payload(small, sizeof small, "inversor", "deye", names, 2, "4.8.0") < 0);
}

// Tiempo (Open-Meteo)
void test_weather_parse() {
    const char* j = "{\"current\":{\"time\":\"2026-12-19T12:00\",\"temperature_2m\":14.4,\"weather_code\":2,\"is_day\":1},"
                    "\"daily\":{\"weather_code\":[3,61],\"temperature_2m_max\":[18.2,16.0],\"temperature_2m_min\":[8.6,7.9],"
                    "\"precipitation_probability_max\":[5,60],\"shortwave_radiation_sum\":[9.72,null]}}";
    WxData w;
    TEST_ASSERT_TRUE(wx_parse(j, strlen(j), w));
    TEST_ASSERT_TRUE(w.valid);
    TEST_ASSERT_EQUAL_INT(14, wx_round_temp(w.temp));
    TEST_ASSERT_EQUAL_INT(2, w.code);
    TEST_ASSERT_TRUE(w.is_day);
    TEST_ASSERT_TRUE(w.day[0].valid && w.day[1].valid);
    TEST_ASSERT_EQUAL_INT(3, w.day[0].code);
    TEST_ASSERT_EQUAL_INT(18, wx_round_temp(w.day[0].tmax));
    TEST_ASSERT_EQUAL_INT(60, w.day[1].rain_pct);
    TEST_ASSERT_FLOAT_WITHIN(0.01f, 9.72f, w.day[0].rad_mj);
    TEST_ASSERT_TRUE(w.day[1].rad_mj < 0);                     // null: sin dato
    // Sin «current» no vale; sin «daily», sí (solo el actual)
    TEST_ASSERT_FALSE(wx_parse("{\"daily\":{}}", 12, w));
    TEST_ASSERT_FALSE(w.valid);
    const char* j2 = "{\"current\":{\"temperature_2m\":-0.4,\"weather_code\":0,\"is_day\":0}}";
    TEST_ASSERT_TRUE(wx_parse(j2, strlen(j2), w));
    TEST_ASSERT_FALSE(w.is_day);
    TEST_ASSERT_FALSE(w.day[0].valid);
    TEST_ASSERT_EQUAL_INT(0, wx_round_temp(w.temp));          // sin «-0»
    TEST_ASSERT_FALSE(wx_parse("no es json", 10, w));
}

void test_weather_helpers() {
    TEST_ASSERT_EQUAL_STRING(WX_ICON_SUN, wx_icon(0, true));
    TEST_ASSERT_EQUAL_STRING(WX_ICON_MOON, wx_icon(1, false));
    TEST_ASSERT_EQUAL_STRING(WX_ICON_CLOUD_SUN, wx_icon(2, true));
    TEST_ASSERT_EQUAL_STRING(WX_ICON_FOG, wx_icon(45, true));
    TEST_ASSERT_EQUAL_STRING(WX_ICON_RAIN, wx_icon(61, true));
    TEST_ASSERT_EQUAL_STRING(WX_ICON_SHOWERS, wx_icon(82, true));
    TEST_ASSERT_EQUAL_STRING(WX_ICON_SNOW, wx_icon(73, true));
    TEST_ASSERT_EQUAL_STRING(WX_ICON_STORM, wx_icon(95, false));
    TEST_ASSERT_EQUAL_STRING("Nublado", wx_text(3));
    TEST_ASSERT_TRUE(wx_valid_coords(42.88f, -8.54f));
    TEST_ASSERT_FALSE(wx_valid_coords(0, 0));
    TEST_ASSERT_FALSE(wx_valid_coords(91, 0));
    float v = 0;
    TEST_ASSERT_TRUE(wx_parse_coord("-8.5448", -180, 180, &v));
    TEST_ASSERT_FLOAT_WITHIN(0.0001f, -8.5448f, v);
    TEST_ASSERT_FALSE(wx_parse_coord("42,88", -90, 90, &v));   // coma: no
    TEST_ASSERT_FALSE(wx_parse_coord("", -90, 90, &v));
    TEST_ASSERT_FALSE(wx_parse_coord("100", -90, 90, &v));
    char p[400];
    TEST_ASSERT_TRUE(wx_build_path(p, sizeof p, -42.8782f, -178.5448f, 90, -135) < (int)sizeof p);
    wx_build_path(p, sizeof p, 42.8782f, -8.5448f, 30, -45);
    TEST_ASSERT_NOT_NULL(strstr(p, "global_tilted_irradiance&tilt=30&azimuth=-45&"));
    TEST_ASSERT_NOT_NULL(strstr(p, "latitude=42.8782&longitude=-8.5448"));
    TEST_ASSERT_FLOAT_WITHIN(0.01f, 21.6f, wx_pv_estimate_kwh(9.72f, 10.0f));   // 2,7 kWh/m² × 10 kWp × 0,8
    TEST_ASSERT_TRUE(wx_pv_estimate_kwh(9.72f, 0) < 0);
    TEST_ASSERT_TRUE(wx_pv_estimate_kwh(-1, 5) < 0);
}

// Radiación sobre el plano de las placas y orientación
void test_weather_tilted() {
    // Dos días de 24 horas; el segundo, con un hueco en `null_at` (-1: ninguno)
    auto json = [](int hours2, int null_at) {
        std::string t, g;
        for (int i = 0; i < 24 + hours2; i++) {
            char b[40];
            const int d = i < 24 ? 0 : 1, h = d ? i - 24 : i;
            snprintf(b, sizeof b, "%s\"2026-12-%02dT%02d:00\"", i ? "," : "", 19 + d, h);
            t += b;
            if (d && h == null_at) snprintf(b, sizeof b, ",null");
            else snprintf(b, sizeof b, "%s%.1f", i ? "," : "", (h >= 10 && h < 16) ? (d ? 100.0 : 500.0) : 0.0);
            g += b;
        }
        return "{\"current\":{\"temperature_2m\":9.5,\"weather_code\":0,\"is_day\":1},\"daily\":{"
               "\"time\":[\"2026-12-19\",\"2026-12-20\"],\"weather_code\":[0,3],\"temperature_2m_max\":[18.2,16.0],"
               "\"temperature_2m_min\":[8.6,7.9],\"shortwave_radiation_sum\":[6.48,2.16]},\"hourly\":{\"time\":[" + t +
               "],\"global_tilted_irradiance\":[" + g + "]}}";
    };
    WxData w;
    std::string j = json(24, -1);
    TEST_ASSERT_TRUE(wx_parse(j.c_str(), j.size(), w));
    TEST_ASSERT_FLOAT_WITHIN(0.01f, 10.8f, w.day[0].poa_mj);                      // 6 h × 500 W/m² = 3 kWh/m²
    TEST_ASSERT_FLOAT_WITHIN(0.01f, 2.16f, w.day[1].poa_mj);
    TEST_ASSERT_FLOAT_WITHIN(0.01f, 6.48f, w.day[0].rad_mj);
    TEST_ASSERT_FLOAT_WITHIN(0.01f, 12.0f, wx_pv_estimate_kwh(w.day[0], 5.0f));   // 3 × 5 kWp × 0,8 (en horizontal, 7,2)
    j = json(23, -1);                                                             // cambio de hora de primavera
    TEST_ASSERT_TRUE(wx_parse(j.c_str(), j.size(), w));
    TEST_ASSERT_FLOAT_WITHIN(0.01f, 2.16f, w.day[1].poa_mj);
    j = json(24, 12);                                                             // falta una hora: la horizontal
    TEST_ASSERT_TRUE(wx_parse(j.c_str(), j.size(), w));
    TEST_ASSERT_TRUE(w.day[0].poa_mj > 0 && w.day[1].poa_mj < 0);
    TEST_ASSERT_FLOAT_WITHIN(0.01f, 2.4f, wx_pv_estimate_kwh(w.day[1], 5.0f));
    j = json(10, -1);                                                             // día incompleto
    TEST_ASSERT_TRUE(wx_parse(j.c_str(), j.size(), w));
    TEST_ASSERT_TRUE(w.day[1].poa_mj < 0);

    for (int i = 0; i < WX_AZ_COUNT; i++) TEST_ASSERT_EQUAL_INT(i, wx_az_index(wx_az_deg(i)));
    TEST_ASSERT_EQUAL_INT(-90, wx_az_deg(2));                                     // este
    TEST_ASSERT_EQUAL_INT(90, wx_az_deg(6));                                      // oeste
    TEST_ASSERT_EQUAL_INT(4, wx_az_index(-180));
    TEST_ASSERT_EQUAL_INT(0, wx_az_index(20));
    TEST_ASSERT_EQUAL_INT(0, wx_az_index(-20));
    TEST_ASSERT_EQUAL_INT(7, wx_az_index(30));                                    // suroeste
    TEST_ASSERT_EQUAL_INT(0, wx_az_deg(99));
    int nl = 0;
    for (const char* c = WX_AZ_OPTIONS; *c; c++) nl += *c == '\n';
    TEST_ASSERT_EQUAL_INT(WX_AZ_COUNT - 1, nl);
}

// Búsqueda de localidad (geocodificador de Open-Meteo)
void test_weather_geo() {
    char p[200];
    TEST_ASSERT_TRUE(wx_geo_build_path(p, sizeof p, "  A Coru\xC3\xB1\x61 ") > 0);
    TEST_ASSERT_NOT_NULL(strstr(p, "&name=A%20Coru%C3%B1a"));             // espacios fuera; UTF-8 codificado
    TEST_ASSERT_NOT_NULL(strstr(p, "/v1/search?count=6&language=es"));
    TEST_ASSERT_EQUAL_INT(-1, wx_geo_build_path(p, sizeof p, "   "));
    TEST_ASSERT_EQUAL_INT(-1, wx_geo_build_path(p, 30, "Vigo"));            // no cabe
    TEST_ASSERT_TRUE(wx_geo_build_path(p, sizeof p, "Sant&Joan=1") > 0);
    TEST_ASSERT_NOT_NULL(strstr(p, "name=Sant%26Joan%3D1"));

    const char* j = "{\"results\":["
        "{\"id\":1,\"name\":\"Vigo\",\"latitude\":42.23282,\"longitude\":-8.72264,\"country\":\"Espa\xC3\xB1\x61\","
        "\"admin1\":\"Galicia\",\"admin2\":\"Pontevedra\",\"postcodes\":[\"36201\",\"36202\"]},"
        "{\"name\":\"Madrid\",\"latitude\":40.4165,\"longitude\":-3.70256,\"country\":\"Espa\xC3\xB1\x61\",\"admin1\":\"Madrid\"},"
        "{\"name\":\"Sin coordenadas\"},"
        "{\"name\":\"Null Island\",\"latitude\":0,\"longitude\":0}],\"generationtime_ms\":0.5}";
    WxPlace r[WX_GEO_MAX];
    TEST_ASSERT_EQUAL_INT(2, wx_geo_parse(j, strlen(j), r, WX_GEO_MAX));
    TEST_ASSERT_EQUAL_STRING("Vigo, Pontevedra, Espa\xC3\xB1\x61", r[0].name);    // provincia antes que región
    TEST_ASSERT_FLOAT_WITHIN(0.0001f, 42.23282f, r[0].lat);
    TEST_ASSERT_EQUAL_STRING("Madrid, Espa\xC3\xB1\x61", r[1].name);              // sin «Madrid, Madrid»
    TEST_ASSERT_EQUAL_INT(1, wx_geo_parse(j, strlen(j), r, 1));             // respeta el máximo
    TEST_ASSERT_EQUAL_INT(0, wx_geo_parse("{\"generationtime_ms\":0.3}", 26, r, WX_GEO_MAX));   // sin resultados
    TEST_ASSERT_EQUAL_INT(-1, wx_geo_parse("<html>", 6, r, WX_GEO_MAX));

    // Nombre largo: se recorta sin partir una letra de dos bytes
    char n[8];
    wx_utf8_copy(n, sizeof n, "Coru\xC3\xB1\x61s");                              // C o r u ñ(2) a s
    TEST_ASSERT_EQUAL_STRING("Coru\xC3\xB1\x61", n);
    wx_utf8_copy(n, 6, "Coru\xC3\xB1\x61");                                      // cabrían 5 bytes: «Coru» + medio «ñ»
    TEST_ASSERT_EQUAL_STRING("Coru", n);
    wx_utf8_copy(n, sizeof n, nullptr);
    TEST_ASSERT_EQUAL_STRING("", n);
}

// DEYE-71: sobretemperatura con histéresis e informe diario
void test_temp_monitor() {
    TempMonitor m;
    TEST_ASSERT_TRUE(m.update(50) == TempMonitor::Event::NONE);
    TEST_ASSERT_TRUE(m.update(TUNE_OVERTEMP_C + 1) == TempMonitor::Event::NONE);   // 1ª lectura: aún no
    TEST_ASSERT_TRUE(m.update(TUNE_OVERTEMP_C + 1) == TempMonitor::Event::OVER);   // 2ª: aviso
    TEST_ASSERT_TRUE(m.update(TUNE_OVERTEMP_C + 5) == TempMonitor::Event::NONE);   // sigue alto: no repite
    TEST_ASSERT_TRUE(m.update(TUNE_OVERTEMP_REARM_C + 1) == TempMonitor::Event::NONE);   // en la banda de histéresis
    TEST_ASSERT_TRUE(m.update(TUNE_OVERTEMP_REARM_C - 1) == TempMonitor::Event::RECOVERED);
    // Un pico aislado no avisa
    TEST_ASSERT_TRUE(m.update(TUNE_OVERTEMP_C + 3) == TempMonitor::Event::NONE);
    TEST_ASSERT_TRUE(m.update(40) == TempMonitor::Event::NONE);
    TEST_ASSERT_TRUE(m.update(TUNE_OVERTEMP_C + 3) == TempMonitor::Event::NONE);
}

void test_daily_report_due() {
    uint32_t last = 0;
    TEST_ASSERT_FALSE(daily_report_due(20, 2026100, last, 21));   // aún no es la hora
    TEST_ASSERT_TRUE(daily_report_due(21, 2026100, last, 21));    // llega la hora: sale
    TEST_ASSERT_FALSE(daily_report_due(22, 2026100, last, 21));   // el mismo día no se repite
    TEST_ASSERT_FALSE(daily_report_due(3, 2026101, last, 21));    // día nuevo pero de madrugada
    TEST_ASSERT_TRUE(daily_report_due(21, 2026101, last, 21));    // al día siguiente, otra vez
}

// DEYE-74: las zonas horarias predefinidas son cadenas TZ válidas y la 0 es la de config.h
static int tz_hour_at(const char* posix, time_t utc) {
    setenv("TZ", posix, 1); tzset();
    struct tm tm; localtime_r(&utc, &tm);
    return tm.tm_hour;
}
void test_tz_presets() {
    TEST_ASSERT_EQUAL_STRING("CET-1CEST,M3.5.0,M10.5.0/3", TZ_PRESETS[0].posix);
    TEST_ASSERT_EQUAL_UINT32(0, tz_clamp_index(-1));
    TEST_ASSERT_EQUAL_UINT32(0, tz_clamp_index((int)TZ_PRESET_COUNT));
    TEST_ASSERT_EQUAL_UINT32(TZ_PRESET_COUNT - 1, tz_clamp_index((int)TZ_PRESET_COUNT - 1));
    const time_t jan = 1768478400;   // 2026-01-15 12:00 UTC
    const time_t jul = 1784116800;   // 2026-07-15 12:00 UTC
    TEST_ASSERT_EQUAL_INT(13, tz_hour_at(TZ_PRESETS[0].posix, jan));   // CET
    TEST_ASSERT_EQUAL_INT(14, tz_hour_at(TZ_PRESETS[0].posix, jul));   // CEST
    TEST_ASSERT_EQUAL_INT(12, tz_hour_at("UTC0", jul));
    for (size_t i = 0; i < TZ_PRESET_COUNT; i++) {
        TEST_ASSERT_TRUE(TZ_PRESETS[i].label[0] != '\0');
        const int h = tz_hour_at(TZ_PRESETS[i].posix, jan);
        TEST_ASSERT_TRUE(h >= 0 && h <= 23);
        TEST_ASSERT_TRUE(h != 12 || strstr(TZ_PRESETS[i].posix, "UTC") || strstr(TZ_PRESETS[i].posix, "WET"));
    }
    setenv("TZ", "UTC0", 1); tzset();
}

void test_fw_is_newer() {
    TEST_ASSERT_TRUE(fw_is_newer("3.6.0", "v3.6.1"));
    TEST_ASSERT_TRUE(fw_is_newer("3.6.0", "v3.7.0"));
    TEST_ASSERT_TRUE(fw_is_newer("3.9.9", "v3.10.0"));      // comparación numérica, no de texto
    TEST_ASSERT_TRUE(fw_is_newer("3.6.0", "v4.0.0"));
    TEST_ASSERT_FALSE(fw_is_newer("3.6.0", "v3.6.0"));      // misma versión
    TEST_ASSERT_FALSE(fw_is_newer("3.7.0", "v3.6.0"));      // nunca bajar de versión
    TEST_ASSERT_TRUE(fw_is_newer("3.6.0-beta", "v3.6.0"));  // la final supera a su prerelease
    TEST_ASSERT_FALSE(fw_is_newer("3.6.0", "v3.6.0-beta")); // y no al revés
    TEST_ASSERT_FALSE(fw_is_newer("3.6.0", "basura"));      // ilegible: no ofrecer
    TEST_ASSERT_FALSE(fw_is_newer("", "v9.9.9"));
    // Build de desarrollo (git describe): posterior a su tag, no se ofrece esa misma release
    TEST_ASSERT_FALSE(fw_is_newer("3.6.0+24.g1a2b3c4", "v3.6.0"));
    TEST_ASSERT_FALSE(fw_is_newer("3.6.0+24.g1a2b3c4.dirty", "v3.6.0"));
    TEST_ASSERT_TRUE(fw_is_newer("3.6.0+24.g1a2b3c4", "v3.7.0"));
}

// Imagen sintética: relleno + marca (con su \0) + relleno
static size_t make_image(uint8_t* buf, const char* env) {
    size_t n = 0;
    for (; n < 100; n++) buf[n] = (uint8_t)(n * 7);
    if (env) {
        memcpy(buf + n, FW_ENV_MARK_PREFIX, FW_ENV_MARK_PREFIX_LEN); n += FW_ENV_MARK_PREFIX_LEN;
        memcpy(buf + n, env, strlen(env) + 1);                        n += strlen(env) + 1;
    }
    for (int i = 0; i < 100; i++, n++) buf[n] = (uint8_t)(255 - i);
    return n;
}
static FwEnvCheck scan_in_chunks(const char* expected, const uint8_t* img, size_t n, size_t chunk) {
    FwEnvScanner s(expected);
    for (size_t i = 0; i < n; i += chunk) s.feed(img + i, (n - i < chunk) ? n - i : chunk);
    return s.result();
}

void test_fw_env_marker_match_and_mismatch() {
    uint8_t img[512];
    size_t n = make_image(img, "guition_jc1060p470_r3");
    TEST_ASSERT_EQUAL(FwEnvCheck::MATCH, scan_in_chunks("guition_jc1060p470_r3", img, n, n));
    // La original y la rev. 3 son prefijo una de otra: no deben confundirse en ningún sentido
    TEST_ASSERT_EQUAL(FwEnvCheck::MISMATCH, scan_in_chunks("guition_jc1060p470", img, n, n));
    n = make_image(img, "guition_jc1060p470");
    TEST_ASSERT_EQUAL(FwEnvCheck::MISMATCH, scan_in_chunks("guition_jc1060p470_r3", img, n, n));
    TEST_ASSERT_EQUAL(FwEnvCheck::MATCH, scan_in_chunks("guition_jc1060p470", img, n, n));
    FwEnvScanner s("sunton_4827s043");
    s.feed(img, n);
    TEST_ASSERT_EQUAL_STRING("guition_jc1060p470", s.foreign());
}

void test_fw_env_marker_split_across_chunks() {
    uint8_t img[512];
    size_t n = make_image(img, "sunton_4827s043");
    for (size_t chunk = 1; chunk <= 40; chunk++) {       // la marca cae partida de todas las maneras
        TEST_ASSERT_EQUAL(FwEnvCheck::MATCH, scan_in_chunks("sunton_4827s043", img, n, chunk));
        TEST_ASSERT_EQUAL(FwEnvCheck::MISMATCH, scan_in_chunks("guition_jc4880p443c", img, n, chunk));
    }
}

void test_fw_env_marker_missing_or_ignorable() {
    uint8_t img[512];
    size_t n = make_image(img, nullptr);                  // firmware antiguo
    TEST_ASSERT_EQUAL(FwEnvCheck::NOT_FOUND, scan_in_chunks("sunton_4827s043", img, n, n));
    // Prefijo sin nombre, o cortado a mitad: no cuenta
    n = make_image(img, "");
    TEST_ASSERT_EQUAL(FwEnvCheck::NOT_FOUND, scan_in_chunks("sunton_4827s043", img, n, n));
    const uint8_t cut[] = {'D','E','Y','E','_','F','W','_','E','N','V'};
    TEST_ASSERT_EQUAL(FwEnvCheck::NOT_FOUND, scan_in_chunks("sunton_4827s043", cut, sizeof cut, 3));
    // Un build sin entorno (esperado vacío) no rechaza nada
    n = make_image(img, "guition_jc1060p470");
    TEST_ASSERT_EQUAL(FwEnvCheck::NOT_FOUND, scan_in_chunks("", img, n, n));
}

void test_fw_env_marker_resyncs_after_false_start() {
    // «DEYE» repetido justo antes de la marca real: no debe perderla
    uint8_t buf[128]; size_t n = 0;
    const char junk[] = "DEYEDEYE_FWDEYE_FW_ENVDEYE_FW_ENV:";   // acaba en prefijo completo, sin valor aún
    memcpy(buf, junk, sizeof junk - 1); n = sizeof junk - 1;
    memcpy(buf + n, "sunton_4827s043", 16); n += 16;
    TEST_ASSERT_EQUAL(FwEnvCheck::MATCH, scan_in_chunks("sunton_4827s043", buf, n, 5));
}

// ── Versión del modelo de datos ───────────────────────────────────────────
static size_t make_model_image(uint8_t* buf, const char* model_digits) {
    size_t n = 0;
    for (; n < 60; n++) buf[n] = (uint8_t)(n * 11);
    if (model_digits) {
        memcpy(buf + n, FW_MODEL_MARK_PREFIX, FW_MODEL_MARK_PREFIX_LEN); n += FW_MODEL_MARK_PREFIX_LEN;
        memcpy(buf + n, model_digits, strlen(model_digits) + 1);          n += strlen(model_digits) + 1;
    }
    for (int i = 0; i < 60; i++, n++) buf[n] = (uint8_t)(255 - i);
    return n;
}
static int scan_model(const uint8_t* img, size_t n, size_t chunk) {
    FwModelScanner s;
    for (size_t i = 0; i < n; i += chunk) s.feed(img + i, (n - i < chunk) ? n - i : chunk);
    return s.effective();
}

void test_fw_model_marker_found_and_split() {
    uint8_t img[256];
    size_t n = make_model_image(img, "7");
    for (size_t chunk = 1; chunk <= 30; chunk++) TEST_ASSERT_EQUAL(7, scan_model(img, n, chunk));
    n = make_model_image(img, "12");
    TEST_ASSERT_EQUAL(12, scan_model(img, n, n));
    FwModelScanner s; s.feed(img, n);
    TEST_ASSERT_EQUAL(12, s.found());
}

void test_fw_model_marker_missing_counts_as_baseline() {
    uint8_t img[256];
    size_t n = make_model_image(img, nullptr);            // firmware ≤ 4.4.2: sin marca
    TEST_ASSERT_EQUAL(FW_MODEL_BASELINE, scan_model(img, n, n));
    FwModelScanner s; s.feed(img, n);
    TEST_ASSERT_EQUAL(0, s.found());
    // Prefijo sin valor (el literal del propio escáner) o con basura: no cuenta
    n = make_model_image(img, "");
    TEST_ASSERT_EQUAL(FW_MODEL_BASELINE, scan_model(img, n, n));
    n = make_model_image(img, "x9");
    TEST_ASSERT_EQUAL(FW_MODEL_BASELINE, scan_model(img, n, n));
    // La marca de placa no se confunde con la de modelo
    n = make_image(img, "sunton_4827s043");
    TEST_ASSERT_EQUAL(FW_MODEL_BASELINE, scan_model(img, n, n));
}

void test_fw_model_allows_rule() {
    TEST_ASSERT_TRUE(fw_model_allows(2, 2));     // mismo modelo: sí
    TEST_ASSERT_TRUE(fw_model_allows(3, 2));     // superior: sí (migrará)
    TEST_ASSERT_FALSE(fw_model_allows(1, 2));    // inferior: bajada de versión rechazada
    TEST_ASSERT_TRUE(fw_model_allows(FW_MODEL_BASELINE, 1));   // sin marca sobre modelo 1: sí
    TEST_ASSERT_FALSE(fw_model_allows(FW_MODEL_BASELINE, 2));  // sin marca sobre modelo 2: no
}

static const char RELEASES_JSON[] = R"([
 {"tag_name":"v4.4.1","html_url":"https://x/v4.4.1","draft":false,"prerelease":false,"body":"ignorada","assets":[
   {"name":"deye_monitor_sunton_4827s043_v4.4.1.bin","size":1000,"browser_download_url":"https://x/a441.bin"}]},
 {"tag_name":"v4.5.0-beta","html_url":"https://x/v4.5.0-beta","draft":false,"prerelease":true,"assets":[
   {"name":"deye_monitor_sunton_4827s043_v4.5.0-beta.bin","size":1100,"browser_download_url":"https://x/a450b.bin"}]},
 {"tag_name":"v4.4.2","html_url":"https://x/v4.4.2","draft":false,"prerelease":false,"assets":[
   {"name":"deye_monitor_guition_jc4880p443c_v4.4.2.bin","size":5,"browser_download_url":"https://x/g.bin"},
   {"name":"deye_monitor_sunton_4827s043_v4.4.2.bin","size":1042,"digest":"sha256:d698af512717a7925932e4333bc8d3bcda25a7d593b560936d9eac37d024ad9f",
    "browser_download_url":"https://x/a442.bin"}]},
 {"tag_name":"v9.9.9","draft":true,"assets":[
   {"name":"deye_monitor_sunton_4827s043_v9.9.9.bin","size":1,"browser_download_url":"https://x/z.bin"}]},
 {"tag_name":"v4.3.0","html_url":"https://x/v4.3.0","assets":[]},
 {"tag_name":"v4.2.0","html_url":"https://x/v4.2.0","assets":[
   {"name":"deye_monitor_sunton_4827s043_v4.2.0.bin","size":900,"browser_download_url":"https://x/a420.bin"}]}
])";

void test_fw_parse_release_list() {
    FwReleaseList l;
    TEST_ASSERT_TRUE(fw_parse_release_list(RELEASES_JSON, "sunton_4827s043", l));
    // Sin el borrador ni la que no trae binario de esta placa; de la más nueva a la más antigua
    TEST_ASSERT_EQUAL(4, l.n);
    TEST_ASSERT_EQUAL_STRING("v4.5.0-beta", l.rel[0].tag);
    TEST_ASSERT_TRUE(l.rel[0].prerelease);
    TEST_ASSERT_EQUAL_STRING("v4.4.2", l.rel[1].tag);
    TEST_ASSERT_EQUAL_STRING("v4.4.1", l.rel[2].tag);
    TEST_ASSERT_EQUAL_STRING("v4.2.0", l.rel[3].tag);
    TEST_ASSERT_EQUAL_UINT32(1042, l.rel[1].asset_size);
    TEST_ASSERT_TRUE(l.rel[1].has_digest);
    TEST_ASSERT_EQUAL_STRING("https://x/a442.bin", l.rel[1].asset_url);   // el asset de ESTA placa
    // «Última» = la estable más nueva (la beta no se ofrece como actualización)
    TEST_ASSERT_EQUAL(1, fw_list_latest(l));
    TEST_ASSERT_EQUAL(2, fw_list_find(l, "v4.4.1"));
    TEST_ASSERT_EQUAL(-1, fw_list_find(l, "v9.9.9"));
    TEST_ASSERT_EQUAL(-1, fw_list_find(l, nullptr));
}

void test_fw_parse_release_list_errors_and_limit() {
    FwReleaseList l;
    TEST_ASSERT_FALSE(fw_parse_release_list(RELEASES_JSON, "placa_inexistente", l));
    TEST_ASSERT_TRUE(strlen(l.error) > 0);
    TEST_ASSERT_FALSE(fw_parse_release_list("no es json", "sunton_4827s043", l));
    TEST_ASSERT_FALSE(fw_parse_release_list("{}", "sunton_4827s043", l));          // no es un array
    TEST_ASSERT_FALSE(fw_parse_release_list("[]", "sunton_4827s043", l));
    // Más releases que FW_MAX_RELEASES: se quedan las más nuevas, aunque lleguen desordenadas
    char js[2048]; size_t p = 0;
    p += snprintf(js + p, sizeof js - p, "[");
    for (int i = 0; i < 9; i++) {
        int minor = (i * 5) % 9;                          // orden revuelto
        p += snprintf(js + p, sizeof js - p,
            "%s{\"tag_name\":\"v1.%d.0\",\"assets\":[{\"name\":\"deye_monitor_sunton_4827s043_v1.%d.0.bin\","
            "\"size\":10,\"browser_download_url\":\"https://x/%d.bin\"}]}", i ? "," : "", minor, minor, minor);
    }
    snprintf(js + p, sizeof js - p, "]");
    TEST_ASSERT_TRUE(fw_parse_release_list(js, "sunton_4827s043", l));
    TEST_ASSERT_EQUAL(FW_MAX_RELEASES, l.n);
    TEST_ASSERT_EQUAL_STRING("v1.8.0", l.rel[0].tag);
    TEST_ASSERT_EQUAL_STRING("v1.3.0", l.rel[FW_MAX_RELEASES - 1].tag);
    for (int i = 1; i < l.n; i++)
        TEST_ASSERT_TRUE(fw_compare(fw_parse_version(l.rel[i - 1].tag), fw_parse_version(l.rel[i].tag)) > 0);
}

void test_fw_asset_matches() {
    TEST_ASSERT_TRUE(fw_asset_matches("deye_monitor_sunton_4827s043_v3.6.0.bin", "sunton_4827s043"));
    TEST_ASSERT_FALSE(fw_asset_matches("deye_monitor_sunton_4827s043_v3.6.0.bin", "guition_jc1060p470"));
    TEST_ASSERT_FALSE(fw_asset_matches("deye_monitor_sunton_4827s043_v3.6.0.bin", "sunton"));       // prefijo parcial
    TEST_ASSERT_FALSE(fw_asset_matches("deye_monitor_sunton_4827s043_v3.6.0.elf", "sunton_4827s043"));
    TEST_ASSERT_FALSE(fw_asset_matches("otra_cosa_sunton_4827s043_v3.6.0.bin", "sunton_4827s043"));
    TEST_ASSERT_FALSE(fw_asset_matches("deye_monitor_sunton_4827s043_v3.6.0.bin", ""));              // placa desconocida
    TEST_ASSERT_FALSE(fw_asset_matches(nullptr, "sunton_4827s043"));

    // JC1060P470: chip original (ES) y chip rev v3 son entornos distintos y sus binarios NO son
    // intercambiables (uno no arranca en el chip del otro): ninguna placa puede escoger el del otro.
    TEST_ASSERT_TRUE(fw_asset_matches("deye_monitor_guition_jc1060p470_v4.4.0.bin", "guition_jc1060p470"));
    TEST_ASSERT_TRUE(fw_asset_matches("deye_monitor_guition_jc1060p470_r3_v4.4.0.bin", "guition_jc1060p470_r3"));
    TEST_ASSERT_FALSE(fw_asset_matches("deye_monitor_guition_jc1060p470_r3_v4.4.0.bin", "guition_jc1060p470"));
    TEST_ASSERT_FALSE(fw_asset_matches("deye_monitor_guition_jc1060p470_v4.4.0.bin", "guition_jc1060p470_r3"));
}

void test_fw_parse_release_picks_this_board() {
    FwRelease r;
    TEST_ASSERT_TRUE(fw_parse_release(RELEASE_JSON, "sunton_4827s043", r));
    TEST_ASSERT_TRUE(r.valid);
    TEST_ASSERT_EQUAL_STRING("v3.6.0", r.tag);
    TEST_ASSERT_EQUAL_STRING("https://github.com/lrlopez/deye-monitor/releases/tag/v3.6.0", r.html_url);
    TEST_ASSERT_EQUAL_STRING("deye_monitor_sunton_4827s043_v3.6.0.bin", r.asset_name);
    TEST_ASSERT_EQUAL_STRING(
        "https://github.com/lrlopez/deye-monitor/releases/download/v3.6.0/deye_monitor_sunton_4827s043_v3.6.0.bin",
        r.asset_url);
    TEST_ASSERT_EQUAL_UINT32(1869584, r.asset_size);
    TEST_ASSERT_TRUE(r.has_digest);
    // El digest llega en mayúsculas en este caso: se normaliza a minúsculas
    TEST_ASSERT_EQUAL_STRING("d698af512717a7925932e4333bc8d3bcda25a7d593b560936d9eac37d024ad9f", r.sha256);

    TEST_ASSERT_TRUE(fw_parse_release(RELEASE_JSON, "guition_jc4880p443c", r));
    TEST_ASSERT_EQUAL_UINT32(2274368, r.asset_size);
    TEST_ASSERT_EQUAL_STRING("3561b838828051e48d8d6bdc6ff7b2f4b136df0dabe52712f6dbc69f8d51b2b9", r.sha256);
}

void test_fw_parse_release_errors() {
    FwRelease r;
    TEST_ASSERT_FALSE(fw_parse_release(RELEASE_JSON, "placa_inexistente", r));
    TEST_ASSERT_FALSE(r.valid);
    TEST_ASSERT_TRUE(strlen(r.error) > 0);
    TEST_ASSERT_FALSE(fw_parse_release(RELEASE_JSON, "", r));                  // placa desconocida
    TEST_ASSERT_FALSE(fw_parse_release("esto no es json", "sunton_4827s043", r));
    TEST_ASSERT_FALSE(fw_parse_release("{}", "sunton_4827s043", r));           // sin tag_name
    TEST_ASSERT_FALSE(fw_parse_release(
        R"({"tag_name":"v9.9.9","draft":true,"assets":[]})", "sunton_4827s043", r));
}

void test_fw_parse_release_without_digest_and_insecure_url() {
    FwRelease r;
    // Releases antiguas no traen "digest": válido, pero sin hash que comprobar
    TEST_ASSERT_TRUE(fw_parse_release(
        R"({"tag_name":"v3.0.0","assets":[{"name":"deye_monitor_sunton_4827s043_v3.0.0.bin","size":100,
            "browser_download_url":"https://github.com/x/y/releases/download/v3.0.0/deye_monitor_sunton_4827s043_v3.0.0.bin"}]})",
        "sunton_4827s043", r));
    TEST_ASSERT_FALSE(r.has_digest);
    // Digest mal formado: se ignora, no se acepta a medias
    TEST_ASSERT_TRUE(fw_parse_release(
        R"({"tag_name":"v3.0.0","assets":[{"name":"deye_monitor_sunton_4827s043_v3.0.0.bin","size":100,"digest":"sha256:1234",
            "browser_download_url":"https://github.com/a.bin"}]})", "sunton_4827s043", r));
    TEST_ASSERT_FALSE(r.has_digest);
    // Nunca se descarga firmware por HTTP plano
    TEST_ASSERT_FALSE(fw_parse_release(
        R"({"tag_name":"v3.0.0","assets":[{"name":"deye_monitor_sunton_4827s043_v3.0.0.bin","size":100,
            "browser_download_url":"http://github.com/a.bin"}]})", "sunton_4827s043", r));
    // Tamaño 0: no se intenta
    TEST_ASSERT_FALSE(fw_parse_release(
        R"({"tag_name":"v3.0.0","assets":[{"name":"deye_monitor_sunton_4827s043_v3.0.0.bin","size":0,
            "browser_download_url":"https://github.com/a.bin"}]})", "sunton_4827s043", r));
}

void test_fw_sha256_and_magic() {
    // SHA-256 de la cadena vacía
    const uint8_t empty[32] = {0xe3,0xb0,0xc4,0x42,0x98,0xfc,0x1c,0x14,0x9a,0xfb,0xf4,0xc8,0x99,0x6f,0xb9,0x24,
                               0x27,0xae,0x41,0xe4,0x64,0x9b,0x93,0x4c,0xa4,0x95,0x99,0x1b,0x78,0x52,0xb8,0x55};
    TEST_ASSERT_TRUE(fw_sha256_equals_hex(empty, "e3b0c44298fc1c149afbf4c8996fb92427ae41e4649b934ca495991b7852b855"));
    TEST_ASSERT_TRUE(fw_sha256_equals_hex(empty, "E3B0C44298FC1C149AFBF4C8996FB92427AE41E4649B934CA495991B7852B855"));
    TEST_ASSERT_FALSE(fw_sha256_equals_hex(empty, "e3b0c44298fc1c149afbf4c8996fb92427ae41e4649b934ca495991b7852b856")); // 1 nibble
    TEST_ASSERT_FALSE(fw_sha256_equals_hex(empty, "e3b0"));
    TEST_ASSERT_FALSE(fw_sha256_equals_hex(empty, nullptr));
    const uint8_t good[1] = {0xE9}, bad[1] = {0x7F};
    TEST_ASSERT_TRUE(fw_looks_like_esp_image(good, 1));
    TEST_ASSERT_FALSE(fw_looks_like_esp_image(bad, 1));
    TEST_ASSERT_FALSE(fw_looks_like_esp_image(good, 0));
}

// ── DEYE-57: validadores de los campos de configuración ──────────────────
void test_validate_logger_ip_and_serial() {
    TEST_ASSERT_TRUE(valid_logger_ip("192.168.1.50"));
    TEST_ASSERT_FALSE(valid_logger_ip("192.168.1"));
    TEST_ASSERT_FALSE(valid_logger_ip("192.168.1.300"));
    TEST_ASSERT_FALSE(valid_logger_ip(""));
    TEST_ASSERT_FALSE(valid_logger_ip("192.168.1.x"));

    TEST_ASSERT_TRUE(valid_logger_serial("2712345678"));
    TEST_ASSERT_TRUE(valid_logger_serial("1"));
    TEST_ASSERT_TRUE(valid_logger_serial("4294967295"));       // máximo de uint32
    TEST_ASSERT_FALSE(valid_logger_serial("4294967296"));      // desborda
    TEST_ASSERT_FALSE(valid_logger_serial("0"));
    TEST_ASSERT_FALSE(valid_logger_serial(""));
    TEST_ASSERT_FALSE(valid_logger_serial("12ab"));
    TEST_ASSERT_FALSE(valid_logger_serial("12345678901"));     // 11 dígitos
}

void test_validate_capacity() {
    TEST_ASSERT_TRUE(valid_capacity("6000"));
    TEST_ASSERT_TRUE(valid_capacity("1"));
    TEST_ASSERT_TRUE(valid_capacity("65535"));
    TEST_ASSERT_FALSE(valid_capacity("65536"));
    TEST_ASSERT_FALSE(valid_capacity("0"));
    TEST_ASSERT_FALSE(valid_capacity(""));
    TEST_ASSERT_FALSE(valid_capacity("-5"));
    TEST_ASSERT_FALSE(valid_capacity("6e3"));
}

void test_validate_passwords() {
    TEST_ASSERT_TRUE(valid_wifi_pass(""));                      // red abierta
    TEST_ASSERT_FALSE(valid_wifi_pass("1234567"));              // WPA2 exige 8
    TEST_ASSERT_TRUE(valid_wifi_pass("12345678"));
    TEST_ASSERT_TRUE(valid_wifi_pass("abcdefghijklmnopqrstuvwxyzabcdefghijklmnopqrstuvwxyzabcdefghijk")); // 63
    TEST_ASSERT_FALSE(valid_wifi_pass("abcdefghijklmnopqrstuvwxyzabcdefghijklmnopqrstuvwxyzabcdefghijkl")); // 64
    TEST_ASSERT_TRUE(valid_admin_pass(""));                     // vacío = no cambiar
    TEST_ASSERT_FALSE(valid_admin_pass("corta"));
    TEST_ASSERT_TRUE(valid_admin_pass("una-clave-larga"));
}

void test_validate_mdns() {
    TEST_ASSERT_TRUE(valid_mdns(""));
    TEST_ASSERT_TRUE(valid_mdns("inversor"));
    TEST_ASSERT_TRUE(valid_mdns("Mi-Inversor2"));
    TEST_ASSERT_FALSE(valid_mdns("-inversor"));
    TEST_ASSERT_FALSE(valid_mdns("inversor-"));
    TEST_ASSERT_FALSE(valid_mdns("mi inversor"));
    TEST_ASSERT_FALSE(valid_mdns("inversor_1"));
    TEST_ASSERT_FALSE(valid_mdns("0123456789012345678901234567890123"));   // 34 > 31
}

void test_validate_telegram() {
    TEST_ASSERT_TRUE(valid_tg_token(""));
    TEST_ASSERT_TRUE(valid_tg_token("123456789:AAHdqTcvCH1vGWJxfSeofSAs0K5PALDsaw"));
    TEST_ASSERT_FALSE(valid_tg_token("123456789"));                      // sin ':'
    TEST_ASSERT_FALSE(valid_tg_token(":AAHdqTcvCH1vGWJxfSeofSAs0K5PALDsaw"));
    TEST_ASSERT_FALSE(valid_tg_token("12ab:AAHdqTcvCH1vGWJxfSeofSAs0K5PALDsaw"));
    TEST_ASSERT_FALSE(valid_tg_token("123456789:corto"));
    TEST_ASSERT_FALSE(valid_tg_token("123456789:AAHdqTcvCH1vGWJxfSeofSAs0K5PALD saw"));  // espacio

    TEST_ASSERT_TRUE(valid_tg_chat(""));
    TEST_ASSERT_TRUE(valid_tg_chat("123456789"));
    TEST_ASSERT_TRUE(valid_tg_chat("-100123456789"));
    TEST_ASSERT_FALSE(valid_tg_chat("-"));
    TEST_ASSERT_FALSE(valid_tg_chat("12a"));
    TEST_ASSERT_FALSE(valid_tg_chat("--1"));
}

// ── DEYE-46: espacio libre en flash ───────────────────────────────────────
void test_fs_free_percent() {
    TEST_ASSERT_EQUAL_UINT8(100, FsSpaceMonitor::freePercent(8000, 0));
    TEST_ASSERT_EQUAL_UINT8(50,  FsSpaceMonitor::freePercent(8000, 4000));
    TEST_ASSERT_EQUAL_UINT8(9,   FsSpaceMonitor::freePercent(1000, 910));    // 9 % (trunca)
    TEST_ASSERT_EQUAL_UINT8(0,   FsSpaceMonitor::freePercent(1000, 1000));
    TEST_ASSERT_EQUAL_UINT8(0,   FsSpaceMonitor::freePercent(1000, 5000));   // usado > total: no desborda
    TEST_ASSERT_EQUAL_UINT8(0,   FsSpaceMonitor::freePercent(0, 0));
}

void test_fs_warns_once_then_rearms_with_hysteresis() {
    FsSpaceMonitor m;
    const uint64_t T = 8ULL * 1024 * 1024;
    TEST_ASSERT_EQUAL(FsSpaceMonitor::Event::NONE, m.update(T, T / 2));          // 50 % libre
    TEST_ASSERT_EQUAL(FsSpaceMonitor::Event::NONE, m.update(T, T * 90 / 100));   // 10 % libre: aún no (< 10)
    TEST_ASSERT_EQUAL(FsSpaceMonitor::Event::LOW_SPACE, m.update(T, T * 95 / 100)); // 5 %
    TEST_ASSERT_EQUAL(FsSpaceMonitor::Event::NONE, m.update(T, T * 96 / 100));   // sin repetir
    TEST_ASSERT_EQUAL(FsSpaceMonitor::Event::NONE, m.update(T, T * 88 / 100));   // 12 %: entre 10 y 15, sigue desarmado
    TEST_ASSERT_TRUE(m.warned);
    TEST_ASSERT_EQUAL(FsSpaceMonitor::Event::NONE, m.update(T, T * 80 / 100));   // 20 %: se rearma
    TEST_ASSERT_FALSE(m.warned);
    TEST_ASSERT_EQUAL(FsSpaceMonitor::Event::LOW_SPACE, m.update(T, T * 97 / 100)); // vuelve a avisar
}

void test_fs_unmounted_never_warns() {
    FsSpaceMonitor m;
    TEST_ASSERT_EQUAL(FsSpaceMonitor::Event::NONE, m.update(0, 0));
    TEST_ASSERT_FALSE(m.warned);
}

// ── DEYE-08: backoff del datalogger ───────────────────────────────────────
void test_logger_backoff_schedule() {
    LoggerFailMonitor l;
    TEST_ASSERT_EQUAL_UINT32(5000, l.nextDelayMs(5000, 60000));      // sin fallos
    for (int i = 0; i < 5; i++) l.onFailure();
    TEST_ASSERT_EQUAL_UINT32(5000, l.nextDelayMs(5000, 60000));      // hasta el umbral: intervalo normal
    l.onFailure();
    TEST_ASSERT_EQUAL_UINT32(10000, l.nextDelayMs(5000, 60000));     // 6º fallo
    l.onFailure();
    TEST_ASSERT_EQUAL_UINT32(20000, l.nextDelayMs(5000, 60000));
    l.onFailure();
    TEST_ASSERT_EQUAL_UINT32(40000, l.nextDelayMs(5000, 60000));
    l.onFailure();
    TEST_ASSERT_EQUAL_UINT32(60000, l.nextDelayMs(5000, 60000));     // tope
    for (int i = 0; i < 100000; i++) l.onFailure();                  // sin desbordar
    TEST_ASSERT_EQUAL_UINT32(60000, l.nextDelayMs(5000, 60000));
    l.onSuccess();
    TEST_ASSERT_EQUAL_UINT32(5000, l.nextDelayMs(5000, 60000));      // vuelve al ritmo normal
}

void test_logger_notification_unchanged_by_backoff() {
    // El aviso sigue saltando en el 5º fallo (los 4 primeros usan 5 s: ~25 s)
    LoggerFailMonitor l;
    for (int i = 0; i < 4; i++) {
        TEST_ASSERT_FALSE(l.onFailure());
        TEST_ASSERT_EQUAL_UINT32(5000, l.nextDelayMs(5000, 60000));
    }
    TEST_ASSERT_TRUE(l.onFailure());
}

// ── DEYE-01: DailyTracker ─────────────────────────────────────────────────
struct TestDaily { float pv_kwh, export_kwh, import_kwh, load_kwh; };
typedef DailyTracker<TestDaily> TestTracker;

void test_tracker_keeps_last_good_per_day() {
    TestTracker t;
    TEST_ASSERT_NULL(t.forDay(1000));
    t.onFetch({10, 1, 2, 8}, 1000, false);
    t.onFetch({12, 1, 3, 9}, 1000, false);
    TEST_ASSERT_NOT_NULL(t.forDay(1000));
    TEST_ASSERT_EQUAL_FLOAT(12, t.forDay(1000)->pv_kwh);
    TEST_ASSERT_NULL(t.forDay(2000));
}

void test_tracker_rolls_over_and_keeps_yesterday() {
    TestTracker t;
    t.onFetch({20, 5, 3, 15}, 1000, false);   // lectura final de ayer
    t.onFetch({0, 0, 0, 0.1f}, 2000, false);  // primera de hoy (contadores reiniciados)
    TEST_ASSERT_EQUAL_FLOAT(20, t.forDay(1000)->pv_kwh);   // ayer intacto -> se puede cerrar
    TEST_ASSERT_EQUAL_FLOAT(0,  t.forDay(2000)->pv_kwh);
}

void test_tracker_rejects_early_counter_reset_before_midnight() {
    // El reloj del inversor va adelantado: pone los contadores a cero antes de
    // nuestra medianoche. En la ventana final del día esa lectura se descarta.
    TestTracker t;
    t.onFetch({20, 5, 3, 15}, 1000, true);
    TEST_ASSERT_FALSE(t.onFetch({0, 0, 0, 0}, 1000, true));
    TEST_ASSERT_EQUAL_FLOAT(20, t.forDay(1000)->pv_kwh);
    TEST_ASSERT_EQUAL_FLOAT(5,  t.forDay(1000)->export_kwh);
}

void test_tracker_accepts_decrease_outside_window_and_after_midnight() {
    TestTracker t;
    t.onFetch({20, 5, 3, 15}, 1000, false);
    // Fuera de la ventana final un descenso es válido (p.ej. reinicio del inversor)
    TEST_ASSERT_TRUE(t.onFetch({1, 0, 0, 0.5f}, 1000, false));
    TEST_ASSERT_EQUAL_FLOAT(1, t.forDay(1000)->pv_kwh);
    // Reinicio TARDÍO: ya es el día nuevo (dep distinto) y llegan ceros: se acepta
    TestTracker u;
    u.onFetch({20, 5, 3, 15}, 1000, true);
    TEST_ASSERT_TRUE(u.onFetch({20, 5, 3, 15}, 2000, false));   // aún con totales de ayer
    TEST_ASSERT_TRUE(u.onFetch({0, 0, 0, 0}, 2000, false));     // ya reiniciado: no se congela
    TEST_ASSERT_EQUAL_FLOAT(0, u.forDay(2000)->pv_kwh);
    TEST_ASSERT_EQUAL_FLOAT(20, u.forDay(1000)->pv_kwh);
}

void test_tracker_ignores_rounding_noise() {
    TestTracker t;
    t.onFetch({10.0f, 1, 1, 5}, 1000, true);
    TEST_ASSERT_TRUE(t.onFetch({9.97f, 1, 1, 5}, 1000, true));   // < EPS: ruido, no un reinicio
}

// ── DEYE-04: búsqueda en el anillo sobre la copia de epochs ───────────────
void test_ring_lower_bound_no_wrap_and_wrapped() {
    const uint32_t CAP = 6;
    RingState r(CAP);
    uint32_t eps[CAP] = {};
    // Sin vueltas: epochs 100,200,300,400
    for (uint32_t v = 1; v <= 4; v++) { eps[r.nextWritePhys()] = v * 100; r.commitPush(); }
    TEST_ASSERT_EQUAL_UINT32(0, ring_lower_bound(r, eps, 50));
    TEST_ASSERT_EQUAL_UINT32(0, ring_lower_bound(r, eps, 100));
    TEST_ASSERT_EQUAL_UINT32(2, ring_lower_bound(r, eps, 250));
    TEST_ASSERT_EQUAL_UINT32(3, ring_lower_bound(r, eps, 400));
    TEST_ASSERT_EQUAL_UINT32(4, ring_lower_bound(r, eps, 401));   // todos menores -> count
    // Con vueltas: 100..400 + 500..900 (se pierden 100,200,300)
    for (uint32_t v = 5; v <= 9; v++) { eps[r.nextWritePhys()] = v * 100; r.commitPush(); }
    TEST_ASSERT_EQUAL_UINT32(6, r.count);
    TEST_ASSERT_EQUAL_UINT32(0, ring_lower_bound(r, eps, 1));      // el más antiguo es 400
    TEST_ASSERT_EQUAL_UINT32(0, ring_lower_bound(r, eps, 400));
    TEST_ASSERT_EQUAL_UINT32(1, ring_lower_bound(r, eps, 401));
    TEST_ASSERT_EQUAL_UINT32(4, ring_lower_bound(r, eps, 800));
    TEST_ASSERT_EQUAL_UINT32(5, ring_lower_bound(r, eps, 900));
    TEST_ASSERT_EQUAL_UINT32(6, ring_lower_bound(r, eps, 901));
}

void test_ring_lower_bound_empty() {
    RingState r(4);
    uint32_t eps[4] = {};
    TEST_ASSERT_EQUAL_UINT32(0, ring_lower_bound(r, eps, 123));
}

void test_ring_find_exact_from_end() {
    RingState r(4);
    uint32_t eps[4] = {};
    TEST_ASSERT_EQUAL_INT(-1, ring_find_exact_from_end(r, eps, 10));
    for (uint32_t v = 1; v <= 6; v++) { eps[r.nextWritePhys()] = v * 10; r.commitPush(); }
    // Quedan 30,40,50,60 en orden lógico 0..3
    TEST_ASSERT_EQUAL_INT(3, ring_find_exact_from_end(r, eps, 60));
    TEST_ASSERT_EQUAL_INT(0, ring_find_exact_from_end(r, eps, 30));
    TEST_ASSERT_EQUAL_INT(-1, ring_find_exact_from_end(r, eps, 20));   // ya sobrescrito
    TEST_ASSERT_EQUAL_INT(-1, ring_find_exact_from_end(r, eps, 35));
}

// ── Capacidad de la batería: manual o del inversor (registro 204) ───────────
void test_bat_cap_uses_inverter_when_valid() {
    BatCapacity c = bat_cap_effective(16000, true, 628, 512);   // 628 Ah × 51,2 V
    TEST_ASSERT_TRUE(c.from_inverter);
    TEST_ASSERT_EQUAL_UINT32(32153, c.wh);
    c = bat_cap_effective(16000, true, 314, 480);               // 314 Ah × 48,0 V
    TEST_ASSERT_EQUAL_UINT32(15072, c.wh);
}

void test_bat_cap_manual_when_not_wanted_or_unavailable() {
    BatCapacity c = bat_cap_effective(16000, false, 628, 512);   // el usuario prefiere la manual
    TEST_ASSERT_FALSE(c.from_inverter);
    TEST_ASSERT_EQUAL_UINT32(16000, c.wh);
    c = bat_cap_effective(16000, true, 0, 512);                  // aún sin leer
    TEST_ASSERT_FALSE(c.from_inverter);
    TEST_ASSERT_EQUAL_UINT32(16000, c.wh);
}

void test_bat_cap_ignores_implausible_values() {
    TEST_ASSERT_FALSE(bat_cap_effective(16000, true, 5, 512).from_inverter);       // < 10 Ah
    TEST_ASSERT_FALSE(bat_cap_effective(16000, true, 65535, 512).from_inverter);   // basura
    TEST_ASSERT_FALSE(bat_cap_effective(16000, true, 628, 50).from_inverter);      // tensión nominal absurda
    TEST_ASSERT_TRUE(bat_cap_ah_valid(10));
    TEST_ASSERT_TRUE(bat_cap_ah_valid(3000));
    TEST_ASSERT_FALSE(bat_cap_ah_valid(3001));
    TEST_ASSERT_TRUE(bat_vnom_dv_valid(BAT_VNOM_DV_DEF));
}

void test_battery_voltage_validator() {
    TEST_ASSERT_TRUE(valid_battery_voltage("51.2"));
    TEST_ASSERT_TRUE(valid_battery_voltage("48"));
    TEST_ASSERT_TRUE(valid_battery_voltage("10.0"));
    TEST_ASSERT_TRUE(valid_battery_voltage("100"));
    TEST_ASSERT_FALSE(valid_battery_voltage(""));
    TEST_ASSERT_FALSE(valid_battery_voltage("9.9"));
    TEST_ASSERT_FALSE(valid_battery_voltage("100.1"));
    TEST_ASSERT_FALSE(valid_battery_voltage("51.25"));    // más de un decimal
    TEST_ASSERT_FALSE(valid_battery_voltage("51.2.1"));
    TEST_ASSERT_FALSE(valid_battery_voltage(".5"));
    TEST_ASSERT_FALSE(valid_battery_voltage("5a"));
    TEST_ASSERT_EQUAL_UINT16(512, valid_battery_voltage_dv("51.2"));
    TEST_ASSERT_EQUAL_UINT16(480, valid_battery_voltage_dv("48"));
    TEST_ASSERT_EQUAL_UINT16(0, valid_battery_voltage_dv("x"));
}

// ── Configuración del inversor y programación horaria (inv_config.h) ──────
// Volcado real de los registros 204..293 de un SUN-6K-SG05 (204-279 del 2026-12-19, 280-293 del 2026-12-20)
static const uint16_t INV_DUMP[INV_CFG_COUNT] = {
    628, 4500, 10, 90, 0, 0, 40, 120, 0, 1, 0, 8, 990, 20, 50, 25, 4600, 5200, 4750, 240,     // 204-223
    1440, 4900, 30, 40, 4900, 30, 40, 0, 1, 0, 0, 0, 5100, 95, 5400, 100, 0, 0, 0, 1,         // 224-243
    2, 3500, 0, 1, 255, 0,                                                                    // 244-249
    0, 400, 800, 1200, 1600, 2200,  6000, 6000, 6000, 6000, 6000, 6000,                       // 250-261
    4900, 4900, 4900, 4900, 4900, 4900,  100, 90, 25, 25, 24, 100,  5, 5, 4, 4, 4, 5,         // 262-279
    0x2100, 0, 60, 0, 0, 0, 0, 2650, 1850, 5150, 4800, 0, 6000, 3500 };                        // 280-293 (2026-12-20)

static InvConfig inv_from_dump(int reg = -1, uint16_t val = 0) {
    uint16_t r[INV_CFG_COUNT];
    memcpy(r, INV_DUMP, sizeof r);
    if (reg >= 0) r[reg - INV_CFG_BASE] = val;
    InvConfig c; inv_config_parse(r, c);
    return c;
}

void test_inv_config_parse_real_dump() {
    const InvConfig c = inv_from_dump();
    TEST_ASSERT_TRUE(c.valid);
    TEST_ASSERT_EQUAL_UINT16(628, c.cap_ah);
    TEST_ASSERT_EQUAL_UINT16(40, c.max_charge_a);
    TEST_ASSERT_EQUAL_UINT16(120, c.max_discharge_a);
    TEST_ASSERT_EQUAL_UINT16(40, c.grid_charge_a);
    TEST_ASSERT_EQUAL_UINT8(20, c.soc_shutdown);
    TEST_ASSERT_EQUAL_UINT8(25, c.soc_low);
    TEST_ASSERT_EQUAL_UINT8(50, c.soc_restart);
    TEST_ASSERT_TRUE(c.grid_charge);
    TEST_ASSERT_EQUAL_UINT8(2, c.mode);
    TEST_ASSERT_TRUE(c.tou_enabled);
    static const uint8_t soc[6] = { 100, 90, 25, 25, 24, 100 };
    static const uint16_t st[6] = { 0, 240, 480, 720, 960, 1320 };
    static const bool grid[6]   = { true, true, false, false, false, true };
    for (int i = 0; i < 6; i++) {
        TEST_ASSERT_EQUAL_UINT16(st[i], c.slot[i].start_min);
        TEST_ASSERT_EQUAL_UINT8(soc[i], c.slot[i].soc);
        TEST_ASSERT_EQUAL_UINT16(6000, c.slot[i].power_w);
        TEST_ASSERT_TRUE(grid[i] == c.slot[i].grid_charge);
    }
}

void test_inv_config_rejects_impossible_values() {
    TEST_ASSERT_FALSE(inv_from_dump(252, 2500).valid);    // hora
    TEST_ASSERT_FALSE(inv_from_dump(252, 860).valid);     // minutos
    TEST_ASSERT_FALSE(inv_from_dump(270, 101).valid);     // SOC del tramo
    TEST_ASSERT_FALSE(inv_from_dump(217, 4600).valid);    // SOC de apagado
    TEST_ASSERT_FALSE(inv_from_dump(244, 7).valid);       // modo
    TEST_ASSERT_FALSE(inv_from_dump(204, 0).valid);       // capacidad
    uint16_t zero[INV_CFG_COUNT] = { 0 };
    InvConfig c;
    TEST_ASSERT_FALSE(inv_config_parse(zero, c));
}

void test_inv_tou_days() {
    const InvConfig all = inv_from_dump();
    for (int d = 0; d < 7; d++) TEST_ASSERT_TRUE(inv_tou_day_on(all, d));
    // Leído del inversor real tras desmarcar lunes y miércoles: 245
    const InvConfig c = inv_from_dump(248, 245);
    TEST_ASSERT_TRUE(c.tou_enabled);
    static const bool on[7] = { true, false, true, false, true, true, true };   // domingo..sábado
    for (int d = 0; d < 7; d++) TEST_ASSERT_TRUE(on[d] == inv_tou_day_on(c, d));
    TEST_ASSERT_EQUAL_INT(-1, inv_tou_active(c, 1, 600));
    TEST_ASSERT_EQUAL_INT(2,  inv_tou_active(c, 2, 600));
    // Programación apagada (bit 0)
    TEST_ASSERT_EQUAL_INT(-1, inv_tou_active(inv_from_dump(248, 254), 2, 600));
}

void test_inv_tou_active_slot() {
    const InvConfig c = inv_from_dump();
    TEST_ASSERT_EQUAL_INT(0, inv_tou_active(c, 5, 0));
    TEST_ASSERT_EQUAL_INT(0, inv_tou_active(c, 5, 239));
    TEST_ASSERT_EQUAL_INT(1, inv_tou_active(c, 5, 240));
    TEST_ASSERT_EQUAL_INT(3, inv_tou_active(c, 5, 14 * 60 + 11));
    TEST_ASSERT_EQUAL_INT(5, inv_tou_active(c, 5, 1439));
    char b[16];
    inv_tou_range(c, 3, b, sizeof b); TEST_ASSERT_EQUAL_STRING("12:00-16:00", b);
    inv_tou_range(c, 5, b, sizeof b); TEST_ASSERT_EQUAL_STRING("22:00-24:00", b);
    // El primer tramo no empieza a medianoche: el último la cruza
    const InvConfig w = inv_from_dump(250, 130);
    TEST_ASSERT_EQUAL_INT(5, inv_tou_active(w, 5, 60));
    TEST_ASSERT_EQUAL_INT(0, inv_tou_active(w, 5, 90));
    TEST_ASSERT_EQUAL_INT(210, inv_tou_len_min(w, 5));
    // Tramo sin usar (misma hora que el siguiente): se salta
    const InvConfig z = inv_from_dump(252, 1200);
    TEST_ASSERT_EQUAL_INT(1, inv_tou_active(z, 5, 600));
    TEST_ASSERT_EQUAL_INT(3, inv_tou_active(z, 5, 720));
    // Los seis a la misma hora: un único tramo de todo el día
    InvConfig s = c;
    for (int i = 0; i < 6; i++) s.slot[i].start_min = 0;
    TEST_ASSERT_EQUAL_INT(0, inv_tou_active(s, 5, 600));
}

void test_inv_batt_limits() {
    const InvConfig c = inv_from_dump();
    BattLimits l = inv_batt_limits(c, 3, 60);             // 25 % sin carga de red
    TEST_ASSERT_EQUAL_UINT8(25, l.floor);
    TEST_ASSERT_EQUAL_UINT8(100, l.target);
    l = inv_batt_limits(c, 1, 60);                        // carga de red hasta el 90 %
    TEST_ASSERT_EQUAL_UINT8(90, l.target);
    TEST_ASSERT_EQUAL_UINT8(20, l.floor);                 // ya por debajo del objetivo: hasta el apagado
    l = inv_batt_limits(c, 1, 92);                        // objetivo superado: con sol sigue al 100 %
    TEST_ASSERT_EQUAL_UINT8(100, l.target);
    TEST_ASSERT_EQUAL_UINT8(90, l.floor);
    l = inv_batt_limits(inv_from_dump(232, 0), 1, 60);    // carga de red apagada en general
    TEST_ASSERT_EQUAL_UINT8(100, l.target);
    l = inv_batt_limits(c, -1, 60);                       // hoy no hay programación
    TEST_ASSERT_EQUAL_UINT8(20, l.floor);
    InvConfig none = InvConfig();                         // sin leer: como antes
    l = inv_batt_limits(none, -1, 60);
    TEST_ASSERT_EQUAL_UINT8(TUNE_BATT_MIN_SOC, l.floor);
    TEST_ASSERT_EQUAL_UINT8(100, l.target);
}

// ── Escritura de la configuración (inv_config.h + FC 16 en solarman_proto.h) ──
static InvConfig inv_dump_cfg() { InvConfig c; inv_config_parse(INV_DUMP, c); return c; }
#define INV_IX(n) ((n) - INV_CFG_BASE)

void test_inv_encode_roundtrip_keeps_raw_block() {
    // Sin cambios, el bloque codificado es idéntico al leído: bits desconocidos (bit 2 de 274-279),
    // capacidad, tensiones y registros sin usar incluidos. Nada que escribir.
    uint16_t out[INV_CFG_COUNT];
    TEST_ASSERT_TRUE(inv_config_encode(inv_dump_cfg(), INV_DUMP, out));
    TEST_ASSERT_EQUAL_UINT16_ARRAY(INV_DUMP, out, INV_CFG_COUNT);
    InvWriteBlock b[INV_MAX_WRITE_BLOCKS];
    TEST_ASSERT_EQUAL_INT(0, inv_config_plan(INV_DUMP, out, b, INV_MAX_WRITE_BLOCKS));
    // El volcado real es válido aunque el tramo 5 (24 %) quede por debajo de batería baja (25 %)
    TEST_ASSERT_EQUAL_INT(INV_CFG_OK, inv_config_validate(inv_dump_cfg()).err);
}

void test_inv_encode_one_slot_soc() {
    InvConfig c = inv_dump_cfg();
    c.slot[2].soc = 40;
    uint16_t out[INV_CFG_COUNT];
    TEST_ASSERT_TRUE(inv_config_encode(c, INV_DUMP, out));
    InvWriteBlock b[INV_MAX_WRITE_BLOCKS];
    TEST_ASSERT_EQUAL_INT(1, inv_config_plan(INV_DUMP, out, b, INV_MAX_WRITE_BLOCKS));
    TEST_ASSERT_EQUAL_UINT16(270, b[0].start);
    TEST_ASSERT_EQUAL_UINT16(1, b[0].count);
    TEST_ASSERT_EQUAL_UINT16(40, out[INV_IX(270)]);
}

void test_inv_plan_content_before_switches() {
    InvConfig c = inv_dump_cfg();
    c.mode = 0;                                  // 244 (interruptor)
    c.days = 0x1F;                               // 248: solo de lunes a viernes (interruptor)
    c.slot[0].power_w = 3000;                    // 256
    c.slot[1].power_w = 3000;                    // 257
    c.slot[0].grid_charge = false;               // 274: bit 0 a 0, el bit 2 se conserva
    c.max_charge_a = 60;                         // 210
    uint16_t out[INV_CFG_COUNT];
    TEST_ASSERT_TRUE(inv_config_encode(c, INV_DUMP, out));
    TEST_ASSERT_EQUAL_UINT16(4, out[INV_IX(274)]);
    TEST_ASSERT_EQUAL_UINT16(0x3F, out[INV_IX(248)]);
    InvWriteBlock b[INV_MAX_WRITE_BLOCKS];
    const int n = inv_config_plan(INV_DUMP, out, b, INV_MAX_WRITE_BLOCKS);
    TEST_ASSERT_EQUAL_INT(5, n);
    const uint16_t st[5] = { 210, 256, 274, 244, 248 };
    const uint16_t ct[5] = { 1, 2, 1, 1, 1 };
    for (int i = 0; i < 5; i++) {
        TEST_ASSERT_EQUAL_UINT16(st[i], b[i].start);
        TEST_ASSERT_EQUAL_UINT16(ct[i], b[i].count);
    }
    TEST_ASSERT_EQUAL_INT(-1, inv_config_plan(INV_DUMP, out, b, 4));   // no caben: no se escribe nada
}

void test_inv_work_mode_fields() {
    // Lo que muestra el panel (Work Mode, foto del 2026-12-19): Load First, venta máx. 3500 W, Solar Sell
    InvConfig c = inv_dump_cfg();
    TEST_ASSERT_EQUAL_UINT8(1, c.energy_pattern);
    TEST_ASSERT_EQUAL_UINT16(3500, c.max_sell_w);
    TEST_ASSERT_TRUE(c.solar_sell);
    TEST_ASSERT_TRUE(c.peak_shave);              // panel: Grid Peak Shaving marcado, 3500 W (280 = 0x2100)
    TEST_ASSERT_EQUAL_UINT16(3500, c.peak_shave_w);
    TEST_ASSERT_EQUAL_UINT8(30, c.grid_charge_soc);   // Battery Setting 2: Grid Charge, Start 30 %
    c.grid_charge_soc = 35;                      // 229 + 230 en un mismo bloque de contenido
    c.grid_charge_a = 30;
    {
        uint16_t o[INV_CFG_COUNT];
        TEST_ASSERT_TRUE(inv_config_encode(c, INV_DUMP, o));
        InvWriteBlock bb[INV_MAX_WRITE_BLOCKS];
        TEST_ASSERT_EQUAL_INT(1, inv_config_plan(INV_DUMP, o, bb, INV_MAX_WRITE_BLOCKS));
        TEST_ASSERT_EQUAL_UINT16(229, bb[0].start);
        TEST_ASSERT_EQUAL_UINT16(2, bb[0].count);
    }
    c = inv_dump_cfg();
    c.energy_pattern = 0;                        // 243 (interruptor)
    c.max_sell_w = 2000;                         // 245 (contenido)
    c.solar_sell = false;                        // 247 (interruptor)
    uint16_t out[INV_CFG_COUNT];
    TEST_ASSERT_TRUE(inv_config_encode(c, INV_DUMP, out));
    InvWriteBlock b[INV_MAX_WRITE_BLOCKS];
    TEST_ASSERT_EQUAL_INT(3, inv_config_plan(INV_DUMP, out, b, INV_MAX_WRITE_BLOCKS));
    TEST_ASSERT_EQUAL_UINT16(245, b[0].start);
    TEST_ASSERT_EQUAL_UINT16(243, b[1].start);
    TEST_ASSERT_EQUAL_UINT16(247, b[2].start);
    c = inv_dump_cfg(); c.max_sell_w = TUNE_INV_MAX_W + 1;
    TEST_ASSERT_EQUAL_INT(INV_CFG_ERR_RANGE, inv_config_validate(c).err);

    // Límite de importación: el bit 8 del 280 (interruptor, al final) sin tocar el resto, y el 293
    c = inv_dump_cfg(); c.peak_shave = false; c.peak_shave_w = 4000;
    TEST_ASSERT_TRUE(inv_config_encode(c, INV_DUMP, out));
    TEST_ASSERT_EQUAL_HEX16(0x2000, out[280 - INV_CFG_BASE]);
    TEST_ASSERT_EQUAL_UINT16(4000, out[293 - INV_CFG_BASE]);
    TEST_ASSERT_EQUAL_INT(2, inv_config_plan(INV_DUMP, out, b, INV_MAX_WRITE_BLOCKS));
    TEST_ASSERT_EQUAL_UINT16(293, b[0].start);
    TEST_ASSERT_EQUAL_UINT16(280, b[1].start);
    TEST_ASSERT_EQUAL_UINT32(INV_F_PEAK | INV_F_PEAK_W, inv_config_diff(inv_dump_cfg(), c));
    TEST_ASSERT_EQUAL_UINT32(INV_F_PEAK, inv_reg_field(280));
    {   // otro bit del 280 no se puede cambiar
        uint16_t bad[INV_CFG_COUNT]; memcpy(bad, INV_DUMP, sizeof bad);
        bad[280 - INV_CFG_BASE] = 0x2101;
        TEST_ASSERT_EQUAL_INT(-1, inv_config_plan(INV_DUMP, bad, b, INV_MAX_WRITE_BLOCKS));
    }
    c = inv_dump_cfg(); c.peak_shave_w = TUNE_INV_MIN_PEAK_W - 1;     // activado con un límite casi nulo
    TEST_ASSERT_EQUAL_UINT16(293, inv_config_validate(c).reg);
    c.peak_shave = false;                                            // desactivado: el valor da igual
    TEST_ASSERT_EQUAL_INT(INV_CFG_OK, inv_config_validate(c).err);
}

void test_inv_encode_keeps_2400_midnight() {
    uint16_t raw[INV_CFG_COUNT];
    memcpy(raw, INV_DUMP, sizeof raw);
    raw[INV_IX(250)] = 2400;                     // el inversor puede guardar la medianoche como 2400
    InvConfig c; TEST_ASSERT_TRUE(inv_config_parse(raw, c));
    uint16_t out[INV_CFG_COUNT];
    TEST_ASSERT_TRUE(inv_config_encode(c, raw, out));
    TEST_ASSERT_EQUAL_UINT16(2400, out[INV_IX(250)]);
    c.slot[1].start_min = 5 * 60 + 30;
    TEST_ASSERT_TRUE(inv_config_encode(c, raw, out));
    TEST_ASSERT_EQUAL_UINT16(530, out[INV_IX(251)]);
}

void test_inv_validate_rejects() {
    InvConfig c;
    c = inv_dump_cfg(); c.valid = false;
    TEST_ASSERT_EQUAL_INT(INV_CFG_ERR_NOT_VALID, inv_config_validate(c).err);
    c = inv_dump_cfg(); c.max_charge_a = TUNE_INV_MAX_BATT_A + 1;
    TEST_ASSERT_EQUAL_INT(INV_CFG_ERR_RANGE, inv_config_validate(c).err);
    TEST_ASSERT_EQUAL_UINT16(210, inv_config_validate(c).reg);
    c = inv_dump_cfg(); c.mode = 3;
    TEST_ASSERT_EQUAL_INT(INV_CFG_ERR_RANGE, inv_config_validate(c).err);
    c = inv_dump_cfg(); c.soc_shutdown = 2;
    TEST_ASSERT_EQUAL_INT(INV_CFG_ERR_RANGE, inv_config_validate(c).err);
    c = inv_dump_cfg(); c.soc_low = 60;          // batería baja por encima del reinicio (50)
    TEST_ASSERT_EQUAL_INT(INV_CFG_ERR_SOC_ORDER, inv_config_validate(c).err);
    c = inv_dump_cfg(); c.grid_charge_a = 50;    // más que la carga máxima (40)
    TEST_ASSERT_EQUAL_INT(INV_CFG_ERR_GRID_A, inv_config_validate(c).err);
    c = inv_dump_cfg(); c.slot[3].soc = 15;      // por debajo del apagado (20)
    TEST_ASSERT_EQUAL_INT(INV_CFG_ERR_SLOT_SOC, inv_config_validate(c).err);
    TEST_ASSERT_EQUAL_UINT16(271, inv_config_validate(c).reg);
    c = inv_dump_cfg(); c.slot[2].start_min = 1440;
    TEST_ASSERT_EQUAL_INT(INV_CFG_ERR_SLOT_TIME, inv_config_validate(c).err);
    c = inv_dump_cfg(); c.slot[4].power_w = TUNE_INV_MAX_W + 1;
    TEST_ASSERT_EQUAL_INT(INV_CFG_ERR_RANGE, inv_config_validate(c).err);
    // Orden de las horas: una sola vuelta por medianoche
    c = inv_dump_cfg(); c.slot[2].start_min = 100;   // 00:00 04:00 01:40 12:00 16:00 22:00
    TEST_ASSERT_EQUAL_INT(INV_CFG_ERR_SLOT_ORDER, inv_config_validate(c).err);
    c = inv_dump_cfg();                              // empieza a las 02:00 y cruza la medianoche: válido
    const uint16_t rot[6] = { 120, 240, 480, 720, 960, 60 };
    for (int i = 0; i < 6; i++) c.slot[i].start_min = rot[i];
    TEST_ASSERT_EQUAL_INT(INV_CFG_OK, inv_config_validate(c).err);
    for (int i = 0; i < 6; i++) c.slot[i].start_min = 300;   // todos iguales: un tramo de todo el día
    TEST_ASSERT_EQUAL_INT(INV_CFG_OK, inv_config_validate(c).err);
    uint16_t out[INV_CFG_COUNT];
    memset(out, 0xAB, sizeof out);
    c = inv_dump_cfg(); c.soc_low = 60;
    TEST_ASSERT_FALSE(inv_config_encode(c, INV_DUMP, out));
    TEST_ASSERT_EQUAL_UINT16(0xABAB, out[0]);       // si no valida, no toca la salida
}

void test_inv_plan_rejects_unsafe_targets() {
    uint16_t t[INV_CFG_COUNT];
    InvWriteBlock b[INV_MAX_WRITE_BLOCKS];
    memcpy(t, INV_DUMP, sizeof t); t[INV_IX(205)] = 4400;     // tensión: fuera de la lista blanca
    TEST_ASSERT_EQUAL_INT(-1, inv_config_plan(INV_DUMP, t, b, INV_MAX_WRITE_BLOCKS));
    memcpy(t, INV_DUMP, sizeof t); t[INV_IX(226)] = 40;       // % del generador: solo lectura
    TEST_ASSERT_EQUAL_INT(-1, inv_config_plan(INV_DUMP, t, b, INV_MAX_WRITE_BLOCKS));
    memcpy(t, INV_DUMP, sizeof t); t[INV_IX(274)] = 1;        // borraría el bit 2, que no se toca
    TEST_ASSERT_EQUAL_INT(-1, inv_config_plan(INV_DUMP, t, b, INV_MAX_WRITE_BLOCKS));
    memcpy(t, INV_DUMP, sizeof t); t[INV_IX(211)] = 200;      // por encima del techo
    TEST_ASSERT_EQUAL_INT(-1, inv_config_plan(INV_DUMP, t, b, INV_MAX_WRITE_BLOCKS));
    memcpy(t, INV_DUMP, sizeof t); t[INV_IX(252)] = 875;      // 08:75 no es una hora
    TEST_ASSERT_EQUAL_INT(-1, inv_config_plan(INV_DUMP, t, b, INV_MAX_WRITE_BLOCKS));
    memcpy(t, INV_DUMP, sizeof t); t[INV_IX(248)] = 0x1FF;    // bit 8 de la programación
    TEST_ASSERT_EQUAL_INT(-1, inv_config_plan(INV_DUMP, t, b, INV_MAX_WRITE_BLOCKS));
    memcpy(t, INV_DUMP, sizeof t); t[INV_IX(243)] = 2;        // patrón de energía inexistente
    TEST_ASSERT_EQUAL_INT(-1, inv_config_plan(INV_DUMP, t, b, INV_MAX_WRITE_BLOCKS));
}

void test_inv_mismatch_after_readback() {
    uint16_t t[INV_CFG_COUNT], rd[INV_CFG_COUNT];
    memcpy(t, INV_DUMP, sizeof t);
    memcpy(rd, INV_DUMP, sizeof rd);
    uint16_t first = 99;
    TEST_ASSERT_EQUAL_INT(0, inv_config_mismatch(t, rd, &first));
    TEST_ASSERT_EQUAL_UINT16(0, first);
    t[INV_IX(244)] = 0; t[INV_IX(269)] = 80;
    rd[INV_IX(207)] = 91;                        // cambia algo que DeyeRT no escribe: no cuenta
    TEST_ASSERT_EQUAL_INT(2, inv_config_mismatch(t, rd, &first));
    TEST_ASSERT_EQUAL_UINT16(244, first);
}

// Pantalla Control: solo se escriben los campos editados, sobre lo recién leído
void test_inv_merge_only_edited_fields() {
    const InvConfig cur = inv_dump_cfg();
    InvConfig edit = cur;
    edit.mode = 0; edit.max_charge_a = 60; edit.soc_low = 30;   // soc_low no se marca: no debe pasar
    const InvConfig m = inv_config_merge(cur, edit, INV_F_MODE | INV_F_CHG_A);
    TEST_ASSERT_EQUAL_UINT8(0, m.mode);
    TEST_ASSERT_EQUAL_UINT16(60, m.max_charge_a);
    TEST_ASSERT_EQUAL_UINT8(cur.soc_low, m.soc_low);
    TEST_ASSERT_EQUAL_UINT32(INV_F_MODE | INV_F_CHG_A, inv_config_diff(cur, m));

    // Lo cambiado desde el panel entretanto (soc_restart) se conserva: se fusiona con la lectura nueva
    InvConfig panel = cur; panel.soc_restart = 60;
    const InvConfig m2 = inv_config_merge(panel, edit, INV_F_MODE);
    TEST_ASSERT_EQUAL_UINT8(60, m2.soc_restart);
    TEST_ASSERT_EQUAL_UINT16(cur.max_charge_a, m2.max_charge_a);

    // El horario va entero en INV_F_TOU
    InvConfig tou = cur; tou.slot[3].soc = 50;
    TEST_ASSERT_EQUAL_UINT32(INV_F_TOU, inv_config_diff(cur, tou));
    TEST_ASSERT_EQUAL_UINT8(50, inv_config_merge(cur, tou, INV_F_TOU).slot[3].soc);
    TEST_ASSERT_EQUAL_UINT32(0, inv_config_diff(cur, inv_config_merge(cur, tou, INV_F_ALL & ~INV_F_TOU)));
}

void test_inv_merge_encode_plan() {
    // Del borrador a los bloques: solo el 244 (interruptor) y el 210
    const InvConfig cur = inv_dump_cfg();
    InvConfig edit = cur; edit.mode = 1; edit.max_charge_a = 60;
    uint16_t out[INV_CFG_COUNT];
    TEST_ASSERT_TRUE(inv_config_encode(inv_config_merge(cur, edit, INV_F_MODE | INV_F_CHG_A), INV_DUMP, out));
    InvWriteBlock b[INV_MAX_WRITE_BLOCKS];
    TEST_ASSERT_EQUAL_INT(2, inv_config_plan(INV_DUMP, out, b, INV_MAX_WRITE_BLOCKS));
    TEST_ASSERT_EQUAL_UINT16(210, b[0].start); TEST_ASSERT_EQUAL_UINT16(1, b[0].count);
    TEST_ASSERT_EQUAL_UINT16(244, b[1].start); TEST_ASSERT_EQUAL_UINT16(1, b[1].count);
}

void test_inv_reg_field() {
    TEST_ASSERT_EQUAL_UINT32(INV_F_MODE, inv_reg_field(244));
    TEST_ASSERT_EQUAL_UINT32(INV_F_SOC_LOW, inv_reg_field(219));
    TEST_ASSERT_EQUAL_UINT32(INV_F_SOC_RESTART, inv_reg_field(218));
    TEST_ASSERT_EQUAL_UINT32(INV_F_GRID_SOC, inv_reg_field(229));
    TEST_ASSERT_EQUAL_UINT32(INV_F_TOU, inv_reg_field(270));
    TEST_ASSERT_EQUAL_UINT32(0, inv_reg_field(204));
}

void test_inv_profile_blob() {
    const InvConfig c = inv_dump_cfg();
    InvProfile p = inv_profile_from(c, "Invierno", INV_G_BATT | INV_G_TOU, 1123366755u);
    uint8_t b[INV_PROF_BLOB + 4];
    TEST_ASSERT_EQUAL_INT(108, INV_PROF_BLOB);
    TEST_ASSERT_EQUAL_INT(104, INV_PROF_BLOB_V1);
    TEST_ASSERT_EQUAL_INT(0, inv_profile_encode(p, b, INV_PROF_BLOB - 1));
    TEST_ASSERT_EQUAL_INT(INV_PROF_BLOB, inv_profile_encode(p, b, sizeof b));
    InvProfile q;
    TEST_ASSERT_TRUE(inv_profile_decode(b, INV_PROF_BLOB, q));
    TEST_ASSERT_EQUAL_STRING("Invierno", q.name);
    TEST_ASSERT_EQUAL_UINT8(INV_G_BATT | INV_G_TOU, q.groups);
    TEST_ASSERT_EQUAL_UINT32(1123366755u, q.serial);
    TEST_ASSERT_EQUAL_UINT32(0, inv_config_diff(c, q.cfg));
    TEST_ASSERT_TRUE(inv_profile_matches(c, q));

    // Dañado (CRC), otra versión, tamaño equivocado
    b[40] ^= 1;  TEST_ASSERT_FALSE(inv_profile_decode(b, INV_PROF_BLOB, q)); b[40] ^= 1;
    b[0] = 3;    TEST_ASSERT_FALSE(inv_profile_decode(b, INV_PROF_BLOB, q)); b[0] = INV_PROF_VERSION;
    TEST_ASSERT_FALSE(inv_profile_decode(b, INV_PROF_BLOB - 1, q));
    TEST_ASSERT_TRUE(inv_profile_decode(b, INV_PROF_BLOB, q));

    // Solo cuentan los grupos del perfil
    InvConfig other = c; other.mode = (uint8_t)(c.mode == 2 ? 1 : 2);
    TEST_ASSERT_TRUE(inv_profile_matches(other, q));
    other.slot[2].soc = (uint8_t)(c.slot[2].soc == 50 ? 60 : 50);
    TEST_ASSERT_FALSE(inv_profile_matches(other, q));
    InvConfig none = c; none.valid = false;
    TEST_ASSERT_FALSE(inv_profile_matches(none, q));

    TEST_ASSERT_EQUAL_UINT32(INV_F_TOU, inv_group_fields(INV_G_TOU));
    TEST_ASSERT_EQUAL_UINT32(INV_F_ALL, inv_group_fields(INV_G_ALL));
    TEST_ASSERT_EQUAL_UINT32(0, inv_group_fields(INV_G_MODE) & inv_group_fields(INV_G_BATT));

    // v2 guarda el límite de importación en el grupo Modo
    InvProfile pm = inv_profile_from(c, "Modo", INV_G_MODE, 0);
    TEST_ASSERT_EQUAL_INT(INV_PROF_BLOB, inv_profile_encode(pm, b, sizeof b));
    TEST_ASSERT_TRUE(inv_profile_decode(b, INV_PROF_BLOB, q));
    TEST_ASSERT_TRUE(q.cfg.peak_shave);
    TEST_ASSERT_EQUAL_UINT16(3500, q.cfg.peak_shave_w);
    TEST_ASSERT_EQUAL_UINT32(inv_group_fields(INV_G_MODE), inv_profile_fields(q));
    // Un perfil v1 (de la 4.8/4.9) se sigue leyendo, sin el límite: ni lo aplica ni cuenta para «en uso»
    pm.missing = INV_F_PEAK | INV_F_PEAK_W;
    TEST_ASSERT_EQUAL_INT(INV_PROF_BLOB_V1, inv_profile_encode(pm, b, sizeof b));
    TEST_ASSERT_EQUAL_UINT8(1, b[0]);
    TEST_ASSERT_TRUE(inv_profile_decode(b, INV_PROF_BLOB_V1, q));
    TEST_ASSERT_EQUAL_UINT32(INV_F_PEAK | INV_F_PEAK_W, q.missing);
    TEST_ASSERT_EQUAL_UINT32(0, inv_profile_fields(q) & (INV_F_PEAK | INV_F_PEAK_W));
    InvConfig np = c; np.peak_shave = false;
    TEST_ASSERT_TRUE(inv_profile_matches(np, q));
    TEST_ASSERT_FALSE(inv_profile_decode(b, INV_PROF_BLOB, q));      // v1 con tamaño de v2

    // Nombre largo: se recorta sin partir un carácter UTF-8 («ñ» son 2 bytes)
    InvProfile l = inv_profile_from(c, "Mañana de invierno ñ", INV_G_MODE, 0);   // 21 bytes antes de la «ñ» final
    TEST_ASSERT_EQUAL_STRING("Mañana de invierno ", l.name);
    InvProfile m = inv_profile_from(c, "Noches de invierno ñx", INV_G_MODE, 0);  // la «ñ» quedaría a medias
    TEST_ASSERT_EQUAL_STRING("Noches de invierno ", m.name);

    char sum[160];
    inv_profile_summary(p, sum, sizeof sum);   // grupos Batería y Horario
    TEST_ASSERT_NOT_NULL(strstr(sum, "Batería "));
    TEST_ASSERT_NOT_NULL(strstr(sum, "Horario"));
    TEST_ASSERT_NULL(strstr(sum, "Zero export"));
}

void test_pin_lock() {
    TEST_ASSERT_TRUE(pin_format_ok("0420"));
    TEST_ASSERT_FALSE(pin_format_ok("042"));
    TEST_ASSERT_FALSE(pin_format_ok("04201"));
    TEST_ASSERT_FALSE(pin_format_ok("04a0"));
    TEST_ASSERT_FALSE(pin_format_ok(nullptr));

    PinLock l = PinLock();
    TEST_ASSERT_TRUE(pin_unlocked(l, "", 0));                 // sin PIN: siempre abierto
    TEST_ASSERT_FALSE(pin_unlocked(l, "1234", 0));

    const uint32_t T0 = 0xFFFFF000u;                           // cerca del desbordamiento de millis()
    TEST_ASSERT_EQUAL_INT(PIN_BAD, pin_try(l, "0000", "1234", T0, 1000, 3, 500));
    TEST_ASSERT_EQUAL_INT(PIN_OK,  pin_try(l, "1234", "1234", T0, 1000, 3, 500));
    TEST_ASSERT_TRUE(pin_unlocked(l, "1234", T0 + 999));
    TEST_ASSERT_FALSE(pin_unlocked(l, "1234", T0 + 1000));
    pin_relock(l);
    TEST_ASSERT_FALSE(pin_unlocked(l, "1234", T0 + 10));

    // Tres fallos: bloqueado 500 ms; ni el PIN bueno entra hasta entonces
    TEST_ASSERT_EQUAL_INT(PIN_BAD,    pin_try(l, "1111", "1234", T0, 1000, 3, 500));
    TEST_ASSERT_EQUAL_INT(PIN_BAD,    pin_try(l, "2222", "1234", T0, 1000, 3, 500));
    TEST_ASSERT_EQUAL_INT(PIN_LOCKED, pin_try(l, "3333", "1234", T0, 1000, 3, 500));
    TEST_ASSERT_EQUAL_INT(PIN_LOCKED, pin_try(l, "1234", "1234", T0 + 499, 1000, 3, 500));
    TEST_ASSERT_EQUAL_UINT32(1, pin_lock_left_ms(l, T0 + 499));
    // Segundo bloqueo: el doble
    const uint32_t T1 = T0 + 500;
    pin_try(l, "1111", "1234", T1, 1000, 3, 500); pin_try(l, "1111", "1234", T1, 1000, 3, 500);
    TEST_ASSERT_EQUAL_INT(PIN_LOCKED, pin_try(l, "1111", "1234", T1, 1000, 3, 500));
    TEST_ASSERT_EQUAL_UINT32(1000, pin_lock_left_ms(l, T1));
    TEST_ASSERT_EQUAL_INT(PIN_OK, pin_try(l, "1234", "1234", T1 + 1000, 1000, 3, 500));
    TEST_ASSERT_EQUAL_UINT8(0, l.locks);
}

void test_inv_profile_remote_helpers() {
    const InvConfig c = inv_dump_cfg();
    InvProfile p[INV_PROF_MAX];
    uint8_t ok[INV_PROF_MAX] = {};
    p[0] = inv_profile_from(c, "Invierno", INV_G_ALL, 0); ok[0] = 1;
    p[3] = inv_profile_from(c, "Noche barata", INV_G_TOU, 0); ok[3] = 1;
    TEST_ASSERT_EQUAL_INT(0, inv_profile_find(p, ok, "invierno"));
    TEST_ASSERT_EQUAL_INT(3, inv_profile_find(p, ok, "  NOCHE barata \n"));
    TEST_ASSERT_EQUAL_INT(3, inv_profile_find(p, ok, "4"));
    TEST_ASSERT_EQUAL_INT(-1, inv_profile_find(p, ok, "2"));
    TEST_ASSERT_EQUAL_INT(-1, inv_profile_find(p, ok, "Verano"));
    TEST_ASSERT_EQUAL_INT(-1, inv_profile_find(p, ok, ""));

    char b[512];
    TEST_ASSERT_EQUAL_INT(0, inv_config_changes_text(c, c, INV_F_ALL, b, sizeof b));
    TEST_ASSERT_EQUAL_STRING("", b);
    InvConfig t = c;
    t.max_charge_a = (uint16_t)(c.max_charge_a == 50 ? 60 : 50);
    t.slot[2].soc = (uint8_t)(c.slot[2].soc == 50 ? 60 : 50);
    t.mode = (uint8_t)(c.mode == 0 ? 1 : 0);
    TEST_ASSERT_EQUAL_INT(3, inv_config_changes_text(c, t, INV_F_ALL, b, sizeof b));
    TEST_ASSERT_NOT_NULL(strstr(b, "Carga m\xC3\xA1xima"));
    TEST_ASSERT_NOT_NULL(strstr(b, "Tramo 3"));
    // Solo los campos pedidos
    TEST_ASSERT_EQUAL_INT(1, inv_config_changes_text(c, t, INV_F_TOU, b, sizeof b));
    // Buffer pequeño: no se desborda
    char s[16];
    inv_config_changes_text(c, t, INV_F_ALL, s, sizeof s);
    TEST_ASSERT_TRUE(strlen(s) < sizeof s);
}

void test_inv_tou_helpers() {
    char b[24];
    inv_days_text(0x1F, b, sizeof b); TEST_ASSERT_EQUAL_STRING("L M X J V", b);
    inv_days_text(0x7F, b, sizeof b); TEST_ASSERT_EQUAL_STRING("Todos", b);
    inv_days_text(0x00, b, sizeof b); TEST_ASSERT_EQUAL_STRING("Ninguno", b);
    inv_days_text(0x60, b, sizeof b); TEST_ASSERT_EQUAL_STRING("S D", b);

    const InvConfig c = inv_dump_cfg();   // 0:00, 4:00, 8:00, 12:00, 16:00, 22:00
    int lo, hi;
    inv_tou_start_bounds(c, 0, lo, hi); TEST_ASSERT_EQUAL_INT(0, lo);    TEST_ASSERT_EQUAL_INT(240, hi);
    inv_tou_start_bounds(c, 2, lo, hi); TEST_ASSERT_EQUAL_INT(240, lo);  TEST_ASSERT_EQUAL_INT(720, hi);
    inv_tou_start_bounds(c, 5, lo, hi); TEST_ASSERT_EQUAL_INT(960, lo);  TEST_ASSERT_EQUAL_INT(1435, hi);
    InvConfig w = c; w.slot[3].start_min = 100;                            // horario leído ya desordenado
    inv_tou_start_bounds(w, 2, lo, hi); TEST_ASSERT_EQUAL_INT(0, lo);    TEST_ASSERT_EQUAL_INT(1435, hi);

    InvConfig t = c; t.days = 0x1F; t.slot[1].soc = 80; t.slot[1].start_min = 300;
    TEST_ASSERT_EQUAL_INT(2, inv_tou_changes(c, t));
    TEST_ASSERT_EQUAL_INT(0, inv_tou_changes(c, c));

    TEST_ASSERT_EQUAL_INT(1, inv_reg_slot(251));
    TEST_ASSERT_EQUAL_INT(1, inv_reg_slot(257));
    TEST_ASSERT_EQUAL_INT(5, inv_reg_slot(273));
    TEST_ASSERT_EQUAL_INT(-1, inv_reg_slot(263));
    TEST_ASSERT_EQUAL_INT(-1, inv_reg_slot(248));

    // Un tramo que empieza antes que el anterior (y no por la medianoche) se señala a él
    InvConfig o = c; o.slot[3].start_min = 300;   // 12:00 -> 05:00, entre 08:00 y 16:00
    const InvCfgCheck k = inv_config_validate(o);
    TEST_ASSERT_EQUAL_INT(INV_CFG_ERR_SLOT_ORDER, k.err);
    TEST_ASSERT_EQUAL_UINT16(253, k.reg);
}

void test_solarman_write_frame() {
    const uint16_t v = 2;
    uint8_t f[128];
    const int n = solarman_build_write_frame(f, 1, 0x12345678, 7, 244, 1, &v);
    TEST_ASSERT_EQUAL_INT(solarman_write_frame_len(1), n);
    TEST_ASSERT_EQUAL_INT(39, n);
    TEST_ASSERT_EQUAL_HEX8(0xA5, f[0]);
    TEST_ASSERT_EQUAL_HEX8(26, f[1]);            // payload: 15 + 11
    TEST_ASSERT_EQUAL_HEX8(0x78, f[7]);          // serie en little endian
    const uint8_t mb[11] = { 0x01, 0x10, 0x00, 0xF4, 0x00, 0x01, 0x02, 0x00, 0x02, 0x32, 0xE5 };
    TEST_ASSERT_EQUAL_HEX8_ARRAY(mb, &f[26], 11);
    uint8_t cs = 0;
    for (int j = 1; j < n - 2; j++) cs += f[j];
    TEST_ASSERT_EQUAL_HEX8(cs, f[n - 2]);
    TEST_ASSERT_EQUAL_HEX8(0x15, f[n - 1]);
    TEST_ASSERT_EQUAL_INT(0, solarman_build_write_frame(f, 1, 1, 0, 244, 0, &v));
    uint16_t many[SOLARMAN_WRITE_MAX_REGS + 1] = {};
    TEST_ASSERT_EQUAL_INT(0, solarman_build_write_frame(f, 1, 1, 0, 250, SOLARMAN_WRITE_MAX_REGS + 1, many));
}

static int write_resp(uint8_t* r, uint8_t fc, uint16_t start, uint16_t count) {
    memset(r, 0, 64);
    r[0] = 0xA5;
    uint8_t* mb = r + SOLARMAN_DATA_OFFSET - 3;
    mb[0] = 1; mb[1] = fc;
    mb[2] = start >> 8; mb[3] = start & 0xFF; mb[4] = count >> 8; mb[5] = count & 0xFF;
    const uint16_t crc = solarman_crc16(mb, 6);
    mb[6] = crc & 0xFF; mb[7] = crc >> 8;
    r[SOLARMAN_WRITE_RESP_LEN - 1] = 0x15;
    return SOLARMAN_WRITE_RESP_LEN;
}

void test_solarman_write_response() {
    uint8_t r[64];
    int n = write_resp(r, 0x10, 250, 12);
    TEST_ASSERT_EQUAL_INT((int)SolarmanParse::OK, (int)solarman_parse_write_response(r, n, 250, 12));
    TEST_ASSERT_EQUAL_INT((int)SolarmanParse::BAD_FRAME, (int)solarman_parse_write_response(r, n, 250, 11));
    TEST_ASSERT_EQUAL_INT((int)SolarmanParse::SHORT, (int)solarman_parse_write_response(r, n - 1, 250, 12));
    r[SOLARMAN_DATA_OFFSET + 3] ^= 0xFF;         // CRC
    TEST_ASSERT_EQUAL_INT((int)SolarmanParse::BAD_CRC, (int)solarman_parse_write_response(r, n, 250, 12));
    n = write_resp(r, 0x03, 250, 12);
    TEST_ASSERT_EQUAL_INT((int)SolarmanParse::BAD_FC, (int)solarman_parse_write_response(r, n, 250, 12));
    n = write_resp(r, 0x90, 250, 12);            // excepción Modbus de una escritura
    TEST_ASSERT_EQUAL_INT((int)SolarmanParse::EXCEPTION, (int)solarman_parse_write_response(r, n, 250, 12));
}

void test_battery_eta_with_limits() {
    BatteryEstimator est;
    BatteryEta e = est.update(60, 1000, 10000, 25, 100);  // 35 % de 10 kWh a 1 kW
    TEST_ASSERT_EQUAL_UINT16(210, e.minutes);
    TEST_ASSERT_EQUAL_UINT8(25, e.soc);
    TEST_ASSERT_FALSE(e.partial());
    est.reset();
    e = est.update(60, -2000, 10000, 20, 90);             // 30 % a 2 kW
    TEST_ASSERT_EQUAL_UINT16(90, e.minutes);
    TEST_ASSERT_TRUE(e.partial());
    const BatteryEta u = battery_eta_unpack(battery_eta_pack(e));
    TEST_ASSERT_TRUE(u.mode == BatteryEta::Mode::FULL);
    TEST_ASSERT_EQUAL_UINT8(90, u.soc);
    TEST_ASSERT_EQUAL_UINT16(90, u.minutes);
    est.reset();
    TEST_ASSERT_TRUE(est.update(90, -2000, 10000, 20, 90).mode == BatteryEta::Mode::NONE);
}

// ── Localidad y copia de la configuración ─────────────────────────────────
void test_wx_place_valid() {
    const char* buenos[] = {"", "Vigo, Pontevedra, España", "L'Hospitalet de Llobregat", "Donostia / San Sebastián", "東京", "A\xF0\x9F\x98\x80"};
    for (unsigned i = 0; i < sizeof(buenos) / sizeof(buenos[0]); i++) TEST_ASSERT_TRUE_MESSAGE(wx_place_valid(buenos[i]), buenos[i]);
    const char* malos[] = {"_kwp\": 5.5,\n  \"", "a\"b", "a\\b", "a\nb", "a\x7F", "Espa\xC3", "Espa\xF1" "a", "\x80", "\xC0\x80",
                           "\xE0\x80\x80", "\xED\xA0\x80", "\xF4\x90\x80\x80", "\xE6\x9D"};
    for (unsigned i = 0; i < sizeof(malos) / sizeof(malos[0]); i++) TEST_ASSERT_FALSE_MESSAGE(wx_place_valid(malos[i]), malos[i]);
    TEST_ASSERT_FALSE(wx_place_valid(nullptr));
}
void test_iv_has_control() {
    TEST_ASSERT_FALSE(iv_has_control("")); TEST_ASSERT_FALSE(iv_has_control(nullptr));
    TEST_ASSERT_FALSE(iv_has_control("cl\"ave\\ con ñ"));
    TEST_ASSERT_TRUE(iv_has_control("a\nb")); TEST_ASSERT_TRUE(iv_has_control("\x01")); TEST_ASSERT_TRUE(iv_has_control("a\x7F"));
}
// Como handle_config_export(): la cadena es de un objeto const que ya no existe al escribir el JSON. Se simula
// sobrescribiendo su memoria. Sin (const char*), ArduinoJson guarda solo el puntero.
void test_config_export_copies_const_strings() {
    struct Cfg { char place[48]; };
    static Cfg mem;
    JsonDocument doc;
    {
        strcpy(mem.place, "Vigo, Pontevedra");
        const Cfg& wc = mem;
        doc["mal"]  = wc.place;
        doc["bien"] = (const char*)wc.place;
    }
    strcpy(mem.place, "_kwp: 5.5");
    TEST_ASSERT_EQUAL_STRING("Vigo, Pontevedra", doc["bien"] | "");
    TEST_ASSERT_EQUAL_STRING_LEN("_kwp: 5.5", doc["mal"] | "", 9);   // si falla, la librería ya copia: sobra la conversión
}

// ── Descarga por trozos (fw_range.h) ──────────────────────────────────────
void test_fw_range_covers_whole_file() {
    const uint32_t size = 2873936, chunk = 16384;
    uint32_t done = 0; int n = 0;
    FwRange r;
    while (fw_next_range(done, size, chunk, r)) {
        TEST_ASSERT_EQUAL_UINT32(done, r.first);
        TEST_ASSERT_TRUE(r.last - r.first + 1 <= chunk);
        done = r.last + 1; n++;
    }
    TEST_ASSERT_EQUAL_UINT32(size, done);
    TEST_ASSERT_EQUAL(176, n);
    TEST_ASSERT_EQUAL_UINT32(size - 1, r.last);
}
void test_fw_range_limits() {
    FwRange r;
    TEST_ASSERT_FALSE(fw_next_range(0, 0, 16384, r));
    TEST_ASSERT_FALSE(fw_next_range(100, 100, 16384, r));
    TEST_ASSERT_FALSE(fw_next_range(0, 100, 0, r));               // 0 = sin trozos
    TEST_ASSERT_TRUE(fw_next_range(99, 100, 16384, r));
    TEST_ASSERT_EQUAL_UINT32(99, r.first); TEST_ASSERT_EQUAL_UINT32(99, r.last);
    TEST_ASSERT_TRUE(fw_next_range(0xFFFFFFF0u, 0xFFFFFFFFu, 16384, r));   // sin desbordar
    TEST_ASSERT_EQUAL_UINT32(0xFFFFFFFEu, r.last);
    char b[40];
    r.first = 16384; r.last = 32767;
    fw_range_header(r, b, sizeof(b));
    TEST_ASSERT_EQUAL_STRING("bytes=16384-32767", b);
}
void test_fw_content_range_parse() {
    FwContentRange c;
    TEST_ASSERT_TRUE(fw_parse_content_range("bytes 0-16383/2873936", c));
    TEST_ASSERT_EQUAL_UINT32(0, c.first); TEST_ASSERT_EQUAL_UINT32(16383, c.last); TEST_ASSERT_EQUAL_UINT32(2873936, c.total);
    TEST_ASSERT_TRUE(fw_parse_content_range(" Bytes  5-5/6 ", c));
    const char* malos[] = {"", "bytes", "bytes 0-1", "bytes */2873936", "bytes 0-1/*", "bytes 5-4/10", "bytes 0-10/10",
                           "bytes -1/10", "bytes 0-1/10x", "items 0-1/10", "bytes 0-4294967296/4294967297", "bytes0-1/10"};
    for (unsigned i = 0; i < sizeof(malos) / sizeof(malos[0]); i++)
        TEST_ASSERT_FALSE_MESSAGE(fw_parse_content_range(malos[i], c), malos[i]);
    TEST_ASSERT_FALSE(fw_parse_content_range(nullptr, c));
}
void test_fw_range_accept() {
    const FwRange req = {16384, 32767};
    const FwContentRange ok = {16384, 32767, 100000}, menos = {16384, 20000, 100000}, otro = {0, 16383, 100000},
                         mas = {16384, 40000, 100000}, tam = {16384, 32767, 99999};
    TEST_ASSERT_TRUE(fw_range_accept(req, ok, 100000, 16384));
    TEST_ASSERT_TRUE(fw_range_accept(req, ok, 100000, -1));
    TEST_ASSERT_TRUE(fw_range_accept(req, menos, 100000, 3617));
    TEST_ASSERT_FALSE(fw_range_accept(req, ok, 100000, 16383));
    TEST_ASSERT_FALSE(fw_range_accept(req, otro, 100000, 16384));
    TEST_ASSERT_FALSE(fw_range_accept(req, mas, 100000, 23617));
    TEST_ASSERT_FALSE(fw_range_accept(req, tam, 100000, 16384));
}

// Servidor simulado: cada petición consume un paso del guion
struct FakeSink { uint32_t n = 0; bool f = false; uint32_t written() const { return n; } bool failed() const { return f; } };
struct FakeHttp {
    std::string rango, resp; int len = 0; int gets = 0;
    const char* guion = ""; bool sin_cabecera = false;
    void addHeader(const char*, const char* v) { rango = v; }
    std::string header(const char*) const { return sin_cabecera ? "" : resp; }
    int getSize() const { return len; }
    char paso = '.';
    int GET() {
        gets++;
        paso = *guion ? *guion++ : '.';
        unsigned long a = 0, b = 0;
        sscanf(rango.c_str(), "bytes=%lu-%lu", &a, &b);
        char t[64]; snprintf(t, sizeof t, "bytes %lu-%lu/%d", a, b, paso == 't' ? 999 : 1000);
        resp = t; len = (int)(b - a + 1);
        return paso == 'x' ? -1 : paso == '3' ? 403 : paso == '2' ? 200 : 206;
    }
    int writeToStream(FakeSink* s) {
        if (paso == 'c') { s->n += len / 2; return -10; }      // corte a mitad del trozo
        if (paso == 'd') { s->f = true; return -10; }          // el destino lo rechaza
        s->n += len; return len;
    }
};
static FwRangeResult baja(FakeHttp& h, FakeSink& s, int& reab) {
    FakeHttp* p = &h; reab = 0;
    auto abrir = [&](uint32_t d) { fw_range_request(h, d, 1000, 100); return h.GET(); };
    const int code = abrir(0);
    return fw_range_download(p, code, 1000, 100, 5, s, abrir, [&](int, const FwRangeResult&) { reab++; });
}
void test_fw_range_download_ok_and_resume() {
    int reab;
    { FakeHttp h; FakeSink s; TEST_ASSERT_TRUE(baja(h, s, reab).fail == FwRangeFail::NONE);
      TEST_ASSERT_EQUAL_UINT32(1000, s.n); TEST_ASSERT_EQUAL(10, h.gets); TEST_ASSERT_EQUAL(0, reab); }
    { FakeHttp h; h.guion = "..c.3.x2t."; FakeSink s;          // corte, 403, sin red, 200 y otro tamaño, a mitad
      TEST_ASSERT_TRUE(baja(h, s, reab).fail == FwRangeFail::NONE); TEST_ASSERT_EQUAL_UINT32(1000, s.n); TEST_ASSERT_EQUAL(5, reab); }
}
void test_fw_range_download_failures() {
    int reab;
    { FakeHttp h; h.guion = "..xxxxxxxxxx"; FakeSink s; const FwRangeResult r = baja(h, s, reab);
      TEST_ASSERT_TRUE(r.fail == FwRangeFail::RED); TEST_ASSERT_EQUAL(-1, r.code); TEST_ASSERT_EQUAL(5, reab); TEST_ASSERT_EQUAL_UINT32(200, s.n); }
    { FakeHttp h; h.sin_cabecera = true; FakeSink s; const FwRangeResult r = baja(h, s, reab);   // el fallo del 2026-12-30
      TEST_ASSERT_TRUE(r.fail == FwRangeFail::RESPUESTA); TEST_ASSERT_EQUAL(0, reab); TEST_ASSERT_EQUAL_UINT32(0, s.n); }
    { FakeHttp h; h.guion = "3"; FakeSink s; const FwRangeResult r = baja(h, s, reab);
      TEST_ASSERT_TRUE(r.fail == FwRangeFail::HTTP); TEST_ASSERT_EQUAL(403, r.code); TEST_ASSERT_EQUAL(0, reab); }
    { FakeHttp h; h.guion = ".d"; FakeSink s; TEST_ASSERT_TRUE(baja(h, s, reab).fail == FwRangeFail::DESTINO); TEST_ASSERT_EQUAL(0, reab); }
}

int main(int, char**) {
    UNITY_BEGIN();
    RUN_TEST(test_inv_config_parse_real_dump);
    RUN_TEST(test_inv_config_rejects_impossible_values);
    RUN_TEST(test_inv_tou_days);
    RUN_TEST(test_inv_tou_active_slot);
    RUN_TEST(test_inv_batt_limits);
    RUN_TEST(test_inv_encode_roundtrip_keeps_raw_block);
    RUN_TEST(test_inv_encode_one_slot_soc);
    RUN_TEST(test_inv_plan_content_before_switches);
    RUN_TEST(test_inv_work_mode_fields);
    RUN_TEST(test_inv_encode_keeps_2400_midnight);
    RUN_TEST(test_inv_validate_rejects);
    RUN_TEST(test_inv_plan_rejects_unsafe_targets);
    RUN_TEST(test_inv_mismatch_after_readback);
    RUN_TEST(test_solarman_write_frame);
    RUN_TEST(test_solarman_write_response);
    RUN_TEST(test_inv_merge_only_edited_fields);
    RUN_TEST(test_inv_merge_encode_plan);
    RUN_TEST(test_inv_reg_field);
    RUN_TEST(test_inv_tou_helpers);
    RUN_TEST(test_inv_profile_blob);
    RUN_TEST(test_pin_lock);
    RUN_TEST(test_inv_profile_remote_helpers);
    RUN_TEST(test_battery_eta_with_limits);
    RUN_TEST(test_crc_known_vector);
    RUN_TEST(test_build_frame_layout);
    RUN_TEST(test_parse_ok_big_endian);
    RUN_TEST(test_parse_errors);
    RUN_TEST(test_frame_total_len_from_header);
    RUN_TEST(test_exception_detected_on_short_frame);
    RUN_TEST(test_ipv4_validation);
    RUN_TEST(test_discovery_reply_parse);
    RUN_TEST(test_scan_range);
    RUN_TEST(test_frame_serial);
    RUN_TEST(test_wifi_attempt_wrong_password);
    RUN_TEST(test_wifi_attempt_not_found_and_timeout);
    RUN_TEST(test_tg_send_outcome);
    RUN_TEST(test_tg_retry_limits);
    RUN_TEST(test_wifi_attempt_ignores_own_disconnect);
    RUN_TEST(test_daily_block_fits_buffer);
    RUN_TEST(test_fw_version_parse);
    RUN_TEST(test_fw_is_newer);
    RUN_TEST(test_tz_presets);
    RUN_TEST(test_energy_metrics);
    RUN_TEST(test_period_totals);
    RUN_TEST(test_sht4x);
    RUN_TEST(test_mqtt_payloads);
    RUN_TEST(test_mqtt_profile_select);
    RUN_TEST(test_weather_parse);
    RUN_TEST(test_weather_helpers);
    RUN_TEST(test_weather_tilted);
    RUN_TEST(test_weather_geo);
    RUN_TEST(test_temp_monitor);
    RUN_TEST(test_daily_report_due);
    RUN_TEST(test_battery_eta);
    RUN_TEST(test_battery_eta_format_and_pack);
    RUN_TEST(test_fw_model_marker_found_and_split);
    RUN_TEST(test_fw_model_marker_missing_counts_as_baseline);
    RUN_TEST(test_fw_model_allows_rule);
    RUN_TEST(test_fw_parse_release_list);
    RUN_TEST(test_fw_parse_release_list_errors_and_limit);
    RUN_TEST(test_fw_asset_matches);
    RUN_TEST(test_fw_parse_release_picks_this_board);
    RUN_TEST(test_fw_parse_release_errors);
    RUN_TEST(test_fw_parse_release_without_digest_and_insecure_url);
    RUN_TEST(test_fw_sha256_and_magic);
    RUN_TEST(test_validate_logger_ip_and_serial);
    RUN_TEST(test_validate_capacity);
    RUN_TEST(test_validate_passwords);
    RUN_TEST(test_validate_mdns);
    RUN_TEST(test_validate_telegram);
    RUN_TEST(test_fs_free_percent);
    RUN_TEST(test_fs_warns_once_then_rearms_with_hysteresis);
    RUN_TEST(test_fs_unmounted_never_warns);
    RUN_TEST(test_logger_backoff_schedule);
    RUN_TEST(test_logger_notification_unchanged_by_backoff);
    RUN_TEST(test_tracker_keeps_last_good_per_day);
    RUN_TEST(test_tracker_rolls_over_and_keeps_yesterday);
    RUN_TEST(test_tracker_rejects_early_counter_reset_before_midnight);
    RUN_TEST(test_tracker_accepts_decrease_outside_window_and_after_midnight);
    RUN_TEST(test_tracker_ignores_rounding_noise);
    RUN_TEST(test_ring_lower_bound_no_wrap_and_wrapped);
    RUN_TEST(test_ring_lower_bound_empty);
    RUN_TEST(test_ring_find_exact_from_end);
    RUN_TEST(test_slot_average_basic_and_rounding);
    RUN_TEST(test_slot_average_spike_is_smoothed);
    RUN_TEST(test_slot_average_clamp_and_reset);
    RUN_TEST(test_next_midnight_normal_day);
    RUN_TEST(test_next_midnight_spring_forward_is_23h);
    RUN_TEST(test_next_midnight_fall_back_is_25h);
    RUN_TEST(test_plus_days_crosses_dst);
    RUN_TEST(test_days_between_and_offset_across_dst);
    RUN_TEST(test_local_midnight_of_and_hour_start);
    RUN_TEST(test_data_age);
    RUN_TEST(test_ring_recover_tail);
    RUN_TEST(test_ring_fills_then_wraps);
    RUN_TEST(test_ring_logical_phys_roundtrip);
    RUN_TEST(test_ring_logical_order_matches_insertion);
    RUN_TEST(test_dayidx_append_find);
    RUN_TEST(test_dayidx_rejects_duplicates_and_clock_going_back);
    RUN_TEST(test_dayidx_evicts_oldest_when_full);
    RUN_TEST(test_ring_with_dayidx_survives_wrap);
    RUN_TEST(test_solar_start_needs_3_consecutive);
    RUN_TEST(test_solar_dip_resets_debounce);
    RUN_TEST(test_solar_stop_and_hysteresis);
    RUN_TEST(test_battery_warn_then_recover_with_hysteresis);
    RUN_TEST(test_battery_critical_path);
    RUN_TEST(test_battery_warn_to_critical_and_disabled_levels);
    RUN_TEST(test_battery_recovery_threshold_clamps_at_100);
    RUN_TEST(test_grid_no_outage_before_first_activity);
    RUN_TEST(test_grid_outage_after_12_zero_readings_and_restore);
    RUN_TEST(test_grid_blip_resets_debounce);
    RUN_TEST(test_logger_fail_notifies_once_until_success);
    RUN_TEST(test_logger_fail_not_marked_retries_at_wraparound_only);
    RUN_TEST(test_fw_env_marker_match_and_mismatch);
    RUN_TEST(test_fw_env_marker_split_across_chunks);
    RUN_TEST(test_fw_env_marker_missing_or_ignorable);
    RUN_TEST(test_fw_env_marker_resyncs_after_false_start);
    RUN_TEST(test_wx_place_valid);
    RUN_TEST(test_iv_has_control);
    RUN_TEST(test_config_export_copies_const_strings);
    RUN_TEST(test_fw_range_covers_whole_file);
    RUN_TEST(test_fw_range_limits);
    RUN_TEST(test_fw_content_range_parse);
    RUN_TEST(test_fw_range_accept);
    RUN_TEST(test_fw_range_download_ok_and_resume);
    RUN_TEST(test_fw_range_download_failures);
    RUN_TEST(test_bat_cap_uses_inverter_when_valid);
    RUN_TEST(test_bat_cap_manual_when_not_wanted_or_unavailable);
    RUN_TEST(test_bat_cap_ignores_implausible_values);
    RUN_TEST(test_battery_voltage_validator);
    return UNITY_END();
}
