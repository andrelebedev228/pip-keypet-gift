/* The simulator's network: no WiFi, no key, an answer at once. The firmware's ai.c is the real one. */
#include "ai.h"
#include <string.h>

static void answer(const char *prompt)
{
    const char *text = "Я тебя слушаю. Расскажи ещё.";
    const char *mood = "happy";
    if (strstr(prompt, "грустно")) text = "Я рядом. Давай просто посидим вместе.", mood = "love";
    else if (strstr(prompt, "приготовить")) text = "Паста с чесноком и оливковым маслом. Пятнадцать минут.", mood = "content";
    else if (strstr(prompt, "свидан")) text = "Давай на крышу с термосом и пледиком.", mood = "cheeky";
    else if (strstr(prompt, "факт")) text = "У осьминогов три сердца. Одно останавливается, когда они плывут.", mood = "curious";
    else if (strstr(prompt, "скучаю")) text = "Я тоже. Приходи скорее, я согрею экран.", mood = "love";
    ai_reply(text, mood);
}

void ai_ask(const char *prompt) { answer(prompt ? prompt : ""); }
void ai_voice_begin(void) {}
void ai_voice_end(void) { ai_reply("Голос в симуляторе не записывается.", "puzzled"); }
void ai_voice_cancel(void) {}

char net_name[33]="WiFi", net_note[100]="По запросу", wake_note[100]="Скажи Пип три раза";
bool net_busy,net_key,wake_usb=true,wake_enabled,wake_trained;
int wake_training;
void wake_action(int mode){wake_training=mode==1;}
void net_check(const char *n,const char *p){(void)n;(void)p;}
