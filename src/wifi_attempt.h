#pragma once
#include <stdint.h>

// Seguimiento de un intento de conexión WiFi desde el asistente: decide cuándo reintentar y cuándo
// darlo por fallido, y por qué, a partir de los avisos de desconexión del driver. Lógica pura (sin
// Arduino), probada en nativo.
//
// El asistente desactiva la reconexión automática mientras dura el intento: así cada
// esp_wifi_connect() acaba en «conectado» o en un aviso con su motivo.

enum WifiFail : uint8_t { WF_NONE = 0, WF_PASSWORD, WF_NOT_FOUND, WF_TIMEOUT };
enum WifiAct  : uint8_t { WA_WAIT = 0, WA_BEGIN, WA_FAIL };

static constexpr uint32_t WIFI_ATTEMPT_MAX_MS   = 25000;   // plazo total
static constexpr uint32_t WIFI_ATTEMPT_RETRY_MS = 1500;    // separación mínima entre dos intentos
static constexpr uint32_t WIFI_ATTEMPT_OWN_MS   = 10000;   // ídem si solo consta la desconexión propia

// Motivos de wifi_err_reason_t. Con la clave mal, el punto de acceso corta el apretón de manos
inline bool wifi_reason_password(uint8_t r) {
    return r == 14 /*MIC_FAILURE*/ || r == 15 /*4WAY_HANDSHAKE_TIMEOUT*/ ||
           r == 202 /*AUTH_FAIL*/  || r == 204 /*HANDSHAKE_TIMEOUT*/;
}
// La hemos pedido nosotros: al dejar la red anterior, o el core al volver a llamar a WiFi.begin()
inline bool wifi_reason_own(uint8_t r) { return r == 8 /*ASSOC_LEAVE*/; }
inline bool wifi_reason_not_found(uint8_t r) { return r == 201 /*NO_AP_FOUND*/; }

struct WifiAttempt {
    uint32_t t0 = 0, last_begin = 0;
    uint8_t  n_password = 0, n_missing = 0;
    bool     retry = false, retry_own = false;
    WifiFail fail = WF_NONE;

    void start(uint32_t now) { *this = WifiAttempt(); t0 = last_begin = now; }

    // El driver ha avisado de una desconexión. Un fallo aislado puede ser pasajero (mala cobertura):
    // hacen falta dos del mismo tipo para darlo por bueno. La desconexión propia llega con retraso, ya
    // empezado el intento: no es un fallo, y reintentar enseguida cortaría la conexión nueva a medias. Solo
    // se reintenta por ella mucho más tarde, por si el driver hubiera descartado la orden de conectar.
    void on_disconnect(uint8_t reason) {
        if (wifi_reason_own(reason)) { retry_own = true; return; }
        if (wifi_reason_password(reason)) n_password++;
        else if (wifi_reason_not_found(reason)) n_missing++;
        retry = true;
    }

    // Llamar periódicamente mientras no haya conexión
    WifiAct tick(uint32_t now) {
        if (n_password >= 2) { fail = WF_PASSWORD;  return WA_FAIL; }
        if (n_missing  >= 2) { fail = WF_NOT_FOUND; return WA_FAIL; }
        if (now - t0 >= WIFI_ATTEMPT_MAX_MS) {
            fail = n_password ? WF_PASSWORD : (n_missing ? WF_NOT_FOUND : WF_TIMEOUT);
            return WA_FAIL;
        }
        const uint32_t waited = now - last_begin;
        if ((retry && waited >= WIFI_ATTEMPT_RETRY_MS) || (retry_own && waited >= WIFI_ATTEMPT_OWN_MS)) {
            retry = retry_own = false;
            last_begin = now;
            return WA_BEGIN;
        }
        return WA_WAIT;
    }
};
