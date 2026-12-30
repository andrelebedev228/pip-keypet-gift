/* Пип AI: a small screen over the network. The UI is portable; the host (firmware/main/ai.c or sim/fake_ai.c)
   does WiFi and HTTPS and calls ai_reply() / ai_error() from its own task. */
#pragma once
#include "lvgl.h"
#include <stdbool.h>

void ai_meter(unsigned peak);
void ai_attach(lv_obj_t *scr);
bool ai_present(void);
bool ai_listening(void);
bool ai_pending(void);
int ai_expression(void);

/* host -> UI (the firmware calls these with ui_lock held) */
void ai_reply(const char *text, const char *mood); /* mood is a pip mood name, NULL/unknown: no reaction */
void ai_error(const char *why);

/* UI -> host: ask must return at once; the host answers through ai_reply / ai_error */
void ai_ask(const char *prompt);
void ai_voice_begin(void); /* a finger went down on "говори" */
void ai_voice_end(void);   /* ...and let go: stop and send */
void ai_voice_cancel(void); /* the app was left while recording: throw it away */
void ai_voice_hold_begin(void); /* the bottom key was held on Pip: show listening and record */
void ai_voice_hold_end(void);   /* ...let go: send it */

/* Called under the UI lock. Network and NVS work runs in the AI worker. */
extern char net_name[33], net_note[100];
extern bool net_busy, net_key;
void net_check(const char *ssid, const char *pass);
extern bool wake_usb, wake_enabled, wake_trained;
extern int wake_training;
extern char wake_note[100];
void wake_action(int action);
