/* Guest libasound.so.2 for Godot's ALSA driver.
   The loader dlsyms the whole asoundlib surface; playback calls feed OpenAL.
   libopenal.so.1 is the FEX guest thunk, which plays on host OpenSL. */
#define _GNU_SOURCE
#include <dlfcn.h>
#include <errno.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <sys/syscall.h>
#include <unistd.h>
#include <limits.h>

#define AL_FORMAT_MONO16 0x1101
#define AL_FORMAT_STEREO16 0x1103
#define AL_FORMAT_MONO_FLOAT32 0x10010
#define AL_FORMAT_STEREO_FLOAT32 0x10011
#define AL_SOURCE_STATE 0x1010
#define AL_PLAYING 0x1012
#define AL_PAUSED 0x1013
#define AL_STOPPED 0x1014
#define AL_BUFFERS_QUEUED 0x1015
#define AL_BUFFERS_PROCESSED 0x1016
#define AL_VENDOR 0xB001
#define AL_VERSION 0xB002
#define AL_RENDERER 0xB003
#define NBUF 64
#define AL_SAMPLE_OFFSET 0x1025

typedef void* (*alc_open_fn)(const char*);
typedef void* (*alc_create_fn)(void*, const int*);
typedef char (*alc_make_fn)(void*);
typedef void* (*alc_current_fn)(void);
typedef const char* (*alc_string_fn)(void*, int);
typedef void (*al_gen_fn)(int, unsigned*);
typedef void (*al_bufdata_fn)(unsigned, int, const void*, int, int);
typedef void (*al_queue_fn)(unsigned, int, const unsigned*);
typedef void (*al_unqueue_fn)(unsigned, int, unsigned*);
typedef void (*al_play_fn)(unsigned);
typedef void (*al_stop_fn)(unsigned);
typedef void (*al_pause_fn)(unsigned);
typedef void (*al_geti_fn)(unsigned, int, int*);
typedef const char* (*al_string_fn)(int);
typedef int (*al_error_fn)(void);
typedef char (*al_extension_fn)(const char*);

static alc_open_fn p_alcOpenDevice;
static alc_create_fn p_alcCreateContext;
static alc_make_fn p_alcMakeContextCurrent;
static alc_current_fn p_alcGetCurrentContext;
static alc_string_fn p_alcGetString;
static al_gen_fn p_alGenSources;
static al_gen_fn p_alGenBuffers;
static al_bufdata_fn p_alBufferData;
static al_queue_fn p_alSourceQueueBuffers;
static al_unqueue_fn p_alSourceUnqueueBuffers;
static al_play_fn p_alSourcePlay;
static al_stop_fn p_alSourceStop;
static al_pause_fn p_alSourcePause;
static al_geti_fn p_alGetSourcei;
static al_string_fn p_alGetString;
static al_error_fn p_alGetError;
static al_extension_fn p_alIsExtensionPresent;

static void* g_al;
static void* g_device;
static void* g_context;
static unsigned g_source;
static unsigned g_bufs[NBUF];
static unsigned g_free[NBUF];
static unsigned g_buf_frames[NBUF];
static int g_nfree;
static int g_ready;
static int g_open;
static int g_writes;
static unsigned g_rate = 44100;
static unsigned g_channels = 2;
static int g_format = 2; /* S16_LE; FLOAT_LE is 14. */
static int g_float32;
static unsigned long g_period = 1024;
static unsigned long g_buffer = 2048;
static unsigned long g_queued_frames;
static unsigned long g_written_frames;
static unsigned long g_start_ms;
static unsigned long g_last_reclaim_ms;
static int g_cookie;
static int g_nonblock;
static int g_restarts;

static unsigned long now_ms(void) {
  struct timespec ts;
  clock_gettime(CLOCK_MONOTONIC, &ts);
  return (unsigned long)ts.tv_sec * 1000ul + (unsigned long)ts.tv_nsec / 1000000ul;
}

/* OpenAL owns the playback clock. Wall-clock extrapolation counted time while
   the source was stopped and lost the offset whenever buffers were reclaimed. */
static void al_current(void);
static unsigned long est_queued(void) {
  int offset = 0;
  if (!g_ready) return 0;
  al_current();
  p_alGetSourcei(g_source, AL_SAMPLE_OFFSET, &offset);
  return offset > 0 ? ((unsigned long)offset >= g_queued_frames ? 0
      : g_queued_frames - (unsigned long)offset) : g_queued_frames;
}

static int al_sym(void** dst, const char* name) {
  *dst = dlsym(g_al, name);
  if (*dst) {
    return 1;
  }
  fprintf(stderr, "[VEXA][ALSA] missing %s\n", name);
  return 0;
}

static int al_init(void) {
  if (g_ready) {
    return 1;
  }
  /* By full path, so that this is always the thunk. The bare soname resolves to
     the copy a game ships and has already loaded; that OpenAL Soft plays through
     this very library, and the two would call each other until the stack ends. */
#ifdef __x86_64__
  g_al = dlopen("/usr/lib/x86_64-linux-gnu/libopenal.so.1", RTLD_NOW);
#else
  g_al = dlopen("/usr/lib/i386-linux-gnu/libopenal.so.1", RTLD_NOW);
#endif
  if (!g_al) {
    fprintf(stderr, "[VEXA][ALSA] dlopen libopenal.so.1: %s\n", dlerror());
    return 0;
  }
  if (!al_sym((void**)&p_alcOpenDevice, "alcOpenDevice") ||
      !al_sym((void**)&p_alcCreateContext, "alcCreateContext") ||
      !al_sym((void**)&p_alcMakeContextCurrent, "alcMakeContextCurrent") ||
      !al_sym((void**)&p_alcGetCurrentContext, "alcGetCurrentContext") ||
      !al_sym((void**)&p_alcGetString, "alcGetString") ||
      !al_sym((void**)&p_alGenSources, "alGenSources") ||
      !al_sym((void**)&p_alGenBuffers, "alGenBuffers") ||
      !al_sym((void**)&p_alBufferData, "alBufferData") ||
      !al_sym((void**)&p_alSourceQueueBuffers, "alSourceQueueBuffers") ||
      !al_sym((void**)&p_alSourceUnqueueBuffers, "alSourceUnqueueBuffers") ||
      !al_sym((void**)&p_alSourcePlay, "alSourcePlay") ||
      !al_sym((void**)&p_alSourceStop, "alSourceStop") ||
      !al_sym((void**)&p_alSourcePause, "alSourcePause") ||
      !al_sym((void**)&p_alGetSourcei, "alGetSourcei") ||
      !al_sym((void**)&p_alGetString, "alGetString") ||
      !al_sym((void**)&p_alGetError, "alGetError") ||
      !al_sym((void**)&p_alIsExtensionPresent, "alIsExtensionPresent")) {
    return 0;
  }
  g_device = p_alcOpenDevice(NULL);
  if (!g_device) {
    fprintf(stderr, "[VEXA][ALSA] alcOpenDevice failed\n");
    return 0;
  }
  g_context = p_alcCreateContext(g_device, NULL);
  if (!g_context || !p_alcMakeContextCurrent(g_context)) {
    fprintf(stderr, "[VEXA][ALSA] alcCreateContext failed\n");
    return 0;
  }
  g_float32 = p_alIsExtensionPresent("AL_EXT_FLOAT32") != 0;
  fprintf(stderr, "[VEXA][ALSA] native float32=%d (no PCM conversion)\n", g_float32);
  p_alGenSources(1, &g_source);
  p_alGenBuffers(NBUF, g_bufs);
  g_nfree = NBUF;
  for (int i = 0; i < NBUF; i++) {
    g_free[i] = g_bufs[i];
  }
  fprintf(stderr, "[VEXA][ALSA] openal %s / %s / %s\n",
          p_alGetString(AL_VENDOR) ? p_alGetString(AL_VENDOR) : "?",
          p_alGetString(AL_RENDERER) ? p_alGetString(AL_RENDERER) : "?",
          p_alGetString(AL_VERSION) ? p_alGetString(AL_VERSION) : "?");
  g_ready = 1;
  return 1;
}

static void al_current(void) {
  if (g_context && p_alcGetCurrentContext() != g_context) {
    p_alcMakeContextCurrent(g_context);
  }
}

static void al_reclaim(void) {
  int processed = 0;
  unsigned long now = now_ms();
  if (g_nfree > 0 && now - g_last_reclaim_ms < 2) {
    return;
  }
  g_last_reclaim_ms = now;
  al_current();
  p_alGetSourcei(g_source, AL_BUFFERS_PROCESSED, &processed);
  while (processed > 0 && g_nfree < NBUF) {
    unsigned id = 0;
    p_alSourceUnqueueBuffers(g_source, 1, &id);
    for (int i = 0; i < NBUF; ++i) {
      if (g_bufs[i] == id) {
        if (g_queued_frames >= g_buf_frames[i]) {
          g_queued_frames -= g_buf_frames[i];
        } else {
          g_queued_frames = 0;
        }
        g_buf_frames[i] = 0;
        break;
      }
    }
    g_free[g_nfree++] = id;
    processed--;
  }
}

int snd_pcm_open(void** pcm, const char* name, int stream, int mode) {
  if (!pcm) {
    return -EINVAL;
  }
  /* SND_PCM_STREAM_PLAYBACK */
  if (stream != 0) {
    return -ENODEV;
  }
  if (g_open) {
    return -EBUSY;
  }
  if (!al_init()) {
    return -ENODEV;
  }
  g_open = 1;
  g_format = 2;
  g_writes = 0;
  /* SND_PCM_NONBLOCK */
  g_nonblock = mode & 1;
  /* Opt-in pacing for clients that do not retry EAGAIN: it
     retains every PCM block while the host drains its queue. */
  const char* blocking = getenv("VEXA_ALSA_BLOCKING");
  if (blocking && strcmp(blocking, "1") == 0) g_nonblock = 0;
  *pcm = &g_cookie;
  fprintf(stderr, "[VEXA][ALSA] open %s tid=%ld\n", name ? name : "(null)",
          (long)syscall(SYS_gettid));
  return 0;
}

int snd_pcm_close(void* pcm) {
  (void)pcm;
  g_open = 0;
  fprintf(stderr, "[VEXA][ALSA] close\n");
  return 0;
}

size_t snd_pcm_hw_params_sizeof(void) { return 256; }
size_t snd_pcm_sw_params_sizeof(void) { return 256; }

int snd_pcm_hw_params_malloc(void** ptr) {
  if (!ptr) return -EINVAL;
  *ptr = calloc(1, 256);
  return *ptr ? 0 : -ENOMEM;
}
int snd_pcm_hw_params_free(void* ptr) {
  free(ptr);
  return 0;
}
int snd_pcm_sw_params_malloc(void** ptr) { return snd_pcm_hw_params_malloc(ptr); }
int snd_pcm_sw_params_free(void* ptr) { return snd_pcm_hw_params_free(ptr); }

int snd_pcm_hw_params_any(void* pcm, void* params) {
  (void)pcm;
  if (params) memset(params, 0, 256);
  return 0;
}
int snd_pcm_hw_params_set_access(void* pcm, void* params, int access) {
  (void)pcm;
  (void)params;
  /* SND_PCM_ACCESS_RW_INTERLEAVED */
  return access == 3 ? 0 : -EINVAL;
}
int snd_pcm_hw_params_set_format(void* pcm, void* params, int format) {
  (void)pcm;
  (void)params;
  if (format != 2 && (format != 14 || !g_float32)) return -EINVAL;
  g_format = format;
  return 0;
}
int snd_pcm_hw_params_set_channels(void* pcm, void* params, unsigned int channels) {
  (void)pcm;
  (void)params;
  if (channels != 1 && channels != 2) return -EINVAL;
  g_channels = channels;
  return 0;
}
int snd_pcm_hw_params_set_rate(void* pcm, void* params, unsigned int rate, int dir) {
  (void)pcm;
  (void)params;
  (void)dir;
  if (rate < 8000) rate = 44100;
  g_rate = rate;
  return 0;
}
int snd_pcm_hw_params_set_rate_near(void* pcm, void* params, unsigned int* rate, int* dir) {
  (void)pcm;
  (void)params;
  (void)dir;
  if (!rate) return -EINVAL;
  if (*rate < 8000) *rate = 44100;
  g_rate = *rate;
  return 0;
}
int snd_pcm_hw_params_set_buffer_size_near(void* pcm, void* params, unsigned long* val) {
  (void)pcm;
  (void)params;
  if (!val) return -EINVAL;
  if (*val < 64) *val = 1024;
  if (*val < g_period * 4) *val = g_period * 4;
  g_buffer = *val;
  return 0;
}
int snd_pcm_hw_params_set_period_size_near(void* pcm, void* params, unsigned long* val, int* dir) {
  (void)pcm;
  (void)params;
  (void)dir;
  if (!val) return -EINVAL;
  if (*val < 64) *val = 512;
  g_period = *val;
  return 0;
}
int snd_pcm_hw_params_set_periods_near(void* pcm, void* params, unsigned int* val, int* dir) {
  (void)pcm;
  (void)params;
  (void)dir;
  if (!val) return -EINVAL;
  if (*val < 2) *val = 2;
  return 0;
}
int snd_pcm_hw_params(void* pcm, void* params) {
  (void)pcm;
  (void)params;
  fprintf(stderr, "[VEXA][ALSA] hw %u Hz %u ch period %lu buffer %lu\n", g_rate, g_channels, g_period, g_buffer);
  return 0;
}
int snd_pcm_sw_params_current(void* pcm, void* params) {
  (void)pcm;
  if (params) memset(params, 0, 256);
  return 0;
}
int snd_pcm_sw_params_set_avail_min(void* pcm, void* params, unsigned long val) {
  (void)pcm;
  (void)params;
  (void)val;
  return 0;
}
int snd_pcm_sw_params_set_start_threshold(void* pcm, void* params, unsigned long val) {
  (void)pcm;
  (void)params;
  (void)val;
  return 0;
}
int snd_pcm_sw_params(void* pcm, void* params) {
  (void)pcm;
  (void)params;
  return 0;
}

long snd_pcm_writei(void* pcm, const void* buffer, unsigned long frames) {
  int queued = 0;
  int state = 0;
  unsigned id;
  int bytes;
  if (!pcm || !g_ready || !g_open) return -ENODEV;
  if (!buffer || frames == 0) return 0;
  al_reclaim();
  al_current();
  /* Blocking-mode writes wait for room instead of bouncing EAGAIN; the guest
     retry loop burns a full core and starves the OpenSL mixer otherwise. */
  const unsigned long wait_started = now_ms();
  for (; g_nfree == 0;) {
    al_reclaim();
    if (g_nfree > 0) {
      break;
    }
    if (g_nonblock) {
      static int eagain;
      if ((eagain++ & 15) == 0) {
        fprintf(stderr, "[VEXA][ALSA] EAGAIN n=%d qf=%lu\n", eagain, g_queued_frames);
      }
      return -EAGAIN;
    }
    /* Blocking mode must not turn ordinary host mixer latency into EAGAIN.
       Only fail if playback makes no progress for a full second. */
    if (now_ms() - wait_started >= 1000) return -EPIPE;
    struct timespec ts = { 0, 2000000L };
    nanosleep(&ts, NULL);
  }
  const unsigned sample_bytes = g_format == 14 ? 4 : 2;
  if (frames > INT_MAX / (g_channels * sample_bytes)) return -EINVAL;
  bytes = (int)(frames * g_channels * sample_bytes);
  const int al_format = g_format == 14
      ? (g_channels == 1 ? AL_FORMAT_MONO_FLOAT32 : AL_FORMAT_STEREO_FLOAT32)
      : (g_channels == 1 ? AL_FORMAT_MONO16 : AL_FORMAT_STEREO16);
  id = g_free[--g_nfree];
  p_alBufferData(id, al_format, buffer, bytes, (int)g_rate);
  const int upload_error = p_alGetError();
  if (upload_error) {
    g_free[g_nfree++] = id;
    fprintf(stderr, "[VEXA][ALSA] upload format=%x bytes=%d error=%x\n", al_format, bytes, upload_error);
    return -EIO;
  }
  for (int i = 0; i < NBUF; ++i) {
    if (g_bufs[i] == id) {
      g_buf_frames[i] = (unsigned)frames;
      break;
    }
  }
  g_queued_frames += frames;
  g_written_frames += frames;
  if (!g_start_ms) {
    g_start_ms = now_ms();
  }
  p_alSourceQueueBuffers(g_source, 1, &id);
  p_alGetSourcei(g_source, AL_SOURCE_STATE, &state);
  if (state != AL_PLAYING && g_queued_frames >= g_period * 2) {
    static int restarts;
    if ((restarts++ & 7) == 0) {
      fprintf(stderr, "[VEXA][ALSA] restart src n=%d state=%x qf=%lu\n",
              restarts, state, g_queued_frames);
    }
    p_alSourcePlay(g_source);
  }
  p_alGetSourcei(g_source, AL_BUFFERS_QUEUED, &queued);
  static int alsa_verbose = -1;
  if (alsa_verbose < 0) {
    const char* v = getenv("VEXA_ALSA_VERBOSE");
    alsa_verbose = (v && v[0] && v[0] != '0') ? 1 : 0;
  }
  if (alsa_verbose && (g_writes++ & 63) == 0) {
    unsigned long elapsed = now_ms() - g_start_ms;
    unsigned long expected = elapsed * g_rate / 1000ul;
    fprintf(stderr, "[VEXA][ALSA] write n=%d %lu f queued %d qf=%lu feed=%lu need=%lu err %d tid=%ld\n",
            g_writes, frames, queued, g_queued_frames, g_written_frames, expected,
            p_alGetError ? p_alGetError() : 0, (long)syscall(SYS_gettid));
  }
  return (long)frames;
}

int snd_pcm_recover(void* pcm, int err, int silent) {
  (void)pcm;
  (void)silent;
  if (err == -EPIPE || err == -ESTRPIPE) return 0;
  return err;
}

/* SND_PCM_STATE_*: PREPARED=2, RUNNING=3, PAUSED=6, DISCONNECTED=-3 */
static int al_state(void) {
  int state = 0;
  if (!g_ready) {
    return 0;
  }
  al_current();
  p_alGetSourcei(g_source, AL_SOURCE_STATE, &state);
  return state;
}

long snd_pcm_avail_update(void* pcm) {
  (void)pcm;
  if (!g_open) {
    return -ENODEV;
  }
  al_reclaim();
  const long pool_capacity = (long)NBUF * (long)g_period;
  const long capacity = (long)g_buffer < pool_capacity ? (long)g_buffer : pool_capacity;
  long room = capacity - (long)est_queued();
  /* A buffer cannot be reused until OpenAL marks it processed. Time-based
     estimates alone can advertise space while every buffer is still owned. */
  const long writable = (long)g_nfree * (long)g_period;
  if (room > writable) room = writable;
  return room < 0 ? 0 : room;
}

long snd_pcm_avail(void* pcm) { return snd_pcm_avail_update(pcm); }

int snd_pcm_avail_delay(void* pcm, long* availp, long* delayp) {
  const long avail = snd_pcm_avail_update(pcm);
  if (avail < 0) {
    return (int)avail;
  }
  if (availp) *availp = avail;
  if (delayp) *delayp = (long)est_queued();
  return 0;
}

int snd_pcm_delay(void* pcm, long* delayp) {
  (void)pcm;
  if (delayp) {
    *delayp = (long)est_queued();
  }
  return 0;
}

int snd_pcm_state(void* pcm) {
  (void)pcm;
  if (!g_open) {
    return -3;
  }
  switch (al_state()) {
    case AL_PLAYING: return 3;
    case AL_PAUSED: return 6;
    default: return 2;
  }
}

int snd_pcm_wait(void* pcm, int timeout) {
  (void)pcm;
  const int capped = timeout < 0 ? 20 : (timeout > 20 ? 20 : timeout);
  if (capped > 0) {
    struct timespec ts;
    ts.tv_sec = 0;
    ts.tv_nsec = (long)capped * 1000000L;
    nanosleep(&ts, NULL);
  }
  al_reclaim();
  return 1;
}

int snd_pcm_prepare(void* pcm) {
  (void)pcm;
  if (!g_ready || !g_open) {
    return -ENODEV;
  }
  fprintf(stderr, "[VEXA][ALSA] prepare wf=%lu\n", g_written_frames);
  al_current();
  p_alSourceStop(g_source);
  int queued = 0;
  p_alGetSourcei(g_source, AL_BUFFERS_QUEUED, &queued);
  while (queued-- > 0) {
    unsigned id = 0;
    p_alSourceUnqueueBuffers(g_source, 1, &id);
    if (id) {
      g_free[g_nfree < NBUF ? g_nfree++ : NBUF - 1] = id;
    }
  }
  for (int i = 0; i < NBUF; ++i) {
    g_buf_frames[i] = 0;
  }
  g_queued_frames = 0;
  g_last_reclaim_ms = now_ms();
  return 0;
}

int snd_pcm_start(void* pcm) {
  (void)pcm;
  if (!g_ready) {
    return -ENODEV;
  }
  fprintf(stderr, "[VEXA][ALSA] start\n");
  al_current();
  p_alSourcePlay(g_source);
  return 0;
}

int snd_pcm_pause(void* pcm, int enable) {
  (void)pcm;
  if (!g_ready) {
    return -ENODEV;
  }
  fprintf(stderr, "[VEXA][ALSA] pause %d\n", enable);
  al_current();
  if (enable) {
    p_alSourcePause(g_source);
  } else {
    p_alSourcePlay(g_source);
  }
  return 0;
}

int snd_pcm_drop(void* pcm) { return snd_pcm_prepare(pcm); }

int snd_pcm_drain(void* pcm) {
  (void)pcm;
  fprintf(stderr, "[VEXA][ALSA] drain\n");
  return 0;
}

int snd_pcm_nonblock(void* pcm, int nonblock) {
  (void)pcm;
  g_nonblock = nonblock;
  const char* blocking = getenv("VEXA_ALSA_BLOCKING");
  if (blocking && strcmp(blocking, "1") == 0) g_nonblock = 0;
  fprintf(stderr, "[VEXA][ALSA] nonblock requested=%d effective=%d\n", nonblock, g_nonblock);
  return 0;
}

long snd_pcm_bytes_to_frames(void* pcm, long bytes) {
  (void)pcm;
  const int bpf = (int)g_channels * (g_format == 14 ? 4 : 2);
  return bpf > 0 ? bytes / bpf : 0;
}

long snd_pcm_frames_to_bytes(void* pcm, long frames) {
  (void)pcm;
  return frames * (long)g_channels * (g_format == 14 ? 4 : 2);
}

const char* snd_strerror(int err) {
  static char buf[64];
  if (err < 0) err = -err;
  snprintf(buf, sizeof(buf), "vexa-alsa %d", err);
  return buf;
}

const char* snd_asoundlib_version(void) { return "1.2.0-vexa"; }

int snd_pcm_hw_params_test_rate(void* pcm, void* params, unsigned int rate, int dir) {
  (void)pcm;
  (void)params;
  (void)dir;
  return (rate >= 8000 && rate <= 192000) ? 0 : -EINVAL;
}

static const char k_vexa_default_hint[] = "VEXA_DEFAULT_PCM_HINT";

int snd_device_name_hint(int card, const char* iface, void*** hints) {
  void** list;
  (void)card;
  (void)iface;
  if (!hints) return -EINVAL;
  list = calloc(2, sizeof(void*));
  if (!list) return -ENOMEM;
  list[0] = (void*)k_vexa_default_hint;
  list[1] = NULL;
  *hints = list;
  return 0;
}
char* snd_device_name_get_hint(const void* hint, const char* id) {
  if (!hint || !id) return NULL;
  if (strcmp(id, "NAME") == 0) return strdup("default");
  if (strcmp(id, "DESC") == 0) return strdup("VEXA OpenAL Default Output");
  if (strcmp(id, "IOID") == 0) return strdup("Output");
  return NULL;
}
int snd_device_name_free_hint(void** hints) {
  free(hints);
  return 0;
}

/* winealsa.drv walks cards after "default". Stop on the first call so it
   never opens hw:N. The previous stub left *card untouched and looped. */
int snd_card_next(int* card) {
  if (!card) return -EINVAL;
  *card = -1;
  return 0;
}

int snd_ctl_pcm_next_device(void* ctl, int* device) {
  (void)ctl;
  if (!device) return -EINVAL;
  *device = -1;
  return 0;
}

size_t snd_pcm_format_mask_sizeof(void) { return 64; }

int snd_pcm_format_mask_test(const void* mask, int format) {
  (void)mask;
  return format == 2 || (format == 14 && g_float32);
}

int snd_pcm_hw_params_get_format_mask(void* params, void* mask) {
  (void)params;
  (void)mask;
  return 0;
}

int snd_pcm_hw_params_get_rate_min(void* params, unsigned int* val, int* dir) {
  (void)params;
  (void)dir;
  if (!val) return -EINVAL;
  *val = 8000;
  return 0;
}

int snd_pcm_hw_params_get_rate_max(void* params, unsigned int* val, int* dir) {
  (void)params;
  (void)dir;
  if (!val) return -EINVAL;
  *val = 192000;
  return 0;
}

int snd_pcm_hw_params_get_channels_min(void* params, unsigned int* val) {
  (void)params;
  if (!val) return -EINVAL;
  *val = 1;
  return 0;
}

int snd_pcm_hw_params_get_channels_max(void* params, unsigned int* val) {
  (void)params;
  if (!val) return -EINVAL;
  *val = 2;
  return 0;
}

int snd_pcm_hw_params_get_period_size(void* params, unsigned long* val, int* dir) {
  (void)params;
  (void)dir;
  if (!val) return -EINVAL;
  *val = g_period;
  return 0;
}

int snd_pcm_hw_params_get_buffer_size(void* params, unsigned long* val) {
  (void)params;
  if (!val) return -EINVAL;
  *val = g_buffer;
  return 0;
}

int snd_pcm_hw_params_set_period_time_near(void* pcm, void* params, unsigned int* val, int* dir) {
  unsigned long frames;
  (void)pcm;
  (void)params;
  (void)dir;
  if (!val) return -EINVAL;
  /* Host OpenSL mixer periods can exceed 20 ms. Negotiate enough lead time
     instead of accepting a 1-10 ms period we cannot reliably service. */
  if (*val < 20000) *val = 20000;
  frames = (unsigned long)g_rate * *val / 1000000ul;
  if (frames < 64) frames = 64;
  g_period = frames;
  if (g_buffer < g_period * 4) g_buffer = g_period * 4;
  *val = (unsigned int)(g_period * 1000000ul / (g_rate ? g_rate : 1));
  return 0;
}

int snd_pcm_format_set_silence(int format, void* buf, unsigned int samples) {
  if (!buf || (format != 2 && format != 14)) return -EINVAL;
  memset(buf, 0, (size_t)samples * (format == 14 ? 4 : 2));
  return 0;
}

int snd_pcm_sw_params_set_stop_threshold(void* pcm, void* params, unsigned long val) {
  (void)pcm;
  (void)params;
  (void)val;
  return 0;
}

long snd_pcm_readi(void* pcm, void* buffer, unsigned long frames) {
  (void)pcm;
  (void)buffer;
  (void)frames;
  return -ENODEV;
}

int snd_pcm_reset(void* pcm) {
  (void)pcm;
  return 0;
}

long snd_pcm_rewind(void* pcm, unsigned long frames) {
  (void)pcm;
  (void)frames;
  /* OpenAL buffers already submitted cannot be rewound by this bridge.
     Match snd_pcm_rewindable()==0; never claim to have discarded samples. */
  return 0;
}

/* Parameter queries. A query that reports success without storing its result
   hands the caller uninitialised memory: OpenAL Soft read a random access mode
   that way, chose mmap transfers and crashed. */
#define QUERY(name, type, value) \
  int name(const void* params, type* val) { (void)params; if (!val) return -EINVAL; *val = (type)(value); return 0; }
#define QUERY_DIR(name, type, value) \
  int name(const void* params, type* val, int* dir) { \
    (void)params; if (!val) return -EINVAL; if (dir) *dir = 0; *val = (type)(value); return 0; }

static unsigned frames_to_us(unsigned long frames) {
  return g_rate ? (unsigned)((unsigned long long)frames * 1000000ULL / g_rate) : 0;
}

QUERY(snd_pcm_hw_params_get_access, int, 3)
QUERY(snd_pcm_hw_params_get_format, int, g_format)
QUERY(snd_pcm_hw_params_get_subformat, int, 0)
QUERY(snd_pcm_hw_params_get_channels, unsigned int, g_channels)
QUERY(snd_pcm_hw_params_get_buffer_size_min, unsigned long, 256)
QUERY(snd_pcm_hw_params_get_buffer_size_max, unsigned long, 65536)
QUERY(snd_pcm_hw_params_get_min_align, unsigned long, 1)
QUERY(snd_pcm_sw_params_get_avail_min, unsigned long, g_period)
QUERY(snd_pcm_sw_params_get_start_threshold, unsigned long, 1)
QUERY(snd_pcm_sw_params_get_stop_threshold, unsigned long, g_buffer)
QUERY(snd_pcm_sw_params_get_silence_threshold, unsigned long, 0)
QUERY(snd_pcm_sw_params_get_silence_size, unsigned long, 0)
QUERY(snd_pcm_sw_params_get_period_event, int, 0)
QUERY(snd_pcm_sw_params_get_tstamp_mode, int, 0)
QUERY(snd_pcm_sw_params_get_boundary, unsigned long, g_buffer << 12)
QUERY_DIR(snd_pcm_hw_params_get_rate, unsigned int, g_rate)
QUERY_DIR(snd_pcm_hw_params_get_periods, unsigned int, g_period ? g_buffer / g_period : 2)
QUERY_DIR(snd_pcm_hw_params_get_periods_min, unsigned int, 2)
QUERY_DIR(snd_pcm_hw_params_get_periods_max, unsigned int, 64)
QUERY_DIR(snd_pcm_hw_params_get_period_size_min, unsigned long, 64)
QUERY_DIR(snd_pcm_hw_params_get_period_size_max, unsigned long, 16384)
QUERY_DIR(snd_pcm_hw_params_get_period_time, unsigned int, frames_to_us(g_period))
QUERY_DIR(snd_pcm_hw_params_get_period_time_min, unsigned int, frames_to_us(64))
QUERY_DIR(snd_pcm_hw_params_get_period_time_max, unsigned int, frames_to_us(16384))
QUERY_DIR(snd_pcm_hw_params_get_buffer_time, unsigned int, frames_to_us(g_buffer))
QUERY_DIR(snd_pcm_hw_params_get_buffer_time_min, unsigned int, frames_to_us(256))
QUERY_DIR(snd_pcm_hw_params_get_buffer_time_max, unsigned int, frames_to_us(65536))

int snd_pcm_hw_params_get_sbits(const void* params) { (void)params; return g_format == 14 ? 32 : 16; }
int snd_pcm_hw_params_get_rate_resample(void* pcm, void* params, unsigned int* val) {
  (void)pcm; (void)params;
  if (!val) return -EINVAL;
  *val = 1;
  return 0;
}
int snd_pcm_hw_params_get_rate_numden(const void* params, unsigned int* num, unsigned int* den) {
  (void)params;
  if (!num || !den) return -EINVAL;
  *num = g_rate;
  *den = 1;
  return 0;
}
/* The tests must agree with the setters, or callers pick a mode that then fails. */
int snd_pcm_hw_params_test_access(void* pcm, void* params, int access) {
  (void)pcm; (void)params;
  return access == 3 ? 0 : -EINVAL;
}
int snd_pcm_hw_params_test_format(void* pcm, void* params, int format) {
  (void)pcm; (void)params;
  return format == 2 || (format == 14 && g_float32) ? 0 : -EINVAL;
}
int snd_pcm_hw_params_test_channels(void* pcm, void* params, unsigned int channels) {
  (void)pcm; (void)params;
  return channels == 1 || channels == 2 ? 0 : -EINVAL;
}
