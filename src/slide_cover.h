#pragma once
// Deslizamiento fluido entre pantallas (solo la Sunton). Repintar dos pantallas de LVGL en cada paso de la
// animación cuesta 170-220 ms en el ESP32-S3; aquí se dibujan UNA vez en imágenes (PSRAM) y, mientras dura el
// deslizamiento, una tapa opaca sobre el tileview mueve esas imágenes. Al parar se quita y se ve la pantalla real.
// En las Guition (PPA) las funciones no hacen nada.
#include <lvgl.h>

void slide_cover_begin(lv_obj_t* tileview);   // tras crear las pantallas y ANTES que los puntos y la casa
void slide_cover_tick();                      // desde loop(), después de lv_timer_handler()
void slide_cover_enable(bool on);             // para comparar en el banco de pruebas
