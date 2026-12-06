/*
 * MiTahoe: the guest's sound through AAudio — speaker output (stream 0) and microphone input (stream 1).
 *
 * Output: an AAudio data callback pulls PCM straight from the virtio-snd ring (hv_virtio_snd_pull), as Henge's
 * CoreAudio player does on the Mac. Input: an AAudio input callback pushes captured PCM into the device's
 * capture ring (hv_virtio_snd_push). Signed 16-bit is passed as it is; 32-bit integer is carried as float (AAudio
 * has I32 only from API 31) and converted here. If the route changes (headphones, Bluetooth), AAudio
 * disconnects the stream and it is reopened on the new device from a helper thread.
 * SPDX-License-Identifier: GPL-2.0-or-later
 */
#include "audio_mac.h"
#include "mitahoe_audio.h"

#include <aaudio/AAudio.h>
#include <android/log.h>
#include <math.h>
#include <pthread.h>
#include <stdatomic.h>
#include <stdlib.h>
#include <string.h>

#define TAG "MiTahoe-audio"
#define LOG(...) __android_log_print(ANDROID_LOG_INFO, TAG, __VA_ARGS__)

typedef struct {
    HvVirtioSnd *dev;
    int input;
    AAudioStream *stream;
    unsigned channels, format, rate;
    pthread_mutex_t mu;
    uint8_t *scratch; /* for format conversion */
    size_t scratch_len;
} Dir;

static Dir out_dir = {.mu = PTHREAD_MUTEX_INITIALIZER}, in_dir = {.input = 1, .mu = PTHREAD_MUTEX_INITIALIZER};
static _Atomic uint64_t out_frames, in_frames, restarts;
static _Atomic int last_error;

static int needs_float(unsigned fmt) { return fmt != HV_VSND_FMT_S16; }

static aaudio_data_callback_result_t on_data(AAudioStream *s, void *user, void *audio, int32_t frames) {
    (void)s;
    Dir *d = user;
    unsigned bytes_per_sample = d->format == HV_VSND_FMT_S16 ? 2 : 4;
    uint32_t guest_len = (uint32_t)frames * d->channels * bytes_per_sample;
    int convert = d->format == HV_VSND_FMT_S32; /* AAudio side is float */
    if (!d->input) {
        if (!convert) {
            hv_virtio_snd_pull(d->dev, audio, guest_len);
        } else {
            int32_t tmp[1024];
            float *o = audio;
            uint32_t samples = (uint32_t)frames * d->channels;
            for (uint32_t done = 0; done < samples;) {
                uint32_t n = samples - done < 1024 ? samples - done : 1024;
                hv_virtio_snd_pull(d->dev, tmp, n * 4);
                for (uint32_t i = 0; i < n; i++) o[done + i] = (float)tmp[i] / 2147483648.0f;
                done += n;
            }
        }
        atomic_fetch_add(&out_frames, (uint64_t)frames);
    } else {
        if (!convert) {
            hv_virtio_snd_push(d->dev, audio, guest_len);
        } else {
            int32_t tmp[1024];
            const float *in = audio;
            uint32_t samples = (uint32_t)frames * d->channels;
            for (uint32_t done = 0; done < samples;) {
                uint32_t n = samples - done < 1024 ? samples - done : 1024;
                for (uint32_t i = 0; i < n; i++) {
                    float f = in[done + i];
                    f = f > 1.0f ? 1.0f : f < -1.0f ? -1.0f : f;
                    tmp[i] = f >= 1.0f ? INT32_MAX : (int32_t)lrintf(f * 2147483648.0f);
                }
                hv_virtio_snd_push(d->dev, tmp, n * 4);
                done += n;
            }
        }
        atomic_fetch_add(&in_frames, (uint64_t)frames);
    }
    return AAUDIO_CALLBACK_RESULT_CONTINUE;
}

static int open_locked(Dir *d);

static void *reopen(void *arg) {
    Dir *d = arg;
    pthread_mutex_lock(&d->mu);
    if (d->stream) {
        AAudioStream_close(d->stream);
        d->stream = NULL;
        if (open_locked(d) == 0) atomic_fetch_add(&restarts, 1);
    }
    pthread_mutex_unlock(&d->mu);
    return NULL;
}

static void on_error(AAudioStream *s, void *user, aaudio_result_t error) {
    (void)s;
    atomic_store(&last_error, error);
    if (error != AAUDIO_ERROR_DISCONNECTED) return;
    /* Not from the callback itself: AAudio forbids closing a stream there. */
    pthread_t t;
    pthread_attr_t a;
    pthread_attr_init(&a);
    pthread_attr_setdetachstate(&a, PTHREAD_CREATE_DETACHED);
    pthread_create(&t, &a, reopen, user);
    pthread_attr_destroy(&a);
}

static int open_locked(Dir *d) {
    AAudioStreamBuilder *b = NULL;
    if (AAudio_createStreamBuilder(&b) != AAUDIO_OK) return -1;
    AAudioStreamBuilder_setDirection(b, d->input ? AAUDIO_DIRECTION_INPUT : AAUDIO_DIRECTION_OUTPUT);
    AAudioStreamBuilder_setSharingMode(b, AAUDIO_SHARING_MODE_SHARED);
    AAudioStreamBuilder_setPerformanceMode(b, AAUDIO_PERFORMANCE_MODE_LOW_LATENCY);
    AAudioStreamBuilder_setSampleRate(b, (int32_t)d->rate);
    AAudioStreamBuilder_setChannelCount(b, (int32_t)d->channels);
    AAudioStreamBuilder_setFormat(b, needs_float(d->format) ? AAUDIO_FORMAT_PCM_FLOAT : AAUDIO_FORMAT_PCM_I16);
    if (d->input) AAudioStreamBuilder_setInputPreset(b, AAUDIO_INPUT_PRESET_VOICE_RECOGNITION);
    AAudioStreamBuilder_setDataCallback(b, on_data, d);
    AAudioStreamBuilder_setErrorCallback(b, on_error, d);
    AAudioStream *s = NULL;
    aaudio_result_t r = AAudioStreamBuilder_openStream(b, &s);
    AAudioStreamBuilder_delete(b);
    if (r != AAUDIO_OK) {
        LOG("%s: cannot open %u ch %u Hz format %u: %s", d->input ? "microphone" : "speaker", d->channels, d->rate,
            d->format, AAudio_convertResultToText(r));
        atomic_store(&last_error, r);
        return -1;
    }
    /* AAudio may give another channel count or rate than asked; this stream must be exactly the guest's. */
    if (AAudioStream_getChannelCount(s) != (int32_t)d->channels || AAudioStream_getSampleRate(s) != (int32_t)d->rate) {
        LOG("%s: device gave %d ch %d Hz for %u ch %u Hz", d->input ? "microphone" : "speaker",
            AAudioStream_getChannelCount(s), AAudioStream_getSampleRate(s), d->channels, d->rate);
        AAudioStream_close(s);
        return -1;
    }
    r = AAudioStream_requestStart(s);
    if (r != AAUDIO_OK) {
        AAudioStream_close(s);
        atomic_store(&last_error, r);
        return -1;
    }
    d->stream = s;
    LOG("%s: %u ch, %u Hz, format %u", d->input ? "microphone" : "speaker", d->channels, d->rate, d->format);
    return 0;
}

static int start(void *opaque, unsigned channels, unsigned format, unsigned rate_hz) {
    Dir *d = opaque;
    pthread_mutex_lock(&d->mu);
    int rc = 0;
    if (d->stream && (channels != d->channels || format != d->format || rate_hz != d->rate)) {
        AAudioStream_close(d->stream);
        d->stream = NULL;
    }
    d->channels = channels, d->format = format, d->rate = rate_hz;
    if (!d->stream) rc = open_locked(d);
    else if (AAudioStream_getState(d->stream) != AAUDIO_STREAM_STATE_STARTED)
        rc = AAudioStream_requestStart(d->stream) == AAUDIO_OK ? 0 : -1;
    pthread_mutex_unlock(&d->mu);
    return rc;
}

static void stop(void *opaque) {
    Dir *d = opaque;
    pthread_mutex_lock(&d->mu);
    if (d->stream) AAudioStream_requestStop(d->stream);
    pthread_mutex_unlock(&d->mu);
}

static void close_dir(Dir *d) {
    pthread_mutex_lock(&d->mu);
    if (d->stream) {
        AAudioStream_requestStop(d->stream);
        AAudioStream_close(d->stream); /* waits for a callback in progress */
        d->stream = NULL;
    }
    d->channels = d->format = d->rate = 0;
    pthread_mutex_unlock(&d->mu);
}

void hv_audio_attach(HvVirtioSnd *snd) {
    out_dir.dev = snd;
    snd->backend = (HvVirtioSndBackend){start, stop, &out_dir};
    if (snd->has_input) {
        in_dir.dev = snd;
        snd->in_backend = (HvVirtioSndBackend){start, stop, &in_dir};
    }
}

void hv_audio_detach(void) {
    close_dir(&out_dir);
    close_dir(&in_dir);
}

int mitahoe_audio_describe(char *out, size_t len) {
    return snprintf(out, len,
                    "{\"speaker_open\":%s,\"speaker_frames\":%llu,\"mic_open\":%s,\"mic_frames\":%llu,"
                    "\"restarts\":%llu,\"last_error\":\"%s\"}",
                    out_dir.stream ? "true" : "false", (unsigned long long)atomic_load(&out_frames),
                    in_dir.stream ? "true" : "false", (unsigned long long)atomic_load(&in_frames),
                    (unsigned long long)atomic_load(&restarts),
                    atomic_load(&last_error) ? AAudio_convertResultToText(atomic_load(&last_error)) : "");
}

/* Diagnostics: a short tone on the speaker and a short capture from the microphone, without a guest. */
static _Atomic uint64_t probe_phase;
static _Atomic float probe_peak;
static aaudio_data_callback_result_t probe_out(AAudioStream *s, void *u, void *audio, int32_t frames) {
    (void)s, (void)u;
    float *o = audio;
    uint64_t ph = atomic_load(&probe_phase);
    for (int32_t i = 0; i < frames; i++) o[i] = 0.1f * sinf(2.0f * 3.14159265f * 440.0f * (float)(ph + i) / 48000.0f);
    atomic_store(&probe_phase, ph + frames);
    return AAUDIO_CALLBACK_RESULT_CONTINUE;
}
static aaudio_data_callback_result_t probe_in(AAudioStream *s, void *u, void *audio, int32_t frames) {
    (void)s, (void)u;
    const float *in = audio;
    float peak = atomic_load(&probe_peak);
    for (int32_t i = 0; i < frames; i++) peak = fabsf(in[i]) > peak ? fabsf(in[i]) : peak;
    atomic_store(&probe_peak, peak);
    atomic_fetch_add(&probe_phase, frames);
    return AAUDIO_CALLBACK_RESULT_CONTINUE;
}

int mitahoe_audio_probe(int input, int ms, char *out, size_t len) {
    AAudioStreamBuilder *b = NULL;
    if (AAudio_createStreamBuilder(&b) != AAUDIO_OK) return snprintf(out, len, "{\"ok\":false,\"error\":\"no AAudio\"}");
    AAudioStreamBuilder_setDirection(b, input ? AAUDIO_DIRECTION_INPUT : AAUDIO_DIRECTION_OUTPUT);
    AAudioStreamBuilder_setSampleRate(b, 48000);
    AAudioStreamBuilder_setChannelCount(b, 1);
    AAudioStreamBuilder_setFormat(b, AAUDIO_FORMAT_PCM_FLOAT);
    AAudioStreamBuilder_setDataCallback(b, input ? probe_in : probe_out, NULL);
    AAudioStream *s = NULL;
    aaudio_result_t r = AAudioStreamBuilder_openStream(b, &s);
    AAudioStreamBuilder_delete(b);
    if (r != AAUDIO_OK)
        return snprintf(out, len, "{\"ok\":false,\"error\":\"%s\"}", AAudio_convertResultToText(r));
    atomic_store(&probe_phase, 0);
    atomic_store(&probe_peak, 0.0f);
    int32_t rate = AAudioStream_getSampleRate(s);
    r = AAudioStream_requestStart(s);
    if (r == AAUDIO_OK) {
        struct timespec ts = {ms / 1000, (long)(ms % 1000) * 1000000L};
        nanosleep(&ts, NULL);
        AAudioStream_requestStop(s);
    }
    AAudioStream_close(s);
    uint64_t frames = atomic_load(&probe_phase);
    /* Pass: the device ran the stream for at least half the time asked. */
    int ok = r == AAUDIO_OK && frames >= (uint64_t)rate * (uint64_t)ms / 2000;
    return snprintf(out, len, "{\"ok\":%s,\"rate\":%d,\"frames\":%llu,\"peak\":%.4f,\"error\":\"%s\"}", ok ? "true" : "false",
                    rate, (unsigned long long)frames, input ? (double)atomic_load(&probe_peak) : 0.0,
                    r == AAUDIO_OK ? "" : AAudio_convertResultToText(r));
}
