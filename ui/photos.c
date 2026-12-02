#include "photos.h"
#include "theme.h"
#include <stdio.h>

#define SCR 466
static struct {
    lv_obj_t *canvas, *idx, *empty;
    lv_draw_buf_t *buf; /* kept between opens: a pending flash read may still be writing it */
    lv_timer_t *timer;
    int i, n;
} g;

static void show(void)
{
    if (g.n <= 0) return;
    lv_label_set_text_fmt(g.idx, "%d / %d ...", g.i + 1, g.n);
    if (!gallery_request(g.i, (uint16_t *)g.buf->data)) lv_label_set_text(g.idx, "нет фото");
}

static void loaded_cb(lv_timer_t *t)
{
    (void)t;
    if (!gallery_take_ready()) return;
    lv_obj_invalidate(g.canvas);
    lv_label_set_text_fmt(g.idx, "%d / %d", g.i + 1, g.n);
}

static void next_cb(lv_event_t *e)
{
    (void)e;
    if (g.n <= 0) return;
    if (++g.i >= g.n) g.i = 0;
    show();
}

void photos_open(lv_obj_t *scr)
{
    g.n = gallery_count();
    g.i = 0;
    if (g.n <= 0) {
        lv_obj_t *a = th_text(scr, th->body, th->dim, "Галерея пуста");
        lv_obj_align(a, LV_ALIGN_CENTER, 0, -30);
        g.empty = th_text(scr, th->small, th->faint, "пришли фото в Telegram");
        lv_obj_align(g.empty, LV_ALIGN_CENTER, 0, 26);
        return;
    }
    int want = gallery_take_show();
    if (want >= 0 && want < g.n) g.i = want;
    if (!g.buf) g.buf = lv_draw_buf_create(SCR, SCR, LV_COLOR_FORMAT_RGB565, 0);
    if (!g.buf) return;
    g.canvas = lv_canvas_create(scr);
    lv_canvas_set_draw_buf(g.canvas, g.buf);
    lv_obj_set_pos(g.canvas, 0, 0);
    lv_obj_add_flag(g.canvas, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_add_event_cb(g.canvas, next_cb, LV_EVENT_CLICKED, NULL);

    lv_obj_t *ip = th_box(scr, 170, 10, 126, 28, th->radius, 0x000000);
    lv_obj_set_style_bg_opa(ip, LV_OPA_60, 0);
    g.idx = th_text(ip, th->tiny, 0xFFFFFF, "");
    lv_obj_center(g.idx);
    show();
    g.timer = lv_timer_create(loaded_cb, 50, NULL);
}

void photos_close(void)
{
    if (g.timer) lv_timer_delete(g.timer), g.timer = NULL;
    if (g.canvas) lv_obj_delete(g.canvas), g.canvas = NULL;
    g.idx = g.empty = NULL; /* the PSRAM buffer stays for the next open and for a read already in flight */
}
