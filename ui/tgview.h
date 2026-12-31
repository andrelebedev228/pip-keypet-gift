/* Telegram on Pip: the last message as big plain text under Pip's face (no card, no notification, no "Telegram"
   caption) and the sticker picker. The firmware's tg.c calls tgview_show() with a message and gets the chosen
   sticker back through tgview_on_sticker(). */
#pragma once
#include "lvgl.h"
#include <stdbool.h>
#include <stdint.h>

/* host -> UI: show this text under Pip's face (goes back to Pip if another app is open; wakes the screen;
   call under ui_lock). An empty or NULL text hides it. */
void tgview_show(const char *text);
/* UI -> host: the user picked sticker idx (0..5: люблю, целую, обнимаю, скучаю, улыбка, класс) */
void tgview_on_sticker(void (*cb)(int idx));

/* the label under Pip's face, built by pip_create() after phone_glance_attach() */
void tgview_attach(lv_obj_t *parent);
bool tgview_active(void);   /* true while a Telegram text is shown */

/* the "stickers" app (in the menu) */
void sticker_open(lv_obj_t *scr);
void sticker_close(void);
bool sticker_button(int id);
