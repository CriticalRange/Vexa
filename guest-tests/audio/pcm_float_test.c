/* Run on Android with the production bridge and a recording OpenAL sink. */
#include "libasound_openal.c"
#include <assert.h>
static const void* seen_data;
static int seen_bytes, seen_format, queued_calls, force_error, pending_error;
static void record_buffer(unsigned id,int format,const void* data,int bytes,int rate) {
  (void)id;(void)rate;seen_data=data;seen_bytes=bytes;seen_format=format;
  pending_error=force_error;
}
static void record_queue(unsigned source,int count,const unsigned* ids) {
  (void)source;(void)count;(void)ids;++queued_calls;
}
static void get_integer(unsigned source,int param,int* out) {
  (void)source;*out=param==AL_SOURCE_STATE?AL_PLAYING:0;
}
static int get_error(void) {int result=pending_error;pending_error=0;return result;}
int main(void) {
  float samples[]={0.123456789f,-0.87654321f,1.25f,-1.25f};
  float original[4];memcpy(original,samples,sizeof(samples));
  g_ready=g_open=1;g_nfree=NBUF;g_float32=1;
  for(int i=0;i<NBUF;++i)g_free[i]=g_bufs[i]=i+1;
  p_alBufferData=record_buffer;p_alSourceQueueBuffers=record_queue;
  p_alGetSourcei=get_integer;p_alGetError=get_error;
  assert(snd_pcm_hw_params_set_format(0,0,14)==0);
  assert(snd_pcm_writei(&g_cookie,samples,2)==2);
  assert(seen_data==samples && seen_bytes==16 && seen_format==AL_FORMAT_STEREO_FLOAT32);
  assert(memcmp(samples,original,sizeof(samples))==0 && queued_calls==1);
  assert(snd_pcm_frames_to_bytes(0,17)==136 && snd_pcm_bytes_to_frames(0,136)==17);
  assert(snd_pcm_hw_params_set_channels(0,0,1)==0);
  assert(snd_pcm_writei(&g_cookie,samples,4)==4 && seen_format==AL_FORMAT_MONO_FLOAT32 && seen_bytes==16);
  unsigned char silence[20];memset(silence,0x7f,sizeof(silence));
  assert(snd_pcm_format_set_silence(14,silence,4)==0);
  for(int i=0;i<16;++i)assert(!silence[i]);assert(silence[16]==0x7f);
  const int pool=g_nfree, queued=queued_calls;force_error=0xa003;
  assert(snd_pcm_writei(&g_cookie,samples,4)==-EIO && g_nfree==pool && queued_calls==queued);
  force_error=0;
  assert(snd_pcm_hw_params_set_channels(0,0,2)==0);
  assert(snd_pcm_hw_params_set_format(0,0,2)==0);
  int16_t pcm16[]={123,-456};
  assert(snd_pcm_writei(&g_cookie,pcm16,1)==1 && seen_data==pcm16 && seen_bytes==4 && seen_format==AL_FORMAT_STEREO16);
  assert(snd_pcm_frames_to_bytes(0,17)==68 && snd_pcm_bytes_to_frames(0,68)==17);
  g_float32=0;
  assert(snd_pcm_hw_params_set_format(0,0,14)==-EINVAL);
  assert(!snd_pcm_format_mask_test(0,14) && snd_pcm_format_mask_test(0,2));
  assert(snd_pcm_writei(&g_cookie,pcm16,~0ul)==-EINVAL);
  puts("PASS: native float32 data preserved, mono/stereo, no conversion, S16, silence, capability and upload failure");
}
