/* The dates that matter: days together and days until the next meeting. The host reads them from NVS. */
#pragma once
#include "lvgl.h"

void gift_open(lv_obj_t *scr);
void gift_close(void);

/* host -> UI: -1 when the date is not set */
int gift_days_together(void);
int gift_days_next(void);
const char *gift_label(void);
