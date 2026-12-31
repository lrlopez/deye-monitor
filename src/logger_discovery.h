#pragma once
#include <stdint.h>
#include <stddef.h>

// Descubrimiento del datalogger en la red local — DEYE-09 (redescubrimiento si
// cambia su IP por DHCP) y búsqueda manual desde el asistente / Configuración.
//
// Envía un broadcast UDP al puerto 48899 (el que usan los sticks Solarman/HF
// para descubrimiento) y recoge las IP que responden. Cada candidato se puede
// VERIFICAR con una lectura Modbus real usando el nº de serie, de modo que solo
// se acepta un dispositivo que realmente conteste como nuestro logger.
//
// Todas las funciones bloquean unos segundos (espera de respuestas / conexión TCP):
// llamar solo desde una tarea de red, nunca desde el hilo LVGL.

// Solo la parte UDP: rellena ips[0..n-1] (16 bytes cada una) con las IP que
// responden (sin repetidas) y devuelve n (<= max). Sin verificar.
// `passes`: barridos TCP si nadie contesta al UDP. `cancel` (opcional): se consulta a menudo; true = dejarlo.
#define LOGGER_SCAN_PASSES 3        // ~11 s cada uno en una red /24, más ~7 s si hay equipos que callan
int logger_scan(char (*ips)[16], int max, int passes = LOGGER_SCAN_PASSES, bool (*cancel)() = nullptr);

// true si `ip` contesta una lectura Modbus real firmada con `serial`.
bool logger_verify(const char* ip, uint32_t serial, uint8_t unit_id);

// Nº de serie del datalogger que hay en `ip`, o 0 si no contesta. No hace falta conocerlo: al recibir
// una lectura firmada con el serie 0 el stick la rechaza, pero contesta con el suyo en la cabecera de
// la trama (comprobado con un LSW-3 real).
uint32_t logger_read_serial(const char* ip, uint8_t unit_id);

// De peor a mejor
enum LoggerStatus : uint8_t {
    LOGGER_NO_REPLY = 0,   // no acepta la conexión o no contesta
    LOGGER_NO_SERIAL,      // hay algo en el puerto del datalogger, pero no se ha podido leer su serie
    LOGGER_NO_DATA,        // es un datalogger, pero el inversor no ha dado una lectura
    LOGGER_OK,             // lectura correcta
};

struct LoggerFound {
    char         ip[16];
    uint32_t     serial;   // el que funciona; si ninguno, el averiguado o el de `serial_hint` (0 = desconocido)
    LoggerStatus status;
    int32_t      soc;      // % de batería y W de placas de la lectura (solo con LOGGER_OK)
    int32_t      pv_w;
};

// Comprueba lo que hay en `ip`: prueba con `serial_hint` (0 = ninguno) y, si no vale, averigua el serie.
// Solo lee; nunca escribe en el inversor.
void logger_probe(const char* ip, uint32_t serial_hint, uint8_t unit_id, LoggerFound& out);

// Escaneo + verificación con el serie configurado (redescubrimiento automático).
// Devuelve true y rellena ip_out (>= 16 bytes) si encuentra el logger.
// Un solo barrido, porque la tarea del inversor espera a que acabe, y se deja en cuanto `cancel` da true.
bool logger_discover(uint32_t serial, uint8_t unit_id, char* ip_out, size_t ip_out_size, bool (*cancel)() = nullptr);
bool logger_discover_running();
