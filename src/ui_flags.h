#pragma once
#include <lvgl.h>

// Flags de los objetos LVGL con una sola forma de escribirlos para las dos versiones del proyecto:
//
//   ui_flag_on(obj, LV_OBJ_FLAG_HIDDEN);   ui_flag_off(obj, LV_OBJ_FLAG_SCROLLABLE);
//   if (ui_flag_is(obj, LV_OBJ_FLAG_HIDDEN)) ...
//
// LVGL 9.6 (Guition) deja obsoletas lv_obj_add_flag/remove_flag/has_flag en favor de una función por
// flag (lv_obj_set_hidden…), que LVGL 9.5 (Sunton) no tiene. El flag es un parámetro de plantilla:
// tiene que ser una constante y uno solo (sin «|»), y usar uno que no esté en la lista de abajo no
// compila en 9.6 (se añade una línea). Cuando la Sunton pase a 9.6 se puede quitar la rama antigua.

#if LVGL_VERSION_MAJOR > 9 || (LVGL_VERSION_MAJOR == 9 && LVGL_VERSION_MINOR >= 6)

template <lv_obj_flag_t F> struct UiFlag;   // sin definir a propósito: flag no contemplado = error
#define UI_FLAG_DEF(F, name)                                                        \
    template <> struct UiFlag<F> {                                                  \
        static void set(lv_obj_t* o, bool on) { lv_obj_set_##name(o, on); }         \
        static bool is(const lv_obj_t* o)     { return lv_obj_is_##name(o); }       \
    };
UI_FLAG_DEF(LV_OBJ_FLAG_HIDDEN,            hidden)
UI_FLAG_DEF(LV_OBJ_FLAG_CLICKABLE,         clickable)
UI_FLAG_DEF(LV_OBJ_FLAG_SCROLLABLE,        scrollable)
UI_FLAG_DEF(LV_OBJ_FLAG_GESTURE_BUBBLE,    gesture_bubble)
UI_FLAG_DEF(LV_OBJ_FLAG_IGNORE_LAYOUT,     ignore_layout)
UI_FLAG_DEF(LV_OBJ_FLAG_OVERFLOW_VISIBLE,  overflow_visible)
UI_FLAG_DEF(LV_OBJ_FLAG_FLEX_IN_NEW_TRACK, flex_in_new_track)
#undef UI_FLAG_DEF
template <> struct UiFlag<LV_OBJ_FLAG_USER_1> {
    static void set(lv_obj_t* o, bool on) { lv_obj_set_user_flag(o, 0, on); }
    static bool is(lv_obj_t* o)           { return lv_obj_get_user_flag(o, 0); }
};

#else

template <lv_obj_flag_t F> struct UiFlag {
    static void set(lv_obj_t* o, bool on) { if (on) lv_obj_add_flag(o, F); else lv_obj_remove_flag(o, F); }
    static bool is(const lv_obj_t* o)     { return lv_obj_has_flag(o, F); }
};

#endif

#define ui_flag_on(obj, flag)   UiFlag<(flag)>::set((obj), true)
#define ui_flag_off(obj, flag)  UiFlag<(flag)>::set((obj), false)
#define ui_flag_is(obj, flag)   UiFlag<(flag)>::is((obj))
