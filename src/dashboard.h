#pragma once
#include <lvgl.h>
#include "solarman.h"

void dashboard_init(lv_obj_t* parent);   
void dashboard_update(const EnergyData& data);
void dashboard_update_daily(const DailyStats& d);   // totales de hoy de la vista de flujo
void dashboard_tick();