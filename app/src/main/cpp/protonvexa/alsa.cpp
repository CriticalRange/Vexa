// libasound.so for Proton VEXA: the part of ALSA that Wine's winealsa driver uses, played by AAudio.
//
// One playback device, "default". winealsa writes ahead into a buffer and asks how much of it has
// been played; that buffer is kept here as float samples and AAudio's callback empties it. MIDI and
// recording are answered with "no such device".
#include <aaudio/AAudio.h>
#include <algorithm>
#include <atomic>
#include <cerrno>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <mutex>
#include <poll.h>
#include <vector>

#define EXPORT extern "C" __attribute__((visibility("default")))

using Frames = unsigned long;
using SignedFrames = long;

namespace {

// Values of asoundlib.h.
enum Format { kU8 = 1, kS16 = 2, kS32 = 10, kFloat = 14, kS24Packed = 32 };
enum State { kSetup = 1, kPrepared = 2, kRunning = 3, kXrun = 4 };
constexpr int kCapture = 1;
constexpr unsigned kMinRate = 8000, kMaxRate = 192000, kMaxChannels = 2;

size_t SampleSize(int format) {
    switch (format) {
    case kU8: return 1;
    case kS16: return 2;
    case kS24Packed: return 3;
    case kS32: case kFloat: return 4;
    default: return 0;
    }
}

float Sample(const uint8_t *data, int format) {
    switch (format) {
    case kU8: return (float(*data) - 128.f) / 128.f;
    case kS16: { int16_t v; std::memcpy(&v, data, 2); return float(v) / 32768.f; }
    case kS24Packed: return float(int32_t(uint32_t(data[0]) << 8 | uint32_t(data[1]) << 16 | uint32_t(data[2]) << 24)) / 2147483648.f;
    case kS32: { int32_t v; std::memcpy(&v, data, 4); return float(v) / 2147483648.f; }
    default: { float v; std::memcpy(&v, data, 4); return v; }
    }
}

} // namespace

struct snd_pcm_hw_params {
    int format;
    unsigned rate, channels;
    Frames period, buffer;
};
struct snd_pcm_sw_params {
    Frames start, stop;
};
struct snd_pcm_info {
    unsigned device;
};
struct snd_pcm_format_mask {
    uint64_t bits;
};

struct snd_pcm {
    std::mutex mutex; // held only for copying a few milliseconds of sound
    snd_pcm_hw_params hw{};
    State state = kSetup;
    std::vector<float> ring;
    Frames head = 0, queued = 0; // first unplayed frame, frames waiting
    AAudioStream *stream = nullptr;
    bool playing = false;
    std::atomic<bool> lost{false};

    static aaudio_data_callback_result_t Fill(AAudioStream *, void *user, void *out, int32_t count) {
        static_cast<snd_pcm *>(user)->Take(static_cast<float *>(out), Frames(count));
        return AAUDIO_CALLBACK_RESULT_CONTINUE;
    }
    // The output went away (headphones pulled out). The next write opens the new one.
    static void Lost(AAudioStream *, void *user, aaudio_result_t) { static_cast<snd_pcm *>(user)->lost = true; }

    void Take(float *out, Frames wanted) {
        std::lock_guard lock(mutex);
        const Frames channels = hw.channels;
        Frames done = 0;
        while (state == kRunning && done < wanted && queued) {
            const Frames count = std::min({wanted - done, queued, hw.buffer - head});
            std::memcpy(out + done * channels, ring.data() + head * channels, count * channels * sizeof(float));
            head = (head + count) % hw.buffer;
            queued -= count;
            done += count;
        }
        if (done < wanted) {
            std::memset(out + done * channels, 0, (wanted - done) * channels * sizeof(float));
            if (state == kRunning) state = kXrun;
        }
    }

    bool Open() {
        AAudioStreamBuilder *builder = nullptr;
        if (AAudio_createStreamBuilder(&builder) != AAUDIO_OK) return false;
        AAudioStreamBuilder_setFormat(builder, AAUDIO_FORMAT_PCM_FLOAT);
        AAudioStreamBuilder_setSampleRate(builder, int32_t(hw.rate));
        AAudioStreamBuilder_setChannelCount(builder, int32_t(hw.channels));
        AAudioStreamBuilder_setPerformanceMode(builder, AAUDIO_PERFORMANCE_MODE_LOW_LATENCY);
        AAudioStreamBuilder_setUsage(builder, AAUDIO_USAGE_GAME);
        AAudioStreamBuilder_setDataCallback(builder, Fill, this);
        AAudioStreamBuilder_setErrorCallback(builder, Lost, this);
        lost = false;
        const aaudio_result_t result = AAudioStreamBuilder_openStream(builder, &stream);
        AAudioStreamBuilder_delete(builder);
        if (result != AAUDIO_OK) {
            std::fprintf(stderr, "[VEXA][AUDIO] cannot open the output: %s\n", AAudio_convertResultToText(result));
            stream = nullptr;
            return false;
        }
        // Two bursts keep the sound whole when a callback comes late.
        AAudioStream_setBufferSizeInFrames(stream, 2 * AAudioStream_getFramesPerBurst(stream));
        std::fprintf(stderr, "[VEXA][AUDIO] output open: %u Hz, %u channels, buffer %lu frames, burst %d\n",
                     hw.rate, hw.channels, hw.buffer, AAudioStream_getFramesPerBurst(stream));
        return true;
    }

    // Called without the mutex: closing waits for a callback that may want it.
    void Close() {
        if (stream) AAudioStream_close(stream);
        stream = nullptr;
        playing = false;
    }

    bool Play() {
        if (lost) Close();
        if (!stream && !Open()) return false;
        if (!playing) playing = AAudioStream_requestStart(stream) == AAUDIO_OK;
        return playing;
    }
};

using Pcm = snd_pcm;
using HwParams = snd_pcm_hw_params;
using SwParams = snd_pcm_sw_params;

EXPORT const char *snd_strerror(int error) { return std::strerror(error < 0 ? -error : error); }

EXPORT int snd_pcm_open(Pcm **out, const char *, int stream, int) {
    if (stream == kCapture) return -ENOENT;
    *out = new Pcm;
    return 0;
}
EXPORT int snd_pcm_close(Pcm *pcm) {
    pcm->Close();
    delete pcm;
    return 0;
}

// --- configuration ------------------------------------------------------------------------------

EXPORT size_t snd_pcm_hw_params_sizeof() { return sizeof(HwParams); }
EXPORT size_t snd_pcm_sw_params_sizeof() { return sizeof(SwParams); }
EXPORT size_t snd_pcm_format_mask_sizeof() { return sizeof(snd_pcm_format_mask); }

EXPORT int snd_pcm_hw_params_any(Pcm *, HwParams *params) {
    *params = {kFloat, 48000, 2, 480, 1920};
    return 0;
}
EXPORT int snd_pcm_hw_params_set_access(Pcm *, HwParams *, int access) { return access == 3 /* RW_INTERLEAVED */ ? 0 : -EINVAL; }
EXPORT void snd_pcm_hw_params_get_format_mask(HwParams *, snd_pcm_format_mask *mask) {
    mask->bits = 1ull << kU8 | 1ull << kS16 | 1ull << kS32 | 1ull << kFloat | 1ull << kS24Packed;
}
EXPORT int snd_pcm_format_mask_test(const snd_pcm_format_mask *mask, int format) { return format >= 0 && format < 64 && (mask->bits >> format & 1); }
EXPORT int snd_pcm_hw_params_set_format(Pcm *, HwParams *params, int format) {
    if (!SampleSize(format)) return -EINVAL;
    params->format = format;
    return 0;
}
EXPORT int snd_pcm_hw_params_set_rate_near(Pcm *, HwParams *params, unsigned *rate, int *) {
    params->rate = *rate = std::clamp(*rate, kMinRate, kMaxRate);
    return 0;
}
EXPORT int snd_pcm_hw_params_set_channels(Pcm *, HwParams *params, unsigned channels) {
    if (!channels || channels > kMaxChannels) return -EINVAL;
    params->channels = channels;
    return 0;
}
EXPORT int snd_pcm_hw_params_set_period_time_near(Pcm *, HwParams *params, unsigned *microseconds, int *) {
    *microseconds = std::clamp(*microseconds, 2000u, 100000u);
    params->period = std::max<Frames>(1, Frames(uint64_t(params->rate) * *microseconds / 1000000));
    return 0;
}
EXPORT int snd_pcm_hw_params_set_periods_near(Pcm *, HwParams *params, unsigned *periods, int *) {
    *periods = std::clamp(*periods, 2u, 32u);
    params->buffer = params->period * *periods;
    return 0;
}
EXPORT int snd_pcm_hw_params_set_buffer_size_near(Pcm *, HwParams *params, Frames *size) {
    params->buffer = *size = std::max(*size, 2 * params->period);
    return 0;
}
EXPORT int snd_pcm_hw_params_get_period_size(const HwParams *params, Frames *size, int *direction) {
    *size = params->period;
    if (direction) *direction = 0;
    return 0;
}
EXPORT int snd_pcm_hw_params_get_buffer_size(const HwParams *params, Frames *size) { *size = params->buffer; return 0; }
EXPORT int snd_pcm_hw_params_get_rate_min(const HwParams *, unsigned *rate, int *direction) { *rate = kMinRate; if (direction) *direction = 0; return 0; }
EXPORT int snd_pcm_hw_params_get_rate_max(const HwParams *, unsigned *rate, int *direction) { *rate = kMaxRate; if (direction) *direction = 0; return 0; }
EXPORT int snd_pcm_hw_params_get_channels_min(const HwParams *, unsigned *channels) { *channels = 1; return 0; }
EXPORT int snd_pcm_hw_params_get_channels_max(const HwParams *, unsigned *channels) { *channels = kMaxChannels; return 0; }

EXPORT int snd_pcm_hw_params(Pcm *pcm, HwParams *params) {
    pcm->Close();
    std::lock_guard lock(pcm->mutex);
    pcm->hw = *params;
    pcm->ring.assign(params->buffer * params->channels, 0.f);
    pcm->head = pcm->queued = 0;
    pcm->state = kPrepared;
    return 0;
}

// Playback starts with the first frame and stops when none is left, which is all winealsa asks for.
EXPORT int snd_pcm_sw_params_current(Pcm *pcm, SwParams *params) { *params = {1, pcm->hw.buffer}; return 0; }
EXPORT int snd_pcm_sw_params_set_start_threshold(Pcm *, SwParams *params, Frames value) { params->start = value; return 0; }
EXPORT int snd_pcm_sw_params_set_stop_threshold(Pcm *, SwParams *params, Frames value) { params->stop = value; return 0; }
EXPORT int snd_pcm_sw_params(Pcm *, SwParams *) { return 0; }

// --- playing ------------------------------------------------------------------------------------

EXPORT int snd_pcm_state(Pcm *pcm) {
    std::lock_guard lock(pcm->mutex);
    return pcm->state;
}
EXPORT int snd_pcm_prepare(Pcm *pcm) {
    std::lock_guard lock(pcm->mutex);
    pcm->head = pcm->queued = 0;
    pcm->state = kPrepared;
    return 0;
}
EXPORT int snd_pcm_reset(Pcm *pcm) {
    std::lock_guard lock(pcm->mutex);
    pcm->head = pcm->queued = 0;
    return 0;
}
EXPORT int snd_pcm_drop(Pcm *pcm) {
    {
        std::lock_guard lock(pcm->mutex);
        pcm->head = pcm->queued = 0;
        pcm->state = kSetup;
    }
    if (pcm->stream && pcm->playing) AAudioStream_requestPause(pcm->stream);
    pcm->playing = false;
    return 0;
}
EXPORT int snd_pcm_recover(Pcm *pcm, int error, int) { return error == -EPIPE || error == -EINTR ? snd_pcm_prepare(pcm) : error; }

EXPORT SignedFrames snd_pcm_avail_update(Pcm *pcm) {
    std::lock_guard lock(pcm->mutex);
    return pcm->state == kXrun ? -EPIPE : SignedFrames(pcm->hw.buffer - pcm->queued);
}

EXPORT SignedFrames snd_pcm_rewind(Pcm *pcm, Frames count) {
    std::lock_guard lock(pcm->mutex);
    count = std::min(count, pcm->queued);
    pcm->queued -= count;
    return SignedFrames(count);
}

EXPORT SignedFrames snd_pcm_writei(Pcm *pcm, const void *data, Frames count) {
    {
        std::lock_guard lock(pcm->mutex);
        if (pcm->state == kXrun) return -EPIPE;
        if (pcm->state == kSetup || pcm->ring.empty()) return -EBADFD;
        count = std::min(count, pcm->hw.buffer - pcm->queued);
        if (!count) return -EAGAIN;
        const size_t size = SampleSize(pcm->hw.format), channels = pcm->hw.channels;
        const auto *in = static_cast<const uint8_t *>(data);
        Frames tail = (pcm->head + pcm->queued) % pcm->hw.buffer;
        for (Frames i = 0; i < count; ++i) {
            for (size_t c = 0; c < channels; ++c, in += size) pcm->ring[tail * channels + c] = Sample(in, pcm->hw.format);
            if (++tail == pcm->hw.buffer) tail = 0;
        }
        pcm->queued += count;
        pcm->state = kRunning;
    }
    return pcm->Play() ? SignedFrames(count) : -ENODEV;
}
EXPORT SignedFrames snd_pcm_readi(Pcm *, void *, Frames) { return -ENODEV; }

EXPORT int snd_pcm_format_set_silence(int format, void *data, unsigned samples) {
    const size_t size = SampleSize(format);
    if (!size) return -EINVAL;
    std::memset(data, format == kU8 ? 0x80 : 0, size * samples);
    return 0;
}

// --- cards: none besides "default" --------------------------------------------------------------

EXPORT int snd_card_next(int *card) { *card = -1; return 0; }
EXPORT int snd_card_get_name(int, char **) { return -ENODEV; }
EXPORT int snd_ctl_open(void **, const char *, int) { return -ENODEV; }
EXPORT int snd_ctl_close(void *) { return 0; }
EXPORT int snd_ctl_pcm_next_device(void *, int *device) { *device = -1; return 0; }
EXPORT int snd_ctl_pcm_info(void *, snd_pcm_info *) { return -ENODEV; }
EXPORT size_t snd_pcm_info_sizeof() { return sizeof(snd_pcm_info); }
EXPORT const char *snd_pcm_info_get_name(const snd_pcm_info *) { return "VEXA"; }
EXPORT void snd_pcm_info_set_device(snd_pcm_info *info, unsigned device) { info->device = device; }
EXPORT void snd_pcm_info_set_subdevice(snd_pcm_info *, unsigned) {}
EXPORT void snd_pcm_info_set_stream(snd_pcm_info *, int) {}

// --- MIDI: no sequencer, so nothing after snd_seq_open is reached with a handle -----------------

EXPORT int snd_seq_open(void **, const char *, int, int) { return -ENOENT; }
#define NO_MIDI(name) EXPORT long name() { return -ENODEV; }
NO_MIDI(snd_seq_close)
NO_MIDI(snd_seq_connect_from)
NO_MIDI(snd_seq_connect_to)
NO_MIDI(snd_seq_create_simple_port)
NO_MIDI(snd_seq_delete_simple_port)
NO_MIDI(snd_seq_disconnect_from)
NO_MIDI(snd_seq_event_input)
NO_MIDI(snd_seq_event_input_pending)
NO_MIDI(snd_seq_event_output_direct)
NO_MIDI(snd_seq_free_event)
NO_MIDI(snd_seq_poll_descriptors)
NO_MIDI(snd_seq_query_next_client)
NO_MIDI(snd_seq_query_next_port)
NO_MIDI(snd_seq_set_client_name)
NO_MIDI(snd_midi_event_encode_byte)
NO_MIDI(snd_midi_event_new)
// The rest answer with zero: sizes, counts and setters.
#define EMPTY_MIDI(name) EXPORT long name() { return 0; }
EMPTY_MIDI(snd_seq_poll_descriptors_count)
EMPTY_MIDI(snd_seq_client_info_get_client)
EMPTY_MIDI(snd_seq_client_info_get_name)
EMPTY_MIDI(snd_seq_client_info_get_type)
EMPTY_MIDI(snd_seq_client_info_set_client)
EMPTY_MIDI(snd_seq_port_info_get_addr)
EMPTY_MIDI(snd_seq_port_info_get_capability)
EMPTY_MIDI(snd_seq_port_info_get_name)
EMPTY_MIDI(snd_seq_port_info_get_port)
EMPTY_MIDI(snd_seq_port_info_get_type)
EMPTY_MIDI(snd_seq_port_info_set_client)
EMPTY_MIDI(snd_seq_port_info_set_port)
EMPTY_MIDI(snd_midi_event_free)
EMPTY_MIDI(snd_midi_event_init)
// winealsa puts these on its stack and clears them.
EXPORT size_t snd_seq_client_info_sizeof() { return 64; }
EXPORT size_t snd_seq_port_info_sizeof() { return 64; }
