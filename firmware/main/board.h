/* What the board glue in main.c shares with ble.c. */
#pragma once
#include <stdbool.h>
#include <stdint.h>
#include <stddef.h>
#include "esp_codec_dev.h"

void ui_lock(void);   /* LVGL is not thread-safe: every touch of the UI from another task goes inside */
void ui_unlock(void);
extern int tz_min;    /* local time zone, minutes east of UTC; the iPhone sets it */

void ble_start(void); /* the iPhone link: ANCS notifications and calls, AMS music, CTS time */
void ble_quiet(bool quiet); /* every link down and no advertising (saving energy while asleep); false: back on air */
void ble_screen(bool lit); /* the panel woke or slept: ask the phone for a faster idling link only while it is on */
bool panel_on(void);       /* the panel is on (not sleeping); for ble.c's first connection */
void batlog_dump(void (*out)(const char *)); /* the battery log as "@B seq uptime_s mV % flags lit%" rows, then "@B end" */
void batlog_clear(void);

void debug_start(void);
void ai_start(void);                  /* the WiFi-on-demand AI worker */
void ai_clock_ensure(void);           /* set the clock from NTP if the phone has not */
bool ai_net_on(char *err, size_t errn); /* WiFi on for one request; the caller holds ai_net_lock */
void ai_net_off(void);
void ai_net_lock(void);
void ai_net_unlock(void);
bool ai_net_active(void);             /* a request is in flight: do not deep sleep */
void ai_wifi_probe(void);             /* init/start WiFi once and log the free heap */
void tg_start(void);                  /* the one-way Telegram postman */
esp_codec_dev_handle_t audio_out_init(void); /* the smaller I2S setup (audio_io.c) */
esp_codec_dev_handle_t audio_in_init(void);
void tg_command(int n, char **arg);   /* tg token|chat|poll|reset */
void gift_command(int n, char **arg); /* gift together|next|label */
long long gift_together_ts(void);
void gift_load(void);
void wx_command(int n, char **arg);   /* wx lat|lon|city|now */
void ai_command(int n, char **arg);
bool ai_stt_is_yandex(void);         /* the speech recogniser is Yandex SpeechKit */   /* ai ssid|pass|key|url|model|stt|name|facts|test|ask */
bool ai_recording(void);              /* the AI app is holding the key: the mic feeds it, not the meter */
void ai_record_feed(const int16_t *s, int n);
void ai_record_poll(void);            /* the mic task lets the AI task know the recording is finished */
void settings_save(void);       /* power, features, brightness, privacy into NVS */
void settings_bright(int pct);  /* the panel's full brightness, 10..100 */
int settings_deep_min(void);    /* minutes asleep before deep sleep; 0 = never */
void settings_deep(int minutes);
int settings_brightness(void);
void debug_line(char *line);              /* a command line from the BLE debug link (queued for the debug task) */
bool ble_debug_on(void);
void ble_debug_send(const char *s, int n); /* to the BLE debug page */
bool ble_adv_state(void);
void ble_adv_restart(void);
 /* the USB debug link: status out, commands in (tools/pipdebug.py) */

void clock_set_style(int style);
void clock_on_style(void (*cb)(int style));
void wake_init(void);
void wake_set_enabled(bool on);
void wake_power(bool usb);
bool wake_wanted(void);
void wake_feed(const int16_t *pcm);
void wake_record(const int16_t *pcm,int n);
