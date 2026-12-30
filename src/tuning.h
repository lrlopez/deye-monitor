#pragma once
// Constantes de ajuste (umbrales, antirrebotes y tiempos) que antes estaban dispersas
// como números mágicos (DEYE-64). Sin dependencias de Arduino: las usan tanto el
// firmware como la lógica pura probada en `pio test -e native`.
//
// Cada una se puede sobreescribir desde platformio.ini con -DTUNE_xxx=valor.
// Las lecturas son una cada POLL_INTERVAL_MS (5 s por defecto).

// ── Alertas (alerts_logic.h) ─────────────────────────────────────────────
#ifndef TUNE_SOLAR_START_W
  #define TUNE_SOLAR_START_W        50     // W: la producción empieza por encima de esto
#endif
#ifndef TUNE_SOLAR_STOP_W
  #define TUNE_SOLAR_STOP_W         20     // W: y termina por debajo de esto
#endif
#ifndef TUNE_SOLAR_DEBOUNCE
  #define TUNE_SOLAR_DEBOUNCE        3     // lecturas seguidas para confirmar inicio/fin (15 s)
#endif
#ifndef TUNE_GRID_OUTAGE_READINGS
  #define TUNE_GRID_OUTAGE_READINGS 12     // lecturas con red = 0 W para dar un corte (60 s)
#endif
#ifndef TUNE_LOGGER_FAIL_READINGS
  #define TUNE_LOGGER_FAIL_READINGS  5     // fallos seguidos antes de avisar de que el logger no responde
#endif
#ifndef TUNE_FS_WARN_BELOW_PCT
  #define TUNE_FS_WARN_BELOW_PCT    10     // % libre de flash por debajo del cual se avisa
#endif
#ifndef TUNE_FS_REARM_ABOVE_PCT
  #define TUNE_FS_REARM_ABOVE_PCT   15     // % libre con el que se vuelve a armar el aviso
#endif

// ── Indicadores (energy_metrics.h) ───────────────────────────────────────
#ifndef TUNE_CO2_KG_PER_KWH
  #define TUNE_CO2_KG_PER_KWH     0.15f    // kg CO2 por kWh del mix eléctrico (orden de magnitud para España)
#endif

// ── Autonomía de la batería (battery_estimate.h) ─────────────────────────
#ifndef TUNE_BATT_MIN_SOC
  #define TUNE_BATT_MIN_SOC         10     // %: límite de descarga del inversor (ajústalo al de tu instalación)
#endif
#ifndef TUNE_BATT_ETA_MIN_W
  #define TUNE_BATT_ETA_MIN_W      100     // W: por debajo no se estima (batería en reposo)
#endif
#ifndef TUNE_BATT_ETA_MAX_H
  #define TUNE_BATT_ETA_MAX_H       48     // h: estimaciones mayores no se muestran
#endif

// ── Temperatura del inversor y informe diario (alerts_logic.h, alert_engine.cpp) ──
#ifndef TUNE_OVERTEMP_C
  #define TUNE_OVERTEMP_C           65     // °C del radiador: aviso por encima de esto
#endif
#ifndef TUNE_OVERTEMP_REARM_C
  #define TUNE_OVERTEMP_REARM_C     60     // °C: el aviso se rearma por debajo de esto (histéresis)
#endif
#ifndef TUNE_OVERTEMP_READINGS
  #define TUNE_OVERTEMP_READINGS     2     // lecturas seguidas (la temperatura se lee cada 60 s)
#endif
#ifndef TUNE_DAILY_REPORT_HOUR
  #define TUNE_DAILY_REPORT_HOUR    21     // hora local a la que sale el informe diario de Telegram
#endif

// ── Comunicación con el logger (solarman.cpp) ────────────────────────────
#ifndef TUNE_LOGGER_TIMEOUT_MS
  #define TUNE_LOGGER_TIMEOUT_MS  3000     // ms: conexión TCP y espera de la respuesta
#endif
// Configuración del inversor (batería, modo y programación): cambia muy poco, así que se lee de tarde en
// tarde y siempre en una conexión que ya está abierta para los datos instantáneos.
#ifndef TUNE_INV_CFG_PERIOD_MS
  #define TUNE_INV_CFG_PERIOD_MS  600000UL // ms entre lecturas
#endif
#ifndef TUNE_INV_CFG_FIRST_MS
  #define TUNE_INV_CFG_FIRST_MS    60000UL // ms entre intentos mientras no se ha leído ninguna vez
#endif
#ifndef TUNE_INV_CFG_FAIL_MS
  #define TUNE_INV_CFG_FAIL_MS   3600000UL // ms entre intentos tras 3 fallos seguidos (modelo no compatible)
#endif
#ifndef TUNE_INV_CFG_MIN_GAP_MS
  #define TUNE_INV_CFG_MIN_GAP_MS  30000UL // ms mínimos entre lecturas al abrir la pantalla
#endif

// Escritura de la configuración del inversor (inv_config.h): techos que DeyeRT no deja superar, más
// estrictos que los del propio inversor. Ajústalos a tu batería (BMS) y a la potencia de tu modelo.
#ifndef TUNE_INV_MAX_BATT_A
  #define TUNE_INV_MAX_BATT_A      120     // A: carga, descarga y carga desde la red
#endif
#ifndef TUNE_INV_MAX_W
  #define TUNE_INV_MAX_W          6000     // W: potencia de un tramo horario (SUN-6K)
#endif
#ifndef TUNE_INV_MAX_PEAK_W
  #define TUNE_INV_MAX_PEAK_W     12000    // W: techo del límite de importación (Grid Peak Shaving, 293)
#endif
#ifndef TUNE_INV_MIN_PEAK_W
  #define TUNE_INV_MIN_PEAK_W     500      // W: con el límite activado, no menos (con 0 no entraría nada de la red)
#endif
#ifndef TUNE_INV_MIN_SOC
  #define TUNE_INV_MIN_SOC           5     // %: mínimo para los SOC de apagado, batería baja y reinicio
#endif
#ifndef TUNE_INV_WRITE_MIN_GAP_MS
  #define TUNE_INV_WRITE_MIN_GAP_MS 10000UL // ms mínimos entre dos aplicaciones desde la pantalla Control
#endif
#ifndef TUNE_INV_PIN_UNLOCK_MS
  #define TUNE_INV_PIN_UNLOCK_MS    300000UL // ms que dura el PIN de Control tras acertarlo (o hasta salir de la pantalla)
#endif
#ifndef TUNE_INV_PIN_MAX_FAILS
  #define TUNE_INV_PIN_MAX_FAILS    5        // fallos seguidos antes de bloquear el teclado del PIN
#endif
// ── Tiempo (Open-Meteo) ───────────────────────────────────────────────────
#ifndef TUNE_WX_PERIOD_MS
  #define TUNE_WX_PERIOD_MS     1800000UL  // consulta normal: cada 30 min
#endif
#ifndef TUNE_WX_RETRY_MS
  #define TUNE_WX_RETRY_MS       300000UL  // tras un fallo: a los 5 min
#endif
#ifndef TUNE_WX_STALE_MS
  #define TUNE_WX_STALE_MS      10800000UL // sin actualizar en 3 h: se deja de mostrar
#endif
#ifndef TUNE_WX_STACK
  #define TUNE_WX_STACK              6144  // B de pila de la tarea del tiempo (RAM interna); HTTP sin TLS
#endif
#ifndef TUNE_WX_BODY_MAX
  #define TUNE_WX_BODY_MAX           8192  // B máximos de la respuesta de Open-Meteo (búfer en PSRAM; suele ser ~2 KiB)
#endif
// ── Sonda interior (SHT40, indoor_sensor.cpp) ─────────────────────────────
#ifndef TUNE_INDOOR_PERIOD_MS
  #define TUNE_INDOOR_PERIOD_MS     10000UL // entre medidas
#endif
#ifndef TUNE_INDOOR_RETRY_MS
  #define TUNE_INDOOR_RETRY_MS      10000UL // sin sonda o tras un fallo: volver a probar
#endif
#ifndef TUNE_INDOOR_LOST_FAILS
  #define TUNE_INDOOR_LOST_FAILS        6   // fallos seguidos (~1 min) antes de dejar de mostrar el último valor
#endif
#ifndef TUNE_INDOOR_I2C_HZ
  #define TUNE_INDOOR_I2C_HZ        50000   // lento a propósito: 1 m de cable y resistencias de 10 kΩ
#endif
#ifndef TUNE_INDOOR_I2C_TIMEOUT_MS
  #define TUNE_INDOOR_I2C_TIMEOUT_MS   20   // ms: lo más que puede parar la pantalla un bus averiado
#endif
// ── Actualización desde GitHub: RAM interna mínima para el TLS ─────────────
// Se mide DENTRO de la tarea de la consulta/instalación, con sus 16 KiB de pila ya reservados. mbedTLS
// reserva en RAM interna (CONFIG_MBEDTLS_INTERNAL_MEM_ALLOC en Arduino 2.0.17) dos búferes de registro
// de ~16,3 KiB cada uno más ~10-15 KiB de certificados y claves: el bloque debe admitir los dos búferes
// y el total, todo lo demás. Antes se pedían 50.000 B de bloque medidos ya sin la pila (≈ 65 KiB antes
// de crear la tarea) y un equipo con 133 KiB libres y un bloque de 57 KiB no podía actualizar.
// En las Guition el TLS va en PSRAM (tls_psram.h): no necesita un bloque interno grande.
#ifndef TUNE_FW_TLS_MIN_BLOCK
 #if defined(BOARD_GUITION_JC1060P470) || defined(BOARD_GUITION_JC4880P443C)
  #define TUNE_FW_TLS_MIN_BLOCK     8000
 #else
  #define TUNE_FW_TLS_MIN_BLOCK     36000  // B: mayor bloque libre de RAM interna
 #endif
#endif
#ifndef TUNE_FW_TLS_MIN_FREE
  #define TUNE_FW_TLS_MIN_FREE      60000  // B: RAM interna libre en total
#endif
#ifndef TUNE_INV_PIN_LOCK_MS
  #define TUNE_INV_PIN_LOCK_MS      60000UL  // primer bloqueo; se dobla en cada bloqueo siguiente (hasta ×16)
#endif
#ifndef TUNE_INV_WRITE_WAIT_MS
  #define TUNE_INV_WRITE_WAIT_MS    45000UL // ms esperando el resultado antes de dejar cerrar el aviso
#endif

// ── Alimentación ─────────────────────────────────────────────────────────
// Potencia máxima de transmisión WiFi (valor de wifi_power_t). Rebajarla reduce los picos de
// corriente que, con una fuente USB justa, disparan el «Brownout detector». Sin definir = la del
// SDK (la máxima). Para limitarla: -DTUNE_WIFI_TX_POWER=WIFI_POWER_15dBm en platformio.ini.
#ifndef TUNE_BL_SOFTSTART_MS
  #define TUNE_BL_SOFTSTART_MS     600     // ms: subida gradual del brillo al arrancar (0 = directo)
#endif

// ── Actualización de firmware desde GitHub ───────────────────────────────
// En las placas ESP32-P4 la WiFi pasa por un coprocesador (SDIO). Si la descarga llega más rápido
// de lo que se escribe en flash, los paquetes se acumulan y el driver se queda sin memoria
// («assert failed: sdio_push_data_to_queue»). Esta pausa tras cada bloque limita el ritmo.
#ifndef TUNE_FW_CHUNK_DELAY_MS
  #define TUNE_FW_CHUNK_DELAY_MS     4     // ms de pausa tras cada bloque escrito (0 = sin freno)
#endif
// La pausa no basta: la ventana TCP de las P4 (64 KiB) deja que lleguen ~75 KiB mientras se escribe. Pidiendo el
// fichero por trozos (HTTP Range) nunca hay más de uno de camino. La Sunton (ventana de 5760 B) no lo necesita.
#ifndef TUNE_FW_RANGE_BYTES
 #if defined(BOARD_GUITION_JC1060P470) || defined(BOARD_GUITION_JC4880P443C)
  #define TUNE_FW_RANGE_BYTES       16384  // B por petición (0 = el fichero entero de una vez)
 #else
  #define TUNE_FW_RANGE_BYTES       0
 #endif
#endif
#ifndef TUNE_FW_RANGE_RETRIES
  #define TUNE_FW_RANGE_RETRIES     5      // reanudaciones seguidas sin recibir nada nuevo antes de rendirse
#endif

// ── Interfaz ─────────────────────────────────────────────────────────────
#ifndef TUNE_FLOW_ACTIVE_W
  #define TUNE_FLOW_ACTIVE_W        50     // W: por debajo se considera «sin flujo» (flechas y animación)
#endif
#ifndef TUNE_STALE_WARN_MS
  #define TUNE_STALE_WARN_MS     10000     // ms sin datos: la hora de la muestra pasa a ámbar
#endif
#ifndef TUNE_STALE_LOST_MS
  #define TUNE_STALE_LOST_MS     30000     // ms sin datos: valores atenuados y aviso persistente
#endif
#ifndef TUNE_WX_GEO_BODY_MAX
  #define TUNE_WX_GEO_BODY_MAX     12288   // B máximos de la respuesta del geocodificador (PSRAM; ~2,5 KiB con 6 resultados)
#endif
#ifndef TUNE_WX_GEO_STACK
  #define TUNE_WX_GEO_STACK         6144   // B de pila de la tarea de la búsqueda de localidad (solo mientras busca)
#endif
#ifndef TUNE_INV_VIEW_REREAD_MS
  #define TUNE_INV_VIEW_REREAD_MS  60000UL // Configuración → Batería del inversor abierta: releer la configuración del inversor cada minuto
#endif
#ifndef TUNE_INV_VIEW_READ_TIMEOUT_MS
  #define TUNE_INV_VIEW_READ_TIMEOUT_MS 20000UL // botón Actualizar: sin lectura nueva en este tiempo, se avisa
#endif
#ifndef TUNE_SLIDE_MAX_AGE_MS
  #define TUNE_SLIDE_MAX_AGE_MS     60000UL // antigüedad máxima de la imagen de una pantalla vecina al deslizar (Sunton)
#endif
#ifndef TUNE_SLIDE_REFRESH_MS
  #define TUNE_SLIDE_REFRESH_MS     20000UL // renovación de esas imágenes en reposo
#endif
#ifndef TUNE_SLIDE_IDLE_MS
  #define TUNE_SLIDE_IDLE_MS          400UL // ms sin tocar la pantalla para prepararlas
#endif
#ifndef TUNE_SLIDE_IDLE_MAX_MS
  #define TUNE_SLIDE_IDLE_MAX_MS   120000UL // a partir de aquí sin tocarla no se renuevan
#endif
