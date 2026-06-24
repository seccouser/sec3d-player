#pragma once
// ---------------------------------------------------------------------------
// render.h – OpenGL FBO-Pipeline und Shader-Rendering
// ---------------------------------------------------------------------------
#include <stdbool.h>
#include "gl_compat.h"
#include "player.h"
#include "map_loader.h"
#include "screen_map.h"
#include <SDL2/SDL.h>

// ---------------------------------------------------------------------------
// Lentikular-Display-Konfiguration
// Wird als Uniform-Block an den Lentikular-Shader übergeben.
// ---------------------------------------------------------------------------
typedef struct LenticularConfig {
    int  numViews;      // Anzahl aktiver Views          (z.B. 7)
    int  wn;            // Horizontaler Winkelanteil     (z.B. 5 = secwn)
    int  wz;            // Vertikaler Winkelanteil       (z.B. 4 = secwz)
    int  flipAngle;     // 0 = kippt links, 1 = rechts   (0 = Standard)
    int  mstart;        // View-Startversatz             (0 = Standard, wie secm)
    int  mosaicCols;    // Grid-Spalten im Quellvideo    (z.B. 4)
    int  mosaicRows;    // Grid-Zeilen im Quellvideo     (z.B. 4)
    int  mosaicReverse; // 0 = View-0 oben-links (normal), 1 = View-0 unten-rechts
    bool use_map;       // true = lenticular_map.frag, false = native_hq.frag
    float trackOffset;  // Tracking-Versatz (Map-Modus / Phase 4)
    bool hq_mode;       // HQ: wn×views virtuelle Positionen (feineres Tracking)
    int  viewstart;     // Native: Tile-Versatz im Mosaik (Shift+F6/F7)
    int  screenOffsetX;
    int  screenOffsetY;
    int  screenFineX;
    int  screenFineY;
} LenticularConfig;

// Standard-Konfiguration für dein Display (secv=7, secwz=4, secwn=5)
static inline LenticularConfig lenticular_config_default(void) {
    return (LenticularConfig){
        .numViews      = 7,
        .wn            = 5,
        .wz            = 4,
        .flipAngle     = 0,   // kippt nach links
        .mstart        = 0,
        .mosaicCols    = 4,
        .mosaicRows    = 4,
        .mosaicReverse = 0,   // normal: View-0 oben-links
        .use_map       = false,
        .trackOffset   = 0.0f,
        .hq_mode       = false,  // Native zuerst (F8 = HQ)
        .viewstart     = 0,
        .screenOffsetX = 0,
        .screenOffsetY = 0,
        .screenFineX   = 0,
        .screenFineY   = 0,
    };
}

// ---------------------------------------------------------------------------
// Renderer
// ---------------------------------------------------------------------------
typedef struct Renderer {
    // FBO in das libmpv rendert
    GLuint  fbo;
    GLuint  fbo_texture;
    int     fbo_width;
    int     fbo_height;

    // Fullscreen-Quad Geometrie
    GLuint  quad_vao;
    GLuint  quad_vbo;

    // Shader-Programm (video.vert + aktueller Fragment-Shader)
    GLuint  shader_program;

    // Gecachte Uniform-Locations (Standard)
    GLint   u_videoTex;

    // Gecachte Uniform-Locations (View-Split + Lentikular)
    GLint   u_viewIndex;
    GLint   u_mosaicCols;
    GLint   u_mosaicRows;
    GLint   u_numViews;
    GLint   u_mosaicReverse;
    GLint   u_wn;
    GLint   u_wz;
    GLint   u_flipAngle;
    GLint   u_mstart;
    GLint   u_displaySize;
    GLint   u_lenticularMap;
    GLint   u_trackOffset;
    GLint   u_hq;
    GLint   u_viewstart;
    GLint   u_screenOffsetX;
    GLint   u_screenOffsetY;
    GLint   u_screenFineX;
    GLint   u_screenFineY;
    GLint   u_heightAdjust;
    GLint   u_calibSize;
    GLint   u_mapSize;
    GLint   u_debugViews;

    int     display_index;
    int     phase_ref_width;
    int     phase_ref_height;

    // Lentikular-Map (Phase 3)
    LenticularMap    lenticular_map;
    bool             lenticular_map_loaded;

    // Aktuelle Lentikular-Konfiguration
    LenticularConfig lenticular;
    bool             lenticular_active;   // true = Lentikular-Shader aktiv

    // View-Split (Phase 2: SBS / Top-Bottom / Mosaik-Vorschau)
    int              view_index;
    bool             view_split_active;
    bool             nearest_sampling;    // GL_NEAREST für Mosaik/Lentikular
    bool             composite_dirty;     // Uniform/Modus — Re-Composite ohne neuen mpv-Frame
    int              fbo_check_frames;    // FBO-Diagnose nach mpv (Rest-Zähler)

    // Fenstergröße
    int     win_width;
    int     win_height;

    // Shader-Dateipfade (für Hot-Reload via 'R')
    char    vert_path[512];
    char    frag_path[512];
} Renderer;

// ---------------------------------------------------------------------------
// API
// ---------------------------------------------------------------------------

// Erzeugt Renderer. vert_path/frag_path = Pfade zu den GLSL-Dateien.
Renderer *renderer_create(int width, int height,
                           const char *vert_path, const char *frag_path);

void renderer_destroy(Renderer *r);

// Passt FBO und Viewport an neue Fenstergröße an.
void renderer_resize(Renderer *r, int width, int height);

// Aktiviert den Lentikular-Modus mit den angegebenen Parametern.
// Muss nach renderer_create() aufgerufen werden.
void renderer_set_lenticular(Renderer *r, const LenticularConfig *cfg);

// Lentikular-Map aus Datei laden (.png / .lmap). Muss im Map-Modus aufgerufen werden.
bool renderer_load_lenticular_map(Renderer *r, const char *path);

// Map aus Berechnungsformel generieren (Display-Größe = Fenstergröße).
bool renderer_generate_lenticular_map(Renderer *r);

// Tracking-Offset setzen (Phase 4-Vorbereitung).
void renderer_set_track_offset(Renderer *r, float offset);

// Aktiviert View-Split-Vorschau (SBS / Top-Bottom / Mosaik).
void renderer_set_view_split(Renderer *r, int view_index,
                              int mosaic_cols, int mosaic_rows,
                              int mosaic_reverse, bool nearest);

// View-Index zur Laufzeit ändern (Tasten [ ]).
void renderer_set_view_index(Renderer *r, int view_index);

// Ein kompletter Render-Durchgang:
//   1. libmpv → FBO  (übersprungen wenn skip_mpv=true, z.B. im Test-Shader-Modus)
//   2. FBO-Textur via Shader → Bildschirm
// width/height = 0 → Größe aus SDL_Window abfragen (empfohlen)
void renderer_draw(Renderer *r, Player *p, bool skip_mpv, SDL_Window *window);

// Shader aus Dateien neu laden (Hot-Reload via 'R').
bool renderer_reload_shader(Renderer *r);

// Fragment-Shader zur Laufzeit wechseln (F3/F4/F5).
bool renderer_switch_fragment(Renderer *r, const char *frag_path);

// Shader vorab kompilieren (F3/F4/F5 ohne Laufzeit-Compile — vermeidet GPU-Hänger).
void renderer_preload_fragment(Renderer *r, const char *frag_path);

typedef enum {
    RENDER_OUTPUT_SOURCE = 0,   // F3: 2D-Quelle ohne 3D
    RENDER_OUTPUT_LENTICULAR,   // F4: Lentikular-3D
    RENDER_OUTPUT_TEST,         // F5: Rot/Schwarz-Testbild
} RenderOutputMode;

// Ausgabemodus setzen (nach renderer_switch_fragment aufrufen).
void renderer_apply_output_mode(Renderer *r, RenderOutputMode mode,
                                 const LenticularConfig *cfg);

// Monitor-Index für screen_map (einmal aus main setzen).
void renderer_set_display_index(Renderer *r, int display_index);

// Fenster → physische Monitor-Koordinaten (Vollbild/Verschieben/Resize/HiDPI).
void renderer_update_screen_mapping(Renderer *r, SDL_Window *window, int display_index);
void renderer_update_screen_mapping_direct(Renderer *r, const PhysicalScreenMapping *map);
void renderer_draw_size(Renderer *r, Player *p, bool skip_mpv, int width, int height);
void renderer_update_screen_mapping_direct(Renderer *r, const PhysicalScreenMapping *map);
void renderer_draw_size(Renderer *r, Player *p, bool skip_mpv, int width, int height);

// mstart / HQ-Uniforms aktualisieren (F6/F7, ohne Shader-Wechsel).
void renderer_update_lenticular_params(Renderer *r, const LenticularConfig *cfg);

void renderer_mark_dirty(Renderer *r);
bool renderer_is_dirty(const Renderer *r);
void renderer_clear_dirty(Renderer *r);
