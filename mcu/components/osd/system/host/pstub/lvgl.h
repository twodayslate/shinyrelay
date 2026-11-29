/* host stub of the LVGL calls the SYSTEM pages make (pages_shots.c records them: every label's text, place and colour) */
#pragma once
#include <stdint.h>
#include <stdbool.h>
#include <stddef.h>
typedef struct lv_font { int id; } lv_font_t;
typedef struct lv_obj { char text[200]; const void *style; const lv_font_t *font; int x, y, w, mode, kind; struct lv_obj *parent; } lv_obj_t;
typedef struct lv_style { int white; } lv_style_t;
typedef struct lv_img_dsc { int w, h; } lv_img_dsc_t;
typedef struct { uint8_t full; } lv_color_t;
#define LV_IMG_DECLARE(n) extern const lv_img_dsc_t n
enum { LV_ALIGN_TOP_LEFT = 1, LV_ALIGN_TOP_MID, LV_ALIGN_CENTER };
enum { LV_LABEL_LONG_WRAP, LV_LABEL_LONG_DOT, LV_LABEL_LONG_SCROLL_CIRCULAR };
enum { LV_OPA_COVER = 255 };
#define LV_SIZE_CONTENT 0x7FFF
lv_obj_t *lv_label_create(lv_obj_t *parent);
lv_obj_t *lv_img_create(lv_obj_t *parent);
void lv_img_set_src(lv_obj_t *o, const lv_img_dsc_t *d);
void lv_obj_align(lv_obj_t *o, int align, int x, int y);
void lv_obj_set_align(lv_obj_t *o, int align);
void lv_obj_set_pos(lv_obj_t *o, int x, int y);
void lv_obj_move_foreground(lv_obj_t *o);
void lv_obj_add_style(lv_obj_t *o, lv_style_t *s, int sel);
void lv_obj_remove_style(lv_obj_t *o, lv_style_t *s, int sel);
void lv_label_set_text(lv_obj_t *o, const char *t);
void lv_label_set_text_static(lv_obj_t *o, const char *t);
char *lv_label_get_text(const lv_obj_t *o);
void lv_obj_del(lv_obj_t *o);
void lv_label_set_long_mode(lv_obj_t *o, int m);
void lv_obj_set_size(lv_obj_t *o, int w, int h);
void lv_obj_set_style_text_font(lv_obj_t *o, const lv_font_t *f, int sel);
void lv_obj_set_style_pad_all(lv_obj_t *o, int v, int sel);
void lv_obj_set_style_bg_opa(lv_obj_t *o, int v, int sel);
void lv_obj_set_style_bg_color(lv_obj_t *o, lv_color_t c, int sel);
lv_color_t lv_color_black(void);
lv_color_t lv_color_white(void);
lv_obj_t *lv_qrcode_create(lv_obj_t *parent, int size, lv_color_t dark, lv_color_t light);
int lv_qrcode_update(lv_obj_t *q, const void *data, uint32_t len);
void lv_qrcode_delete(lv_obj_t *q);
uint32_t lv_tick_get(void);
