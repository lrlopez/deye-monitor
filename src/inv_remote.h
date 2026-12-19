#pragma once
#include <stdint.h>
#include <stddef.h>
#include "inv_profile.h"

// Control remoto del inversor (fase 5): aplicar un perfil guardado desde la web (/control, tras la
// contraseña de administración), Telegram (/perfil + /confirmar) o Home Assistant (selector por MQTT, si se
// permite en /admin). Pasa por las mismas comprobaciones que la pantalla Control: «Permitir cambios en el
// inversor», lectura reciente, validación, sin otra escritura en curso y un mínimo entre aplicaciones. La
// escritura la hace solarmanTask (g_inv_write_*), que relee y verifica. Solo perfiles: los cambios sueltos
// siguen siendo cosa de la pantalla.

enum InvRemoteOrigin : uint8_t { IR_FROM_WEB = 1, IR_FROM_TELEGRAM, IR_FROM_MQTT };

enum InvRemoteErr : uint8_t {
    IR_OK,          // pedido: el resultado llega por inv_remote_state()
    IR_NOCHANGE,    // el inversor ya tiene el perfil (se marca como en uso, sin escribir)
    IR_DISABLED,    // «Permitir cambios en el inversor» apagado
    IR_NOPROF,      // no existe o está dañado
    IR_NODATA,      // aún sin lectura de la configuración del inversor
    IR_BUSY,        // otra escritura en curso o actualización de firmware
    IR_WAIT,        // demasiado pronto tras la anterior
    IR_INVALID,     // el resultado no pasaría la validación (detalle en `detail`)
};
const char* inv_remote_err_text(InvRemoteErr e);

// Copia de los perfiles y del que está en uso (según la última lectura). La mantiene inv_remote_poll().
struct InvRemoteProfiles {
    InvProfile p[INV_PROF_MAX];
    uint8_t    ok[INV_PROF_MAX];   // 1 = válido
    int8_t     in_use;             // perfil cuyos ajustes tiene el inversor; -1 si ninguno
    int8_t     active;             // último aplicado y verificado (aunque luego cambiara); -1 si ninguno
    bool       cfg_valid;
};
void inv_remote_profiles(InvRemoteProfiles& out);

// Lo que cambiaría al aplicar el perfil i (texto de inv_config_changes_text). IR_OK si hay cambios.
InvRemoteErr inv_remote_preview(int i, char* out, size_t n);

// Pide aplicar el perfil i. En IR_INVALID, `detail` dice por qué.
InvRemoteErr inv_remote_apply(int i, InvRemoteOrigin from, char* detail, size_t n);

struct InvRemoteState {
    uint32_t       id;          // sube con cada petición remota
    bool           pending;
    int8_t         prof;
    uint8_t        origin;      // InvRemoteOrigin
    char           name[INV_PROF_NAME_LEN + 1];
    InvWriteResult result;      // válido cuando !pending
};
void inv_remote_state(InvRemoteState& out);

// Texto del resultado de una escritura («Aplicado y verificado», …)
void inv_remote_result_text(const InvWriteResult& r, char* out, size_t n);

// Desde loop(): recarga la copia de perfiles cuando cambian, recalcula el perfil en uso y cierra la
// petición pendiente cuando solarmanTask publica su resultado (marca el perfil y avisa por Telegram).
void inv_remote_poll();
