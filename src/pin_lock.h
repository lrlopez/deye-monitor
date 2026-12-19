#pragma once
#include <stdint.h>

// PIN opcional de 4 cifras de la pantalla Control (lógica pura, probada en nativo). Sin PIN guardado todo
// está desbloqueado. Con PIN: un acierto desbloquea durante `unlock_ms` (y hasta salir de la pantalla); cada
// `max_fails` fallos seguidos bloquean el teclado, primero `lock_ms` y el doble en cada bloqueo siguiente,
// hasta 16 veces. Los tiempos son millis() y toleran el desbordamiento (comparación con signo).

struct PinLock {
    uint8_t  fails;          // fallos seguidos desde el último acierto
    uint8_t  locks;          // bloqueos ya sufridos (para doblar la espera)
    uint32_t lock_until;     // válido si locks > 0 y fails >= max
    uint32_t unlock_until;
    bool     unlocked;
};

enum PinResult : uint8_t { PIN_OK, PIN_BAD, PIN_LOCKED };

inline bool pin_format_ok(const char* p) {
    if (!p) return false;
    for (int i = 0; i < 4; i++) if (p[i] < '0' || p[i] > '9') return false;
    return p[4] == 0;
}

inline bool pin_required(const char* stored) { return pin_format_ok(stored); }

inline uint32_t pin_lock_left_ms(const PinLock& l, uint32_t now) {
    if (!l.locks) return 0;
    const int32_t d = (int32_t)(l.lock_until - now);
    return d > 0 ? (uint32_t)d : 0;
}

inline bool pin_unlocked(const PinLock& l, const char* stored, uint32_t now) {
    if (!pin_required(stored)) return true;
    return l.unlocked && (int32_t)(l.unlock_until - now) > 0;
}

inline void pin_relock(PinLock& l) { l.unlocked = false; }

inline PinResult pin_try(PinLock& l, const char* entered, const char* stored, uint32_t now,
                         uint32_t unlock_ms, uint8_t max_fails, uint32_t lock_ms) {
    if (!pin_required(stored)) { l.unlocked = true; l.unlock_until = now + unlock_ms; return PIN_OK; }
    if (pin_lock_left_ms(l, now)) return PIN_LOCKED;
    bool same = pin_format_ok(entered);
    for (int i = 0; same && i < 4; i++) same = entered[i] == stored[i];
    if (same) {
        l.fails = 0; l.locks = 0;
        l.unlocked = true; l.unlock_until = now + unlock_ms;
        return PIN_OK;
    }
    l.unlocked = false;
    if (++l.fails >= max_fails) {
        const uint8_t sh = l.locks < 4 ? l.locks : 4;
        l.lock_until = now + (lock_ms << sh);
        if (l.locks < 255) l.locks++;
        l.fails = 0;
        return PIN_LOCKED;
    }
    return PIN_BAD;
}
