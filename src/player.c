// ---------------------------------------------------------------------------
// player.c – libmpv Render-API Wrapper
// ---------------------------------------------------------------------------
#include "player.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "gl_compat.h"
#include "display.h"
#ifdef SEC3D_USE_SDL
#include <SDL2/SDL.h>
#endif

static void *(*g_gl_get_proc)(void *ctx, const char *name) = NULL;
static void *g_gl_get_proc_ctx = NULL;
static void (*g_wakeup_notify)(void) = NULL;

void player_set_gl_proc_loader(void *(*fn)(void *ctx, const char *name), void *ctx)
{
    g_gl_get_proc = fn;
    g_gl_get_proc_ctx = ctx;
}

void player_set_wakeup_notify(void (*fn)(void))
{
    g_wakeup_notify = fn;
}

// ---------------------------------------------------------------------------
// Interne Callbacks (werden von mpv's internem Thread aufgerufen)
// ---------------------------------------------------------------------------

// Wird aufgerufen wenn mpv Events im Queue hat (Pause, EOF, Fehler, ...).
// Wir signalisieren den Hauptthread via SDL_PushEvent.
static void wakeup_callback(void *ctx)
{
    (void)ctx;
    if (g_wakeup_notify) {
        g_wakeup_notify();
        return;
    }
    display_global_signal_wakeup();
#ifdef SEC3D_USE_SDL
    SDL_Event event;
    SDL_zero(event);
    event.type = SDL_USEREVENT;
    event.user.code = 0;
    SDL_PushEvent(&event);
#endif
}

// Wird aufgerufen wenn mpv einen neuen Frame rendern möchte.
// Nur ein atomares Flag setzen – keine GL-Calls hier erlaubt!
static void render_update_callback(void *ctx)
{
    Player *p = (Player *)ctx;
    atomic_store(&p->render_update_flag, 1);
}

// ---------------------------------------------------------------------------
// GL-Prozesszeiger-Loader (von mpv benötigt)
// ---------------------------------------------------------------------------
static void *get_proc_address_mpv(void *ctx, const char *name)
{
    if (g_gl_get_proc)
        return g_gl_get_proc(g_gl_get_proc_ctx, name);
#ifdef SEC3D_USE_SDL
    (void)ctx;
    return SDL_GL_GetProcAddress(name);
#else
    (void)ctx;
    (void)name;
    return NULL;
#endif
}

// ---------------------------------------------------------------------------
// player_create
// ---------------------------------------------------------------------------
Player *player_create(void)
{
    Player *p = (Player *)calloc(1, sizeof(Player));
    if (!p) return NULL;

    atomic_init(&p->render_update_flag, 0);
    atomic_init(&p->wakeup_flag, 0);

    p->mpv = mpv_create();
    if (!p->mpv) {
        fprintf(stderr, "[player] mpv_create() fehlgeschlagen\n");
        free(p);
        return NULL;
    }

    // --- mpv Optionen setzen ------------------------------------------------
    // Hardware-Dekodierung (Rock 5B: rkmpp via ffmpeg-rockchip)
    mpv_set_option_string(p->mpv, "hwdec", "rkmpp");
    mpv_set_option_string(p->mpv, "vd-lavc-threads", "1");

    // Video soll NUR in unser FBO gerendert werden (kein eigenes Fenster)
    mpv_set_option_string(p->mpv, "vo", "libmpv");

    // Kein Letterboxing: Video füllt FBO = gleiche Fläche wie Lentikular-Shader
    mpv_set_option_string(p->mpv, "keepaspect", "no");

    // Keep-open: nach Ende des Videos pausiert bleiben statt zu beenden
    mpv_set_option_string(p->mpv, "keep-open", "yes");

    // Loop: Standbild / kurze Videos endlos wiederholen
    // (keine Auswirkung auf normale Videos mit keep-open=yes)
    mpv_set_option_string(p->mpv, "loop-file", "inf");

    // Loglevel (auf "warn" für Production, "debug" zum Debuggen)
    mpv_set_option_string(p->mpv, "msg-level", "all=warn");

    /* DRM/KMS: kein JACK/Pulse — blockiert sonst den GL-Thread (play-drm.sh: --no-audio). */
    if (getenv("SEC3D_NO_AUDIO")) {
        mpv_set_option_string(p->mpv, "audio", "no");
        mpv_set_option_string(p->mpv, "ao", "null");
        /* Wie mp3d-mpv40/play.sh — flüssig @ 4K60 TTY/DRM */
        mpv_set_option_string(p->mpv, "video-sync", "display-desync");
        mpv_set_option_string(p->mpv, "framedrop", "vo");
        mpv_set_option_string(p->mpv, "scale", "bilinear");
        mpv_set_option_string(p->mpv, "dscale", "bilinear");
        mpv_set_option_string(p->mpv, "cscale", "bilinear");
        mpv_set_option_string(p->mpv, "dither", "no");
        mpv_set_option_string(p->mpv, "deband", "no");
        mpv_set_option_string(p->mpv, "correct-downscaling", "no");
        mpv_set_option_string(p->mpv, "linear-downscaling", "no");
        mpv_set_option_string(p->mpv, "video-latency-hacks", "yes");
        mpv_set_option_string(p->mpv, "opengl-swapinterval", "0");
        mpv_set_option_string(p->mpv, "vd-lavc-threads", "1");
        mpv_set_option_string(p->mpv, "hwdec-extra-frames", "24");
        fprintf(stderr,
            "[player] sync=display-desync framedrop=vo (Referenz: mp3d play.sh)\n");
    }

    // Wakeup-Callback für Event-Signaling
    mpv_set_wakeup_callback(p->mpv, wakeup_callback, NULL);

    // mpv initialisieren
    if (mpv_initialize(p->mpv) < 0) {
        fprintf(stderr, "[player] mpv_initialize() fehlgeschlagen\n");
        mpv_destroy(p->mpv);
        free(p);
        return NULL;
    }

    fprintf(stderr, "[player] mpv initialisiert\n");
    return p;
}

// ---------------------------------------------------------------------------
// player_init_render  (MUSS aus dem GL-Thread aufgerufen werden!)
// ---------------------------------------------------------------------------
bool player_init_render(Player *p)
{
    return player_init_render_drm(p, NULL);
}

bool player_init_render_drm(Player *p, const Sec3dDrmMpvParams *drm)
{
    mpv_opengl_init_params gl_init_params = {
        .get_proc_address       = get_proc_address_mpv,
        .get_proc_address_ctx   = NULL,
    };

    mpv_opengl_drm_params_v2 drm_params = {0};
    if (drm) {
        drm_params.fd = drm->fd;
        drm_params.crtc_id = drm->crtc_id;
        drm_params.connector_id = drm->connector_id;
        drm_params.render_fd = drm->render_fd;
        drm_params.atomic_request_ptr = NULL;
        fprintf(stderr,
            "[player] DRM-Interop: card=%d render=%d crtc=%d conn=%d\n",
            drm_params.fd, drm_params.render_fd,
            drm_params.crtc_id, drm_params.connector_id);
    }

    mpv_render_param params[] = {
        { MPV_RENDER_PARAM_API_TYPE,           MPV_RENDER_API_TYPE_OPENGL },
        { MPV_RENDER_PARAM_OPENGL_INIT_PARAMS, &gl_init_params            },
        drm ? (mpv_render_param){ MPV_RENDER_PARAM_DRM_DISPLAY_V2, &drm_params }
            : (mpv_render_param){ MPV_RENDER_PARAM_INVALID, 0 },
        { MPV_RENDER_PARAM_INVALID,             0                         },
    };

    int err = mpv_render_context_create(&p->render_ctx, p->mpv, params);
    if (err < 0) {
        fprintf(stderr, "[player] mpv_render_context_create() Fehler: %s\n",
                mpv_error_string(err));
        return false;
    }

    // Render-Update-Callback: meldet wenn ein neues Frame bereit ist
    mpv_render_context_set_update_callback(p->render_ctx,
                                           render_update_callback, p);

    fprintf(stderr, "[player] mpv Render-Context erstellt (OpenGL)\n");
    return true;
}

// ---------------------------------------------------------------------------
// player_destroy
// ---------------------------------------------------------------------------
void player_destroy(Player *p)
{
    if (!p) return;
    if (p->render_ctx) {
        mpv_render_context_free(p->render_ctx);
        p->render_ctx = NULL;
    }
    if (p->mpv) {
        mpv_command_string(p->mpv, "quit");
        bool shutdown = false;
        for (int i = 0; i < 300; i++) {
            mpv_event *ev = mpv_wait_event(p->mpv, 0.01);
            if (ev->event_id == MPV_EVENT_SHUTDOWN) {
                shutdown = true;
                break;
            }
        }
        if (shutdown)
            mpv_destroy(p->mpv);
        else {
            fprintf(stderr, "[player] mpv quit timeout — erzwinge mpv_destroy\n");
            mpv_destroy(p->mpv);
        }
        p->mpv = NULL;
    }
    free(p);
}

// ---------------------------------------------------------------------------
// player_load_file
// ---------------------------------------------------------------------------
void player_load_file(Player *p, const char *path)
{
    // mpv-Kommando: loadfile <path> replace
    const char *cmd[] = { "loadfile", path, "replace", NULL };
    int err = mpv_command_async(p->mpv, 0, cmd);
    if (err < 0) {
        fprintf(stderr, "[player] loadfile Fehler: %s\n", mpv_error_string(err));
    } else {
        fprintf(stderr, "[player] Lade: %s\n", path);
    }
}

// ---------------------------------------------------------------------------
// player_toggle_pause
// ---------------------------------------------------------------------------
void player_toggle_pause(Player *p)
{
    const char *cmd[] = { "cycle", "pause", NULL };
    mpv_command_async(p->mpv, 0, cmd);
}

// ---------------------------------------------------------------------------
// player_seek
// ---------------------------------------------------------------------------
void player_seek(Player *p, double seconds)
{
    char buf[32];
    snprintf(buf, sizeof(buf), "%.2f", seconds);
    const char *cmd[] = { "seek", buf, "relative", NULL };
    mpv_command_async(p->mpv, 0, cmd);
}

// ---------------------------------------------------------------------------
// player_seek_absolute
// ---------------------------------------------------------------------------
void player_seek_absolute(Player *p, double seconds)
{
    char buf[32];
    snprintf(buf, sizeof(buf), "%.2f", seconds);
    const char *cmd[] = { "seek", buf, "absolute", NULL };
    mpv_command_async(p->mpv, 0, cmd);
}

// ---------------------------------------------------------------------------
// player_seek_fraction
// ---------------------------------------------------------------------------
void player_seek_fraction(Player *p, double fraction)
{
    if (fraction < 0.0) fraction = 0.0;
    if (fraction > 1.0) fraction = 1.0;
    char buf[32];
    snprintf(buf, sizeof(buf), "%.1f%%", fraction * 100.0);
    const char *cmd[] = { "seek", buf, "absolute-percent", NULL };
    mpv_command_async(p->mpv, 0, cmd);
}

// ---------------------------------------------------------------------------
// player_set_pause
// ---------------------------------------------------------------------------
void player_set_pause(Player *p, bool paused)
{
    int flag = paused ? 1 : 0;
    mpv_set_property_async(p->mpv, 0, "pause", MPV_FORMAT_FLAG, &flag);
}

// ---------------------------------------------------------------------------
// player_volume_delta
// ---------------------------------------------------------------------------
void player_volume_delta(Player *p, double delta)
{
    char buf[32];
    snprintf(buf, sizeof(buf), "%+.0f", delta);
    const char *cmd[] = { "add", "volume", buf, NULL };
    mpv_command_async(p->mpv, 0, cmd);
}

// ---------------------------------------------------------------------------
// player_get_playback_info
// ---------------------------------------------------------------------------
bool player_get_playback_info(Player *p, PlaybackInfo *info)
{
    if (!p || !info || !p->mpv) return false;
    memset(info, 0, sizeof(*info));

    double time = 0.0, dur = 0.0, vol = 100.0;
    int pause = 0;

    mpv_get_property(p->mpv, "time-pos", MPV_FORMAT_DOUBLE, &time);
    mpv_get_property(p->mpv, "duration", MPV_FORMAT_DOUBLE, &dur);
    mpv_get_property(p->mpv, "pause", MPV_FORMAT_FLAG, &pause);
    mpv_get_property(p->mpv, "volume", MPV_FORMAT_DOUBLE, &vol);

    info->time_pos = time;
    info->duration = dur;
    info->paused   = pause != 0;
    info->volume   = vol;

    char *filename = NULL;
    if (mpv_get_property(p->mpv, "filename", MPV_FORMAT_STRING, &filename) >= 0 &&
        filename && filename[0]) {
        strncpy(info->title, filename, sizeof(info->title) - 1);
        mpv_free(filename);
    }

    return dur > 0.0 || time > 0.0 || info->title[0] != '\0';
}

// ---------------------------------------------------------------------------
// player_render_to_fbo  (MUSS aus dem GL-Thread aufgerufen werden!)
// ---------------------------------------------------------------------------
void player_render_to_fbo(Player *p, int fbo_id, int width, int height, int flip_y)
{
    if (!p->render_ctx) return;

    /* Ein Update pro Render (Warmup + Hauptloop); needs_render_update prüft nur das Flag. */
    (void)mpv_render_context_update(p->render_ctx);

    glBindFramebuffer(GL_FRAMEBUFFER, (GLuint)fbo_id);
    glViewport(0, 0, width, height);
    glDisable(GL_SCISSOR_TEST);

    mpv_opengl_fbo fbo_params = {
        .fbo             = fbo_id,
        .w               = width,
        .h               = height,
        .internal_format = 0,  /* mpv-Default (GLES-sicherer als erzwungenes RGBA8) */
    };

    int flip = flip_y;

    mpv_render_param render_params[] = {
        { MPV_RENDER_PARAM_OPENGL_FBO, &fbo_params },
        { MPV_RENDER_PARAM_FLIP_Y,     &flip        },
        { MPV_RENDER_PARAM_INVALID, 0               },
    };

    int err = mpv_render_context_render(p->render_ctx, render_params);
    if (err < 0)
        fprintf(stderr, "[player] mpv_render fehlgeschlagen: %s\n", mpv_error_string(err));

    glFlush();
}

bool player_video_ready(Player *p)
{
    if (!p || !p->mpv) return false;
    int64_t dw = 0, dh = 0;
    mpv_get_property(p->mpv, "dwidth",  MPV_FORMAT_INT64, &dw);
    mpv_get_property(p->mpv, "dheight", MPV_FORMAT_INT64, &dh);
    return dw > 0 && dh > 0;
}

bool player_load_failed(Player *p)
{
    return p && p->load_failed;
}

// ---------------------------------------------------------------------------
// player_needs_render_update
// ---------------------------------------------------------------------------
bool player_needs_render_update(Player *p)
{
    if (!p->render_ctx) return false;
    if (atomic_exchange(&p->render_update_flag, 0))
        return true;
    uint64_t flags = mpv_render_context_update(p->render_ctx);
    return (flags & MPV_RENDER_UPDATE_FRAME) != 0;
}

// ---------------------------------------------------------------------------
// player_process_events  (Hauptthread)
// ---------------------------------------------------------------------------
void player_process_events(Player *p)
{
    while (true) {
        mpv_event *event = mpv_wait_event(p->mpv, 0.0);  // non-blocking
        if (event->event_id == MPV_EVENT_NONE) break;

        switch (event->event_id) {

        case MPV_EVENT_START_FILE:
            fprintf(stderr, "[player] Event: START_FILE\n");
            p->eof = false;
            break;

        case MPV_EVENT_END_FILE: {
            mpv_event_end_file *ef = (mpv_event_end_file *)event->data;
            if (ef->reason == MPV_END_FILE_REASON_EOF) {
                fprintf(stderr, "[player] Event: EOF\n");
                p->eof = true;
            } else if (ef->reason == MPV_END_FILE_REASON_ERROR) {
                p->load_failed = true;
                p->load_error = ef->error;
                char *load_err = NULL;
                mpv_get_property(p->mpv, "load-error", MPV_FORMAT_STRING, &load_err);
                fprintf(stderr,
                    "[player] Fehler beim Abspielen: %s (code=%d%s%s)\n",
                    mpv_error_string(ef->error), ef->error,
                    load_err && load_err[0] ? " detail=" : "",
                    load_err && load_err[0] ? load_err : "");
                if (load_err) mpv_free(load_err);
            }
            break;
        }

        case MPV_EVENT_VIDEO_RECONFIG: {
            int64_t dw = 0, dh = 0;
            char *hw = NULL;
            mpv_get_property(p->mpv, "dwidth",  MPV_FORMAT_INT64, &dw);
            mpv_get_property(p->mpv, "dheight", MPV_FORMAT_INT64, &dh);
            mpv_get_property(p->mpv, "hwdec-current", MPV_FORMAT_STRING, &hw);
            fprintf(stderr,
                "[player] Event: VIDEO_RECONFIG %lldx%lld hwdec=%s\n",
                (long long)dw, (long long)dh, hw && hw[0] ? hw : "?");
            if (hw) mpv_free(hw);
            break;
        }

        case MPV_EVENT_LOG_MESSAGE: {
            mpv_event_log_message *msg = (mpv_event_log_message *)event->data;
            if (msg->log_level <= MPV_LOG_LEVEL_WARN) {
                fprintf(stderr, "[mpv/%s] %s", msg->prefix, msg->text);
            }
            break;
        }

        case MPV_EVENT_SHUTDOWN:
            fprintf(stderr, "[player] Event: SHUTDOWN\n");
            break;

        default:
            break;
        }
    }
}
