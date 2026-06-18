// ---------------------------------------------------------------------------
// shader_loader.c – Laden und Kompilieren externer GLSL-Dateien
// ---------------------------------------------------------------------------
#include "shader_loader.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

// ---------------------------------------------------------------------------
// Datei komplett in einen heap-allokierten String lesen.
// Aufrufer ist für free() verantwortlich.
// ---------------------------------------------------------------------------
static char *read_file(const char *filepath)
{
    FILE *f = fopen(filepath, "rb");
    if (!f) {
        fprintf(stderr, "[shader] Konnte Datei nicht öffnen: %s\n", filepath);
        return NULL;
    }

    fseek(f, 0, SEEK_END);
    long size = ftell(f);
    fseek(f, 0, SEEK_SET);

    char *buf = (char *)malloc((size_t)size + 1);
    if (!buf) {
        fclose(f);
        return NULL;
    }
    fread(buf, 1, (size_t)size, f);
    buf[size] = '\0';
    fclose(f);
    return buf;
}

// ---------------------------------------------------------------------------
GLuint shader_compile_file(const char *filepath, GLenum shader_type)
{
    char *src = read_file(filepath);
    if (!src) return 0;

    GLuint shader = glCreateShader(shader_type);
    const char *src_ptr = src;
    glShaderSource(shader, 1, &src_ptr, NULL);
    glCompileShader(shader);
    free(src);

    GLint ok = 0;
    glGetShaderiv(shader, GL_COMPILE_STATUS, &ok);
    if (!ok) {
        GLint log_len = 0;
        glGetShaderiv(shader, GL_INFO_LOG_LENGTH, &log_len);
        char *log = (char *)malloc((size_t)log_len + 1);
        glGetShaderInfoLog(shader, log_len, NULL, log);
        fprintf(stderr, "[shader] Kompilierungsfehler in %s:\n%s\n", filepath, log);
        free(log);
        glDeleteShader(shader);
        return 0;
    }

    fprintf(stderr, "[shader] OK kompiliert: %s\n", filepath);
    return shader;
}

// ---------------------------------------------------------------------------
GLuint shader_link_program(GLuint vert, GLuint frag)
{
    GLuint prog = glCreateProgram();
    glAttachShader(prog, vert);
    glAttachShader(prog, frag);
    glLinkProgram(prog);

    GLint ok = 0;
    glGetProgramiv(prog, GL_LINK_STATUS, &ok);
    if (!ok) {
        GLint log_len = 0;
        glGetProgramiv(prog, GL_INFO_LOG_LENGTH, &log_len);
        char *log = (char *)malloc((size_t)log_len + 1);
        glGetProgramInfoLog(prog, log_len, NULL, log);
        fprintf(stderr, "[shader] Link-Fehler:\n%s\n", log);
        free(log);
        glDeleteProgram(prog);
        return 0;
    }
    return prog;
}

// ---------------------------------------------------------------------------
GLuint shader_load_program(const char *vert_path, const char *frag_path)
{
    GLuint vert = shader_compile_file(vert_path, GL_VERTEX_SHADER);
    if (!vert) return 0;

    GLuint frag = shader_compile_file(frag_path, GL_FRAGMENT_SHADER);
    if (!frag) {
        glDeleteShader(vert);
        return 0;
    }

    GLuint prog = shader_link_program(vert, frag);

    // Einzel-Shader nicht mehr benötigt nach dem Linken
    glDeleteShader(vert);
    glDeleteShader(frag);

    if (!prog) return 0;

    fprintf(stderr, "[shader] Programm verlinkt: %s + %s\n", vert_path, frag_path);
    return prog;
}
