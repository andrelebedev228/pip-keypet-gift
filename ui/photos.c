#include "photos.h"
#include "theme.h"
#include <stdio.h>
#include <string.h>

#define SCR 466
#ifdef KEYPET_PHOTOS
extern const photo_t photos[];
extern const int photo_count;
#else
static const photo_t dummy[] = {{0, 0, 0, NULL, "Добавь фото в private/photos"}};
#define photos dummy
#define photo_count 0
#endif

static struct {
    lv_obj_t *canvas, *cap, *idx;
    lv_draw_buf_t *buf;
    int i;
} ph;

static void show(void)
{
    if (photo_count <= 0) return;
    const photo_t *p = &photos[ph.i];
    uint16_t *px = (uint16_t *)ph.buf->data;
    int stride = lv_draw_buf_width_to_stride(SCR, LV_COLOR_FORMAT_RGB565) / 2;
    for (int y = 0; y < SCR; y++) {
        const uint8_t *row = y < p->h ? p->bits + (size_t)y * p->stride : NULL;
        for (int x = 0; x < SCR; x++) {
            bool on = row && x < p->w && (row[x >> 3] >> (7 - (x & 7))) & 1;
            px[y * stride + x] = on ? 0xFFFF : 0x0000;
        }
    }
    lv_obj_invalidate(ph.canvas);
    lv_label_set_text(ph.cap, p->caption && *p->caption ? p->caption : "");
    lv_label_set_text_fmt(ph.idx, "%d / %d", ph.i + 1, photo_count);
}

static void next_cb(lv_event_t *e)
{
    (void)e;
    if (photo_count <= 0) return;
    if (++ph.i >= photo_count) ph.i = 0;
    show();
}

void photos_open(lv_obj_t *scr)
{
    ph.i = 0;
    if (photo_count <= 0) {
        lv_obj_t *a = th_text(scr, th->body, th->dim, "Пока нет фото");
        lv_obj_align(a, LV_ALIGN_CENTER, 0, -30);
        lv_obj_t *b = th_text(scr, th->small, th->faint, "добавь в private/photos и пересобери");
        lv_obj_align(b, LV_ALIGN_CENTER, 0, 26);
        return;
    }
    ph.buf = lv_draw_buf_create(SCR, SCR, LV_COLOR_FORMAT_RGB565, 0);
    if (!ph.buf) return;
    ph.canvas = lv_canvas_create(scr);
    lv_canvas_set_draw_buf(ph.canvas, ph.buf);
    lv_obj_set_pos(ph.canvas, 0, 0);
    lv_obj_add_flag(ph.canvas, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_add_event_cb(ph.canvas, next_cb, LV_EVENT_CLICKED, NULL);

    lv_obj_t *plate = th_box(scr, 30, 398, SCR - 60, 52, th->radius, 0x000000);
    lv_obj_set_style_bg_opa(plate, LV_OPA_70, 0);
    ph.cap = th_text(plate, th->small, 0xFFFFFF, "");
    lv_obj_set_width(ph.cap, SCR - 80);
    lv_label_set_long_mode(ph.cap, LV_LABEL_LONG_DOT);
    lv_obj_set_style_text_align(ph.cap, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_align(ph.cap, LV_ALIGN_CENTER, 0, 0);
    lv_obj_t *ip = th_box(scr, 170, 10, 126, 28, th->radius, 0x000000);
    lv_obj_set_style_bg_opa(ip, LV_OPA_60, 0);
    ph.idx = th_text(ip, th->tiny, 0xFFFFFF, "");
    lv_obj_center(ph.idx);
    show();
}

void photos_close(void)
{
    if (ph.canvas) lv_obj_delete(ph.canvas), ph.canvas = NULL;
    if (ph.buf) lv_draw_buf_destroy(ph.buf), ph.buf = NULL;
    ph.cap = ph.idx = NULL;
}
