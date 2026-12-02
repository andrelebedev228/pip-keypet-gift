#include "photos.h"
int gallery_count(void) { return 0; }
bool gallery_request(int index, uint16_t *dst) { (void)index, (void)dst; return false; }
bool gallery_take_ready(void) { return false; }
int gallery_take_show(void) { return -1; }
