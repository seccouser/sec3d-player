#pragma once
// ---------------------------------------------------------------------------
// shader_loader.h – Laden und Kompilieren externer GLSL-Dateien
// ---------------------------------------------------------------------------
#include "gl_compat.h"

// Liest eine GLSL-Datei von disk, kompiliert sie und gibt die Shader-ID zurück.
// shader_type: GL_VERTEX_SHADER oder GL_FRAGMENT_SHADER
// Gibt 0 zurück und schreibt Fehler nach stderr wenn etwas schiefläuft.
GLuint shader_compile_file(const char *filepath, GLenum shader_type);

// Linkt Vertex- und Fragment-Shader zu einem fertigen Programm.
// Gibt 0 zurück bei Fehler.
GLuint shader_link_program(GLuint vert, GLuint frag);

// Hilfsfunktion: kompiliert vert + frag und linkt direkt zu einem Programm.
// Die Einzel-Shader werden intern wieder freigegeben.
GLuint shader_load_program(const char *vert_path, const char *frag_path);
