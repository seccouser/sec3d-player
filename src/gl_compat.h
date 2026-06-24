#pragma once
// ---------------------------------------------------------------------------
// gl_compat.h – Plattform-unabhängige OpenGL 3.3 Core Profile Header
//
//  macOS  : OpenGL/gl3.h  (immer vorhanden, GL3+ Funktionen direkt verfügbar)
//  Linux  : GL/gl.h + GL/glext.h  (mit GL_GLEXT_PROTOTYPES Makro)
//  Windows: GLEW empfohlen (cmake .. -DUSE_GLEW=ON), oder manuell GLAD einbinden
// ---------------------------------------------------------------------------

#if defined(__APPLE__)
    #include <OpenGL/gl3.h>
    #include <OpenGL/gl3ext.h>

#elif defined(_WIN32)
    #if defined(USE_GLEW)
        #include <GL/glew.h>
    #else
        // Windows ohne Loader: nur Basis-GL. Für GL3+ muss USE_GLEW aktiviert
        // werden: cmake .. -DUSE_GLEW=ON
        #include <windows.h>
        #include <GL/gl.h>
        // Warnung: ohne GLEW fehlen GL3+ Funktionen (FBO, VAO, Shader, ...).
        #pragma message("Windows: Bitte USE_GLEW=ON setzen fuer OpenGL 3.3 Core Profile!")
    #endif

#else
    // Linux / andere Unix
    #if defined(__aarch64__) || defined(USE_GLES)
        #include <GLES3/gl3.h>
        #define SEC3D_GLES 1
    #else
        #define GL_GLEXT_PROTOTYPES 1
        #include <GL/gl.h>
        #include <GL/glext.h>
    #endif
#endif
