// Refresco del panel RGB de la Sunton (ESP32-S3) que no se detiene al acceder a la flash.
//
// Con esp_lcd (IDF 4.4) cada fotograma se arranca por software: el DMA recorre el framebuffer una
// vez y la interrupción de fin de VSYNC vuelve a lanzarlo. El SDK precompilado de Arduino registra
// esa interrupción SIN ESP_INTR_FLAG_IRAM (CONFIG_LCD_RGB_ISR_IRAM_SAFE desactivado), así que queda
// enmascarada mientras se escribe, se borra o se lee la flash. El panel se queda sin señal en ese
// rato y la imagen se ve desplazada o rota.
//
// rgb_refresh_begin() sustituye esa interrupción por una propia, en IRAM, que hace lo mismo
// escribiendo directamente en los registros. El framebuffer sigue en PSRAM: el DMA lo lee sin pasar
// por la caché, de modo que puede hacerlo también con la caché desactivada.
//
// Además amplía de 128 a 512 B la memoria FIFO del canal DMA del panel: la flash y la PSRAM comparten bus y,
// en una escritura larga (restaurar el historial), el LCD se quedaba sin datos a mitad de un fotograma.
#pragma once

#if defined(BOARD_ESP32_SUNTON_4827S043)

class Arduino_ESP32RGBPanel;

// Llamar una vez, después de gfx->begin() y desde el mismo núcleo. Si devuelve false, el panel
// sigue con la interrupción original.
bool rgb_refresh_begin(Arduino_ESP32RGBPanel *panel);

#ifdef RGB_REFRESH_BENCH
// Banco de pruebas (entorno sunton_4827s043_bench), unos 40 s: escribe seguido en un fichero temporal en tres
// fases (interrupción original, en IRAM, y en IRAM con la FIFO ampliada) y registra la pausa más larga entre
// fotogramas y cuántos llegan incompletos al panel.
void rgb_refresh_bench_start();
#endif

#ifdef RGB_REFRESH_DIAG
// Medida en uso normal (entorno sunton_4827s043_diag): registra cada segundo con fotogramas incompletos.
void rgb_refresh_diag_start();
#endif

#endif
