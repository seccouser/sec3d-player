cmake_minimum_required(VERSION 3.16)
project(sec3d-player C)

set(CMAKE_C_STANDARD 11)
set(CMAKE_C_STANDARD_REQUIRED ON)

# ---------------------------------------------------------------------------
# Dependency discovery
# ---------------------------------------------------------------------------
find_package(PkgConfig QUIET)

# --- libmpv -----------------------------------------------------------------
if(PKG_CONFIG_FOUND)
    # IMPORTED_TARGET erstellt ein richtiges CMake-Target (PkgConfig::MPV)
    # das -L Pfade, -I Pfade und -l Flags korrekt weitergibt – auch auf macOS/Homebrew.
    pkg_check_modules(MPV REQUIRED IMPORTED_TARGET mpv)
else()
    message(FATAL_ERROR
        "pkg-config nicht gefunden.\n"
        "macOS: brew install pkg-config mpv\n"
        "Linux: sudo apt install pkg-config libmpv-dev")
endif()

# --- SDL2 -------------------------------------------------------------------
if(PKG_CONFIG_FOUND)
    pkg_check_modules(SDL2 REQUIRED IMPORTED_TARGET sdl2)
else()
    find_package(SDL2 REQUIRED)
endif()

# --- OpenGL (platform-specific) -------------------------------------------
if(APPLE)
    find_library(OPENGL_LIB OpenGL REQUIRED)
    set(PLATFORM_GL_LIBS ${OPENGL_LIB})
    # Suppress macOS "OpenGL deprecated" warnings (GL still works fine)
    add_compile_definitions(GL_SILENCE_DEPRECATION)
elseif(WIN32)
    set(PLATFORM_GL_LIBS opengl32)
    # Windows needs a GL function loader (e.g. GLEW).
    # Install GLEW and set: cmake .. -DUSE_GLEW=ON
    option(USE_GLEW "Use GLEW for OpenGL function loading (required on Windows)" OFF)
    if(USE_GLEW)
        find_package(GLEW REQUIRED)
        list(APPEND PLATFORM_GL_LIBS GLEW::GLEW)
        add_compile_definitions(USE_GLEW)
    endif()
else()
    # Linux
    find_package(OpenGL REQUIRED)
    set(PLATFORM_GL_LIBS ${OPENGL_LIBRARIES})
endif()

# ---------------------------------------------------------------------------
# Sources
# ---------------------------------------------------------------------------
set(SOURCES
    src/main.c
    src/player.c
    src/render.c
    src/shader_loader.c
    src/format.c
    src/config.c
    src/map_loader.c
    src/screen_map.c
    src/osd.c
)

add_executable(sec3d-player ${SOURCES})

# Offline-Tool: .lmap erzeugen ohne Player
add_executable(gen_lmap tools/gen_lmap.c src/map_loader.c)
target_include_directories(gen_lmap PRIVATE src/)
target_link_libraries(gen_lmap m ${PLATFORM_GL_LIBS})

target_include_directories(sec3d-player PRIVATE
    src/
)

target_link_libraries(sec3d-player
    PkgConfig::MPV        # enthält -L/opt/homebrew/lib -lmpv + Include-Pfade
    PkgConfig::SDL2       # enthält -L/opt/homebrew/lib -lSDL2 + Include-Pfade
    ${PLATFORM_GL_LIBS}
    m   # libm (math) – needed on Linux/Mac for powf etc.
)

# Compiler flags
if(MSVC)
    target_compile_options(sec3d-player PRIVATE /W3)
else()
    target_compile_options(sec3d-player PRIVATE -Wall -Wextra -Wno-unused-parameter)
endif()

# ---------------------------------------------------------------------------
# Copy shaders next to the binary after every build
# ---------------------------------------------------------------------------
add_custom_command(TARGET sec3d-player POST_BUILD
    COMMAND ${CMAKE_COMMAND} -E copy_directory
        "${CMAKE_SOURCE_DIR}/shaders"
        "$<TARGET_FILE_DIR:sec3d-player>/shaders"
    COMMAND ${CMAKE_COMMAND} -E copy_directory
        "${CMAKE_SOURCE_DIR}/configs"
        "$<TARGET_FILE_DIR:sec3d-player>/configs"
    COMMAND ${CMAKE_COMMAND} -E copy_directory
        "${CMAKE_SOURCE_DIR}/maps"
        "$<TARGET_FILE_DIR:sec3d-player>/maps"
    COMMENT "Copying shaders, configs and maps to build directory"
)

# ---------------------------------------------------------------------------
# Install target (optional)
# ---------------------------------------------------------------------------
install(TARGETS sec3d-player DESTINATION bin)
install(DIRECTORY shaders DESTINATION share/sec3d-player)
