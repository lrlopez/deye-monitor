// Memoria de las conexiones TLS en PSRAM en las Guition (ESP32-P4).
//
// El SDK precompilado de Arduino la reserva en RAM interna (CONFIG_MBEDTLS_INTERNAL_MEM_ALLOC): unos
// 45 KiB por conexión. En una descarga, los paquetes que llegan mientras se escribe la flash ocupan
// además hasta ~75 KiB (ventana TCP de 64 KiB, en búferes de 1536 B), y si uno no cabe el controlador de
// la WiFi reinicia la placa («assert failed: sdio_push_data_to_queue»). La PSRAM (32 MiB) va sobrada.
#pragma once

#if defined(BOARD_GUITION_JC1060P470) || defined(BOARD_GUITION_JC4880P443C)
// Llamar una vez en setup(), antes de iniciar la WiFi.
void tls_psram_begin();
#else
inline void tls_psram_begin() {}
#endif
