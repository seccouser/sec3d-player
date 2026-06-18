// ---------------------------------------------------------------------------
// config.c – Einfache INI-Konfiguration
// ---------------------------------------------------------------------------
#include "config.h"

#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

// ---------------------------------------------------------------------------
void config_set_defaults(AppConfig *cfg)
{
    *cfg = (AppConfig){
        .format          = "auto",
        .view_index      = 0,
        .mosaic_cols     = 4,
        .mosaic_rows     = 4,
        .mosaic_reverse  = false,
        .lenticular      = false,
        .num_views       = 7,
        .wn              = 5,
        .wz              = 4,
        .flip_angle      = 0,
        .mstart          = 0,
        .map_file        = "",
        .lenticular_mode = "calc",
        .map_generate    = false,
        .hq              = true,
        .display_index   = 0,
        .force_window    = false,
    };
}

// ---------------------------------------------------------------------------
static char *trim(char *s)
{
    while (*s && isspace((unsigned char)*s)) s++;
    if (!*s) return s;
    char *end = s + strlen(s) - 1;
    while (end > s && isspace((unsigned char)*end)) *end-- = '\0';
    return s;
}

static bool parse_bool(const char *v)
{
    return strcmp(v, "1") == 0 || strcmp(v, "true") == 0 ||
           strcmp(v, "yes") == 0  || strcmp(v, "on") == 0;
}

static void apply_key(AppConfig *cfg, const char *section,
                      const char *key, const char *value)
{
    if (strcmp(section, "video") == 0) {
        if      (strcmp(key, "format")      == 0) strncpy(cfg->format, value, sizeof(cfg->format) - 1);
        else if (strcmp(key, "view_index")  == 0) cfg->view_index = atoi(value);
    } else if (strcmp(section, "mosaic") == 0) {
        if      (strcmp(key, "cols")    == 0) cfg->mosaic_cols = atoi(value);
        else if (strcmp(key, "rows")    == 0) cfg->mosaic_rows = atoi(value);
        else if (strcmp(key, "reverse") == 0) cfg->mosaic_reverse = parse_bool(value);
    } else if (strcmp(section, "lenticular") == 0) {
        if      (strcmp(key, "enabled")     == 0) cfg->lenticular = parse_bool(value);
        else if (strcmp(key, "views")       == 0) cfg->num_views = atoi(value);
        else if (strcmp(key, "wn")          == 0) cfg->wn = atoi(value);
        else if (strcmp(key, "wz")          == 0) cfg->wz = atoi(value);
        else if (strcmp(key, "flip")        == 0) cfg->flip_angle = parse_bool(value) ? 1 : 0;
        else if (strcmp(key, "mstart")      == 0) cfg->mstart = atoi(value);
        else if (strcmp(key, "map_file")    == 0) strncpy(cfg->map_file, value, sizeof(cfg->map_file) - 1);
        else if (strcmp(key, "mode")        == 0) strncpy(cfg->lenticular_mode, value, sizeof(cfg->lenticular_mode) - 1);
        else if (strcmp(key, "map_generate") == 0) cfg->map_generate = parse_bool(value);
        else if (strcmp(key, "hq")            == 0) cfg->hq = parse_bool(value);
    } else if (strcmp(section, "display") == 0) {
        if      (strcmp(key, "monitor")     == 0) cfg->display_index = atoi(value);
        else if (strcmp(key, "window")      == 0) cfg->force_window = parse_bool(value);
    }
}

// ---------------------------------------------------------------------------
bool config_load(AppConfig *cfg, const char *path)
{
    FILE *f = fopen(path, "r");
    if (!f) {
        fprintf(stderr, "[config] Datei nicht gefunden: %s\n", path);
        return false;
    }

    char line[512];
    char section[64] = "";

    while (fgets(line, sizeof(line), f)) {
        char *s = trim(line);
        if (!s[0] || s[0] == '#' || s[0] == ';') continue;

        if (s[0] == '[') {
            char *end = strchr(s, ']');
            if (!end) continue;
            *end = '\0';
            strncpy(section, s + 1, sizeof(section) - 1);
            section[sizeof(section) - 1] = '\0';
            continue;
        }

        char *eq = strchr(s, '=');
        if (!eq) continue;
        *eq = '\0';
        char *key = trim(s);
        char *val = trim(eq + 1);
        apply_key(cfg, section, key, val);
    }

    fclose(f);
    fprintf(stderr, "[config] Geladen: %s\n", path);
    return true;
}

// ---------------------------------------------------------------------------
void config_apply_format_auto(AppConfig *cfg, const char *video_path)
{
    if (format_from_string(cfg->format) != VIEW_FMT_UNKNOWN)
        return;

    ViewFormatInfo detected = format_detect_from_path(video_path);
    if (detected.format == VIEW_FMT_UNKNOWN) return;

    cfg->mosaic_cols    = detected.cols;
    cfg->mosaic_rows    = detected.rows;
    cfg->mosaic_reverse = detected.reverse;
}

// ---------------------------------------------------------------------------
ViewFormatInfo config_resolve_format(const AppConfig *cfg, const char *video_path)
{
    char fmt[32];
    strncpy(fmt, cfg->format, sizeof(fmt) - 1);
    fmt[sizeof(fmt) - 1] = '\0';
    for (char *p = fmt; *p; p++)
        *p = (char)tolower((unsigned char)*p);

    if (strcmp(fmt, "passthrough") == 0) {
        return (ViewFormatInfo){ .format = VIEW_FMT_UNKNOWN };
    }

    ViewFormat forced = format_from_string(cfg->format);

    if (forced != VIEW_FMT_UNKNOWN) {
        ViewFormatInfo info = {
            .format   = forced,
            .cols     = cfg->mosaic_cols > 0 ? cfg->mosaic_cols : 4,
            .rows     = cfg->mosaic_rows > 0 ? cfg->mosaic_rows : 4,
            .reverse  = cfg->mosaic_reverse,
            .numViews = cfg->num_views,
        };

        switch (forced) {
        case VIEW_FMT_SBS:
            info.cols = 2; info.rows = 1; info.numViews = 2;
            break;
        case VIEW_FMT_TOP_BOTTOM:
            info.cols = 1; info.rows = 2; info.numViews = 2;
            break;
        case VIEW_FMT_TRI5:
            info.cols = 2; info.rows = 3; info.numViews = 5;
            break;
        case VIEW_FMT_TRI8:
            info.cols = 3; info.rows = 3; info.numViews = 8;
            break;
        case VIEW_FMT_MOSAIC:
            info.numViews = info.cols * info.rows;
            break;
        default:
            break;
        }
        return info;
    }

    ViewFormatInfo detected = format_detect_from_path(video_path);
    if (detected.format != VIEW_FMT_UNKNOWN)
        return detected;

    return detected;
}
