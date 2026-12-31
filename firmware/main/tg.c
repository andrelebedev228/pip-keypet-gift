/* The postman: messages from the owner's Telegram bot appear on Pip, voice notes are decoded and played, photos go to
   the gallery. For commands (/help, /status, /list, ...) Pip answers in the chat. WiFi is on only while a poll, a
   download or a reply runs; the AI module owns the radio lock. */
#include "board.h"
#include "gallery.h"
#include "cJSON.h"
#include "esp_crt_bundle.h"
#include "esp_heap_caps.h"
#include "esp_http_client.h"
#include "esp_jpeg_dec.h"
#include "esp_attr.h"
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "freertos/idf_additions.h"
#include "nvs.h"
#include "opus.h"
#include "phone.h"
#include "pip.h"
#include "photos.h"
#include "shell.h"
#include "voice.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

static const char *TAG = "tg";
#define TG_TOKEN 96
#define TG_CHAT 32
#define TG_API 128
#define TG_API_DEFAULT "https://api.telegram.org"
#define TG_MAX_FILE (2 * 1024 * 1024)
#define TG_MAX_SECONDS 60

typedef struct { char token[TG_TOKEN], chat[TG_CHAT], api[TG_API]; bool enabled; } tg_cfg_t;
static volatile bool force_poll;

/* The public Yandex Cloud Function relay takes the operation in the query string (direct function URLs have no path). */
static bool tg_relay(const char *api) { return strstr(api, "functions.yandexcloud.net") != NULL; }

static void cfg_load(tg_cfg_t *c)
{
    memset(c, 0, sizeof *c);
    snprintf(c->api, sizeof c->api, "%s", TG_API_DEFAULT);
    nvs_handle_t h;
    if (nvs_open("keypet", NVS_READONLY, &h) != ESP_OK) return;
    size_t n = sizeof c->token;
    if (nvs_get_str(h, "tg_token", c->token, &n) != ESP_OK) c->token[0] = 0;
    n = sizeof c->chat;
    if (nvs_get_str(h, "tg_chat", c->chat, &n) != ESP_OK) c->chat[0] = 0;
    n = sizeof c->api;
    if (nvs_get_str(h, "tg_api", c->api, &n) != ESP_OK || !c->api[0]) snprintf(c->api, sizeof c->api, "%s", TG_API_DEFAULT);
    char en[4] = "1";
    n = sizeof en;
    if (nvs_get_str(h, "tg_en", en, &n) != ESP_OK) snprintf(en, sizeof en, "1");
    c->enabled = strcmp(en, "0") != 0;
    nvs_close(h);
}

static void cfg_put(const char *key, const char *val)
{
    nvs_handle_t h;
    if (nvs_open("keypet", NVS_READWRITE, &h) != ESP_OK) return;
    if (nvs_set_str(h, key, val) == ESP_OK) nvs_commit(h);
    nvs_close(h);
}

static uint32_t offset_get(void)
{
    nvs_handle_t h;
    uint32_t v = 0;
    if (nvs_open("keypet", NVS_READONLY, &h) == ESP_OK) {
        nvs_get_u32(h, "tg_off", &v);
        nvs_close(h);
    }
    return v;
}

static void offset_put(uint32_t v)
{
    nvs_handle_t h;
    if (nvs_open("keypet", NVS_READWRITE, &h) != ESP_OK) return;
    if (nvs_set_u32(h, "tg_off", v) == ESP_OK) nvs_commit(h);
    nvs_close(h);
}

static const char *jstr(const cJSON *o, const char *k)
{
    if (!o) return NULL;
    const cJSON *v = cJSON_GetObjectItemCaseSensitive(o, k);
    return cJSON_IsString(v) ? v->valuestring : NULL;
}

/* A GET into PSRAM: the response is either a small JSON or a voice file. Content-Length is trusted but capped. */
static bool http_get(const char *url, int hint, uint8_t **out, int *len, char *err, size_t errn)
{
    *out = NULL, *len = 0;
    esp_http_client_config_t hc = {.url = url, .method = HTTP_METHOD_GET, .timeout_ms = 20000,
                                   .crt_bundle_attach = esp_crt_bundle_attach, .buffer_size = 2048, .buffer_size_tx = 2048};
    esp_http_client_handle_t h = esp_http_client_init(&hc);
    if (!h) {
        snprintf(err, errn, "HTTPS не открылся");
        return false;
    }
    /* Yandex API Gateway does not answer a bare GET from the ESP client without these */
    esp_http_client_set_header(h, "User-Agent", "Pip-KeyPet/1.0");
    esp_http_client_set_header(h, "Accept-Encoding", "identity");
    esp_http_client_set_header(h, "Connection", "close");
    if (esp_http_client_open(h, 0) != ESP_OK) {
        esp_http_client_cleanup(h);
        snprintf(err, errn, "нет связи");
        return false;
    }
    esp_http_client_fetch_headers(h);
    int status = esp_http_client_get_status_code(h);
    if (status < 200 || status >= 300) {
        esp_http_client_close(h);
        esp_http_client_cleanup(h);
        snprintf(err, errn, "Telegram %d", status);
        return false;
    }
    int cl = esp_http_client_get_content_length(h);
    int cap = cl > 0 ? cl + 1 : hint;
    if (cap < 256) cap = 256;
    if (cap > TG_MAX_FILE) {
        esp_http_client_close(h);
        esp_http_client_cleanup(h);
        snprintf(err, errn, "файл слишком большой");
        return false;
    }
    uint8_t *buf = malloc((size_t)cap);
    if (!buf) {
        esp_http_client_close(h);
        esp_http_client_cleanup(h);
        snprintf(err, errn, "нет памяти");
        return false;
    }
    int n = 0;
    while (n < cap - 1) {
        int r = esp_http_client_read(h, (char *)buf + n, cap - 1 - n);
        if (r <= 0) break;
        n += r;
    }
    esp_http_client_close(h);
    esp_http_client_cleanup(h);
    if (!n) {
        free(buf);
        snprintf(err, errn, "пустой ответ");
        return false;
    }
    buf[n] = 0;
    *out = buf, *len = n;
    return true;
}

static void tg_url_encode(const char *s, char *out, size_t n)
{
    size_t k = 0;
    for (; *s && k + 4 < n; s++) {
        unsigned char c = (unsigned char)*s;
        if ((c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '-' || c == '_' || c == '.' || c == '~')
            out[k++] = (char)c;
        else k += (size_t)snprintf(out + k, n - k, "%%%02X", c);
    }
    out[k] = 0;
}

/* long strings for an outgoing message live in PSRAM: the tg task stack is small */
static char tg_enc[1800] EXT_RAM_BSS_ATTR;
static char tg_url[2400] EXT_RAM_BSS_ATTR;

/* Answer a command in the chat: connects WiFi for the message and lets it go right after. */
static bool tg_send(const tg_cfg_t *c, const char *text)
{
    if (!c->chat[0] || !c->enabled) return false;
    char err[96] = "";
    tg_url_encode(text, tg_enc, sizeof tg_enc);
    if (tg_relay(c->api)) snprintf(tg_url, sizeof tg_url, "%s?op=sendMessage&token=%s&chat_id=%s&text=%s", c->api, c->token, c->chat, tg_enc);
    else snprintf(tg_url, sizeof tg_url, "%s/bot%s/sendMessage?chat_id=%s&text=%s", c->api, c->token, c->chat, tg_enc);
    ai_net_lock();
    if (!ai_net_on(err, sizeof err)) {
        ai_net_unlock();
        ESP_LOGW(TAG, "reply: %s", err);
        return false;
    }
    ai_clock_ensure();
    uint8_t *resp = NULL;
    int len = 0;
    bool ok = http_get(tg_url, 4096, &resp, &len, err, sizeof err);
    free(resp);
    ai_net_off();
    ai_net_unlock();
    if (!ok) ESP_LOGW(TAG, "reply: %s", err);
    return ok;
}

static void note(const char *title, const char *text, bool hug)
{
    static uint32_t uid = 0x54470000;
    time_t now = time(NULL);
    struct tm tm;
    gmtime_r(&now, &tm);
    int hh = (tm.tm_hour + tz_min / 60 + 24) % 24;
    ui_lock();
    phone_note(uid++, "Telegram", title, text, hh, tm.tm_min, false);
    if (hug) pip_react(PIP_LOVE, 8.0f, "hug");
    ui_unlock();
}

/* ---- OGG Opus: the pages carry OpusHead/OpusTags and then 20 ms packets; the decoder runs at 16 kHz mono ---- */
static int16_t *ogg_decode(const uint8_t *d, int n, int seconds, int *out_n)
{
    int max_s = seconds > 0 ? seconds + 2 : TG_MAX_SECONDS;
    if (max_s > TG_MAX_SECONDS) max_s = TG_MAX_SECONDS;
    int16_t *pcm = malloc((size_t)max_s * 16000 * sizeof(int16_t));
    uint8_t *pkt = malloc(8192);
    int16_t *frame = malloc(960 * 4 * sizeof(int16_t));
    int err = 0;
    OpusDecoder *dec = opus_decoder_create(16000, 1, &err);
    if (!pcm || !pkt || !frame || err != OPUS_OK || !dec) {
        free(pcm), free(pkt), free(frame);
        if (dec) opus_decoder_destroy(dec);
        return NULL;
    }
    int total = 0, pkt_len = 0, off = 0, preskip = 0, ch = 1;
    bool head = false;
    while (off + 27 <= n) {
        if (memcmp(d + off, "OggS", 4)) break;
        int nseg = d[off + 26], body = off + 27 + nseg;
        if (body > n) break;
        for (int s = 0; s < nseg; s++) {
            int l = d[off + 27 + s];
            if (body + l > n || pkt_len + l > 8192) break;
            memcpy(pkt + pkt_len, d + body, l), pkt_len += l, body += l;
            if (l == 255) continue;
            if (pkt_len >= 8 && !memcmp(pkt, "OpusHead", 8)) {
                ch = pkt[9], preskip = pkt[10] | pkt[11] << 8, head = true;
            } else if (pkt_len >= 8 && !memcmp(pkt, "OpusTags", 8)) {
                /* tags */
            } else if (head && ch == 1 && pkt_len > 0) {
                int r = opus_decode(dec, pkt, pkt_len, frame, 960 * 4, 0);
                if (r > 0) {
                    int skip = preskip < r ? preskip : r;
                    preskip -= skip;
                    int add = r - skip;
                    if (total + add > max_s * 16000) add = max_s * 16000 - total;
                    if (add > 0) memcpy(pcm + total, frame + skip, (size_t)add * sizeof(int16_t)), total += add;
                }
            }
            pkt_len = 0;
        }
        off = body;
    }
    free(pkt), free(frame);
    opus_decoder_destroy(dec);
    if (!total) {
        free(pcm);
        return NULL;
    }
    *out_n = total;
    return pcm;
}

static bool get_file_path(const tg_cfg_t *c, const char *file_id, char *path, size_t n, char *err, size_t errn)
{
    char url[520];
    if (tg_relay(c->api)) snprintf(url, sizeof url, "%s?op=getFile&token=%s&file_id=%s", c->api, c->token, file_id);
    else snprintf(url, sizeof url, "%s/bot%s/getFile?file_id=%s", c->api, c->token, file_id);
    uint8_t *json = NULL;
    int len = 0;
    bool ok = http_get(url, 4096, &json, &len, err, errn);
    if (!ok) return false;
    cJSON *r = cJSON_Parse((const char *)json);
    const char *p = r ? jstr(cJSON_GetObjectItemCaseSensitive(r, "result"), "file_path") : NULL;
    if (!p || !*p) {
        cJSON_Delete(r);
        free(json);
        snprintf(err, errn, "нет файла в ответе");
        return false;
    }
    snprintf(path, n, "%s", p);
    cJSON_Delete(r);
    free(json);
    return true;
}

static void play_voice(const tg_cfg_t *c, const char *file_id, int duration)
{
    char path[180], err[96] = "";
    ai_net_lock();
    if (!ai_net_on(err, sizeof err)) {
        ai_net_unlock();
        note("Голосовое", "Нет WiFi, голосовое не скачалось", false);
        return;
    }
    ai_clock_ensure();
    bool got = get_file_path(c, file_id, path, sizeof path, err, sizeof err);
    uint8_t *file = NULL;
    int len = 0;
    if (got) {
        char url[520];
        if (tg_relay(c->api)) snprintf(url, sizeof url, "%s?op=file&token=%s&path=%s", c->api, c->token, path);
        else snprintf(url, sizeof url, "%s/file/bot%s/%s", c->api, c->token, path);
        got = http_get(url, 600 * 1024, &file, &len, err, sizeof err);
    }
    ai_net_off();
    ai_net_unlock();
    if (!got) {
        ESP_LOGW(TAG, "voice: %s", err);
        note("Голосовое", "Не смог получить голосовое", false);
        return;
    }
    int samples = 0;
    int16_t *pcm = ogg_decode(file, len, duration, &samples);
    free(file);
    if (!pcm) {
        note("Голосовое", "Не смог прочитать голосовое", false);
        return;
    }
    for (int i = 0; i < 120 && voice_busy(); i++) vTaskDelay(pdMS_TO_TICKS(500)); /* let a previous note finish */
    voice_play_pcm(pcm, samples); /* takes ownership */
    ESP_LOGI(TAG, "voice: %d samples (%.1f s)", samples, samples / 16000.0f);
}

/* Telegram photos are JPEG: decode to RGB565, center-crop to a square and store 466x466 in flash. */
static const cJSON *best_photo(const cJSON *arr)
{
    /* The decoded frame must fit in PSRAM next to the rest of the UI: keep it under ~600k pixels (<= 1.2 MB
       RGB565). A 466-px round screen does not need more; Telegram offers 800/320/90 versions as well as 1280. */
    const cJSON *p, *fit = NULL, *small = NULL;
    int fw = 0, sw = 999999999;
    cJSON_ArrayForEach(p, arr) {
        const cJSON *w = cJSON_GetObjectItemCaseSensitive(p, "width");
        const cJSON *h = cJSON_GetObjectItemCaseSensitive(p, "height");
        if (!cJSON_IsNumber(w) || !cJSON_IsNumber(h)) continue;
        int ww = (int)w->valuedouble, hh = (int)h->valuedouble;
        long area = (long)ww * hh;
        if (area < sw) small = p, sw = (int)area;
        if (area <= 600000 && ww > fw) fit = p, fw = ww;
    }
    return fit ? fit : small;
}

static bool jpeg_to_frame(const uint8_t *jpg, int len, uint16_t *dst)
{
    jpeg_dec_config_t cfg = DEFAULT_JPEG_DEC_CONFIG();
    cfg.output_type = JPEG_PIXEL_FORMAT_RGB565_LE;
    jpeg_dec_handle_t dec = NULL;
    if (jpeg_dec_open(&cfg, &dec) != JPEG_ERR_OK) { ESP_LOGW(TAG, "jpeg: decoder open failed"); return false; }
    jpeg_dec_io_t io = {.inbuf = (uint8_t *)jpg, .inbuf_len = len};
    jpeg_dec_header_info_t info;
    if (jpeg_dec_parse_header(dec, &io, &info) != JPEG_ERR_OK) {
        ESP_LOGW(TAG, "jpeg: header failed (%d bytes)", len);
        jpeg_dec_close(dec);
        return false;
    }
    int w = info.width, h = info.height;
    if (w < 8 || h < 8 || w > 1600 || h > 1600) {
        ESP_LOGW(TAG, "jpeg: size %dx%d not supported", w, h);
        jpeg_dec_close(dec);
        return false;
    }
    size_t bytes = (size_t)w * h * 2;
    uint8_t *out = heap_caps_aligned_alloc(16, bytes, MALLOC_CAP_SPIRAM);
    if (!out) {
        ESP_LOGW(TAG, "jpeg: no memory for %dx%d (%u bytes)", w, h, (unsigned)bytes);
        jpeg_dec_close(dec);
        return false;
    }
    io.outbuf = out, io.out_size = (int)bytes;
    jpeg_error_t r = jpeg_dec_process(dec, &io);
    jpeg_dec_close(dec);
    if (r != JPEG_ERR_OK) {
        ESP_LOGW(TAG, "jpeg: decode failed %d (%dx%d)", (int)r, w, h);
        free(out);
        return false;
    }
    const uint16_t *src = (const uint16_t *)out;
    int side = w < h ? w : h, ox = (w - side) / 2, oy = (h - side) / 2;
    for (int y = 0; y < 466; y++) {
        int sy = oy + y * side / 466;
        for (int x = 0; x < 466; x++) {
            int sx = ox + x * side / 466;
            dst[y * 466 + x] = src[sy * w + sx];
        }
    }
    free(out);
    return true;
}

static int download_photo(const tg_cfg_t *c, const char *file_id)
{
    char path[180], err[96] = "";
    ai_net_lock();
    if (!ai_net_on(err, sizeof err)) {
        ai_net_unlock();
        note("Фото", "Нет WiFi, фото не скачалось", false);
        return -1;
    }
    ai_clock_ensure();
    bool got = get_file_path(c, file_id, path, sizeof path, err, sizeof err);
    uint8_t *file = NULL;
    int len = 0;
    if (got) {
        char url[520];
        if (tg_relay(c->api)) snprintf(url, sizeof url, "%s?op=file&token=%s&path=%s", c->api, c->token, path);
        else snprintf(url, sizeof url, "%s/file/bot%s/%s", c->api, c->token, path);
        got = http_get(url, 2 * 1024 * 1024, &file, &len, err, sizeof err);
    }
    ai_net_off();
    ai_net_unlock();
    if (!got) {
        ESP_LOGW(TAG, "photo: %s", err);
        note("Фото", "Не смог скачать фото", false);
        return -1;
    }
    uint16_t *frame = malloc(466 * 466 * sizeof(uint16_t));
    bool ok = frame && jpeg_to_frame(file, len, frame);
    free(file);
    if (!ok) {
        free(frame);
        note("Фото", "Не смог прочитать фото", false);
        return -1;
    }
    int added = gallery_add(frame);
    free(frame);
    if (added < 0) {
        note("Галерея", "Заполнена, удали что-нибудь", false);
        return -1;
    }
    int n = gallery_count();
    note("Фото", "Добавлено в галерею", false);
    ui_lock();
    gallery_want(added);
    shell_open("photos");
    ui_unlock();
    ESP_LOGI(TAG, "photo added: %d, %d in all", added + 1, n);
    return added;
}

/* Commands from Telegram manage the gallery. The device never answers there; it shows the result on screen. */
static bool gallery_command(const tg_cfg_t *c, const char *t)
{
    if (t[0] == '/' || !strncmp(t, "список", 6) || !strncmp(t, "удали", 5) || !strncmp(t, "очист", 5) ||
        !strncmp(t, "покажи", 6) || !strncmp(t, "помощь", 6)) {
        int n = gallery_count();
        const char *reply = NULL;
        char s[96];
        if (!strcmp(t, "/list") || !strncmp(t, "список", 6)) {
            snprintf(s, sizeof s, "В галерее %d фото", n);
            note("Галерея", s, false);
            reply = s;
        } else if (!strcmp(t, "/clear") || !strncmp(t, "очист", 5)) {
            gallery_clear();
            note("Галерея", "Очищена", false);
            reply = "Галерея очищена";
        } else if (!strncmp(t, "удали", 5) || !strncmp(t, "/del", 4)) {
            const char *p = strchr(t, ' ');
            int k = p ? atoi(p + 1) : 0;
            if (k >= 1 && k <= n) {
                gallery_remove(k - 1);
                snprintf(s, sizeof s, "Удалено фото %d", k);
                note("Галерея", s, false);
                reply = s;
            } else {
                note("Галерея", "Нет такого фото", false);
                reply = "Нет такого фото";
            }
        } else if (!strncmp(t, "покажи", 6) || !strncmp(t, "/show", 5)) {
            const char *p = strchr(t, ' ');
            int k = p ? atoi(p + 1) : 0;
            if (k >= 1 && k <= n) {
                ui_lock();
                gallery_want(k - 1);
                shell_open("photos");
                ui_unlock();
                snprintf(s, sizeof s, "Открываю фото %d", k);
                reply = s;
            } else {
                note("Галерея", "Нет такого фото", false);
                reply = "Нет такого фото";
            }
        } else {
            note("Галерея", "/list /del N /clear /show N", false);
            reply = "/list — сколько фото\n/show N — открыть фото N\n/del N — удалить фото N\n/clear — удалить все\n/status — как Пип\n/help — эта справка";
        }
        if (reply) tg_send(c, reply);
        return true;
    }
    return false;
}

static bool status_command(const tg_cfg_t *c, const char *t)
{
    if (strcmp(t, "/status") && strcmp(t, "статус") && strcmp(t, "/help") && strcmp(t, "помощь") && strcmp(t, "/start")) return false;
    char s[420];
    if (!strcmp(t, "/help") || !strcmp(t, "помощь") || !strcmp(t, "/start")) {
        snprintf(s, sizeof s, "Пип на связи. Команды:\n/list — сколько фото\n/show N — открыть фото N\n/del N — удалить фото N\n/clear — очистить галерею\n/status — заряд и настроение\nМожно прислать текст, голосовое или фото.");
    } else {
        pip_info_t in;
        ui_lock();
        pip_get_info(&in);
        ui_unlock();
        snprintf(s, sizeof s, "Заряд: %s · настроение: %s %s", shell_battery_text(), in.mood, in.asleep ? "· спит" : "");
    }
    note("Пип", s, false);
    tg_send(c, s);
    return true;
}

static bool is_hug(const char *s)
{
    return strstr(s, "обним") || strstr(s, "Обним") || strstr(s, "❤") || strstr(s, "hug") || strstr(s, "Hug");
}

static void tg_poll(void)
{
    tg_cfg_t c;
    cfg_load(&c);
    if (!c.token[0] || !c.enabled) return;
    char err[96] = "";
    ai_net_lock();
    if (!ai_net_on(err, sizeof err)) {
        ai_net_unlock();
        ESP_LOGW(TAG, "poll: %s", err);
        return;
    }
    ai_clock_ensure();
    char url[520];
    uint32_t off = offset_get(), old_off = off;
    if (tg_relay(c.api)) snprintf(url, sizeof url, "%s?op=getUpdates&token=%s&offset=%lu&limit=5&timeout=0", c.api, c.token, (unsigned long)off);
    else snprintf(url, sizeof url, "%s/bot%s/getUpdates?offset=%lu&limit=5&timeout=0", c.api, c.token, (unsigned long)off);
    uint8_t *json = NULL;
    int len = 0;
    bool ok = false;
    for (int attempt = 0; attempt < 2 && !ok; attempt++) { /* a fresh TLS connection is worth a second try */
        if (attempt) vTaskDelay(pdMS_TO_TICKS(400));
        ok = http_get(url, 32768, &json, &len, err, sizeof err);
    }
    ai_net_off();
    ai_net_unlock();
    if (!ok) {
        ESP_LOGW(TAG, "poll: %s", err);
        return;
    }
    cJSON *r = cJSON_Parse((const char *)json);
    free(json);
    const cJSON *res = r ? cJSON_GetObjectItemCaseSensitive(r, "result") : NULL;
    if (!cJSON_IsArray(res)) {
        cJSON_Delete(r);
        return;
    }
    int processed = 0;
    const cJSON *u;
    cJSON_ArrayForEach(u, res) {
        const cJSON *id = cJSON_GetObjectItemCaseSensitive(u, "update_id");
        if (cJSON_IsNumber(id) && (uint32_t)id->valuedouble >= off) off = (uint32_t)id->valuedouble + 1;
        const cJSON *msg = cJSON_GetObjectItemCaseSensitive(u, "message");
        const cJSON *chat = msg ? cJSON_GetObjectItemCaseSensitive(msg, "chat") : NULL;
        const cJSON *cid = chat ? cJSON_GetObjectItemCaseSensitive(chat, "id") : NULL;
        if (!cJSON_IsNumber(cid)) continue;
        if (!c.chat[0]) { /* the first chat becomes the owner; the panel can change it */
            snprintf(c.chat, sizeof c.chat, "%lld", (long long)cid->valuedouble);
            cfg_put("tg_chat", c.chat);
            ESP_LOGI(TAG, "chat learned: %s", c.chat);
        }
        if (strtoll(c.chat, NULL, 10) != (long long)cid->valuedouble) continue;
        const char *text = msg ? jstr(msg, "text") : NULL;
        const cJSON *voice = msg ? cJSON_GetObjectItemCaseSensitive(msg, "voice") : NULL;
        const cJSON *photos = msg ? cJSON_GetObjectItemCaseSensitive(msg, "photo") : NULL;
        if (photos && cJSON_IsArray(photos)) {
            const cJSON *best = best_photo(photos);
            const char *fid = best ? jstr(best, "file_id") : NULL;
            if (fid) {
                note("Фото", "Загружаю...", false);
                download_photo(&c, fid);
                processed++;
            }
        } else if (voice) {
            const char *fid = jstr(voice, "file_id");
            const cJSON *dur = cJSON_GetObjectItemCaseSensitive(voice, "duration");
            if (fid) {
                note("Голосовое", "Голосовое сообщение", true);
                play_voice(&c, fid, cJSON_IsNumber(dur) ? (int)dur->valuedouble : 0);
                processed++;
            }
        } else if (text && *text) {
            char t[400];
            snprintf(t, sizeof t, "%s", text);
            if (!status_command(&c, t) && !gallery_command(&c, t)) note("Сообщение", t, is_hug(t));
            processed++;
        }
    }
    cJSON_Delete(r);
    if (off != old_off) offset_put(off); /* NVS only when there was something new: no flash write every poll */
    if (processed) ESP_LOGI(TAG, "delivered %d", processed);
}

/* ---- a morning line with the weather: one request a day, Open-Meteo, no key ---- */
static void wx_str(const char *key, char *dst, size_t n)
{
    nvs_handle_t h;
    size_t len = n;
    if (nvs_open("keypet", NVS_READONLY, &h) != ESP_OK) {
        dst[0] = 0;
        return;
    }
    if (nvs_get_str(h, key, dst, &len) != ESP_OK) dst[0] = 0;
    nvs_close(h);
}

static void wx_put(const char *key, const char *val)
{
    nvs_handle_t h;
    if (nvs_open("keypet", NVS_READWRITE, &h) != ESP_OK) return;
    if (nvs_set_str(h, key, val) == ESP_OK) nvs_commit(h);
    nvs_close(h);
}

static uint32_t wx_day_get(void)
{
    nvs_handle_t h;
    uint32_t v = 0;
    if (nvs_open("keypet", NVS_READONLY, &h) == ESP_OK) {
        nvs_get_u32(h, "wx_day", &v);
        nvs_close(h);
    }
    return v;
}

static void weather_check(bool force)
{
    char lat[20], lon[20], city[40];
    wx_str("wx_lat", lat, sizeof lat);
    wx_str("wx_lon", lon, sizeof lon);
    wx_str("wx_city", city, sizeof city);
    if (!lat[0] || !lon[0]) return;
    time_t now = time(NULL);
    if (now < 1735689600) return;
    time_t local = now + (time_t)tz_min * 60;
    struct tm tm;
    gmtime_r(&local, &tm);
    int day = (int)(local / 86400);
    if (!force && (tm.tm_hour < 6 || tm.tm_hour > 11 || wx_day_get() == (uint32_t)day)) return;

    char err[96] = "", url[256];
    snprintf(url, sizeof url, "https://api.open-meteo.com/v1/forecast?latitude=%s&longitude=%s&current=temperature_2m,weather_code",
             lat, lon);
    ai_net_lock();
    if (!ai_net_on(err, sizeof err)) {
        ai_net_unlock();
        ESP_LOGW(TAG, "weather: %s", err);
        return;
    }
    ai_clock_ensure();
    uint8_t *json = NULL;
    int len = 0;
    bool ok = http_get(url, 4096, &json, &len, err, sizeof err);
    ai_net_off();
    ai_net_unlock();
    if (!ok) {
        ESP_LOGW(TAG, "weather: %s", err);
        return;
    }
    cJSON *r = cJSON_Parse((const char *)json);
    free(json);
    const cJSON *cur = r ? cJSON_GetObjectItemCaseSensitive(r, "current") : NULL;
    const cJSON *t = cur ? cJSON_GetObjectItemCaseSensitive(cur, "temperature_2m") : NULL;
    const cJSON *wc = cur ? cJSON_GetObjectItemCaseSensitive(cur, "weather_code") : NULL;
    if (!cJSON_IsNumber(t) || !cJSON_IsNumber(wc)) {
        cJSON_Delete(r);
        return;
    }
    int temp = (int)(t->valuedouble < 0 ? t->valuedouble - 0.5 : t->valuedouble + 0.5);
    int code = (int)wc->valuedouble;
    const char *word = "переменно";
    if (code == 0) word = "ясно";
    else if (code <= 3) word = "облачно";
    else if (code == 45 || code == 48) word = "туман";
    else if ((code >= 51 && code <= 67) || (code >= 80 && code <= 82)) word = "дождь";
    else if ((code >= 71 && code <= 77) || code == 85 || code == 86) word = "снег";
    else if (code >= 95) word = "гроза";
    const char *advice = temp <= 0 ? "оденься теплее" : (code >= 51 && code <= 82) ? "возьми зонт"
                       : ((code >= 71 && code <= 86) ? "там снег" : temp >= 25 ? "пей больше воды" : "хорошего дня");
    char text[240];
    snprintf(text, sizeof text, "Доброе утро! %s%s%d°, %s. %s.", city[0] ? city : "На улице", city[0] ? ": " : " ", temp,
             word, advice);
    cJSON_Delete(r);
    note("Утро", text, false);
    nvs_handle_t h;
    if (nvs_open("keypet", NVS_READWRITE, &h) == ESP_OK) {
        if (nvs_set_u32(h, "wx_day", (uint32_t)day) == ESP_OK) nvs_commit(h);
        nvs_close(h);
    }
    ESP_LOGI(TAG, "weather: %s", text);
}

static void tg_task(void *arg)
{
    (void)arg;
    vTaskDelay(pdMS_TO_TICKS(8000)); /* let the display and BLE settle */
    for (;;) {
        tg_cfg_t c;
        cfg_load(&c);
        weather_check(false);
        if (!c.token[0]) { /* no bot, but the weather may still be configured */
            for (int i = 0; i < 300 && !force_poll; i++) vTaskDelay(pdMS_TO_TICKS(1000));
            force_poll = false;
            continue;
        }
        tg_poll();
        weather_check(false); /* after the poll the clock is set: the morning line can be built now */
        bool chg = false;
        shell_battery_level(&chg);
        int wait = chg ? 120 : 600; /* on the cable every 2 min, on the battery every 10 min */
        for (int i = 0; i < wait && !force_poll; i++) vTaskDelay(pdMS_TO_TICKS(1000));
        force_poll = false;
    }
}

void tg_start(void)
{
    xTaskCreate(tg_task, "tg", 12288, NULL, 3, NULL); /* NVS/gallery flash from an internal stack; TLS needs room */
}

void tg_command(int n, char **arg)
{
    if (n < 2) {
        tg_cfg_t c;
        cfg_load(&c);
        printf("tg: token=%s, chat=\"%s\", api=%s, on=%d, offset=%lu\n", c.token[0] ? "есть" : "нет", c.chat, c.api,
               c.enabled ? 1 : 0, (unsigned long)offset_get());
        return;
    }
    if (!strcmp(arg[1], "token") && n > 2) cfg_put("tg_token", arg[2]), printf("tg: токен сохранён\n");
    else if (!strcmp(arg[1], "chat") && n > 2) cfg_put("tg_chat", arg[2]), printf("tg: чат сохранён\n");
    else if (!strcmp(arg[1], "poll")) force_poll = true, printf("tg: проверяю\n");
    else if (!strcmp(arg[1], "reset")) offset_put(0), printf("tg: offset сброшен\n");
    else if (!strcmp(arg[1], "base") && n > 2) cfg_put("tg_api", arg[2]), printf("tg: адрес API сохранён\n");
    else if (!strcmp(arg[1], "on")) cfg_put("tg_en", "1"), printf("tg: почта включена\n");
    else if (!strcmp(arg[1], "off")) cfg_put("tg_en", "0"), printf("tg: почта выключена\n");
    else printf("tg: token|chat|poll|reset\n");
}

void wx_command(int n, char **arg)
{
    if (n < 2) {
        char lat[20], lon[20], city[40];
        wx_str("wx_lat", lat, sizeof lat);
        wx_str("wx_lon", lon, sizeof lon);
        wx_str("wx_city", city, sizeof city);
        printf("wx: lat=\"%s\" lon=\"%s\" city=\"%s\"\n", lat, lon, city);
        return;
    }
    if (!strcmp(arg[1], "lat") && n > 2) wx_put("wx_lat", arg[2]), printf("wx: широта сохранена\n");
    else if (!strcmp(arg[1], "lon") && n > 2) wx_put("wx_lon", arg[2]), printf("wx: долгота сохранена\n");
    else if (!strcmp(arg[1], "city")) {
        char s[40] = "";
        for (int i = 2; i < n; i++)
            if (strlen(s) + strlen(arg[i]) + 2 < sizeof s) strcat(s, i > 2 ? " " : ""), strcat(s, arg[i]);
        wx_put("wx_city", s), printf("wx: город сохранён\n");
    } else if (!strcmp(arg[1], "now")) weather_check(true), printf("wx: проверяю\n");
    else printf("wx: lat|lon|city|now\n");
}
