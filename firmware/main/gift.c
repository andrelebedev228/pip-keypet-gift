/* The date for the gift: days together, kept in NVS and set from the panel. */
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

static int64_t cached_t;
static char cached_label[GIFT_LABEL];
static bool loaded;

void gift_load(void)
{
    cached_t = date_get("gift_t");
    nvs_handle_t h;
    size_t n = sizeof cached_label;
    cached_label[0] = 0;
    if (nvs_open("keypet", NVS_READONLY, &h) == ESP_OK) {
        if (nvs_get_str(h, "gift_l", cached_label, &n) != ESP_OK) cached_label[0] = 0;
        nvs_close(h);
    }
    loaded = true;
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

long long gift_together_ts(void) { return (long long)(loaded ? cached_t : 0); }
int gift_days_together(void)
{
    int64_t now = time(NULL);
    return loaded && cached_t > 0 && now >= 1735689600 ? (int)((now - cached_t) / 86400) : -1;
}

const char *gift_label(void) { return loaded ? cached_label : ""; }

void gift_command(int n, char **arg)
{
    if (n < 2) {
        printf("gift: together=%lld label=\"%s\"\n", (long long)date_get("gift_t"), gift_label());
        return;
    }
    if (!strcmp(arg[1], "together") && n > 2) date_put("gift_t", strtoll(arg[2], NULL, 10)), gift_load(), printf("gift: дата вместе сохранена\n");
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
        gift_load();
        printf("gift: подпись сохранена\n");
    } else printf("gift: together|label\n");
}
