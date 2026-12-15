/*
 * ps5-wled-ambient — WLED DDP ambient lighting from a jailbroken PS5
 */
#include "capture.h"
#include "color.h"
#include "config.h"
#include "ddp.h"
#include "hfr.h"
#include "layout_test.h"
#include "led_layout.h"
#include "log.h"
#include "runtime.h"
#include "service.h"
#include "sampler.h"
#include "stop.h"
#include "cpu_load.h"
#include "webui.h"

#include <math.h>
#include <pthread.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>

#ifdef WA_PS5
int sceKernelSetProcessName(const char *name) __attribute__((weak));
#endif

static volatile int g_quit;
static wa_config g_cfg;
static const char *g_config_path;
static wa_led_layout g_layout;

static pthread_mutex_t g_frame_lock = PTHREAD_MUTEX_INITIALIZER;
static float g_target[WA_MAX_LEDS][3];
static uint64_t g_last_frame_ms;
static unsigned long g_frames;
static int capture_running;

static void on_signal(int sig)
{
    (void)sig;
    g_quit = 1;
}

static void on_frame(const wa_frame *f, void *user)
{
    (void)user;
    float rgb[WA_MAX_LEDS][3];
    sampler_measure(&g_cfg, &g_layout, f, rgb);
    pthread_mutex_lock(&g_frame_lock);
    memcpy(g_target, rgb, sizeof(float) * 3 * (size_t)g_layout.count);
    g_last_frame_ms = wa_now_ms();
    g_frames++;
    pthread_mutex_unlock(&g_frame_lock);
}

static const char *default_config_path(void)
{
#ifdef WA_PS5
    return WA_DATA_DIR "/config.ini";
#else
    return "config/wled_ambient.ini";
#endif
}

static int reload_config_if_changed(const char *path, struct stat *st)
{
    if (g_cfg.config_reload_s <= 0)
        return 0;
    struct stat now;
    if (stat(path, &now) != 0)
        return 0;
    if (st->st_size == now.st_size && st->st_mtime == now.st_mtime)
        return 0;
    *st = now;
    char err[256];
    if (wa_runtime_reload(path, &g_cfg, &g_layout, err, sizeof(err)) != 0) {
        wa_log("config reload failed: %s", err);
        return -1;
    }
    wa_log("config reloaded (%d LEDs)", g_layout.count);
    return 1;
}

static void send_strip_rgb(uint8_t *rgb)
{
    color_apply_order(&g_cfg, rgb, g_layout.count);
    ddp_send_rgb(g_cfg.wled_host, g_cfg.wled_port, rgb, g_layout.count);
}

static void send_black_once(void)
{
    uint8_t rgb[3 * WA_MAX_LEDS];
    memset(rgb, 0, (size_t)g_layout.count * 3);
    send_strip_rgb(rgb);
}

static void tick_layout_test(uint64_t now)
{
    uint8_t rgb[3 * WA_MAX_LEDS];
    layout_test_frame(&g_layout, rgb, now);
    send_strip_rgb(rgb);
}

static int hfr_was_off;

static int capture_begin(const wa_capture *cap)
{
    if (capture_running)
        return 0;
    hfr_was_off = 0;
    if (g_cfg.hfr_off && cap && !strcmp(g_cfg.capture, "glint")) {
        hfr_off();
        hfr_was_off = 1;
    }
    if (cap && cap->start(&g_cfg, on_frame, NULL) != 0) {
        if (hfr_was_off)
            hfr_restore();
        hfr_was_off = 0;
        wa_notify("WLED Ambient: capture could not start");
        return -1;
    }
    pthread_mutex_lock(&g_frame_lock);
    g_frames = 0;
    g_last_frame_ms = 0;
    memset(g_target, 0, sizeof(g_target));
    pthread_mutex_unlock(&g_frame_lock);
    capture_running = 1;
    return 0;
}

static void capture_end(const wa_capture *cap)
{
    if (!capture_running)
        return;
    if (cap)
        cap->stop();
    if (hfr_was_off)
        hfr_restore();
    hfr_was_off = 0;
    capture_running = 0;
}

static int rgb_unchanged(const uint8_t *a, const uint8_t *b, int nbytes)
{
    return memcmp(a, b, (size_t)nbytes) == 0;
}

static uint8_t g_tick_prev_out[3 * WA_MAX_LEDS];
static int g_tick_prev_valid;
static unsigned long g_tick_last_smooth_frames;
static uint64_t g_tick_next_wake_ms;

static void tick_live_reset(void)
{
    g_tick_prev_valid = 0;
    g_tick_last_smooth_frames = 0;
    g_tick_next_wake_ms = 0;
}

static void tick_live_wait_period(unsigned period_ms)
{
    uint64_t now = wa_now_ms();
    if (g_tick_next_wake_ms == 0 || now > g_tick_next_wake_ms + (uint64_t)period_ms * 4u)
        g_tick_next_wake_ms = now + period_ms;
    else
        g_tick_next_wake_ms += period_ms;
    now = wa_now_ms();
    if (now < g_tick_next_wake_ms)
        wa_sleep_ms((unsigned)(g_tick_next_wake_ms - now));
    else
        wa_sleep_ms(1);
}

static void tick_live(const wa_capture *cap, float current[][3], uint8_t *out, uint64_t *last_tick,
                      unsigned long *sends, uint64_t *next_status)
{
    uint64_t now = wa_now_ms();
    float hz = g_cfg.update_hz;
    if (hz > g_cfg.sample_hz * 3.0f)
        hz = g_cfg.sample_hz * 3.0f;
    if (hz < 1.0f)
        hz = 1.0f;
    unsigned period_ms = (unsigned)(1000.0f / hz);
    if (period_ms < 8u)
        period_ms = 8u;

    if (cap && cap->failed()) {
        wa_notify("WLED Ambient: encoder refused capture — reboot PS5, load from Home");
        wa_service_set_mode_name("stop");
        tick_live_wait_period(period_ms < 100u ? 100u : period_ms);
        return;
    }

    if (g_tick_next_wake_ms != 0 && now < g_tick_next_wake_ms) {
        wa_sleep_ms((unsigned)(g_tick_next_wake_ms - now));
        now = wa_now_ms();
    }

    pthread_mutex_lock(&g_frame_lock);
    uint64_t last_frame = g_last_frame_ms;
    float target[WA_MAX_LEDS][3];
    memcpy(target, g_target, sizeof(float) * 3 * (size_t)g_layout.count);
    unsigned long frames = g_frames;
    pthread_mutex_unlock(&g_frame_lock);

    int have_pic =
        last_frame != 0 && now - last_frame < (uint64_t)g_cfg.idle_timeout_s * 1000u;

    if (!have_pic) {
        if (period_ms < 100u)
            period_ms = 100u;
    }

    if (have_pic && frames == g_tick_last_smooth_frames && g_tick_prev_valid) {
        float max_d = 0.f;
        for (int i = 0; i < g_layout.count; i++) {
            for (int c = 0; c < 3; c++) {
                float d = (float)fabs(target[i][c] - current[i][c]);
                if (d > max_d)
                    max_d = d;
            }
        }
        if (max_d < 0.004f) {
            tick_live_wait_period(period_ms);
            return;
        }
    }
    g_tick_last_smooth_frames = frames;

    float dt = (float)(now - *last_tick);
    *last_tick = now;
    float alpha = color_smooth_alpha(g_cfg.smoothing_ms, dt);

    for (int i = 0; i < g_layout.count; i++) {
        if (have_pic)
            color_smooth(target[i], current[i], alpha);
        else {
            float zero[3] = {0, 0, 0};
            color_smooth(zero, current[i], alpha);
        }
        uint8_t px[3];
        color_finish_rgb(&g_cfg, current[i], px);
        out[i * 3 + 0] = px[0];
        out[i * 3 + 1] = px[1];
        out[i * 3 + 2] = px[2];
    }

    int nbytes = g_layout.count * 3;
    if (!g_tick_prev_valid || !rgb_unchanged(out, g_tick_prev_out, nbytes)) {
        memcpy(g_tick_prev_out, out, (size_t)nbytes);
        g_tick_prev_valid = 1;
        send_strip_rgb(out);
        (*sends)++;
    }

    if (now >= *next_status) {
        float top, bottom;
        sampler_last_crop(&top, &bottom);
        wa_log("status: %lu sends, %lu frames, svc=live, crop %.0f%%-%.0f%%, cpu %.1f%%", *sends, frames,
               (double)(top * 100), (double)(bottom * 100), (double)wa_cpu_load_percent());
        *next_status = now + 30000;
    }

    tick_live_wait_period(period_ms);
}

int main(int argc, char **argv)
{
#ifdef WA_PS5
    /* ps5-payload-manager Active Processes: app_id==0 and name ends with ".elf"
     * (see process_mgr.c is_user_daemon). Keep <=19 chars (pldmgr UI). */
    if (sceKernelSetProcessName)
        sceKernelSetProcessName("WledAmbient.elf");
#endif

    g_config_path = default_config_path();
    int run_seconds = 0;
    for (int i = 1; i < argc; i++) {
        if (!strcmp(argv[i], "--config") && i + 1 < argc)
            g_config_path = argv[++i];
        else if (!strcmp(argv[i], "--seconds") && i + 1 < argc)
            run_seconds = atoi(argv[++i]);
        else if (!strcmp(argv[i], "--test"))
            wa_service_set_mode_name("test");
        else if (!strcmp(argv[i], "--live"))
            wa_service_set_mode_name("live");
    }

    signal(SIGINT, on_signal);
    signal(SIGTERM, on_signal);
    signal(SIGPIPE, SIG_IGN);

    char err[256];
    config_defaults(&g_cfg);
    int loaded = config_load(g_config_path, &g_cfg, err, sizeof(err));
    if (loaded < 0) {
        wa_notify("WLED Ambient: %s", err);
        return 1;
    }
    if (loaded > 0) {
#ifdef WA_PS5
        mkdir(WA_DATA_DIR, 0755);
        config_save(g_config_path, &g_cfg, err, sizeof(err));
        wa_log("wrote default %s", g_config_path);
#else
        wa_log("using defaults (no %s)", g_config_path);
#endif
    }
    if (config_validate(&g_cfg, err, sizeof(err)) != 0) {
        wa_notify("WLED Ambient: %s", err);
        return 1;
    }
    if (led_layout_build(&g_cfg, &g_layout, err, sizeof(err)) != 0) {
        wa_notify("WLED Ambient: %s", err);
        return 1;
    }

#ifdef WA_PS5
    char logpath[128];
    snprintf(logpath, sizeof(logpath), "%s/log.txt", WA_DATA_DIR);
    wa_log_open(logpath);
#endif
    /* The main thread's CPU time goes into the periodic breakdown in the log. */
    wa_cpu_thread_attach(WA_CPU_THREAD_MAIN);

    const wa_capture *cap = NULL;
#ifdef WA_HAVE_GLINT
    cap = capture_by_name("glint");
#endif
    if (!cap)
        cap = capture_by_name("test");

    webui_start(&g_cfg, &g_layout, g_config_path);

    if (g_cfg.auto_start_live && g_cfg.wled_host[0])
        wa_service_set_mode_name("live");
    else if (g_cfg.auto_start_live && !g_cfg.wled_host[0])
        wa_log("auto_start_live: waiting for WLED IP in config");

    wa_notify("WLED Ambient " WA_VERSION " — Web UI http://<ps5-ip>:%u/",
              (unsigned)g_cfg.webui_port);
    if (!g_cfg.wled_host[0] && g_cfg.webui_enable)
        wa_notify("Set WLED IP in the Web UI — ambilight starts automatically when saved");

    float current[WA_MAX_LEDS][3];
    memset(current, 0, sizeof(current));
    uint8_t out[3 * WA_MAX_LEDS];
    uint64_t last_tick = wa_now_ms();
    uint64_t last_check = last_tick;
    uint64_t next_status = last_tick + 30000;
    unsigned long sends = 0;
    struct stat cfg_st;
    memset(&cfg_st, 0, sizeof(cfg_st));
    const uint64_t deadline = run_seconds > 0 ? wa_now_ms() + (uint64_t)run_seconds * 1000u : 0;

    /* Force a stopped→live edge on the first loop when auto-start requested live mode. */
    wa_service_mode prev_mode = WA_SVC_STOPPED;

    while (!g_quit) {
        if (deadline && wa_now_ms() >= deadline)
            break;

        uint64_t now = wa_now_ms();
        if (now - last_check >= 1000) {
            last_check = now;
            wa_cpu_load_tick();
            if (wa_stop_requested()) {
                wa_log("stop file");
                break;
            }
            reload_config_if_changed(g_config_path, &cfg_st);
        }

        wa_service_mode mode = wa_service_get_mode();

        if (mode != prev_mode) {
            if (prev_mode == WA_SVC_LIVE)
                capture_end(cap);
            if (mode == WA_SVC_LIVE) {
                tick_live_reset();
                if (capture_begin(cap) != 0) {
                    wa_service_set_mode_name("stop");
                    mode = WA_SVC_STOPPED;
                }
            }
            if (mode == WA_SVC_STOPPED)
                send_black_once();
            prev_mode = mode;
            wa_log("service: %s", wa_service_mode_name(mode));
        }

        switch (mode) {
        case WA_SVC_STOPPED:
            wa_sleep_ms(150);
            break;
        case WA_SVC_LAYOUT_TEST:
            tick_layout_test(now);
            wa_sleep_ms(80);
            break;
        case WA_SVC_LIVE:
            if (capture_running)
                tick_live(cap, current, out, &last_tick, &sends, &next_status);
            else
                wa_sleep_ms(50);
            break;
        }
    }

    capture_end(cap);
    send_black_once();
    webui_stop();
    ddp_close();
    wa_log_close();
    wa_notify("WLED Ambient stopped.");
    return 0;
}