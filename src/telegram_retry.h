#pragma once
#include <stdint.h>

// Reintentos de los mensajes de Telegram. Lógica pura (sin Arduino), probada en nativo.
//
// La biblioteca solo dice si ha visto un «ok» en la respuesta. Un false puede ser un rechazo, una
// conexión que no se abrió o un mensaje entregado cuya respuesta se perdió: repetir este último duplica
// el aviso, así que se insiste mucho menos.

enum SendOutcome : uint8_t {
    SEND_OK = 0,
    SEND_FAILED,     // no llegó a salir o Telegram lo rechazó: se puede repetir sin duplicarlo
    SEND_UNKNOWN,    // salió, pero no hubo respuesta: puede haberse entregado
};

// Observa la conexión durante un envío: si se escribió algo y qué código HTTP se contestó
struct HttpReplyWatch {
    bool     wrote  = false;
    uint16_t status = 0;       // último código recibido (0 = ninguno)
    uint8_t  pos    = 0;       // posición en la línea de estado; 255 = ya no interesa
    uint16_t code   = 0;

    void on_write() { wrote = true; pos = 0; code = 0; }

    void on_read(char c) {     // «HTTP/1.1 200 …»: el código ocupa las posiciones 9 a 11
        if (pos == 255) return;
        const char head[] = "HTTP/1.";
        const bool ok = pos < 7 ? c == head[pos] : pos == 7 ? true : pos == 8 ? c == ' ' : (c >= '0' && c <= '9');
        if (!ok) { pos = 255; return; }
        if (pos >= 9) code = (uint16_t)(code * 10 + (c - '0'));
        if (pos == 11) { status = code; pos = 255; return; }
        pos++;
    }

    SendOutcome outcome(bool lib_ok) const {
        if (lib_ok || status == 200) return SEND_OK;      // 200 con el cuerpo cortado: también entregado
        return wrote && status == 0 ? SEND_UNKNOWN : SEND_FAILED;
    }
};

// Reintentos del primer mensaje de una cola: 5 s, 10 s, 20 s… hasta 5 min entre intentos
struct SendRetry {
    static constexpr uint8_t GIVE_UP         = 13;   // ~40 min
    static constexpr uint8_t GIVE_UP_UNKNOWN = 3;    // sin respuesta: como mucho dos repeticiones

    uint8_t  fails   = 0;
    uint8_t  unknown = 0;
    uint32_t last_ms = 0;

    uint32_t waitMs() const { return fails >= 7 ? 300000UL : fails ? 5000UL << (fails - 1) : 0; }
    bool due(uint32_t now) const { return fails == 0 || now - last_ms >= waitMs(); }

    // Apunta un intento sin éxito. true = no insistir más
    bool fail(SendOutcome o, uint32_t now) {
        fails++;
        if (o == SEND_UNKNOWN) unknown++;
        last_ms = now;
        return fails >= GIVE_UP || unknown >= GIVE_UP_UNKNOWN;
    }
};
