#pragma once
#include "safe_serial.h"
#include "tuning.h"       // umbrales, antirrebotes y tiempos ajustables (DEYE-64)

// ── WiFi ──────────────────────────────────────────────────────────────────
#define WIFI_SSID   ""
#define WIFI_PASS   ""

// ── Datalogger Deye (stick WiFi LSW3) ────────────────────────────────────
// IP asignada por tu router al stick WiFi del inversor
#define LOGGER_IP     "192.168.1.x"
#define LOGGER_PORT   8899
// Nº de serie del datalogger en DECIMAL (está en la etiqueta del stick
// o en la app SolarmanPV → Dispositivo → S/N)
#define LOGGER_SERIAL 0UL

// ── Aplicación ────────────────────────────────────────────────────────────
#define APP_NAME        "Deye Monitor"
// Versión por defecto; scripts/git_version.py la sobreescribe con `git describe`
// al compilar con git y etiquetas disponibles (DEYE-66)
#ifndef APP_VERSION
  #define APP_VERSION   "4.12.0"
#endif
#define MDNS_HOSTNAME   "inversor"

// Versión del MODELO DE DATOS que entiende este firmware (formato de NVS, ficheros del histórico,
// copias de seguridad…). Súbela en cuanto un cambio haga que un firmware anterior no pueda leer lo
// que escribe este (y escribe entonces la migración). La actualización por web/GitHub rechaza una
// imagen con un modelo MENOR que el instalado (bajar de versión): ver fw_env_marker.h.
// Las imágenes sin marca (≤ 4.4.2) cuentan como modelo 1.
#ifndef DATA_MODEL_VERSION        // sobreescribible con -D (firmware de prueba de la regla de bajada)
#define DATA_MODEL_VERSION  1
#endif

// ── Actualización desde GitHub (ver fw_update.cpp) ───────────────────────
// Repositorio cuyas releases se consultan. FW_ENV_NAME lo define platformio.ini
// por entorno (es el que el CI usa en el nombre del .bin publicado).
#define FW_UPDATE_REPO  "lrlopez/deye-monitor"
#ifndef FW_ENV_NAME
#define FW_ENV_NAME     ""      // vacío: el entorno no sabe qué binario descargar
#endif

// ── NTP ───────────────────────────────────────────────────────────────────
#define NTP_SERVER1     "es.pool.ntp.org"
#define NTP_SERVER2     "time.cloudflare.com"
// La zona horaria se elige en Configuración → WiFi y red (tz_presets.h); la 0, España peninsular
// ("CET-1CEST,M3.5.0,M10.5.0/3"), es la de fábrica.

// ── Modbus ────────────────────────────────────────────────────────────────
#define MODBUS_UNIT_ID  1     // dirección del inversor en el bus

// ── Registros SUN-6K-SG05 (Holding Registers, FC=03) ─────────────────────
// Leemos un bloque contiguo: registros 169–191 (23 registros)
// Verificados en un SUN-6K-SG05 real (ver CLAUDE.md, «Registros verificados»).
// Otros modelos o firmwares pueden usar un mapa distinto; referencia de la comunidad:
//   https://github.com/kbialek/deye-inverter-mqtt/blob/main/config/deye_sg04lp3.yaml
#define REG_BASE         169
#define REG_COUNT         23

// Offsets desde REG_BASE:
#define IDX_GRID_POWER    (169 - REG_BASE)  //  0 – W signed (+import / −export)
#define IDX_LOAD_POWER    (178 - REG_BASE)  //  9 – W
#define IDX_BATT_SOC      (184 - REG_BASE)  // 15 – %
#define IDX_PV1_POWER     (186 - REG_BASE)  // 17 – W
#define IDX_PV2_POWER     (187 - REG_BASE)  // 19 – W
#define IDX_BATT_POWER    (190 - REG_BASE)  // 21 – W signed (+descarga / −carga)
// DEYE-36: tensión de batería (0,01 V). Convención de la familia Deye híbrida (SG0xLP/SG05);
// SIN verificar en un SUN-6K-SG05 real: si el valor no es verosímil (< 20 V o > 100 V) se ignora.
#define IDX_BATT_VOLTAGE  (183 - REG_BASE)  // 14 – 0,01 V

// ── Registros energía diaria (FC=03, unidad: 0.1 kWh) ────────────────────
#define REG_DAILY_BASE    70
#define REG_DAILY_COUNT   39         // registros 70-108

#define IDX_D_BATT_CHG   (70 - REG_DAILY_BASE)  // 8  carga batería
#define IDX_D_BATT_DIS   (71 - REG_DAILY_BASE)  // 9  descarga batería
#define IDX_D_GRID_BUY   (76 - REG_DAILY_BASE)  // 7  importado
#define IDX_D_GRID_SELL  (77 - REG_DAILY_BASE)  // 6  exportado
#define IDX_D_LOAD       (84 - REG_DAILY_BASE)  // 14 consumo carga
#define IDX_D_PV         (108 - REG_DAILY_BASE)  // 23 producción FV total
// DEYE-36: temperatura del radiador del inversor = (valor − 1000) × 0,1 °C. Misma salvedad:
// sin verificar en hardware; fuera de −40…150 °C se ignora.
#define IDX_D_TEMP_RAD   (91 - REG_DAILY_BASE)   // 21
// Capacidad de la batería fijada en el inversor por el instalador (Ah). Verificado en un SUN-6K-SG05
// real el 2026-11-15 (valor 628, la capacidad configurada en el menú del inversor). Se lee de vez en
// cuando, no en cada ciclo: solo cambia si alguien reconfigura el inversor.
#define REG_BATT_CAP_AH   204
// ── Polling ───────────────────────────────────────────────────────────────
#define POLL_INTERVAL_MS  5000
#define POLL_DAILY_MS     60000UL

// ── Capacidades instalación (configurables desde pantalla y web) ──────────
#define INV_MAX_W_DEF    6000   // W — potencia pico del inversor
#define GRID_MAX_W_DEF   6000   // W — potencia máxima de red
#define BAT_CAP_W_DEF   16000   // Wh — capacidad de la batería

// ── Sonda interior SHT40 (opcional): pines de su bus I2C ──────────────────
// Guition: pines 7 (SDA) y 9 (SCL) de la cabecera JP1 en las dos placas, a continuación de 3V3 (pin 3) y
// GND (pin 5); cambia el GPIO al que llegan. Sunton: conector P4 (3,3 V, GND, IO17, IO18).
#ifndef INDOOR_SDA
  #if defined(BOARD_GUITION_JC1060P470)
    #define INDOOR_SDA 1
    #define INDOOR_SCL 2
  #elif defined(BOARD_GUITION_JC4880P443C)
    #define INDOOR_SDA 52
    #define INDOOR_SCL 51
  #else
    #define INDOOR_SDA 17
    #define INDOOR_SCL 18
  #endif
#endif

// ── Escala gráfica ────────────────────────────────────────────────────────
#define CHART_AUTOSCALE_DEF  true
#define CHART_MAX_KW_DEF     6

// ── Pantalla (configurables desde platformio.ini con -D) ───────────────
#ifndef SCREEN_WIDTH
  #define SCREEN_WIDTH    480
#endif
#ifndef SCREEN_HEIGHT
  #define SCREEN_HEIGHT   270
#endif
#ifndef FONT_SMALL_SIZE
  #define FONT_SMALL_SIZE  12
#endif
#ifndef FONT_SMALL
  #define FONT_SMALL  lv_font_montserrat_12
#endif
#ifndef FONT_NORMAL_SIZE
  #define FONT_NORMAL_SIZE 14
#endif
#ifndef FONT_NORMAL
  #define FONT_NORMAL lv_font_montserrat_14
#endif
#ifndef FONT_LARGE_SIZE
  #define FONT_LARGE_SIZE  28
#endif
#ifndef FONT_LARGE
  #define FONT_LARGE  lv_font_montserrat_28
#endif
// Fuentes del tiempo (iconos + «°», src/fonts/lv_font_wx_<N>.c; el resto cae en la Montserrat del
// mismo tamaño). Normal y grande siguen a FONT_NORMAL/FONT_LARGE; la del reloj, lo más grande que hay.
#define WX_FONT_CAT2(n) lv_font_wx_##n
#define WX_FONT_CAT(n)  WX_FONT_CAT2(n)
#ifndef FONT_WX
  #define FONT_WX        WX_FONT_CAT(FONT_NORMAL_SIZE)
#endif
#ifndef FONT_WX_MEDIUM
  #define FONT_WX_MEDIUM WX_FONT_CAT(FONT_MEDIUM_SIZE)
#endif
#ifndef FONT_WX_LARGE
  #define FONT_WX_LARGE  WX_FONT_CAT(FONT_LARGE_SIZE)
#endif
#ifndef FONT_WX_CLOCK
  #if defined(BOARD_GUITION_JC1060P470) || defined(BOARD_GUITION_JC4880P443C)
    #define FONT_WX_CLOCK  lv_font_wx_72   // lleva sus propias cifras (no hay Montserrat 72)
  #else
    #define FONT_WX_CLOCK  lv_font_wx_42
  #endif
#endif
// Fuente del modo reloj: solo dígitos y «:» (src/fonts/lv_font_clock_*.c), a tamaño nativo
#ifndef FONT_CLOCK
  #if defined(BOARD_GUITION_JC1060P470)
    #define FONT_CLOCK  lv_font_clock_300
  #elif defined(BOARD_GUITION_JC4880P443C)
    #define FONT_CLOCK  lv_font_clock_234
  #else
    #define FONT_CLOCK  lv_font_clock_140
  #endif
#endif
