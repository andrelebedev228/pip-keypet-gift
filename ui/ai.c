#include "ai.h"
#ifdef ESP_PLATFORM
#include "esp_attr.h"
#else
#define EXT_RAM_BSS_ATTR
#endif
#include "pip.h"
#include "theme.h"
#include "voice.h"
#include <stdio.h>
#include <string.h>

/* The conversation lives on the face. Only the UI task touches these widgets. */
enum { IDLE, LISTEN, WAIT, TYPE, PAGE, READ };
static struct {
    lv_obj_t *out, *bar[7];
    int state, mood, count;
    uint32_t since, delay;
    char text[1024], page[512];
    size_t pos, used;
} a EXT_RAM_BSS_ATTR;

bool ai_present(void) { return a.state != IDLE; }
bool ai_listening(void) { return a.state == LISTEN; }
bool ai_pending(void) { return a.state == LISTEN || a.state == WAIT; }
int ai_expression(void) { return a.mood; }

static void state(int mode, uint32_t delay)
{
    a.state=mode; a.since=lv_tick_get(); a.delay=delay;
    lv_obj_set_flag(a.out,LV_OBJ_FLAG_HIDDEN,mode==IDLE);
    for(int i=0;i<7;i++) lv_obj_set_flag(a.bar[i],LV_OBJ_FLAG_HIDDEN,mode!=LISTEN && mode!=WAIT);
}

static volatile unsigned level;
void ai_meter(unsigned peak) { level=peak; }
static void tick(lv_timer_t *timer)
{
    (void)timer;
    if(!ai_present()) return;
    uint32_t elapsed=lv_tick_elaps(a.since);
    if(ai_pending()){
        for(int i=0;i<7;i++){
            int phase=(elapsed/70+2*i)%10;
            int h=6+(phase<5?phase:10-phase)*(ai_listening()?6:2);
            if (ai_listening()) {
                unsigned v=level;
                h=5+(h*(int)(v>3600?3600:v))/3600+phase;
            }
            lv_obj_set_height(a.bar[i],h);
            lv_obj_align(a.bar[i],LV_ALIGN_TOP_MID,(i-3)*14,226-h/2);
        }
        if(a.state==LISTEN && elapsed>=8000) ai_voice_hold_end();
        else if(a.state==WAIT && elapsed>=30000) ai_error("Сервер долго отвечает");
        return;
    }
    if(elapsed<a.delay) return;
    if(a.state==READ){state(IDLE,0);return;}
    if(a.state==PAGE){a.used=0;state(TYPE,0);}
    const char *p=a.text+a.pos;
    if(!*p){state(READ,7000);return;}
    size_t n=1;
    while((p[n]&0xc0)==0x80) n++;
    if(a.used+n>=sizeof a.page){state(PAGE,2200);return;}
    memcpy(a.page+a.used,p,n);
    a.page[a.used+n]=0;
    lv_point_t size;
    lv_text_get_size(&size,a.page,th->body,0,4,326,LV_TEXT_FLAG_NONE);
    if(size.y>134 && a.used){
        a.page[a.used]=0;
        /* Move the unfinished word to the next page. */
        char *space=strrchr(a.page,' ');
        if(space && space>a.page+30 && *p!=' '){
            a.pos-=a.used-(space+1-a.page);
            *space=0;
            lv_label_set_text(a.out,a.page);
        }
        while(a.text[a.pos]==' ') a.pos++;
        state(PAGE,2300);return;
    }
    a.used+=n; a.pos+=n;
    lv_label_set_text(a.out,a.page);
    if(*p!=' ' && (++a.count%3)==1 && pip_feature_on(PIP_F_VOICE) && !voice_busy()
        && lv_obj_get_screen(a.out)==lv_screen_active()) voice_say(VOICE_TICK);
    a.since=lv_tick_get();
    a.delay=strchr(".?!,",*p)?170:36;
}

void ai_attach(lv_obj_t *scr)
{
    a.out=th_text(scr,th->body,0xe0fbff,"");
    lv_obj_set_width(a.out,326);
    lv_obj_set_style_text_letter_space(a.out,0,0);
    lv_obj_set_style_text_line_space(a.out,4,0);
    lv_obj_align(a.out,LV_ALIGN_TOP_MID,0,235);
    for(int i=0;i<7;i++){
        lv_obj_t *b=a.bar[i]=lv_obj_create(scr);
        lv_obj_remove_style_all(b);
        lv_obj_set_size(b,7,8);
        lv_obj_set_style_radius(b,4,0);
        lv_obj_set_style_bg_color(b,lv_color_hex(0x74e7f2),0);
        lv_obj_set_style_bg_opa(b,LV_OPA_COVER,0);
        lv_obj_remove_flag(b,LV_OBJ_FLAG_CLICKABLE);
    }
    state(IDLE,0);
    lv_timer_create(tick,40,NULL);
}

void ai_voice_hold_begin(void)
{
    if(ai_pending()) return;
    pip_wake();
    level=0;
    a.mood=PIP_CURIOUS;
    lv_obj_align(a.out,LV_ALIGN_TOP_MID,0,270);
    lv_label_set_text(a.out,"Слушаю...");
    state(LISTEN,0);
    ai_voice_begin();
}
void ai_voice_hold_end(void)
{
    if(!ai_listening()) return;
    a.mood=PIP_PUZZLED;
    lv_label_set_text(a.out,"Думаю...");
    state(WAIT,0);
    ai_voice_end();
}
void ai_reply(const char *text, const char *mood)
{
    pip_wake();
    int m=mood?pip_find_mood(mood):-1;
    a.mood=m>=0?m:PIP_CONTENT;
    snprintf(a.text,sizeof a.text,"%s",text && *text?text:"Я здесь!");
    size_t len=strlen(a.text);
    if(len==sizeof a.text-1){
        while(len && (a.text[len-1]&0xc0)==0x80) len--;
        if(len) a.text[len-1]=0;
    }
    lv_obj_set_style_text_font(a.out,th->body,0);
    a.used=a.pos=a.count=0;
    lv_obj_align(a.out,LV_ALIGN_TOP_MID,0,235);
    lv_label_set_text(a.out,"");
    state(TYPE,0);
}
void ai_error(const char *why)
{
    ai_reply(why && *why?why:"Не расслышал. Повтори?","puzzled");
}
