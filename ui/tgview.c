/* Telegram on Pip: the last message as plain big text under Pip's face (no card, no caption, no notification) and
   the sticker picker. tg.c shows a message with tgview_show(); a tap on the text clears it and opens "stickers";
   a tile calls the callback given to tgview_on_sticker() and goes back to Pip's face. */
#include "tgview.h"
#include "pip.h"
#include "shell.h"
#include "theme.h"
#include <stdlib.h>
#include <string.h>

#define SCR 466
#define TG_W 296
#define TG_X ((SCR - TG_W) / 2) /* under the face, inside the round glass */
#define TG_Y 304
#define TG_H 108 /* 304..412: room for 2 title lines, 3 body lines or 4 small ones */

static struct {
    char *text;                  /* the last tgview_show(): on the heap, a Telegram message can be long */
    void (*sticker_cb)(int idx); /* tg.c: the user picked a sticker */
    lv_obj_t *box, *label;       /* the touchable area under the face and its text */
    bool shown;
} tv;

/* how many characters (not bytes) a UTF-8 string has */
static int utf8_len(const char *s)
{
    int n = 0;
    for (const unsigned char *p = (const unsigned char *)s; *p; p++)
        if ((*p & 0xC0) != 0x80) n++;
    return n;
}

/* ---------- the text under the face (on Pip's screen) ---------- */

static void tg_tap(lv_event_t *e)
{
    (void)e;
    tv.shown = false; /* the text is gone once tapped */
    if (tv.box) lv_obj_add_flag(tv.box, LV_OBJ_FLAG_HIDDEN);
    shell_open("stickers"); /* answer with a sticker */
}

static void tg_build(void)
{
    if (!tv.box) return;
    lv_obj_clean(tv.box); /* the label is made again: th_text() upper-cases it for the capitals-only fonts */
    tv.label = NULL;
    const char *text = tv.text;
    if (!text || !text[0]) {
        tv.shown = false;
        lv_obj_add_flag(tv.box, LV_OBJ_FLAG_HIDDEN);
        return;
    }
    tv.shown = true;
    int n = utf8_len(text);
    /* the theme fonts keep lower case glyphs too: a plain label (not th_text, which capitalises) reads as written */
    /* body/small carry lower case Cyrillic too; the th->title subset is capitals-only (it made "Привет" -> "П□ивет") */
    const lv_font_t *font = n <= 90 ? th->body : th->small;
    lv_obj_t *l = tv.label = lv_label_create(tv.box);
    lv_label_set_text(l, text);
    lv_obj_set_style_text_font(l, font, 0);
    lv_obj_set_style_text_color(l, lv_color_hex(th->text), 0);
    lv_obj_set_style_text_letter_space(l, th->caps ? 1 : 0, 0);
    int lh = lv_font_get_line_height(font);
    int maxh = (TG_H / lh) * lh; /* as many whole lines as fit */
    if (maxh < lh) maxh = lh;
    lv_point_t sz;
    lv_text_get_size(&sz, text, font, th->caps ? 1 : 0, 0, TG_W, LV_TEXT_FLAG_NONE);
    if (sz.y > maxh) { /* too tall: a fixed window that ends with "..." and never leaves the glass */
        lv_obj_set_size(l, TG_W, maxh);
        lv_label_set_long_mode(l, LV_LABEL_LONG_DOT);
    } else { /* fits: the label is exactly as tall as its lines, so centring centres the text itself */
        lv_obj_set_size(l, TG_W, LV_SIZE_CONTENT);
        lv_label_set_long_mode(l, LV_LABEL_LONG_WRAP);
    }
    lv_obj_set_style_text_align(l, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_remove_flag(l, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_center(l);
    lv_obj_remove_flag(tv.box, LV_OBJ_FLAG_HIDDEN);
}

void tgview_attach(lv_obj_t *parent)
{
    lv_obj_t *b = tv.box = lv_obj_create(parent);
    lv_obj_remove_style_all(b); /* no card, no frame: just text on the face's background */
    lv_obj_set_pos(b, TG_X, TG_Y);
    lv_obj_set_size(b, TG_W, TG_H);
    lv_obj_remove_flag(b, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_add_flag(b, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_add_event_cb(b, tg_tap, LV_EVENT_CLICKED, NULL);
    lv_obj_add_flag(b, LV_OBJ_FLAG_HIDDEN);
    tg_build();
}

bool tgview_active(void) { return tv.shown; }

void tgview_show(const char *text)
{
    free(tv.text);
    tv.text = NULL;
    size_t n = text ? strlen(text) : 0;
    if (n && (tv.text = malloc(n + 1))) memcpy(tv.text, text, n + 1);
    pip_wake();
    if (strcmp(shell_where(), "pip") != 0) shell_home(); /* the text lives on Pip's face: come back to it */
    tg_build();                                          /* if already on Pip, this just updates the text */
}

/* ---------- the sticker picker ("stickers") ---------- */

static const char *const sticker_names[6] = {"люблю", "целую", "обнимаю", "скучаю", "улыбка", "класс"};

static void sticker_pick(lv_event_t *e)
{
    int idx = (int)(intptr_t)lv_event_get_user_data(e);
    if (tv.sticker_cb) tv.sticker_cb(idx);
    shell_home();
}

void sticker_open(lv_obj_t *scr)
{
    th_header(scr, "стикеры", 40);
    const int tw = 146, th_ = 66, gx = 12, gy = 12, x0 = (SCR - 2 * tw - gx) / 2, y0 = 124;
    const lv_font_t *font = th->body ? th->body : th->button;
    for (int i = 0; i < 6; i++) {
        lv_obj_t *b = lv_obj_create(scr);
        lv_obj_remove_style_all(b);
        lv_obj_set_pos(b, x0 + (i % 2) * (tw + gx), y0 + (i / 2) * (th_ + gy));
        lv_obj_set_size(b, tw, th_);
        lv_obj_set_style_radius(b, th->radius, 0);
        lv_obj_set_style_bg_opa(b, LV_OPA_COVER, 0);
        lv_obj_set_style_bg_color(b, lv_color_hex(th->panel), 0);
        lv_obj_set_style_border_width(b, 2, 0);
        lv_obj_set_style_border_color(b, lv_color_hex(TH_TERMINAL ? th->text : th->faint), 0);
        lv_obj_add_flag(b, LV_OBJ_FLAG_CLICKABLE);
        lv_obj_remove_flag(b, LV_OBJ_FLAG_SCROLLABLE);
        lv_obj_add_event_cb(b, sticker_pick, LV_EVENT_CLICKED, (void *)(intptr_t)i);
        lv_obj_t *l = th_text(b, font, th->text, sticker_names[i]);
        lv_obj_set_width(l, tw - 8);
        lv_obj_set_style_text_align(l, LV_TEXT_ALIGN_CENTER, 0);
        lv_obj_center(l);
    }
    if (TH_TERMINAL) th_footer(scr, TH_DOWN " назад", 392);
    else th_text_at(scr, th->tiny, th->dim, "нажми на стикер", -1, 384);
}

void sticker_close(void) {}

bool sticker_button(int id)
{
    if (id == PIP_BTN_BOOT) shell_home(); /* bottom button: back to Pip */
    return true;                          /* the top button does nothing here */
}

void tgview_on_sticker(void (*cb)(int idx)) { tv.sticker_cb = cb; }
