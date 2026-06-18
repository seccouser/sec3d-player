#pragma once
// ---------------------------------------------------------------------------
// map_loader.h – Lentikular-Map laden (PNG / .lmap) und als GL-Textur hochladen
// ---------------------------------------------------------------------------
#include <stdbool.h>
#include "gl_compat.h"

typedef struct LenticularMap {
    GLuint texture;
    int    width;
    int    height;
} LenticularMap;

// Lädt PNG oder .lmap (RGBA8). Gibt false bei Fehler zurück.
bool lenticular_map_load(LenticularMap *map, const char *path);

// Erzeugt eine Map-Textur aus der Berechnungsformel (wie lenticular.frag).
// Nützlich zum Testen ohne kalibrierte Map-Datei.
bool lenticular_map_generate(LenticularMap *map, int width, int height,
                              int numViews, int wn, int wz, int flipAngle);

// Erzeugt eine .lmap-Datei aus der Berechnungsformel (ohne OpenGL).
bool lenticular_map_write_file(const char *path, int width, int height,
                                int numViews, int wn, int wz, int flipAngle);

// Gibt GPU-Textur frei.
void lenticular_map_destroy(LenticularMap *map);
