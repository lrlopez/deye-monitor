#include "recorder.h"
#include "app_state.h"
#include "data_store.h"
#include "psram_cache.h"
#include "safe_serial.h"
#include "time_utils.h"

static inline uint16_t kwh_to_10wh(float kwh) { return (uint16_t)(kwh * 10.0f + 0.5f); }

// DailyRecord a partir de una lectura diaria del inversor
static DailyRecord daily_from_stats(uint32_t dep, const DailyStats& d,
                                    uint8_t soc_start, uint8_t soc_end, uint8_t flags) {
    DailyRecord dr{};
    dr.day_epoch   = dep;
    dr.pv_10wh     = kwh_to_10wh(d.pv_kwh);
    dr.export_10wh = kwh_to_10wh(d.export_kwh);
    dr.import_10wh = kwh_to_10wh(d.import_kwh);
    dr.load_10wh   = kwh_to_10wh(d.load_kwh);
    dr.bchg_10wh   = kwh_to_10wh(d.batt_charge_kwh);
    dr.bdis_10wh   = kwh_to_10wh(d.batt_discharge_kwh);
    dr.soc_start   = soc_start;
    dr.soc_end     = soc_end;
    dr.flags       = flags;
    return dr;
}

// DailyRecord parcial de hoy. No hace nada sin una lectura diaria buena de HOY (a las 00:00 la
// última puede ser aún la de ayer): nunca se publican ceros.
void Recorder::publishToday() {
    const DailyStats* td = _dtrack.forDay(_cur_day_ep);
    if (!td) return;
    const DailyRecord dr = daily_from_stats(_cur_day_ep, *td, _soc_start_of_day, _acc_soc, 0x01);
    FlashGuard g;
    Cache.pushDaily(dr);
    _today_published = true;
}

// ── Lectura diaria buena ──────────────────────────────────────────────────
void Recorder::onDailyFetched(const DailyStats& d, uint32_t now_ep, bool reject_decrease) {
    // DEYE-01: guardar la lectura buena etiquetada con su día local
    if (now_ep > 1700000000UL)
        _dtrack.onFetch(d, local_midnight_of(now_ep), reject_decrease);

    // Lo normal es que en el arranque aún no hubiera datos diarios: se publican con la primera lectura
    if (_started && !_today_published) publishToday();
}

// ── Lectura de energía ────────────────────────────────────────────────────
Recorder::Result Recorder::onSample(const EnergyData& e, uint32_t now_ep, bool solar_active) {
    Result res;
    if (!e.valid) return res;

    // Arranque: inicializar el estado desde la primera lectura válida. Los datos
    // diarios son opcionales aquí; si aún no hay se publicarán al llegar
    // (ver onDailyFetched).
    if (!_started) {
        startup(e, now_ep);
        res.startup_done_now = true;
        return res;
    }

    // Nuevo slot de 5 minutos. El registro lleva el inicio del slot siguiente al que se promedia:
    // tras un hueco sin lecturas no es el de ahora, sino el que seguía a las muestras acumuladas.
    const int32_t slot_5min = (int32_t)(now_ep / 300);
    if (slot_5min != _cur_5min_slot) {
        const bool gap = !_slot.empty() && slot_5min > _cur_5min_slot;
        const uint32_t ts = (uint32_t)(gap ? _cur_5min_slot + 1 : slot_5min) * 300u;
        _cur_5min_slot = slot_5min;
        closeSlot(e, ts, solar_active);
    }

    const uint32_t new_hour_ep = local_hour_start(now_ep);
    const uint32_t new_day_ep  = local_midnight_of(now_ep);
    const bool hour_changed = new_hour_ep != _cur_hour_ep;
    if (hour_changed) closeHour(new_hour_ep);
    if (new_day_ep != _cur_day_ep) {
        closeDay(e, new_day_ep);
        res.day_changed = true;
    }

    // La muestra actual pertenece al slot y a la hora en curso (se añade tras cerrar los
    // anteriores para que no contamine sus medias)
    _slot.add(e.pv_power, e.grid_power, e.batt_power, e.load_power);
    _acc_pv   += e.pv_power;
    _acc_grid += e.grid_power;
    _acc_batt += e.batt_power;
    _acc_load += e.load_power;
    _acc_soc   = (uint8_t)e.batt_soc;
    _acc_n++;

    if (hour_changed) publishToday();
    return res;
}

// ── Arranque ──────────────────────────────────────────────────────────────
void Recorder::startup(const EnergyData& e, uint32_t now_ep) {
    _started       = true;
    _cur_5min_slot = (int32_t)(now_ep / 300);
    _cur_hour_ep   = local_hour_start(now_ep);
    _cur_day_ep    = local_midnight_of(now_ep);
    _acc_soc       = (uint8_t)e.batt_soc;

    // DEYE-01: tras un reinicio a mitad de hora, sembrar el acumulador horario con
    // los registros de 5 min ya guardados en esta hora. Cada uno es la media de ~60
    // muestras de 5 s, de ahí el peso 60: así el HourlyRecord no se calcula solo
    // con lo posterior al arranque.
    {
        uint32_t cnt = 0, seeded = 0;
        Cache.lock();
        const Record5Min* rr = Cache.getRawDay(_cur_day_ep, cnt);
        for (uint32_t i = 0; rr && i < cnt; i++) {
            // El registro con ts = inicio de la hora cubre la hora anterior
            if (rr[i].timestamp <= _cur_hour_ep || rr[i].timestamp > now_ep) continue;
            _acc_pv   += rr[i].pv_w   * 60.0f;
            _acc_grid += rr[i].grid_w * 60.0f;
            _acc_batt += rr[i].batt_w * 60.0f;
            _acc_load += rr[i].load_w * 60.0f;
            _acc_n    += 60;
            seeded++;
        }
        Cache.unlock();
        if (seeded)
            APP_LOGI("Record", "Acumulador horario sembrado con %lu registros de 5 min",
                     (unsigned long)seeded);
    }

    // Tras un reinicio a mitad de día, el registro de hoy ya guardado manda: se conserva su SOC
    // inicial y sus totales hasta que llegue una lectura diaria buena.
    DailyRecord saved{};
    _soc_start_of_day = Cache.getDaily(_cur_day_ep, saved) ? saved.soc_start : (uint8_t)e.batt_soc;
    publishToday();

    APP_LOGI("Record", "Startup ok: slot=%lu hora=%lu día=%lu",
             (unsigned long)_cur_5min_slot, (unsigned long)_cur_hour_ep, (unsigned long)_cur_day_ep);
}

// ── Cierre del slot de 5 minutos ──────────────────────────────────────────
void Recorder::closeSlot(const EnergyData& e, uint32_t record_ts, bool solar_active) {
    APP_LOGD("Record", "Slot: ts=%lu", (unsigned long)record_ts);

    // DEYE-02: valor medio de las muestras del periodo (no el instante del cambio
    // de slot). Si por algún motivo no hay muestras se usa la actual.
    Record5Min r{};
    r.timestamp = record_ts;
    if (!_slot.empty()) {
        r.pv_w   = _slot.pv();
        r.grid_w = _slot.grid();
        r.batt_w = _slot.batt();
        r.load_w = _slot.load();
        r.soc    = _acc_soc;      // SOC de la última muestra del slot
    } else {
        r.soc    = (uint8_t)e.batt_soc;
        r.pv_w   = (int16_t)constrain(e.pv_power,  -32767, 32767);
        r.grid_w = (int16_t)constrain(e.grid_power, -32767, 32767);
        r.batt_w = (int16_t)constrain(e.batt_power, -32767, 32767);
        r.load_w = (int16_t)constrain(e.load_power, -32767, 32767);
    }
    _slot.reset();
    r.flags = 0x01;

    bool push_ok;
    {
        // Serializar con el flush del display en Core 1 (ver g_flash_display_mutex)
        FlashGuard g;
        push_ok = Store.push(r);
        // DEYE-03: NVS tiene ciclos de escritura limitados; el estado de sesión solo
        // se usa para comparar el día al arrancar, así que basta guardarlo cada hora
        // (los cambios de estado solar ya lo guardan).
        if (record_ts - _session_saved_ep >= 3600) {
            Storage.saveSessionState({record_ts, true, solar_active});
            _session_saved_ep = record_ts;
        }
    }
    if (push_ok) Cache.pushRaw(r);
}

// ── Cierre de la hora ─────────────────────────────────────────────────────
void Recorder::closeHour(uint32_t new_hour_ep) {
    // DEYE-01: totales diarios del día al que pertenece la hora que se cierra (última
    // lectura buena), no la última lectura a secas: a medianoche puede ser un fallo o ya
    // la del día nuevo con los contadores a cero.
    const DailyStats* hd = _dtrack.forDay(local_midnight_of(_cur_hour_ep));

    if (_acc_n > 0 && hd) {
        HourlyRecord hr{};
        hr.hour_epoch   = _cur_hour_ep;
        hr.avg_pv_w     = (int16_t)(_acc_pv   / _acc_n);
        hr.avg_grid_w   = (int16_t)(_acc_grid / _acc_n);
        hr.avg_batt_w   = (int16_t)(_acc_batt / _acc_n);
        hr.avg_load_w   = (int16_t)(_acc_load / _acc_n);
        hr.soc_end      = _acc_soc;
        hr.sample_count = (uint8_t)min(_acc_n, 255);
        hr.flags        = 0x01;
        hr.day_pv       = kwh_to_10wh(hd->pv_kwh);
        hr.day_export   = kwh_to_10wh(hd->export_kwh);
        hr.day_import   = kwh_to_10wh(hd->import_kwh);
        hr.day_load     = kwh_to_10wh(hd->load_kwh);
        hr.day_bchg     = kwh_to_10wh(hd->batt_charge_kwh);
        hr.day_bdis     = kwh_to_10wh(hd->batt_discharge_kwh);
        FlashGuard g;
        Cache.pushHourly(hr);
    }

    _acc_pv = _acc_grid = _acc_batt = _acc_load = 0;
    _acc_n  = 0;
    _cur_hour_ep = new_hour_ep;
}

// ── Cierre del día ────────────────────────────────────────────────────────
void Recorder::closeDay(const EnergyData& e, uint32_t new_day_ep) {
    // El día que se cierra es el último con lecturas: tras una parada larga puede no ser ayer
    const uint32_t dep_yesterday = _cur_day_ep;

    HourlyRecord last_hr{};
    bool got_hr;
    {
        FlashGuard g;
        got_hr = Store.getLastHourly(dep_yesterday, last_hr);
    }

    // DEYE-01: cerrar el día con la última lectura diaria BUENA de ayer (como mucho
    // unos segundos antes de medianoche); solo si no la hay se recurre al último
    // registro horario, que puede estar hasta 1 h atrás.
    const DailyStats* yd = _dtrack.forDay(dep_yesterday);
    if (yd || got_hr) {
        const uint8_t soc_end = got_hr ? last_hr.soc_end : _acc_soc;
        DailyRecord dr{};
        if (yd) {
            dr = daily_from_stats(dep_yesterday, *yd, _soc_start_of_day, soc_end, 0x03);
        } else {
            dr.day_epoch   = dep_yesterday;
            dr.pv_10wh     = last_hr.day_pv;
            dr.export_10wh = last_hr.day_export;
            dr.import_10wh = last_hr.day_import;
            dr.load_10wh   = last_hr.day_load;
            dr.bchg_10wh   = last_hr.day_bchg;
            dr.bdis_10wh   = last_hr.day_bdis;
            dr.soc_start   = _soc_start_of_day;
            dr.soc_end     = soc_end;
            dr.flags       = 0x03;
        }
        FlashGuard g;
        Cache.pushDaily(dr);
    }

    _soc_start_of_day = (uint8_t)e.batt_soc;
    _cur_day_ep = new_day_ep;
}
