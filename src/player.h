#pragma once
// ---------------------------------------------------------------------------
// player.h – libmpv Render-API Wrapper
//
// Kapselt alles rund um libmpv:
//   - Instanz-Erzeugung & Initialisierung
//   - Render-Context (OpenGL, muss im GL-Thread aufgerufen werden)
//   - Event-Verarbeitung (von mpv's internem Event-System)
//   - Frame-Rendering in ein FBO
//
// Erweiterungspunkte für Phase 2+:
//   - player_get_video_params() → Auflösung, Framerate, Format
//   - player_set_property()     → pause, speed, audio-delay, ...
// ---------------------------------------------------------------------------
#include <stdbool.h>
#include <stdatomic.h>

#include <mpv/client.h>
#include <mpv/render_gl.h>

#include "display.h"

typedef struct Player {
    mpv_handle         *mpv;
    mpv_render_context *render_ctx;

    // Gesetzt von mpv's internem Thread, gelesen von Render-Thread.
    // Flag = 1  →  mpv hat einen neuen Frame oder Zustandsänderung.
    atomic_int          render_update_flag;

    // Gesetzt wenn mpv einen Wakeup sendet (Events im Queue).
    // Wird via SDL_PushEvent an den Hauptthread gemeldet.
    atomic_int          wakeup_flag;

    // Gesetzt wenn die Datei zuende ist oder ein Fehler aufgetreten ist.
    bool                eof;
    bool                load_failed;
    int                 load_error;
} Player;

// ---------------------------------------------------------------------------
// Lebenszeit
// ---------------------------------------------------------------------------

// Erzeugt mpv-Instanz und setzt Grundoptionen.
// Gibt NULL zurück bei Fehler.
Player *player_create(void);

void player_set_gl_proc_loader(void *(*fn)(void *ctx, const char *name), void *ctx);
void player_set_wakeup_notify(void (*fn)(void));

// Erstellt den OpenGL-Render-Context.
// MUSS aus dem GL-Thread heraus aufgerufen werden (nach SDL_GL_CreateContext).
// Gibt false zurück bei Fehler.
bool player_init_render(Player *p);
bool player_init_render_drm(Player *p, const Sec3dDrmMpvParams *drm);
void player_destroy(Player *p);

void player_set_gl_proc_loader(void *(*fn)(void *ctx, const char *name), void *ctx);
void player_set_wakeup_notify(void (*fn)(void));

void player_destroy(Player *p);

// ---------------------------------------------------------------------------
// Steuerung
// ---------------------------------------------------------------------------

// Lädt eine Videodatei (oder URL). Startet die Wiedergabe sofort.
void player_load_file(Player *p, const char *path);

// Pause umschalten.
void player_toggle_pause(Player *p);

// Springe vor/zurück (Sekunden).
void player_seek(Player *p, double seconds);

// Absolute Position (Sekunden) oder Bruchteil 0..1 der Dauer.
void player_seek_absolute(Player *p, double seconds);
void player_seek_fraction(Player *p, double fraction);

void player_set_pause(Player *p, bool paused);
void player_volume_delta(Player *p, double delta);

typedef struct PlaybackInfo {
    double time_pos;
    double duration;
    bool   paused;
    double volume;
    char   title[512];
} PlaybackInfo;

// Liefert false wenn noch keine Metadaten verfügbar.
bool player_get_playback_info(Player *p, PlaybackInfo *info);

// ---------------------------------------------------------------------------
// Render-Integration
// ---------------------------------------------------------------------------

// Rendert den aktuellen Frame in das angegebene FBO.
// fbo_id=0 rendert direkt in den Default-Framebuffer.
// flip_y=1 korrigiert die Y-Umkehrung (nötig wenn fbo_id != 0).
void player_render_to_fbo(Player *p, int fbo_id, int width, int height, int flip_y);

// Gibt true zurück wenn mpv meldet, dass ein neues Frame bereit ist.
bool player_needs_render_update(Player *p);

// Video dekodiert und liefert gültige Abmessungen (dwidth/dheight > 0).
bool player_video_ready(Player *p);
bool player_load_failed(Player *p);

// ---------------------------------------------------------------------------
// Event-Verarbeitung
// ---------------------------------------------------------------------------

// Verarbeitet alle ausstehenden mpv-Events (non-blocking).
// Muss aus dem Hauptthread aufgerufen werden.
void player_process_events(Player *p);
