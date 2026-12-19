#include "inv_remote.h"
#include <Arduino.h>
#include "app_state.h"
#include "storage.h"
#include "tuning.h"
#include "telegram.h"
#include "control_screen.h"
#include "safe_serial.h"

extern volatile bool g_ota_active;

static SemaphoreHandle_t s_mx = nullptr;          // protege todo el estado de este módulo
static InvRemoteProfiles s_prof;
static uint32_t s_prof_ver = 0, s_cfg_ms = 0;
static InvRemoteState s_st;
static uint32_t s_wait_seq = 0, s_last_ms = 0;

namespace {
struct Lock {
    bool ok;
    Lock() { if (!s_mx) s_mx = xSemaphoreCreateMutex(); ok = s_mx && xSemaphoreTake(s_mx, pdMS_TO_TICKS(500)) == pdTRUE; }
    ~Lock() { if (ok) xSemaphoreGive(s_mx); }
};
}

const char* inv_remote_err_text(InvRemoteErr e) {
    switch (e) {
        case IR_OK:       return "Pedido: se aplicar\xC3\xA1 en la pr\xC3\xB3xima conexi\xC3\xB3n con el inversor.";
        case IR_NOCHANGE: return "El inversor ya tiene los ajustes de este perfil.";
        case IR_DISABLED: return "Los cambios en el inversor no est\xC3\xA1n permitidos (pantalla: Configuraci\xC3\xB3n > Inversor).";
        case IR_NOPROF:   return "Ese perfil no existe o est\xC3\xA1 da\xC3\xB1\x61\x64o.";
        case IR_NODATA:   return "A\xC3\xBAn no se ha le\xC3\xAD\x64o la configuraci\xC3\xB3n del inversor.";
        case IR_BUSY:     return "Hay otro cambio en curso. Int\xC3\xA9ntalo en un momento.";
        case IR_WAIT:     return "Espera unos segundos entre dos cambios.";
        case IR_INVALID:  return "El perfil no es v\xC3\xA1lido con los ajustes actuales del inversor.";
    }
    return "";
}

// Lectura actual del inversor (bajo g_mutex)
static bool read_cfg(InvConfig& c, bool& busy) {
    c = InvConfig(); busy = true;
    if (!g_mutex || xSemaphoreTake(g_mutex, pdMS_TO_TICKS(200)) != pdTRUE) return false;
    c = g_inv_cfg;
    busy = g_inv_write_req || g_inv_write_result.status == INV_WR_PENDING;
    xSemaphoreGive(g_mutex);
    return true;
}

static void reload_profiles() {   // con s_mx tomado
    static InvProfile p[INV_PROF_MAX];
    uint8_t st[INV_PROF_MAX];
    Storage.loadProfiles(p, st);
    for (int i = 0; i < INV_PROF_MAX; i++) { s_prof.p[i] = p[i]; s_prof.ok[i] = st[i] == StorageManager::PROF_OK; }
    s_prof.active = Storage.loadActiveProfile();
    if (s_prof.active < 0 || s_prof.active >= INV_PROF_MAX || !s_prof.ok[s_prof.active]) s_prof.active = -1;
}

static void recompute_in_use(const InvConfig& c) {   // con s_mx tomado
    s_prof.cfg_valid = c.valid;
    s_prof.in_use = -1;
    // Primero el último aplicado (dos perfiles pueden coincidir); después, el primero que coincida
    if (s_prof.active >= 0 && inv_profile_matches(c, s_prof.p[s_prof.active])) { s_prof.in_use = s_prof.active; return; }
    for (int i = 0; i < INV_PROF_MAX; i++)
        if (s_prof.ok[i] && inv_profile_matches(c, s_prof.p[i])) { s_prof.in_use = (int8_t)i; return; }
}

void inv_remote_profiles(InvRemoteProfiles& out) {
    Lock l;
    out = s_prof;
}

static InvRemoteErr check(int i, InvConfig& cur, InvConfig& target, uint32_t& fields, char* detail, size_t n) {
    if (detail && n) detail[0] = 0;
    if (!Storage.loadInvWritable()) return IR_DISABLED;
    bool busy;
    if (!read_cfg(cur, busy)) return IR_BUSY;
    if (i < 0 || i >= INV_PROF_MAX) return IR_NOPROF;
    InvProfile p;
    { Lock l; if (!s_prof.ok[i]) return IR_NOPROF; p = s_prof.p[i]; }
    if (!cur.valid) return IR_NODATA;
    fields = inv_group_fields(p.groups);
    target = inv_config_merge(cur, p.cfg, fields);
    if (!(inv_config_diff(cur, target) & fields)) return IR_NOCHANGE;
    const InvCfgCheck k = inv_config_validate(target);
    if (k.err != INV_CFG_OK) {
        if (detail && n) snprintf(detail, n, "Registro %u fuera de lo permitido.", (unsigned)k.reg);
        return IR_INVALID;
    }
    if (busy || g_ota_active) return IR_BUSY;
    return IR_OK;
}

InvRemoteErr inv_remote_preview(int i, char* out, size_t n) {
    InvConfig cur, target; uint32_t fields = 0;
    const InvRemoteErr e = check(i, cur, target, fields, out, n);
    if (e == IR_OK || e == IR_BUSY) inv_config_changes_text(cur, target, fields, out, n);
    else if (e != IR_INVALID && n) out[0] = 0;
    return e;
}

InvRemoteErr inv_remote_apply(int i, InvRemoteOrigin from, char* detail, size_t n) {
    InvConfig cur, target; uint32_t fields = 0;
    InvRemoteErr e = check(i, cur, target, fields, detail, n);
    if (e == IR_NOCHANGE) {
        Storage.saveActiveProfile((int8_t)i);
        control_screen_profiles_changed();
        return e;
    }
    if (e != IR_OK) return e;
    Lock l;
    if (!l.ok) return IR_BUSY;
    if (s_last_ms && millis() - s_last_ms < TUNE_INV_WRITE_MIN_GAP_MS) return IR_WAIT;
    if (!g_mutex || xSemaphoreTake(g_mutex, pdMS_TO_TICKS(200)) != pdTRUE) return IR_BUSY;
    if (g_inv_write_req || g_inv_write_result.status == INV_WR_PENDING) { xSemaphoreGive(g_mutex); return IR_BUSY; }
    g_inv_write_target = target;
    g_inv_write_fields = fields;
    s_wait_seq = g_inv_write_seq;
    g_inv_write_req = true;
    xSemaphoreGive(g_mutex);
    s_last_ms = millis() | 1;
    s_st.id++;
    s_st.pending = true;
    s_st.prof = (int8_t)i;
    s_st.origin = from;
    snprintf(s_st.name, sizeof(s_st.name), "%s", s_prof.p[i].name);
    s_st.result = InvWriteResult();
    APP_LOGI("Remoto", "Aplicar perfil %d (%s) pedido por %s", i + 1, s_st.name,
             from == IR_FROM_WEB ? "web" : from == IR_FROM_TELEGRAM ? "Telegram" : "MQTT");
    return IR_OK;
}

void inv_remote_state(InvRemoteState& out) {
    Lock l;
    out = s_st;
}

void inv_remote_result_text(const InvWriteResult& r, char* out, size_t n) {
    switch (r.status) {
        case INV_WR_OK:       snprintf(out, n, "Aplicado y verificado: el inversor lo ha guardado."); break;
        case INV_WR_NOCHANGE: snprintf(out, n, "Sin cambios: el inversor ya ten\xC3\xAD\x61 estos ajustes."); break;
        case INV_WR_PARTIAL:  snprintf(out, n, "Aplicado en parte: al releer, %u registro(s) no coinciden (el primero, el %u).",
                                       (unsigned)r.bad, (unsigned)r.first_bad); break;
        case INV_WR_REJECTED: snprintf(out, n, "No aplicado: el cambio no estaba permitido."); break;
        case INV_WR_PENDING:  snprintf(out, n, "Esperando al inversor..."); break;
        default:              snprintf(out, n, r.blocks ? "Enviado, pero no se pudo comprobar al releer. Revisa los valores en unos minutos."
                                                       : "No aplicado: el datalogger no respondi\xC3\xB3."); break;
    }
}

void inv_remote_poll() {
    // Lectura del inversor y resultado de una escritura
    InvConfig c; uint32_t cfg_ms = 0, seq = 0; InvWriteResult r;
    if (!g_mutex || xSemaphoreTake(g_mutex, 0) != pdTRUE) return;
    c = g_inv_cfg; cfg_ms = g_inv_cfg_ms; seq = g_inv_write_seq; r = g_inv_write_result;
    xSemaphoreGive(g_mutex);

    bool done = false; uint8_t origin = 0; int8_t prof = -1; char name[INV_PROF_NAME_LEN + 1] = "";
    {
        Lock l;
        if (!l.ok) return;
        const uint32_t ver = Storage.profilesVersion();
        const bool reload = ver != s_prof_ver;
        if (reload) { s_prof_ver = ver; reload_profiles(); }
        if (reload || cfg_ms != s_cfg_ms) { s_cfg_ms = cfg_ms; recompute_in_use(c); }
        if (s_st.pending && seq != s_wait_seq && r.status != INV_WR_PENDING && r.status != INV_WR_IDLE) {
            s_st.pending = false;
            s_st.result = r;
            done = true; origin = s_st.origin; prof = s_st.prof;
            snprintf(name, sizeof(name), "%s", s_st.name);
        }
    }
    if (!done) return;
    char t[160];
    inv_remote_result_text(r, t, sizeof(t));
    APP_LOGI("Remoto", "Perfil \"%s\": %s", name, t);
    if ((r.status == INV_WR_OK || r.status == INV_WR_NOCHANGE) && prof >= 0) {
        Storage.saveActiveProfile(prof);
        control_screen_profiles_changed();
    }
    if (origin == IR_FROM_TELEGRAM) {
        const bool good = r.status == INV_WR_OK || r.status == INV_WR_NOCHANGE;
        String safe;   // el nombre lo escribe la persona usuaria: escapar el Markdown de Telegram
        for (const char* p = name; *p; ++p) { if (strchr("_*`[", *p)) safe += '\\'; safe += *p; }
        String m = String(good ? "\xE2\x9C\x85" : "\xE2\x9A\xA0\xEF\xB8\x8F") + " *Perfil " + safe + "*\n" + t;
        Telegram.enqueueMessage(m);
    }
}
