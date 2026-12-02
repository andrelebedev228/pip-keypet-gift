/* Photos from Telegram live in the raw "storage" partition, after the debug logs. A fixed-slot ring keeps it simple:
   no filesystem, no fragmentation, and a 466x466 RGB565 frame goes in at one address. */
#include "gallery.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_partition.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "photos.h"
#include <stdio.h>
#include <string.h>

static const char *TAG = "gallery";
#define GAL_OFF (128 * 1024) /* the mood history (24 KB) and the battery log (64 KB) live before it */
#define GAL_DATA (GAL_OFF + 4096)
#define GAL_MAX 40
#define GAL_W 466
#define GAL_H 466
#define GAL_BYTES (GAL_W * GAL_H * 2)
#define GAL_STRIDE ((GAL_BYTES + 4095) / 4096 * 4096)

typedef struct {
    char magic[4]; /* "PIPG" */
    uint8_t version, count;
    uint8_t used[GAL_MAX];
} gal_hdr_t;

static const esp_partition_t *part;
static uint8_t bounce[4096]; /* flash can only touch internal RAM while its cache is off */
static gal_hdr_t hdr;
static SemaphoreHandle_t lock;
static bool loaded;
static volatile int want = -1;
static volatile int request = -1; /* slot to read, -1: nothing */
static uint16_t *request_dst;
static volatile bool ready;

static bool ensure(void)
{
    if (!lock) lock = xSemaphoreCreateMutex();
    if (!part) part = esp_partition_find_first(ESP_PARTITION_TYPE_DATA, ESP_PARTITION_SUBTYPE_ANY, "storage");
    if (!part) return false;
    if (loaded) return true;
    esp_err_t e = esp_partition_read(part, GAL_OFF, &hdr, sizeof hdr);
    if (e != ESP_OK || memcmp(hdr.magic, "PIPG", 4) || hdr.version != 1 || hdr.count > GAL_MAX) {
        memset(&hdr, 0, sizeof hdr);
        memcpy(hdr.magic, "PIPG", 4), hdr.version = 1, hdr.count = 0;
    }
    loaded = true;
    return true;
}

static void header_save(void)
{
    esp_partition_erase_range(part, GAL_OFF, 4096);
    esp_partition_write(part, GAL_OFF, &hdr, sizeof hdr);
}

static int nth(int index)
{
    if (index < 0) return -1;
    for (int i = 0; i < GAL_MAX; i++) {
        if (!hdr.used[i]) continue;
        if (index-- == 0) return i;
    }
    return -1;
}

void gallery_init(void) { (void)ensure(); }

/* The LVGL task's stack is in PSRAM; flash reads must run in an internal-stack task (the sensors task). */
bool gallery_request(int index, uint16_t *dst)
{
    if (!loaded || !lock) return false;
    xSemaphoreTake(lock, portMAX_DELAY);
    int slot = nth(index);
    if (slot >= 0) request = slot, request_dst = dst, ready = false;
    xSemaphoreGive(lock);
    return slot >= 0;
}

bool gallery_take_ready(void)
{
    if (!ready) return false;
    ready = false;
    return true;
}

void gallery_poll(void)
{
    int slot = request;
    uint16_t *dst = request_dst;
    if (slot < 0 || !dst) return;
    request = -1;
    if (!ensure() || !lock) return;
    xSemaphoreTake(lock, portMAX_DELAY);
    int off = GAL_DATA + slot * GAL_STRIDE;
    uint8_t *out = (uint8_t *)dst;
    bool ok = true;
    for (int done = 0; done < GAL_BYTES && ok; done += sizeof bounce) {
        int n = GAL_BYTES - done < (int)sizeof bounce ? GAL_BYTES - done : (int)sizeof bounce;
        ok = esp_partition_read(part, off + done, bounce, n) == ESP_OK;
        if (ok) memcpy(out + done, bounce, n);
    }
    xSemaphoreGive(lock);
    if (ok) ready = true;
}

int gallery_add(const uint16_t *frame)
{
    if (!ensure() || !lock) return -1;
    xSemaphoreTake(lock, portMAX_DELAY);
    int slot = -1;
    for (int i = 0; i < GAL_MAX; i++)
        if (!hdr.used[i]) {
            slot = i;
            break;
        }
    if (slot < 0) {
        xSemaphoreGive(lock);
        return -1;
    }
    int off = GAL_DATA + slot * GAL_STRIDE;
    ESP_LOGI(TAG, "writing photo %d (%d KB)", slot, GAL_BYTES / 1024);
    esp_partition_erase_range(part, off, GAL_STRIDE);
    const uint8_t *p = (const uint8_t *)frame;
    for (int done = 0; done < GAL_BYTES; done += sizeof bounce) {
        int n = GAL_BYTES - done < (int)sizeof bounce ? GAL_BYTES - done : (int)sizeof bounce;
        memcpy(bounce, p + done, n);
        esp_partition_write(part, off + done, bounce, n);
    }
    hdr.used[slot] = 1, hdr.count++;
    header_save();
    int ord = 0;
    for (int i = 0; i < slot; i++) ord += hdr.used[i] != 0;
    xSemaphoreGive(lock);
    return ord;
}

int gallery_remove(int index)
{
    if (!ensure() || !lock) return -1;
    xSemaphoreTake(lock, portMAX_DELAY);
    int slot = nth(index);
    if (slot >= 0) {
        hdr.used[slot] = 0, hdr.count--;
        header_save();
    }
    xSemaphoreGive(lock);
    return slot;
}

void gallery_clear(void)
{
    if (!ensure() || !lock) return;
    xSemaphoreTake(lock, portMAX_DELAY);
    memset(hdr.used, 0, sizeof hdr.used);
    hdr.count = 0;
    header_save();
    xSemaphoreGive(lock);
}

int gallery_count(void)
{
    if (!loaded || !lock) return 0;
    xSemaphoreTake(lock, portMAX_DELAY);
    int n = hdr.count;
    xSemaphoreGive(lock);
    return n;
}

void gallery_want(int index) { want = index; }

int gallery_take_show(void)
{
    int v = want;
    want = -1;
    return v;
}
