/* The Telegram gallery: the firmware stores 466x466 RGB565 frames in flash; the UI only asks for one at a time. */
#pragma once
#include "lvgl.h"
#include <stdbool.h>
#include <stdint.h>

void photos_open(lv_obj_t *scr);
void photos_close(void);

/* host -> UI */
int gallery_count(void);
bool gallery_request(int index, uint16_t *dst); /* ask the host to read this frame into dst (466*466 RGB565) */
bool gallery_take_ready(void);                  /* true once, when the requested frame is in dst */
int gallery_take_show(void);                    /* a photo requested from Telegram, or -1 */
