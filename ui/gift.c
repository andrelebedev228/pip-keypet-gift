#include "gift.h"
#include "theme.h"
#include <stdio.h>

#define SCR 466

void gift_open(lv_obj_t *scr)
{
    int together = gift_days_together(), next = gift_days_next();
    const char *label = gift_label();

    if (TH_TERMINAL) th_header(scr, "пип-01 // вместе", 38);
    else {
        lv_obj_t *t = th_text(scr, th->body, th->text, "Вместе");
        lv_obj_align(t, LV_ALIGN_TOP_MID, 0, 40);
    }

    if (together < 0 && next < 0) {
        lv_obj_t *a = th_text(scr, th->body, th->dim, "Дата не задана");
        lv_obj_align(a, LV_ALIGN_CENTER, 0, -20);
        lv_obj_t *b = th_text(scr, th->small, th->faint, "настрой в панели");
        lv_obj_align(b, LV_ALIGN_CENTER, 0, 28);
        return;
    }

    if (together >= 0) {
        char n[24];
        snprintf(n, sizeof n, "%d", together);
        lv_obj_t *big = th_text(scr, th->digits, th->text, n);
        lv_obj_align(big, LV_ALIGN_CENTER, 0, -50);
        lv_obj_t *word = th_text(scr, th->body, th->dim, together == 1 ? "день вместе" : "дней вместе");
        lv_obj_align(word, LV_ALIGN_CENTER, 0, 34);
    }

    if (next >= 0) {
        char line[64];
        if (next == 0) snprintf(line, sizeof line, "Встреча сегодня");
        else snprintf(line, sizeof line, "До встречи: %d %s", next, next % 10 == 1 && next % 100 != 11 ? "день" : "дней");
        lv_obj_t *n = th_text(scr, th->small, th->accent, line);
        lv_obj_align(n, LV_ALIGN_TOP_MID, 0, 300);
    } else if (next < -1) {
        lv_obj_t *n = th_text(scr, th->small, th->dim, "Встреча была");
        lv_obj_align(n, LV_ALIGN_TOP_MID, 0, 300);
    }

    if (label && *label) {
        lv_obj_t *l = th_text(scr, th->small, th->faint, label);
        lv_obj_align(l, LV_ALIGN_TOP_MID, 0, 346);
    }
}

void gift_close(void) {}
