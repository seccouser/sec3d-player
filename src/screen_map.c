// ---------------------------------------------------------------------------
// screen_map.c – Physische Bildschirmkoordinaten für Lentikular-Ausrichtung
// ---------------------------------------------------------------------------
#include "screen_map.h"

#include <stdio.h>
#include <stdlib.h>

#define RESIZE_DEBOUNCE_MS 200

static int  g_stable_ox = 0;
static int  g_stable_oy = 0;
static bool g_have_stable = false;
static bool g_live_resize = false;   // Live-Resize: Position einfrieren (macOS meldet sonst Müll)
static Uint32 g_last_size_event_ms = 0;

static void pixel_scale(SDL_Window *window, float *out_sx, float *out_sy)
{
    int ww = 1, wh = 1, dw = 1, dh = 1;
    SDL_GetWindowSize(window, &ww, &wh);
    display_drawable_size(window, &dw, &dh);

    float sx = (ww > 0) ? (float)dw / (float)ww : 1.f;
    float sy = (wh > 0) ? (float)dh / (float)wh : 1.f;
    if (out_sx) *out_sx = sx;
    if (out_sy) *out_sy = sy;
}

void display_drawable_size(SDL_Window *window, int *out_w, int *out_h)
{
    int dw = 1, dh = 1;
    if (!window) {
        if (out_w) *out_w = 1;
        if (out_h) *out_h = 1;
        return;
    }

    SDL_GL_GetDrawableSize(window, &dw, &dh);

#if SDL_VERSION_ATLEAST(2, 26, 0)
    if (!g_live_resize) {
        int pw = 0, ph = 0;
        SDL_GetWindowSizeInPixels(window, &pw, &ph);
        if (pw > 0 && ph > 0) {
            int dx = abs(pw - dw);
            int dy = abs(ph - dh);
            if (dx <= 4 && dy <= 4)
                { dw = pw; dh = ph; }
        }
    }
#endif

    if (dw < 1) dw = 1;
    if (dh < 1) dh = 1;
    if (out_w) *out_w = dw;
    if (out_h) *out_h = dh;
}

void display_window_to_pixel(SDL_Window *window, int lx, int ly,
                              int *out_x, int *out_y)
{
    float sx, sy;
    pixel_scale(window, &sx, &sy);
    if (out_x) *out_x = (int)(lx * sx + 0.5f);
    if (out_y) *out_y = (int)(ly * sy + 0.5f);
}

void screen_map_on_window_event(Uint8 window_event, Uint32 sdl_ticks_ms)
{
    switch (window_event) {
    case SDL_WINDOWEVENT_SIZE_CHANGED:
    case SDL_WINDOWEVENT_RESIZED:
        g_live_resize = true;
        g_last_size_event_ms = sdl_ticks_ms;
        break;
    case SDL_WINDOWEVENT_MAXIMIZED:
    case SDL_WINDOWEVENT_RESTORED:
    case SDL_WINDOWEVENT_EXPOSED:
        g_live_resize = false;
        g_last_size_event_ms = 0;
        break;
    default:
        break;
    }
}

void screen_map_tick(Uint32 sdl_ticks_ms)
{
    if (!g_live_resize || g_last_size_event_ms == 0)
        return;
    if (sdl_ticks_ms - g_last_size_event_ms >= RESIZE_DEBOUNCE_MS) {
        g_live_resize = false;
        g_last_size_event_ms = 0;
        fprintf(stderr, "[screen_map] Live-Resize beendet – Position neu kalibriert\n");
    }
}

bool screen_map_position_locked(void)
{
    return g_live_resize;
}

static bool mapping_position_sane(int wx, int wy)
{
    if (wx < -64 || wy < -64)
        return false;
    return true;
}

void physical_screen_mapping(SDL_Window *window, int display_index,
                              PhysicalScreenMapping *out)
{
    if (!out) return;

    if (!window) {
        out->offset_x = g_stable_ox;
        out->offset_y = g_stable_oy;
        return;
    }

    if (g_live_resize && g_have_stable) {
        out->offset_x = g_stable_ox;
        out->offset_y = g_stable_oy;
        return;
    }

    float sx, sy;
    pixel_scale(window, &sx, &sy);

    int wx = 0, wy = 0;
    SDL_GetWindowPosition(window, &wx, &wy);

    static int cached_top = 0, cached_left = 0;
    int top = 0, left = 0, bottom = 0, right = 0;
    Uint32 flags = SDL_GetWindowFlags(window);
    bool is_fs = (flags & (SDL_WINDOW_FULLSCREEN | SDL_WINDOW_FULLSCREEN_DESKTOP)) != 0;

    if (SDL_GetWindowBordersSize(window, &top, &left, &bottom, &right) == 0) {
        if (top > 0 || left > 0) {
            cached_top  = top;
            cached_left = left;
        }
        if (top > 0 || left > 0) {
            wx += left;
            wy += top;
        } else if (!is_fs && (cached_top > 0 || cached_left > 0)) {
            wx += cached_left;
            wy += cached_top;
        }
    } else if (cached_top > 0 || cached_left > 0) {
        wx += cached_left;
        wy += cached_top;
    }

    if (!mapping_position_sane(wx, wy)) {
        if (g_have_stable) {
            out->offset_x = g_stable_ox;
            out->offset_y = g_stable_oy;
        } else {
            out->offset_x = 0;
            out->offset_y = 0;
        }
        return;
    }

    int ox = (int)(wx * sx + 0.5f);
    int oy = (int)(wy * sy + 0.5f);

    if (is_fs && wx == 0 && wy == 0) {
        int di = SDL_GetWindowDisplayIndex(window);
        if (di < 0) di = display_index;
        if (di >= 0) {
            SDL_Rect bounds;
            if (SDL_GetDisplayBounds(di, &bounds) == 0 &&
                (bounds.x != 0 || bounds.y != 0)) {
                ox = (int)(bounds.x * sx + 0.5f);
                oy = (int)(bounds.y * sy + 0.5f);
            }
        }
    }

    g_stable_ox = ox;
    g_stable_oy = oy;
    g_have_stable = true;
    out->offset_x = ox;
    out->offset_y = oy;

    static int last_x = -999999, last_y = -999999;
    if (ox != last_x || oy != last_y) {
        int dw, dh;
        display_drawable_size(window, &dw, &dh);
        fprintf(stderr,
            "[screen_map] client origin drawable px: (%d,%d)  "
            "logical=(%d,%d) scale=%.2fx drawable=%dx%d flags=0x%x "
            "border=(%d,%d) locked=%d\n",
            ox, oy, wx, wy, sx, dw, dh, (unsigned)flags,
            cached_top, cached_left, g_live_resize ? 1 : 0);
        last_x = ox;
        last_y = oy;
    }
}
