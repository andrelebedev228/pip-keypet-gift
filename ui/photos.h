/* Memories: 1-bit dithered photos packed at build time from private/photos (see tools/photos.py). */
#pragma once
#include "lvgl.h"
#include <stdint.h>

typedef struct {
    int w, h, stride;
    const uint8_t *bits; /* row-major, MSB first, stride = (w + 7) / 8 */
    const char *caption;
} photo_t;

void photos_open(lv_obj_t *scr);
void photos_close(void);
