#pragma once
// ---------------------------------------------------------------------------
// config.h – Einfache INI-Konfiguration (Phase 2)
// ---------------------------------------------------------------------------
#include <stdbool.h>
#include "format.h"

typedef struct AppConfig {
    // [video]
    char format[32];        // auto | sbs | topbottom | mosaic | tri5 | tri8
    int  view_index;        // Anzuzeigender View im Split-Modus

    // [mosaic]
    int  mosaic_cols;
    int  mosaic_rows;
    bool mosaic_reverse;

    // [lenticular]
    bool lenticular;
    int  num_views;
    int  wn;
    int  wz;
    int  flip_angle;
    int  mstart;
    char map_file[512];       // Pfad zur Lentikular-Map (.png / .lmap)
    char lenticular_mode[16]; // calc | map | auto
    bool map_generate;        // Map aus Formel erzeugen
    bool hq;                  // HQ-Modus (feinere Tracking-Schritte)

    // [display]
    int  display_index;
    bool force_window;
} AppConfig;

void config_set_defaults(AppConfig *cfg);

// Lädt eine INI-Datei; unbekannte Keys werden ignoriert.
// Gibt false zurück wenn die Datei nicht geöffnet werden konnte.
bool config_load(AppConfig *cfg, const char *path);

// Wendet format=auto + Dateipfad an; überschreibt mosaic_* wenn erkannt.
void config_apply_format_auto(AppConfig *cfg, const char *video_path);

// Liefert das effektive View-Format (Config-Override oder Auto-Erkennung).
ViewFormatInfo config_resolve_format(const AppConfig *cfg, const char *video_path);
