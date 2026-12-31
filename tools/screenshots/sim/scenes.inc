#include <functional>
#include "pagination_dots.h"
#include "home_button.h"
#include "ui_toast.h"
#include "clock_mode.h"
#include "weather_ui.h"
#include "ota_overlay.h"
#include "stats_screen.h"
#include "chart_screen.h"
#include "config_screen.h"
#include "energy_profile.h"
#include "control_screen.h"
#include "app_state.h"
static lv_obj_t* find_label(lv_obj_t* o, const char* txt) {
    if (lv_obj_check_type(o, &lv_label_class) && !strcmp(lv_label_get_text(o), txt)) return o;
    uint32_t n = lv_obj_get_child_count(o);
    for (uint32_t i = 0; i < n; i++) { lv_obj_t* r = find_label(lv_obj_get_child(o, i), txt); if (r) return r; }
    return nullptr;
}
static lv_obj_t* find_ta(lv_obj_t* o, const char* txt) {
    if (lv_obj_check_type(o, &lv_textarea_class) && !strcmp(lv_textarea_get_text(o), txt)) return o;
    uint32_t n = lv_obj_get_child_count(o);
    for (uint32_t i = 0; i < n; i++) { lv_obj_t* r = find_ta(lv_obj_get_child(o, i), txt); if (r) return r; }
    return nullptr;
}
static void click_label(lv_obj_t* root, const char* txt) {
    lv_obj_t* l = find_label(root, txt);
    // Sin la etiqueta, la escena seguiría y guardaría una captura de otra pantalla: mejor parar
    if (!l) { fprintf(stderr, "click_label: no existe «%s»\n", txt); exit(2); }
    lv_obj_send_event(lv_obj_get_parent(l), LV_EVENT_CLICKED, nullptr);
}
static lv_obj_t* find_ph(lv_obj_t* o, const char* txt) {
    if (lv_obj_check_type(o, &lv_textarea_class) && lv_textarea_get_placeholder_text(o) && !strcmp(lv_textarea_get_placeholder_text(o), txt)) return o;
    uint32_t n = lv_obj_get_child_count(o);
    for (uint32_t i = 0; i < n; i++) { lv_obj_t* r = find_ph(lv_obj_get_child(o, i), txt); if (r) return r; }
    return nullptr;
}
#include "setup_wizard.h"
static lv_obj_t* find_class(lv_obj_t* o, const lv_obj_class_t* k) {
    if (lv_obj_check_type(o, k)) return o;
    for (uint32_t i = 0; i < lv_obj_get_child_count(o); i++)
        if (lv_obj_t* r = find_class(lv_obj_get_child(o, i), k)) return r;
    return nullptr;
}
static lv_obj_t* find_textarea(lv_obj_t* o) { return find_class(o, &lv_textarea_class); }
static lv_obj_t* find_keyboard(lv_obj_t* o) { return find_class(o, &lv_keyboard_class); }
lv_obj_t* find_dropdown(lv_obj_t* o) {
    if (lv_obj_has_flag(o, LV_OBJ_FLAG_HIDDEN)) return nullptr;   // las secciones de Configuración ocultas no cuentan
    if (lv_obj_check_type(o, &lv_dropdown_class)) return o;
    uint32_t n = lv_obj_get_child_count(o);
    for (uint32_t i = 0; i < n; i++) { lv_obj_t* r = find_dropdown(lv_obj_get_child(o, i)); if (r) return r; }
    return nullptr;
}
lv_obj_t* find_slider(lv_obj_t* o) {
    if (lv_obj_has_flag(o, LV_OBJ_FLAG_HIDDEN)) return nullptr;
    if (lv_obj_check_type(o, &lv_slider_class)) return o;
    uint32_t n = lv_obj_get_child_count(o);
    for (uint32_t i = 0; i < n; i++) { lv_obj_t* r = find_slider(lv_obj_get_child(o, i)); if (r) return r; }
    return nullptr;
}
// Área desplazable de Configuración (el primer hijo desplazable de la pantalla)
static lv_obj_t* cfg_body(lv_obj_t* scr) {
    for (uint32_t i = 0; i < lv_obj_get_child_count(scr); i++) {
        lv_obj_t* c = lv_obj_get_child(scr, i);
        if (lv_obj_has_flag(c, LV_OBJ_FLAG_SCROLLABLE) && !lv_obj_check_type(c, &lv_label_class)) return c;
    }
    return scr;
}
static EnergyData sample(int pv, int grid, int batt, int soc, int load) {
    EnergyData e{}; e.pv1_power = pv * 6 / 10; e.pv2_power = pv - e.pv1_power; e.pv_power = pv;
    e.grid_power = grid; e.batt_power = batt; e.batt_soc = soc; e.load_power = load; e.valid = true; return e;
}
static DailyStats daily(float pv, float load, float imp, float exp) {
    DailyStats d{}; d.pv_kwh = pv; d.load_kwh = load; d.import_kwh = imp; d.export_kwh = exp; d.valid = true; return d;
}
static void build_scene(const char* name, lv_obj_t* scr) {
    if (!strcmp(name, "dashboard")) {
        extern volatile uint32_t g_batt_eta; g_batt_eta = (2u << 16) | 130;   // cargando: llena en 2h10
        dashboard_init(scr);
        dashboard_update(sample(3200, -1100, -900, 78, 1200));
        run(1200); dashboard_tick(); run(100);   // >1 s para que el reloj de la barra superior se pinte
    } else if (!strcmp(name, "dash_stale")) {          // 75 s sin datos con WiFi OK
        dashboard_init(scr);
        dashboard_update(sample(3200, -1100, -900, 78, 1200));
        run(600); dashboard_tick();
        g_now_ms += 75000; run(200); dashboard_tick(); run(200);
    } else if (!strcmp(name, "dash_nowifi")) {         // 3 min sin datos y WiFi caído
        dashboard_init(scr);
        dashboard_update(sample(3200, -1100, -900, 78, 1200));
        run(600); dashboard_tick();
        WiFi.state = 6; g_now_ms += 190000; run(200); dashboard_tick(); run(200);
    } else if (!strcmp(name, "dash_nodata")) {         // nunca llegó nada, 40 s desde el arranque
        dashboard_init(scr);
        run(600); g_now_ms += 40000; run(200); dashboard_tick(); run(200);
    } else if (!strcmp(name, "dash_recover")) {        // obsoleto y luego llega un dato
        dashboard_init(scr);
        dashboard_update(sample(3200, -1100, -900, 78, 1200));
        run(600); g_now_ms += 75000; run(200); dashboard_tick(); run(200);
        dashboard_update(sample(2800, 200, 0, 80, 3000)); run(1200); dashboard_tick(); run(200);
    }
    else if (!strcmp(name, "dash_eta")) {            // batería descargando con autonomía estimada
        dashboard_init(scr);
        dashboard_update(sample(0, 350, 900, 41, 1250));
        run(700); dashboard_tick(); run(100);
    }
    else if (!strcmp(name, "flow_exp")) {      // sol, exportando y cargando batería
        extern uint8_t g_dash_view; g_dash_view = 1;
        extern volatile uint32_t g_batt_eta; g_batt_eta = (2u << 16) | 85;    // cargando: llena en 1h25
        dashboard_init(scr);
        dashboard_update(sample(4200, -1800, -1500, 78, 900));
        dashboard_update_daily(daily(9.8f, 8.4f, 2.1f, 3.0f));
        run(700); dashboard_tick(); run(100);
    } else if (!strcmp(name, "flow_imp")) {   // noche: importando y batería descargando
        extern uint8_t g_dash_view; g_dash_view = 1;
        dashboard_init(scr);
        dashboard_update(sample(0, 350, 900, 41, 1250));
        run(900); dashboard_tick(); run(100);
    } else if (!strcmp(name, "flow_idle")) {  // sin flujos
        extern uint8_t g_dash_view; g_dash_view = 1;
        dashboard_init(scr);
        extern volatile uint32_t g_batt_eta; g_batt_eta = 0;                  // sin estimación
        dashboard_update(sample(0, 10, 0, 100, 300));
        run(700); dashboard_tick(); run(100);
    } else if (!strcmp(name, "flow_long")) {  // la estimación más ancha: carga de red hasta un objetivo
        extern uint8_t g_dash_view; g_dash_view = 1;
        extern volatile uint32_t g_batt_eta; g_batt_eta = (80u << 24) | (2u << 16) | 45;   // «Al 80% en 45 min»
        dashboard_init(scr);
        extern bool g_wx_on; g_wx_on = true;                                  // con previsión: «28.4 de ~19 kWh»
        dashboard_update_daily(daily(28.4f, 38.8f, 24.8f, 28.4f));            // y totales de dos cifras
        dashboard_update(sample(0, 2400, -1500, 62, 900));
        run(700); dashboard_tick(); run(100);
    } else if (!strcmp(name, "flow_stale") || !strcmp(name, "flow_recover")) { // logger caído 75 s (y luego llega un dato)
        extern uint8_t g_dash_view; g_dash_view = 1;
        dashboard_init(scr);
        dashboard_update(sample(0, 350, 900, 41, 1250));
        run(600); dashboard_tick();
        g_now_ms += 75000; run(200); dashboard_tick(); run(200);
        if (!strcmp(name, "flow_recover")) {
            dashboard_update(sample(0, 350, 900, 40, 1250)); run(1200); dashboard_tick(); run(200);
        }
    } else if (!strcmp(name, "flow_toggle")) { // tarjetas -> toque en la barra -> flujo
        extern uint8_t g_dash_view; g_dash_view = 0;
        dashboard_init(scr);
        dashboard_update(sample(4200, -1800, -1500, 78, 900));
        run(300);
        lv_obj_t* tb = lv_obj_get_child(scr, 0);
        lv_obj_send_event(tb, LV_EVENT_CLICKED, nullptr);
        run(700);
    }
    else if (!strcmp(name, "toast")) {
        dashboard_init(scr);
        dashboard_update(sample(3200, -1100, -900, 78, 1200));
        pagination_dots_init(scr, 6); pagination_dots_set(2);
        run(300); dashboard_tick();
        ui_toast_show("Toca la casa para volver al inicio");
        run(400);
    }
    else if (!strcmp(name, "ota")) {
        dashboard_init(scr);
        dashboard_update(sample(3200, -1100, -900, 78, 1200));
        run(300);
        ota_overlay_show(); run(300);
        ota_overlay_progress(1254400, 2744320, false); run(100);
    }
    else if (!strncmp(name, "wx_", 3)) {                // tiempo: wx_dash / wx_popup / wx_clock / wx_cfg
        extern bool g_wx_on; g_wx_on = true;
        if (!strcmp(name, "wx_cfg") || !strcmp(name, "wx_search") || !strcmp(name, "wx_pick")) {   // wx_search: con resultados; wx_pick: uno elegido (sin aviso de error)
            config_screen_init(scr); click_label(scr, "Tiempo"); run(300);
            if (strcmp(name, "wx_cfg")) {
                lv_obj_t* q = find_ph(scr, "Madrid, Comunidad de Madrid, Espa\xC3\xB1\x61"); if (q) lv_textarea_set_text(q, "Vigo");
                click_label(scr, "Buscar"); run(100);
                g_now_ms += 400; config_screen_tick(); run(300);
                if (!strcmp(name, "wx_pick")) { click_label(scr, "Vigo, Pontevedra, Espa\xC3\xB1\x61"); run(300); }
            }
        } else {
            dashboard_init(scr);
            dashboard_update(sample(3200, -1100, -900, 78, 1200));
            run(1200); dashboard_tick(); run(100);
            if (!strcmp(name, "wx_popup")) { weather_popup_open(); run(300); }
            if (!strncmp(name, "wx_code", 7)) {         // wx_code<N>: caso extremo con el código WMO N (85 = el más ancho)
                extern int g_wx_code; g_wx_code = atoi(name + 7);
                weather_popup_open(); run(300);
            }
            if (!strncmp(name, "wx_fresh", 8)) {        // wx_fresh<N>: igual, con el dato recién actualizado (pie más corto)
                extern int g_wx_code; g_wx_code = atoi(name + 8);
                extern bool g_wx_fresh; g_wx_fresh = true;
                weather_popup_open(); run(300);
            }
            if (!strcmp(name, "wx_clock")) {
                clock_mode_set_energy(sample(3200, -1100, -900, 78, 1200));
                clock_mode_tick(true); run(300);
            }
        }
    }
    else if (!strncmp(name, "in_", 3)) {                // sonda interior: in_dash / in_clock (sin el tiempo) e
        extern bool g_in_on; g_in_on = true;            // in_wx_clock / in_wx_popup / in_wx_code85 (con él); in_sys
        extern bool g_wx_on; g_wx_on = !strncmp(name, "in_wx_", 6);
        if (!strcmp(name, "in_sys")) {
            config_screen_init(scr); click_label(scr, "Sistema"); run(300);
            lv_obj_t* l = find_label(scr, "Sonda interior"); if (l) lv_obj_scroll_to_view_recursive(l, LV_ANIM_OFF);
            run(300);
        } else {
            dashboard_init(scr);
            dashboard_update(sample(3200, -1100, -900, 78, 1200));
            run(1200); dashboard_tick(); run(100);
            if (strstr(name, "code85")) { extern int g_wx_code; g_wx_code = 85; }
            if (strstr(name, "popup") || strstr(name, "code85")) { weather_popup_open(); run(300); }
            if (strstr(name, "clock")) {
                clock_mode_set_energy(sample(3200, -1100, -900, 78, 1200));
                clock_mode_tick(true); run(300);
            }
        }
    }
    else if (!strcmp(name, "clock")) {
        dashboard_init(scr);
        dashboard_update(sample(3200, -1100, -900, 78, 1200));
        run(300);
        clock_mode_set_energy(sample(3200, -1100, -900, 78, 1200));
        clock_mode_tick(true); run(300);
    }
    else if (!strcmp(name, "stats")) {
        stats_screen_init(scr);
        DailyStats d{}; d.valid = true; d.pv_kwh = 9.8f; d.load_kwh = 8.4f; d.import_kwh = 2.1f; d.export_kwh = 3.0f; d.batt_charge_kwh = 1.9f; d.batt_discharge_kwh = 2.2f;
        stats_screen_update(d);
        run(400);
    }
    else if (!strcmp(name, "chart")) {
        chart_screen_init(scr); chart_screen_set_active(true); run(400);
    } else if (!strcmp(name, "chart_week")) {
        chart_screen_init(scr); chart_screen_set_active(true); run(200);
        click_label(scr, "24h"); run(400);
    } else if (!strcmp(name, "chart_hidden")) {   // semana con PV y Carga ocultas
        chart_screen_init(scr); chart_screen_set_active(true); run(200);
        click_label(scr, "24h"); run(200);
        click_label(scr, "PV"); click_label(scr, "Carga"); run(400);
    }
    else if (!strncmp(name, "wiz", 3)) {
        // Asistente: wiz_<escena>.
        const char* w = name + 4;
        auto is = [&](const char* k) { return !strcmp(w, k); };
        lv_obj_t* top = lv_layer_top();
        auto tap = [&](const char* t) { click_label(top, t); run(300); };
        auto type = [&](const char* t) { lv_textarea_set_text(find_textarea(top), t); run(100); };
        WiFi.state = 6;
        g_scan_mode = is("log2") ? 2 : is("lognone") || is("logbad") || is("serial") || is("ip") ? 0 : is("logsn") ? 4 : 1;
        if (is("scan")) WiFi.scanning = true;
        wizard_start(); run(300);
        if (is("welcome")) { run(300); return; }
        tap("Empezar " LV_SYMBOL_RIGHT);
        if (is("scan") || is("wifi")) { run(300); return; }
        if (is("ssid")) { tap("Otra red (oculta)"); return; }
        tap("MiRed");
        if (is("pass")) { type("secreta"); return; }
        if (is("upper")) { type("Secreta"); lv_keyboard_set_mode(find_keyboard(top), LV_KEYBOARD_MODE_USER_2); run(200); return; }
        type("secreta123");
        if (is("conn")) { WiFi.fail_reason = -1; tap("Conectar"); return; }
        if (is("badpass")) { WiFi.fail_reason = 15; tap("Conectar"); run(4000); return; }
        if (is("logsearch")) g_task_hold = true;
        tap("Conectar"); run(400);
        run(3500);
        if (is("log1") || is("log2") || is("lognone") || is("logsearch") || is("logsn")) return;
        if (is("back")) { tap(LV_SYMBOL_LEFT " Atr\xC3\xA1s"); return; }
        if (is("serial") || is("ip") || is("logbad")) {
            tap(LV_SYMBOL_EDIT " Escribir los datos");
            if (is("serial")) return;
            type("2712345678"); tap("Seguir");
            if (is("ip")) return;
            type("192.168.1.50"); tap("Probar"); run(500); return;
        }
        tap("Siguiente " LV_SYMBOL_RIGHT);
        if (is("web")) return;
        tap("Crear clave"); type("claveweb1");
        if (is("webkey")) return;
        tap("Aceptar"); tap("Siguiente " LV_SYMBOL_RIGHT);
        if (is("skip")) { lv_obj_send_event(find_label(top, "Omitir"), LV_EVENT_CLICKED, nullptr); run(300); }
    }
    else if (!strncmp(name, "pick_", 5)) {             // tarjetas «WiFi y red» e «Inversor»: elegir otra red u otro inversor
        const bool wifi = !strncmp(name + 5, "wifi", 4);
        g_scan_mode = 1;
        config_screen_init(scr); click_label(scr, wifi ? "WiFi y red" : "Inversor"); run(300);
        lv_obj_send_event(lv_obj_get_parent(find_label(scr, wifi ? "MiRed" : "192.168.1.50  (serie 2712345678)")), LV_EVENT_CLICKED, nullptr);
        run(3500);
        lv_obj_t* top = lv_layer_top();
        if (!strcmp(name, "pick_wifi_ok")) {
            click_label(top, "MiRed_invitados"); run(300);
            lv_textarea_set_text(find_textarea(top), "secreta123"); click_label(top, "Conectar"); run(700);
        }
        if (!strcmp(name, "pick_wifi_cancel")) { click_label(top, "Cancelar"); run(300); }
        if (!strcmp(name, "pick_inv_ok")) { click_label(top, "Usar este"); run(300); }
        g_now_ms += 400; config_screen_tick(); run(300);
    }
    else if (!strcmp(name, "cfg_net") || !strcmp(name, "cfg_net_open")) {   // «WiFi y red» con la zona horaria
        config_screen_init(scr); click_label(scr, "WiFi y red"); run(300);
        if (!strcmp(name, "cfg_net_open")) {
            lv_obj_t* dd = lv_obj_get_child(lv_obj_get_child(scr, 0), 0);   // se localiza abajo
            extern lv_obj_t* find_dropdown(lv_obj_t*); dd = find_dropdown(scr);
            if (dd) { lv_obj_send_event(dd, LV_EVENT_PRESSED, nullptr); lv_dropdown_open(dd); run(300); }
        }
    }
    else if (!strcmp(name, "cfg_kb")) {                 // teclado abierto: el campo enfocado sube por encima
        config_screen_init(scr); click_label(scr, "Tiempo"); run(300);
        lv_obj_t* ta = find_ph(scr, "0"); if (ta) { lv_obj_send_event(ta, LV_EVENT_FOCUSED, nullptr); lv_obj_add_state(ta, LV_STATE_FOCUSED); }
        run(600);
    }
    else if (!strcmp(name, "cfg_inv_pin")) {            // Seguridad, parte inferior: permitir cambios y PIN
        config_screen_init(scr);
        click_label(scr, "Seguridad"); run(300);
        lv_obj_t* l = find_label(scr, "PIN");
        if (l) { lv_obj_scroll_to_view_recursive(l, LV_ANIM_OFF); }
        run(300);
    }
    else if (!strncmp(name, "cfg_dirty", 9) || !strcmp(name, "cfg_leave")) {          // cambios sin guardar: cfg_dirty (menú) / cfg_dirty_sec / cfg_dirty_rst / cfg_leave
        config_screen_init(scr);
        click_label(scr, "Pantalla"); run(200);
        extern lv_obj_t* find_slider(lv_obj_t*); lv_obj_t* sl = find_slider(scr);
        if (sl) { lv_slider_set_value(sl, 60, LV_ANIM_OFF); lv_obj_send_event(sl, LV_EVENT_VALUE_CHANGED, nullptr); }
        g_now_ms += 400; config_screen_tick(); run(200);
        if (!strcmp(name, "cfg_dirty") || !strcmp(name, "cfg_dirty_rst")) {
            lv_obj_send_event(find_label(scr, LV_SYMBOL_LEFT "  Pantalla"), LV_EVENT_CLICKED, nullptr); run(200);
        }
        if (!strcmp(name, "cfg_dirty_rst")) {
            click_label(scr, "WiFi y red"); run(200);
            lv_obj_t* dd = find_dropdown(scr); if (dd) { lv_dropdown_set_selected(dd, 1); }
            g_now_ms += 400; config_screen_tick(); run(200);
        }
        if (!strcmp(name, "cfg_leave")) { config_screen_set_active(true); config_screen_set_active(false); }
        run(300);
    }
    else if (!strcmp(name, "cfg_picker")) {             // selector de rueda al tocar el valor de un deslizador
        config_screen_init(scr); click_label(scr, "Pantalla"); run(200);
        lv_obj_t* v = find_label(scr, "100 %");
        if (v) lv_obj_send_event(v, LV_EVENT_CLICKED, nullptr);
        run(300);
    }
    else if (!strncmp(name, "cfgs", 4)) {               // cfgs0..cfgs8 = secciones de Configuración (orden de SEC_*)
        static const char* ti[] = { "WiFi y red", "Inversor", "Mi instalaci\xC3\xB3n", "Pantalla", "Tiempo", "Avisos",
                                    "Seguridad", "Sistema", "Bater\xC3\xAD\x61 del inversor" };
        config_screen_init(scr);
        click_label(scr, ti[atoi(name + 4)]);
        run(300);
        if (strchr(name + 4, 'b')) { lv_obj_scroll_to_y(cfg_body(scr), 10000, LV_ANIM_OFF); run(300); }   // cfgsNb: parte final
        if (strchr(name + 4, 'd')) {                        // cfgsNbd: con el desplegable de la sección abierto
            lv_obj_t* l = find_label(scr, "Orientaci\xC3\xB3n");   // (solo Tiempo)
            lv_obj_t* dd = l ? find_dropdown(lv_obj_get_parent(l)) : nullptr;
            if (dd) { lv_dropdown_open(dd); run(300); }
        }
        g_now_ms += 6000; config_screen_tick(); run(100);   // IP y señal WiFi del refresco periódico
    }
    else if (!strncmp(name, "batt_", 5)) {              // «Batería»: batt_info (parte inferior) / batt_none (sin leer) / batt_dayoff
        extern InvConfig g_inv_cfg; extern uint32_t g_inv_cfg_ms;
        if (!strcmp(name, "batt_none"))   { g_inv_cfg = InvConfig(); g_inv_cfg_ms = 0; }
        if (!strcmp(name, "batt_dayoff")) { g_inv_cfg.days = 0x60; g_inv_cfg.slot[0].start_min = 90; }   // fin de semana; un tramo cruza medianoche
        config_screen_init(scr); click_label(scr, "Bater\xC3\xAD\x61 del inversor"); run(300);
        if (!strcmp(name, "batt_info")) { lv_obj_scroll_to_y(cfg_body(scr), 10000, LV_ANIM_OFF); run(300); }
    }
    else if (!strncmp(name, "upd_", 4)) {               // «Actualizaciones»: upd_idle / upd_list / upd_busy / upd_error / upd_pick
        extern int g_fw_mock;
        config_screen_init(scr); click_label(scr, "Sistema"); run(300);
        if (strcmp(name, "upd_idle")) {
            g_fw_mock = !strcmp(name, "upd_busy") ? 2 : !strcmp(name, "upd_error") ? 3 : 1;
            g_now_ms += 600; config_screen_tick(); run(300);
            if (!strcmp(name, "upd_pick")) {                  // desplegable abierto con la lista de versiones
                extern lv_obj_t* find_dropdown(lv_obj_t*); lv_obj_t* dd = find_dropdown(scr);
                if (dd) { lv_dropdown_open(dd); run(300); }
            }
        }
    }
    else if (!strcmp(name, "profile")) {                // pantalla Perfil de energía
        extern bool g_rich_days; g_rich_days = true;
        energy_profile_init(scr); energy_profile_set_active(true); run(400);
    }
    else if (!strncmp(name, "ctl_", 4)) {               // pantalla Control
        // ctl_mode / ctl_batt / ctl_ro (sin permiso) / ctl_edit (borrador) / ctl_bad (no válido)
        // ctl_review / ctl_wait / ctl_ok / ctl_partial
        extern bool g_inv_wr; g_inv_wr = strcmp(name, "ctl_ro") != 0;
        extern void sim_seed_profiles(); if (strcmp(name, "ctl_prof_empty")) sim_seed_profiles();
        extern char g_inv_pin[5]; snprintf(g_inv_pin, sizeof g_inv_pin, "%s", strcmp(name, "ctl_pin") ? "" : "1234");
        control_screen_init(scr); control_screen_set_active(true);
        g_now_ms += 100; control_screen_tick(); run(200);
        if (!strcmp(name, "ctl_mode") || !strcmp(name, "ctl_ro")) { click_label(scr, "Modo"); run(100); }
        if (!strncmp(name, "ctl_prof", 8)) {             // ctl_prof / _empty / _menu / _new / _review
            lv_obj_t* top = lv_layer_top();
            if (!strcmp(name, "ctl_prof_menu")) {
                lv_obj_t* l = find_label(scr, "Verano"); if (!l) { fprintf(stderr, "sin Verano\n"); exit(2); }
                lv_obj_t* box = lv_obj_get_parent(l);
                for (uint32_t k = 0; k < lv_obj_get_child_count(box); k++)
                    if (lv_obj_check_type(lv_obj_get_child(box, k), &lv_button_class))
                        lv_obj_send_event(lv_obj_get_child(box, k), LV_EVENT_CLICKED, nullptr);
            } else if (!strcmp(name, "ctl_prof_new")) {
                click_label(scr, LV_SYMBOL_PLUS " Nuevo perfil"); run(100);
                std::function<lv_obj_t*(lv_obj_t*)> ta = [&](lv_obj_t* o) -> lv_obj_t* {
                    if (lv_obj_check_type(o, &lv_textarea_class)) return o;
                    for (uint32_t k = 0; k < lv_obj_get_child_count(o); k++) if (lv_obj_t* r = ta(lv_obj_get_child(o, k))) return r;
                    return nullptr;
                };
                if (lv_obj_t* t = ta(top)) lv_textarea_set_text(t, "Puente de mayo");
            } else if (!strcmp(name, "ctl_prof_review")) {
                lv_obj_t* l = find_label(scr, "Verano"); if (l) lv_obj_send_event(lv_obj_get_parent(l), LV_EVENT_CLICKED, nullptr);
            }
            run(300);
        }
        auto step = [&](const char* label, const char* sym, int times) {   // pulsa − o + de una fila
            lv_obj_t* l = find_label(scr, label); if (!l) { fprintf(stderr, "sin fila %s\n", label); exit(2); }
            lv_obj_t* box = lv_obj_get_parent(l);
            for (uint32_t k = 0; k < lv_obj_get_child_count(box); k++) {
                lv_obj_t* b = lv_obj_get_child(box, k);
                if (lv_obj_check_type(b, &lv_button_class) && !strcmp(lv_label_get_text(lv_obj_get_child(b, 0)), sym))
                    for (int t = 0; t < times; t++) lv_obj_send_event(b, LV_EVENT_SHORT_CLICKED, nullptr);
            }
        };
        if (!strncmp(name, "ctl_tou", 7)) {               // ctl_tou / ctl_tou_slot (editor) / ctl_tou_edit (borrador) / ctl_tou_review
            click_label(scr, "Horario"); run(100);
            if (strcmp(name, "ctl_tou")) {
                lv_obj_t* l = find_label(scr, "2   04:00-08:00");
                if (!l) { fprintf(stderr, "sin tramo 2\n"); exit(2); }
                lv_obj_send_event(lv_obj_get_parent(l), LV_EVENT_CLICKED, nullptr); run(100);
                lv_obj_t* top = lv_layer_top();
                auto press = [&](int row, const char* sym, int n) {   // fila del editor: 0 empieza, 1 potencia, 2 objetivo
                    int seen = 0;
                    std::function<void(lv_obj_t*)> walk = [&](lv_obj_t* o) {
                        if (lv_obj_has_flag(o, LV_OBJ_FLAG_HIDDEN)) return;
                        if (lv_obj_check_type(o, &lv_button_class) && lv_obj_get_child_count(o) &&
                            !strcmp(lv_label_get_text(lv_obj_get_child(o, 0)), sym)) {
                            if (seen++ == row) for (int t = 0; t < n; t++) lv_obj_send_event(o, LV_EVENT_SHORT_CLICKED, nullptr);
                            return;
                        }
                        for (uint32_t k = 0; k < lv_obj_get_child_count(o); k++) walk(lv_obj_get_child(o, k));
                    };
                    walk(top);
                };
                press(0, LV_SYMBOL_PLUS, 12); press(2, LV_SYMBOL_MINUS, 10);   // tramo 2: 05:00 y 80 %
                run(100);
                if (strcmp(name, "ctl_tou_slot")) {
                    click_label(top, "Aceptar"); run(100);
                    lv_obj_t* d = find_label(scr, "D"); if (d) lv_obj_send_event(lv_obj_get_parent(d), LV_EVENT_CLICKED, nullptr);
                    run(100);
                    if (!strcmp(name, "ctl_tou_review")) { click_label(scr, "Revisar"); run(200); }
                }
            }
            run(300);
        }
        auto tap_val = [&](lv_obj_t* box) {   // toca el número (abre el selector con roller)
            for (uint32_t k = 0; k < lv_obj_get_child_count(box); k++) {
                lv_obj_t* o = lv_obj_get_child(box, k);
                if (lv_obj_check_type(o, &lv_label_class) && lv_obj_has_flag(o, LV_OBJ_FLAG_CLICKABLE)) {
                    lv_obj_send_event(o, LV_EVENT_CLICKED, nullptr); return;
                }
            }
            fprintf(stderr, "sin valor que tocar\n"); exit(2);
        };
        if (!strncmp(name, "ctl_pick", 8)) {              // ctl_pick_pct / ctl_pick_a / ctl_pick_w / ctl_pick_slot
            const char* tab = !strcmp(name, "ctl_pick_w") ? "Modo" : !strcmp(name, "ctl_pick_slot") ? "Horario" : "Bater\xC3\xAD\x61";
            click_label(scr, tab); run(100);
            if (!strcmp(name, "ctl_pick_slot")) {
                lv_obj_t* l = find_label(scr, "2   04:00-08:00");
                if (!l) { fprintf(stderr, "sin tramo 2\n"); exit(2); }
                lv_obj_send_event(lv_obj_get_parent(l), LV_EVENT_CLICKED, nullptr); run(100);
                lv_obj_t* pw = find_label(lv_layer_top(), "Potencia");
                if (!pw) { fprintf(stderr, "sin potencia\n"); exit(2); }
                lv_obj_t* p = lv_obj_get_parent(pw);
                const int i = (int)lv_obj_get_index(pw);
                lv_obj_send_event(lv_obj_get_child(p, i + 2), LV_EVENT_CLICKED, nullptr);   // etiqueta, −, valor, +
            } else {
                const char* row = !strcmp(name, "ctl_pick_w") ? "Importaci\xC3\xB3n m\xC3\xA1xima"
                                : !strcmp(name, "ctl_pick_a") ? "Carga m\xC3\xA1xima" : "Bater\xC3\xAD\x61 baja";
                lv_obj_t* l = find_label(scr, row); if (!l) { fprintf(stderr, "sin fila %s\n", row); exit(2); }
                tap_val(lv_obj_get_parent(l));
            }
            run(400);
        }
        if (!strncmp(name, "ctl_peak", 8)) {              // ctl_peak (límite de importación cambiado) / ctl_peak_review
            click_label(scr, "Modo"); run(100);
            step("Importaci\xC3\xB3n m\xC3\xA1xima", LV_SYMBOL_MINUS, 5); run(100);
            lv_obj_t* l = find_label(scr, "Importaci\xC3\xB3n m\xC3\xA1xima");
            if (l) lv_obj_scroll_to_view_recursive(lv_obj_get_parent(l), LV_ANIM_OFF);
            run(100);
            if (!strcmp(name, "ctl_peak_review")) { click_label(scr, "Revisar"); run(200); }
            run(300);
        }
        const bool batt = strncmp(name, "ctl_tou", 7) && strncmp(name, "ctl_prof", 8) && strncmp(name, "ctl_peak", 8) &&
                          strncmp(name, "ctl_pick", 8) &&
                          strcmp(name, "ctl_mode") && strcmp(name, "ctl_ro");
        if (batt) { click_label(scr, "Bater\xC3\xAD\x61"); run(100); }
        if (!strcmp(name, "ctl_bad")) step("Bater\xC3\xAD\x61 baja", LV_SYMBOL_MINUS, 6);
        else if (strcmp(name, "ctl_batt") && batt) { step("Carga m\xC3\xA1xima", LV_SYMBOL_PLUS, 4); step("Apagado", LV_SYMBOL_PLUS, 2); }
        if (!strcmp(name, "ctl_review") || !strcmp(name, "ctl_wait") || !strcmp(name, "ctl_ok") || !strcmp(name, "ctl_partial") ||
            !strcmp(name, "ctl_pin")) {
            click_label(scr, "Revisar"); run(200);
            if (strcmp(name, "ctl_review")) {
                click_label(lv_layer_top(), "Aplicar"); run(300);
                if (!strcmp(name, "ctl_pin")) {   // teclado del PIN con un intento fallido y dos cifras
                    std::function<lv_obj_t*(lv_obj_t*)> kp = [&](lv_obj_t* o) -> lv_obj_t* {
                        if (lv_obj_check_type(o, &lv_buttonmatrix_class) && !lv_obj_has_flag(lv_obj_get_parent(lv_obj_get_parent(o)), LV_OBJ_FLAG_HIDDEN)) return o;
                        for (uint32_t k = 0; k < lv_obj_get_child_count(o); k++) if (lv_obj_t* r = kp(lv_obj_get_child(o, k))) return r;
                        return nullptr;
                    };
                    lv_obj_t* m = kp(lv_layer_top());
                    auto key = [&](uint32_t id) { lv_buttonmatrix_set_selected_button(m, id); lv_obj_send_event(m, LV_EVENT_VALUE_CHANGED, nullptr); };
                    if (m) { key(8); key(8); key(8); key(8); key(0); key(1); }   // 9999 (falla) y luego 1 2
                    run(300);
                } else if (strcmp(name, "ctl_wait")) {
                    g_inv_write_result = InvWriteResult();
                    g_inv_write_result.status = !strcmp(name, "ctl_ok") ? INV_WR_OK : INV_WR_PARTIAL;
                    g_inv_write_result.bad = 1; g_inv_write_result.first_bad = 210; g_inv_write_result.blocks = 2;
                    g_inv_write_seq++; control_screen_tick(); run(300);
                }
            }
        }
        run(300);
    }
    else if (!strcmp(name, "config_menu")) {
        config_screen_init(scr); run(300);
    } else if (!strcmp(name, "config_wifi")) {
        config_screen_init(scr); click_label(scr, "WiFi y red"); run(300);
    } else if (!strcmp(name, "config_bad")) {       // puerto MQTT que no vale, escrito a mano
        config_screen_init(scr); click_label(scr, "Avisos"); run(100);
        lv_obj_t* ta = find_ta(scr, "1883");
        if (ta) { lv_textarea_set_text(ta, "9999"); lv_textarea_add_text(ta, "9"); lv_obj_scroll_to_view_recursive(ta, LV_ANIM_OFF); }
        run(300);
    }
    else if (!strcmp(name, "msgbox_long")) {            // botones con textos largos (borrado de datos, paso final)
        config_screen_init(scr); click_label(scr, "Sistema"); run(200);
        lv_obj_t* mbox = lv_msgbox_create(nullptr);
        lv_msgbox_add_title(mbox, LV_SYMBOL_WARNING " CONFIRMACI\xC3\x93N FINAL");
        lv_msgbox_add_text(mbox, "El historial NO se podr\xC3\xA1 recuperar. \xC2\xBF" "Borrarlo definitivamente?");
        lv_msgbox_add_footer_button(mbox, "No, cancelar");
        lv_msgbox_add_footer_button(mbox, "S\xC3\xAD, borrar definitivamente");
        ui_msgbox_scale(mbox);
        run(300);
    }
    else if (!strcmp(name, "msgbox") || !strcmp(name, "msgbox_old")) {   // cuadro de confirmación (modal)
        config_screen_init(scr); click_label(scr, "Sistema"); run(200);
        lv_obj_t* mbox = lv_msgbox_create(nullptr);
        lv_msgbox_add_title(mbox, "Actualizar firmware");
        lv_msgbox_add_text(mbox, "\xC2\xBFInstalar v4.5.2? El equipo se reiniciar\xC3\xA1 al terminar.");
        lv_msgbox_add_footer_button(mbox, "Cancelar");
        lv_msgbox_add_footer_button(mbox, "Instalar");
        if (!strcmp(name, "msgbox")) ui_msgbox_scale(mbox);
        run(300);
    }
    // Las pantallas que no son el dashboard llevan el botón «inicio» (como en main.cpp)
    static const char* const with_home[] = { "chart", "stats", "profile", "config", "cfg", "ctl_", "batt_", "upd_", "wx_cfg", "wx_search", "wx_pick", "pick_wifi_", "pick_inv_" };
    for (const char* p : with_home)
        if (!strncmp(name, p, strlen(p))) {
            home_button_init(scr, []() {}); home_button_set_dashboard(false); run(100);
            break;
        }
}
