#pragma once
#include <Arduino.h>
#include <time.h>
#include "solarman.h"
#include "daily_tracker.h"
#include "slot_avg.h"

// Grabación del histórico (extraído de solarmanTask — DEYE-41).
//
// Recibe una lectura cada ~5 s y se encarga de:
//   · registro de 5 min (media de las muestras del slot)      → Store + Cache
//   · registro horario al cambiar de hora (con acumulados)    → Cache
//   · registro diario parcial cada hora y completo a medianoche
// Todo el estado que antes eran variables `static` dentro de la tarea vive aquí.
class Recorder {
public:
    struct Result {
        bool startup_done_now = false;   // primera lectura procesada (arranque completado)
        bool day_changed      = false;   // se ha cerrado el día
    };

    // Llamar cuando llega una lectura diaria BUENA. `reject_decrease`: estamos en
    // los últimos minutos del día (ver DailyTracker). now_ep debe ser válido (NTP).
    void onDailyFetched(const DailyStats& d, uint32_t now_ep, bool reject_decrease);

    // Procesa una lectura de energía. `solar_active` se guarda en NVS junto al
    // registro de sesión. Requiere now_ep válido (NTP sincronizado).
    Result onSample(const EnergyData& e, uint32_t now_ep, bool solar_active);

    bool started() const { return _started; }

private:
    DailyTracker<DailyStats> _dtrack;

    bool    _started       = false;
    int32_t _cur_5min_slot = -1;
    // Hora y día EN CURSO como epochs de su inicio, no como número: tras un hueco de varias
    // horas (o días) sin lecturas hay que saber a qué día pertenece lo que se cierra.
    uint32_t _cur_hour_ep  = 0;
    uint32_t _cur_day_ep   = 0;

    // Acumulador de la hora en curso (potencias; los registros de 5 min ya
    // guardados se vuelcan aquí tras un reinicio — ver startup())
    float   _acc_pv = 0, _acc_grid = 0, _acc_batt = 0, _acc_load = 0;
    int     _acc_n   = 0;
    uint8_t _acc_soc = 0;

    SlotAverager _slot;                 // media del slot de 5 min en curso
    uint32_t _session_saved_ep = 0;     // último guardado de la sesión en NVS

    bool     _today_published = false;   // el DailyRecord de hoy ya se ha guardado desde el arranque

    uint8_t  _soc_start_of_day = 0;

    void startup(const EnergyData& e, uint32_t now_ep);
    void closeSlot(const EnergyData& e, uint32_t record_ts, bool solar_active);
    void closeHour(uint32_t new_hour_ep);
    void closeDay(const EnergyData& e, uint32_t new_day_ep);
    void publishToday();   // DailyRecord parcial de hoy, si hay lectura diaria buena de hoy
};
