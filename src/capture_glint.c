/*
 * Console capture through Glint's libSceAvcap2 backend
 * (third_party/glint/capture_ps5.c, GPL-3.0).
 *
 * Glint's backend drives the PS5's H.264 encoder inside SceRemotePlay and
 * hands every encoded frame to sl_h264_publish(), expecting Glint's HTTP
 * server on the other side. This file is that other side, reduced to what an
 * ambient light needs:
 *
 *   - sl_take_keyframe_request() asks the encoder for an IDR picture
 *     sample_hz times per second;
 *   - sl_h264_publish() keeps only the newest IDR picture;
 *   - a decoder thread turns it into pixels (P-frames are never decoded,
 *     which keeps the CPU cost to a few small software decodes per second).
 */
#include "capture.h"
#include "cpu_load.h"
#include "h264dec.h"
#include "log.h"

#include "glint.h"

#include <pthread.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* ---- what Glint's capture backend expects from the rest of Glint ---- */

sl_state g;
sl_options sl_opts = {
    .port = 0,
    .height = 720,
    .fps = 60,
    .bitrate = 4000000u,
    /*
     * Lower limit for the encoder's quantiser (51 is the upper one). Decode
     * time follows the size of a key picture, and bright, detailed scenes
     * make large ones. 18 is Glint's value, for full-quality video; the
     * console's own Remote Play asks for 35. In a host test (x264, three
     * photographs) key pictures at 34 were a quarter to a tenth of their
     * size at 18 and decoded 1.1 to 1.5 times faster than at 30, while the
     * mean colour of LED-sized boxes moved by at most 0.82 of 255 levels.
     */
    .minqp = 34,
    .audio = 1,   /* the backend always opens the audio companion; we drop it */
    .audio_drain = 1,
};

static pthread_mutex_t g_lock = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t g_cond = PTHREAD_COND_INITIALIZER;

/* Stream headers, without start codes. */
static uint8_t g_sps[128], g_pps[128];
static size_t g_sps_len, g_pps_len;
static uint64_t g_header_gen;

/* Newest IDR picture waiting for the decoder (Annex-B). */
static uint8_t *g_pending;
static size_t g_pending_len, g_pending_cap;
static int g_have_pending;

static uint64_t g_last_key_ms;
static unsigned g_key_period_ms = 83;
static volatile int g_error_notified;

/* Counters for the periodic log line. */
static unsigned long g_frames_in, g_idr_in, g_decoded, g_dropped;
static uint64_t g_decode_ms;
static uint64_t g_idr_bytes;      /* size of every key picture handed to the decoder */
static size_t g_idr_max;
static unsigned long g_decoded_at_stats;
static uint64_t g_decode_ms_at_stats;

/* Second periodic line: what the capture thread spent since the previous one. */
static sl_capture_counts g_prev_counts;
static uint64_t g_prev_counts_ms;

/* Steps of the decoder thread in the CPU table; they follow the capture
 * thread's steps. */
enum { DEC_CPU_DECODE = SL_CPU_CAP_STAGES, DEC_CPU_SAMPLE, DEC_CPU_STAGES };
typedef char dec_cpu_steps_fit_in_table[DEC_CPU_STAGES <= WA_CPU_STAGES ? 1 : -1];

/* Third periodic line: which thread, and which step of it, used the CPU time
 * since the previous one. Percentages are of one core. When the clock tells
 * them apart, the system (kernel) time of each thread is named too. */
static void log_cpu_breakdown(uint64_t now)
{
    static uint64_t prev_wall, prev_proc;
    static uint64_t prev_thread[WA_CPU_THREAD_COUNT], prev_sys[WA_CPU_THREAD_COUNT];
    static uint64_t prev_step[WA_CPU_STAGES];
    static int whole_process_reported;

    uint64_t proc = wa_cpu_process_ns();
    /* This thread's reading first, so that all of them are from now. The
     * other threads publish theirs as they go. */
    (void)wa_cpu_self_ns(WA_CPU_THREAD_DECODER);
    uint64_t thread[WA_CPU_THREAD_COUNT], sys[WA_CPU_THREAD_COUNT], step[WA_CPU_STAGES];
    for (unsigned i = 0; i < WA_CPU_THREAD_COUNT; i++) {
        thread[i] = wa_cpu_thread_ns(i);
        sys[i] = wa_cpu_thread_sys_ns(i);
    }
    for (unsigned i = 0; i < WA_CPU_STAGES; i++)
        step[i] = wa_cpu_stage_ns(i);

    if (prev_wall && now > prev_wall) {
        /* CPU time, in nanoseconds, that is one percent of the interval. */
        double per_pct = (double)(now - prev_wall) * 10000.0;
        double total = proc > prev_proc ? (double)(proc - prev_proc) / per_pct : 0.0;
        if (!wa_cpu_threads_measured()) {
            wa_log("cpu: %.1f%% of a core; what each thread used is unknown here (%s)",
                   total, wa_cpu_clock_problem());
        } else {
            double t[WA_CPU_THREAD_COUNT], s[WA_CPU_STAGES], y[WA_CPU_THREAD_COUNT];
            for (unsigned i = 0; i < WA_CPU_THREAD_COUNT; i++) {
                t[i] = thread[i] > prev_thread[i] ? (double)(thread[i] - prev_thread[i]) / per_pct : 0.0;
                y[i] = sys[i] > prev_sys[i] ? (double)(sys[i] - prev_sys[i]) / per_pct : 0.0;
            }
            for (unsigned i = 0; i < WA_CPU_STAGES; i++)
                s[i] = step[i] > prev_step[i] ? (double)(step[i] - prev_step[i]) / per_pct : 0.0;
            /* The clocks count in ticks, so a difference can come out below
             * zero; it is then nothing. The picture is copied out by the
             * ReadVideo call itself, so the two steps are one here. */
            double cap_steps = s[SL_CPU_CAP_KEY] + s[SL_CPU_CAP_READ] + s[SL_CPU_CAP_COPY] +
                               s[SL_CPU_CAP_PUBLISH] + s[SL_CPU_CAP_AUDIO];
            double cap_other = t[WA_CPU_THREAD_CAPTURE] - cap_steps;
            if (cap_other < 0.0) cap_other = 0.0;
            double dec_steps = s[DEC_CPU_DECODE] + s[DEC_CPU_SAMPLE];
            double dec_other = t[WA_CPU_THREAD_DECODER] - dec_steps;
            if (dec_other < 0.0) dec_other = 0.0;
            double named = t[WA_CPU_THREAD_CAPTURE] + t[WA_CPU_THREAD_DECODER] +
                           t[WA_CPU_THREAD_MAIN] + t[WA_CPU_THREAD_WEBUI];
            double rest = total - named;
            if (rest < 0.0) rest = 0.0;
            char cap_sys[40], dec_sys[40], main_sys[40], webui_sys[40];
            if (wa_cpu_split_known()) {
                snprintf(cap_sys, sizeof(cap_sys), "system %.1f; ", y[WA_CPU_THREAD_CAPTURE]);
                snprintf(dec_sys, sizeof(dec_sys), "system %.1f; ", y[WA_CPU_THREAD_DECODER]);
                snprintf(main_sys, sizeof(main_sys), " (system %.1f)", y[WA_CPU_THREAD_MAIN]);
                snprintf(webui_sys, sizeof(webui_sys), " (system %.1f)", y[WA_CPU_THREAD_WEBUI]);
            } else {
                cap_sys[0] = dec_sys[0] = main_sys[0] = webui_sys[0] = '\0';
            }
            wa_log("cpu: %.1f%% of a core: capture %.1f%% (%sReadVideo %.1f, audio %.1f, "
                   "key request %.1f, publish %.1f, other %.1f) | decoder %.1f%% (%sdecode %.1f, "
                   "sampling %.1f, other %.1f) | main %.1f%%%s | webui %.1f%%%s | rest %.1f%%",
                   total, t[WA_CPU_THREAD_CAPTURE], cap_sys,
                   s[SL_CPU_CAP_READ] + s[SL_CPU_CAP_COPY],
                   s[SL_CPU_CAP_AUDIO], s[SL_CPU_CAP_KEY], s[SL_CPU_CAP_PUBLISH], cap_other,
                   t[WA_CPU_THREAD_DECODER], dec_sys, s[DEC_CPU_DECODE], s[DEC_CPU_SAMPLE], dec_other,
                   t[WA_CPU_THREAD_MAIN], main_sys, t[WA_CPU_THREAD_WEBUI], webui_sys, rest);
            if (!whole_process_reported && named > total * 1.25 + 1.0) {
                wa_log("cpu: the threads add up to more CPU time than the process used, "
                       "so their clocks probably count the whole process");
                whole_process_reported = 1;
            }
        }
    }
    prev_wall = now;
    prev_proc = proc;
    memcpy(prev_thread, thread, sizeof(prev_thread));
    memcpy(prev_sys, sys, sizeof(prev_sys));
    memcpy(prev_step, step, sizeof(prev_step));
}

static void log_capture_counts(uint64_t now)
{
    sl_capture_counts c;
    sl_capture_get_counts(&c);
    double sec = g_prev_counts_ms ? (double)(now - g_prev_counts_ms) / 1000.0 : 0.0;
    if (sec > 0.0) {
        uint64_t frames = c.frames - g_prev_counts.frames;
        uint64_t rv_ms = c.call_ms_sum - g_prev_counts.call_ms_sum;
#define PER_SEC(field) ((double)(c.field - g_prev_counts.field) / sec)
        /* The parts of the remote calls were timed on one call in sixteen. */
#define CALL_CPU(field) (PER_SEC(field) * SL_INJECT_TIMING_EVERY / 10000000.0)
        wa_log("capture: %.1f frames/s, trampoline %.1f calls/s (calls cost %.1f%% of a core: "
               "credentials %.1f, protection %.1f, ptrace %.1f, waiting %.1f, other %.1f), "
               "%.0f ptrace/s, %.0f cred/s, %.0f polls/s, audio %.1f drains/s (%.0f KB/s), "
               "ReadVideo %.1f ms avg, %u ms max, cpu %.1f%%",
               PER_SEC(frames), PER_SEC(calls),
               CALL_CPU(cpu_cred_ns) + CALL_CPU(cpu_prot_ns) + CALL_CPU(cpu_ptrace_ns) +
                   CALL_CPU(cpu_wait_ns) + CALL_CPU(cpu_other_ns),
               CALL_CPU(cpu_cred_ns), CALL_CPU(cpu_prot_ns), CALL_CPU(cpu_ptrace_ns),
               CALL_CPU(cpu_wait_ns), CALL_CPU(cpu_other_ns),
               PER_SEC(ptrace_steps), PER_SEC(cred_changes), PER_SEC(polls),
               PER_SEC(audio_drains), PER_SEC(audio_bytes) / 1024.0,
               frames ? (double)rv_ms / (double)frames : 0.0, (unsigned)c.call_ms_max,
               (double)wa_cpu_load_percent());
#undef CALL_CPU
#undef PER_SEC
    }
    g_prev_counts = c;
    g_prev_counts_ms = now;
}

int sl_server_start(uint16_t port, uint32_t bitrate, uint16_t height, uint32_t fps,
                    const uint8_t *sps, size_t sps_len, const uint8_t *pps, size_t pps_len)
{
    (void)port;
    (void)fps;
    if (sps_len > sizeof(g_sps) || pps_len > sizeof(g_pps)) return -1;
    pthread_mutex_lock(&g_lock);
    memcpy(g_sps, sps, sps_len);
    memcpy(g_pps, pps, pps_len);
    g_sps_len = sps_len;
    g_pps_len = pps_len;
    g_header_gen++;
    g_last_key_ms = 0;  /* ask for an IDR right away */
    pthread_mutex_unlock(&g_lock);
    g.running = 1;
    /* The encoder can keep other settings than these; the first picture's
     * size and the key picture sizes below show what it actually delivers. */
    wa_log("capture: encoder opened, %up and %u bit/s requested, sps %zu B, pps %zu B",
           (unsigned)height, (unsigned)bitrate, sps_len, pps_len);
    return 0;
}

int sl_server_running(void)
{
    return g.running;
}

void sl_h264_publish(const uint8_t *data, size_t len, uint32_t pts)
{
    (void)pts;
    g_frames_in++;
    if (!h264_has_idr(data, len)) return;
    g_idr_in++;
    pthread_mutex_lock(&g_lock);
    if (g_pending_cap < len) {
        uint8_t *bigger = realloc(g_pending, len);
        if (!bigger) {
            pthread_mutex_unlock(&g_lock);
            return;
        }
        g_pending = bigger;
        g_pending_cap = len;
    }
    if (g_have_pending) g_dropped++;  /* decoder still busy: newest wins */
    memcpy(g_pending, data, len);
    g_pending_len = len;
    g_have_pending = 1;
    pthread_cond_signal(&g_cond);
    pthread_mutex_unlock(&g_lock);
}

int sl_audio_configure(const char *codec, int channels, int rate)
{
    (void)codec; (void)channels; (void)rate;
    return 0;
}

int sl_audio_publish(const void *data, size_t len, uint32_t pts)
{
    (void)data; (void)len; (void)pts;
    return 0;
}

void sl_h264_discontinuity(void)
{
    pthread_mutex_lock(&g_lock);
    g_last_key_ms = 0;
    pthread_mutex_unlock(&g_lock);
}

int sl_take_keyframe_request(void)
{
    uint64_t now = wa_now_ms();
    int due;
    pthread_mutex_lock(&g_lock);
    due = now - g_last_key_ms >= g_key_period_ms;
    if (due) g_last_key_ms = now;
    pthread_mutex_unlock(&g_lock);
    return due;
}

int sl_take_restart_request(void) { return 0; }
int sl_take_profile_request(uint16_t *height) { (void)height; return 0; }
void sl_profile_applied(uint16_t height) { (void)height; }
void sl_profile_failed(void) {}

uint64_t sl_now_ms(void) { return wa_now_ms(); }
void sl_sleep_ms(unsigned ms) { wa_sleep_ms(ms); }
const char *sl_data_dir(void) { return "/data/glint"; }

/* The capture thread's CPU time, for the breakdown in the log. */
void sl_cpu_thread_attach(void) { wa_cpu_thread_attach(WA_CPU_THREAD_CAPTURE); }
uint64_t sl_cpu_thread_ns(void) { return wa_cpu_self_ns(WA_CPU_THREAD_CAPTURE); }
void sl_cpu_stage_add(unsigned stage, uint64_t ns) { wa_cpu_stage_add(stage, ns); }

void sl_notify(int error, const char *fmt, ...)
{
    char text[256];
    va_list args;
    va_start(args, fmt);
    vsnprintf(text, sizeof(text), fmt, args);
    va_end(args);
    if (error) g_error_notified = 1;
    wa_notify("%s", text);
}

int sl_error_notified(void) { return g_error_notified; }

/* ---- decoder thread ---- */

static pthread_t g_dec_thread;
static int g_dec_active;
static volatile int g_dec_quit;
static wa_frame_cb g_cb;
static void *g_user;
static int g_threads;

static size_t put_nal(uint8_t *dst, const uint8_t *nal, size_t len)
{
    dst[0] = 0; dst[1] = 0; dst[2] = 0; dst[3] = 1;
    memcpy(dst + 4, nal, len);
    return len + 4;
}

static void *decoder_main(void *arg)
{
    (void)arg;
    wa_cpu_thread_attach(WA_CPU_THREAD_DECODER);
    h264dec *dec = h264dec_open(g_threads);
    if (!dec) {
        wa_notify("WLED Ambient: the H.264 decoder failed to start.");
        return NULL;
    }
    uint8_t *au = NULL;
    size_t au_cap = 0;
    uint64_t last_stats = wa_now_ms();
    sl_capture_get_counts(&g_prev_counts);
    g_prev_counts_ms = last_stats;

    for (;;) {
        pthread_mutex_lock(&g_lock);
        while (!g_have_pending && !g_dec_quit) pthread_cond_wait(&g_cond, &g_lock);
        if (g_dec_quit) {
            pthread_mutex_unlock(&g_lock);
            break;
        }
        /* SPS + PPS + the picture, so every IDR decodes on its own. */
        size_t need = g_sps_len + g_pps_len + 8 + g_pending_len;
        if (au_cap < need) {
            uint8_t *bigger = realloc(au, need);
            if (!bigger) {
                g_have_pending = 0;
                pthread_mutex_unlock(&g_lock);
                continue;
            }
            au = bigger;
            au_cap = need;
        }
        size_t n = put_nal(au, g_sps, g_sps_len);
        n += put_nal(au + n, g_pps, g_pps_len);
        const size_t idr_len = g_pending_len;
        memcpy(au + n, g_pending, idr_len);
        n += idr_len;
        g_have_pending = 0;
        pthread_mutex_unlock(&g_lock);

        uint64_t t0 = wa_now_ms();
        uint64_t cpu_at = wa_cpu_self_ns(WA_CPU_THREAD_DECODER);
        wa_frame f;
        int rc = h264dec_decode(dec, au, n, &f);
        uint64_t cpu_now = wa_cpu_self_ns(WA_CPU_THREAD_DECODER);
        wa_cpu_stage_add(DEC_CPU_DECODE, cpu_now - cpu_at);
        g_decode_ms += wa_now_ms() - t0;
        if (rc == 1) {
            if (g_decoded++ == 0) {
                wa_log("capture: first picture %dx%d", f.width, f.height);
                if (f.height != sl_opts.height)
                    wa_log("capture: the encoder delivers %ux%u pictures, not the %up asked for",
                           (unsigned)f.width, (unsigned)f.height, (unsigned)sl_opts.height);
            }
            g_idr_bytes += idr_len;
            if (idr_len > g_idr_max) g_idr_max = idr_len;
            g_cb(&f, g_user);
        }
        /* Colours of the LEDs from the new picture (the callback above). */
        wa_cpu_stage_add(DEC_CPU_SAMPLE, wa_cpu_self_ns(WA_CPU_THREAD_DECODER) - cpu_now);

        uint64_t now = wa_now_ms();
        if (now - last_stats >= 10000) {
            unsigned long decoded_now = g_decoded - g_decoded_at_stats;
            uint64_t decode_ms_now = g_decode_ms - g_decode_ms_at_stats;
            wa_log("capture: %lu frames, %lu IDR, %lu decoded (%.1f ms avg, %.1f ms last 10 s), "
                   "%lu dropped, key pictures %.1f KB avg, %.1f KB max",
                   g_frames_in, g_idr_in, g_decoded,
                   g_decoded ? (double)g_decode_ms / (double)g_decoded : 0.0,
                   decoded_now ? (double)decode_ms_now / (double)decoded_now : 0.0,
                   g_dropped,
                   g_decoded ? (double)g_idr_bytes / (double)g_decoded / 1024.0 : 0.0,
                   (double)g_idr_max / 1024.0);
            g_decoded_at_stats = g_decoded;
            g_decode_ms_at_stats = g_decode_ms;
            log_capture_counts(now);
            log_cpu_breakdown(now);
            last_stats = now;
        }
    }
    free(au);
    h264dec_close(dec);
    return NULL;
}

/* ---- wa_capture interface ---- */

static int g_sl_platform_inited;

static int glint_start(const wa_config *cfg, wa_frame_cb cb, void *user)
{
    g_cb = cb;
    g_user = user;
    g_threads = cfg->decode_threads;
    g_key_period_ms = (unsigned)(1000.0f / cfg->sample_hz);
    sl_opts.bitrate = cfg->capture_bitrate;
    sl_opts.audio_drain = cfg->capture_audio_drain > 0 ? cfg->capture_audio_drain : 0;
    if (cfg->capture_height == 720 || cfg->capture_height == 1080 || cfg->capture_height == 1440)
        sl_opts.height = (uint16_t)cfg->capture_height;
    else
        sl_opts.height = 720;

    if (!g_sl_platform_inited) {
        pthread_mutex_init(&g.lock, NULL);
        pthread_cond_init(&g.cond, NULL);
        g_sl_platform_inited = 1;
    }
    snprintf(g.platform, sizeof(g.platform), "PS5");

    g_dec_quit = 0;
    if (pthread_create(&g_dec_thread, NULL, decoder_main, NULL) != 0) return -1;
    g_dec_active = 1;

    if (sl_capture_start() != 0) {
        wa_log("capture: could not start Glint's capture thread");
        return -1;
    }
    char drain[32];
    if (sl_opts.audio_drain <= 0)
        snprintf(drain, sizeof(drain), "off");
    else if (sl_opts.audio_drain == 1)
        snprintf(drain, sizeof(drain), "every frame");
    else
        snprintf(drain, sizeof(drain), "every %d frames", sl_opts.audio_drain);
    wa_log("capture: console encoder via libSceAvcap2, target %dp, IDR every %u ms, %u bit/s, audio drain %s",
           cfg->capture_height, g_key_period_ms, (unsigned)cfg->capture_bitrate, drain);
    return 0;
}

static void glint_stop(void)
{
    sl_capture_stop();
    if (g_dec_active) {
        pthread_mutex_lock(&g_lock);
        g_dec_quit = 1;
        pthread_cond_signal(&g_cond);
        pthread_mutex_unlock(&g_lock);
        pthread_join(g_dec_thread, NULL);
        g_dec_active = 0;
    }
    free(g_pending);
    g_pending = NULL;
    g_pending_cap = 0;
}

static int glint_failed(void)
{
    return sl_capture_failed();
}

const wa_capture wa_capture_glint = { "glint", glint_start, glint_stop, glint_failed };
