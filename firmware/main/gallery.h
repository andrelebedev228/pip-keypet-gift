/* The photo store in the "storage" partition: fixed 466x466 RGB565 slots, managed through Telegram. */
#pragma once
#include <stdbool.h>
#include <stdint.h>

void gallery_init(void);                /* load the header (internal stack) */
void gallery_poll(void);                /* called from the sensors task: does the actual flash read */
int gallery_add(const uint16_t *frame); /* 466*466 RGB565; returns the 0-based gallery index or -1 */
int gallery_remove(int index);          /* 0-based ordinal; true if removed */
void gallery_clear(void);
void gallery_want(int index);           /* open this one in the app */
