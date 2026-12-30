// Refresco del panel DSI de las Guition (ESP32-P4) que no se detiene al acceder a la flash.
//
// El DMA (DW_GDMA) envía un fotograma y su interrupción de fin lo vuelve a lanzar. El SDK
// precompilado de Arduino tiene esa rutina en RAM interna (CONFIG_LCD_DSI_ISR_HANDLER_IN_IRAM), pero
// registra la interrupción SIN ESP_INTR_FLAG_IRAM (CONFIG_LCD_DSI_ISR_CACHE_SAFE desactivado): queda
// enmascarada mientras se escribe o se borra la flash, el siguiente fotograma no se lanza a tiempo y
// el panel muestra uno gris.
//
// dsi_refresh.cpp intercepta ese registro al enlazar (-Wl,--wrap=… en platformio.ini) y añade la
// bandera. Además lleva a RAM interna los objetos del DMA que lee la rutina: el SDK los deja en PSRAM,
// ilegible con la caché desactivada. Si algo no está en su sitio, no protege y lo dice en el registro.
// Es el mismo problema que corrige rgb_refresh.h en la Sunton, donde hace falta sustituir la rutina.
#pragma once

#if defined(BOARD_GUITION_JC1060P470) || defined(BOARD_GUITION_JC4880P443C)

// Llamar justo antes de gfx->begin(), desde la misma tarea.
void dsi_refresh_prepare();

// Escribe en el registro si el refresco ha quedado protegido. Llamar justo después de gfx->begin().
void dsi_refresh_log();

#ifdef DSI_REFRESH_BENCH
// Banco de pruebas: PLATFORMIO_BUILD_FLAGS=-DDSI_REFRESH_BENCH pio run -e <placa>. Alterna cada 20 s
// entre la interrupción original y la protegida mientras escribe y lee un fichero temporal.
void dsi_refresh_bench_start();
#endif

#endif
