/* Пип AI over WiFi on demand: no app on the phone, no server of our own.
   A request wakes the WiFi, asks an OpenAI-compatible endpoint (Groq by default), shows a short answer with a mood,
   and lets the radio sleep again. The URL, model and key live in NVS (the panel sets them), so changing provider is
   a setting, not a reflash. */
#include "ai.h"
#include "board.h"
#include "cJSON.h"
#include "esp_crt_bundle.h"
#include "esp_event.h"
#include "esp_heap_caps.h"
#include "esp_http_client.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "esp_netif.h"
#include "esp_sntp.h"
#include "esp_wifi.h"
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "freertos/idf_additions.h"
#include "nvs.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

static const char *TAG = "ai";

#define AI_SSID 33
#define AI_PASS 65
#define AI_KEY 160
#define AI_URL 192
#define AI_MODEL 65
#define AI_NAME 33
#define AI_FACTS 257
#define AI_STT 192
#define AI_PROMPT 240
#define AI_REC_SECONDS 8

typedef struct {
    char ssid[AI_SSID], pass[AI_PASS], key[AI_KEY], url[AI_URL], model[AI_MODEL], name[AI_NAME], facts[AI_FACTS], stt[AI_STT], stt_key[AI_KEY];
} ai_cfg_t;

static QueueHandle_t jobs;
static SemaphoreHandle_t wifi_sem, rec_sem, net_mutex;
static volatile bool net_active;
static int16_t *rec_buf; /* PSRAM: 8 s of 16 kHz mono */
static volatile int rec_len; /* samples */
static volatile bool recording, rec_stop, voice_waiting;
static int64_t voice_t0;
static bool wifi_ready;
static esp_netif_t *wifi_netif;
static volatile int wifi_result; /* 0: waiting, 1: got an IP, -1: failed */
static void clock_ensure(void);
static void wifi_off(void);

static void cfg_str(nvs_handle_t h, const char *key, char *dst, size_t n)
{
    size_t len = n;
    if (nvs_get_str(h, key, NULL, &len) == ESP_OK && len > 1 && len <= n)
        nvs_get_str(h, key, dst, &len);
}

static void cfg_load(ai_cfg_t *c)
{
    memset(c, 0, sizeof *c);
    snprintf(c->url, sizeof c->url, "%s", "https://api.groq.com/openai/v1/chat/completions");
    snprintf(c->model, sizeof c->model, "%s", "openai/gpt-oss-20b");
    snprintf(c->stt, sizeof c->stt, "%s", "https://api.groq.com/openai/v1/audio/transcriptions");
    nvs_handle_t h;
    if (nvs_open("keypet", NVS_READONLY, &h) != ESP_OK) return;
    cfg_str(h, "ai_ssid", c->ssid, sizeof c->ssid);
    cfg_str(h, "ai_pass", c->pass, sizeof c->pass);
    cfg_str(h, "ai_key", c->key, sizeof c->key);
    cfg_str(h, "ai_url", c->url, sizeof c->url);
    cfg_str(h, "ai_model", c->model, sizeof c->model);
    cfg_str(h, "ai_name", c->name, sizeof c->name);
    cfg_str(h, "ai_facts", c->facts, sizeof c->facts);
    if (strncmp(c->url,"https://api.groq.com/",strlen("https://api.groq.com/"))) c->stt[0]=0;
    cfg_str(h, "ai_stt", c->stt, sizeof c->stt);
    cfg_str(h, "ai_stt_key", c->stt_key, sizeof c->stt_key);
    nvs_close(h);
}

static void cfg_put(const char *key, const char *val)
{
    nvs_handle_t h;
    if (nvs_open("keypet", NVS_READWRITE, &h) != ESP_OK) return;
    if (nvs_set_str(h, key, val) == ESP_OK) nvs_commit(h);
    nvs_close(h);
}

static void url_decode(char *s)
{
    char *d = s;
    for (; *s; s++) {
        if (*s == '+') *d++ = ' ';
        else if (*s == '%' && s[1] && s[2]) {
            char hex[3] = {s[1], s[2], 0};
            *d++ = (char)strtol(hex, NULL, 16);
            s += 2;
        } else *d++ = *s;
    }
    *d = 0;
}

static void wifi_event(void *arg, esp_event_base_t base, int32_t id, void *data)
{
    (void)arg, (void)data;
    if (base == WIFI_EVENT && id == WIFI_EVENT_STA_DISCONNECTED) {
        wifi_result = -1;
        xSemaphoreGive(wifi_sem);
    } else if (base == IP_EVENT && id == IP_EVENT_STA_GOT_IP) {
        wifi_result = 1;
        xSemaphoreGive(wifi_sem);
    }
}

static bool wifi_boot(char *err, size_t errn)
{
    static bool stack_up;
    if (wifi_ready) return true;
    if (!stack_up) {
        esp_err_t e = esp_netif_init();
        if (e != ESP_OK && e != ESP_ERR_INVALID_STATE) {
            snprintf(err, errn, "сеть не поднялась");
            return false;
        }
        e = esp_event_loop_create_default();
        if (e != ESP_OK && e != ESP_ERR_INVALID_STATE) {
            snprintf(err, errn, "события сети");
            return false;
        }
        wifi_netif = esp_netif_create_default_wifi_sta();
        stack_up = true; /* once: a failed init below must not add a second default netif */
    }
    wifi_init_config_t ic = WIFI_INIT_CONFIG_DEFAULT();
    /* Bigger RX buffers than the Kconfig defaults: TLS handshakes arrive in 4 KB bursts, two buffers dropped them.
       The rest stays lean so WiFi fits next to BLE in internal RAM. */
    ic.static_rx_buf_num = 4;
    ic.dynamic_rx_buf_num = 8;
    ic.static_tx_buf_num = 4;
    ic.cache_tx_buf_num = 16;
    ic.mgmt_sbuf_num = 16;
    if (esp_wifi_init(&ic) != ESP_OK) {
        snprintf(err, errn, "WiFi не запустился");
        return false;
    }
    esp_event_handler_register(WIFI_EVENT, ESP_EVENT_ANY_ID, wifi_event, NULL);
    esp_event_handler_register(IP_EVENT, IP_EVENT_STA_GOT_IP, wifi_event, NULL);
    esp_wifi_set_storage(WIFI_STORAGE_RAM);
    esp_wifi_set_mode(WIFI_MODE_STA);
    esp_wifi_set_ps(WIFI_PS_MIN_MODEM);
    wifi_ready = true;
    return true;
}

/* Radio on for a few seconds: connect to the saved network, wait for an address, and let the caller switch it off. */
static bool wifi_on(const ai_cfg_t *c, char *err, size_t errn)
{
    if (!wifi_boot(err, errn)) return false;
    wifi_config_t wc = {0};
    memcpy(wc.sta.ssid,c->ssid,strnlen(c->ssid,sizeof wc.sta.ssid));
    strncpy((char *)wc.sta.password, c->pass, sizeof wc.sta.password - 1);
    wc.sta.threshold.authmode = c->pass[0] ? WIFI_AUTH_WPA2_PSK : WIFI_AUTH_OPEN;
    if (esp_wifi_set_config(WIFI_IF_STA, &wc)!=ESP_OK) {
        snprintf(err,errn,"Ошибка параметров WiFi");
        return false;
    }
    wifi_result = 0;
    xSemaphoreTake(wifi_sem, 0);
    if(esp_wifi_start()!=ESP_OK || esp_wifi_connect()!=ESP_OK){
        snprintf(err,errn,"Не запустился WiFi");
        wifi_off();
        return false;
    }
    if (xSemaphoreTake(wifi_sem, pdMS_TO_TICKS(15000)) != pdTRUE || wifi_result != 1) {
        snprintf(err, errn, "нет сети «%s»", c->ssid);
        wifi_off();
        return false;
    }
    ESP_LOGI(TAG, "WiFi up: %s", c->ssid);
    esp_wifi_set_ps(WIFI_PS_NONE); /* brief sessions: modem sleep only adds latency spikes to the first TLS request */
    /* Public Yandex DNS: the router's DHCP DNS sometimes takes 20 s for a first lookup, which made HTTPS time out. */
    if (wifi_netif) {
        esp_netif_dns_info_t dns = {0};
        dns.ip.type = ESP_IPADDR_TYPE_V4;
        dns.ip.u_addr.ip4.addr = esp_ip4addr_aton("77.88.8.8");
        esp_netif_set_dns_info(wifi_netif, ESP_NETIF_DNS_MAIN, &dns);
        dns.ip.u_addr.ip4.addr = esp_ip4addr_aton("77.88.8.1");
        esp_netif_set_dns_info(wifi_netif, ESP_NETIF_DNS_BACKUP, &dns);
    }
    vTaskDelay(pdMS_TO_TICKS(100));
    return true;
}

static void wifi_off(void)
{
    if (!wifi_ready) return;
    esp_wifi_stop();
    esp_event_handler_unregister(WIFI_EVENT, ESP_EVENT_ANY_ID, wifi_event);
    esp_event_handler_unregister(IP_EVENT, IP_EVENT_STA_GOT_IP, wifi_event);
    if (esp_wifi_deinit() == ESP_OK) wifi_ready = false; /* give the driver's internal RAM back until the next request */
}

/* One radio for the AI and the Telegram postman: whoever needs WiFi takes this lock around connect -> request -> stop. */
void ai_net_lock(void)
{
    if (net_mutex) xSemaphoreTake(net_mutex, portMAX_DELAY);
}
void ai_net_unlock(void)
{
    if (net_mutex) xSemaphoreGive(net_mutex);
}
bool ai_net_active(void) { return net_active; }
void ai_clock_ensure(void) { clock_ensure(); }

bool ai_net_on(char *err, size_t errn)
{
    ai_cfg_t c;
    cfg_load(&c);
    if (!c.ssid[0]) {
        snprintf(err, errn, "Настрой WiFi в панели Пипа");
        return false;
    }
    net_active = true;
    if (!wifi_on(&c, err, errn)) {
        net_active = false;
        return false;
    }
    return true;
}
void ai_net_off(void)
{
    wifi_off();
    net_active = false;
}

void ai_wifi_probe(void)
{
    char err[96] = "";
    bool ok = wifi_boot(err, sizeof err);
    ESP_LOGI(TAG, "wifi probe %s (%s): internal=%u dma=%u", ok ? "ok" : "failed", err,
             (unsigned)heap_caps_get_free_size(MALLOC_CAP_INTERNAL),
             (unsigned)heap_caps_get_free_size(MALLOC_CAP_INTERNAL | MALLOC_CAP_DMA));
    if (ok) {
        esp_err_t e = esp_wifi_start();
        ESP_LOGI(TAG, "wifi start %s, internal=%u", esp_err_to_name(e), (unsigned)heap_caps_get_free_size(MALLOC_CAP_INTERNAL));
        wifi_off();
    }
}

/* TLS checks the certificate's dates: without a clock there is no HTTPS. The phone usually sets it; NTP is the fallback. */
static void clock_ensure(void)
{
    if (time(NULL) > 1735689600) return;
    esp_sntp_setoperatingmode(ESP_SNTP_OPMODE_POLL);
    esp_sntp_setservername(0, "pool.ntp.org");
    esp_sntp_init();
    for (int i = 0; i < 40 && time(NULL) <= 1735689600; i++) vTaskDelay(pdMS_TO_TICKS(100));
    esp_sntp_stop();
}

static const char *json_str(const cJSON *o, const char *key)
{
    const cJSON *v = cJSON_GetObjectItemCaseSensitive(o, key);
    return cJSON_IsString(v) ? v->valuestring : NULL;
}

/* Answers are supposed to be strict JSON; a model slips a raw newline or an unescaped quote in, cJSON gives up.
   This tolerant reader takes the "key":"value" pair as text, turns line breaks into spaces and unescapes. */
static bool extract_field(const char *s, const char *key, char *out, size_t n)
{
    char pat[24];
    snprintf(pat, sizeof pat, "\"%s\"", key);
    const char *p = strstr(s, pat);
    if (!p) return false;
    p = strchr(p + strlen(pat), ':');
    if (!p) return false;
    while (*++p == ' ' || *p == '\t' || *p == '\r' || *p == '\n') {}
    size_t k = 0;
    bool quoted = *p == '"';
    if (quoted) p++;
    while (*p && k + 1 < n && (!quoted || *p != '"')) {
        if (*p == '\\' && p[1] && p[1] != 'u') {
            char c = p[1];
            out[k++] = c == 'n' || c == 't' ? ' ' : c;
            p += 2;
        } else if ((unsigned char)*p < 0x20) {
            if ((*p == '\n' || *p == '\r' || *p == '\t') && k && out[k - 1] != ' ') out[k++] = ' ';
            p++;
        } else out[k++] = *p++;
    }
    while (k && out[k - 1] == ' ') k--;
    out[k] = 0;
    return k > 0;
}

/* The model answers in JSON: one short line and a mood name the face already knows. */
static bool parse_reply(const char *body, char **text, char *mood, size_t mood_n, char *err, size_t errn)
{
    cJSON *r = cJSON_Parse(body);
    if (!r) {
        snprintf(err, errn, "ответ не разобрать");
        return false;
    }
    const cJSON *choices = cJSON_GetObjectItemCaseSensitive(r, "choices");
    const cJSON *first = cJSON_IsArray(choices) ? cJSON_GetArrayItem(choices, 0) : NULL;
    const cJSON *msg = first ? cJSON_GetObjectItemCaseSensitive(first, "message") : NULL;
    const char *content = msg ? json_str(msg, "content") : NULL;
    if (!content) {
        const cJSON *error = cJSON_GetObjectItemCaseSensitive(r, "error");
        const char *m = error ? json_str(error, "message") : NULL;
        snprintf(err, errn, "%s", m ? m : "пустой ответ");
        cJSON_Delete(r);
        return false;
    }
    /* Some providers wrap JSON in ``` or add a sentence: take the outermost { ... } and try that. */
    const char *brace = strchr(content, '{');
    const char *end = brace ? strrchr(brace, '}') : NULL;
    char *json = (char *)content;
    char *copy = NULL;
    if (brace && end && end > brace) {
        size_t n = (size_t)(end - brace + 1);
        copy = malloc(n + 1);
        if (copy) memcpy(copy, brace, n), copy[n] = 0, json = copy;
    }
    cJSON *inner = cJSON_Parse(json);
    const char *reply = inner ? json_str(inner, "reply") : NULL;
    const char *m = inner ? json_str(inner, "mood") : NULL;
    if (reply && *reply) {
        *text = strdup(reply);
        snprintf(mood, mood_n, "%s", m ? m : "happy");
    } else {
        /* Broken JSON (raw newlines or quotes in the reply): pull the fields out by hand instead of
           showing the braces on Pip's face. */
        char rb[900] = "", mb[32] = "";
        bool got = extract_field(content, "reply", rb, sizeof rb);
        extract_field(content, "mood", mb, sizeof mb);
        if (got) *text = strdup(rb);
        else *text = strdup(content); /* a model that ignored the JSON request still says something */
        snprintf(mood, mood_n, "%s", mb[0] ? mb : "happy");
    }
    cJSON_Delete(inner);
    cJSON_Delete(r);
    free(copy);
    return *text != NULL;
}

static bool http_write_all(esp_http_client_handle_t h, const void *data, int n);

static bool ai_http(const ai_cfg_t *c, const char *prompt, char **text, char *mood, size_t mood_n, char *err, size_t errn)
{
    if (strncmp(c->url,"https://",8)) { snprintf(err,errn,"Нужен HTTPS адрес ИИ"); return false; }
    char sys[1400];
    snprintf(sys, sizeof sys,
             "Ты — Пип, небольшой питомец в круглом брелоке. %s%s%s"
             "Общайся нейтрально, спокойно и по-дружески, как обычный помощник: без сюсюканья, кокетства, "
             "излишней нежности и ласковых обращений вроде «хозяйка» или «солнышко». Не придумывай эмоции. "
             "Отвечай по-русски, одной-двумя короткими фразами, не длиннее 140 символов. Без эмодзи, без markdown, без списков. "
             "Не выдумывай факты о собеседнице. "
             "%s%s%s"
             "Верни ТОЛЬКО JSON: {\"reply\":\"твой ответ\",\"mood\":\"одно слово\"}. "
             "mood — одно из: neutral, happy, love, sad, curious, sleepy, surprised, shy, content, comfy, cheeky, yes, no, puzzled, hurt, lonely, gloomy.",
             c->name[0] ? "Её зовут " : "", c->name[0] ? c->name : "", c->name[0] ? ". " : "",
             c->facts[0] ? "Что ты знаешь о ней: " : "", c->facts, c->facts[0] ? ". " : "");

    cJSON *root = cJSON_CreateObject();
    if (!root) {
        snprintf(err, errn, "нет памяти");
        return false;
    }
    cJSON_AddStringToObject(root, "model", c->model);
    cJSON *msgs = cJSON_AddArrayToObject(root, "messages");
    cJSON *m1 = cJSON_CreateObject(), *m2 = cJSON_CreateObject();
    cJSON_AddStringToObject(m1, "role", "system"), cJSON_AddStringToObject(m1, "content", sys);
    cJSON_AddStringToObject(m2, "role", "user"), cJSON_AddStringToObject(m2, "content", prompt);
    cJSON_AddItemToArray(msgs, m1), cJSON_AddItemToArray(msgs, m2);
    cJSON_AddNumberToObject(root, "temperature", 0.8);
    cJSON_AddNumberToObject(root, "max_tokens", 300);
    char *body = cJSON_PrintUnformatted(root);
    cJSON_Delete(root);
    if (!body) {
        snprintf(err, errn, "запрос не собрался");
        return false;
    }

    esp_http_client_config_t hc = {
        .url = c->url,
        .method = HTTP_METHOD_POST,
        .timeout_ms = 25000,
        .crt_bundle_attach = esp_crt_bundle_attach,
        .buffer_size = 2048,
        .buffer_size_tx = 2048,
    };
    esp_http_client_handle_t h = esp_http_client_init(&hc);
    if (!h) {
        free(body);
        snprintf(err, errn, "HTTPS не открылся");
        return false;
    }
    char auth[AI_KEY + 16];
    snprintf(auth, sizeof auth, "Bearer %s", c->key);
    esp_http_client_set_header(h, "Content-Type", "application/json");
    esp_http_client_set_header(h, "Authorization", auth);
    int blen = (int)strlen(body);
    bool opened = esp_http_client_open(h, blen) == ESP_OK;
    if (opened) {
        opened = http_write_all(h, body, blen);
        if (opened) esp_http_client_fetch_headers(h);
    }
    free(body);
    if (!opened) {
        esp_http_client_cleanup(h);
        snprintf(err, errn, "нет связи");
        return false;
    }
    int status = esp_http_client_get_status_code(h);
    char *resp = malloc(4096); /* the task stack is small; the body lives in PSRAM */
    if (!resp) {
        esp_http_client_close(h);
        esp_http_client_cleanup(h);
        snprintf(err, errn, "нет памяти");
        return false;
    }
    int n = 0;
    while (n < 4095) {
        int r = esp_http_client_read(h, resp + n, 4095 - n);
        if (r <= 0) break;
        n += r;
    }
    resp[n] = 0;
    esp_http_client_close(h);
    esp_http_client_cleanup(h);
    if (status < 200 || status >= 300) {
        snprintf(err, errn, "%s", status == 401 || status == 403 ? "ключ не подошёл"
                                : status == 429               ? "лимит, попробуй позже"
                                : status >= 500               ? "сервер недоступен"
                                                              : "API");
        if (status != 401 && status != 403 && status != 429 && status < 500) snprintf(err, errn, "API %d", status);
        free(resp);
        return false;
    }
    if (!n) {
        snprintf(err, errn, "пустой ответ");
        free(resp);
        return false;
    }
    bool ok = parse_reply(resp, text, mood, mood_n, err, errn);
    free(resp);
    return ok;
}

static bool http_write_all(esp_http_client_handle_t h, const void *data, int n)
{
    const char *p = data;
    while (n > 0) {
        int chunk = n > 1024 ? 1024 : n; /* small pieces: one TLS record at a time, the socket never fills up */
        int w = esp_http_client_write(h, p, chunk);
        if (w <= 0) return false;
        p += w, n -= w;
    }
    return true;
}

static void put32(uint8_t *p, uint32_t v) { p[0] = v, p[1] = v >> 8, p[2] = v >> 16, p[3] = v >> 24; }
static void put16(uint8_t *p, uint16_t v) { p[0] = v, p[1] = v >> 8; }

static void wav_header(uint8_t *h, uint32_t data)
{
    memcpy(h, "RIFF", 4), put32(h + 4, 36 + data), memcpy(h + 8, "WAVEfmt ", 8);
    put32(h + 16, 16), put16(h + 20, 1), put16(h + 22, 1), put32(h + 24, 16000);
    put32(h + 28, 32000), put16(h + 32, 2), put16(h + 34, 16);
    memcpy(h + 36, "data", 4), put32(h + 40, data);
}

/* Whisper through Groq: a WAV in a multipart body, a transcript out. The recording stays in PSRAM; only the HTTP
   client's small buffers are internal. */
/* Yandex SpeechKit v1 (works in RU without a VPN): raw 16 kHz PCM in the body, API key in the header. */
static bool yandex_stt(const char *url) { return strstr(url, "stt.api.cloud.yandex.net") != NULL; }
bool ai_stt_is_yandex(void)
{
    ai_cfg_t c;
    cfg_load(&c);
    return yandex_stt(c.stt);
}

static bool yandex_stt_req(const ai_cfg_t *c, const int16_t *pcm, int samples, char **text, char *err, size_t errn)
{
    char url[AI_STT + 96];
    const char *q = strchr(c->stt, '?') ? "&" : "?";
    snprintf(url, sizeof url, "%s%slang=ru-RU&format=lpcm&sampleRateHertz=16000", c->stt, q);
    const char *key = c->stt_key[0] ? c->stt_key : c->key;
    if (!key[0]) {
        snprintf(err, errn, "Добавь ключ Yandex SpeechKit в панели");
        return false;
    }
    esp_http_client_config_t hc = {.url = url,
                                   .method = HTTP_METHOD_POST,
                                   .timeout_ms = 30000,
                                   .crt_bundle_attach = esp_crt_bundle_attach,
                                   .buffer_size = 2048,
                                   .buffer_size_tx = 2048};
    esp_http_client_handle_t h = esp_http_client_init(&hc);
    if (!h) {
        snprintf(err, errn, "HTTPS не открылся");
        return false;
    }
    char auth[AI_KEY + 16];
    snprintf(auth, sizeof auth, "Api-Key %s", key);
    esp_http_client_set_header(h, "Authorization", auth);
    esp_http_client_set_header(h, "Content-Type", "audio/x-pcm");
    int total = samples * 2;
    bool ok = esp_http_client_open(h, total) == ESP_OK;
    if (ok) ok = http_write_all(h, pcm, total);
    if (!ok) {
        esp_http_client_cleanup(h);
        snprintf(err, errn, "голос не ушёл");
        return false;
    }
    esp_http_client_fetch_headers(h);
    int status = esp_http_client_get_status_code(h);
    char resp[2048];
    int n = 0;
    while (n < (int)sizeof resp - 1) {
        int r = esp_http_client_read(h, resp + n, (int)sizeof resp - 1 - n);
        if (r <= 0) break;
        n += r;
    }
    resp[n] = 0;
    esp_http_client_close(h);
    esp_http_client_cleanup(h);
    cJSON *r = cJSON_Parse(resp);
    if (status < 200 || status >= 300) {
        const char *msg = r ? json_str(r, "error_message") : NULL;
        snprintf(err, errn, "%s", status == 401 || status == 403 ? "ключ не подошёл"
                                : status == 429               ? "лимит, попробуй позже"
                                : status >= 500               ? "сервер недоступен"
                                                              : "распознавание недоступно");
        if (msg && *msg) ESP_LOGW(TAG, "Yandex STT %d: %s", status, msg);
        cJSON_Delete(r);
        return false;
    }
    const char *t = r ? json_str(r, "result") : NULL;
    if (!t || !*t) {
        cJSON_Delete(r);
        snprintf(err, errn, "не расслышал");
        return false;
    }
    *text = strdup(t);
    cJSON_Delete(r);
    return *text != NULL;
}

static bool ai_stt(const ai_cfg_t *c, const int16_t *pcm, int samples, char **text, char *err, size_t errn)
{
    if (yandex_stt(c->stt)) return yandex_stt_req(c, pcm, samples, text, err, errn);
    const char *b = "----PipVoice7Q2";
    char head[512];
    int hl = snprintf(head, sizeof head,
                      "--%s\r\nContent-Disposition: form-data; name=\"model\"\r\n\r\nwhisper-large-v3-turbo\r\n"
                      "--%s\r\nContent-Disposition: form-data; name=\"language\"\r\n\r\nru\r\n"
                      "--%s\r\nContent-Disposition: form-data; name=\"response_format\"\r\n\r\njson\r\n"
                      "--%s\r\nContent-Disposition: form-data; name=\"file\"; filename=\"voice.wav\"\r\n"
                      "Content-Type: audio/wav\r\n\r\n",
                      b, b, b, b);
    char foot[64];
    int fl = snprintf(foot, sizeof foot, "\r\n--%s--\r\n", b);
    uint8_t wav[44];
    wav_header(wav, (uint32_t)samples * 2);
    int total = hl + 44 + samples * 2 + fl;

    esp_http_client_config_t hc = {.url = c->stt,
                                   .method = HTTP_METHOD_POST,
                                   .timeout_ms = 30000,
                                   .crt_bundle_attach = esp_crt_bundle_attach,
                                   .buffer_size = 2048,
                                   .buffer_size_tx = 2048};
    esp_http_client_handle_t h = esp_http_client_init(&hc);
    if (!h) {
        snprintf(err, errn, "HTTPS не открылся");
        return false;
    }
    char ct[96], auth[AI_KEY + 16];
    snprintf(ct, sizeof ct, "multipart/form-data; boundary=%s", b);
    snprintf(auth, sizeof auth, "Bearer %s", c->key);
    esp_http_client_set_header(h, "Content-Type", ct);
    esp_http_client_set_header(h, "Authorization", auth);
    bool ok = esp_http_client_open(h, total) == ESP_OK;
    if (ok) ok = http_write_all(h, head, hl) && http_write_all(h, wav, 44) &&
                 http_write_all(h, pcm, samples * 2) && http_write_all(h, foot, fl);
    if (!ok) {
        esp_http_client_cleanup(h);
        snprintf(err, errn, "голос не ушёл");
        return false;
    }
    esp_http_client_fetch_headers(h);
    int status = esp_http_client_get_status_code(h);
    char resp[2048];
    int n = 0;
    while (n < (int)sizeof resp - 1) {
        int r = esp_http_client_read(h, resp + n, (int)sizeof resp - 1 - n);
        if (r <= 0) break;
        n += r;
    }
    resp[n] = 0;
    esp_http_client_close(h);
    esp_http_client_cleanup(h);
    if (status < 200 || status >= 300) {
        snprintf(err, errn, "%s", status == 401 || status == 403 ? "ключ не подошёл"
                                : status == 429               ? "лимит, попробуй позже"
                                                              : "распознавание недоступно");
        return false;
    }
    cJSON *r = cJSON_Parse(resp);
    const char *t = r ? json_str(r, "text") : NULL;
    if (!t || !*t) {
        cJSON_Delete(r);
        snprintf(err, errn, "не расслышал");
        return false;
    }
    *text = strdup(t);
    cJSON_Delete(r);
    return *text != NULL;
}

static void reply_and_log(char *text, const char *mood, const char *err)
{
    ui_lock();
    if (text) ai_reply(text, mood);
    else ai_error(err);
    ui_unlock();
    ESP_LOGI(TAG, "AI request %s", text ? "complete" : "failed");
    free(text);
}

/* A dropped DNS packet or a refused socket right after joining WiFi is worth one more try. */
static bool retryable(const char *err)
{
    return strstr(err, "нет связи") || strstr(err, "HTTPS не открылся") || strstr(err, "голос не ушёл") ||
           strstr(err, "распознавание недоступно") || strstr(err, "сервер недоступен") || strstr(err, "API ");
}
static bool llm_ask(const ai_cfg_t *c, const char *prompt, char **text, char *mood, size_t mood_n, char *err, size_t errn)
{
    bool ok = false;
    for (int attempt = 0; attempt < 2; attempt++) {
        if (attempt) vTaskDelay(pdMS_TO_TICKS(500));
        ok = ai_http(c, prompt, text, mood, mood_n, err, errn);
        if (ok || !retryable(err)) break;
    }
    return ok;
}

static void process_text(const ai_cfg_t *c, const char *prompt)
{
    char err[96] = "не получилось", mood[24] = "";
    char *text = NULL;
    if (!c->ssid[0]) snprintf(err, sizeof err, "Настрой WiFi в панели Пипа");
    else if (!c->key[0]) snprintf(err, sizeof err, "Добавь ключ API в панели Пипа");
    else if (ai_net_on(err, sizeof err)) {
        clock_ensure();
        bool ok = llm_ask(c, prompt, &text, mood, sizeof mood, err, sizeof err);
        ai_net_off();
        if (!ok) text = NULL;
    }
    reply_and_log(text, mood, err);
}

static void process_voice(const ai_cfg_t *c)
{
    char err[96] = "не получилось", mood[24] = "";
    char *text = NULL;
    int n = rec_len;
    rec_len = 0;
    if (n < 16000 / 4) snprintf(err, sizeof err, "слишком коротко");
    else if (!c->ssid[0]) snprintf(err, sizeof err, "Настрой WiFi в панели Пипа");
    else if (!c->key[0]) snprintf(err, sizeof err, "Добавь ключ API в панели Пипа");
    else if (strncmp(c->stt,"https://",8)) snprintf(err,sizeof err,"Нужен HTTPS адрес распознавания");
    else if (ai_net_on(err, sizeof err)) {
        clock_ensure();
        char *heard = NULL;
        bool ok = false;
        for (int attempt = 0; attempt < 2 && !ok; attempt++) {
            if (attempt) vTaskDelay(pdMS_TO_TICKS(500));
            ok = ai_stt(c, rec_buf, n, &heard, err, sizeof err);
            if (!ok && !retryable(err)) break;
        }
        if (ok) {
            if (!llm_ask(c, heard, &text, mood, sizeof mood, err, sizeof err)) text = NULL;
            free(heard);
        }
        ai_net_off();
    }
    reply_and_log(text, mood, err);
}

char net_name[33],net_note[100]="По запросу";
bool net_busy,net_key;
static char proposed_name[33],proposed_pass[65];
static bool pending_net;
void net_check(const char *name,const char *pass)
{
    if(net_busy)return;
    snprintf(proposed_name,sizeof proposed_name,"%s",name?name:"");
    snprintf(proposed_pass,sizeof proposed_pass,"%s",pass?pass:"");
    strcpy(net_note,"Подключаюсь...");
    net_busy=pending_net=true;
}

static void test_network(void)
{
    ai_cfg_t cfg;
    cfg_load(&cfg);
    char err[100]="Нет сохранённой сети";
    bool change=proposed_name[0];
    if(change){
        strcpy(cfg.ssid,proposed_name);
        strcpy(cfg.pass,proposed_pass);
        memset(proposed_pass,0,sizeof proposed_pass);
    }
    ai_net_lock();
    net_active=true;
    bool ok=cfg.ssid[0] && wifi_on(&cfg,err,sizeof err);
    if(ok){
        wifi_off();
        if(change){
            nvs_handle_t h;
            ok=nvs_open("keypet",NVS_READWRITE,&h)==ESP_OK;
            if(ok){
                ok=nvs_set_str(h,"ai_ssid",cfg.ssid)==ESP_OK &&
                    nvs_set_str(h,"ai_pass",cfg.pass)==ESP_OK && nvs_commit(h)==ESP_OK;
                nvs_close(h);
            }
            if(!ok) strcpy(err,"Ошибка сохранения");
        }
    }
    net_active=false;
    ai_net_unlock();
    ui_lock();
    if(ok || !change) strcpy(net_name,cfg.ssid);
    net_key=cfg.key[0]!=0;
    snprintf(net_note,sizeof net_note,"%s",ok?"Сеть доступна":err);
    net_busy=false;
    ui_unlock();
    printf("NET_CHECK %s\n",ok?"IP_OK":"FAILED");
}
static void ai_task(void *arg)
{
    (void)arg;
    char prompt[AI_PROMPT];
    {
        ai_cfg_t cfg;
        cfg_load(&cfg);
        ui_lock();
        strcpy(net_name,cfg.ssid);
        net_key=!!cfg.key[0];
        ui_unlock();
    }
    for (;;) {
        ui_lock();
        bool check=pending_net;
        pending_net=false;
        ui_unlock();
        if(check){test_network();continue;}
        if (xQueueReceive(jobs, prompt, pdMS_TO_TICKS(50)) == pdTRUE) {
            ai_cfg_t c;
            cfg_load(&c);
            ai_net_lock();
            process_text(&c, prompt);
            ai_net_unlock();
            continue;
        }
        if (xSemaphoreTake(rec_sem, 0) == pdTRUE) {
            voice_waiting = false;
            ai_cfg_t c;
            cfg_load(&c);
            ai_net_lock();
            process_voice(&c);
            ai_net_unlock();
            continue;
        }
        if (voice_waiting && esp_timer_get_time() - voice_t0 > 2500000) { /* the mic never handed the recording over */
            voice_waiting = false, recording = false, rec_stop = false, rec_len = 0;
            reply_and_log(NULL, "", "микрофон не ответил");
        }
    }
}

void ai_start(void)
{
    if (jobs) return;
    jobs = xQueueCreate(1, AI_PROMPT);
    wifi_sem = xSemaphoreCreateBinary();
    rec_sem = xSemaphoreCreateBinary();
    net_mutex = xSemaphoreCreateMutex();
    if (!jobs || !wifi_sem || !rec_sem || !net_mutex) {
        ESP_LOGE(TAG, "no memory for the AI queue");
        return;
    }
    xTaskCreate(ai_task, "ai", 16384, NULL, 3, NULL); /* NVS/flash from an internal stack */
}

void ai_ask(const char *prompt)
{
    if (!prompt || !*prompt) return;
    if (!jobs) {
        ui_lock();
        ai_error("AI не запущен");
        ui_unlock();
        return;
    }
    char p[AI_PROMPT];
    snprintf(p, sizeof p, "%s", prompt);
    if (xQueueSend(jobs, p, 0) != pdTRUE) {
        ui_lock();
        ai_error("Пип уже думает");
        ui_unlock();
    }
}

/* ---------- voice: the mic task feeds 20 ms blocks here while the key is held ---------- */
bool ai_recording(void) { return recording; }

void ai_record_feed(const int16_t *s, int n)
{
    if (!recording) return;
    unsigned peak=0;
    for(int i=0;i<n;i++){
        unsigned amp=abs((int)s[i]);
        if(amp>peak) peak=amp;
    }
    ai_meter(peak);
    int have = rec_len, room = AI_REC_SECONDS * 16000 - have;
    if (n > room) n = room;
    if (n > 0) memcpy(rec_buf + have, s, (size_t)n * sizeof *s), rec_len = have + n;
    if (rec_len >= AI_REC_SECONDS * 16000) recording = false, rec_stop = true;
}

void ai_record_poll(void)
{
    if (rec_stop) rec_stop = false, xSemaphoreGive(rec_sem);
}

void ai_voice_begin(void)
{
    if (!rec_sem || !jobs) { ai_error("Нет памяти для записи"); return; }
    if (recording) return;
    if (!rec_buf) rec_buf = heap_caps_malloc(AI_REC_SECONDS * 16000 * sizeof(int16_t), MALLOC_CAP_SPIRAM);
    if (!rec_buf) {
        ui_lock();
        ai_error("нет памяти под голос");
        ui_unlock();
        return;
    }
    rec_len = 0, rec_stop = false, recording = true, voice_waiting = false;
    xSemaphoreTake(rec_sem, 0); /* no stale take */
}

void ai_voice_end(void)
{
    if (!recording) return; /* the 8 s limit already handed it over */
    if (rec_len < 16000 / 4) {
        recording = false, rec_stop = false;
        ui_lock();
        ai_error("слишком коротко");
        ui_unlock();
        return;
    }
    recording = false, rec_stop = true, voice_waiting = true, voice_t0 = esp_timer_get_time();
}

void ai_voice_cancel(void)
{
    recording = false, rec_stop = false, voice_waiting = false, rec_len = 0;
    if (rec_sem) xSemaphoreTake(rec_sem, 0); /* a finished take nobody needs */
}

void ai_command(int n, char **arg)
{
    if (n < 2) {
        ai_cfg_t c;
        cfg_load(&c);
        printf("ai: ssid=\"%s\" %s, key=%s, model=%s, url=%s, stt=%s, name=\"%s\"\n", c.ssid, c.pass[0] ? "с паролем" : "без пароля",
               c.key[0] ? "есть" : "нет", c.model, c.url, c.stt, c.name);
        return;
    }
    const char *sub = arg[1];
    if (!strcmp(sub,"network")) {ui_lock();net_check(NULL,NULL);ui_unlock();return;}
    if (!strcmp(sub,"demo")) {
        ui_lock();
        if (!ai_pending()) ai_reply("Привет! Я здесь. Как прошёл твой день?", "love");
        ui_unlock();
        return;
    }
    if (!strcmp(sub,"status")) {
        ai_cfg_t c;
        cfg_load(&c);
        printf("AI_READY wifi=%d key=%d url=%d model=%d stt=%d yandex=%d sttkey=%d\n",
               !!c.ssid[0],!!c.key[0],!!c.url[0],!!c.model[0],!!c.stt[0], yandex_stt(c.stt), !!c.stt_key[0]);
        return;
    }
    if (!strcmp(sub,"scan")) {
        char err[64]="";
        if (!wifi_boot(err,sizeof err)) { printf("SCAN boot failed: %s\n",err); return; }
        esp_wifi_start();
        wifi_scan_config_t sc={0};
        esp_err_t e=esp_wifi_scan_start(&sc,true);
        uint16_t n=20; wifi_ap_record_t recs[20];
        if (e==ESP_OK) e=esp_wifi_scan_get_ap_records(&n,recs);
        if (e!=ESP_OK) printf("SCAN failed %s\n",esp_err_to_name(e));
        else for(int i=0;i<n;i++) printf("AP %s rssi=%d ch=%d auth=%d\n",(char*)recs[i].ssid,recs[i].rssi,recs[i].primary,recs[i].authmode);
        wifi_off();
        return;
    }
    if (!strcmp(sub, "ssid") && n > 2) url_decode(arg[2]), cfg_put("ai_ssid", arg[2]), printf("ai: ssid сохранён\n");
    else if (!strcmp(sub, "pass") && n > 2) url_decode(arg[2]), cfg_put("ai_pass", arg[2]), printf("ai: пароль сохранён\n");
    else if (!strcmp(sub, "key") && n > 2) cfg_put("ai_key", arg[2]), printf("ai: ключ сохранён\n");
    else if (!strcmp(sub, "url") && n > 2) cfg_put("ai_url", arg[2]), printf("ai: адрес сохранён\n");
    else if (!strcmp(sub, "model") && n > 2) cfg_put("ai_model", arg[2]), printf("ai: модель сохранена\n");
    else if (!strcmp(sub, "stt") && n > 2) cfg_put("ai_stt", arg[2]), printf("ai: адрес распознавания сохранён\n");
    else if (!strcmp(sub, "sttkey") && n > 2) cfg_put("ai_stt_key", arg[2]), printf("ai: ключ распознавания сохранён\n");
    else if (!strcmp(sub, "name") && n > 2) url_decode(arg[2]), cfg_put("ai_name", arg[2]), printf("ai: имя сохранено\n");
    else if (!strcmp(sub, "facts") && n > 2) {
        char facts[AI_FACTS] = "";
        for (int i = 2; i < n; i++) {
            url_decode(arg[i]);
            if (strlen(facts) + strlen(arg[i]) + 2 < sizeof facts) strcat(facts, i > 2 ? " " : ""), strcat(facts, arg[i]);
        }
        cfg_put("ai_facts", facts), printf("ai: факты сохранены\n");
    } else if (!strcmp(sub, "test")) ai_ask("Представься одной короткой фразой и скажи, что ты рядом.");
    else if (!strcmp(sub, "ask") && n > 2) {
        char q[AI_PROMPT] = "";
        for (int i = 2; i < n; i++) {
            url_decode(arg[i]);
            if (strlen(q) + strlen(arg[i]) + 2 < sizeof q) strcat(q, i > 2 ? " " : ""), strcat(q, arg[i]);
        }
        ai_ask(q);
    } else printf("ai: ssid|pass|key|url|model|stt|name|facts|test|ask\n");
    if(!strcmp(sub,"key")||!strcmp(sub,"ssid")){
        ai_cfg_t cfg;
        cfg_load(&cfg);
        ui_lock();
        strcpy(net_name,cfg.ssid); net_key=!!cfg.key[0];
        ui_unlock();
    }
}
