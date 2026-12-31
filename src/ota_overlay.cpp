#include "ota_overlay.h"
#include <lvgl.h>
#include "config.h"
#include "ui_constants.h"

static lv_obj_t* s_ota_overlay = nullptr;   // para poder retirarlo si la actualización falla
static lv_obj_t* s_bar   = nullptr;
static lv_obj_t* s_state = nullptr;
static int       s_shown = -1;              // último avance pintado: porcentaje, 100 (comprobando) o 101 (instalado)

void ota_overlay_hide() {
    if (s_ota_overlay) { lv_obj_delete(s_ota_overlay); s_ota_overlay = nullptr; }
    s_bar = s_state = nullptr;
    s_shown = -1;
}

void ota_overlay_show() {
    // Fondo negro completo sobre cualquier pantalla activa
    lv_obj_t* ov = lv_obj_create(lv_layer_top());
    s_ota_overlay = ov;
    lv_obj_set_size(ov, SCREEN_WIDTH, SCREEN_HEIGHT);
    lv_obj_set_pos(ov, 0, 0);
    lv_obj_set_style_bg_color(ov, lv_color_hex(0x0D1117), 0);
    lv_obj_set_style_bg_opa(ov, LV_OPA_COVER, 0);
    lv_obj_set_style_border_width(ov, 0, 0);
    lv_obj_set_style_pad_all(ov, 0, 0);
    ui_flag_off(ov, LV_OBJ_FLAG_SCROLLABLE);

    // Tarjeta central
    lv_obj_t* card = lv_obj_create(ov);
    lv_obj_set_size(card, SX(300), SY(196));
    lv_obj_center(card);
    lv_obj_set_style_bg_color(card, lv_color_hex(0x161B22), 0);
    lv_obj_set_style_bg_opa(card, LV_OPA_COVER, 0);
    lv_obj_set_style_border_color(card, lv_color_hex(0x1F6FEB), 0);
    lv_obj_set_style_border_width(card, 1, 0);
    lv_obj_set_style_radius(card, SS(10), 0);
    lv_obj_set_style_pad_all(card, SX(14), 0);
    ui_flag_off(card, LV_OBJ_FLAG_SCROLLABLE);
    ui_flag_off(card, LV_OBJ_FLAG_CLICKABLE);

    // Círculo azul con icono de engranaje — sin semántica de progreso
    lv_obj_t* circle = lv_obj_create(card);
    lv_obj_set_size(circle, SS(52), SS(52));
    lv_obj_set_style_bg_color(circle, lv_color_hex(0x1F6FEB), 0);
    lv_obj_set_style_bg_opa(circle, LV_OPA_COVER, 0);
    lv_obj_set_style_radius(circle, LV_RADIUS_CIRCLE, 0);
    lv_obj_set_style_border_width(circle, 0, 0);
    ui_flag_off(circle, LV_OBJ_FLAG_SCROLLABLE);
    ui_flag_off(circle, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_align(circle, LV_ALIGN_TOP_MID, 0, 0);

    lv_obj_t* icon = lv_label_create(circle);
    lv_label_set_text(icon, LV_SYMBOL_SETTINGS);
    lv_obj_set_style_text_color(icon, lv_color_hex(0xFFFFFF), 0);
    lv_obj_set_style_text_font(icon, &FONT_LARGE, 0);
    lv_obj_center(icon);

    // Título
    lv_obj_t* title = lv_label_create(card);
    lv_label_set_text(title, "Actualizando firmware");
    lv_obj_set_style_text_color(title, lv_color_hex(0xEAEAEA), 0);
    lv_obj_set_style_text_font(title, &FONT_NORMAL, 0);
    lv_obj_align_to(title, circle, LV_ALIGN_OUT_BOTTOM_MID, 0, SY(12));

    // Avance
    s_bar = lv_bar_create(card);
    lv_obj_set_size(s_bar, LV_PCT(100), SY(12));
    lv_bar_set_range(s_bar, 0, 100);
    lv_obj_set_style_bg_color(s_bar, lv_color_hex(0x30363D), LV_PART_MAIN);
    lv_obj_set_style_bg_opa(s_bar, LV_OPA_COVER, LV_PART_MAIN);
    lv_obj_set_style_bg_color(s_bar, lv_color_hex(0x1F6FEB), LV_PART_INDICATOR);
    lv_obj_set_style_bg_opa(s_bar, LV_OPA_COVER, LV_PART_INDICATOR);
    lv_obj_align(s_bar, LV_ALIGN_TOP_MID, 0, SS(52) + SY(46));

    s_state = lv_label_create(card);
    lv_label_set_text(s_state, "Preparando la descarga...");
    lv_obj_set_width(s_state, LV_PCT(100));
    lv_obj_set_style_text_align(s_state, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_set_style_text_color(s_state, lv_color_hex(0xEAEAEA), 0);
    lv_obj_set_style_text_font(s_state, &FONT_SMALL, 0);
    lv_obj_align_to(s_state, s_bar, LV_ALIGN_OUT_BOTTOM_MID, 0, SY(8));

    lv_obj_t* sub = lv_label_create(card);
    lv_label_set_text(sub, "No desconectes el equipo");
    lv_obj_set_style_text_color(sub, C_MUTED, 0);
    lv_obj_set_style_text_font(sub, &FONT_SMALL, 0);
    lv_obj_align(sub, LV_ALIGN_BOTTOM_MID, 0, 0);
}

void ota_overlay_progress(uint32_t done, uint32_t total, bool finished) {
    if (!s_ota_overlay) return;
    int p = -1;
    if (finished)                 p = 101;
    else if (done && total)       p = done >= total ? 100 : (int)((uint64_t)done * 100 / total);
    if (p == s_shown || p < 0) return;
    s_shown = p;
    if (p == 101)      lv_label_set_text(s_state, "Instalado. Reiniciando...");
    else if (p == 100) lv_label_set_text(s_state, "Comprobando...");
    else               lv_label_set_text_fmt(s_state, "%d %%  (%u de %u KiB)", p, (unsigned)(done / 1024), (unsigned)(total / 1024));
    lv_bar_set_value(s_bar, p > 100 ? 100 : p, LV_ANIM_OFF);
    lv_refr_now(nullptr);         // sin lv_timer_handler(): ni toques ni temporizadores de las pantallas
}
