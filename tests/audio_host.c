// Exercise the Android OpenSL vtables with independently supplied PCM.
#include <assert.h>
#include <stdio.h>
#include <stdarg.h>
#include <stdatomic.h>
#include "../vendor/vln-audio/opensles.c"
void nxPrepareAudioCallback(void){}
void nxOpenSlLog(const char* fmt,...){va_list a;va_start(a,fmt);vprintf(fmt,a);va_end(a);}
static _Atomic int done;
static void consumed(void* self,void* context){(void)self;(void)context;atomic_fetch_add(&done,1);}
int main(void){
    void *obj=0,*engine=0,*mix=0,*player=0,*play=0,*queue=0;
    assert(!slCreateEngine(&obj,0,NULL,0,NULL,NULL));
    assert(!(*(SLObjectItf_**)obj)->Realize(obj,0));
    assert(!(*(SLObjectItf_**)obj)->GetInterface(obj,SL_IID_ENGINE,&engine));
    assert(!(*(SLEngineItf_**)engine)->CreateOutputMix(engine,&mix,0,NULL,NULL));
    SLDataFormat_PCM pcm={2,2,48000000,16,16,3,2};SLDataLocator_BufferQueue loc={2,2};SLDataSource src={&loc,&pcm};
    assert(!(*(SLEngineItf_**)engine)->CreateAudioPlayer(engine,&player,&src,NULL,0,NULL,NULL));
    assert(!(*(SLObjectItf_**)player)->Realize(player,0));
    assert(!(*(SLObjectItf_**)player)->GetInterface(player,SL_IID_PLAY,&play));
    assert(!(*(SLObjectItf_**)player)->GetInterface(player,SL_IID_ANDROIDSIMPLEBUFFERQUEUE,&queue));
    assert(!(*(SLBufferQueueItf_**)queue)->RegisterCallback(queue,consumed,NULL));
    static int16_t samples[1024];for(int i=0;i<1024;i++)samples[i]=i%48<24?1000:-1000;
    assert(!(*(SLBufferQueueItf_**)queue)->Enqueue(queue,samples,sizeof(samples)));
    assert(!(*(SLPlayItf_**)play)->SetPlayState(play,3));
    for(unsigned i=0;i<200 && !atomic_load(&done);i++)SDL_Delay(10);
    assert(atomic_load(&done)>=1);
    (*(SLObjectItf_**)player)->Destroy(player);(*(SLObjectItf_**)mix)->Destroy(mix);(*(SLObjectItf_**)obj)->Destroy(obj);
    opensles_shutdown();SDL_Quit();puts("PASS OpenSL -> SDL dummy PCM, completion callback");return 0;
}
