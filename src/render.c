// ---------------------------------------------------------------------------
// render.c – OpenGL FBO-Pipeline und Shader-Rendering
// ---------------------------------------------------------------------------
#include "render.h"
#include "shader_loader.h"
#include "screen_map.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdbool.h>

// ---------------------------------------------------------------------------
// Fullscreen-Quad (Triangle Strip, NDC [-1,1])
// Layout: position(vec2) + texcoord(vec2)
// ---------------------------------------------------------------------------
static const float QUAD_VERTICES[] = {
    // position      texcoord
    -1.0f,  1.0f,   0.0f, 1.0f,   // oben-links
    -1.0f, -1.0f,   0.0f, 0.0f,   // unten-links
     1.0f,  1.0f,   1.0f, 1.0f,   // oben-rechts
     1.0f, -1.0f,   1.0f, 0.0f,   // unten-rechts
};

static void check_gl_error(const char *label)
{
    GLenum err;
    while ((err = glGetError()) != GL_NO_ERROR)
        fprintf(stderr, "[render] GL-Fehler nach '%s': 0x%x\n", label, err);
}

// ---------------------------------------------------------------------------
// FBO erstellen / neu erstellen
// ---------------------------------------------------------------------------
static bool fbo_create(Renderer *r, int width, int height)
{
    if (r->fbo_texture) { glDeleteTextures(1, &r->fbo_texture);   r->fbo_texture = 0; }
    if (r->fbo)         { glDeleteFramebuffers(1, &r->fbo);       r->fbo = 0;         }

    glGenTextures(1, &r->fbo_texture);
    glBindTexture(GL_TEXTURE_2D, r->fbo_texture);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, width, height, 0,
                 GL_RGBA, GL_UNSIGNED_BYTE, NULL);

    /* Schwarzer Startinhalt – mpv überschreibt beim ersten Frame. */
    {
        size_t pixels = (size_t)width * (size_t)height;
        unsigned char *black = calloc(pixels * 4, 1);
        if (black) {
            glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, width, height,
                            GL_RGBA, GL_UNSIGNED_BYTE, black);
            free(black);
        }
    }

    // Im Lentikular-/Mosaik-Modus: GL_NEAREST – kein bilineares Blending zwischen
    // Mosaic-Feldern erlaubt (jeder Pixel muss exakt einem View zugeordnet sein).
    // Im Passthrough-Modus: GL_LINEAR für weichere Darstellung.
    GLint filter = r->nearest_sampling ? GL_NEAREST : GL_LINEAR;
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, filter);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, filter);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    glBindTexture(GL_TEXTURE_2D, 0);

    glGenFramebuffers(1, &r->fbo);
    glBindFramebuffer(GL_FRAMEBUFFER, r->fbo);
    glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0,
                           GL_TEXTURE_2D, r->fbo_texture, 0);

    GLenum status = glCheckFramebufferStatus(GL_FRAMEBUFFER);
    glBindFramebuffer(GL_FRAMEBUFFER, 0);

    if (status != GL_FRAMEBUFFER_COMPLETE) {
        fprintf(stderr, "[render] FBO nicht vollständig: 0x%x\n", status);
        return false;
    }
    r->fbo_width  = width;
    r->fbo_height = height;
    check_gl_error("fbo_create");
    fprintf(stderr, "[render] FBO: %dx%d (tex=%u fbo=%u)\n",
            width, height, r->fbo_texture, r->fbo);
    return true;
}

// ---------------------------------------------------------------------------
// Quad VAO/VBO
// ---------------------------------------------------------------------------
static bool quad_create(Renderer *r)
{
    glGenVertexArrays(1, &r->quad_vao);
    glGenBuffers(1, &r->quad_vbo);
    glBindVertexArray(r->quad_vao);
    glBindBuffer(GL_ARRAY_BUFFER, r->quad_vbo);
    glBufferData(GL_ARRAY_BUFFER, sizeof(QUAD_VERTICES), QUAD_VERTICES, GL_STATIC_DRAW);
    glVertexAttribPointer(0, 2, GL_FLOAT, GL_FALSE, 4*sizeof(float), (void*)0);
    glEnableVertexAttribArray(0);
    glVertexAttribPointer(1, 2, GL_FLOAT, GL_FALSE, 4*sizeof(float),
                          (void*)(2*sizeof(float)));
    glEnableVertexAttribArray(1);
    glBindVertexArray(0);
    glBindBuffer(GL_ARRAY_BUFFER, 0);
    check_gl_error("quad_create");
    return true;
}

// ---------------------------------------------------------------------------
static int lenticular_height_adjust(const Renderer *r, int current_height)
{
    if (!r || r->phase_ref_height <= 0) return 0;
    return r->phase_ref_height - current_height;
}

static void sync_phase_ref_size(Renderer *r, int width, int height)
{
    if (!r || width <= 0 || height <= 0) return;
    if (r->phase_ref_height <= 0) {
        r->phase_ref_width  = width;
        r->phase_ref_height = height;
        fprintf(stderr, "[render] Lentikular Referenzgröße: %dx%d px\n", width, height);
    }
}

static void apply_height_adjust_uniform(Renderer *r, int current_height)
{
    if (!r || !r->shader_program || r->u_heightAdjust < 0) return;
    glUseProgram(r->shader_program);
    glUniform1i(r->u_heightAdjust, lenticular_height_adjust(r, current_height));
}

static void apply_calib_size_uniform(Renderer *r)
{
    if (!r || !r->shader_program || r->u_calibSize < 0) return;
    glUseProgram(r->shader_program);
    float w = (float)(r->phase_ref_width  > 0 ? r->phase_ref_width  : r->win_width);
    float h = (float)(r->phase_ref_height > 0 ? r->phase_ref_height : r->win_height);
    glUniform2f(r->u_calibSize, w, h);
}

// ---------------------------------------------------------------------------
static void apply_lenticular_uniforms(Renderer *r, const LenticularConfig *cfg);
void renderer_mark_dirty(Renderer *r);

#define FRAG_CACHE_MAX 8
typedef struct FragCacheEntry {
    char   path[512];
    GLuint program;
} FragCacheEntry;
static FragCacheEntry g_frag_cache[FRAG_CACHE_MAX];
static int g_frag_cache_n;

static GLuint frag_cache_find(const char *frag_path)
{
    if (!frag_path) return 0;
    for (int i = 0; i < g_frag_cache_n; i++) {
        if (strcmp(g_frag_cache[i].path, frag_path) == 0)
            return g_frag_cache[i].program;
    }
    return 0;
}

static void frag_cache_store(const char *frag_path, GLuint prog)
{
    if (!frag_path || !prog) return;
    if (frag_cache_find(frag_path)) return;
    if (g_frag_cache_n >= FRAG_CACHE_MAX) return;
    FragCacheEntry *e = &g_frag_cache[g_frag_cache_n++];
    strncpy(e->path, frag_path, sizeof(e->path) - 1);
    e->path[sizeof(e->path) - 1] = '\0';
    e->program = prog;
}

static void frag_cache_clear(void)
{
    for (int i = 0; i < g_frag_cache_n; i++) {
        if (g_frag_cache[i].program)
            glDeleteProgram(g_frag_cache[i].program);
        g_frag_cache[i].program = 0;
        g_frag_cache[i].path[0] = '\0';
    }
    g_frag_cache_n = 0;
}

static GLuint get_or_compile_program(Renderer *r, const char *frag_path)
{
    GLuint cached = frag_cache_find(frag_path);
    if (cached) return cached;

    GLuint prog = shader_load_program(r->vert_path, frag_path);
    if (!prog) return 0;
    frag_cache_store(frag_path, prog);
    return prog;
}

// ---------------------------------------------------------------------------
// Shader laden, Uniform-Locations cachen (Standard + Lentikular)
// ---------------------------------------------------------------------------
static bool shader_load_and_cache(Renderer *r)
{
    while (glGetError() != GL_NO_ERROR) {}

    GLuint prog = get_or_compile_program(r, r->frag_path);
    if (!prog) return false;

    r->shader_program = prog;

    glUseProgram(prog);

    // --- Standard-Uniforms ---
    r->u_videoTex = glGetUniformLocation(prog, "videoTex");
    if (r->u_videoTex >= 0) glUniform1i(r->u_videoTex, 0);  // Textur-Unit 0

    // --- View-Split / Lentikular-Uniforms (Locations cachen) ---
    r->u_viewIndex     = glGetUniformLocation(prog, "u_viewIndex");
    r->u_mosaicCols    = glGetUniformLocation(prog, "u_mosaicCols");
    r->u_mosaicRows    = glGetUniformLocation(prog, "u_mosaicRows");
    r->u_numViews      = glGetUniformLocation(prog, "u_numViews");
    r->u_mosaicReverse = glGetUniformLocation(prog, "u_mosaicReverse");
    r->u_wn            = glGetUniformLocation(prog, "u_wn");
    r->u_wz            = glGetUniformLocation(prog, "u_wz");
    r->u_flipAngle     = glGetUniformLocation(prog, "u_flipAngle");
    r->u_mstart        = glGetUniformLocation(prog, "u_mstart");
    r->u_displaySize   = glGetUniformLocation(prog, "u_displaySize");
    r->u_lenticularMap = glGetUniformLocation(prog, "lenticularMap");
    r->u_trackOffset   = glGetUniformLocation(prog, "u_trackOffset");
    r->u_hq            = glGetUniformLocation(prog, "u_hq");
    r->u_viewstart     = glGetUniformLocation(prog, "u_viewstart");
    r->u_screenOffsetX = glGetUniformLocation(prog, "u_screenOffsetX");
    r->u_screenOffsetY = glGetUniformLocation(prog, "u_screenOffsetY");
    r->u_screenFineX   = glGetUniformLocation(prog, "u_screenFineX");
    r->u_screenFineY   = glGetUniformLocation(prog, "u_screenFineY");
    r->u_heightAdjust  = glGetUniformLocation(prog, "u_heightAdjust");
    r->u_calibSize     = glGetUniformLocation(prog, "u_calibSize");
    r->u_mapSize       = glGetUniformLocation(prog, "u_mapSize");
    r->u_debugViews    = glGetUniformLocation(prog, "u_debugViews");

    if (r->lenticular_map_loaded && r->u_lenticularMap >= 0)
        glUniform1i(r->u_lenticularMap, 1);

    if (r->view_split_active) {
        if (r->u_viewIndex     >= 0) glUniform1i(r->u_viewIndex,     r->view_index);
        if (r->u_mosaicCols    >= 0) glUniform1i(r->u_mosaicCols,    r->lenticular.mosaicCols);
        if (r->u_mosaicRows    >= 0) glUniform1i(r->u_mosaicRows,    r->lenticular.mosaicRows);
        if (r->u_mosaicReverse >= 0) glUniform1i(r->u_mosaicReverse, r->lenticular.mosaicReverse);
        fprintf(stderr,
            "[render] View-Split-Uniforms: view=%d mosaic=%dx%d reverse=%d\n",
            r->view_index, r->lenticular.mosaicCols, r->lenticular.mosaicRows,
            r->lenticular.mosaicReverse);
    }

    /* Lentikular-Werte erst in renderer_apply_output_mode / draw setzen. */
    glUseProgram(0);
    check_gl_error("shader_load_and_cache");
    return true;
}

// ---------------------------------------------------------------------------
// renderer_create
// ---------------------------------------------------------------------------
Renderer *renderer_create(int width, int height,
                           const char *vert_path, const char *frag_path)
{
    Renderer *r = (Renderer *)calloc(1, sizeof(Renderer));
    if (!r) return NULL;

    r->win_width  = width;
    r->win_height = height;
    r->fbo_check_frames = 3;
    r->lenticular = lenticular_config_default();
    strncpy(r->vert_path, vert_path, sizeof(r->vert_path)-1);
    strncpy(r->frag_path, frag_path, sizeof(r->frag_path)-1);

    if (!fbo_create(r, width, height))  goto fail;
    if (!quad_create(r))                goto fail;
    if (!shader_load_and_cache(r))      goto fail;
    return r;

fail:
    renderer_destroy(r);
    return NULL;
}

// ---------------------------------------------------------------------------
// renderer_destroy
// ---------------------------------------------------------------------------
void renderer_destroy(Renderer *r)
{
    if (!r) return;
    lenticular_map_destroy(&r->lenticular_map);
    r->shader_program = 0;
    frag_cache_clear();
    if (r->quad_vbo)       glDeleteBuffers(1, &r->quad_vbo);
    if (r->quad_vao)       glDeleteVertexArrays(1, &r->quad_vao);
    if (r->fbo_texture)    glDeleteTextures(1, &r->fbo_texture);
    if (r->fbo)            glDeleteFramebuffers(1, &r->fbo);
    free(r);
}

// ---------------------------------------------------------------------------
// renderer_resize
// ---------------------------------------------------------------------------
void renderer_resize(Renderer *r, int width, int height)
{
    if (width == r->fbo_width && height == r->fbo_height &&
        width == r->win_width && height == r->win_height)
        return;
    r->win_width  = width;
    r->win_height = height;
    fbo_create(r, width, height);

    if (r->shader_program && r->u_displaySize >= 0) {
        glUseProgram(r->shader_program);
        glUniform2f(r->u_displaySize, (float)width, (float)height);
        glUseProgram(0);
    }

    if (r->lenticular_active)
        apply_lenticular_uniforms(r, &r->lenticular);

    fprintf(stderr, "[render] Resize: %dx%d\n", width, height);
}

// ---------------------------------------------------------------------------
// renderer_set_lenticular
// ---------------------------------------------------------------------------
void renderer_set_lenticular(Renderer *r, const LenticularConfig *cfg)
{
    r->lenticular        = *cfg;
    r->lenticular_active = true;
    r->nearest_sampling  = true;

    if (r->fbo_texture) {
        glBindTexture(GL_TEXTURE_2D, r->fbo_texture);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
        glBindTexture(GL_TEXTURE_2D, 0);
        fprintf(stderr, "[render] FBO-Textur auf GL_NEAREST umgeschaltet\n");
    }

    if (r->shader_program)
        apply_lenticular_uniforms(r, cfg);

    fprintf(stderr,
        "[render] Lentikular aktiviert: views=%d wn=%d wz=%d flip=%d "
        "mstart=%d mosaic=%dx%d reverse=%d mode=%s\n",
        cfg->numViews, cfg->wn, cfg->wz, cfg->flipAngle,
        cfg->mstart, cfg->mosaicCols, cfg->mosaicRows, cfg->mosaicReverse,
        cfg->use_map ? "map" : "calc");
}

// ---------------------------------------------------------------------------
// renderer_load_lenticular_map
// ---------------------------------------------------------------------------
bool renderer_load_lenticular_map(Renderer *r, const char *path)
{
    lenticular_map_destroy(&r->lenticular_map);
    r->lenticular_map_loaded = false;

    if (!lenticular_map_load(&r->lenticular_map, path))
        return false;

    r->lenticular_map_loaded = true;

    if (r->lenticular_map.width != r->win_width ||
        r->lenticular_map.height != r->win_height) {
        fprintf(stderr,
            "[render] WARNUNG: Map-Größe %dx%d != Display %dx%d "
            "(1:1 Subpixel-Kalibrierung empfohlen)\n",
            r->lenticular_map.width, r->lenticular_map.height,
            r->win_width, r->win_height);
    }

    if (r->shader_program && r->u_lenticularMap >= 0) {
        glUseProgram(r->shader_program);
        glUniform1i(r->u_lenticularMap, 1);
        glUseProgram(0);
    }
    return true;
}

// ---------------------------------------------------------------------------
// renderer_generate_lenticular_map
// ---------------------------------------------------------------------------
bool renderer_generate_lenticular_map(Renderer *r)
{
    const LenticularConfig *c = &r->lenticular;
    lenticular_map_destroy(&r->lenticular_map);
    r->lenticular_map_loaded = false;

    if (!lenticular_map_generate(&r->lenticular_map,
                                  r->win_width, r->win_height,
                                  c->numViews, c->wn, c->wz, c->flipAngle))
        return false;

    r->lenticular_map_loaded = true;

    if (r->shader_program && r->u_lenticularMap >= 0) {
        glUseProgram(r->shader_program);
        glUniform1i(r->u_lenticularMap, 1);
        glUseProgram(0);
    }
    return true;
}

// ---------------------------------------------------------------------------
// renderer_set_track_offset
// ---------------------------------------------------------------------------
void renderer_set_track_offset(Renderer *r, float offset)
{
    if (!r) return;
    r->lenticular.trackOffset = offset;
    if (r->shader_program && r->u_trackOffset >= 0) {
        glUseProgram(r->shader_program);
        glUniform1f(r->u_trackOffset, offset);
        glUseProgram(0);
    }
    renderer_mark_dirty(r);
}

// ---------------------------------------------------------------------------
// renderer_set_view_split
// ---------------------------------------------------------------------------
void renderer_set_view_split(Renderer *r, int view_index,
                              int mosaic_cols, int mosaic_rows,
                              int mosaic_reverse, bool nearest)
{
    r->view_index        = view_index;
    r->view_split_active = true;
    r->nearest_sampling  = nearest;
    r->lenticular.mosaicCols    = mosaic_cols;
    r->lenticular.mosaicRows    = mosaic_rows;
    r->lenticular.mosaicReverse = mosaic_reverse;

    if (nearest && r->fbo_texture) {
        glBindTexture(GL_TEXTURE_2D, r->fbo_texture);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
        glBindTexture(GL_TEXTURE_2D, 0);
    }

    if (r->shader_program) {
        glUseProgram(r->shader_program);
        if (r->u_viewIndex     >= 0) glUniform1i(r->u_viewIndex,     view_index);
        if (r->u_mosaicCols    >= 0) glUniform1i(r->u_mosaicCols,    mosaic_cols);
        if (r->u_mosaicRows    >= 0) glUniform1i(r->u_mosaicRows,    mosaic_rows);
        if (r->u_mosaicReverse >= 0) glUniform1i(r->u_mosaicReverse, mosaic_reverse);
        glUseProgram(0);
    }
    fprintf(stderr,
        "[render] View-Split: view=%d mosaic=%dx%d reverse=%d nearest=%d\n",
        view_index, mosaic_cols, mosaic_rows, mosaic_reverse, nearest ? 1 : 0);
}

// ---------------------------------------------------------------------------
// renderer_set_view_index
// ---------------------------------------------------------------------------
void renderer_set_view_index(Renderer *r, int view_index)
{
    r->view_index = view_index;
    if (r->shader_program && r->u_viewIndex >= 0) {
        glUseProgram(r->shader_program);
        glUniform1i(r->u_viewIndex, view_index);
        glUseProgram(0);
    }
}

// ---------------------------------------------------------------------------
static void fbo_update_filter(Renderer *r)
{
    if (!r->fbo_texture) return;
    GLint filter = r->nearest_sampling ? GL_NEAREST : GL_LINEAR;
    glBindTexture(GL_TEXTURE_2D, r->fbo_texture);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, filter);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, filter);
    glBindTexture(GL_TEXTURE_2D, 0);
}

// ---------------------------------------------------------------------------
static void apply_lenticular_uniforms(Renderer *r, const LenticularConfig *cfg)
{
    if (!r->shader_program || !cfg) return;
    glUseProgram(r->shader_program);
    if (r->u_mosaicCols    >= 0) glUniform1i(r->u_mosaicCols,    cfg->mosaicCols);
    if (r->u_mosaicRows    >= 0) glUniform1i(r->u_mosaicRows,    cfg->mosaicRows);
    if (r->u_numViews      >= 0) glUniform1i(r->u_numViews,      cfg->numViews);
    if (r->u_mosaicReverse >= 0) glUniform1i(r->u_mosaicReverse, cfg->mosaicReverse);
    if (r->u_flipAngle     >= 0) glUniform1i(r->u_flipAngle,     cfg->flipAngle);
    if (r->u_mstart        >= 0) glUniform1i(r->u_mstart,        cfg->mstart);
    if (r->u_displaySize   >= 0)
        glUniform2f(r->u_displaySize, (float)r->win_width, (float)r->win_height);
    if (r->u_trackOffset   >= 0)
        glUniform1f(r->u_trackOffset, cfg->trackOffset);
    if (r->lenticular_map_loaded && r->u_lenticularMap >= 0)
        glUniform1i(r->u_lenticularMap, 1);

    // Physische Monitor-Position (von renderer_update_screen_mapping)
    if (r->u_screenOffsetX >= 0)
        glUniform1i(r->u_screenOffsetX, r->lenticular.screenOffsetX);
    if (r->u_screenOffsetY >= 0)
        glUniform1i(r->u_screenOffsetY, r->lenticular.screenOffsetY);
    if (r->u_screenFineX   >= 0) glUniform1i(r->u_screenFineX,   cfg->screenFineX);
    if (r->u_screenFineY   >= 0) glUniform1i(r->u_screenFineY,   cfg->screenFineY);
    apply_height_adjust_uniform(r, r->win_height);
    apply_calib_size_uniform(r);
    if (r->u_mapSize >= 0 && r->lenticular_map_loaded)
        glUniform2f(r->u_mapSize,
                    (float)r->lenticular_map.width,
                    (float)r->lenticular_map.height);

    if (r->u_viewstart >= 0) glUniform1i(r->u_viewstart, cfg->viewstart);
    if (r->u_debugViews >= 0)
        glUniform1i(r->u_debugViews, getenv("SEC3D_DEBUG_VIEWS") ? 1 : 0);
    if (r->u_hq >= 0) {
        if (r->u_wn >= 0) glUniform1f(r->u_wn, (float)cfg->wn);
        if (r->u_wz >= 0) glUniform1f(r->u_wz, (float)cfg->wz);
        glUniform1i(r->u_hq, cfg->hq_mode ? 1 : 0);
        if (r->u_viewstart >= 0) glUniform1i(r->u_viewstart, cfg->viewstart);
    } else {
        if (r->u_wn >= 0) glUniform1f(r->u_wn, (float)cfg->wn);
        if (r->u_wz >= 0) glUniform1f(r->u_wz, (float)cfg->wz);
    }
    /* Programm gebunden lassen — Aufrufer setzen ggf. weitere Uniforms. */
}

// ---------------------------------------------------------------------------
void renderer_set_display_index(Renderer *r, int display_index)
{
    if (!r) return;
    r->display_index = display_index;
}

// ---------------------------------------------------------------------------
void renderer_update_screen_mapping_direct(Renderer *r, const PhysicalScreenMapping *map)
{
    if (!r || !map) return;
    r->lenticular.screenOffsetX = map->offset_x;
    r->lenticular.screenOffsetY = map->offset_y;
    if (!r->shader_program || r->u_screenOffsetX < 0) return;
    glUseProgram(r->shader_program);
    glUniform1i(r->u_screenOffsetX, map->offset_x);
    glUniform1i(r->u_screenOffsetY, map->offset_y);
}

void renderer_update_screen_mapping(Renderer *r, SDL_Window *window, int display_index)
{
    if (!r) return;

    PhysicalScreenMapping map;
    physical_screen_mapping(window, display_index, &map);
    renderer_update_screen_mapping_direct(r, &map);
}

// ---------------------------------------------------------------------------
void renderer_update_lenticular_params(Renderer *r, const LenticularConfig *cfg)
{
    if (!r || !cfg) return;
    int ox = r->lenticular.screenOffsetX;
    int oy = r->lenticular.screenOffsetY;
    r->lenticular = *cfg;
    r->lenticular.screenOffsetX = ox;
    r->lenticular.screenOffsetY = oy;
    apply_lenticular_uniforms(r, &r->lenticular);
    renderer_mark_dirty(r);
}

void renderer_mark_dirty(Renderer *r)
{
    if (r) r->composite_dirty = true;
}

bool renderer_is_dirty(const Renderer *r)
{
    return r && r->composite_dirty;
}

void renderer_clear_dirty(Renderer *r)
{
    if (r) r->composite_dirty = false;
}

// ---------------------------------------------------------------------------
bool renderer_switch_fragment(Renderer *r, const char *frag_path)
{
    if (!r || !frag_path) return false;
    strncpy(r->frag_path, frag_path, sizeof(r->frag_path) - 1);
    r->frag_path[sizeof(r->frag_path) - 1] = '\0';
    return shader_load_and_cache(r);
}

void renderer_preload_fragment(Renderer *r, const char *frag_path)
{
    if (!r || !frag_path || !frag_path[0]) return;
    if (frag_cache_find(frag_path)) return;
    fprintf(stderr, "[render] Preload-Shader: %s\n", frag_path);
    (void)get_or_compile_program(r, frag_path);
}

// ---------------------------------------------------------------------------
void renderer_apply_output_mode(Renderer *r, RenderOutputMode mode,
                                 const LenticularConfig *cfg)
{
    r->view_split_active = false;
    renderer_mark_dirty(r);

    switch (mode) {
    case RENDER_OUTPUT_SOURCE:
        r->lenticular_active = false;
        r->nearest_sampling  = false;
        fbo_update_filter(r);
        fprintf(stderr, "[render] Modus: F3 – 2D-Quelle (Passthrough)\n");
        break;

    case RENDER_OUTPUT_LENTICULAR:
        if (cfg) r->lenticular = *cfg;
        r->lenticular_active = true;
        r->nearest_sampling  = true;
        fbo_update_filter(r);
        apply_lenticular_uniforms(r, &r->lenticular);
        if (r->lenticular.use_map)
            fprintf(stderr, "[render] Modus: F4 – Lentikular-3D (map)\n");
        else {
            fprintf(stderr, "[render] Modus: F4 – Lentikular-3D (%s, %d virt. Views)\n",
                    r->lenticular.hq_mode ? "HQ" : "native",
                    r->lenticular.hq_mode
                        ? (r->lenticular.wn * r->lenticular.numViews)
                        : r->lenticular.numViews);
            const LenticularConfig *c = &r->lenticular;
            fprintf(stderr,
                "[render] Lentikular: views=%d wn=%d wz=%d flip=%d mstart=%d "
                "mosaic=%dx%d hq=%d viewstart=%d display=%dx%d\n",
                c->numViews, c->wn, c->wz, c->flipAngle, c->mstart,
                c->mosaicCols, c->mosaicRows, c->hq_mode ? 1 : 0, c->viewstart,
                r->win_width, r->win_height);
        }
        break;

    case RENDER_OUTPUT_TEST:
        if (cfg) r->lenticular = *cfg;
        r->lenticular_active = true;
        r->nearest_sampling  = false;
        fbo_update_filter(r);
        apply_lenticular_uniforms(r, &r->lenticular);
        fprintf(stderr, "[render] Modus: F5 – Testbild (%s, mstart 0..%d)\n",
                r->lenticular.hq_mode ? "HQ" : "native",
                r->lenticular.hq_mode
                    ? (r->lenticular.wn * r->lenticular.numViews - 1)
                    : (r->lenticular.numViews - 1));
        break;
    }
}

// ---------------------------------------------------------------------------
// renderer_reload_shader
// ---------------------------------------------------------------------------
bool renderer_reload_shader(Renderer *r)
{
    return shader_load_and_cache(r);
}

// ---------------------------------------------------------------------------
// GL-Zustand vor libmpv-Render zurücksetzen (OSD hinterlässt sonst Texturen/Blend)
// ---------------------------------------------------------------------------
static void gl_reset_before_mpv(void)
{
    glUseProgram(0);
    glBindVertexArray(0);
    glBindBuffer(GL_ARRAY_BUFFER, 0);
    glDisable(GL_BLEND);
    glDisable(GL_SCISSOR_TEST);
    glActiveTexture(GL_TEXTURE0);
    glBindTexture(GL_TEXTURE_2D, 0);
    glActiveTexture(GL_TEXTURE1);
    glBindTexture(GL_TEXTURE_2D, 0);
    glActiveTexture(GL_TEXTURE0);
}

static void verify_fbo_sample(Renderer *r, int remaining)
{
    if (remaining <= 0 || !r->fbo) return;
    unsigned char px[4] = { 0 };
    GLint prev_fb = 0;
    glGetIntegerv(GL_FRAMEBUFFER_BINDING, &prev_fb);
    glBindFramebuffer(GL_FRAMEBUFFER, r->fbo);
    glReadPixels(r->fbo_width / 2, r->fbo_height / 2, 1, 1,
                 GL_RGBA, GL_UNSIGNED_BYTE, px);
    glBindFramebuffer(GL_FRAMEBUFFER, (GLuint)prev_fb);
    fprintf(stderr,
        "[render] FBO-Mittelpixel nach mpv: R=%u G=%u B=%u A=%u%s\n",
        px[0], px[1], px[2], px[3],
        (px[0] + px[1] + px[2] < 8) ? " (fast schwarz!)" : "");
}

// ---------------------------------------------------------------------------
void renderer_draw_size(Renderer *r, Player *p, bool skip_mpv, int width, int height)
{
    if (width < 1) width = 1;
    if (height < 1) height = 1;

    if (width != r->win_width || height != r->win_height ||
        width != r->fbo_width || height != r->fbo_height)
        renderer_resize(r, width, height);

    sync_phase_ref_size(r, width, height);

    gl_reset_before_mpv();

    /* F3/2D: mpv direkt auf KMS — ein Pass, flip_y=1 wie FBO-Pfad */
    if (!r->lenticular_active && !skip_mpv && !getenv("SEC3D_DRM_RED")) {
        glBindFramebuffer(GL_FRAMEBUFFER, 0);
        glViewport(0, 0, width, height);
        glDisable(GL_SCISSOR_TEST);
        player_render_to_fbo(p, 0, width, height, 1);
        glFlush();
        return;
    }

    if (!skip_mpv) {
        glBindFramebuffer(GL_FRAMEBUFFER, r->fbo);
        glViewport(0, 0, r->fbo_width, r->fbo_height);
        glDisable(GL_SCISSOR_TEST);
        /* Kein glClear – sonst schwarzes Bild wenn mpv in diesem Frame nicht zeichnet. */
        player_render_to_fbo(p, (int)r->fbo, r->fbo_width, r->fbo_height, 1);
        if (r->fbo_check_frames > 0) {
            verify_fbo_sample(r, r->fbo_check_frames);
            r->fbo_check_frames--;
        }
    }

    glBindFramebuffer(GL_FRAMEBUFFER, 0);
    glViewport(0, 0, width, height);
    glDisable(GL_SCISSOR_TEST);

    if (getenv("SEC3D_DRM_RED")) {
        glClearColor(1.f, 0.f, 0.f, 1.f);
        glClear(GL_COLOR_BUFFER_BIT);
        return;
    }

    glClearColor(0.0f, 0.0f, 0.0f, 1.0f);
    glClear(GL_COLOR_BUFFER_BIT);

    glUseProgram(r->shader_program);

    if (r->lenticular_active)
        apply_lenticular_uniforms(r, &r->lenticular);

    glUseProgram(r->shader_program);

    if (r->u_displaySize >= 0) {
        /* Physische Ausgabe-Pixel (Monitor), nie Viewport/FBO-Größe. */
        glUniform2f(r->u_displaySize, (float)width, (float)height);
    }

    if (r->lenticular_active && r->u_calibSize >= 0) {
        float cw = (float)(r->phase_ref_width  > 0 ? r->phase_ref_width  : width);
        float ch = (float)(r->phase_ref_height > 0 ? r->phase_ref_height : height);
        glUniform2f(r->u_calibSize, cw, ch);
    }

    glActiveTexture(GL_TEXTURE0);
    glBindTexture(GL_TEXTURE_2D, r->fbo_texture);

    if (r->lenticular_map_loaded && r->lenticular_map.texture) {
        glActiveTexture(GL_TEXTURE1);
        glBindTexture(GL_TEXTURE_2D, r->lenticular_map.texture);
        glActiveTexture(GL_TEXTURE0);
    }

    if (r->lenticular_active && r->u_trackOffset >= 0)
        glUniform1f(r->u_trackOffset, r->lenticular.trackOffset);

    apply_height_adjust_uniform(r, height);
    apply_calib_size_uniform(r);

    glBindVertexArray(r->quad_vao);
    glDrawArrays(GL_TRIANGLE_STRIP, 0, 4);
    glBindVertexArray(0);

    glFlush();

    glUseProgram(0);
    glBindTexture(GL_TEXTURE_2D, 0);
}

void renderer_draw(Renderer *r, Player *p, bool skip_mpv, SDL_Window *window)
{
    int width = 1, height = 1;
    if (window)
        display_drawable_size(window, &width, &height);

    if (r->lenticular_active && window && r->display_index >= 0)
        renderer_update_screen_mapping(r, window, r->display_index);

    renderer_draw_size(r, p, skip_mpv, width, height);
}
