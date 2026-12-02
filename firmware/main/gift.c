/* Dates for the gift: days together and days until the next meeting, kept in NVS and set from the panel. */
#include "gift.h"
#include "board.h"
#include "nvs.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#define GIFT_LABEL 48

static int64_t date_get(const char *key)
{
    nvs_handle_t h;
    char s[24] = "";
    size_t n = sizeof s;
    if (nvs_open("keypet", NVS_READONLY, &h) != ESP_OK) return 0;
    if (nvs_get_str(h, key, s, &n) != ESP_OK) s[0] = 0;
    nvs_close(h);
    return s[0] ? strtoll(s, NULL, 10) : 0;
}

static void date_put(const char *key, int64_t v)
{
    char s[24];
    snprintf(s, sizeof s, "%lld", (long long)v);
    nvs_handle_t h;
    if (nvs_open("keypet", NVS_READWRITE, &h) != ESP_OK) return;
    if (nvs_set_str(h, key, s) == ESP_OK) nvs_commit(h);
    nvs_close(h);
}

long long gift_together_ts(void) { return (long long)date_get("gift_t"); }
long long gift_next_ts(void) { return (long long)date_get("gift_n"); }

int gift_days_together(void)
{
    int64_t t = date_get("gift_t"), now = time(NULL);
    return t > 0 && now >= 1735689600 ? (int)((now - t) / 86400) : -1;
}

int gift_days_next(void)
{
    int64_t n = date_get("gift_n"), now = time(NULL);
    if (n <= 0 || now < 1735689600) return -2;
    int64_t diff = n - now;
    return (int)(diff >= 0 ? (diff + 86399) / 86400 : -((-diff) / 86400));
}

const char *gift_label(void)
{
    static char s[GIFT_LABEL];
    nvs_handle_t h;
    size_t n = sizeof s;
    if (nvs_open("keypet", NVS_READONLY, &h) != ESP_OK) return "";
    if (nvs_get_str(h, "gift_l", s, &n) != ESP_OK) s[0] = 0;
    nvs_close(h);
    return s;
}

void gift_command(int n, char **arg)
{
    if (n < 2) {
        printf("gift: together=%lld next=%lld label=\"%s\"\n", (long long)date_get("gift_t"), (long long)date_get("gift_n"),
               gift_label());
        return;
    }
    if (!strcmp(arg[1], "together") && n > 2) date_put("gift_t", strtoll(arg[2], NULL, 10)), printf("gift: дата вместе сохранена\n");
    else if (!strcmp(arg[1], "next") && n > 2) date_put("gift_n", strtoll(arg[2], NULL, 10)), printf("gift: встреча сохранена\n");
    else if (!strcmp(arg[1], "label")) {
        char s[GIFT_LABEL] = "";
        for (int i = 2; i < n; i++) {
            if (strlen(s) + strlen(arg[i]) + 2 < sizeof s) strcat(s, i > 2 ? " " : ""), strcat(s, arg[i]);
        }
        nvs_handle_t h;
        if (nvs_open("keypet", NVS_READWRITE, &h) == ESP_OK) {
            if (nvs_set_str(h, "gift_l", s) == ESP_OK) nvs_commit(h);
            nvs_close(h);
        }
        printf("gift: подпись сохранена\n");
    } else printf("gift: together|next|label\n");
}
