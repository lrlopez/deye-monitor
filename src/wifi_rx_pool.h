// Búferes fijos de recepción WiFi en las Guition (ESP32-P4, con la WiFi en un ESP32-C6 por SDIO).
//
// El controlador (esp_hosted, modo streaming) recibe cada ráfaga del C6 en uno de dos búferes de RAM
// interna que solo crecen: si llega una ráfaga mayor, libera el búfer y pide otro más grande, y si no
// hay un bloque continuo de ese tamaño reinicia la placa («assert failed: sdio_rx_get_buffer»). Pasaba
// al descargar el firmware: la conexión TLS parte la RAM interna justo cuando llegan las ráfagas grandes.
//
// wifi_rx_pool_begin() reserva los dos al arrancar, con el tamaño de la mayor ráfaga posible, y se los
// da al controlador a través de su tabla de funciones de memoria (g_hosted_osi_funcs).
#pragma once
#include <stdint.h>

#if defined(BOARD_GUITION_JC1060P470) || defined(BOARD_GUITION_JC4880P443C)

// Llamar una vez en setup(), antes de iniciar la WiFi y cuanto antes (RAM interna sin partir).
void wifi_rx_pool_begin();

// Escribe en el registro la mayor ráfaga pedida y cuántas no salieron de los búferes fijos.
void wifi_rx_pool_log();

#else

inline void wifi_rx_pool_begin() {}
inline void wifi_rx_pool_log() {}

#endif
