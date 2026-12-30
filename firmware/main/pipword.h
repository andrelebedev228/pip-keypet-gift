#pragma once
#include <math.h>
#include <stdint.h>
#include <stdbool.h>
#include <string.h>
#ifdef ESP_PLATFORM
#include "esp_attr.h"
#define WORD_SCRATCH EXT_RAM_BSS_ATTR
#else
#define WORD_SCRATCH
#endif
/* Short isolated word: 20 ms frames, warped log spectral envelopes.
   A template contains only normalized spectral features, never PCM. */
enum { BANDS=12, FRAMES=38 };
typedef struct { int8_t v[BANDS]; } feature_t;
typedef struct { int n; feature_t f[FRAMES]; } sample_t;
typedef struct {
    sample_t word;
    int tail,skip,over;
    float noise;
} detector_t;
static float word_window[320] WORD_SCRATCH;
static float word_coef[BANDS][4] WORD_SCRATCH;
static bool word_ready;
static float word_level(const int16_t *pcm)
{
    float sum=0,sq=0;
    for(int i=0;i<320;i++){float v=pcm[i];sum+=v;sq+=v*v;}
    return sqrtf(fmaxf(0,(sq-sum*sum/320)/320));
}
static void extract(feature_t *f,const int16_t *pcm)
{
    static const int hz[BANDS+1]={160,340,500,700,930,1200,1550,1950,2400,3000,3800,4900,6800};
    if(!word_ready){
        for(int i=0;i<320;i++)word_window[i]=.54f-.46f*cosf(.0196965f*i);
        for(int b=0;b<BANDS;b++)for(int k=0;k<4;k++)
            word_coef[b][k]=2*cosf(.00039269908f*(hz[b]+(hz[b+1]-hz[b])*(k+.5f)*.25f));
        word_ready=true;
    }
    static float x[320];
    for(int i=1;i<320;i++)x[i]=word_window[i]*(pcm[i]-.95f*pcm[i-1]);
    float v[BANDS],avg=0,norm=0;
    for(int b=0;b<BANDS;b++){
        float energy=1;
        for(int k=0;k<4;k++){
            float a=0,d=0,c=word_coef[b][k];
            for(int j=0;j<320;j++){float z=x[j]+c*a-d;d=a;a=z;}
            energy+=a*a+d*d-c*a*d;
        }
        v[b]=logf(fmaxf(energy,1));
        avg+=v[b]/BANDS;
    }
    for(int b=0;b<BANDS;b++){v[b]-=avg;norm+=v[b]*v[b];}
    float scale=100/sqrtf(norm+.01f);
    for(int b=0;b<BANDS;b++) f->v[b]=(int8_t)roundf(v[b]*scale);
}
/* 1 = complete word, -1 = implausible duration, 0 = gathering. */
static int gather(detector_t *d,const int16_t *pcm,float rms)
{
    if(!d->noise)d->noise=50;
    if(d->skip){d->skip--;return 0;}
    bool loud=rms>fmaxf(100,d->noise*(d->word.n?2.1f:3.3f));
    if(!d->word.n && !loud){
        d->noise+=.07f*(rms-d->noise);
        return 0;
    }
    if(loud)d->tail=0;else d->tail++;
    if(d->tail>=7){
        d->word.n-=6;
        return d->word.n>=6 && !d->over?1:-1;
    }
    if(d->word.n<FRAMES)extract(&d->word.f[d->word.n++],pcm);
    else d->over=1;
    return 0;
}
static float distance_word(const sample_t *a,const sample_t *b)
{
    if(a->n<6||b->n<6||a->n>FRAMES||b->n>FRAMES||a->n>2*b->n||b->n>2*a->n)return 2;
    float row[2][FRAMES+1];
    for(int j=1;j<=b->n;j++)row[0][j]=1000;
    row[0][0]=0;
    for(int i=1;i<=a->n;i++){
        float *prev=row[(i-1)%2],*cur=row[i%2];
        cur[0]=1000;
        for(int j=1;j<=b->n;j++){
            int dot=0;
            for(int k=0;k<BANDS;k++)dot+=a->f[i-1].v[k]*b->f[j-1].v[k];
            float loss=fmaxf(0,1-dot*.0001f);
            cur[j]=fminf(prev[j-1]+2*loss,fminf(prev[j],cur[j-1])+loss+.09f);
        }
    }
    return row[a->n%2][b->n]/(a->n+b->n);
}
