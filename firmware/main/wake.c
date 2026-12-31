#include <stdio.h>
#include "ai.h"
#include "board.h"
#include "pip.h"
#include "shell.h"
#include "voice.h"
#include "nvs.h"
#include "esp_attr.h"
#include "pipword.h"

/* Generic spectral profiles of the word Пип at three speaking rates.
   Personal enrolment replaces them with on-device features. */
static const sample_t initial[3]={
{14,{{{17,2,-31,-47,-49,-17,7,36,43,20,18,1,}},{{53,38,0,-20,-23,-43,-32,-3,37,3,10,-20,}},{{44,37,0,-21,-21,-44,-34,-20,22,27,27,-17,}},{{45,39,2,-22,-26,-40,-30,-26,37,-10,24,7,}},{{51,46,8,-18,-30,-40,-37,-6,22,18,-1,-14,}},{{57,49,21,-9,-15,-23,-26,-19,20,-17,-3,-36,}},{{65,43,30,1,2,-14,-12,-24,-19,-22,-24,-25,}},{{72,40,26,0,-7,-14,-25,-21,-21,-14,-11,-24,}},{{74,46,12,-2,-15,-22,-8,-14,-24,-21,-11,-15,}},{{6,83,17,7,7,-6,-10,-22,-15,-38,-12,-16,}},{{-70,6,2,-9,35,47,24,6,-28,2,-7,-8,}},{{-50,-23,-24,11,41,62,15,6,-6,-16,-17,1,}},{{-64,-12,0,11,54,43,-2,8,-20,0,0,-18,}},{{-69,-17,-4,19,37,49,8,5,-15,-5,11,-18,}},}},
{13,{{{25,6,-29,-43,-53,-22,11,33,40,10,19,2,}},{{52,41,0,-21,-19,-46,-32,2,33,1,12,-23,}},{{42,37,-2,-25,-22,-42,-32,-25,21,24,34,-9,}},{{41,35,-2,-19,-25,-44,-39,-23,35,13,27,0,}},{{53,48,11,-15,-23,-34,-32,-19,29,-7,10,-21,}},{{59,44,28,2,-5,-6,-6,-13,-7,-36,-17,-44,}},{{69,43,28,2,-12,-16,-18,-21,-20,-18,-16,-22,}},{{76,39,19,0,-14,-17,-26,-15,-13,-21,-11,-16,}},{{33,60,23,16,5,-25,-32,-50,-8,-8,-5,-9,}},{{-63,-25,-5,12,41,48,27,2,-10,-19,-2,-5,}},{{-47,-10,-11,29,54,44,14,3,-12,-29,-23,-11,}},{{-63,-34,-5,-4,42,49,2,10,2,10,9,-17,}},{{-67,-25,-2,11,38,49,23,6,-7,-6,-2,-18,}},}},
{11,{{{37,11,-27,-44,-43,-23,-15,32,36,31,4,2,}},{{47,38,0,-22,-21,-47,-40,-6,26,20,17,-13,}},{{45,40,-2,-21,-24,-40,-30,-29,33,-1,30,0,}},{{51,46,5,-17,-27,-39,-37,-7,22,9,16,-21,}},{{60,49,25,1,-5,-13,-19,-11,-3,-20,-22,-43,}},{{68,41,31,-4,-3,-8,-17,-19,-19,-23,-25,-21,}},{{74,37,26,-11,-17,-33,-13,-11,-16,-9,-15,-13,}},{{33,55,25,-1,2,-19,-39,-58,-4,0,1,3,}},{{-56,-19,2,29,51,41,9,2,-15,-30,-4,-10,}},{{-65,-19,-5,17,44,51,2,6,-9,-9,4,-18,}},{{-60,-16,-11,24,43,44,16,13,-13,-5,-4,-32,}},}},
};
static EXT_RAM_BSS_ATTR sample_t personal[3], candidates[3];
static EXT_RAM_BSS_ATTR detector_t detector;
static bool custom,save_samples,save_switch,auto_rec;
static unsigned cooldown,frames,spoken,silent,arm,epoch;
static float floor_rms;
bool wake_usb,wake_enabled=true,wake_trained;
int wake_training;
char wake_note[100]="Скажи Пип и подожди";
static void note(const char *text){snprintf(wake_note,sizeof wake_note,"%s",text);}

void wake_init(void)
{
    nvs_handle_t h;
    if(nvs_open("keypet",NVS_READONLY,&h)!=ESP_OK)return;
    size_t sz=sizeof personal;
    custom=nvs_get_blob(h,"word1",personal,&sz)==ESP_OK && sz==sizeof personal;
    for(int i=0;i<3;i++)if(personal[i].n<8||personal[i].n>20)custom=false; /* a short word, not a noise burst */
    uint8_t on=1;
    if(nvs_get_u8(h,"listen",&on)==ESP_OK)wake_enabled=!!on;
    wake_trained=custom;
    if(custom)note("Личный голос");
    nvs_close(h);
}

/* UI lock held. The sensor task has an internal stack safe for NVS writes. */
void wake_power(bool usb)
{
    if(usb!=wake_usb){
        wake_usb=usb;epoch++;
        if(!usb && wake_training)wake_action(0);
        if(!usb && auto_rec){
            auto_rec=false;
            ai_voice_cancel();
            ai_error("Зарядка отключена");
        }
    }
    if(!save_samples&&!save_switch)return;
    nvs_handle_t h;
    bool ok=nvs_open("keypet",NVS_READWRITE,&h)==ESP_OK;
    if(ok){
        if(save_samples)ok=nvs_set_blob(h,"word1",personal,sizeof personal)==ESP_OK;
        if(ok)ok=nvs_set_u8(h,"listen",wake_enabled)==ESP_OK && nvs_commit(h)==ESP_OK;
        nvs_close(h);
    }
    if(!ok)note("Ошибка сохранения");
    save_samples=save_switch=false;
}

void wake_set_enabled(bool on)
{
    if (wake_enabled != on) wake_enabled = on, save_switch = true;
}

void wake_action(int mode)
{
    epoch++;
    if(mode==0){wake_training=0;note(custom?"Личный голос":"Скажи Пип и подожди");}
    if(mode==1 && wake_usb){
        wake_training=1;arm=lv_tick_get();
        note("Скажи Пип один раз  1/3");
    }
    if(mode==2 && !wake_training){
        wake_enabled=!wake_enabled;save_switch=true;
        note(wake_enabled?"Скажи Пип и подожди":"Только кнопка");
    }
}

bool wake_wanted(void)
{
    return wake_usb && (wake_training || (wake_enabled && !pip_eco_on() &&
           pip_display_on() && !strcmp(shell_where(),"pip") && !ai_present()));
}

/* One caller, the microphone task. DSP outside the LVGL mutex. */
void wake_feed(const int16_t *pcm)
{
    static unsigned seen;
    float rms=word_level(pcm);
    ui_lock();
    if(seen!=epoch){
        memset(&detector,0,sizeof detector);
        detector.skip=20;
        seen=epoch;
    }
    if(wake_training && lv_tick_elaps(arm)>30000){
        wake_training=0;note("Время вышло. Повтори");
    }
    bool wanted=wake_wanted() && !voice_busy() && !ai_recording();
    ui_unlock();
    if(!wanted||cooldown){
        if(cooldown)cooldown--;
        detector.word.n=detector.over=detector.tail=0;
        detector.skip=10;
        return;
    }
    int result=gather(&detector,pcm,rms);
    if(!result)return;
    ui_lock();
    if(seen==epoch && wake_wanted() && !voice_busy()){
        sample_t *w=&detector.word;
        if(wake_training){
            int n=wake_training-1;
            if(result<0 || (n && distance_word(w,candidates)>.44f)){
                note("Повтори короче: Пип");
            }else{
                candidates[n]=*w;
                if(++wake_training==4){
                    memcpy(personal,candidates,sizeof personal);
                    wake_training=0;custom=save_samples=wake_enabled=true;
                    note("Готово! Вернись к Пипу");
                }else snprintf(wake_note,sizeof wake_note,"Ещё раз: Пип  %d/3",wake_training);
            }
            arm=lv_tick_get();
            cooldown=35;
        }else if(result>0){
            int votes=0;
            const sample_t *refs=custom?personal:initial;
            float lim=custom?.25f:.24f, best=9;
            for(int i=0;i<3;i++){ float d=distance_word(w,refs+i); if(d<lim)votes++; if(d<best)best=d; }
            if(w->n>=8 && w->n<=22 && votes>=2){
                cooldown=70;
                if(!net_key || !*net_name) ai_reply("Я здесь! Для вопросов настрой WiFi и ключ ИИ.","happy");
                else{
                    floor_rms=fmaxf(detector.noise*2.7f,120);
                    frames=spoken=silent=0;
                    ai_voice_hold_begin();
                    auto_rec=ai_recording();
                }
            }
        }
    }
    ui_unlock();
    detector.word.n=detector.over=detector.tail=0;
}

/* Only audio after the wake word can reach recognition. A silent timeout
   cancels locally. Manual hold-to-talk remains independent of USB. */
void wake_record(const int16_t *pcm,int n)
{
    ui_lock();
    if(!auto_rec){ai_record_feed(pcm,n);ui_unlock();return;}
    if(!wake_usb || !ai_listening() || strcmp(shell_where(),"pip")){
        auto_rec=false;ai_voice_cancel();ai_error("Запись остановлена");
    }else{
        frames++;
        if(word_level(pcm)>floor_rms){spoken++;silent=0;}else silent++;
        ai_record_feed(pcm,n);
        if((frames>=180 && spoken<10)||frames>=370||(spoken>=10 && silent>=48)){
            auto_rec=false;
            if(spoken<10){ai_voice_cancel();ai_reply("Я слушаю. Позови ещё раз.","curious");}
            else ai_voice_hold_end();
        }
    }
    ui_unlock();
}
