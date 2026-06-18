#pragma once
// ---------------------------------------------------------------------------
// screen_map.h – Fenster → physische Bildschirmkoordinaten (drawable pixels)
// ---------------------------------------------------------------------------
#include <SDL2/SDL.h>
#include <stdbool.h>

typedef struct PhysicalScreenMapping {
    int offset_x;   // zu gl_FragCoord.x addieren
    int offset_y;   // von yt abziehen (Referenz-Konvention, flip=0)
} PhysicalScreenMapping;

// Einheitliche Drawable-Größe (gl_FragCoord / FBO / Viewport) – macOS-HiDPI-sicher.
void display_drawable_size(SDL_Window *window, int *out_w, int *out_h);

// Logische Fensterposition → drawable Pixel (Maus/HiDPI).
void display_window_to_pixel(SDL_Window *window, int lx, int ly, int *out_x, int *out_y);

// SDL-Fenster-Events melden (SIZE_CHANGED, MOVED, …).
void screen_map_on_window_event(Uint8 window_event, Uint32 sdl_ticks_ms);

// Debounce-Zähler (pro Frame aus main aufrufen).
void screen_map_tick(Uint32 sdl_ticks_ms);

// true = Live-Resize (Position eingefroren, Größe/Shader laufen weiter).
bool screen_map_position_locked(void);

void physical_screen_mapping(SDL_Window *window, int display_index,
                              PhysicalScreenMapping *out);
