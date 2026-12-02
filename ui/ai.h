/* Пип AI: a small screen over the network. The UI is portable; the host (firmware/main/ai.c or sim/fake_ai.c)
   does WiFi and HTTPS and calls ai_reply() / ai_error() from its own task. */
#pragma once
#include "lvgl.h"
#include <stdbool.h>

void ai_open(lv_obj_t *scr);
void ai_close(void);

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
