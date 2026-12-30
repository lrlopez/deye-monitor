#pragma once
#include <stdint.h>

// Overlay a pantalla completa «Actualizando firmware». Llamar SOLO desde loop() (Core 1):
// LVGL no es thread-safe.
void ota_overlay_show();
// Avance: `done` de `total` bytes (total 0: aún no se sabe) o `finished`, instalado y a punto de
// reiniciar. Solo cambia y repinta la pantalla cuando sube el porcentaje: el resto de la interfaz sigue
// parado y, entre repintados, la flash tiene el bus para ella.
void ota_overlay_progress(uint32_t done, uint32_t total, bool finished);
// Retira el overlay si la actualización falla (no-op si no está visible)
void ota_overlay_hide();
