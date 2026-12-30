#include "slide_cover.h"

#if defined(BOARD_GUITION_JC1060P470) || defined(BOARD_GUITION_JC4880P443C) || !LV_USE_SNAPSHOT
void slide_cover_begin(lv_obj_t*) {}
void slide_cover_tick() {}
void slide_cover_enable(bool) {}
#else

#include "tuning.h"
#include "ui_flags.h"

namespace {
struct Foto {
    lv_draw_buf_t* buf  = nullptr;
    int            tile = -1;       // pantalla que contiene; -1 = nada
    uint32_t       t    = 0;        // cuándo se tomó
};
constexpr int N_FOTOS = 3;          // la actual y sus dos vecinas
Foto      s_fotos[N_FOTOS];
lv_obj_t* s_tv    = nullptr;
lv_obj_t* s_tapa  = nullptr;
lv_obj_t* s_img[2] = {nullptr, nullptr};
bool      s_on     = true;
bool      s_activa = false;
int       s_vis[2] = {-1, -1};      // pantallas puestas ahora en s_img

int ancho()   { return (int)lv_obj_get_width(s_tv); }
int n_tiles() { return (int)lv_obj_get_child_count(s_tv); }

Foto* buscar(int tile) {
    for (Foto& f : s_fotos) if (f.tile == tile) return &f;
    return nullptr;
}

// Dibuja la pantalla en una imagen. Reutiliza la suya o la más lejana a `tile` que no se esté viendo.
Foto* fotografiar(int tile) {
    if (tile < 0 || tile >= n_tiles()) return nullptr;
    Foto* f = buscar(tile);
    if (!f) {
        int peor = -1;
        for (Foto& c : s_fotos) {
            if (s_activa && c.tile >= 0 && (c.tile == s_vis[0] || c.tile == s_vis[1])) continue;
            const int d = c.tile < 0 ? 1000 : LV_ABS(c.tile - tile);
            if (d > peor) { peor = d; f = &c; }
        }
        if (!f) return nullptr;
    }
    lv_obj_t* obj = lv_obj_get_child(s_tv, tile);
    f->tile = -1;
    if (!f->buf) f->buf = lv_snapshot_create_draw_buf(obj, LV_COLOR_FORMAT_RGB565);
    if (!f->buf || lv_snapshot_take_to_draw_buf(obj, LV_COLOR_FORMAT_RGB565, f->buf) != LV_RESULT_OK) return nullptr;
    f->tile = tile;
    f->t    = lv_tick_get();
    return f;
}

Foto* foto_reciente(int tile, uint32_t max_ms) {
    Foto* f = buscar(tile);
    return (f && lv_tick_elaps(f->t) < max_ms) ? f : fotografiar(tile);
}

void quitar() {
    s_activa = false;
    s_vis[0] = s_vis[1] = -1;
    ui_flag_on(s_tapa, LV_OBJ_FLAG_HIDDEN);
}

// Coloca las imágenes según el desplazamiento del tileview.
void colocar() {
    const int w = ancho(), x = (int)lv_obj_get_scroll_x(s_tv);
    const int izq = x < 0 ? -1 : x / w;               // la de la izquierda de las dos visibles
    const int par[2] = {izq, x % w ? izq + 1 : -1};
    for (int i = 0; i < 2; i++) {
        const int t = par[i];
        if (t < 0 || t >= n_tiles()) continue;        // rebote en los extremos: se ve el fondo
        const int k = t & 1;                          // cada pantalla usa siempre la misma imagen (par/impar)
        lv_obj_t* img = s_img[k];
        if (s_vis[k] != t) {
            s_vis[k] = -1;                            // su imagen anterior ya se puede reutilizar
            Foto* f = foto_reciente(t, TUNE_SLIDE_MAX_AGE_MS);
            if (!f) { quitar(); return; }             // sin memoria: se ve el deslizamiento normal
            lv_image_set_src(img, f->buf);
            s_vis[k] = t;
        }
        lv_obj_set_x(img, t * w - x);
    }
    // Una imagen que ya no se ve se aparta (en un salto de varias pantallas)
    for (int k = 0; k < 2; k++)
        if (s_vis[k] >= 0 && s_vis[k] != par[0] && s_vis[k] != par[1]) lv_obj_set_x(s_img[k], w);
}

void tv_cb(lv_event_t* e) {
    if (lv_event_get_target_obj(e) != s_tv) return;
    const lv_event_code_t code = lv_event_get_code(e);
    if (code == LV_EVENT_SCROLL_BEGIN) {
        if (!s_on || s_activa) return;
        const int w = ancho(), x = (int)lv_obj_get_scroll_x(s_tv);
        if (w <= 0 || x % w) return;                  // ya a medio camino: seguir como esté
        const int cur = x / w;
        // La que se está viendo, siempre recién dibujada; con la tapa puesta no debe notarse el cambio
        if (!fotografiar(cur)) return;
        // Si se va a una pantalla concreta (casa, puntos), preparar la siguiente ANTES de que arranque la animación
        const int dest = lv_obj_get_index(lv_tileview_get_tile_active(s_tv));
        if (dest != cur) foto_reciente(cur + (dest > cur ? 1 : -1), TUNE_SLIDE_MAX_AGE_MS);
        s_activa = true;
        s_vis[0] = s_vis[1] = -1;
        lv_obj_set_x(s_img[0], w);
        lv_obj_set_x(s_img[1], w);
        colocar();
        if (s_activa) ui_flag_off(s_tapa, LV_OBJ_FLAG_HIDDEN);
    } else if (code == LV_EVENT_SCROLL && s_activa) {
        colocar();
    }
}
}  // namespace

void slide_cover_begin(lv_obj_t* tileview) {
    s_tv = tileview;
    const lv_color_t fondo = lv_obj_get_style_bg_color(tileview, LV_PART_MAIN);
    // La foto de una pantalla con el fondo transparente saldría en negro
    for (int i = 0; i < n_tiles(); i++) {
        lv_obj_t* t = lv_obj_get_child(tileview, i);
        lv_obj_set_style_bg_color(t, fondo, 0);
        lv_obj_set_style_bg_opa(t, LV_OPA_COVER, 0);
    }
    s_tapa = lv_obj_create(lv_obj_get_parent(tileview));
    lv_obj_remove_style_all(s_tapa);
    lv_obj_set_size(s_tapa, lv_pct(100), lv_pct(100));
    lv_obj_set_style_bg_color(s_tapa, fondo, 0);
    lv_obj_set_style_bg_opa(s_tapa, LV_OPA_COVER, 0);     // opaca: LVGL no dibuja lo que hay debajo
    ui_flag_off(s_tapa, LV_OBJ_FLAG_CLICKABLE);           // el dedo sigue llegando al tileview
    ui_flag_off(s_tapa, LV_OBJ_FLAG_SCROLLABLE);
    for (lv_obj_t*& img : s_img) img = lv_image_create(s_tapa);
    ui_flag_on(s_tapa, LV_OBJ_FLAG_HIDDEN);
    lv_obj_add_event_cb(tileview, tv_cb, LV_EVENT_SCROLL_BEGIN, nullptr);
    lv_obj_add_event_cb(tileview, tv_cb, LV_EVENT_SCROLL, nullptr);
}

void slide_cover_enable(bool on) {
    s_on = on;
    if (!on && s_activa) quitar();
}

void slide_cover_tick() {
    if (!s_tv || !s_on) return;
    const int w = ancho(), x = (int)lv_obj_get_scroll_x(s_tv);
    if (w <= 0) return;
    if (s_activa) {
        lv_point_t fin;
        lv_obj_get_scroll_end(s_tv, &fin);            // con la animación en marcha, su destino
        if (x % w == 0 && fin.x == x && !lv_obj_is_scrolling(s_tv)) quitar();
        return;
    }
    // En reposo, tener listas las vecinas para que el dedo no espere al empezar. Una por vuelta, sin tocar
    // la pantalla y solo si no hay otra pantalla cargada (arranque).
    if (x % w || lv_screen_active() != lv_obj_get_parent(s_tv)) return;
    if (lv_display_get_inactive_time(nullptr) < TUNE_SLIDE_IDLE_MS ||
        lv_display_get_inactive_time(nullptr) > TUNE_SLIDE_IDLE_MAX_MS) return;
    const int cur = x / w;
    const int vecinas[2] = {cur - 1, cur + 1};
    for (int t : vecinas) {
        if (t < 0 || t >= n_tiles()) continue;
        const Foto* f = buscar(t);
        if (f && lv_tick_elaps(f->t) < TUNE_SLIDE_REFRESH_MS) continue;
        fotografiar(t);
        return;
    }
}
#endif
