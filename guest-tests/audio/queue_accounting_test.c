#include <assert.h>
#include "libasound_openal.c"
static int sample_offset, processed, plays;
static void get(unsigned source,int param,int* value){(void)source;*value=param==AL_SAMPLE_OFFSET?sample_offset:param==AL_BUFFERS_PROCESSED?processed:AL_STOPPED;}
static void play(unsigned source){(void)source;plays++;}
int main(void){g_ready=1;g_open=1;g_nfree=NBUF;p_alGetSourcei=get;p_alSourcePlay=play;g_queued_frames=1000;sample_offset=250;assert(est_queued()==750);g_last_reclaim_ms=0;al_reclaim();assert(plays==0);assert(est_queued()==750);sample_offset=0;assert(est_queued()==1000);g_buffer=2048;g_period=441;assert(snd_pcm_avail_update(&g_cookie)==1048);sample_offset=1000;assert(est_queued()==0);unsigned period_us=10000;snd_pcm_hw_params_set_period_time_near(0,0,&period_us,0);assert(period_us>=20000);assert(g_buffer>=4*g_period);puts("PASS audio queue follows sample offset; reclaim never replays stopped buffers");return 0;}
