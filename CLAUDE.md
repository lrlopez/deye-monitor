# Deye Monitor — Contexto completo del proyecto

Este documento resume todas las decisiones de diseño, arquitectura, bugs resueltos y estado actual del proyecto para continuar el desarrollo en otra conversación.

---

## Hardware

- **MCU:** ESP32-S3 con 8 MiB PSRAM (OPI) y 16 MiB Flash
- **Pantalla:** 480×272 px táctil capacitiva (resolución base; soporta otras ≥480×270)
- **Pin backlight:** `TFT2_BL` (PWM con `ledcAttach`)
- **Inversor:** Deye SUN-6K-SG05
- **Datalogger:** Stick WiFi LSW3 → protocolo SolarmanV5 sobre TCP puerto 8899
- **Framework:** Arduino (arduino-esp32 3.x) con PlatformIO
- **UI:** LVGL 9 (no LVGL 8 — APIs distintas)

---

## Soporte multi-placa

Tres placas y cuatro entornos PlatformIO de producción (`platformio.ini`; la JC1060P470 tiene dos, por la revisión del chip), autodetectados por CI vía `get_envs.py`:

| Entorno | Board | MCU | Panel | Interfaz |
|---|---|---|---|---|
| `sunton_4827s043` | esp32s3box | ESP32-S3 | 480×270/272, RGB paralelo | `Arduino_RGB_Display` |
| `guition_jc1060p470` | esp32-p4-evboard | ESP32-P4 | 1024×600 nativo horizontal, ST7701/JD9165 | `Arduino_DSI_Display`, rotation=0 |
| `guition_jc1060p470_r3` | esp32-p4_r3-evboard | ESP32-P4 **rev v3.x** | 1024×600, panel «V2» (JD9165, `src/jd9165_v2.h`) | igual que la anterior, con otros tiempos, otra secuencia de inicio y reset en GPIO0 |
| `guition_jc4880p443c` | esp32-p4-evboard | ESP32-P4 | 480×800 nativo **vertical**, ST7701 | `Arduino_DSI_Display`, rotation=1 (girado a 800×480 lógico por software) |

**JC1060P470 revisión 3 (`_r3`)**, añadida como en `esp32-chess` pero con la convención inversa: allí el chip v3 es el entorno por defecto y la placa original es `_v1`; aquí `guition_jc1060p470` sigue siendo la **original** (chip «ES pre rev.300», panel antiguo) y la revisión 3 es el entorno aparte, porque la actualización web descarga `deye_monitor_<FW_ENV_NAME>_<tag>.bin`: si el nombre de la original pasara a llevar un binario v3, las placas ya instaladas se actualizarían con un firmware que no arranca en su chip. Las cabeceras de ambas imágenes admiten **cualquier** revisión de chip (`min 0 / max 65535`), así que el chip no rechaza un `.bin` equivocado: la única barrera es el nombre del asset (`fw_asset_matches()`, con test en ambos sentidos) y **también la subida manual por `/update`, que solo comprueba el byte 0xE9**. Chip y panel son independientes (`board` por un lado, `-DPANEL_JC1060P470_V2` por otro). Las banderas comunes de la 1060 viven en `[common].p4_1060_flags` (sin comentarios dentro de la lista, que cortarían las banderas siguientes). Primera instalación por USB: `tools/flash_p4.sh` (esptool ≥ 5.3.dev3; `pio run -t upload` falla en el chip v3). **Probado el 2026-11-13 en una placa real (chip rev v3.2, panel V2, 16 MiB de flash, 32 MiB de PSRAM):** `tools/flash_p4.sh` graba y verifica, la aplicación arranca hasta `[Setup] Completado`, la pantalla se ve bien y el táctil acierta (el mapeo es el de la placa original). **No probado:** conexión con el inversor, actualización web desde GitHub y uso prolongado. La secuencia de inicio del panel V2 es la de `esp32-chess`, donde se vieron unas rayas verticales tenues en grises medios sin causa aislada; en la prueba de DeyeRT no se han señalado, pero si aparecieran, empezar por ahí. Para dejar una unidad como recién flasheada (que salga el asistente de primera conexión) basta borrar NVS y LittleFS: `esptool erase-region 0x9000 0x5000` y `erase-region 0x7F0000 0x800000` (el firmware se conserva).

Selección de placa vía `-DBOARD_GUITION_JC1060P470` / `-DBOARD_GUITION_JC4880P443C` (build_flags). Sin ninguna de las dos definida, `main.cpp`/`touch.h` caen al bloque `#else` (Sunton ESP32-S3).

**Dos plataformas distintas, fijadas en `[common]` de `platformio.ini`:**
- **Guition (ESP32-P4):** pioarduino 55.03.38 (Arduino 3.3.8, IDF 5.5) y `GFX Library for Arduino@1.6.9`. Aplican dos sustituciones de texto sobre la GFX (`scripts/patch_gfx_p4.py`, pre-script; falla si la librería cambia): `getPanelHandle()` y `num_fbs=2` (doble framebuffer DMA2D sin tearing).
- **Sunton (ESP32-S3), desde la 4.5.1:** `espressif32 @ 6.9.0` (Arduino 2.0.17, IDF 4.4.7) y GFX 1.5.0 (`platform_s3`, `gfx_s3`). **No volver a pioarduino/IDF 5.5 en la Sunton sin comprobar en placa**: de la v4.1.0 a la 4.5.0 (IDF 5.5) el panel RGB parpadeaba/se desplazaba un instante al escribir en flash (cada 5 min y en la OTA) y la RAM interna libre bajaba lo justo para que la consulta TLS a GitHub fallase («bloque 47092 < 50000»). Con IDF 4.4.7 la consulta TLS funciona, pero el desgarro al escribir en flash seguía ocurriendo (visto en placa el 2026-12-30, en contra de lo anotado el 2026-11-15); lo corrige `rgb_refresh.cpp`. Cambiar de plataforma de nuevo solo sería viable con un `sdkconfig` propio (`LCD_RGB_ISR_IRAM_SAFE`, `SPIRAM_XIP_FROM_PSRAM`).
- **Compilación de la Sunton: `-O2` y sin `-mfix-esp32-psram-cache-issue`.** El parche es para el ESP32 clásico, no para el S3 (ni el SDK ni la plataforma lo añaden): no volver a ponerlo. Repintado medio al cambiar de pantalla, medido el 2026-12-30: 213 ms con el parche y `-Os`, unos 197 solo sin el parche y 168 también con `-O2`. **IDF 5.5, descartado de momento:** baja a 119 ms, pero durante la consulta TLS a GitHub deja solo 11 KiB de RAM interna libre (88 KiB con el 4.4.7).
- **Deslizar entre pantallas (`src/slide_cover.h/.cpp`, solo la Sunton; en las Guition no hace nada):** las pantallas se dibujan una vez en imágenes en PSRAM (`LV_USE_SNAPSHOT`, unos 260 KiB) y una tapa sobre el tileview las mueve. `slide_cover_begin(tv)` va tras crear las pantallas y ANTES de `pagination_dots_init`; constantes `TUNE_SLIDE_*`. Además, `main.cpp` quita el estilo de la barra del tileview (todas las placas): el tema lo cambiaba con `LV_STATE_SCROLLED` y LVGL recalculaba todos los objetos. En la Sunton, de unos 140 a 54 ms por paso y de unos 250 a 55 ms de espera inicial.
- **Refresco del panel de la Sunton (`src/rgb_refresh.h/.cpp`):** esp_lcd de IDF 4.4 relanza el DMA en cada fin de VSYNC desde una interrupción que el SDK precompilado registra sin `ESP_INTR_FLAG_IRAM`, así que queda enmascarada durante los accesos a flash. `rgb_refresh_begin()` (tras `gfx->begin()`) la libera e instala una propia en IRAM, de nivel 2, que solo toca registros y DRAM: **no llamar desde ella a nada que viva en flash**. Depende de la disposición de `esp_rgb_panel_t` de GFX 1.5.0 e IDF 4.4.7 y no hace nada con IDF 5.x. Banco: entorno `sunton_4827s043_bench` (tres fases: original, IRAM, e IRAM con la FIFO ampliada; mide pausas y fotogramas incompletos). Medido el 2026-12-30: pausa máxima al escribir de 51,86 ms con la original y 17,08 ms con la nueva. **Segunda causa, la FIFO del DMA:** con la interrupción ya en IRAM, una escritura larga (restaurar una copia) seguía desplazando la imagen, sin pausas: la flash y la PSRAM comparten bus y los 128 B de FIFO del canal se vaciaban (280 de 1065 fotogramas incompletos en una restauración real). Subir la prioridad del canal no basta; con 256 B o más no se perdió ninguno. `rgb_refresh_begin()` le da 512 B, tomados de los pares GDMA 3 y 4 si están libres (si no, el registro dice `FIFO SIN AMPLIAR`): **si algún día se usan más de tres canales DMA a la vez, revisarlo**. Espressif no documenta el registro `GDMA.sram_size`. Con los dos arreglos, 0 fotogramas incompletos en una restauración real y en casi dos horas de uso. Para medir en uso normal, entorno `sunton_4827s043_diag` (`[RGBDIAG]`, fotogramas incompletos por segundo).
- **Refresco del panel de las Guition (`src/dsi_refresh.h/.cpp`):** misma causa que en la Sunton, con otro arreglo. En IDF 5.5 la interrupción del DW_GDMA relanza cada fotograma DSI; su código ya está en IRAM, pero el SDK la registra sin `ESP_INTR_FLAG_IRAM` y se ve un fotograma gris al escribir en flash. Se interceptan dos funciones al enlazar (`dsi_refresh_flags` en `[common]`, solo en los entornos Guition): `esp_intr_alloc_intrstatus` añade la bandera, y `heap_caps_calloc` lleva a RAM interna las reservas `MALLOC_CAP_DEFAULT` de hasta 256 B hechas entre `dsi_refresh_prepare()` y `dsi_refresh_log()`. **Lo segundo es imprescindible:** el canal, el grupo y las cabeceras de las listas del DMA acaban si no en PSRAM, que no se puede leer con la caché desactivada. Si algo no está en RAM interna, no protege y el registro dice el motivo (`[DSI] refresco del panel SIN proteger (…)`). Depende de IDF 5.5.4: lee el grupo en canal + 16 bytes; al subir pioarduino, comprobar esa posición y repetir el banco. Banco: `PLATFORMIO_BUILD_FLAGS=-DDSI_REFRESH_BENCH PLATFORMIO_BUILD_DIR=.pio/build-banco pio run -e <placa>`. Medido el 2026-12-30 **solo en la JC1060P470 rev. 3**: pausa máxima al escribir de 40 a 52 ms con la original y 16,4 ms protegida; restaurar el historial en ella tampoco produjo parpadeos. La JC1060P470 original y la JC4880P443C solo compilan: en ellas falta probarlo.
- **Recepción WiFi de las Guition (`src/wifi_rx_pool.h/.cpp`):** el controlador del C6 (esp_hosted 2.12.3, SDIO en modo streaming) recibe cada ráfaga en dos búferes de RAM interna para DMA que solo crecen: libera y pide otro mayor, y si falla la reserva reinicia la placa (`assert failed: sdio_rx_get_buffer sdio_drv.c:896 (*buf)`). Visto el 2026-12-30 en la JC1060P470 rev. 3 al empezar a descargar la 4.12.0 desde la pantalla: 171 KiB libres pero 43 KiB de mayor bloque, y el TLS toma de ahí otros dos búferes de ~16,3 KiB. `wifi_rx_pool_begin()` reserva al arrancar los dos con el tamaño de la mayor ráfaga posible (22 × 1536 B, 67,6 KiB en total) y los entrega sustituyendo `_h_malloc_align`/`_h_free_align` en `g_hosted_osi_funcs`. Al terminar una descarga, `[WiFiRx]` dice la mayor ráfaga y cuántas no cupieron (debe ser 0). Al subir pioarduino, revisar esa tabla y la cola del C6 (`ESP_SDIO_TX_Q_SIZE`, 20). Los paquetes sueltos (1536 B) siguen en el montón y el controlador no los devuelve nunca: con la ventana TCP de 64 KiB llegan a ocupar ~75 KiB, y si falta uno también reinicia (`assert failed: sdio_push_data_to_queue sdio_drv.c:928 (pkt_rxbuff)`, visto el mismo día ya con los búferes fijos, con 120 KiB libres antes del TLS). Por eso `src/tls_psram.h/.cpp` lleva la memoria de mbedTLS (~45 KiB por conexión) a PSRAM con `mbedtls_platform_set_calloc_free()`, solo en las Guition; `TUNE_FW_TLS_MIN_BLOCK` baja allí a 8000. **Probado el 2026-12-30 en la JC1060P470 rev. 3, una vez:** la 4.12.0 se descargó e instaló desde la pantalla en 18 s; mayor ráfaga 28.672 B, ninguna fuera de los búferes, y RAM interna estable en ~22,6 KiB libres con un mínimo de **18.820 B**. El margen es justo: medirlo de nuevo antes de añadir algo que gaste RAM interna durante una descarga. Sin probar en la JC1060P470 original ni en la JC4880P443C. La barra avanzó de forma continua y sin parpadeos. **En la Sunton no hace falta ninguno de los dos cambios** (WiFi integrada, ventana TCP de 5760 B): misma prueba ese día con `90ff268`, 38 s, sin parpadeos, mínimo de 93.256 B libres y mayor bloque nunca por debajo de 81.908 B con el TLS en RAM interna. Llevarlo allí a PSRAM compila, pero cargaría el bus que comparte con el panel.
- **Descarga por trozos en las Guition (`src/fw_range.h`, `do_install()`):** la actualización desde GitHub pide el fichero con `Range` en trozos de `TUNE_FW_RANGE_BYTES` (16 KiB) sobre la misma conexión, para que nunca haya más de un trozo ocupando RAM interna mientras se escribe la flash (con la ventana TCP de 64 KiB se acumulaban ~75 KiB). Se exige 206 con el `Content-Range` pedido; ante un corte, un 403 (la dirección firmada caduca) u otra respuesta, se vuelve a entrar por github.com y se sigue por donde iba, hasta `TUNE_FW_RANGE_RETRIES` veces seguidas sin avanzar. Si el servidor no sirve trozos desde el principio (200, otro código o un 206 que no es el pedido), se descarga entero como antes. Las comprobaciones (cabecera, placa, modelo, tamaño y SHA-256 de todo el fichero) no cambian. En la Sunton vale 0: descarga entera. El bucle es una plantilla (`fw_range_download()`), con pruebas nativas. **`collectHeaders()` debe recoger `Content-Range`**: sin él se rechazaban todos los trozos (primera prueba en placa, 2026-12-30). Los cortes, el 403 y los cierres de conexión se han probado en el PC con el `HTTPClient` real contra un servidor simulado. **Probado el 2026-12-31 en la JC1060P470 rev. 3, una vez, con Telegram activo:** la 4.12.0 (176 trozos, sin reanudaciones) tardó 30 s frente a 18 s entera; RAM interna estable en 77.380 B libres (22.600 B entera y sin Telegram), mayor bloque 31.732 B. El mínimo de la sesión, 42.664 B, ya es el de la consulta de versiones, no el de la descarga. Sin probar en las otras dos Guition ni la reanudación en placa.
- **El código debe compilar con las dos APIs de Arduino** (2.x y 3.x): p. ej. el PWM del brillo (`BL_PWM_ATTACH/WRITE` en `backlight.cpp`, API LEDC por canal en 2.x y por pin en 3.x). Un cambio que use algo de Arduino 3 rompe la Sunton.

Al subir la versión de una plataforma o de la GFX, compilar las cuatro placas.

**LVGL fijada** en `[common]` (`lvgl_s3` = 9.5.0 para la Sunton, `lvgl_p4` = 9.6.0 para las Guition): ya no es `^9.2`. **PPA** (aceleración del ESP32-P4, `docs/experimento-ppa.md`): las dos Guition llevan `${common.ppa_flags}` (`LV_USE_PPA=1`, `LV_DRAW_BUF_ALIGN=128`, `CONFIG_LV_DRAW_BUF_ALIGN=128` —lo exige `lv_draw_ppa_private.h` y el `sdkconfig.h` precompilado de Arduino no lo define; debe igualar la línea de caché L2 de 128 B— y `-include ppa_cache_shim.h`). `src/ppa_cache_shim.cpp` define `esp_cache_get_line_size_by_addr()`, que LVGL 9.6 usa y IDF 5.5 no trae. Todo esto depende de la combinación LVGL 9.6 + IDF 5.5: al subir cualquiera, recompilar y probar las dos Guition. `lv_conf.h` deja `LV_USE_PPA`/`LV_DRAW_BUF_ALIGN` sobreescribibles con `-D`. El buffer de render de las P4 se reserva alineado a 128 B.

### JC4880P443C — parámetros verificados en hardware real

El datasheet oficial ("device-specs.md" de terceros) traía timings DSI **incorrectos** que colgaban el panel a mitad de la secuencia de inicialización. Los valores correctos (verificados por la comunidad en `esphome/esphome/esphome/components/mipi_dsi/models/guition.py`, modelo `"JC4880P443"`, y confirmados por bring-up real) son:

```cpp
// main.cpp — Arduino_ESP32DSIPanel(...)
hsync_pulse_width=12, hsync_back_porch=42, hsync_front_porch=42
vsync_pulse_width=2,  vsync_back_porch=8,  vsync_front_porch=166   // ojo: NO 16, es 166
prefer_speed=34000000 /* 34MHz, no 40MHz */, lane_bit_rate=500 /* Mbps, no 750 default */
rst=5  // GPIO5 — pin de reset físico del panel, imprescindible (con GFX_NOT_DEFINED el panel
       // arranca en estado inconsistente y se cuelga durante la secuencia de comandos de init)
```

La secuencia de comandos de init (`st7701_dsi_init_operations`, ya incluida en la librería GFX vendorizada) sí es la correcta para este panel — coincide byte a byte con la de ESPHome.

**Flush y rotación:** `esp_lcd_panel_draw_bitmap()` (usado directamente en `my_disp_flush()` para JC1060P470, con DMA2D) solo es válido cuando `rotation=0` — el framebuffer nativo del panel tiene el mismo stride que el buffer de LVGL. Con `rotation=1` (JC4880P443C, panel nativo vertical girado a horizontal) el stride nativo del panel (480px) no coincide con el del buffer de LVGL (800px), y copiar en bruto produce una imagen entrelazada/rota. Hay dos caminos, elegidos **una sola vez en `setup()`** (nunca por fotograma: tras `draw_bitmap` el panel muestra otro framebuffer y mezclar ambas vías congelaría la imagen):
- **PPA (normal, `src/ppa_rotate.cpp`):** el PPA gira el fotograma completo de LVGL (modo FULL) a un segundo búfer PSRAM de 480×800 alineado a 128 B y ese búfer va a `esp_lcd_panel_draw_bitmap(0,0,480,800)` (DMA2D + swap en vsync). GFX `rotation=1` es giro **horario**; el enum del PPA es antihorario, así que el ángulo esperado es `PPA_SRM_ROTATION_ANGLE_270`. `ppa_rotate_init()` no se fía: antes del primer render escribe un patrón en el búfer de LVGL, lo gira con 270° y 90° y compara los 384.000 píxeles con el mapeo de GFX (`fb[x*H + (H-1-y)] = px(x,y)`); usa el que coincide y registra `[PPA] rotación hardware OK … ángulo …`. Con ese mapeo idéntico, la calibración táctil sigue valiendo. **Verificado en compilación, no en la JC4880P443C real** (v4.3.0).
- **GFX (respaldo):** `gfx->draw16bitRGBBitmap()` aplica la rotación por software (más lento, siempre correcto). Se usa si el PPA falla en el registro, en la memoria, en la caché o en la prueba, o con `-DDEYE_NO_PPA_ROTATE`.

**Táctil GT911:** mismo cableado I2C que JC1060P470 (SDA=7, SCL=8, INT=21, RST=22). El chip GT911 se configura con las dimensiones **físicas** del panel (480×800, constantes `TOUCH_GT911_CFG_W/H` en `touch.h`) — **no** con las dimensiones lógicas rotadas. Confundir ambas (usar 800×480 en el constructor de `TAMC_GT911`) hace que la librería aplique `width - x_raw` con el `width` equivocado, produciendo valores que a veces desbordan como `uint16_t` (wraparound tipo 65224). El mapeo final a pantalla usa `TOUCH_SWAP_XY` con `TOUCH_MAP_X1=800,X2=0,Y1=0,Y2=480` — calibrado empíricamente tocando las esquinas físicas reales y verificado correcto.

---

## Particionado

Ver `partitions.csv` (NVS + OTA doble + LittleFS 8MiB + coredump) y los `board_build.*` de `platformio.ini`.

---

## Tiempo y cambios de hora (DST)

Un día local dura 86.400 s **salvo** el domingo de cambio de hora (23 h en primavera, 25 h en otoño).
**Nunca** sumar/restar `86400` ni dividir por `86400` sobre epochs de medianoche local: usar los helpers
de `src/time_utils.h` (`next_local_midnight`, `local_midnight_plus_days`, `local_days_between`,
`local_day_offset`), que normalizan con `mktime(tm_isdst=-1)`. Bugs que esto corrigió: la hora 0 del día
siguiente se colaba en la gráfica del día de cambio de primavera, los slots de caché quedaban 1 h
desfasados, y el calendario mostraba 30 días en marzo.

---

## Seguridad web

- Sin contraseña de administración (NVS `web_pass`, solo editable desde la pantalla táctil) las rutas
  sensibles (`/admin`, `/update`, import/export/wipe de datos, config import/export, `/api/restart`)
  responden **403**; ya no quedan abiertas. Con contraseña: Basic Auth `admin` + lockout con backoff + same-origin.
- La copia de configuración (`/api/config/export`) no lleva la WiFi ni `web_pass`; al importar se ignoran `wifi_ssid`/`wifi_pass` de las copias antiguas. No volver a añadirlos.
- Las rutas de solo lectura (`/api/data`, `/api/history`, `/api/export`, `/chart`) siguen sin auth.

## Actualización de firmware

Dos vías en `/update`, ambas tras contraseña de administración:
- **Manual:** subida multipart del `.bin` (`handle_upload`).
- **Desde GitHub** (`fw_update.cpp`, lógica pura en `fw_update_logic.h`, probada en nativo): `POST /api/fw/check` consulta
  `releases/latest` de `FW_UPDATE_REPO` (config.h); `POST /api/fw/install` descarga el asset `deye_monitor_<FW_ENV_NAME>_<tag>.bin`
  (nombre del CI en `build_release.yml`; `FW_ENV_NAME` lo fija cada entorno en `platformio.ini`), comprueba TLS (raíces en
  `fw_update_ca.h`), tamaño, cabecera 0xE9, **marca de placa** y SHA-256 (`digest` de la API) y solo entonces llama a `Update.end()`.
- **Marca de placa (desde 4.4.2):** cada binario lleva `DEYE_FW_ENV:<FW_ENV_NAME>\0` (`kFwEnvMarker` en `fw_update.cpp`). `FwEnvScanner` (`fw_env_marker.h`, probado en nativo) la busca byte a byte mientras se escribe la imagen, tanto en la descarga de GitHub como en la subida manual (`handle_upload`, responde 409 y hace `Update.abort()` antes de `Update.end()`). Imagen de otro entorno → rechazada; sin marca (≤ 4.4.1) → aceptada con aviso. Es la barrera real contra el `.bin` de la JC1060P470 original en una rev. 3 y viceversa, que el chip no distingue. No poner el prefijo en otro literal con valor no vacío.
- **Modelo de datos (`DATA_MODEL_VERSION`, `config.h`) y selección de versión:** cada binario lleva también `DEYE_DATA_MODEL:<n>\0` (`kFwModelMarker`; se referencia desde un log de `do_install` para que el enlazador no lo descarte: `used` no basta con `--gc-sections`). `FwModelScanner` + `fw_model_allows(img, running)` (`fw_env_marker.h`): se acepta una imagen con modelo **≥** al del firmware en marcha y se rechaza una con modelo **<** (la regla de «no bajar a una versión incompatible»); sin marca (≤ 4.4.2) cuenta como `FW_MODEL_BASELINE` (1). Se comprueba en `UpdateSink::write` (corta la descarga al ver la marca), tras la descarga (imagen sin marca sobre modelo > 1) y en `handle_upload` (409), siempre antes de `Update.end()`. **Subir `DATA_MODEL_VERSION` y escribir la migración cuando un cambio impida a un firmware anterior leer lo que escribe el nuevo.** La consulta usa `GET /repos/…/releases?per_page=6` (~90 KiB de JSON, a PSRAM; se filtra al interpretarlo) (`fw_parse_release_list`, lógica pura probada) y conserva las `FW_MAX_RELEASES` (6) más nuevas con binario de la placa; `fw_update_install_async(tag)` instala cualquiera de la lista (también tras un ERROR, sin volver a consultar). `fw_list_latest` = la estable más nueva (las pre-releases no cuentan como actualización). La pantalla (Configuración → Sistema, `config_screen.cpp`) y la web (`/update`, `?tag=`) usan la misma API.
  Corre en tareas de 16 KiB (TLS); el estado se consulta con `GET /api/fw/status`.
- **RAM para el TLS:** mbedTLS reserva en RAM interna (`CONFIG_MBEDTLS_INTERNAL_MEM_ALLOC` en Arduino 2.0.17) dos búferes de ~16,3 KiB y unos 10-15 KiB más. `tls_memory_ok()` lo comprueba **dentro** de la tarea (con su pila de 16 KiB ya restada): `TUNE_FW_TLS_MIN_BLOCK` (36.000 B de mayor bloque) y `TUNE_FW_TLS_MIN_FREE` (60.000 B libres). Hasta la 4.9.1 exigía 50.000 B de bloque medidos ahí, lo que equivalía a ~65 KiB antes de crear la tarea: con 133 KiB libres y bloque de 57 KiB (Sunton tras 11 h con el tiempo activado) no dejaba actualizar. Si un día falla el handshake con esos umbrales, subirlos (el fallo es inocuo: no se escribe nada).
- Protocolo con el hilo LVGL: `g_ota_request` → overlay e interfaz parada (`g_ota_active`): `loop()` no llama a `lv_timer_handler()`, solo a `ota_overlay_progress()`, que repinta cuando sube el porcentaje (GitHub: `fw_update_status()`; subida manual: `g_ota_up_done/total`); `g_ota_cancel` lo retira si falla.
- **Raíces TLS en dos grupos (`fw_update_ca.h`):** `FW_CAS_LETSENCRYPT` y `FW_CAS_OTRAS` (Sectigo, USERTrust, DigiCert). Se carga uno por conexión, por la RAM, y si el certificado no valida (`MBEDTLS_ERR_X509_CERT_VERIFY_FAILED`) `probar_otro_grupo()` repite con el otro y recuerda el que valió. **No volver a asociar un servidor a una sola entidad:** hasta la 4.12.0 `select_cas()` solo cargaba Sectigo/USERTrust para `api.github.com`, y la búsqueda dejó de funcionar en todos los equipos cuando GitHub pasó a Let's Encrypt (visto el 2026-12-30); esas versiones necesitan una subida manual por `/update`. Probado ese día en la Sunton: 4 de 4 consultas, una de ellas empezando por el grupo que no vale (IDF 4.4.7: mínimo de 88.420 B libres durante la conexión). Si GitHub pasa a una CA que no esté en ningún grupo, la descarga falla «cerrada» (la subida manual sigue funcionando): añadir la raíz nueva.
- Si se renombran los `.bin` del CI hay que actualizar `fw_asset_matches()` (y sus tests).

---

## Documentación (manual de usuario)

- Fuente en `docs/manual/` (Markdown, MkDocs Material para la web y pandoc + Paged.js para el PDF); `make docs` genera ambos. `docs/manual/README.md` lo explica; `.github/workflows/docs.yml` publica web (GitHub Pages, solo la última versión estable), PDF y ZIP adjuntos a la release.
- Orden: lo que ve la persona usuaria primero; la instalación del firmware (`14-…`) es el último capítulo técnico. **Al cambiar una pantalla, un ajuste o un comando de Telegram/web, actualizar el capítulo correspondiente en el mismo cambio.**
- **Página «¿Qué placa tengo?»** (`docs/manual/instalar/`, publicada en `/instalar/`): identifica la placa por USB e instala el firmware con Web Serial y esptool-js 0.8.1 (en `vendor/`; **no volver a la 0.7.1**: su `after("hard_reset")` no activa RTS y la rev. 3 se queda sin arrancar). Identificar solo lee: S3 → Sunton; P4 rev ≥ 3.0 → `_r3`; P4 anterior → busca en la flash la marca `DEYE_FW_ENV:` y, si no está, pregunta. Antes de `runStub()` hay que llamar a `postConnect()`, como hace `ESPLoader.main()`: si no, en un P4 conectado por su USB nativo el vigilante reinicia la placa a mitad de la lectura. **Instalar** graba con el stub: «desde cero» borra toda la flash y graba los cuatro ficheros; «actualizar» exige la tabla de `partitions.csv` y graba la aplicación en app0 y **después** otadata (si se corta con app1 en uso, sigue arrancando la versión anterior). Comprobado el 2026-12-30 en una rev. 3 (chip v3.2) con esptool-js 0.8.1, desde el navegador (prueba de Luis Ramón) y desde Node; medido con Node a 921600: stub y cambio de velocidad bien, borrado completo 32 s, grabación y verificación unos 30 s, arranca en 7-8 s. La página usa 460800. El firmware llega así: `build_release.yml` adjunta a la release un único `deye_monitor_usb_<tag>.zip` (uno solo, para no alargar la lista de ficheros que descarga el equipo) y `docs.yml` lo espera y lo copia a Pages con `tools/instalar/publicar.py`, que valida chip, marca, particiones y tamaño de flash. La página **no comprueba `DATA_MODEL_VERSION`**: instala la última estable aunque la placa lleve una de desarrollo más nueva. Al añadir una placa o cambiar `partitions.csv` o la marca, actualizar `placas.mjs`, `index.html`, `publicar.py` y el test (`node --test tools/instalar/placas.test.mjs`).
- Capturas en `docs/manual/img/`, regeneradas sin hardware con `tools/screenshots/capture-device.sh` (simulador LVGL del firmware, escenas en `sim/scenes.inc`) y `capture-web.sh` (páginas reales de `web_server.cpp` extraídas con `web/gen.py`). Un módulo de UI nuevo puede necesitar stubs en `sim/stubs.cpp`. `/admin` no tiene captura (HTML dinámico).

---

## CI, versión y constantes de ajuste

- `.github/workflows/ci.yml` (push a main y PR): `pio test -e native`, `pio check -e sunton_4827s043 --fail-on-defect=high --fail-on-defect=medium` (cppcheck sobre `src/`, config en `platformio.ini`; falla con defectos altos/medios, y sin esas opciones solo los muestra) y build de las 3 placas con informe de tamaño. `build_release.yml` sigue siendo solo para tags.
- `APP_VERSION` lo fija `scripts/git_version.py` desde `git describe` (`3.7.0` sobre el tag; `3.6.0+24.gSHA[.dirty]` en desarrollo; el `+…` lo ignora `fw_parse_version`). El valor de `config.h` es el respaldo.
- Umbrales/antirrebotes/tiempos con nombre en `src/tuning.h` (`TUNE_*`, sobreescribibles con `-D`); no volver a escribir números mágicos en alertas, antirrebotes o timeouts del logger.

---

## Tests

`pio test -e native` ejecuta tests Unity en el PC (sin hardware) sobre la lógica pura en headers sin
dependencias de Arduino: `solarman_proto.h` (CRC, frame, parseo de respuesta), `slot_avg.h`, `time_utils.h`,
`ring_index.h` (anillo circular + índice de días con búsqueda binaria + búsqueda por epochs, usados por `DataStore`),
`alerts_logic.h` (máquinas de estado de alertas solar/batería/red/logger + backoff, usadas por `solarmanTask`) y
`daily_tracker.h` (última lectura diaria buena por día, para cerrar el día). Ojo con los nombres: las cabeceras
Xtensa definen macros como `EPS` (rompe un `constexpr EPS`) y Arduino define `LOW`/`HIGH`.
No cubren la E/S real de LittleFS ni Telegram. Los headers deben compilar con C++11 (core Arduino del Sunton).
El entorno `native` lleva `ci_skip = true`. Toda lógica nueva que pueda ser pura debería ir en un header así.

---

## Protocolo SolarmanV5

- Frame de 36 bytes: header A5 + payload (inner header 15B + Modbus RTU 8B) + checksum + 0x15
- **Respuesta:** inner header es 14 bytes (no 15) → `DATA_OFFSET = 28`
- CRC Modbus FC=03 sobre registros Holding
- Conexión TCP, timeout 3s, sin keep-alive

### Registros verificados (SUN-6K-SG05)

**Instantáneos (base 169, count 23):**
```
Reg 169: grid_power   (signed, W)
Reg 178: load_power   (unsigned, W)
Reg 184: batt_soc     (%)
Reg 186: pv1_power    (W)
Reg 187: pv2_power    (W)   ← era 188, corregido
Reg 190: batt_power   (signed: positivo=descargando, negativo=cargando)
Reg 204: capacidad de batería configurada en el inversor, en Ah (verificado 2026-11-15: 628, lo fija el instalador;
         ver `bat_capacity.h`: Wh = Ah × tensión nominal, 51,2 V por defecto)
Otros leídos el 2026-11-15 sin confirmar: 201/202 = 5760 y 203 = 5520 (57,6 V y 55,2 V, tensiones de carga),
         205 = 4500 (45,0 V), 206/207 = 10/90
```

**Configuración del inversor (base 204, count 90, `inv_config.h`; verificada el 2026-12-19 contra los ajustes del inversor):**
```
Reg 210/211: A máx. de carga / descarga      Reg 217/218/219: % apagado / reinicio / batería baja
Reg 230: A de carga desde la red             Reg 232: carga desde la red (bit 0)
Reg 244: modo (0 selling first, 1 zero export to load, 2 zero export to CT)
Reg 248: time of use: bit 0 = activado, bits 1..7 = lunes..domingo (255→245 al desmarcar lunes y miércoles)
Reg 250-255: inicio de cada tramo (HHMM)     Reg 256-261: potencia (W)
Reg 268-273: SOC objetivo (%)                Reg 274-279: bit 0 = cargar desde la red (bit 2, sin identificar; no es «Gen», desmarcado en el panel)
Reg 243: patrón (0 batt first, 1 load first) · 245: W máx. de venta · 247: solar sell (bit 0) · 229: % de inicio de la carga de red — verificados con fotos del panel
Reg 280: funciones especiales; bit 8 = Grid Peak Shaving (límite de importación). Reg 293: ese límite (W). Verificados el 2026-12-20 (panel: activado, 3500 W ↔ 0x2100, 3500). 292 = 6000 (el del generador, sin usar)
Reg 22-24: reloj del inversor (bytes año-mes, día-hora, min-seg); no se usa
```
Es el mapa Deye **monofásico**; el trifásico (TOU en 148-177) no vale aquí. Un único programa de 6 tramos para todos
los días marcados. `SolarmanClient::readConfig()` lo lee en una petición dentro de la conexión abierta, cada
`TUNE_INV_CFG_PERIOD_MS` y al abrir Configuración → Batería del inversor (`g_inv_cfg_req`); se publica en `g_inv_cfg` bajo `g_mutex`.
**Escritura (fases 1 y 2; plan en la memoria del proyecto; FC 16 probado en el SG05 el 2026-12-19 con el mismo valor en el 244):** solo los registros de `inv_reg_rule()` (los verificados: 210, 211, 217-219, 229, 230, 232, 243-245, 247, 248, 250-261, 268-279, 280 bit 8, 293) y solo los bits de su máscara (el bit 2 de 274-279 se conserva). La pantalla manda el objetivo y los campos que cambia (`INV_F_*`, `g_inv_write_fields`); `runWrite()` los fusiona con la lectura recién hecha (`inv_config_merge()`) para no deshacer lo cambiado desde el panel entretanto. Flujo: `inv_config_validate()` → `inv_config_encode()` sobre el bloque recién leído → `inv_config_plan()` (bloques contiguos, interruptores 232/243/244/247/248 al final) → FC 16 (`solarman_build_write_frame`) → relectura y `inv_config_mismatch()`, un reintento. Lo ejecuta `SolarmanClient::runWrite()` dentro de `fetchAll()`; se pide con `g_inv_write_req`/`g_inv_write_target` y el resultado sale en `g_inv_write_result`. La respuesta OK del logger no prueba nada: solo cuenta la relectura.
`readBattCap()` (solo el 204) queda de respaldo si el bloque falla. `inv_batt_limits()` da los límites de la
estimación de batería: descarga hasta el SOC del tramo (o el de apagado), carga de red hasta el SOC del tramo.

**⚠️ Signo de batería:** positivo = descargando, negativo = cargando. El código original lo tenía al revés. Corregido en dashboard, web server y stats.

**Diarios (base 70, count 39, unidad 0.1 kWh):**
```
Reg 70:  batt_charge_kwh      (era 78, corregido)
Reg 71:  batt_discharge_kwh   (era 79, corregido)
Reg 76:  import_kwh           (estaban intercambiados con 77)
Reg 77:  export_kwh           (estaban intercambiados con 76)
Reg 84:  load_kwh
Reg 108: pv_kwh               (encontrado mediante dump, era calculado)
```

---

## Estructuras de datos

- `EnergyData` (solarman.h) — instantáneos live
- `DailyStats` (solarman.h) — totales diarios live
- `Record5Min` (data_store.h, 16 bytes, `#pragma pack(1)`) — registro cada 5 min en flash
- `HourlyRecord` (data_store.h, 32 bytes) — agregación horaria
- `DailyRecord` (data_store.h, 32 bytes) — totales del día

El signo de `batt_power`/`batt_w` y `grid_power`/`grid_w` sigue la convención de la tabla de bugs resueltos (positivo=descargando/importando).

**Conversión:** `daily_record_to_stats(dr)` → `DailyStats`

---

## Sistema de almacenamiento

### Capacidad (`STORE_DAYS` = 730 días = 2 años, en `data_store.h`)

| Fichero | Registros | Tamaño |
|---|---|---|
| `/raw.bin` | 730×288 = 210.240 | 3.285 KiB |
| `/hrly.bin` | 730×24 = 17.520 | 547 KiB |
| `/day.bin` | 730 | 23 KiB |
| Total | | ~3.855 KiB de 8.192 KiB |

Cambiar `STORE_DAYS` cambia la capacidad de los tres ficheros, del índice y de la caché
(y hace incompatibles las copias de seguridad de otra capacidad).

### `DataStore` — optimizaciones implementadas

- **File handles abiertos permanentemente** (no open/close en cada lectura)
- **Sin pre-alocación**: los ficheros crecen bajo demanda (pre-alocar agotaba los bloques LittleFS necesarios para los COW de metadatos)
- **Índice de días en PSRAM** (`DayIdx[]`, ordenado y estrictamente ascendente): `readDay()` busca por búsqueda binaria (`dayidx_find`)
- **Meta guardada cada 12 pushes** en raw; en hourly solo al añadir registro nuevo (las actualizaciones in situ del `DailyRecord` no reescriben la meta). Tras un corte, `begin()` recupera los registros que la meta no cuenta (`ring_recover_tail()`, `ring_index.h`: avanza mientras los epochs crecen). Un error de E/S al leer la meta (`MetaLoad::IO_ERROR`) no borra nada: `begin()` devuelve false. Llamar a `Store.flush()` antes de cualquier `ESP.restart()`
- **Tres buffers circulares independientes** con mismo número de días

### `PsramCache` — caché en PSRAM

| Caché | Días | Tamaño | Carga |
|---|---|---|---|
| Raw | 90 | 405 KiB | Eager últimos 7 + background |
| Hourly | 730 | 547 KiB | Eager últimos 7 + background |
| Daily | 730 | 23 KiB | Eager completo en `begin()` |
| DayIdx | 730 | 6 KiB | En `DataStore` |

**Total PSRAM usado:** ~1.000 KiB aprox. (sin contar buffers de LVGL)

La historia horaria completa está en PSRAM → **la gráfica diaria nunca toca flash**.

### Grabación y alertas (`solarman_task.cpp`, `recorder.cpp`, `alert_engine.cpp`)

Reparto (antes todo era una sola función en `main.cpp`):
- `solarman_task.cpp` — bucle de la tarea de red: WiFi/NTP/mDNS, sondeo del logger, publicación en `g_energy`/`g_daily`, backoff y redescubrimiento. Orquesta a los otros dos.
- `recorder.cpp` (`Recorder`) — todo el histórico: arranque, cierre de slot de 5 min, de hora y de día. Su estado (acumuladores, snapshots, `DailyTracker`) son miembros, no `static` de función.
- `alert_engine.cpp` (`AlertEngine`) — envuelve las máquinas de estado de `alerts_logic.h` con Telegram, banner, NVS y el aviso de espacio libre (`FsSpaceMonitor`, cada 15 min).
- `app_state.h` — globals compartidos con `main.cpp` (`g_cfg`, `g_mutex`, `g_energy`…) y `FlashGuard` (RAII sobre `g_flash_display_mutex`).

Detalles:
- Alineación exacta a slots de 5 min: `slot = epoch / 300`
- Registro en cambio de slot (`slot != _cur_5min_slot`): guarda la **media** de las muestras del periodo (`SlotAverager`, `slot_avg.h`), no la lectura puntual. El timestamp sigue siendo el inicio del slot que se abre
- `saveSessionState` (NVS) se escribe como mucho cada hora y en cada cambio de estado solar
- Agregación horaria al cambio de hora (media de potencias + acumulados al final). Tras un reinicio a mitad de hora el acumulador se siembra con los registros de 5 min ya guardados de esa hora
- `DailyRecord` actualizado en cada cambio de hora (parcial) y en medianoche (completo). Los totales salen de `DailyTracker` (`daily_tracker.h`): última lectura diaria BUENA por día local, no de `local_d` (a medianoche puede ser un fallo o ya los ceros del día nuevo)
- Los diarios se leen cada `POLL_DAILY_MS` (60 s; cada 10 s entre 23:58 y 00:02) **en la misma conexión TCP** que los instantáneos (`SolarmanClient::fetchAll`) — **crítico: deben seguir leyéndose para que `g_daily` y la cache estén actualizados**
- Con el logger caído: backoff del sondeo desde el 5º fallo (×2 hasta 60 s) y, tras ≥8 fallos, redescubrimiento por UDP 48899 (`logger_discovery.cpp`) verificado con lectura Modbus real. Hace un solo barrido (bloquea la tarea hasta ~20 s) y se retira si se lanza la búsqueda de la pantalla, que espera a que acabe (`logger_discover_running()`)
- Antigüedad del dato: `g_energy_ms` (bajo `g_mutex`) + `data_age()`/`format_age()` (`data_age.h`, umbral `TUNE_STALE_LOST_MS`), para `/api/data` (`live.age_s`, `live.stale`), Telegram y MQTT (`<prefix>/live`; los sensores con `MqttSensor.live` llevan `avty` doble con `avty_mode: all`)
- `Recorder` cierra horas y días por epoch (`local_hour_start()`, `local_midnight_of()`), no por número de hora o de día
- UI ↔ red: `g_energy_seq`/`g_daily_seq` (contadores incrementados bajo `g_mutex`); `loop()` copia bajo el mutex y redibuja fuera de él
- `loop()` alimenta el watchdog (`feedLoopWDT`, activado con `enableLoopWDT()` al final de `setup()`)
- `DataStore` mantiene en PSRAM los epochs de hourly y daily por posición física (`_hrly_eps`/`_day_eps`) para buscar sin leer flash
- Montaje de LittleFS: 3 reintentos; si ya montó antes (NVS `fs_ok`) y falla, solo formatea con pulsación larga de 2 s en la splash

---

## Arquitectura LVGL en PSRAM

`lv_conf.h` configura `LV_USE_STDLIB_MALLOC=LV_STDLIB_CUSTOM` apuntando a `psram_alloc.h/.cpp`, que implementa los 5 símbolos `lv_mem_*`/`lv_malloc_core`/`lv_free_core`/`lv_realloc_core` que LVGL 9 requiere (ver tabla de bugs — LVGL 9 necesita 5 símbolos, no 3). El draw buffer de LVGL se reserva en `main.cpp` (`heap_caps_malloc`, tamaño según `screenWidth`/`screenHeight`).

---

## Pantallas (6 tiles horizontales)

```
[Config] ←→ [Control] ←→ [Dashboard] ←→ [Chart] ←→ [Stats] ←→ [Perfil energía]
    0            1             2             3          4             5
```
Desde el 2026-12-19 (tras la v4.8.0) el inicio es la tile 2 (`TILE_IDX_DASH` en `main.cpp`): `setup()` hace `lv_tileview_set_tile(g_tile_dash, LV_ANIM_OFF)`
tras crearlas; los puntos, el botón de casa y la pista de «toca la casa» usan ese índice. Los `tiles[]` de `main.cpp` van en orden de posición.

### Control (tile 1) — `control_screen.cpp`
- Edita en vivo el modo (244, 243, 247, 245) y la batería (210, 211, 217-219, 232, 230, 229) en pestañas «Modo» y «Batería», y el horario (248, 250-279) en «Horario»: barra de 24 h, días y editor de tramo en `lv_layer_top()` (inicio acotado por los tramos vecinos, `inv_tou_start_bounds()`). Pestaña «Perfiles» (la primera): hasta 8 perfiles en NVS (`prof`, claves `p0..p7` + `active`; blob de 104 B con versión y CRC32 en `inv_profile.h`, lógica pura probada). Un perfil guarda grupos (`INV_G_MODE/BATT/TOU` → `inv_group_fields()`); aplicarlo es un borrador con esos campos y la misma revisión (`s_prof_pending`). «En uso» = `inv_profile_matches()` con la última lectura. Blob v2 (108 B) con el límite de importación en el grupo Modo; los v1 (104 B) se leen con `missing` = `INV_F_PEAK|INV_F_PEAK_W` y se reescriben como v1 si solo cambia nombre o grupos (`inv_profile_fields()`). Van en `/api/config/export`/`import` (`inv_profiles`, hex) y la importación avisa con `control_screen_profiles_changed()`.
- Borrador = `s_draft` + máscara `s_touched`; se valida con `inv_config_validate(inv_config_merge(g_inv_cfg, draft, mask))` y la fila del error (`inv_reg_field()`) va en rojo.
- Revisar → capa en `lv_layer_top()` con «actual > nuevo» y avisos; Aplicar pone `g_inv_write_*` y espera el resultado por `g_inv_write_seq` (se puede cerrar tras `TUNE_INV_WRITE_WAIT_MS`; mínimo `TUNE_INV_WRITE_MIN_GAP_MS` entre aplicaciones). Deshacer = los valores de `InvWriteResult::before` con la misma máscara, solo en RAM.
- Interruptor general «Permitir cambios en el inversor» (Configuración → Seguridad, NVS `inv_wr`, apagado por defecto, solo desde la pantalla táctil): sin él, solo consulta.
- **Control remoto (fase 5, `inv_remote.h/.cpp`)**: solo perfiles. Web `/control` + `/api/inv/{profiles,preview,apply,status}` (check_auth; apply con same-origin), Telegram `/perfiles`, `/perfil`, `/confirmar` (código de 4 cifras, 2 min, un intento) y select de HA por MQTT (`<prefix>/inv_profile[/set]`, solo con `MqttConfig.allow_profile`, NVS `mq_prof`). `inv_remote_apply()` repite las comprobaciones de la pantalla y pone `g_inv_write_*`; `inv_remote_poll()` (desde `loop()`) recarga perfiles cuando cambia `Storage.profilesVersion()`, calcula el perfil en uso y cierra la petición (marca `active`, avisa por Telegram). El PIN de la pantalla no se pide en remoto.
- PIN opcional (NVS `inv_pin`, 4 cifras, Configuración → Seguridad, solo táctil): `pin_gate()` lo pide antes de `ov_apply()` y de crear o tocar perfiles; lógica pura en `pin_lock.h` (desbloqueo `TUNE_INV_PIN_UNLOCK_MS`, bloqueo tras `TUNE_INV_PIN_MAX_FAILS`, doblando hasta ×16); se vuelve a bloquear al salir de la tile.

Indicador de posición: puntos de paginación en el borde inferior.

### Dashboard (tile 2, inicio)
- Barra superior 22px: reloj + autoconsumo instantáneo con color (verde≥80%, amarillo≥50%, rojo<50%)
- 4 tarjetas: Solar, Red, Batería (con barra SOC), Carga
- Autoconsumo = `(PV - export) / PV × 100` (solo cuando PV > 10W)

### Stats screen (tile 4)
- Dos donuts SVG: CONSUMO y PRODUCCIÓN
- Navegación día a día (± 6 días)
- Tap en título → volver a hoy (título en azul si no es hoy)
- Botón 📅 → `CalendarPopup`
- Hoy usa `g_daily` live; días anteriores usan `Cache.getDaily()`

**Fórmulas:**
- Solar directo = `load - discharge - import` (mín 0)
- Autoconsumo = `pv - export - batt_charge` (mín 0)

### Perfil de energía (tile 5) — `energy_profile.cpp`
- Reemplaza a la antigua pantalla Summary semanal. Vista mensual: una barra por día
- Mitad superior: PV + importación + descarga de batería; mitad inferior (negativa):
  consumo + exportación + carga de batería (valores diarios de `Cache.getDaily()`)
- Navegación mes a mes; escala Y automática con gridlines cada `EP_GRID_STEP` kWh

### Chart screen (tile 3)
- `lv_chart` con 5 series: PV, Grid, Bat, Carga, SOC
- Datos: `HourAgg` desde `Cache.getHourly()` (sin agregación en tiempo real)
- Labels eje Y con `add_y_labels()` en contenedor con `LV_OBJ_FLAG_OVERFLOW_VISIBLE`
- Popup al pulsar: línea vertical + valores de la hora
- **Fix medianoche:** `chart_screen_tick()` compara `day_epoch_from_offset(0)` con `s_day_epoch_loaded`
- **Fix eventos fantasma:** flag `s_chart_updating` durante `update_charts()`
- **Fix click:** usar `LV_EVENT_PRESSED` (no `LV_EVENT_CLICKED`) con `lv_chart_get_pressed_point()`
- **Fix scroll accidental:** `lv_obj_remove_flag(chart, LV_OBJ_FLAG_GESTURE_BUBBLE)`

### Config screen (tile 0)
- Disposición fija (desde la 4.10): barra superior (`CFG_TOP_H` = `NAV_H`, título «‹ Sección» a la izquierda junto a la casa de `main.cpp`, hace de «volver») y área desplazable `s_body` (menú y secciones son hijos suyos; la pantalla ya no se desplaza). Con el teclado abierto `s_body` gana un relleno inferior de su altura y el campo enfocado sube (`kb_show_for()`); usar siempre `kb_hide()`. La zona horaria sube al tope al pulsarla (PRESSED, antes de abrir) y deja un hueco debajo.
- Menú de **9 tarjetas en 3×3** (desde la 4.11; enum `SEC_*`, mismo orden que las escenas `cfgsN` de `tools/screenshots`): WiFi y red, Inversor (IP/serie del logger y estado de la conexión, por `g_energy_seq`), Mi instalación (potencias, capacidad y tensión de la batería), Pantalla (brillo, reposo, reloj y la gráfica), Tiempo (`weather_geo.cpp`), Avisos (Telegram y MQTT, `Storage.saveMqttConfig` solo si cambia; la tarea MQTT lo recoge en ≤5 s), Seguridad (clave web, `inv_wr`, PIN), Sistema (actualizaciones `fw_update_*` repintadas cada 0,5 s con la sección abierta, información, Reiniciar y Borrar historial) y Batería del inversor (`inverter_view.cpp`, solo consulta, con «Cambiar en Control» → `config_screen_set_nav()`). `layout_menu(body_h)` reparte las celdas según la altura del área (título en 1-2 líneas, resumen en 1-2). Las secciones son columnas flex sin título (helpers `sec_row`, `field_row`, `check_row`, `slider_row`, `help_row`, `heading`); Batería del inversor no es flex (posiciones absolutas de `inverter_view_build(sec, y0)`).
- **Cambios sin guardar**: `populate()` pone lo guardado en todos los widgets (al iniciar y con Descartar); `dirty_rebase()` toma una huella FNV de cada sección (`hash_obj`: texto, casillas, deslizadores, desplegables; `CFG_NOT_SETTING` = `LV_OBJ_FLAG_USER_1` excluye búsqueda y versión a instalar; Tiempo suma `s_wx_place`) y `config_screen_tick()` la compara cada 300 ms (`dirty_poll`). Con cambios: punto ámbar en las tarjetas y barra inferior `s_bar` (Descartar · «Sin guardar: …» · Guardar, o «Guardar y reiniciar» si `restart_needed()`); sin cambios, la barra se oculta y `s_body` llega hasta los puntos (`CFG_BODY_FULL_H`). `config_screen_set_active(false)` (desde el tileview de `main.cpp`) avisa si se sale con cambios. Los mensajes van en avisos flotantes (`set_status` → `ui_toast_*`).
- **Ajustes cambiados fuera de la pantalla** (web, Telegram, IP redescubierta): `Storage.configVersion()` sube con cada `save*` de esos ajustes; `config_screen_tick()` recarga los campos (`load_saved()`) si no hay nada a medio editar, y `save_btn_cb()` escribe **solo las secciones con cambios** (`changed(SEC_…)`). Un ajuste nuevo debe guardarse dentro del bloque de su sección, y su `save*` subir `_cfg_ver`. El panel usa la misma versión para el fondo de escala de los medidores (`load_limits()`).
- Deslizadores con el valor tocable: abre `ui_picker_open()` (`ui_picker.cpp`, el selector de rueda que comparte con Control). Teclados con `ui_keyboard_style()` (letra `FONT_NORMAL`).
- **Fix secciones:** `lv_obj_remove_flag(card, LV_OBJ_FLAG_SCROLLABLE)` para propagar gestos al padre
- **Teclado en `lv_layer_top()`** (NO en `lv_scr_act()` — causa crash al eliminar splash)
- **WiFi e Inversor** se eligen con una tarjeta (`choice_card()`), que abre ese paso del asistente (`wizard_open_wifi()` / `wizard_open_logger()` de `setup_wizard.h`, modo `single()`) y recibe el dato ya comprobado. El valor vive en campos ocultos (`hidden_field()`), que siguen contando para la huella de cambios, las reglas y el guardado. Con el paso abierto, `wifi_service()` no reconecta; al cancelar o descartar, `wizard_restore_wifi()` vuelve a la red guardada. Mientras hay una búsqueda (`logger_search_running()`), `solarmanTask` no sondea: el stick atiende una conexión a la vez.
- Guardar: solo reinicia si cambian WiFi, IP/serie del logger, mDNS o zona horaria (`restart_needed()`); el resto se aplica en caliente

### Splash screen
- Creada sobre pantalla separada, cargada con `lv_scr_load()`
- `splash_finish()` usa `lv_scr_load_anim(..., auto_del=true)` → elimina el splash
- `lv_timer_handler()` + `delay(5)` en cada `splash_update()` para render inmediato
- **Pasos:** LittleFS → DataStore → PSRAM Cache → NTP → WiFi (no bloqueante) → Webserver → Telegram

### Asistente de primer arranque — `setup_wizard.cpp`
- Capa en `lv_layer_top()`: el cuerpo se reconstruye entero (`render()`) y encima van la capa de escribir un dato (`entry_*`) y la de espera (`busy_*`). `tick_cb` (200 ms) sigue la búsqueda de redes, la conexión y la del datalogger. No guarda nada hasta el final.
- Conexión: `WifiAttempt` (`wifi_attempt.h`, puro y probado) decide reintentos y motivo del fallo con los avisos `STA_DISCONNECTED`; mientras dura, la reconexión automática va desactivada. La desconexión propia (`ASSOC_LEAVE`) llega con retraso y no es un fallo: reintentar enseguida por ella cortaba la conexión nueva (solo se repite a los `WIFI_ATTEMPT_OWN_MS`).
- Datalogger: `logger_search.h/.cpp` (tarea única, compartida con Configuración → Inversor) → `logger_scan()` + `logger_probe()`. **El número de serie no hace falta**: el stick rechaza una lectura firmada con el serie 0, pero contesta con el suyo en la cabecera (`logger_read_serial()`, visto en un LSW-3 real).
- Teclado propio con fila de cifras en los modos `USER_1/USER_2` (los mapas de LVGL son globales: no tocar los normales).
- El reloj en reposo no sale con el asistente abierto ni sin hora: `FONT_CLOCK` solo tiene cifras y «:».
- Capturas: escenas `wiz_*` de `tools/screenshots`.

### Tiempo (opcional) — `weather.cpp`, `weather_ui.cpp`
- Tarea `weather` (núcleo 0, `TUNE_WX_STACK` = 6 KiB): Open-Meteo por **HTTP** (`api.open-meteo.com:80`, sin TLS a propósito: RAM de la Sunton) cada `TUNE_WX_PERIOD_MS`; caduca a `TUNE_WX_STALE_MS`. Recarga al cambiar `Storage.weatherConfigVersion()`. **Nada en RAM interna por consulta**: el cuerpo se lee del socket (HTTP/1.0) a un búfer fijo en PSRAM y ArduinoJson usa un asignador de PSRAM (con String y el asignador por defecto fragmentaba la RAM interna cada 30 min). No consulta mientras `g_fw_tls_busy`/`g_ota_request`/`g_ota_active`. El log de cada consulta da la pila libre.
- Lógica pura y probada: `weather_logic.h` (iconos WMO, colores, textos, estimación kWh = MJ/3,6 × kWp × 0,8 con la radiación sobre el plano de las placas —`WxDay::poa_mj`, suma de la horaria `global_tilted_irradiance`, que Open-Meteo no da por días—; la horizontal, `rad_mj`, solo de respaldo: en invierno se queda casi en la mitad) y `weather_parse.h` (ArduinoJson; aparte para que la UI y el simulador no dependan de ella).
- UI: insignia en la barra del panel (al tocarla, `weather_popup_open()` en `lv_layer_top()`; la hora de la muestra pasa a «Act. HH:MM» tras el reloj y se oculta si no cabe) y en el reloj en reposo. Fuentes `lv_font_wx_<N>` (iconos Font Awesome 5 + «°», el resto por `fallback` a Montserrat N; la de 72 lleva sus cifras) generadas con `tools/fonts/gen_weather_fonts.sh`.
- Ajustes: Configuración → Tiempo y `/admin`; van en la copia de configuración, con el nombre de la localidad (`WeatherConfig::place`, NVS `wx_place`; se borra al escribir las coordenadas a mano). Búsqueda de localidad: en la web la hace el navegador; en la pantalla, `weather_geo.cpp` (tarea breve `wx_geo`, `TUNE_WX_GEO_STACK`, HTTP a `geocoding-api.open-meteo.com:80`, cuerpo y JSON en PSRAM; `wx_geo_parse()` en `weather_geo_parse.h` y ruta/nombres en `weather_logic.h`, probados en nativo).

### Sonda interior (opcional) — `indoor_sensor.cpp`, `sht4x.h`
- SHT40 en `Wire1` (0x44, 50 kHz por el cable de 1 m), aparte del táctil (`Wire`). Pines `INDOOR_SDA/SCL` en `config.h`: JC1060P470 1/2, JC4880P443C 52/51 (en las dos, JP1 pines 7 y 9, tras 3V3=3 y GND=5: mismo cable), Sunton 17/18 (conector P4). Fuentes: esquema `JC1060P470C_I_W_Y-V1.0.pdf` de Guition; mapa de JP1 de terceros para la 4,3"; espboards y esp3d para la Sunton (discrepan en el orden de los contactos). **Sin probar en placa.**
- Sin ajuste ni tarea: `indoor_tick()` desde `loop()` (petición y, ≥15 ms después, lectura; timeout de 20 ms). Sondea solo la dirección antes de la orden para no llenar el log de Arduino 3 sin sonda. `indoor_get()` lee una palabra de 32 bits (`indoor_pack`), válida desde cualquier núcleo. Constantes `TUNE_INDOOR_*`.
- UI: `s_lbl_in` del reloj, fila propia en la previsión, `wx_badge_set_indoor()` en la barra solo sin tiempo (cede la humedad antes que «Act.»), fila en Sistema. MQTT: `MQTT_INDOOR_SENSORS`, anunciados al detectarla. No se guarda en el histórico.

### Calendar popup
- Creado sobre `lv_layer_top()` con overlay semitransparente
- 42 celdas pre-creadas y reutilizadas al navegar meses
- Color verde = tiene datos (`Cache.dayHasData()`, sobre la caché diaria en PSRAM)
- Días desactivados: futuros y anteriores al primer registro disponible
- `cache.getOldestDailyEpoch()` para el límite inferior

---

## Sistema de backlight

```cpp
// arduino-esp32 3.x:
ledcAttach(pin, 10000, 8);   // 10kHz, 8bit
ledcWrite(pin, duty);
```

**Lógica de prioridad:**
```
¿Toque reciente (< inactividad_timeout)?
  → brillo normal (ignora horario nocturno)
¿Sin toque y (horario_nocturno OR inactividad_activa)?
  → brillo reducido
```

Transición suave: ±8 duty cada 16ms → ~160ms de rango completo.

**`begin()` debe llamarse DESPUÉS de `setup_display()`** porque el driver puede llamar a `digitalWrite()` que desconecta LEDC.

---

## Servidor web

### Rutas
- `GET /` — Dashboard HTML con AJAX (no recarga)
- `GET /chart` — Gráfica Chart.js con actualización incremental
- `GET /api/data` — JSON live + daily
- `GET /api/history` — Histórico (5min/hourly/daily, con `from_ts` para incrementales)
- `GET /api/status` — Estado del almacenamiento
- `GET /update` — Formulario OTA
- `POST /update` — Recepción del .bin y flasheo
- `GET /control` + `/api/inv/*` — Aplicar perfiles del inversor (tras la contraseña)

### Bug conocido y resuelto
`handle_api_data()` usaba `s_daily` (puntero a `g_daily`) que puede estar desactualizado. Fix: leer primero desde `Cache.getDaily(today_ep)` y hacer fallback a `s_daily`.

### Gráfica `/chart`
- Granularidad 5min con actualización incremental (`from_ts`)
- `window._hourly_n[h]` calculado en cliente contando registros de 5min por hora
- Cambio de día automático a las 00:00:05 via `setTimeout`

---

## Bot de Telegram

**Librería:** `witnessmenow/Universal-Arduino-Telegram-Bot @ ^1.3.0` + `bblanchon/ArduinoJson @ ^7.0.0`

```cpp
WiFiClientSecure client;
client.setInsecure();
client.setBufferSizes(4096, 1024);   // evita OOM en handshake TLS
UniversalTelegramBot bot(token, client);
```

**Stack tarea:** 16 KiB (requerido por TLS + ArduinoJson)

**Seguridad:** solo responde al `chat_id` configurado.

### Comandos implementados
`/estado`, `/bateria`, `/hoy`, `/dia YYYYMMDD`, `/semana`, `/mes`, `/anio`, `/sistema`, `/umbral N`, `/silenciar`, `/activar`, `/perfiles`, `/perfil`, `/confirmar`, `/ayuda`

### Alertas proactivas
Encoladas via `xQueueSend` desde `solarmanTask`, procesadas en la tarea del bot:
`BATT_LOW`, `BATT_RECOVERED`, `SOLAR_START`, `SOLAR_STOP`, `LOGGER_FAIL`, `GRID_OUTAGE`, `GRID_RESTORED`, `TEST`

Un mensaje solo sale de su cola cuando se ha enviado (`xQueuePeek` + `send_or_retry()`: 5 s doblando hasta 5 min, 13 intentos, sin Markdown desde el tercero; si salió pero no hubo respuesta, 3 intentos, porque puede haberse entregado: `telegram_retry.h`, probado en nativo); `AlertMsg::ts` es la hora del suceso, que se añade si sale con ≥5 min de retraso. `Telegram.setCredentials()` se aplica en caliente y arranca la tarea si no existía.

---

## NVS (namespace "cfg")

| Clave | Tipo | Contenido |
|---|---|---|
| `ssid`, `pass` | String | Credenciales WiFi |
| `lip`, `lserial` | String/ULong | IP y serie del datalogger |
| `ch_auto`, `ch_kw` | Bool/UChar | Config gráfica |
| `bl_norm`, `bl_red` | UChar | Brillo normal/reducido % |
| `bl_inact`, `bl_isecs` | Bool/UChar | Inactividad |
| `bl_night`, `bl_nstart`, `bl_nend` | Bool/UChar | Horario nocturno |
| `tg_token`, `tg_chatid` | String | Credenciales Telegram |
| `tg_batt`, `tg_solar`, `tg_grid`, `tg_logger` | UChar/Bool | Config alertas |
| `session` | Bytes | Último epoch grabado (recovery) |
| `inv_wr` | Bool | Permitir cambios en el inversor (pantalla Control) |
| `inv_pin` | String | PIN de 4 cifras de la pantalla Control (vacío o ausente: sin PIN) |
| `p0`..`p7`, `active` (namespace `prof`) | Bytes/Char | Perfiles del inversor y el último aplicado |
| `mq_prof` | Bool | Home Assistant puede cambiar el perfil del inversor (MQTT) |
| `wx_on`, `wx_lat`, `wx_lon`, `wx_kwp` | Bool/Float | Tiempo: activado, coordenadas y kWp de las placas |
| `wx_tilt`, `wx_az` | UChar/Short | Placas: inclinación (0-90, 30 por defecto) y orientación en grados de Open-Meteo (0 = sur, -90 = este), uno de ocho rumbos |
| `wx_place` | String | Localidad elegida en la búsqueda (vacía o ausente: coordenadas a mano) |

---

## Constantes configurables y macros de escala

Ver `src/config.h` (defaults de app/WiFi/logger/NTP/polling, y fuentes/resolución sobreescribibles desde `platformio.ini` con `-D`) y `src/ui_constants.h` (macros `SX()`/`SY()`/`SS()` para escalar la UI a la resolución de cada placa).

---

## Tareas FreeRTOS

| Tarea | Core | Stack | Función |
|---|---|---|---|
| `loop()` | 1 | Sistema | LVGL render, UI updates, backlight |
| `solarmanTask` | 0 | 8 KiB | Polling inversor cada 5s, grabación |
| `webserver_task` | 0 | 8 KiB | HTTP server con `server.handleClient()` |
| `telegram_bot` | 0 | 16 KiB | Polling bot + alertas proactivas |
| `cache_bg` | 0 | 4 KiB | Carga background de caché hourly |

**Mutex `g_mutex`:** protege `g_energy`, `g_daily`, `g_energy_ready`, `g_daily_ready`.

**Variables globales compartidas:**
```cpp
EnergyData        g_energy{};
DailyStats        g_daily{};
SemaphoreHandle_t g_mutex;
volatile bool     g_energy_ready = false;
volatile bool     g_daily_ready  = false;
AppConfig         g_cfg{};           // cargada desde NVS en setup()
volatile bool     g_wifi_connected = false;
uint32_t          g_uptime_start = 0;
lv_obj_t*         g_main_screen = nullptr;
lv_obj_t*         g_tile_chart  = nullptr;
lv_obj_t*         g_tile_stats  = nullptr;
lv_obj_t*         g_tile_summary= nullptr;
```

---

## WiFi no bloqueante

`setup()` solo llama `WiFi.begin()` y continúa. `solarmanTask` gestiona:
1. Si `WL_CONNECTED` → continuar
2. Si no → reintentar cada 15s con `WiFi.disconnect()` + `WiFi.begin()`
3. Al conectar → esperar NTP hasta 10s (no bloqueante para LVGL)

---

## CI/CD (GitHub Actions)

- Trigger: `push` de tags `v*`
- Detecta entornos automáticamente desde `platformio.ini` via `.github/scripts/get_envs.py`
- Builds en paralelo por entorno con cache del toolchain
- Crea GitHub Release con todos los `.bin` adjuntos
- `ci_skip = true` en un entorno lo excluye del CI
- Prereleases automáticos si el tag contiene guión (`v1.1.0-beta`)

---

## Bugs importantes resueltos

| Bug | Causa | Fix |
|---|---|---|
| Respuesta incompleta 78/79 bytes | Inner header respuesta V5 es 14B, no 15B | `DATA_OFFSET = 28` |
| PV2 siempre 0 | Registro era 188, debe ser 187 | `IDX_PV2_POWER = (187-REG_BASE)` |
| Import/Export intercambiados | Reg 76=import, 77=export (al revés) | Swap de defines |
| Signo batería invertido | El código interpretaba positivo=cargando | Corregido: positivo=descargando |
| Crash al abrir teclado | Teclado creado en splash, eliminado con él | Usar `lv_layer_top()` |
| Eventos fantasma en chart | `lv_chart` dispara PRESSED al actualizar datos | Flag `s_chart_updating` |
| Scroll accidental entre tiles | Gesto burbujea del chart al tileview | `remove_flag(GESTURE_BUBBLE)` |
| Pantalla negra con canvas LVGL 9 | `lv_canvas_draw_*` eliminado en v9 | Revertido a `lv_chart` |
| `ledcAttach` no definido | API arduino-esp32 2.x vs 3.x | Ifdef por `ESP_ARDUINO_VERSION_MAJOR` |
| Donuts web vacíos | `fetchDailyStats()` no se llamaba | Añadida llamada + `g_daily` actualizado |
| `vTaskDelay` fuera del bucle | Código inalcanzable → CPU al 100% | Movido dentro de `for(;;)` |
| Crash SummaryScreen al deslizar | `lv_obj_clean()` durante animación | Patrón `s_needs_reload` en `tick()` |
| LVGL linker error `lv_mem_init` | LVGL 9 requiere 5 símbolos, no 3 | Añadir `lv_mem_init` y `lv_mem_deinit` |
| Cursor textarea no parpadea | Teclado sin grupo de foco | `lv_group_create()` + `lv_indev_set_group()` |
| JC4880P443C: pantalla negra, sin log, sin backlight | Timings DSI del datasheet oficial incorrectos + sin pin RST → `gfx->begin()` colgado enviando comando 0xBC de la secuencia ST7701 | Timings verificados de ESPHome (`vsync_front_porch=166`, no 16) + `rst=GPIO5` |
| JC4880P443C: imagen entrelazada/rota | `esp_lcd_panel_draw_bitmap` copia en bruto con stride nativo del panel (480px), incompatible con rotation=1 (buffer LVGL a 800px) | Flush vía `gfx->draw16bitRGBBitmap()` en vez de DMA2D directo |
| JC4880P443C: táctil totalmente descalibrado | `TAMC_GT911` configurado con dimensiones lógicas (800×480) en vez de físicas (480×800) → `width-x_raw` con width erróneo, valores desbordan uint16 | Constantes `TOUCH_GT911_CFG_W/H` separadas de `TOUCH_MAP_X1/X2/Y1/Y2`, calibradas empíricamente |

---

## Ficheros del proyecto

Todo el código vive en `src/` (un fichero `.h/.cpp` por subsistema: pantallas, protocolo Solarman, almacenamiento, backlight, web server, Telegram, etc. — ver `ls src/`). CI en `.github/workflows/build_release.yml` + `.github/scripts/get_envs.py`.

### Convenciones

- **Unidades de tamaño:** KiB y MiB (múltiplos de 1.024) en pantalla, web, Telegram, logs, comentarios y documentación, no las decimales. Los campos `…_kb` de `/api/status` son KiB y conservan el nombre por compatibilidad.
- **Logs:** usar `APP_LOGE/W/I/D("Tag", "fmt", ...)` (`safe_serial.h`), no `DBGSERIAL.printf` suelto. Nivel de compilación `APP_LOG_LEVEL` (defecto INFO=3; `-DAPP_LOG_LEVEL=4` para ver DEBUG). Lo que ocurre en cada ciclo de 5 s va en DEBUG.
- **Flags de LVGL:** `ui_flag_on/off/is(obj, LV_OBJ_FLAG_…)` (`ui_flags.h`), no `lv_obj_add_flag/remove_flag/has_flag`: obsoletas en LVGL 9.6 (Guition), y sus sustitutas no existen en 9.5 (Sunton). Un flag nuevo necesita su línea en esa cabecera.
- **Configuración:** `Storage.load*()` devuelve copias de una caché en RAM; cualquier `Storage.save*()` la invalida. No escribir claves del namespace `cfg` por fuera de `Storage` o la caché quedaría obsoleta.
- **Servir contenido grande por web:** `server.send_P(...)` (o `sendContent` por trozos), nunca `server.send(code, type, const char*)`: ese copia todo el contenido a un `String`.
- **Compilar varias placas seguidas:** PlatformIO reinstala `tool-esptoolpy`/toolchain al saltar entre la plataforma de la Sunton y la de las P4 y la primera pasada puede dar `TypeError ... NoneType`; repetir el comando. No pasa en CI (un job por entorno).

---

## Estado actual del proyecto

El proyecto está **funcional y estable**. Las últimas sesiones de trabajo se centraron en:

1. Optimización del almacenamiento (Record5Min 32→16 bytes, file handles persistentes, índice días)
2. Ampliación a 1.461 días con las tres estructuras sincronizadas
3. Bot de Telegram con UniversalTelegramBot sustituyendo implementación propietaria
4. Calendario mensual en tres pantallas con días coloreados
5. Volver a hoy con tap en el título (color azul cuando no es hoy)
6. Fix medianoche en chart_screen
7. GitHub Actions para CI/CD con releases automáticos
8. README.md completo

**Pendiente / posibles mejoras futuras:**
- Exportación de datos a CSV desde la web
- Favicon y título en pestaña del navegador web

**Backlog de mejoras numeradas (DEYE-NN):** ver la memoria del proyecto (`mejoras_backlog.md`).
