#include "ai.h"
#include "pip.h"
#include "theme.h"
#include <stdio.h>
#include <string.h>

#define SCR 466

/* Four ready questions and one held-to-talk key. The answer is a short line and a mood on Pip's face; the host
   owns the network, so this file is the same in the firmware, the simulator and the web build. */
static struct {
    bool open, busy;
    lv_obj_t *out, *hint, *voice, *b[4];
} a;

static const char *const PROMPTS[4] = {
    "Поддержи меня. Мне немного грустно. Ответь коротко и тепло.",
    "Предложи одну идею, куда сходить вдвоём сегодня вечером. Коротко.",
    "Расскажи один интересный факт. Одна-две фразы.",
    "Я скучаю. Скажи что-нибудь тёплое. Коротко.",
};
static const char *const LABELS[4] = {"Поддержи", "Идея", "Факт", "Скучаю"};

static void set_busy(bool busy)
{
    a.busy = busy;
    for (int i = 0; i < 4; i++) {
        if (!a.b[i]) continue;
        if (busy) lv_obj_add_state(a.b[i], LV_STATE_DISABLED);
        else lv_obj_remove_state(a.b[i], LV_STATE_DISABLED);
    }
}

static void voice_enabled(bool on)
{
    if (!a.voice) return;
    if (on) lv_obj_remove_state(a.voice, LV_STATE_DISABLED);
    else lv_obj_add_state(a.voice, LV_STATE_DISABLED);
}

static void voice_click(lv_event_t *e) { (void)e; } /* th_button wants a callback; the real work is PRESSED/RELEASED */

static void ask_cb(lv_event_t *e)
{
    if (a.busy) return;
    const char *prompt = lv_event_get_user_data(e);
    set_busy(true);
    voice_enabled(false);
    lv_label_set_text(a.out, "думаю...");
    lv_label_set_text(a.hint, "");
    ai_ask(prompt);
}

static void voice_down(lv_event_t *e)
{
    (void)e;
    if (a.busy) return;
    set_busy(true);
    lv_label_set_text(a.out, "слушаю...");
    lv_label_set_text(a.hint, "говори и отпусти");
    ai_voice_begin();
}

static void voice_up(lv_event_t *e)
{
    (void)e;
    if (!a.busy) return;
    lv_label_set_text(a.out, "думаю..."); /* an error from the host (too short, no mic) overwrites this */
    lv_label_set_text(a.hint, "");
    ai_voice_end();
}

void ai_open(lv_obj_t *scr)
{
    bool busy = a.busy;
    memset(&a, 0, sizeof a);
    a.open = true;

    if (TH_TERMINAL) th_header(scr, "пип-01 // ai", 38);
    else {
        lv_obj_t *t = th_text(scr, th->body, th->text, "Пип AI");
        lv_obj_align(t, LV_ALIGN_TOP_MID, 0, 40);
    }

    a.out = th_text(scr, th->body, th->text, busy ? "думаю..." : "Спроси меня");
    lv_obj_set_width(a.out, 366);
    lv_obj_set_height(a.out, 140);
    lv_label_set_long_mode(a.out, LV_LABEL_LONG_DOT); /* a long answer ends with "...", never under the buttons */
    lv_obj_set_style_text_align(a.out, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_align(a.out, LV_ALIGN_TOP_MID, 0, 104);

    a.hint = th_text(scr, th->small, th->dim, busy ? "" : "или держи «говори» и говори");
    lv_obj_align(a.hint, LV_ALIGN_TOP_MID, 0, 252);

    for (int i = 0; i < 4; i++) {
        a.b[i] = th_button(scr, LABELS[i], false, ask_cb);
        lv_obj_set_style_min_height(a.b[i], 0, 0);
        lv_obj_set_style_pad_ver(a.b[i], 6, 0);
        lv_obj_set_size(a.b[i], 150, 42);
        lv_obj_remove_event_cb(a.b[i], ask_cb);
        lv_obj_add_event_cb(a.b[i], ask_cb, LV_EVENT_CLICKED, (void *)PROMPTS[i]);
        lv_obj_align(a.b[i], LV_ALIGN_TOP_MID, i % 2 ? 82 : -82, 286 + (i / 2) * 56);
    }

    a.voice = th_button(scr, "Говори", true, voice_click);
    lv_obj_set_style_min_height(a.voice, 0, 0);
    lv_obj_set_style_pad_ver(a.voice, 8, 0);
    lv_obj_set_size(a.voice, 214, 44);
    lv_obj_align(a.voice, LV_ALIGN_TOP_MID, 0, 400);
    lv_obj_add_event_cb(a.voice, voice_down, LV_EVENT_PRESSED, NULL);
    lv_obj_add_event_cb(a.voice, voice_up, LV_EVENT_RELEASED, NULL);
    lv_obj_add_event_cb(a.voice, voice_up, LV_EVENT_PRESS_LOST, NULL);

    if (busy) set_busy(true), voice_enabled(false);
}

void ai_voice_hold_begin(void) { voice_down(NULL); }
void ai_voice_hold_end(void) { voice_up(NULL); }

void ai_close(void)
{
    if (a.busy) ai_voice_cancel();
    a.open = false;
    a.out = a.hint = a.voice = NULL;
    memset(a.b, 0, sizeof a.b);
}

void ai_reply(const char *text, const char *mood)
{
    set_busy(false);
    voice_enabled(true);
    int m = mood && *mood ? pip_find_mood(mood) : -1;
    if (m >= 0) pip_react(m, 6.0f, "ai");
    if (!a.open) return;
    lv_label_set_text(a.out, text && *text ? text : "...");
    lv_label_set_text(a.hint, "держи «говори» и говори");
}

void ai_error(const char *why)
{
    set_busy(false);
    voice_enabled(true);
    if (!a.open) return;
    lv_label_set_text(a.out, why && *why ? why : "не получилось");
    lv_label_set_text(a.hint, "настройки — в панели");
}
