# Analyse: mpv40_355_ud – 3D/Lentikular-Erweiterung & Architektur-Vorschlag

**Datum:** 2026-05-23  
**Analysiert von:** Claude (Cowork)  
**Basis:** Vergleich `mpv_org` vs. `mpv40_355_ud`

---

## 1. Überblick: Was wurde verändert?

Die Erweiterung `mpv40_355_ud` fügt einem bestehenden mpv (Version ~0.35.x) eine vollständige Lentikular-3D-Ausgabestufe hinzu. Das System heißt intern **SECCO** (erkennbar an den `sec_` / `secco` Präfixen in allen Bezeichnern).

### Geänderte / hinzugefügte Dateien

| Datei | Art | Was wurde geändert |
|---|---|---|
| `common/global.h` | geändert | `struct sec_opt* secopt` in `mpv_global` eingefügt – Datenshuttle für alle 3D-Parameter |
| `options/options.c` | geändert | ~100 neue `sec_*` Kommandozeilenoptionen in mpv's Optionssystem eingefügt |
| `player/main.c` | geändert | Allokation und Initialisierung von `secopt` beim Start |
| `player/video.c` | geändert | Frame-by-Frame Tracking-Update: x/y/z → secopt, Texturkarten-Update für Tracking |
| `player/command.c` | geändert | Kleiner Fix für SECCO multistream mit lavfi-complex |
| `player/sec3dutil.c` | **neu** | Großes C-Modul: Formatdetektion aus Dateiname, Texturkarten-Init, PNG-Loading, Z-Lookup |
| `player/sec3dutil.h` | **neu** | Header für sec3dutil.c |
| `video/out/gpu/video.c` | geändert | Haupteingriff: GLSL-Codegenerierung und Textur-Upload im GPU-Render-Pass |
| `video/out/gpu/sec3d_gpu_maptex.h` | **neu** | Hochladen der Lentikular-Map als GPU-Textur |
| `video/out/gpu/sec3d_gpu_marks.h` | **neu** | Debug-Markierungen via GLSLF-Injection |
| `video/out/gpu/sec3d_gpu_pos.h` | **neu** | Positionsberechnung als GLSL-Code (dynamisch generiert) |

---

## 2. Wie funktioniert das SECCO-System?

### 2.1 Datenpfad

```
Kommandozeile (sec_* opts)
    ↓
MPOpts (options.c)
    ↓
secopt (struct sec_opt in mpv_global)   ← globaler Shuttle
    ↓ (jedes Frame in player/video.c)
    ├── sec_x, sec_y, sec_z  (Tracking-Daten)
    ├── sec_mtrack            (aktuelle View-Position)
    └── sec_vdis              (View-Offset)
        ↓
video/out/gpu/video.c  →  GLSL-Code-Generierung
    ↓
GPU-Shader (on-the-fly kompiliert)
    ↓
Lentikular-Ausgabe
```

### 2.2 Videoformate (Autodetection aus Dateinamen)

`sec3dutil.c` erkennt das 3D-Format anhand des Dateinamens:

- `*.mosaic.NxM.*` → Multi-View-Mosaik (NxM Views nebeneinander)
- `*.rmosaic.NxM.*` → Reverse-Mosaik
- `*sbs*` → Side-by-Side (2 Views)
- `*top*` / `*bottom*` → Top-Bottom
- `*.tri5.*` → Tri5-Format (2×3 Grid, 5 Views)
- `*.tri8.*` → Tri8-Format (3×3 Grid, 8 Views)

### 2.3 Lentikular-Mapping

Es gibt zwei Render-Modi (`sec_shader_berech`):

**Modus 0 – Textur-Map-Modus (Standard):**  
Eine vorberechnete Lookup-Textur (`secmaptex`) wird als RGBA8-Textur auf die GPU hochgeladen. Jedes Pixel dieser Textur codiert, welcher View an dieser Stelle des Lentikular-Schirms sichtbar sein soll. Die GPU-Shader verwenden diese Textur als Lookup, um den richtigen Teil des Quellvideos zu sampeln.

**Modus 1 – Shader-Berechnungs-Modus:**  
Die View-Zuweisung wird mathematisch im Shader berechnet (kein Textur-Lookup). Flexibler, aber weniger präzise für reale Lentikular-Gitter.

### 2.4 Shader-Generierung (das Kern-Problem)

Der Code in `video.c` und den `sec3d_gpu_*.h`-Dateien nutzt mpv's interne `GLSLF()`-Makros, um GLSL-Code **als C-Strings zur Laufzeit zusammenzubauen**. Beispiel:

```c
GLSLF("ivec3 ty=iwert/%d ;\n", ddx);
GLSLF("vec3 wertY=(vec3(ty) * %f) ;\n", yd);
GLSLF("colr1.r=1.000000f * vec4(texture(texture0,texr1)).r ;\n");
```

Dieser Ansatz bedeutet: Der GLSL-Code existiert nur fragmentiert als Strings in C-Code. Es gibt keine echte GLSL-Datei, die man öffnen, lesen oder mit einem GLSL-Editor prüfen kann.

---

## 3. Probleme der aktuellen Architektur

### 3.1 Wartbarkeit (kritisch)

- **Kein echter Shader-Code:** Die gesamte GLSL-Logik ist in C-Strings verteilt. Syntaxfehler im Shader fallen erst zur Laufzeit auf. Kein Code-Highlighting, kein Linter.
- **100+ Optionen in mpv injiziert:** Jedes mpv-Update erfordert manuelles Mergen von ~100 `sec_*` Optionen in `options.c` und `options.h`.
- **`secopt` in `mpv_global`:** Der Kern-Struct von mpv wurde modifiziert. Das ist beim nächsten mpv-Update sofort ein Merge-Konflikt.
- **Header als Code:** Die `sec3d_gpu_*.h`-Dateien sind keine echten Header, sondern enthalten Implementierungen (static functions). Das ist ein C-Antipattern.

### 3.2 Leistung

- **Kein eigener Display-Loop:** mpv rendert nur wenn ein neues Videoframe ansteht. Bei 24fps-Video läuft die Ausgabe auf 24fps, auch wenn der Bildschirm 120Hz hat. Das ist für Tracking fatal.
- **Shader-Recompile:** Da Shader on-the-fly aus C-Strings generiert werden, kann bei Parameteränderungen ein Shader-Recompile ausgelöst werden – sichtbares Flackern.
- **CPU-seitige Textur-Updates:** Die Lentikular-Map wird auf der CPU neu berechnet und dann als Textur hochgeladen (Bottleneck beim Tracking-Update).

### 3.3 Portabilität

- Alle Änderungen sind macOS/Linux-spezifisch durch Nutzung interner mpv-Render-APIs.
- Kein Windows-Support denkbar ohne komplette Überarbeitung.

---

## 4. Architektur-Vorschlag: Neue saubere Lösung

Das Ziel: **libmpv nur für Dekodierung und A/V-Sync** nutzen, alles andere selbst kontrollieren.

### 4.1 Grundkonzept

```
┌─────────────────────────────────────────────────────────┐
│                  NEUE APP: sec3d-player                  │
│                                                         │
│  ┌──────────────┐    Render API    ┌─────────────────┐  │
│  │   libmpv     │ ──────────────▶  │  eigener         │  │
│  │  (Dekoder,   │  Video-Frame     │  OpenGL-Loop     │  │
│  │   A/V-Sync,  │  als FBO/Tex     │  @ Display-Hz    │  │
│  │   Demuxer)   │                  │                  │  │
│  └──────────────┘                  │  ┌─────────────┐ │  │
│                                    │  │  GLSL       │ │  │
│  ┌──────────────┐    Tracking      │  │  Shader     │ │  │
│  │  Tracking    │ ──────────────▶  │  │  (externe   │ │  │
│  │  (HW-Input,  │  x/y/z          │  │  .glsl      │ │  │
│  │   optional)  │  @ max Speed     │  │  Dateien)   │ │  │
│  └──────────────┘                  │  └─────────────┘ │  │
│                                    └─────────────────┘  │
└─────────────────────────────────────────────────────────┘
```

### 4.2 Schlüssel-Technologie: libmpv Render API

libmpv hat seit Version 0.29 eine saubere **Render API** (`libmpv/render.h` / `libmpv/render_gl.h`):

```c
// mpv rendert das aktuelle Frame in UNSER FBO
mpv_render_context_render(render_ctx, render_params);

// Das Frame ist jetzt als OpenGL-Textur in unserem FBO
// Wir können damit machen, was wir wollen!
```

Das Entscheidende: `mpv_render_context_update()` sagt uns wann ein neues Frame **bereitsteht**. Wir können aber auch **ohne neues Frame rendern** – einfach das letzte Frame nochmal ausgeben. Dadurch läuft unser Display-Loop auf der **vollen Display-Frequenz**, unabhängig von der Video-Framerate.

### 4.3 Display-Loop Design

```c
// Display-Loop bei z.B. 120Hz:
while (running) {
    // 1. Wartet auf nächsten Display-Vsync (via SDL_GL_SwapBuffers oder
    //    direkt via CVDisplayLink auf macOS / glXSwapBuffers auf Linux)
    wait_for_vsync();  

    // 2. Prüfe ob neues Video-Frame von libmpv bereit
    if (mpv_render_context_update(render_ctx) & MPV_RENDER_UPDATE_FRAME) {
        // Render libmpv Frame in unser FBO
        mpv_render_context_render(render_ctx, params);
        has_new_frame = true;
    }
    // Kein neues Frame? Letztes FBO wiederverwenden – kein Problem!

    // 3. Lese aktuellen Tracking-Zustand (atomar, lock-free)
    tracking_state = atomic_load(&tracking_data);

    // 4. Wende Lentikular-Shader an (externes GLSL)
    apply_lenticular_shader(video_fbo, tracking_state);

    // 5. Ausgabe
    swap_buffers();
}
```

**Vorteil:** Das Tracking kann von einem separaten Thread mit maximaler Geschwindigkeit aktualisiert werden. Der Display-Loop liest es atomar. Latenz = maximal ein Displayframe (8ms @ 120Hz).

### 4.4 Projektstruktur

```
sec3d-player/
├── CMakeLists.txt              # Cross-platform Build (Mac/Linux/Windows)
├── src/
│   ├── main.c                  # Einstiegspunkt, Initialisierung
│   ├── player.c / player.h     # libmpv Wrapper (Dekoding, Events)
│   ├── render.c / render.h     # OpenGL Render-Loop, FBO-Management
│   ├── lenticular.c / .h       # Lentikular-Logik, Map-Loading
│   ├── tracking.c / .h         # Tracking-Input (HW, Netzwerk, etc.)
│   └── shader_loader.c / .h    # Laden + Kompilieren externer GLSL-Dateien
├── shaders/
│   ├── lenticular_map.glsl     # Textur-Map-basierter Lentikular-Shader
│   ├── lenticular_calc.glsl    # Berechnungsbasierter Lentikular-Shader
│   ├── sbs_split.glsl          # Side-by-Side Splitting
│   ├── topbottom_split.glsl    # Top-Bottom Splitting
│   ├── mosaic_split.glsl       # Multi-View Mosaik-Splitting
│   └── passthrough.glsl        # 2D-Passthrough (kein 3D)
├── maps/
│   └── *.lmap                  # Lentikular-Map-Dateien (kalibrierspezifisch)
└── configs/
    └── display_profile.conf    # Anzeige-Profil (Views, Winkel, etc.)
```

### 4.5 Externe GLSL-Shader (Kernvorteil)

Beispiel `shaders/lenticular_map.glsl`:

```glsl
#version 330 core

uniform sampler2D videoTex;     // Das Video-Frame von libmpv
uniform sampler2D lenticularMap; // Die Lentikular-Map-Textur
uniform int   numViews;         // Anzahl Views
uniform float trackOffset;      // Tracking-Offset (live)
uniform vec2  displaySize;      // Ausgabegröße in Pixel

in vec2 texCoord;
out vec4 fragColor;

void main() {
    // Lentikular-Map abfragen: welcher View gehört zu diesem Pixel?
    vec4 mapValue = texture(lenticularMap, texCoord);
    float viewIndex = mapValue.r * float(numViews) + trackOffset;
    viewIndex = mod(viewIndex, float(numViews));
    
    // Entsprechenden Bereich im Quellvideo sampeln
    // (z.B. für Mosaik-Format: Grid-Position berechnen)
    int vi = int(viewIndex);
    // ... View-Koordinate im Source-Video berechnen ...
    
    fragColor = texture(videoTex, sourceCoord);
}
```

Der Shader ist eine echte `.glsl`-Datei: Syntax-Highlighting, Linter, direkt editierbar, versionierbar.

### 4.6 Cross-Platform Build

**SDL2** als Windowing-Layer ist die beste Wahl:
- Nativ auf macOS, Linux, Windows
- OpenGL-Kontext-Erstellung cross-platform
- Input-Handling (Tastatur, Maus) bereits eingebaut
- SDL_GL_SetSwapInterval(1) für Vsync

**CMake** für den Build:
```cmake
find_package(PkgConfig REQUIRED)
pkg_check_modules(MPV REQUIRED mpv)
find_package(SDL2 REQUIRED)
find_package(OpenGL REQUIRED)

add_executable(sec3d-player src/main.c src/player.c src/render.c ...)
target_link_libraries(sec3d-player ${MPV_LIBRARIES} SDL2 OpenGL)
```

### 4.7 Konfiguration (statt 100 Kommandozeilenoptionen)

Statt 100 `--sec*` Optionen in mpv zu injizieren, eine eigene Konfigurationsdatei:

```ini
[display]
views = 8
refresh_hz = 120
shader = lenticular_map

[lenticular]
map_file = maps/my_display.lmap
flip_horizontal = false
view_angle = 0.667

[tracking]
enabled = false
source = none   # none / serial / network / hapi
z_min = 550
z_max = 750
```

---

## 5. Migrations-Roadmap

### Phase 1: Minimal Viable Player (kein 3D, kein Tracking)
- libmpv Render API mit SDL2/OpenGL aufsetzen
- Video läuft, Display-Loop @ vsync
- Passthrough-Shader
- **Ziel:** Funktionierender Player mit korrekter Display-Hz

### Phase 2: View-Splitting
- GLSL-Shader für SBS / Top-Bottom / Mosaik-Format-Erkennung
- Shader-Loader für externe .glsl-Dateien
- Config-System

### Phase 3: Lentikular-Output
- Lentikular-Map-Laden (.lmap / .png)
- GPU-Textur-Upload für Map
- lenticular_map.glsl funktionsfähig

### Phase 4: Tracking-Integration
- Tracking-Thread (atomar)
- trackOffset uniform per-Frame aktualisieren
- Z-Lookup-Tabelle analog zum bestehenden System

### Phase 5: Plattform-Tests
- Linux CI
- Windows Build (SDL2 + libmpv Windows DLL)

---

## 6. Zusammenfassung

| Kriterium | mpv40_355_ud (aktuell) | Neue Architektur |
|---|---|---|
| mpv-Update-Fähigkeit | sehr schwer (100+ Merge-Konflikte) | einfach (libmpv API stabil) |
| Shader-Wartbarkeit | sehr schwer (C-Strings) | einfach (externe .glsl Dateien) |
| Display-Hz | Videoframerate | volle Display-Hz |
| Tracking-Latenz | 1 Videoframe (~41ms @24fps) | 1 Display-Frame (~8ms @120Hz) |
| Cross-Platform | nein (mpv-Internals) | ja (SDL2 + libmpv) |
| Code-Umfang Diff | ~4000 Zeilen in mpv | ~1500 Zeilen eigene App |
| GLSL-Debugging | unmöglich | normal (glslang, IDE) |

Die neue Architektur ist in allen Dimensionen überlegen. Das Risiko ist minimal, da libmpv's Render API eine stabile, dokumentierte Schnittstelle ist, die genau für diesen Anwendungsfall gedacht ist.
