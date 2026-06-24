// ---------------------------------------------------------------------------
// format.c – Multi-View-Format-Erkennung aus dem Dateinamen
// ---------------------------------------------------------------------------
#include "format.h"

#include <ctype.h>
#include <stdio.h>
#include <string.h>

// ---------------------------------------------------------------------------
static void to_lower_copy(const char *src, char *dst, size_t dst_size)
{
    size_t i;
    for (i = 0; src[i] && i + 1 < dst_size; i++)
        dst[i] = (char)tolower((unsigned char)src[i]);
    dst[i] = '\0';
}

static const char *basename_of(const char *path)
{
    const char *p = strrchr(path, '/');
#ifdef _WIN32
    if (!p) p = strrchr(path, '\\');
#endif
    return p ? p + 1 : path;
}

static bool is_sep(char c)
{
    return c == '.' || c == '-' || c == '_';
}

static bool parse_mosaic_dims(const char *p, int *cols, int *rows)
{
    while (p && is_sep(*p)) p++;
    if (!p || !*p) return false;
    if (sscanf(p, "%dx%d", cols, rows) != 2) return false;
    if (*cols <= 0 || *rows <= 0) return false;
    const char *after = p;
    while (*after && isdigit((unsigned char)*after)) after++;
    if (*after != 'x' && *after != 'X') return false;
    after++;
    while (*after && isdigit((unsigned char)*after)) after++;
    return !*after || is_sep(*after);
}

// Token (z. B. "sbs") nur an Wortgrenzen [. _ -]
static bool match_token(const char *name, const char *token)
{
    size_t tlen = strlen(token);
    if (tlen == 0) return false;

    for (const char *p = name; (p = strstr(p, token)) != NULL; p++) {
        bool left_ok  = (p == name) || is_sep(p[-1]);
        char next     = p[tlen];
        bool right_ok = !next || is_sep(next);
        if (left_ok && right_ok) return true;
    }
    return false;
}

static bool scan_mosaic_tag(const char *name, bool reverse, ViewFormatInfo *info)
{
    const char *needle = reverse ? "rmosaic" : "mosaic";
    size_t nlen = strlen(needle);

    for (const char *p = name; (p = strstr(p, needle)) != NULL; p++) {
        if (p > name && !is_sep(p[-1]) && !isdigit((unsigned char)p[-1]))
            { p++; continue; }

        const char *dims = p + nlen;
        int cols = 0, rows = 0;
        if (!parse_mosaic_dims(dims, &cols, &rows)) {
            p++;
            continue;
        }

        info->format   = VIEW_FMT_MOSAIC;
        info->reverse  = reverse;
        info->cols     = cols;
        info->rows     = rows;
        info->numViews = cols * rows;
        return true;
    }
    return false;
}

// ---------------------------------------------------------------------------
ViewFormatInfo format_detect_from_path(const char *path)
{
    ViewFormatInfo info = {
        .format    = VIEW_FMT_UNKNOWN,
        .cols      = 1,
        .rows      = 1,
        .numViews  = 1,
        .reverse   = false,
    };

    if (!path) return info;

    char name[512];
    to_lower_copy(basename_of(path), name, sizeof(name));

    // Mosaik (rmosaic vor mosaic – längerer Tag zuerst)
    if (scan_mosaic_tag(name, true, &info))  return info;
    if (scan_mosaic_tag(name, false, &info)) return info;

    if (strstr(name, ".tri5.") || match_token(name, "tri5")) {
        info.format   = VIEW_FMT_TRI5;
        info.cols     = 2;
        info.rows     = 3;
        info.numViews = 5;
        return info;
    }

    if (strstr(name, ".tri8.") || match_token(name, "tri8")) {
        info.format   = VIEW_FMT_TRI8;
        info.cols     = 3;
        info.rows     = 3;
        info.numViews = 8;
        return info;
    }

    if (match_token(name, "sbs") ||
        match_token(name, "sidebyside") ||
        match_token(name, "side-by-side")) {
        info.format   = VIEW_FMT_SBS;
        info.cols     = 2;
        info.rows     = 1;
        info.numViews = 2;
        return info;
    }

    if (match_token(name, "topbottom") ||
        match_token(name, "top-bottom") ||
        match_token(name, "top_bottom") ||
        match_token(name, "tb")) {
        info.format   = VIEW_FMT_TOP_BOTTOM;
        info.cols     = 1;
        info.rows     = 2;
        info.numViews = 2;
        return info;
    }

    return info;
}

// ---------------------------------------------------------------------------
ViewFormat format_from_string(const char *name)
{
    if (!name || !name[0]) return VIEW_FMT_UNKNOWN;

    char s[32];
    to_lower_copy(name, s, sizeof(s));

    if (strcmp(s, "auto") == 0 || strcmp(s, "passthrough") == 0)
        return VIEW_FMT_UNKNOWN;
    if (strcmp(s, "sbs") == 0)              return VIEW_FMT_SBS;
    if (strcmp(s, "topbottom") == 0 ||
        strcmp(s, "top-bottom") == 0 ||
        strcmp(s, "tb") == 0)               return VIEW_FMT_TOP_BOTTOM;
    if (strcmp(s, "mosaic") == 0)           return VIEW_FMT_MOSAIC;
    if (strcmp(s, "tri5") == 0)             return VIEW_FMT_TRI5;
    if (strcmp(s, "tri8") == 0)             return VIEW_FMT_TRI8;

    return VIEW_FMT_UNKNOWN;
}

// ---------------------------------------------------------------------------
const char *format_split_shader(ViewFormat fmt)
{
    switch (fmt) {
    case VIEW_FMT_SBS:          return "shaders/sbs_split.frag";
    case VIEW_FMT_TOP_BOTTOM:   return "shaders/topbottom_split.frag";
    case VIEW_FMT_MOSAIC:
    case VIEW_FMT_TRI5:
    case VIEW_FMT_TRI8:         return "shaders/mosaic_split.frag";
    default:                    return NULL;
    }
}

bool format_uses_view_split(ViewFormat fmt)
{
    return format_split_shader(fmt) != NULL;
}

// ---------------------------------------------------------------------------
const char *format_name(ViewFormat fmt)
{
    switch (fmt) {
    case VIEW_FMT_SBS:          return "SBS";
    case VIEW_FMT_TOP_BOTTOM:   return "Top-Bottom";
    case VIEW_FMT_MOSAIC:       return "Mosaic";
    case VIEW_FMT_TRI5:         return "Tri5";
    case VIEW_FMT_TRI8:         return "Tri8";
    default:                    return "Passthrough";
    }
}
