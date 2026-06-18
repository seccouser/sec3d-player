// ---------------------------------------------------------------------------
// map_loader.c – Lentikular-Map laden und hochladen
//
// Unterstützte Formate:
//   .png  – RGBA8 via stb_image
//   .lmap – Binär: "LMAP" + version(u32) + width(u32) + height(u32) + RGBA8
// ---------------------------------------------------------------------------
#include "map_loader.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>

#define STB_IMAGE_IMPLEMENTATION
#define STBI_ONLY_PNG
#define STBI_NO_STDIO
#include "stb_image.h"

// ---------------------------------------------------------------------------
static int posmod(int a, int b)
{
    if (b == 0) return 0;
    int r = a % b;
    return (r < 0) ? (r + abs(b)) : r;
}

static const char *ext_of(const char *path)
{
    const char *dot = strrchr(path, '.');
    return dot ? dot : "";
}

static bool ext_is(const char *path, const char *ext)
{
    const char *e = ext_of(path);
    if (strlen(e) != strlen(ext)) return false;
    for (size_t i = 0; ext[i]; i++) {
        char a = e[i], b = ext[i];
        if (a >= 'A' && a <= 'Z') a = (char)(a + 32);
        if (b >= 'A' && b <= 'Z') b = (char)(b + 32);
        if (a != b) return false;
    }
    return true;
}

// ---------------------------------------------------------------------------
static bool upload_rgba(LenticularMap *map, int w, int h,
                         const unsigned char *rgba, bool owned)
{
    if (map->texture) {
        glDeleteTextures(1, &map->texture);
        map->texture = 0;
    }

    glGenTextures(1, &map->texture);
    glBindTexture(GL_TEXTURE_2D, map->texture);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, w, h, 0,
                 GL_RGBA, GL_UNSIGNED_BYTE, rgba);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    glBindTexture(GL_TEXTURE_2D, 0);

    map->width  = w;
    map->height = h;

    if (owned) free((void *)rgba);
    return true;
}

// ---------------------------------------------------------------------------
static bool load_lmap_file(LenticularMap *map, const char *path)
{
    FILE *f = fopen(path, "rb");
    if (!f) {
        fprintf(stderr, "[map] Datei nicht gefunden: %s\n", path);
        return false;
    }

    char magic[4];
    uint32_t version, w, h;
    if (fread(magic, 1, 4, f) != 4 || memcmp(magic, "LMAP", 4) != 0) {
        fprintf(stderr, "[map] Ungültiger .lmap-Header: %s\n", path);
        fclose(f);
        return false;
    }
    if (fread(&version, 4, 1, f) != 1 || version != 1) {
        fprintf(stderr, "[map] Unsupported .lmap version in %s\n", path);
        fclose(f);
        return false;
    }
    if (fread(&w, 4, 1, f) != 1 || fread(&h, 4, 1, f) != 1) {
        fprintf(stderr, "[map] .lmap Header unvollständig: %s\n", path);
        fclose(f);
        return false;
    }
    if (w == 0 || h == 0 || w > 16384 || h > 16384) {
        fprintf(stderr, "[map] Ungültige .lmap Größe %ux%u\n", w, h);
        fclose(f);
        return false;
    }

    size_t bytes = (size_t)w * (size_t)h * 4;
    unsigned char *rgba = (unsigned char *)malloc(bytes);
    if (!rgba) { fclose(f); return false; }

    if (fread(rgba, 1, bytes, f) != bytes) {
        fprintf(stderr, "[map] .lmap Daten unvollständig: %s\n", path);
        free(rgba);
        fclose(f);
        return false;
    }
    fclose(f);

    fprintf(stderr, "[map] .lmap geladen: %s (%ux%u)\n", path, w, h);
    return upload_rgba(map, (int)w, (int)h, rgba, true);
}

// ---------------------------------------------------------------------------
static bool load_png_file(LenticularMap *map, const char *path)
{
    FILE *f = fopen(path, "rb");
    if (!f) {
        fprintf(stderr, "[map] Datei nicht gefunden: %s\n", path);
        return false;
    }
    fseek(f, 0, SEEK_END);
    long sz = ftell(f);
    fseek(f, 0, SEEK_SET);
    if (sz <= 0) { fclose(f); return false; }

    unsigned char *file_data = (unsigned char *)malloc((size_t)sz);
    if (!file_data) { fclose(f); return false; }
    if (fread(file_data, 1, (size_t)sz, f) != (size_t)sz) {
        free(file_data);
        fclose(f);
        return false;
    }
    fclose(f);

    int w, h, comp;
    unsigned char *rgba = stbi_load_from_memory(
        file_data, (int)sz, &w, &h, &comp, 4);
    free(file_data);

    if (!rgba) {
        fprintf(stderr, "[map] PNG decode fehlgeschlagen: %s\n", path);
        return false;
    }

    fprintf(stderr, "[map] PNG geladen: %s (%dx%d)\n", path, w, h);
    return upload_rgba(map, w, h, rgba, true);
}

// ---------------------------------------------------------------------------
bool lenticular_map_load(LenticularMap *map, const char *path)
{
    if (!map || !path) return false;
    map->texture = 0;
    map->width   = 0;
    map->height  = 0;

    if (ext_is(path, ".lmap")) return load_lmap_file(map, path);
    if (ext_is(path, ".png"))  return load_png_file(map, path);

    fprintf(stderr, "[map] Unbekanntes Format (erwarte .png oder .lmap): %s\n", path);
    return false;
}

// ---------------------------------------------------------------------------
static unsigned char *build_map_pixels(int width, int height,
                                        int numViews, int wn, int wz,
                                        int flipAngle)
{
    if (width <= 0 || height <= 0) return NULL;

    int safeViews = numViews > 0 ? numViews : 1;
    int safeWn    = wn > 0 ? wn : 1;
    float wz_f    = (float)wz;

    size_t pixels = (size_t)width * (size_t)height * 4;
    unsigned char *rgba = (unsigned char *)calloc(1, pixels);
    if (!rgba) return NULL;

    for (int y = 0; y < height; y++) {
        int yt = y;
        if (flipAngle)
            yt = (height - 1) - y;

        float zwischen_yt = (float)yt * wz_f;

        for (int x = 0; x < width; x++) {
            int sr = (x * 3) + (int)(zwischen_yt / (float)safeWn);
            int vr = posmod(sr,     safeViews);
            int vg = posmod(sr + 1, safeViews);
            int vb = posmod(sr + 2, safeViews);

            size_t i = ((size_t)y * (size_t)width + (size_t)x) * 4;
            rgba[i + 0] = (unsigned char)((vr * 255) / safeViews);
            rgba[i + 1] = (unsigned char)((vg * 255) / safeViews);
            rgba[i + 2] = (unsigned char)((vb * 255) / safeViews);
            rgba[i + 3] = 255;
        }
    }
    return rgba;
}

// ---------------------------------------------------------------------------
static bool write_lmap_raw(const char *path, int width, int height,
                            const unsigned char *rgba)
{
    FILE *f = fopen(path, "wb");
    if (!f) return false;

    uint32_t version = 1;
    uint32_t w = (uint32_t)width;
    uint32_t h = (uint32_t)height;
    fwrite("LMAP", 1, 4, f);
    fwrite(&version, 4, 1, f);
    fwrite(&w, 4, 1, f);
    fwrite(&h, 4, 1, f);
    size_t bytes = (size_t)w * (size_t)h * 4;
    fwrite(rgba, 1, bytes, f);
    fclose(f);
    return true;
}

// ---------------------------------------------------------------------------
bool lenticular_map_write_file(const char *path, int width, int height,
                                int numViews, int wn, int wz, int flipAngle)
{
    unsigned char *rgba = build_map_pixels(width, height, numViews, wn, wz, flipAngle);
    if (!rgba) return false;

    bool ok = write_lmap_raw(path, width, height, rgba);
    free(rgba);
    if (ok)
        fprintf(stderr, "[map] .lmap geschrieben: %s (%dx%d)\n", path, width, height);
    return ok;
}

// ---------------------------------------------------------------------------
bool lenticular_map_generate(LenticularMap *map, int width, int height,
                              int numViews, int wn, int wz, int flipAngle)
{
    if (!map || width <= 0 || height <= 0) return false;

    unsigned char *rgba = build_map_pixels(width, height, numViews, wn, wz, flipAngle);
    if (!rgba) return false;

    fprintf(stderr,
        "[map] Generiert: %dx%d views=%d wn=%d wz=%d flip=%d\n",
        width, height, numViews > 0 ? numViews : 1, wn > 0 ? wn : 1, wz, flipAngle);

    return upload_rgba(map, width, height, rgba, true);
}

// ---------------------------------------------------------------------------
bool lenticular_map_save_lmap(const LenticularMap *map, const char *path,
                               const unsigned char *pixels)
{
    if (!map || !path || !pixels || map->width <= 0 || map->height <= 0)
        return false;
    if (!write_lmap_raw(path, map->width, map->height, pixels)) return false;
    fprintf(stderr, "[map] Gespeichert: %s (%dx%d)\n", path, map->width, map->height);
    return true;
}

// ---------------------------------------------------------------------------
void lenticular_map_destroy(LenticularMap *map)
{
    if (!map) return;
    if (map->texture) glDeleteTextures(1, &map->texture);
    map->texture = 0;
    map->width   = 0;
    map->height  = 0;
}
