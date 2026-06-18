// ---------------------------------------------------------------------------
// osd.c – Eigene OSD (Fortschrittsbalken, Steuerung, Dateiname)
// ---------------------------------------------------------------------------
#include "osd.h"

#include "gl_compat.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <math.h>
#include <stddef.h>

#define STB_TRUETYPE_IMPLEMENTATION
#include "stb_truetype.h"

// ---------------------------------------------------------------------------
#define OSD_VERT_SRC \
    "#version 330 core\n" \
    "layout(location=0) in vec2 aPos;\n" \
    "layout(location=1) in vec2 aUV;\n" \
    "layout(location=2) in vec4 aColor;\n" \
    "uniform vec2 uScreen;\n" \
    "out vec2 vUV;\n" \
    "out vec4 vColor;\n" \
    "void main() {\n" \
    "    vec2 p = aPos / uScreen * 2.0 - 1.0;\n" \
    "    p.y = -p.y;\n" \
    "    gl_Position = vec4(p, 0.0, 1.0);\n" \
    "    vUV = aUV;\n" \
    "    vColor = aColor;\n" \
    "}\n"

#define OSD_FRAG_SRC \
    "#version 330 core\n" \
    "in vec2 vUV;\n" \
    "in vec4 vColor;\n" \
    "uniform sampler2D uFont;\n" \
    "uniform int uUseFont;\n" \
    "out vec4 FragColor;\n" \
    "void main() {\n" \
    "    if (uUseFont != 0) {\n" \
    "        float a = texture(uFont, vUV).r;\n" \
    "        FragColor = vec4(vColor.rgb, vColor.a * a);\n" \
    "    } else {\n" \
    "        FragColor = vColor;\n" \
    "    }\n" \
    "}\n"

#define MAX_OSD_VERTS 8192
#define FONT_ATLAS_W  512
#define FONT_ATLAS_H  512
#define FONT_SIZE_PX  16.0f
#define OSD_HIDE_SEC  4.0f

typedef struct {
    float x, y, u, v;
    float r, g, b, a;
} OsdVertex;

typedef struct {
    float x, y, w, h;
} OsdRect;

typedef enum {
    OSD_HIT_NONE = 0,
    OSD_HIT_PAUSE,
    OSD_HIT_BACK,
    OSD_HIT_FORWARD,
    OSD_HIT_PROGRESS,
    OSD_HIT_FULLSCREEN,
} OsdHit;

struct Osd {
    GLuint prog, vao, vbo;
    GLuint font_tex;
    stbtt_packedchar glyphs[96];
    unsigned char *font_data;
    long font_data_size;

    char media_title[512];
    bool visible;
    float hide_timer;
    bool mouse_over;
    bool dragging_progress;

    OsdRect top_bar;
    OsdRect bottom_bar;
    OsdRect btn_pause;
    OsdRect btn_back;
    OsdRect btn_forward;
    OsdRect progress;
    OsdRect btn_fullscreen;

    OsdFullscreenFn fs_cb;
    void *fs_ud;
    bool is_fullscreen;
    bool can_fullscreen;

    int win_w, win_h;
    OsdVertex verts[MAX_OSD_VERTS];
    int vert_count;
};

// ---------------------------------------------------------------------------
static GLuint compile_shader(GLenum type, const char *src)
{
    GLuint s = glCreateShader(type);
    glShaderSource(s, 1, &src, NULL);
    glCompileShader(s);
    GLint ok = 0;
    glGetShaderiv(s, GL_COMPILE_STATUS, &ok);
    if (!ok) {
        char log[512];
        glGetShaderInfoLog(s, sizeof(log), NULL, log);
        fprintf(stderr, "[osd] Shader-Fehler: %s\n", log);
        glDeleteShader(s);
        return 0;
    }
    return s;
}

static GLuint link_program(const char *vs, const char *fs)
{
    GLuint v = compile_shader(GL_VERTEX_SHADER, vs);
    GLuint f = compile_shader(GL_FRAGMENT_SHADER, fs);
    if (!v || !f) return 0;
    GLuint p = glCreateProgram();
    glAttachShader(p, v);
    glAttachShader(p, f);
    glLinkProgram(p);
    glDeleteShader(v);
    glDeleteShader(f);
    GLint ok = 0;
    glGetProgramiv(p, GL_LINK_STATUS, &ok);
    if (!ok) {
        char log[512];
        glGetProgramInfoLog(p, sizeof(log), NULL, log);
        fprintf(stderr, "[osd] Link-Fehler: %s\n", log);
        glDeleteProgram(p);
        return 0;
    }
    return p;
}

static bool load_font_file(const char **paths, int npaths,
                            unsigned char **out, long *out_size)
{
    for (int i = 0; i < npaths; i++) {
        FILE *f = fopen(paths[i], "rb");
        if (!f) continue;
        fseek(f, 0, SEEK_END);
        long sz = ftell(f);
        fseek(f, 0, SEEK_SET);
        if (sz <= 0) { fclose(f); continue; }
        unsigned char *buf = (unsigned char *)malloc((size_t)sz);
        if (!buf) { fclose(f); continue; }
        if ((long)fread(buf, 1, (size_t)sz, f) != sz) {
            free(buf);
            fclose(f);
            continue;
        }
        fclose(f);
        *out = buf;
        *out_size = sz;
        fprintf(stderr, "[osd] Schrift: %s\n", paths[i]);
        return true;
    }
    return false;
}

static bool osd_init_font(Osd *o)
{
#if defined(__APPLE__)
    const char *paths[] = {
        "/System/Library/Fonts/Supplemental/Arial.ttf",
        "/Library/Fonts/Arial.ttf",
        "/System/Library/Fonts/Helvetica.ttc",
    };
#elif defined(_WIN32)
    const char *paths[] = { "C:\\Windows\\Fonts\\arial.ttf" };
#else
    const char *paths[] = {
        "/usr/share/fonts/truetype/dejavu/DejaVuSans.ttf",
        "/usr/share/fonts/TTF/DejaVuSans.ttf",
        "/usr/share/fonts/truetype/liberation/LiberationSans-Regular.ttf",
    };
#endif

    if (!load_font_file(paths, (int)(sizeof(paths)/sizeof(paths[0])),
                        &o->font_data, &o->font_data_size))
        return false;

    unsigned char *bitmap = (unsigned char *)calloc(
        (size_t)FONT_ATLAS_W * (size_t)FONT_ATLAS_H, 1);
    if (!bitmap) return false;

    stbtt_pack_context pc;
    if (!stbtt_PackBegin(&pc, bitmap, FONT_ATLAS_W, FONT_ATLAS_H, 0, 1, NULL)) {
        free(bitmap);
        return false;
    }
    stbtt_PackFontRange(&pc, o->font_data, 0, FONT_SIZE_PX, 32, 96, o->glyphs);
    stbtt_PackEnd(&pc);

    glGenTextures(1, &o->font_tex);
    glBindTexture(GL_TEXTURE_2D, o->font_tex);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RED, FONT_ATLAS_W, FONT_ATLAS_H, 0,
                 GL_RED, GL_UNSIGNED_BYTE, bitmap);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    glBindTexture(GL_TEXTURE_2D, 0);
    free(bitmap);
    return true;
}

// ---------------------------------------------------------------------------
Osd *osd_create(void)
{
    Osd *o = (Osd *)calloc(1, sizeof(Osd));
    if (!o) return NULL;

    o->prog = link_program(OSD_VERT_SRC, OSD_FRAG_SRC);
    if (!o->prog) { free(o); return NULL; }

    glGenVertexArrays(1, &o->vao);
    glGenBuffers(1, &o->vbo);
    glBindVertexArray(o->vao);
    glBindBuffer(GL_ARRAY_BUFFER, o->vbo);
    glBufferData(GL_ARRAY_BUFFER, sizeof(OsdVertex) * MAX_OSD_VERTS, NULL,
                 GL_STREAM_DRAW);
    glEnableVertexAttribArray(0);
    glVertexAttribPointer(0, 2, GL_FLOAT, GL_FALSE, sizeof(OsdVertex),
                          (void *)offsetof(OsdVertex, x));
    glEnableVertexAttribArray(1);
    glVertexAttribPointer(1, 2, GL_FLOAT, GL_FALSE, sizeof(OsdVertex),
                          (void *)offsetof(OsdVertex, u));
    glEnableVertexAttribArray(2);
    glVertexAttribPointer(2, 4, GL_FLOAT, GL_FALSE, sizeof(OsdVertex),
                          (void *)offsetof(OsdVertex, r));
    glBindVertexArray(0);

    if (!osd_init_font(o))
        fprintf(stderr, "[osd] WARNUNG: Keine Schrift – OSD nur mit Symbolen\n");

    o->visible = true;
    o->hide_timer = OSD_HIDE_SEC;
    o->can_fullscreen = true;
    fprintf(stderr, "[osd] Initialisiert\n");
    return o;
}

void osd_destroy(Osd *o)
{
    if (!o) return;
    if (o->font_tex) glDeleteTextures(1, &o->font_tex);
    if (o->vbo) glDeleteBuffers(1, &o->vbo);
    if (o->vao) glDeleteVertexArrays(1, &o->vao);
    if (o->prog) glDeleteProgram(o->prog);
    free(o->font_data);
    free(o);
}

void osd_set_media_title(Osd *o, const char *path_or_title)
{
    if (!o || !path_or_title) return;
    const char *base = strrchr(path_or_title, '/');
    if (!base) base = strrchr(path_or_title, '\\');
    if (base) base++; else base = path_or_title;
    strncpy(o->media_title, base, sizeof(o->media_title) - 1);
}

void osd_set_fullscreen_cb(Osd *o, OsdFullscreenFn fn, void *userdata)
{
    if (!o) return;
    o->fs_cb = fn;
    o->fs_ud = userdata;
}

void osd_set_fullscreen_state(Osd *o, bool is_fullscreen)
{
    if (!o) return;
    o->is_fullscreen = is_fullscreen;
}

void osd_set_can_fullscreen(Osd *o, bool can_toggle)
{
    if (!o) return;
    o->can_fullscreen = can_toggle;
}

// ---------------------------------------------------------------------------
static void osd_show(Osd *o)
{
    o->visible = true;
    o->hide_timer = OSD_HIDE_SEC;
}

static void osd_begin(Osd *o)
{
    o->vert_count = 0;
}

static void osd_push(Osd *o, OsdVertex v)
{
    if (o->vert_count < MAX_OSD_VERTS)
        o->verts[o->vert_count++] = v;
}

static void osd_rect(Osd *o, float x, float y, float w, float h,
                      float r, float g, float b, float a)
{
    OsdVertex bl = { x,     y + h, 0, 1, r, g, b, a };
    OsdVertex br = { x + w, y + h, 1, 1, r, g, b, a };
    OsdVertex tr = { x + w, y,     1, 0, r, g, b, a };
    OsdVertex tl = { x,     y,     0, 0, r, g, b, a };
    osd_push(o, bl); osd_push(o, br); osd_push(o, tr);
    osd_push(o, bl); osd_push(o, tr); osd_push(o, tl);
}

static void osd_rect_uv(Osd *o, float x, float y, float w, float h,
                         float u0, float v0, float u1, float v1,
                         float r, float g, float b, float a)
{
    OsdVertex bl = { x,     y + h, u0, v1, r, g, b, a };
    OsdVertex br = { x + w, y + h, u1, v1, r, g, b, a };
    OsdVertex tr = { x + w, y,     u1, v0, r, g, b, a };
    OsdVertex tl = { x,     y,     u0, v0, r, g, b, a };
    osd_push(o, bl); osd_push(o, br); osd_push(o, tr);
    osd_push(o, bl); osd_push(o, tr); osd_push(o, tl);
}

static void osd_text(Osd *o, float x, float y, const char *text,
                      float r, float g, float b, float a)
{
    if (!o->font_tex || !text) return;
    float cx = x;
    for (const char *p = text; *p; p++) {
        unsigned char c = (unsigned char)*p;
        if (c < 32 || c >= 127) continue;
        stbtt_packedchar *ch = &o->glyphs[c - 32];
        float x0 = cx + ch->xoff;
        float y0 = y + ch->yoff;
        float x1 = x0 + ch->xoff2 - ch->xoff;
        float y1 = y0 + ch->yoff2 - ch->yoff;
        float u0 = ch->x0 / (float)FONT_ATLAS_W;
        float v0 = ch->y0 / (float)FONT_ATLAS_H;
        float u1 = ch->x1 / (float)FONT_ATLAS_W;
        float v1 = ch->y1 / (float)FONT_ATLAS_H;
        osd_rect_uv(o, x0, y0, x1 - x0, y1 - y0, u0, v0, u1, v1, r, g, b, a);
        cx += ch->xadvance;
    }
}

static void format_time(char *buf, size_t n, double sec, bool remaining)
{
    if (sec < 0.0 || !isfinite(sec)) sec = 0.0;
    int t = (int)(sec + 0.5);
    int h = t / 3600;
    int m = (t / 60) % 60;
    int s = t % 60;
    if (h > 0)
        snprintf(buf, n, remaining ? "-%d:%02d:%02d" : "%d:%02d:%02d", h, m, s);
    else
        snprintf(buf, n, remaining ? "-%02d:%02d" : "%02d:%02d", m, s);
}

static void osd_icon_pause(Osd *o, OsdRect rc, bool paused)
{
    float cx = rc.x + rc.w * 0.5f;
    float cy = rc.y + rc.h * 0.5f;
    float s = rc.h * 0.22f;
    if (paused) {
        OsdVertex v0 = { cx - s * 0.4f, cy - s, 0, 0, 1, 1, 1, 1 };
        OsdVertex v1 = { cx - s * 0.4f, cy + s, 0, 0, 1, 1, 1, 1 };
        OsdVertex v2 = { cx + s * 0.8f, cy,      0, 0, 1, 1, 1, 1 };
        osd_push(o, v0); osd_push(o, v1); osd_push(o, v2);
    } else {
        osd_rect(o, cx - s * 0.9f, cy - s, s * 0.55f, s * 2.f, 1, 1, 1, 1);
        osd_rect(o, cx + s * 0.35f, cy - s, s * 0.55f, s * 2.f, 1, 1, 1, 1);
    }
}

static void osd_icon_skip(Osd *o, OsdRect rc, bool forward)
{
    float cx = rc.x + rc.w * 0.5f;
    float cy = rc.y + rc.h * 0.5f;
    float s = rc.h * 0.18f;
    if (!forward)
        osd_rect(o, cx - s * 1.2f, cy - s, s * 0.35f, s * 2.f, 1, 1, 1, 1);
    else
        osd_rect(o, cx + s * 0.85f, cy - s, s * 0.35f, s * 2.f, 1, 1, 1, 1);

    float tx = forward ? cx - s * 0.2f : cx + s * 0.2f;
    float dir = forward ? 1.f : -1.f;
    OsdVertex v0 = { tx - dir * s, cy - s, 0, 0, 1, 1, 1, 1 };
    OsdVertex v1 = { tx - dir * s, cy + s, 0, 0, 1, 1, 1, 1 };
    OsdVertex v2 = { tx + dir * s * 0.9f, cy, 0, 0, 1, 1, 1, 1 };
    osd_push(o, v0); osd_push(o, v1); osd_push(o, v2);
}

static void osd_icon_fullscreen(Osd *o, OsdRect rc, bool fs)
{
    float m = rc.w * 0.22f;
    float t = 2.f;
    float x0 = rc.x + m, y0 = rc.y + m;
    float x1 = rc.x + rc.w - m, y1 = rc.y + rc.h - m;
    if (fs) {
        osd_rect(o, x0, y0, (x1-x0)*0.35f, t, 1,1,1,1);
        osd_rect(o, x0, y0, t, (y1-y0)*0.35f, 1,1,1,1);
        osd_rect(o, x1-(x1-x0)*0.35f, y1-t, (x1-x0)*0.35f, t, 1,1,1,1);
        osd_rect(o, x1-t, y1-(y1-y0)*0.35f, t, (y1-y0)*0.35f, 1,1,1,1);
    } else {
        osd_rect(o, x0, y0, (x1-x0)*0.5f, t, 1,1,1,1);
        osd_rect(o, x0, y0, t, (y1-y0)*0.5f, 1,1,1,1);
        osd_rect(o, x1-(x1-x0)*0.5f, y1-t, (x1-x0)*0.5f, t, 1,1,1,1);
        osd_rect(o, x1-t, y1-(y1-y0)*0.5f, t, (y1-y0)*0.5f, 1,1,1,1);
    }
}

static void osd_layout(Osd *o, int w, int h)
{
    o->win_w = w;
    o->win_h = h;

    float top_h = 36.f;
    float bot_h = 52.f;
    float pad = 8.f;
    float btn = 36.f;

    o->top_bar    = (OsdRect){ 0, 0, (float)w, top_h };
    o->bottom_bar = (OsdRect){ 0, (float)h - bot_h, (float)w, bot_h };

    float cy = o->bottom_bar.y + (bot_h - btn) * 0.5f;
    o->btn_pause    = (OsdRect){ pad, cy, btn, btn };
    o->btn_back     = (OsdRect){ pad + btn + 4, cy, btn, btn };
    o->btn_forward  = (OsdRect){ pad + (btn + 4) * 2, cy, btn, btn };

    float time_w = 72.f;
    float right_w = 88.f;
    float prog_x = pad + (btn + 4) * 3 + time_w + 8;
    float prog_w = (float)w - prog_x - time_w - right_w - pad;
    if (prog_w < 80.f) prog_w = 80.f;

    o->progress = (OsdRect){ prog_x, cy + btn * 0.35f, prog_w, btn * 0.3f };
    o->btn_fullscreen = (OsdRect){ (float)w - pad - btn, cy, btn, btn };
}

static bool point_in(OsdRect r, int x, int y)
{
    return x >= r.x && x < r.x + r.w && y >= r.y && y < r.y + r.h;
}

static OsdHit osd_hit_test(Osd *o, int x, int y)
{
    if (point_in(o->btn_pause, x, y)) return OSD_HIT_PAUSE;
    if (point_in(o->btn_back, x, y)) return OSD_HIT_BACK;
    if (point_in(o->btn_forward, x, y)) return OSD_HIT_FORWARD;
    if (point_in(o->progress, x, y)) return OSD_HIT_PROGRESS;
    if (o->can_fullscreen && point_in(o->btn_fullscreen, x, y))
        return OSD_HIT_FULLSCREEN;
    return OSD_HIT_NONE;
}

// ---------------------------------------------------------------------------
void osd_on_mouse_move(Osd *o, Player *p, int x, int y, int width, int height)
{
    if (!o) return;
    osd_layout(o, width, height);
    osd_show(o);
    o->mouse_over = point_in(o->top_bar, x, y) ||
                    point_in(o->bottom_bar, x, y);

    if (o->dragging_progress && p && point_in(o->progress, x, y)) {
        float f = (float)(x - o->progress.x) / o->progress.w;
        if (f < 0.f) f = 0.f;
        if (f > 1.f) f = 1.f;
        player_seek_fraction(p, f);
    }
}

bool osd_on_mouse_down(Osd *o, Player *p, int x, int y, int width, int height,
                        bool left_button)
{
    if (!o || !p || !left_button) return false;
    osd_layout(o, width, height);
    osd_show(o);
    OsdHit hit = osd_hit_test(o, x, y);
    switch (hit) {
    case OSD_HIT_PAUSE:
        player_toggle_pause(p);
        return true;
    case OSD_HIT_BACK:
        player_seek(p, -5.0);
        return true;
    case OSD_HIT_FORWARD:
        player_seek(p, 5.0);
        return true;
    case OSD_HIT_PROGRESS: {
        o->dragging_progress = true;
        float f = (float)(x - o->progress.x) / o->progress.w;
        if (f < 0.f) f = 0.f;
        if (f > 1.f) f = 1.f;
        player_seek_fraction(p, f);
        return true;
    }
    case OSD_HIT_FULLSCREEN:
        if (o->fs_cb) {
            o->fs_cb(o->fs_ud, !o->is_fullscreen);
            return true;
        }
        return false;
    default:
        return false;
    }
}

void osd_on_mouse_up(Osd *o)
{
    if (!o) return;
    o->dragging_progress = false;
}

void osd_on_wheel(Osd *o, Player *p, int y_delta)
{
    if (!o || !p) return;
    osd_show(o);
    player_volume_delta(p, y_delta > 0 ? 5.0 : -5.0);
}

void osd_update(Osd *o, Player *p, float dt_seconds)
{
    if (!o) return;
    PlaybackInfo info;
    bool has = p && player_get_playback_info(p, &info);
    if (has && info.paused)
        osd_show(o);
    else if (o->visible && !o->mouse_over && !o->dragging_progress)
        o->hide_timer -= dt_seconds;
    if (o->hide_timer <= 0.f)
        o->visible = false;
}

void osd_draw(Osd *o, Player *p, int width, int height)
{
    if (!o || !o->visible) return;

    osd_layout(o, width, height);
    PlaybackInfo info;
    if (!p || !player_get_playback_info(p, &info)) {
        info.time_pos = 0;
        info.duration = 0;
        info.paused = false;
        info.volume = 100;
    }

    const char *title = info.title[0] ? info.title : o->media_title;
    char t_cur[32], t_rem[32], vol_buf[32];
    format_time(t_cur, sizeof(t_cur), info.time_pos, false);
    double rem = info.duration - info.time_pos;
    if (rem < 0) rem = 0;
    format_time(t_rem, sizeof(t_rem), rem, true);
    snprintf(vol_buf, sizeof(vol_buf), "%.0f%%", info.volume);

    float alpha = 0.82f;
    osd_begin(o);

    osd_rect(o, o->top_bar.x, o->top_bar.y, o->top_bar.w, o->top_bar.h,
             0.f, 0.f, 0.f, alpha * 0.85f);

    osd_rect(o, o->bottom_bar.x, o->bottom_bar.y,
             o->bottom_bar.w, o->bottom_bar.h,
             0.f, 0.f, 0.f, alpha);

    osd_icon_pause(o, o->btn_pause, info.paused);
    osd_icon_skip(o, o->btn_back, false);
    osd_icon_skip(o, o->btn_forward, true);

    float ty = o->bottom_bar.y + 18.f;

    osd_rect(o, o->progress.x, o->progress.y, o->progress.w, o->progress.h,
             0.35f, 0.35f, 0.35f, 0.95f);
    float frac = 0.f;
    if (info.duration > 0.01)
        frac = (float)(info.time_pos / info.duration);
    if (frac < 0.f) frac = 0.f;
    if (frac > 1.f) frac = 1.f;
    if (frac > 0.f)
        osd_rect(o, o->progress.x, o->progress.y,
                 o->progress.w * frac, o->progress.h,
                 1.f, 1.f, 1.f, 1.f);

    if (o->can_fullscreen)
        osd_icon_fullscreen(o, o->btn_fullscreen, o->is_fullscreen);

    int solid_count = o->vert_count;

    osd_text(o, 12.f, 10.f, title, 1.f, 1.f, 1.f, 0.95f);
    osd_text(o, o->btn_forward.x + o->btn_forward.w + 10.f, ty, t_cur,
             1.f, 1.f, 1.f, 0.95f);
    osd_text(o, o->progress.x + o->progress.w + 10.f, ty, t_rem,
             1.f, 1.f, 1.f, 0.85f);
    osd_text(o, o->btn_fullscreen.x - 56.f, ty, vol_buf, 1.f, 1.f, 1.f, 0.85f);

    if (o->vert_count <= 0) return;

    struct {
        GLboolean blend;
        GLint program, vao, array_buf, active_tex, tex0, tex1;
    } gls;

    gls.blend = glIsEnabled(GL_BLEND);
    glGetIntegerv(GL_CURRENT_PROGRAM, &gls.program);
    glGetIntegerv(GL_VERTEX_ARRAY_BINDING, &gls.vao);
    glGetIntegerv(GL_ARRAY_BUFFER_BINDING, &gls.array_buf);
    glGetIntegerv(GL_ACTIVE_TEXTURE, &gls.active_tex);
    glActiveTexture(GL_TEXTURE0);
    glGetIntegerv(GL_TEXTURE_BINDING_2D, &gls.tex0);
    glActiveTexture(GL_TEXTURE1);
    glGetIntegerv(GL_TEXTURE_BINDING_2D, &gls.tex1);

    glEnable(GL_BLEND);
    glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);

    glUseProgram(o->prog);
    glUniform2f(glGetUniformLocation(o->prog, "uScreen"),
                (float)width, (float)height);
    GLint loc_font = glGetUniformLocation(o->prog, "uFont");
    GLint loc_use  = glGetUniformLocation(o->prog, "uUseFont");

    glBindVertexArray(o->vao);
    glBindBuffer(GL_ARRAY_BUFFER, o->vbo);
    glBufferSubData(GL_ARRAY_BUFFER, 0,
                    (size_t)o->vert_count * sizeof(OsdVertex), o->verts);

    glUniform1i(loc_use, 0);
    if (solid_count > 0)
        glDrawArrays(GL_TRIANGLES, 0, solid_count);

    if (o->font_tex && o->vert_count > solid_count) {
        glUniform1i(loc_use, 1);
        glActiveTexture(GL_TEXTURE0);
        glBindTexture(GL_TEXTURE_2D, o->font_tex);
        glUniform1i(loc_font, 0);
        glDrawArrays(GL_TRIANGLES, solid_count, o->vert_count - solid_count);
    }

    // Nur Programm/Texturen/VAO wiederherstellen – Viewport/FBO bleiben für nächsten Frame
    glActiveTexture(GL_TEXTURE1);
    glBindTexture(GL_TEXTURE_2D, gls.tex1);
    glActiveTexture(GL_TEXTURE0);
    glBindTexture(GL_TEXTURE_2D, gls.tex0);
    glActiveTexture(gls.active_tex);
    glBindBuffer(GL_ARRAY_BUFFER, gls.array_buf);
    glBindVertexArray(gls.vao);
    glUseProgram(gls.program);
    if (gls.blend) glEnable(GL_BLEND); else glDisable(GL_BLEND);
}
