// ---------------------------------------------------------------------------
// main.c – sec3d-player  Einstiegspunkt
// ---------------------------------------------------------------------------
#include <stdio.h>
#include <stdlib.h>
#include <stdbool.h>
#include <string.h>
#include <time.h>
#include <signal.h>
#include <unistd.h>
#include <errno.h>

#include <SDL2/SDL.h>

#include "player.h"
#include "render.h"
#include "format.h"
#include "config.h"
#include "screen_map.h"
#include "osd.h"
#include "display.h"

// ---------------------------------------------------------------------------
// Konfiguration
// ---------------------------------------------------------------------------
#define WINDOW_TITLE      "sec3d-player"
#define DEFAULT_WIDTH     1280
#define DEFAULT_HEIGHT    720
#define SHADER_VERT        "shaders/video.vert"
#define SHADER_PASS        "shaders/passthrough.frag"
#define SHADER_LENTICULAR  "shaders/lenticular.frag"
#define SHADER_LENT_NATIVE_HQ "shaders/lenticular_native_hq.frag"
#define SHADER_LENT_MAP    "shaders/lenticular_map.frag"
#define SHADER_LENT_TEST   "shaders/lenticular_test.frag"

static volatile sig_atomic_t g_stop_requested = 0;

static void on_stop_signal(int sig)
{
    (void)sig;
    g_stop_requested = 1;
    /* Kein VT/fbcon hier — sonst schwarzer Bildschirm während der Player noch läuft. */
}

static void install_stop_signals(void)
{
    struct sigaction sa = { .sa_handler = on_stop_signal };
    sigemptyset(&sa.sa_mask);
    sa.sa_flags = 0;
    sigaction(SIGTERM, &sa, NULL);
    sigaction(SIGINT,  &sa, NULL);
}

// ---------------------------------------------------------------------------
// Hilfsfunktion: Shader-Pfad relativ zum Binary aufbauen
// ---------------------------------------------------------------------------
static void make_shader_path(const char *binary, const char *rel,
                              char *out, size_t out_size)
{
    strncpy(out, binary, out_size - 1);
    out[out_size - 1] = '\0';
    char *sep = strrchr(out, '/');
#ifdef _WIN32
    if (!sep) sep = strrchr(out, '\\');
#endif
    if (sep) { sep[1] = '\0'; strncat(out, rel, out_size - strlen(out) - 1); }
    else      { strncpy(out, rel, out_size - 1); }
}

// ---------------------------------------------------------------------------
// Laufzeit-Modus wechseln (F3 / F4 / F5)
// ---------------------------------------------------------------------------
static bool apply_display_mode(Renderer *renderer, RenderOutputMode mode,
                                LenticularConfig *lcfg,
                                const ViewFormatInfo *fmt,
                                int view_index,
                                const char *frag_pass,
                                const char *frag_mosaic_split,
                                const char *frag_lent_native_hq,
                                const char *frag_lent_map,
                                const char *frag_test,
                                const char *map_path,
                                bool map_generate,
                                bool *skip_mpv)
{
    switch (mode) {
    case RENDER_OUTPUT_SOURCE:
        if (fmt && format_uses_view_split(fmt->format) && frag_mosaic_split) {
            if (!renderer_switch_fragment(renderer, frag_mosaic_split)) return false;
            renderer_apply_output_mode(renderer, RENDER_OUTPUT_SOURCE, lcfg);
            renderer_set_view_split(renderer, view_index,
                                    lcfg->mosaicCols, lcfg->mosaicRows,
                                    lcfg->mosaicReverse, true);
            fprintf(stderr, "[main] F3: Mosaik-Split view=%d / %d ( [ ] wechseln)\n",
                    view_index, fmt->numViews - 1);
        } else {
            if (!renderer_switch_fragment(renderer, frag_pass)) return false;
            renderer_apply_output_mode(renderer, RENDER_OUTPUT_SOURCE, lcfg);
        }
        *skip_mpv = false;
        break;

    case RENDER_OUTPUT_LENTICULAR: {
        const char *frag = lcfg->use_map ? frag_lent_map : frag_lent_native_hq;
        if (lcfg) renderer->lenticular = *lcfg;
        if (!renderer_switch_fragment(renderer, frag))
            return false;
        renderer_apply_output_mode(renderer, RENDER_OUTPUT_LENTICULAR, lcfg);
        *skip_mpv = false;
        if (lcfg->use_map && !renderer->lenticular_map_loaded) {
            bool ok = false;
            if (map_generate)
                ok = renderer_generate_lenticular_map(renderer);
            else if (map_path && map_path[0])
                ok = renderer_load_lenticular_map(renderer, map_path);
            if (!ok) {
                fprintf(stderr, "[main] Map nicht verfügbar – Native/HQ-Shader\n");
                lcfg->use_map = false;
                if (!renderer_switch_fragment(renderer, frag_lent_native_hq)) return false;
                renderer_apply_output_mode(renderer, RENDER_OUTPUT_LENTICULAR, lcfg);
            }
        }
        break;
    }

    case RENDER_OUTPUT_TEST:
        if (!renderer_switch_fragment(renderer, frag_test)) return false;
        renderer_apply_output_mode(renderer, RENDER_OUTPUT_TEST, lcfg);
        *skip_mpv = true;
        break;
    }
    return true;
}

static int posmod_int(int a, int b)
{
    if (b <= 0) return 0;
    int r = a % b;
    return (r < 0) ? (r + b) : r;
}

static void adjust_mstart(LenticularConfig *lcfg, int dir)
{
    if (lcfg->hq_mode) {
        int maxv = lcfg->wn * lcfg->numViews;
        if (maxv < 1) maxv = 1;
        lcfg->mstart = posmod_int(lcfg->mstart + dir, maxv);
    } else {
        int maxv = lcfg->numViews > 0 ? lcfg->numViews : 1;
        lcfg->mstart = posmod_int(lcfg->mstart + dir, maxv);
    }
}

static const char *output_mode_label(RenderOutputMode mode)
{
    switch (mode) {
    case RENDER_OUTPUT_SOURCE:     return "2D-Quelle";
    case RENDER_OUTPUT_LENTICULAR: return "Lentikular-3D";
    case RENDER_OUTPUT_TEST:       return "Testbild";
    }
    return "?";
}

typedef struct RunCtx {
    bool             *running;
    Player           *player;
    Renderer         *renderer;
    LenticularConfig *lcfg;
    RenderOutputMode *runtime_mode;
    bool             *skip_mpv_draw;
    ViewFormatInfo   *fmt_info;
    const char       *frag_pass;
    const char       *frag_mosaic_split;
    const char       *frag_lent_native_hq;
    const char       *frag_lent_map;
    const char       *frag_test;
    const char       *map_path;
    bool              map_generate;
    bool              lenticular_cli;
    int              *view_index;
    int               max_views;
    SDL_Window       *window;
    Sec3dDisplay     *display;
    int               display_index;
} RunCtx;

static void update_screen_map(RunCtx *ctx)
{
    if (!ctx || !ctx->renderer) return;
    if (ctx->window) {
        renderer_update_screen_mapping(ctx->renderer, ctx->window, ctx->display_index);
    } else if (ctx->display) {
        PhysicalScreenMapping map;
        display_screen_mapping(ctx->display, &map);
        renderer_update_screen_mapping_direct(ctx->renderer, &map);
    }
}

static void handle_app_key(RunCtx *ctx, AppKey key, bool shift)
{
    if (!ctx || key == APP_KEY_NONE) return;

    switch (key) {
    case APP_KEY_QUIT:
        *ctx->running = false;
        fflush(stderr);
        break;
    case APP_KEY_PAUSE:
        player_toggle_pause(ctx->player);
        break;
    case APP_KEY_SEEK_BACK:
        player_seek(ctx->player, -5.0);
        break;
    case APP_KEY_SEEK_FWD:
        player_seek(ctx->player, 5.0);
        break;
    case APP_KEY_RELOAD_SHADER:
        fprintf(stderr, "[main] Shader neu laden...\n");
        if (renderer_reload_shader(ctx->renderer))
            fprintf(stderr, "[main] Shader OK\n");
        else
            fprintf(stderr, "[main] Shader-Fehler (alter Shader bleibt)\n");
        break;
    case APP_KEY_F3:
        *ctx->runtime_mode = RENDER_OUTPUT_SOURCE;
        if (apply_display_mode(ctx->renderer, *ctx->runtime_mode, ctx->lcfg,
                               ctx->fmt_info, *ctx->view_index,
                               ctx->frag_pass, ctx->frag_mosaic_split,
                               ctx->frag_lent_native_hq, ctx->frag_lent_map,
                               ctx->frag_test, ctx->map_path, ctx->map_generate,
                               ctx->skip_mpv_draw))
            fprintf(stderr, "[main] → %s\n", output_mode_label(*ctx->runtime_mode));
        break;
    case APP_KEY_F4:
        if (*ctx->runtime_mode == RENDER_OUTPUT_LENTICULAR)
            break;
        *ctx->runtime_mode = RENDER_OUTPUT_LENTICULAR;
        /* Ohne --lenticular: Native-Modus (weniger GPU-Last als HQ@4K). */
        if (!ctx->lenticular_cli) {
            ctx->lcfg->hq_mode = false;
            ctx->lcfg->mstart  = 0;
        }
        if (ctx->fmt_info && ctx->fmt_info->format == VIEW_FMT_MOSAIC) {
            ctx->lcfg->mosaicCols    = ctx->fmt_info->cols;
            ctx->lcfg->mosaicRows    = ctx->fmt_info->rows;
            ctx->lcfg->mosaicReverse = ctx->fmt_info->reverse ? 1 : 0;
            if (ctx->fmt_info->cols * ctx->fmt_info->rows == 9 &&
                ctx->lcfg->numViews <= 7)
                ctx->lcfg->numViews = 8;
        }
        if (apply_display_mode(ctx->renderer, *ctx->runtime_mode, ctx->lcfg,
                               ctx->fmt_info, *ctx->view_index,
                               ctx->frag_pass, ctx->frag_mosaic_split,
                               ctx->frag_lent_native_hq, ctx->frag_lent_map,
                               ctx->frag_test, ctx->map_path, ctx->map_generate,
                               ctx->skip_mpv_draw))
            fprintf(stderr, "[main] → %s (%s)\n",
                    output_mode_label(*ctx->runtime_mode),
                    ctx->lcfg->use_map ? "map" : (ctx->lcfg->hq_mode ? "HQ" : "native"));
        update_screen_map(ctx);
        break;
    case APP_KEY_F5:
        *ctx->runtime_mode = RENDER_OUTPUT_TEST;
        if (apply_display_mode(ctx->renderer, *ctx->runtime_mode, ctx->lcfg,
                               ctx->fmt_info, *ctx->view_index,
                               ctx->frag_pass, ctx->frag_mosaic_split,
                               ctx->frag_lent_native_hq, ctx->frag_lent_map,
                               ctx->frag_test, ctx->map_path, ctx->map_generate,
                               ctx->skip_mpv_draw))
            fprintf(stderr, "[main] → %s\n", output_mode_label(*ctx->runtime_mode));
        update_screen_map(ctx);
        break;
    case APP_KEY_F8:
        if (*ctx->runtime_mode == RENDER_OUTPUT_LENTICULAR && !ctx->lcfg->use_map) {
            ctx->lcfg->hq_mode = !ctx->lcfg->hq_mode;
            ctx->lcfg->mstart = 0;
            renderer_apply_output_mode(ctx->renderer, RENDER_OUTPUT_LENTICULAR, ctx->lcfg);
            int virt = ctx->lcfg->hq_mode ? (ctx->lcfg->wn * ctx->lcfg->numViews)
                                          : ctx->lcfg->numViews;
            fprintf(stderr,
                "[main] %s-Modus (mstart 0..%d, Schritt=%s)\n",
                ctx->lcfg->hq_mode ? "HQ" : "Native",
                virt - 1,
                ctx->lcfg->hq_mode ? "1/wn native" : "1 native");
        } else if (ctx->lcfg->use_map) {
            fprintf(stderr, "[main] F8 nicht im Map-Modus (nur Native/HQ)\n");
        }
        break;
    case APP_KEY_VIEW_PREV:
        if (ctx->renderer->view_split_active && ctx->max_views > 1) {
            *ctx->view_index = (*ctx->view_index - 1 + ctx->max_views) % ctx->max_views;
            renderer_set_view_index(ctx->renderer, *ctx->view_index);
            fprintf(stderr, "[main] view=%d / %d\n", *ctx->view_index, ctx->max_views - 1);
        }
        break;
    case APP_KEY_VIEW_NEXT:
        if (ctx->renderer->view_split_active && ctx->max_views > 1) {
            *ctx->view_index = (*ctx->view_index + 1) % ctx->max_views;
            renderer_set_view_index(ctx->renderer, *ctx->view_index);
            fprintf(stderr, "[main] view=%d / %d\n", *ctx->view_index, ctx->max_views - 1);
        }
        break;
    case APP_KEY_F6:
    case APP_KEY_F7: {
        int dir = (key == APP_KEY_F6) ? 1 : -1;
        if (*ctx->runtime_mode == RENDER_OUTPUT_LENTICULAR && !ctx->lcfg->use_map &&
            shift && !ctx->lcfg->hq_mode) {
            ctx->lcfg->viewstart += dir;
            renderer_update_lenticular_params(ctx->renderer, ctx->lcfg);
            fprintf(stderr, "[main] viewstart=%d\n", ctx->lcfg->viewstart);
            break;
        }
        if (*ctx->runtime_mode == RENDER_OUTPUT_LENTICULAR ||
            *ctx->runtime_mode == RENDER_OUTPUT_TEST) {
            if (ctx->lcfg->use_map && *ctx->runtime_mode == RENDER_OUTPUT_LENTICULAR) {
                ctx->lcfg->trackOffset += (float)dir;
                renderer_set_track_offset(ctx->renderer, ctx->lcfg->trackOffset);
                fprintf(stderr, "[main] trackOffset=%.0f\n", ctx->lcfg->trackOffset);
            } else {
                adjust_mstart(ctx->lcfg, dir);
                renderer_update_lenticular_params(ctx->renderer, ctx->lcfg);
                if (ctx->lcfg->hq_mode &&
                    (*ctx->runtime_mode == RENDER_OUTPUT_LENTICULAR ||
                     *ctx->runtime_mode == RENDER_OUTPUT_TEST)) {
                    int hv = ctx->lcfg->wn * ctx->lcfg->numViews;
                    fprintf(stderr, "[main] mstart=%d / %d (HQ, ~1/%d native)\n",
                            ctx->lcfg->mstart, hv - 1, ctx->lcfg->wn);
                } else {
                    fprintf(stderr, "[main] mstart=%d / %d (native)\n",
                            ctx->lcfg->mstart,
                            (ctx->lcfg->numViews > 0 ? ctx->lcfg->numViews : 1) - 1);
                }
            }
        }
        break;
    }
    default:
        break;
    }
}

#ifdef SEC3D_USE_SDL
static AppKey sdl_key_to_app(SDL_Keycode sym)
{
    switch (sym) {
    case SDLK_q:           return APP_KEY_QUIT;
    case SDLK_ESCAPE:      return APP_KEY_QUIT;
    case SDLK_SPACE:       return APP_KEY_PAUSE;
    case SDLK_LEFT:        return APP_KEY_SEEK_BACK;
    case SDLK_RIGHT:       return APP_KEY_SEEK_FWD;
    case SDLK_r:           return APP_KEY_RELOAD_SHADER;
    case SDLK_F3:          return APP_KEY_F3;
    case SDLK_F4:          return APP_KEY_F4;
    case SDLK_F5:          return APP_KEY_F5;
    case SDLK_F6:          return APP_KEY_F6;
    case SDLK_F7:          return APP_KEY_F7;
    case SDLK_F8:          return APP_KEY_F8;
    case SDLK_LEFTBRACKET: return APP_KEY_VIEW_PREV;
    case SDLK_RIGHTBRACKET:return APP_KEY_VIEW_NEXT;
    default:               return APP_KEY_NONE;
    }
}
#endif

static void *drm_gl_proc_wrapper(void *ctx, const char *name)
{
    return display_get_gl_proc((Sec3dDisplay *)ctx, name);
}

typedef struct OsdAppCtx {
    SDL_Window       *window;
    Renderer         *renderer;
    Osd              *osd;
    bool             *fullscreen;
    int               display_index;
    RenderOutputMode *runtime_mode;
} OsdAppCtx;

static void apply_fullscreen(OsdAppCtx *ctx, bool enable)
{
    if (!ctx || !ctx->window || !ctx->fullscreen) return;
    *ctx->fullscreen = enable;
    SDL_SetWindowFullscreen(ctx->window,
                            enable ? SDL_WINDOW_FULLSCREEN_DESKTOP : 0);
    if (*ctx->runtime_mode == RENDER_OUTPUT_LENTICULAR ||
        *ctx->runtime_mode == RENDER_OUTPUT_TEST)
        renderer_update_screen_mapping(ctx->renderer, ctx->window, ctx->display_index);
    if (ctx->osd) osd_set_fullscreen_state(ctx->osd, enable);
}

static void osd_fullscreen_cb(void *userdata, bool enable)
{
    apply_fullscreen((OsdAppCtx *)userdata, enable);
}

// ---------------------------------------------------------------------------
// Nutzungshinweis
// ---------------------------------------------------------------------------
static void print_usage(const char *prog)
{
    fprintf(stderr,
        "sec3d-player – libmpv + OpenGL Lentikular-Player\n\n"
        "Verwendung:\n"
        "  %s <video> [Optionen]\n\n"
        "Optionen:\n"
        "  --config <datei>      INI-Konfiguration laden\n"
        "  --format <fmt>        auto|sbs|topbottom|mosaic|tri5|tri8|passthrough\n"
        "  --view N              View-Index für Split-Vorschau (Standard: 0)\n"
        "  --lenticular          Lentikular-Shader aktivieren (startet automatisch\n"
        "                        im Vollbild für 1:1 Subpixel-Genauigkeit)\n"
        "  --views N             Anzahl Views (Standard: 7)\n"
        "  --wn N                Horizontaler Winkelanteil (Standard: 5)\n"
        "  --wz N                Vertikaler Winkelanteil   (Standard: 4)\n"
        "  --flip                Winkel umkehren (kippt rechts statt links)\n"
        "  --mstart N            View-Startversatz (Standard: 0)\n"
        "  --mosaic NxM          Mosaik-Grid z.B. 4x4 (Standard: 4x4)\n"
        "  --reverse             View-0 liegt unten-rechts (Grid rückwärts)\n"
        "  --map <datei>         Lentikular-Map (.png / .lmap) → Map-Modus\n"
        "  --map-generate        Map aus wn/wz/views generieren (Map-Modus)\n"
        "  --calc                Berechnungs-Shader statt Map (Standard)\n"
        "  --hq                  HQ-Modus beim Start (Standard, F8 umschaltbar)\n"
        "  --native              Nur Native-Views (kein HQ, grobere F6/F7-Schritte)\n"
        "  --display N           Ziel-Monitor (0=primär, 1=zweiter, …; Standard: 0)\n"
        "  --drm                 DRM/KMS direkt (Rock 5B, empfohlen)\n"
        "  --drm-red             Nur rotes Testbild (KMS-Diagnose, kein Video)\n"
        "  --drm-sdl             SDL KMSDRM-Backend (Alternative)\n"
        "  --drm-native          Alias für --drm\n"
        "  --drm-device <dev>    DRM-Gerät (Standard: /dev/dri/card0)\n"
        "  --window              Fenster-Modus erzwingen (nur zum Testen!)\n"
        "  --no-osd              Eigene Steuerleiste ausblenden\n\n"
        "Format-Erkennung (automatisch aus Dateiname, format=auto):\n"
        "  *.mosaic.NxM.*  *mosaic-NxM*  *.rmosaic.*  *rmosaic-NxM*\n"
        "  *sbs*  *topbottom*  *top-bottom*  *.tri5.*  *.tri8.*\n\n"
        "Beispiel (Map-Modus):\n"
        "  %s video.mosaic.4x4.mp4 --lenticular --map maps/display.lmap\n"
        "  %s video.mosaic.4x4.mp4 --lenticular --map-generate --views 7 --wn 5 --wz 4\n\n"
        "Beispiel (Berechnungs-Modus):\n"
        "  %s video.mosaic.4x4.mp4 --lenticular --calc --views 7 --wn 5 --wz 4 --reverse\n\n"
        "WICHTIG: Lentikular-Modus startet immer im Vollbild, da jeder Shader-Pixel\n"
        "exakt einem Display-Subpixel entsprechen muss (keine Skalierung erlaubt).\n\n"
        "Tasten:\n"
        "  LEERTASTE    Pause/Weiter\n"
        "  LINKS/RECHTS ±5 Sekunden\n"
        "  [ / ]        View wechseln (Split-Modus)\n"
        "  F3           2D-Quelle (Passthrough, kein 3D)\n"
        "  F4           Lentikular-3D\n"
        "  F5           Testbild Rot/Schwarz\n"
        "  F6 / F7      Phase ±1 (mstart / trackOffset)\n"
        "  Shift+F6/F7  viewstart (nur Native, nicht HQ)\n"
        "  F8           HQ ↔ Native umschalten (HQ = Standard für Tracking)\n"
        "  F            Vollbild ↔ Fenster umschalten\n"
        "  R            Shader Hot-Reload\n"
        "  Q/ESC        Beenden\n",
        prog, prog, prog, prog);
}

// ---------------------------------------------------------------------------
// main
// ---------------------------------------------------------------------------
int main(int argc, char *argv[])
{
    /* Sofort sichtbar bei Redirect (> out.txt) und vor langem DRM-Init */
    setvbuf(stderr, NULL, _IONBF, 0);
    setvbuf(stdout, NULL, _IONBF, 0);

    if (argc < 2) { print_usage(argv[0]); return 1; }

    // ------------------------------------------------------------------
    // Config-Defaults, dann CLI (CLI überschreibt Config)
    // ------------------------------------------------------------------
    AppConfig app_cfg;
    config_set_defaults(&app_cfg);

    const char *video_path   = NULL;
    const char *config_path  = NULL;
    bool use_lenticular      = false;
    bool force_window        = false;
    bool use_sdl_kmsdrm      = false;
    bool use_drm_red         = false;
    bool use_drm_native      = false;
    const char *drm_device   = NULL;
    bool use_testshader      = false;
    bool use_osd             = true;
    const char *custom_frag  = NULL;
    const char *map_path_cli = NULL;
    bool map_generate_cli    = false;
    bool calc_cli            = false;
    bool hq_cli              = false;
    bool native_cli          = false;
    bool map_cli_set         = false;
    bool view_cli_set        = false;
    bool flip_cli_set        = false;
    bool reverse_cli_set     = false;
    bool mosaic_cli_set      = false;
    bool lenticular_cli_set  = false;
    bool views_cli_set       = false;
    bool wn_cli_set          = false;
    bool wz_cli_set          = false;
    bool mstart_cli_set      = false;
    int  display_index       = 0;
    int  view_index          = 0;
    LenticularConfig lcfg    = lenticular_config_default();

    for (int i = 1; i < argc; i++) {
        if (argv[i][0] != '-') {
            if (!video_path) { video_path = argv[i]; continue; }
        }
        if      (strcmp(argv[i], "--lenticular") == 0) { use_lenticular = true; lenticular_cli_set = true; }
        else if (strcmp(argv[i], "--flip")        == 0) { lcfg.flipAngle = 1; flip_cli_set = true; }
        else if (strcmp(argv[i], "--reverse")     == 0) { lcfg.mosaicReverse = 1;
                                                          app_cfg.mosaic_reverse = true;
                                                          reverse_cli_set = true; }
        else if (strcmp(argv[i], "--window")      == 0) { force_window = true; }
        else if (strcmp(argv[i], "--drm")         == 0) { use_drm_native = true; }
        else if (strcmp(argv[i], "--drm-red")     == 0) { use_drm_red = true; use_drm_native = true; }
        else if (strcmp(argv[i], "--drm-sdl")     == 0) { use_sdl_kmsdrm = true; }
        else if (strcmp(argv[i], "--drm-native") == 0) { use_drm_native = true; }
        else if (strcmp(argv[i], "--no-osd")      == 0) { use_osd = false; }
        else if (strcmp(argv[i], "--map-generate") == 0) { map_generate_cli = true; }
        else if (strcmp(argv[i], "--calc")        == 0) { calc_cli = true; }
        else if (strcmp(argv[i], "--hq")          == 0) { hq_cli = true; lcfg.hq_mode = true; }
        else if (strcmp(argv[i], "--native")      == 0) { native_cli = true; lcfg.hq_mode = false; }
        else if (strcmp(argv[i], "--testshader")  == 0) { use_testshader = true;
                                                          use_lenticular = true; }
        else if (i + 1 < argc) {
            if      (strcmp(argv[i], "--config")  == 0) { config_path = argv[++i]; }
            else if (strcmp(argv[i], "--format")  == 0) {
                strncpy(app_cfg.format, argv[++i], sizeof(app_cfg.format) - 1);
            }
            else if (strcmp(argv[i], "--view")    == 0) {
                view_index = atoi(argv[++i]); view_cli_set = true;
            }
            else if (strcmp(argv[i], "--views")   == 0) { lcfg.numViews = atoi(argv[++i]); views_cli_set = true; }
            else if (strcmp(argv[i], "--wn")      == 0) { lcfg.wn = atoi(argv[++i]); wn_cli_set = true; }
            else if (strcmp(argv[i], "--wz")      == 0) { lcfg.wz = atoi(argv[++i]); wz_cli_set = true; }
            else if (strcmp(argv[i], "--mstart")  == 0) { lcfg.mstart = atoi(argv[++i]); mstart_cli_set = true; }
            else if (strcmp(argv[i], "--display") == 0) { display_index = atoi(argv[++i]); }
            else if (strcmp(argv[i], "--drm-device") == 0) {
                drm_device = argv[++i]; use_drm_native = true;
            }
            else if (strcmp(argv[i], "--map")     == 0) {
                map_path_cli = argv[++i]; map_cli_set = true;
            }
            else if (strcmp(argv[i], "--frag")    == 0) { custom_frag = argv[++i];
                                                          use_lenticular = true; }
            else if (strcmp(argv[i], "--mosaic") == 0) {
                int cols = 4, rows = 4;
                if (sscanf(argv[++i], "%dx%d", &cols, &rows) == 2) {
                    lcfg.mosaicCols = cols;
                    lcfg.mosaicRows = rows;
                    app_cfg.mosaic_cols = cols;
                    app_cfg.mosaic_rows = rows;
                    mosaic_cli_set = true;
                }
            }
        }
    }

    if (config_path)
        config_load(&app_cfg, config_path);

    if (video_path)
        config_apply_format_auto(&app_cfg, video_path);

    // Config → LentikularConfig (CLI-Overrides haben anschließend Vorrang)
    if (!views_cli_set)   lcfg.numViews      = app_cfg.num_views;
    if (!wn_cli_set)      lcfg.wn            = app_cfg.wn;
    if (!wz_cli_set)      lcfg.wz            = app_cfg.wz;
    if (!flip_cli_set)    lcfg.flipAngle     = app_cfg.flip_angle;
    if (!mstart_cli_set)  lcfg.mstart        = app_cfg.mstart;
    if (!mosaic_cli_set) {
        lcfg.mosaicCols    = app_cfg.mosaic_cols;
        lcfg.mosaicRows    = app_cfg.mosaic_rows;
    }
    if (!reverse_cli_set) lcfg.mosaicReverse = app_cfg.mosaic_reverse ? 1 : 0;

    if (app_cfg.lenticular && !lenticular_cli_set) use_lenticular = true;
    if (app_cfg.force_window) force_window = true;
    if (!view_cli_set) view_index = app_cfg.view_index;
    display_index = app_cfg.display_index;

    // Lentikular-Modus: Map vs. Berechnung
    const char *map_path = map_cli_set ? map_path_cli : app_cfg.map_file;
    bool use_map_mode = false;
    if (use_lenticular && !calc_cli) {
        if (map_generate_cli || app_cfg.map_generate) use_map_mode = true;
        else if (map_path && map_path[0]) use_map_mode = true;
        else if (strcmp(app_cfg.lenticular_mode, "map") == 0) use_map_mode = true;
    }
    lcfg.use_map = use_map_mode;
    if (native_cli)
        lcfg.hq_mode = false;
    else if (hq_cli || app_cfg.hq)
        lcfg.hq_mode = true;

    if (!video_path && !use_testshader && !use_drm_red) { print_usage(argv[0]); return 1; }

    if (video_path && access(video_path, R_OK) != 0) {
        fprintf(stderr, "[main] FEHLER: Video nicht lesbar: %s\n         %s\n",
                video_path, strerror(errno));
        if (geteuid() == 0)
            fprintf(stderr,
                "[main] Tipp: sudo kann /mnt/ssd oft nicht lesen – kopieren nach "
                "/home/rock/Videos/ oder als User rock starten.\n");
        return 1;
    }

    if (use_drm_red) {
        setenv("SEC3D_DRM_RED", "1", 1);
        fprintf(stderr, "[main] DRM-Rot-Test: nur glClear rot, kein mpv/Shader\n");
    }

    if (use_sdl_kmsdrm || use_drm_native) {
        use_osd = false;
        force_window = false;
    }
    if (use_drm_native)
        fprintf(stderr, "[main] DRM-Modus: direkte KMS-Ausgabe (kein OSD)\n");

    install_stop_signals();

    if (use_drm_native && !getenv("SEC3D_LOG_TTY")) {
        const char *logpath = getenv("SEC3D_LOG");
        if (!logpath || !logpath[0])
            logpath = "/home/rock/projekte/sec3d-player.log";
        FILE *logf = fopen(logpath, "a");
        if (logf) {
            dup2(fileno(logf), STDERR_FILENO);
            setvbuf(stderr, NULL, _IONBF, 0);
            fprintf(stderr,
                "[main] stderr → %s (SEC3D_LOG_TTY=1 für Ausgabe auf Konsole)\n",
                logpath);
        }
    }

    // ------------------------------------------------------------------
    // Format auflösen (Phase 2: Auto-Erkennung oder --format)
    // ------------------------------------------------------------------
    ViewFormatInfo fmt_info = { .format = VIEW_FMT_UNKNOWN };

    if (video_path && !custom_frag) {
        fmt_info = config_resolve_format(&app_cfg, video_path);
        if (fmt_info.format != VIEW_FMT_UNKNOWN) {
            if (!mosaic_cli_set) {
                lcfg.mosaicCols = fmt_info.cols;
                lcfg.mosaicRows = fmt_info.rows;
            }
            if (!reverse_cli_set)
                lcfg.mosaicReverse = fmt_info.reverse ? 1 : 0;
            if (!views_cli_set && fmt_info.format == VIEW_FMT_MOSAIC) {
                int tiles = fmt_info.cols * fmt_info.rows;
                /* SECCO/mp3d: 3x3-Mosaik typisch 8 Lentikular-Views (nicht 7 wie 4x4) */
                if (tiles == 9 && lcfg.numViews <= 7)
                    lcfg.numViews = 8;
            }
            fprintf(stderr,
                "[main] Format erkannt: %s (%dx%d, %d Quell-Views%s)\n",
                format_name(fmt_info.format),
                fmt_info.cols, fmt_info.rows, fmt_info.numViews,
                fmt_info.reverse ? ", reverse" : "");
            if (fmt_info.format == VIEW_FMT_MOSAIC && !lcfg.mosaicReverse)
                fprintf(stderr,
                    "[main] Hinweis: bei vertauschten Tiles `--reverse` testen "
                    "(Referenz: chips_ahoy als .rmosaic.3x3.)\n");
        } else {
            fprintf(stderr,
                "[main] Kein Format im Dateinamen – Mosaic-Fallback %dx%d\n",
                lcfg.mosaicCols, lcfg.mosaicRows);
        }
    }

    if (video_path)
        fprintf(stderr, "[main] Video: %s\n", video_path);
    else
        fprintf(stderr, "[main] Test-Shader-Modus (kein Video)\n");

    if (use_lenticular) {
        fprintf(stderr,
            "[main] Lentikular (%s): views=%d wn=%d wz=%d flip=%d mstart=%d "
            "mosaic=%dx%d reverse=%d\n",
            lcfg.use_map ? "map" : (lcfg.hq_mode ? "HQ" : "native"),
            lcfg.numViews, lcfg.wn, lcfg.wz, lcfg.flipAngle,
            lcfg.mstart, lcfg.mosaicCols, lcfg.mosaicRows, lcfg.mosaicReverse);
        if (lcfg.use_map && map_path && map_path[0])
            fprintf(stderr, "[main] Map-Datei: %s\n", map_path);
        else if (lcfg.use_map && (map_generate_cli || app_cfg.map_generate))
            fprintf(stderr, "[main] Map wird generiert\n");
        else if (!lcfg.use_map) {
            int virt = lcfg.hq_mode ? (lcfg.wn * lcfg.numViews) : lcfg.numViews;
            fprintf(stderr,
                "[main] %s: mstart 0..%d (%d native Views, wn=%d) – F8 = Native/HQ\n",
                lcfg.hq_mode ? "HQ" : "Native", virt - 1, lcfg.numViews, lcfg.wn);
        }
    }

    // ------------------------------------------------------------------
    // Display: DRM/KMS oder SDL2 + OpenGL
    // ------------------------------------------------------------------
    bool lenticular_fullscreen = use_lenticular && !force_window && !use_testshader
                                 && !use_drm_native && !use_sdl_kmsdrm;
    Sec3dDisplay *drm_display = NULL;
    SDL_Window *window = NULL;
    SDL_GLContext gl_ctx = NULL;
    int draw_w = DEFAULT_WIDTH, draw_h = DEFAULT_HEIGHT;

    if (use_drm_native) {
        drm_display = display_drm_create(drm_device, display_index);
        if (!drm_display) {
            fprintf(stderr, "[main] DRM-Init fehlgeschlagen\n");
            return 1;
        }
        display_global_set(drm_display);
        display_get_size(drm_display, &draw_w, &draw_h);
        fprintf(stderr, "[main] Drawable: %dx%d px (native)\n", draw_w, draw_h);
    } else {
        if (use_sdl_kmsdrm) {
            setenv("SDL_VIDEODRIVER", "kmsdrm", 1);
            setenv("SDL_KMSDRM_REQUIRE_DRM_MASTER", "1", 1);
            if (drm_device && drm_device[0]) {
                const char *card = strrchr(drm_device, '/');
                card = card ? card + 1 : drm_device;
                if (strncmp(card, "card", 4) == 0 && card[4] >= '0' && card[4] <= '9') {
                    char idx[8];
                    snprintf(idx, sizeof(idx), "%c", card[4]);
                    setenv("SDL_KMSDRM_DEVICE_INDEX", idx, 1);
                }
            }
        }

        if (SDL_Init(SDL_INIT_VIDEO) < 0) {
            fprintf(stderr, "[main] SDL_Init: %s\n", SDL_GetError()); return 1;
        }

        if (use_sdl_kmsdrm) {
            const char *vd = SDL_GetCurrentVideoDriver();
            fprintf(stderr, "[main] SDL Video-Treiber: %s\n",
                    vd ? vd : "(unbekannt)");
        }

        SDL_GL_SetAttribute(SDL_GL_CONTEXT_MAJOR_VERSION, 3);
#if defined(__aarch64__) || defined(USE_GLES)
        SDL_GL_SetAttribute(SDL_GL_CONTEXT_MINOR_VERSION, 0);
        SDL_GL_SetAttribute(SDL_GL_CONTEXT_PROFILE_MASK, SDL_GL_CONTEXT_PROFILE_ES);
#else
        SDL_GL_SetAttribute(SDL_GL_CONTEXT_MINOR_VERSION, 3);
        SDL_GL_SetAttribute(SDL_GL_CONTEXT_PROFILE_MASK, SDL_GL_CONTEXT_PROFILE_CORE);
#endif
        SDL_GL_SetAttribute(SDL_GL_DOUBLEBUFFER, 1);
        SDL_GL_SetAttribute(SDL_GL_DEPTH_SIZE, 0);
#ifdef __APPLE__
        SDL_GL_SetAttribute(SDL_GL_CONTEXT_FLAGS, SDL_GL_CONTEXT_FORWARD_COMPATIBLE_FLAG);
#endif

        bool sdl_lenticular_fs = use_lenticular && !force_window && !use_testshader;

        int pos_x = SDL_WINDOWPOS_CENTERED_DISPLAY(display_index);
        int pos_y = SDL_WINDOWPOS_CENTERED_DISPLAY(display_index);

        Uint32 win_flags = SDL_WINDOW_OPENGL | SDL_WINDOW_ALLOW_HIGHDPI;
        int win_w = DEFAULT_WIDTH, win_h = DEFAULT_HEIGHT;

        if (use_sdl_kmsdrm) {
            win_flags |= SDL_WINDOW_FULLSCREEN;
            win_w = 0;
            win_h = 0;
            fprintf(stderr, "[main] SDL KMSDRM: natives Vollbild (Monitor %d)\n",
                    display_index);
        } else {
            win_flags |= SDL_WINDOW_RESIZABLE;
            if (sdl_lenticular_fs) {
                win_flags |= SDL_WINDOW_FULLSCREEN_DESKTOP;
                fprintf(stderr, "[main] Lentikular: Vollbild auf Monitor %d (1:1 Subpixel)\n",
                        display_index);
            } else if (use_testshader) {
                fprintf(stderr, "[main] Test-Shader: Fenster-Modus (kein Vollbild nötig)\n");
            }
        }

        window = SDL_CreateWindow(
            WINDOW_TITLE, pos_x, pos_y, win_w, win_h, win_flags);
        if (!window) {
            fprintf(stderr, "[main] Fenster: %s\n", SDL_GetError()); SDL_Quit(); return 1;
        }
        SDL_RaiseWindow(window);

        gl_ctx = SDL_GL_CreateContext(window);
        if (!gl_ctx) {
            fprintf(stderr, "[main] GL-Kontext: %s\n", SDL_GetError());
            SDL_DestroyWindow(window); SDL_Quit(); return 1;
        }

        SDL_GL_SetSwapInterval(use_sdl_kmsdrm ? 0 : 1);
        fprintf(stderr, "[main] OpenGL %s | GLSL %s\n",
                glGetString(GL_VERSION), glGetString(GL_SHADING_LANGUAGE_VERSION));
        const char *renderer = (const char *)glGetString(GL_RENDERER);
        if (renderer)
            fprintf(stderr, "[main] Renderer: %s\n", renderer);

        display_drawable_size(window, &draw_w, &draw_h);
        fprintf(stderr, "[main] Drawable: %dx%d px\n", draw_w, draw_h);
    }

    // ------------------------------------------------------------------
    // Renderer – Shader-Pfade (vor mpv: Preload darf nicht mit mpv-GL kollidieren)
    // ------------------------------------------------------------------
    char vert_path[1024];
    char frag_pass[1024], frag_lent_native_hq[1024], frag_lent_map[1024], frag_test[1024];
    char frag_mosaic_split[1024] = "";
    char frag_initial[1024];

    make_shader_path(argv[0], SHADER_VERT, vert_path, sizeof(vert_path));
    make_shader_path(argv[0], SHADER_PASS, frag_pass, sizeof(frag_pass));
    make_shader_path(argv[0], SHADER_LENT_NATIVE_HQ, frag_lent_native_hq,
                      sizeof(frag_lent_native_hq));
    make_shader_path(argv[0], SHADER_LENT_MAP, frag_lent_map, sizeof(frag_lent_map));
    make_shader_path(argv[0], SHADER_LENT_TEST, frag_test, sizeof(frag_test));
    if (format_uses_view_split(fmt_info.format)) {
        const char *split = format_split_shader(fmt_info.format);
        if (split)
            make_shader_path(argv[0], split, frag_mosaic_split, sizeof(frag_mosaic_split));
    }

    RenderOutputMode runtime_mode;
    if (use_testshader)
        runtime_mode = RENDER_OUTPUT_TEST;
    else if (use_lenticular)
        runtime_mode = RENDER_OUTPUT_LENTICULAR;
    else
        runtime_mode = RENDER_OUTPUT_SOURCE;

    if (custom_frag) {
        strncpy(frag_initial, custom_frag, sizeof(frag_initial) - 1);
        runtime_mode = RENDER_OUTPUT_LENTICULAR;
    } else if (use_testshader) {
        strncpy(frag_initial, frag_test, sizeof(frag_initial) - 1);
    } else if (use_lenticular) {
        strncpy(frag_initial, lcfg.use_map ? frag_lent_map : frag_lent_native_hq,
                sizeof(frag_initial) - 1);
    } else {
        strncpy(frag_initial, frag_pass, sizeof(frag_initial) - 1);
    }

    Renderer *renderer = renderer_create(draw_w, draw_h, vert_path, frag_initial);
    if (!renderer) {
        fprintf(stderr, "[main] Renderer init fehlgeschlagen\n");
        if (use_drm_native) display_destroy(drm_display);
        else { SDL_GL_DeleteContext(gl_ctx); SDL_DestroyWindow(window); SDL_Quit(); }
        return 1;
    }
    renderer_set_display_index(renderer, display_index);

    fprintf(stderr, "[main] Shader-Preload (vor mpv)…\n");
    renderer_preload_fragment(renderer, frag_pass);
    renderer_preload_fragment(renderer, frag_lent_native_hq);
    renderer_preload_fragment(renderer, frag_lent_map);
    renderer_preload_fragment(renderer, frag_test);
    if (frag_mosaic_split[0])
        renderer_preload_fragment(renderer, frag_mosaic_split);

    // ------------------------------------------------------------------
    // Player (libmpv) — nach Shader-Preload
    // ------------------------------------------------------------------
    if (use_drm_native) {
        player_set_gl_proc_loader(drm_gl_proc_wrapper, drm_display);
        player_set_wakeup_notify(display_global_signal_wakeup);
    }

    Player *player = player_create();
    Sec3dDrmMpvParams drm_mpv = {0};
    bool have_drm_mpv = use_drm_native && drm_display &&
                        display_get_drm_mpv_params(drm_display, &drm_mpv);
    if (!player || !player_init_render_drm(player, have_drm_mpv ? &drm_mpv : NULL)) {
        fprintf(stderr, "[main] Player init fehlgeschlagen\n");
        renderer_destroy(renderer);
        if (use_drm_native) display_destroy(drm_display);
        else { SDL_GL_DeleteContext(gl_ctx); SDL_DestroyWindow(window); SDL_Quit(); }
        return 1;
    }

    bool skip_mpv_draw = (runtime_mode == RENDER_OUTPUT_TEST) || use_drm_red;
    bool map_generate  = map_generate_cli || app_cfg.map_generate;

    if (use_lenticular || use_testshader) {
        if (!apply_display_mode(renderer, runtime_mode, &lcfg, &fmt_info, view_index,
                                frag_pass, frag_mosaic_split[0] ? frag_mosaic_split : NULL,
                                frag_lent_native_hq, frag_lent_map, frag_test,
                                map_path, map_generate, &skip_mpv_draw)) {
            fprintf(stderr, "[main] Start-Modus fehlgeschlagen\n");
            renderer_destroy(renderer);
            player_destroy(player);
            if (use_drm_native) display_destroy(drm_display);
            else { SDL_GL_DeleteContext(gl_ctx); SDL_DestroyWindow(window); SDL_Quit(); }
            return 1;
        }
        if (runtime_mode == RENDER_OUTPUT_LENTICULAR && lcfg.use_map) {
            bool map_ok = false;
            if (map_generate)
                map_ok = renderer_generate_lenticular_map(renderer);
            else if (map_path && map_path[0])
                map_ok = renderer_load_lenticular_map(renderer, map_path);
            if (!map_ok && !map_generate && map_path && map_path[0]) {
                fprintf(stderr, "[main] Map laden fehlgeschlagen – Abbruch\n");
                renderer_destroy(renderer);
                player_destroy(player);
                if (use_drm_native) display_destroy(drm_display);
                else { SDL_GL_DeleteContext(gl_ctx); SDL_DestroyWindow(window); SDL_Quit(); }
                return 1;
            }
        }
    } else {
        renderer_apply_output_mode(renderer, RENDER_OUTPUT_SOURCE, &lcfg);
    }

    int max_views = fmt_info.numViews > 1 ? fmt_info.numViews : 1;

    if (use_drm_red) {
        fprintf(stderr, "[main] Kein Video – roter KMS-Test\n");
    } else if (use_testshader && !video_path) {
        fprintf(stderr, "[main] Test-Shader-Modus – kein Video geladen.\n");
    } else if (video_path) {
        player_load_file(player, video_path);
    }

    fprintf(stderr,
        "[main] Modus: %s | F3=2D  F4=3D  F5=Test  F6/F7=Phase  F8=HQ\n",
        output_mode_label(runtime_mode));

    bool running = true;

    RunCtx run_ctx = {
        .running         = &running,
        .player          = player,
        .renderer        = renderer,
        .lcfg            = &lcfg,
        .runtime_mode    = &runtime_mode,
        .skip_mpv_draw   = &skip_mpv_draw,
        .fmt_info        = &fmt_info,
        .frag_pass       = frag_pass,
        .frag_mosaic_split = frag_mosaic_split[0] ? frag_mosaic_split : NULL,
        .frag_lent_native_hq = frag_lent_native_hq,
        .frag_lent_map   = frag_lent_map,
        .frag_test       = frag_test,
        .map_path        = map_path,
        .map_generate    = map_generate,
        .lenticular_cli  = use_lenticular,
        .view_index      = &view_index,
        .max_views       = max_views,
        .window          = window,
        .display         = drm_display,
        .display_index   = display_index,
    };

    if (runtime_mode == RENDER_OUTPUT_LENTICULAR ||
        runtime_mode == RENDER_OUTPUT_TEST) {
        update_screen_map(&run_ctx);
        if (lcfg.use_map)
            renderer_update_lenticular_params(renderer, &lcfg);
    }

    bool fullscreen = lenticular_fullscreen;

    Osd *osd = NULL;
    OsdAppCtx osd_ctx = {
        .window         = window,
        .renderer       = renderer,
        .fullscreen     = &fullscreen,
        .display_index  = display_index,
        .runtime_mode   = &runtime_mode,
    };
    if (use_osd && video_path) {
        osd = osd_create();
        if (osd) {
            osd_set_media_title(osd, video_path);
            osd_ctx.osd = osd;
            osd_set_fullscreen_cb(osd, osd_fullscreen_cb, &osd_ctx);
            osd_set_fullscreen_state(osd, fullscreen);
            osd_set_can_fullscreen(osd, true);
        }
    }

    // ------------------------------------------------------------------
    // Haupt-Loop @ Display-Hz
    // ------------------------------------------------------------------
    if (use_drm_native) {
        while (running && !g_stop_requested) {
            AppInputEvent ev;
            while (display_poll(drm_display, &ev, 4)) {
                if (ev.type == 2)
                    player_process_events(player);
                else if (ev.type == 1)
                    handle_app_key(&run_ctx, ev.key, ev.shift);
            }

            player_process_events(player);

            if (runtime_mode != RENDER_OUTPUT_TEST && player->eof)
                running = false;

            /* Testbild: nur bei Shader-Änderung neu zeichnen */
            if (runtime_mode == RENDER_OUTPUT_TEST && !renderer_is_dirty(renderer)) {
                display_poll(drm_display, &ev, 8);
                continue;
            }

            if (runtime_mode == RENDER_OUTPUT_LENTICULAR ||
                runtime_mode == RENDER_OUTPUT_TEST)
                update_screen_map(&run_ctx);

            display_set_blocking_present(drm_display,
                runtime_mode == RENDER_OUTPUT_SOURCE);

            display_get_size(drm_display, &draw_w, &draw_h);
            renderer_draw_size(renderer, player, skip_mpv_draw, draw_w, draw_h);
            renderer_clear_dirty(renderer);
            display_swap(drm_display);
        }
    } else {
        Uint32 last_ticks = SDL_GetTicks();

        while (running && !g_stop_requested) {
            SDL_Event event;
            while (SDL_PollEvent(&event)) {
                switch (event.type) {

                case SDL_QUIT:
                    running = false;
                    break;

                case SDL_MOUSEMOTION: {
                    if (osd && video_path && !skip_mpv_draw) {
                        int px, py;
                        display_window_to_pixel(window, event.motion.x, event.motion.y, &px, &py);
                        display_drawable_size(window, &draw_w, &draw_h);
                        osd_on_mouse_move(osd, player, px, py, draw_w, draw_h);
                    }
                    break;
                }
                case SDL_MOUSEBUTTONDOWN:
                    if (osd && video_path && !skip_mpv_draw &&
                        event.button.button == SDL_BUTTON_LEFT) {
                        int px, py;
                        display_window_to_pixel(window, event.button.x, event.button.y, &px, &py);
                        display_drawable_size(window, &draw_w, &draw_h);
                        osd_on_mouse_down(osd, player, px, py, draw_w, draw_h, true);
                    }
                    break;
                case SDL_MOUSEBUTTONUP:
                    if (osd) osd_on_mouse_up(osd);
                    break;
                case SDL_MOUSEWHEEL:
                    if (osd && video_path && !skip_mpv_draw)
                        osd_on_wheel(osd, player, event.wheel.y);
                    break;

                case SDL_WINDOWEVENT:
                    screen_map_on_window_event(event.window.event, SDL_GetTicks());
                    if (event.window.event == SDL_WINDOWEVENT_SIZE_CHANGED ||
                        event.window.event == SDL_WINDOWEVENT_RESIZED ||
                        event.window.event == SDL_WINDOWEVENT_MOVED ||
                        event.window.event == SDL_WINDOWEVENT_DISPLAY_CHANGED ||
                        event.window.event == SDL_WINDOWEVENT_MAXIMIZED ||
                        event.window.event == SDL_WINDOWEVENT_RESTORED ||
                        event.window.event == SDL_WINDOWEVENT_EXPOSED) {
                        display_drawable_size(window, &draw_w, &draw_h);
                        if (runtime_mode == RENDER_OUTPUT_LENTICULAR ||
                            runtime_mode == RENDER_OUTPUT_TEST)
                            update_screen_map(&run_ctx);
                    }
                    break;

                case SDL_KEYDOWN: {
                    if (event.key.keysym.sym == SDLK_f) {
                        apply_fullscreen(&osd_ctx, !fullscreen);
                        break;
                    }
                    AppKey key = sdl_key_to_app(event.key.keysym.sym);
                    if (key != APP_KEY_NONE) {
                        bool shift = (SDL_GetModState() & KMOD_SHIFT) != 0;
                        handle_app_key(&run_ctx, key, shift);
                    }
                    break;
                }

                case SDL_USEREVENT:
                    if (event.user.code == 0) player_process_events(player);
                    break;

                default: break;
                }
            }

            if (runtime_mode != RENDER_OUTPUT_TEST && player->eof) running = false;

            screen_map_tick(SDL_GetTicks());
            display_drawable_size(window, &draw_w, &draw_h);

            if (runtime_mode == RENDER_OUTPUT_LENTICULAR ||
                runtime_mode == RENDER_OUTPUT_TEST)
                update_screen_map(&run_ctx);

            Uint32 now = SDL_GetTicks();
            float dt = (float)(now - last_ticks) / 1000.f;
            last_ticks = now;
            if (osd && video_path && !skip_mpv_draw)
                osd_update(osd, player, dt);

            renderer_draw(renderer, player, skip_mpv_draw, window);
            if (osd && video_path && !skip_mpv_draw) {
                display_drawable_size(window, &draw_w, &draw_h);
                osd_draw(osd, player, draw_w, draw_h);
            }
            SDL_GL_SwapWindow(window);
        }
    }

    if (g_stop_requested)
        fprintf(stderr, "[main] Beendet durch Signal (SIGTERM/SIGINT)\n");

    osd_destroy(osd);
    if (use_drm_native && drm_display)
        display_prepare_shutdown(drm_display);
    renderer_destroy(renderer);
    player_destroy(player);
    if (use_drm_native) {
        display_destroy(drm_display);
    } else {
        SDL_GL_DeleteContext(gl_ctx);
        SDL_DestroyWindow(window);
        SDL_Quit();
    }
    fprintf(stderr, "[main] Beendet.\n");
    return 0;
}
