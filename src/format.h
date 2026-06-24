#pragma once
// ---------------------------------------------------------------------------
// format.h – Multi-View-Format-Erkennung aus dem Dateinamen
// (Port der Logik aus mpv40_355_ud / sec3dutil.c)
// ---------------------------------------------------------------------------
#include <stdbool.h>

typedef enum {
    VIEW_FMT_UNKNOWN = 0,
    VIEW_FMT_SBS,           // Side-by-Side, 2 Views
    VIEW_FMT_TOP_BOTTOM,    // Top-Bottom, 2 Views
    VIEW_FMT_MOSAIC,        // N×M-Mosaik
    VIEW_FMT_TRI5,          // 2×3-Grid, 5 Views
    VIEW_FMT_TRI8,          // 3×3-Grid, 8 Views
} ViewFormat;

typedef struct ViewFormatInfo {
    ViewFormat format;
    int  cols;        // Grid-Spalten im Quellvideo
    int  rows;        // Grid-Zeilen
    int  numViews;    // Aktive Views
    bool reverse;     // View-0 unten-rechts (rmosaic)
} ViewFormatInfo;

// Erkennt das Format aus dem Dateipfad (nur Dateiname wird ausgewertet).
ViewFormatInfo format_detect_from_path(const char *path);

// String → Format (für --format und Config); unbekannt → VIEW_FMT_UNKNOWN.
ViewFormat     format_from_string(const char *name);

// Relativer Shader-Pfad für ein View-Split-Format (NULL = passthrough).
const char    *format_split_shader(ViewFormat fmt);
bool           format_uses_view_split(ViewFormat fmt);

// Lesbarer Name für Log-Ausgabe.
const char    *format_name(ViewFormat fmt);
