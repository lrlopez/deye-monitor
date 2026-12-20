#include "solarman.h"
#include "solarman_proto.h"
#include "config.h"
#include "bat_capacity.h"
#include <string.h>

// CRC, construcción de frame y validación de respuesta: solarman_proto.h
uint16_t SolarmanClient::modbusCRC(const uint8_t* data, uint8_t len) {
    return solarman_crc16(data, len);
}

SolarmanClient::SolarmanClient(const char* ip, uint16_t port,
                               uint32_t loggerSerial, uint8_t unitId)
    : _ip(ip), _port(port), _serial(loggerSerial), _unitId(unitId), _seq(0) {}

int SolarmanClient::buildV5Frame(uint8_t* buf, uint16_t startReg, uint16_t count) {
    return solarman_build_frame(buf, _unitId, _serial, _seq++, startReg, count);
}

bool SolarmanClient::openConn(WiFiClient& client) {
    client.setTimeout((TUNE_LOGGER_TIMEOUT_MS + 999) / 1000);   // segundos — espera máxima al recibir datos
    if (!client.connect(_ip, _port, TUNE_LOGGER_TIMEOUT_MS)) {  // ms — timeout de conexión TCP
        APP_LOGW("Solarman", "Timeout conectando al datalogger");
        return false;
    }
    return true;
}

// ── Petición/respuesta sobre un socket abierto ────────────────────────────
bool SolarmanClient::exchange(WiFiClient& client, uint16_t startReg, uint16_t count,
                              uint16_t* values) {
    uint8_t frame[64];
    int frameLen = buildV5Frame(frame, startReg, count);
    client.write(frame, frameLen);

    const int DATA_OFFSET = SOLARMAN_DATA_OFFSET;
    const int expectedLen = solarman_expected_len(count);

    static_assert(28 + REG_DAILY_COUNT * 2 + 4 <= 256,
                  "resp[] demasiado pequeño para REG_DAILY_COUNT");
    static_assert(28 + INV_CFG_COUNT * 2 + 4 <= 256,
                  "resp[] demasiado pequeño para INV_CFG_COUNT");
    uint8_t resp[256];
    int received = 0;
    int target   = expectedLen;     // se reduce si la propia trama anuncia ser más corta
    uint32_t t0 = millis();
    while (received < target && (millis() - t0) < TUNE_LOGGER_TIMEOUT_MS) {
        int avail = client.available();
        if (avail > 0) {
            // Lectura por bloques (DEYE-07), nunca más allá de lo esperado
            int want = target - received;
            if (avail < want) want = avail;
            int n = client.read(resp + received, want);
            if (n > 0) received += n;

            // Excepción Modbus (FC 0x83...): abortar ya en vez de esperar al timeout
            if (solarman_frame_is_exception(resp, received)) break;
            int total = solarman_frame_total_len(resp, received);
            if (total > 0 && total < target) target = total;
        } else if (!client.connected()) {
            break;                  // el logger cerró el socket y no queda nada por leer
        } else {
            vTaskDelay(pdMS_TO_TICKS(2));
        }
    }

    switch (solarman_parse_response(resp, received, count, values)) {
    case SolarmanParse::OK: return true;
    case SolarmanParse::SHORT:
        APP_LOGW("Solarman", "Respuesta incompleta: %d/%d bytes", received, expectedLen);
        break;
    case SolarmanParse::BAD_FRAME:
        APP_LOGW("Solarman", "Frame V5 inválido");
        break;
    case SolarmanParse::BAD_FC:
        APP_LOGW("Solarman", "FC inesperado: 0x%02X", resp[DATA_OFFSET - 2]);
        break;
    case SolarmanParse::BAD_CRC:
        APP_LOGW("Solarman", "CRC Modbus inválido");
        break;
    case SolarmanParse::EXCEPTION:
        APP_LOGW("Solarman", "Excepción Modbus: FC=0x%02X", resp[DATA_OFFSET - 2]);
        break;
    }
    return false;
}

bool SolarmanClient::readRegisters(uint16_t startReg, uint16_t count, uint16_t* values) {
    WiFiClient client;
    if (!openConn(client)) return false;
    bool ok = exchange(client, startReg, count, values);
    client.stop();
    return ok;
}

// ── Decodificación ────────────────────────────────────────────────────────
void SolarmanClient::decodeEnergy(const uint16_t* regs, EnergyData& out) {
    out.pv1_power  = (int32_t)(uint16_t)regs[IDX_PV1_POWER];
    out.pv2_power  = (int32_t)(uint16_t)regs[IDX_PV2_POWER];
    out.pv_power   = out.pv1_power + out.pv2_power;
    out.batt_soc   = (int32_t)(uint16_t)regs[IDX_BATT_SOC];
    out.batt_power = (int32_t)(int16_t) regs[IDX_BATT_POWER];  // signed!
    out.load_power = (int32_t)(uint16_t)regs[IDX_LOAD_POWER];
    out.grid_power = (int32_t)(int16_t) regs[IDX_GRID_POWER];  // signed!
    const float bv = (uint16_t)regs[IDX_BATT_VOLTAGE] * 0.01f;
    out.batt_voltage_v = (bv >= 20.0f && bv <= 100.0f) ? bv : 0.0f;   // fuera de rango: registro no válido
    out.valid      = true;
}

void SolarmanClient::decodeDaily(const uint16_t* regs, DailyStats& out) {
    out.batt_charge_kwh    = regs[IDX_D_BATT_CHG]  * 0.1f;
    out.batt_discharge_kwh = regs[IDX_D_BATT_DIS]  * 0.1f;
    out.import_kwh         = regs[IDX_D_GRID_BUY]  * 0.1f;
    out.export_kwh         = regs[IDX_D_GRID_SELL] * 0.1f;
    out.load_kwh           = regs[IDX_D_LOAD]       * 0.1f;
    out.pv_kwh             = regs[IDX_D_PV]         * 0.1f;
    const float tc = ((int)(uint16_t)regs[IDX_D_TEMP_RAD] - 1000) * 0.1f;
    out.inv_temp_c = (tc >= -40.0f && tc <= 150.0f) ? tc : -999.0f;

    // Verificación por balance energético (solo log, no sobreescribe)
    // PV_calc = Load + Export − Import + BatCarga − BatDescarga
    float pv_calc = out.load_kwh + out.export_kwh - out.import_kwh
                  + out.batt_charge_kwh - out.batt_discharge_kwh;
    float delta = out.pv_kwh - pv_calc;
    if (fabsf(delta) > 0.5f)
        APP_LOGW("Daily", "balance: reg108=%.2f calc=%.2f diff=%.2f kWh",
                 out.pv_kwh, pv_calc, delta);

    out.valid = true;

    APP_LOGD("Daily", "PV:%.2f Exp:%.2f Imp:%.2f BatC:%.2f BatD:%.2f Load:%.2f kWh",
             out.pv_kwh, out.export_kwh, out.import_kwh,
             out.batt_charge_kwh, out.batt_discharge_kwh, out.load_kwh);
}

// ── API pública ───────────────────────────────────────────────────────────
bool SolarmanClient::fetchEnergyData(EnergyData& out) {
    uint16_t regs[REG_COUNT];

    if (!readRegisters(REG_BASE, REG_COUNT, regs)) {
        out.valid = false;
        return false;     // la causa ya se ha registrado en exchange()/openConn()
    }

    APP_LOGD("Solarman", "lectura instantánea ok");
    decodeEnergy(regs, out);
    return true;
}

bool SolarmanClient::fetchDailyStats(DailyStats& out) {
    uint16_t regs[REG_DAILY_COUNT];
    if (!readRegisters(REG_DAILY_BASE, REG_DAILY_COUNT, regs)) {
        out.valid = false;
        return false;
    }
    decodeDaily(regs, out);
    return true;
}

// ¿Toca leer la configuración del inversor en esta conexión?
bool SolarmanClient::configDue() {
    const bool     never   = (_cfg_try_ms == 0);
    const uint32_t elapsed = millis() - _cfg_try_ms;
    if (_cfg_req) {
        _cfg_req = false;
        if (never || elapsed >= TUNE_INV_CFG_MIN_GAP_MS) return true;
    }
    const uint32_t period = _cfg_fail >= 3 ? TUNE_INV_CFG_FAIL_MS
                          : !_cfg.valid    ? TUNE_INV_CFG_FIRST_MS : TUNE_INV_CFG_PERIOD_MS;
    return never || elapsed >= period;
}

// Registros 204..293 en una sola petición, que incluye la capacidad de la batería
void SolarmanClient::readConfig(WiFiClient& client) {
    _cfg_try_ms = millis() | 1;                       // |1: nunca 0, que significa «sin intentos»
    uint16_t regs[INV_CFG_COUNT];
    if (!exchange(client, INV_CFG_BASE, INV_CFG_COUNT, regs)) {
        if (_cfg_fail < 255) _cfg_fail++;
        readBattCap(client);                          // un modelo sin el bloque completo puede tener el 204
        return;
    }
    if (bat_cap_ah_valid(regs[0])) { _cap_ah = regs[0]; _cap_fail = 0; }
    InvConfig c;
    if (!inv_config_parse(regs, c)) {
        if (_cfg_fail < 255) _cfg_fail++;
        APP_LOGW("Solarman", "Configuración del inversor no reconocida (¿otro modelo?)");
        return;
    }
    if (!_cfg.valid)
        APP_LOGI("Solarman", "Configuración del inversor leída: %u Ah, modo %u, programación %s",
                 (unsigned)c.cap_ah, (unsigned)c.mode, c.tou_enabled ? "activada" : "desactivada");
    // Límite de importación (sin verificar): el valor en bruto, para compararlo con el panel del inversor
    if (!_cfg.valid || regs[280 - INV_CFG_BASE] != _cfg_raw[280 - INV_CFG_BASE] ||
        regs[293 - INV_CFG_BASE] != _cfg_raw[293 - INV_CFG_BASE])
        APP_LOGI("Solarman", "Grid Peak Shaving: reg 280 = 0x%04X, reg 293 = %u W",
                 (unsigned)regs[280 - INV_CFG_BASE], (unsigned)regs[293 - INV_CFG_BASE]);
    storeConfig(regs, c);
}

void SolarmanClient::storeConfig(const uint16_t* regs, const InvConfig& c) {
    memcpy(_cfg_raw, regs, sizeof(_cfg_raw));
    _cfg       = c;
    _cfg_fail  = 0;
    _cfg_ok_ms = millis() | 1;
}

// ── Escritura de la configuración (FC 16) ─────────────────────────────────
void SolarmanClient::requestWrite(const InvConfig& target, uint32_t fields) {
    _wr_target  = target;
    _wr_fields  = fields;
    _wr_pending = true;
    _wr         = InvWriteResult();
    _wr.status  = INV_WR_PENDING;
}

// Un bloque FC 16 sobre el socket abierto. true si el logger confirma la escritura (eco correcto);
// eso no prueba que el inversor la haya guardado: runWrite() relee después.
bool SolarmanClient::writeBlock(WiFiClient& client, uint16_t startReg, uint16_t count,
                                const uint16_t* values) {
    uint8_t frame[11 + 15 + 9 + SOLARMAN_WRITE_MAX_REGS * 2 + 2];
    const int frameLen = solarman_build_write_frame(frame, _unitId, _serial, _seq++, startReg, count, values);
    if (frameLen <= 0) return false;
    client.write(frame, frameLen);

    uint8_t resp[64];
    int received = 0;
    int target   = SOLARMAN_WRITE_RESP_LEN;
    const uint32_t t0 = millis();
    while (received < target && (millis() - t0) < TUNE_LOGGER_TIMEOUT_MS) {
        const int avail = client.available();
        if (avail > 0) {
            int want = target - received;
            if (avail < want) want = avail;
            const int n = client.read(resp + received, want);
            if (n > 0) received += n;
            if (solarman_frame_is_exception(resp, received)) break;
            const int total = solarman_frame_total_len(resp, received);
            if (total > 0 && total < target) target = total;
        } else if (!client.connected()) {
            break;
        } else {
            vTaskDelay(pdMS_TO_TICKS(2));
        }
    }
    const SolarmanParse p = solarman_parse_write_response(resp, received, startReg, count);
    if (p == SolarmanParse::OK) return true;
    if (p == SolarmanParse::EXCEPTION)
        APP_LOGW("Solarman", "Escritura %u+%u: excepción Modbus 0x%02X", (unsigned)startReg, (unsigned)count,
                 resp[SOLARMAN_DATA_OFFSET - 1]);
    else
        APP_LOGW("Solarman", "Escritura %u+%u: respuesta no válida (%d, %d bytes)", (unsigned)startReg,
                 (unsigned)count, (int)p, received);
    return false;
}

void SolarmanClient::runWrite(WiFiClient& client) {
    _wr_pending = false;
    InvWriteResult& r = _wr;
    r = InvWriteResult();
    r.status = INV_WR_FAILED;

    // 1. Estado actual, recién leído: nunca se parte de la caché
    uint16_t cur[INV_CFG_COUNT];
    InvConfig now;
    if (!exchange(client, INV_CFG_BASE, INV_CFG_COUNT, cur) || !inv_config_parse(cur, now)) {
        APP_LOGW("Solarman", "Escritura cancelada: no se pudo leer la configuración actual");
        return;
    }
    storeConfig(cur, now);
    memcpy(r.before, cur, sizeof(r.before));
    r.before_ok = true;

    // 2. Fusionar lo pedido con lo leído, validar, codificar sobre lo leído y planificar
    const InvConfig want = inv_config_merge(now, _wr_target, _wr_fields);
    r.check = inv_config_validate(want);
    uint16_t target[INV_CFG_COUNT];
    InvWriteBlock blocks[INV_MAX_WRITE_BLOCKS];
    const int n = (r.check.err == INV_CFG_OK && inv_config_encode(want, cur, target))
                ? inv_config_plan(cur, target, blocks, INV_MAX_WRITE_BLOCKS) : -1;
    if (n < 0) {
        r.status = INV_WR_REJECTED;
        APP_LOGW("Solarman", "Escritura rechazada (error %u, registro %u)", (unsigned)r.check.err,
                 (unsigned)r.check.reg);
        return;
    }
    if (n == 0) { r.status = INV_WR_NOCHANGE; return; }

    // 3. Escribir, releer y, si algo no coincide, un reintento
    uint16_t rd[INV_CFG_COUNT];
    for (int attempt = 0; attempt < 2; attempt++) {
        for (int i = 0; i < n; i++) {
            if (!writeBlock(client, blocks[i].start, blocks[i].count,
                            &target[blocks[i].start - INV_CFG_BASE])) break;
            r.blocks++;
        }
        vTaskDelay(pdMS_TO_TICKS(1000));                  // margen para que el inversor lo guarde
        if (!exchange(client, INV_CFG_BASE, INV_CFG_COUNT, rd)) {
            APP_LOGW("Solarman", "Escritura sin verificar: falló la relectura");
            return;                                       // FAILED: el estado real es desconocido
        }
        InvConfig after;
        if (inv_config_parse(rd, after)) storeConfig(rd, after);
        r.bad = (uint8_t)inv_config_mismatch(target, rd, &r.first_bad);
        if (r.bad == 0) break;
        APP_LOGW("Solarman", "Relectura: %u registros no coinciden (el primero, %u)", (unsigned)r.bad,
                 (unsigned)r.first_bad);
    }
    r.status = r.bad == 0 ? INV_WR_OK : INV_WR_PARTIAL;
    _cfg_try_ms = millis() | 1;                           // la configuración ya está recién leída
    APP_LOGI("Solarman", "Configuración escrita: %d bloques, %s", n,
             r.status == INV_WR_OK ? "verificada" : "verificación incompleta");
}

// Solo la capacidad (registro 204, Ah), si no se pudo leer el bloque completo. Si falla 3 veces seguidas
// (modelo sin ese registro) se deja de preguntar hasta el reinicio.
void SolarmanClient::readBattCap(WiFiClient& client) {
    if (_cap_fail >= 3) return;
    uint16_t v = 0;
    if (exchange(client, REG_BATT_CAP_AH, 1, &v) && bat_cap_ah_valid(v)) {
        if (v != _cap_ah) APP_LOGI("Solarman", "Capacidad de batería del inversor: %u Ah", (unsigned)v);
        _cap_ah = v;
        _cap_fail = 0;
    } else {
        _cap_fail++;
    }
}

bool SolarmanClient::fetchAll(EnergyData& e, DailyStats& d, bool want_daily, bool& daily_ok) {
    daily_ok = false;

    WiFiClient client;
    if (!openConn(client)) {
        e.valid = false;
        return false;     // causa ya registrada en openConn()
    }

    uint16_t regs[REG_COUNT];
    if (!exchange(client, REG_BASE, REG_COUNT, regs)) {
        client.stop();
        e.valid = false;
        return false;     // causa ya registrada en exchange()
    }
    APP_LOGD("Solarman", "lectura instantánea ok");
    decodeEnergy(regs, e);
    if (_wr_pending) runWrite(client);   // escritura pedida: en esta misma conexión, antes que lo demás

    if (want_daily) {
        uint16_t dregs[REG_DAILY_COUNT];
        daily_ok = exchange(client, REG_DAILY_BASE, REG_DAILY_COUNT, dregs);
        if (daily_ok && configDue()) readConfig(client);   // mismo socket; su fallo no afecta a los datos diarios
        client.stop();
        if (!daily_ok) {
            // Puede que el logger cierre el socket tras responder: un reintento
            // con conexión nueva distingue "no admite reutilizar" de un fallo real.
            WiFiClient retry;
            if (openConn(retry)) {
                daily_ok = exchange(retry, REG_DAILY_BASE, REG_DAILY_COUNT, dregs);
                retry.stop();
            }
        }
        if (daily_ok) decodeDaily(dregs, d);
    } else {
        if (configDue()) readConfig(client);
        client.stop();
    }
    return true;
}
