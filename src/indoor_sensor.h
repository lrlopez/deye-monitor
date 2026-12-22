#pragma once

// Temperatura y humedad interiores con una sonda SHT40 (opcional) en un bus I2C propio (Wire1), aparte
// del táctil: un cable de 1 m con mal contacto no debe dejar la pantalla sin tocar. Los pines salen de
// INDOOR_SDA/INDOOR_SCL (config.h). No hay ajuste: la sonda se detecta sola, también en caliente.

struct IndoorData {
    float temp_c = 0;
    float rh_pct = 0;
};

// Las dos, solo desde el hilo de loop()
void indoor_begin();
void indoor_tick();      // no espera la conversión del sensor: la recoge en una vuelta posterior

// Última lectura; false si no hay sonda o dejó de responder (TUNE_INDOOR_LOST_FAILS). Desde cualquier tarea.
bool indoor_get(IndoorData& out);
