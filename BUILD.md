# sec3d-player – Build-Anleitung

> **Steuerung, Config und CLI-Optionen:** siehe [README.md](README.md)

## Voraussetzungen

### macOS (Homebrew)
```bash
brew install mpv sdl2 cmake
```

### Linux (Ubuntu/Debian)
```bash
sudo apt install libmpv-dev libsdl2-dev cmake build-essential
```

### Windows
- [MSYS2](https://www.msys2.org/) empfohlen:
  ```bash
  pacman -S mingw-w64-x86_64-mpv mingw-w64-x86_64-SDL2 mingw-w64-x86_64-cmake mingw-w64-x86_64-glew
  ```
- Dann cmake mit `-DUSE_GLEW=ON` aufrufen (siehe unten).

---

## Bauen

```bash
# Im Projektverzeichnis:
mkdir build && cd build

# macOS / Linux:
cmake ..
make -j$(nproc 2>/dev/null || sysctl -n hw.ncpu)

# Windows (MSYS2):
cmake .. -DUSE_GLEW=ON -G "MinGW Makefiles"
mingw32-make -j4
```

---

## Starten

```bash
# Nach dem Build liegt das Binary und der shaders/-Ordner im build/-Verzeichnis:
./sec3d-player /pfad/zum/video.mkv
```

---

## Tasten

Vollständige Übersicht: [README.md → Tastenbelegung](README.md#tastenbelegung) und [OSD](README.md#osd-steuerleiste)

---

## Shader entwickeln

Die GLSL-Dateien liegen in `shaders/`:

```
shaders/
├── video.vert           – Fullscreen-Quad Vertex-Shader
├── passthrough.frag     – Phase 1: direktes Durchreichen
├── sbs_split.frag       – Phase 2: Side-by-Side, eine View
├── topbottom_split.frag – Phase 2: Top-Bottom, eine View
├── mosaic_split.frag    – Phase 2: Mosaik/Tri5/Tri8, eine View
├── lenticular.frag           – Lentikular (legacy, einfach)
├── lenticular_native_hq.frag – Native + HQ (F4, Referenz-Port)
└── lenticular_map.frag       – Lentikular Map-Modus (Phase 3)
```

Während der Player läuft: Shader editieren, dann `R` drücken → sofortiger Reload ohne Neustart.

---

## Native + HQ-Modus (F4 / F8)

Portiert aus `referenz/native_mit_hq_rendering_3d_test.frag`:

| Modus | Virtuelle Views | Tasten |
|---|---|---|
| **Native** (F8 aus) | `views` (z.B. 7) | F6/F7 = mstart, Shift+F6/F7 = viewstart |
| **HQ** (F8 an) | `wn × views` (z.B. 35) | F6/F7 = feinere mstart-Schritte fürs Tracking |

```bash
./sec3d-player video.mosaic.4x4.mp4 --lenticular --hq --views 7 --wn 5 --wz 4 --reverse
```

Im Player: **F4** = 3D, **F8** = HQ ein/aus.

---

## Phase 3: Lentikular-Map

Zwei Lentikular-Modi:

| Modus | Shader | Beschreibung |
|---|---|---|
| **calc** | `lenticular.frag` | View-Zuweisung per Formel (wn/wz) |
| **map** | `lenticular_map.frag` | Lookup aus kalibrierter Textur |

### Map-Formate

- **`.lmap`** – Binär: `LMAP` + version(u32) + width(u32) + height(u32) + RGBA8
- **`.png`** – RGBA8, R/G/B = View-Index pro Subpixel (normalisiert)

### Map erzeugen

```bash
# Offline-Tool (Display-Auflösung = Map-Größe):
./gen_lmap maps/display.lmap 3840 2160 7 5 4

# Zur Laufzeit generieren:
./sec3d-player video.mp4 --lenticular --map-generate --views 7 --wn 5 --wz 4

# Kalibrierte Map laden:
./sec3d-player video.mp4 --lenticular --map maps/display.lmap
```

Config (`configs/display_profile.conf`):

```ini
[lenticular]
enabled = true
mode = map
map_file = maps/display.lmap
```

---

## Phase 2: View-Splitting

Multi-View-Videos werden automatisch aus dem **Dateinamen** erkannt:

| Muster im Dateinamen | Format | Shader |
|---|---|---|
| `*.mosaic.NxM.*` | Mosaik N×M | `mosaic_split.frag` |
| `*.rmosaic.NxM.*` | Mosaik (reverse) | `mosaic_split.frag` |
| `*sbs*` | Side-by-Side | `sbs_split.frag` |
| `*top*` / `*bottom*` | Top-Bottom | `topbottom_split.frag` |
| `*.tri5.*` | Tri5 (2×3) | `mosaic_split.frag` |
| `*.tri8.*` | Tri8 (3×3) | `mosaic_split.frag` |

```bash
# Auto-Erkennung (zeigt View 0):
./sec3d-player video.mosaic.4x4.mp4

# View wechseln mit [ und ] während der Wiedergabe

# Format manuell erzwingen:
./sec3d-player video.mp4 --format sbs --view 1

# INI-Konfiguration:
./sec3d-player video.mp4 --config configs/display_profile.conf
```

---

## Projektstruktur

```
sec3d-play_mit_libmpv/
├── CMakeLists.txt
├── README.md                 – Steuerung, Config, CLI (Hauptdoku)
├── BUILD.md                  – Build & Architektur (diese Datei)
├── analyse_mpv40_355_ud.md   (Analyse der alten Version)
├── configs/
│   └── display_profile.conf  – Beispiel-INI (Phase 2)
├── src/
│   ├── gl_compat.h           – Plattform-GL-Header
│   ├── main.c                – SDL2 Fenster, Event-Loop @ Display-Hz
│   ├── player.h / player.c   – libmpv Render-API Wrapper
│   ├── render.h / render.c   – OpenGL FBO + Shader-Pipeline
│   ├── format.h / format.c   – Format-Erkennung aus Dateiname
│   ├── config.h / config.c   – INI-Konfiguration
│   ├── map_loader.h / .c     – Lentikular-Map laden (.png / .lmap)
│   ├── screen_map.c/h        – Physische Monitor-Ausrichtung
│   └── osd.c/h               – Eigene Steuerleiste (OSD)
├── tools/
│   └── gen_lmap.c             – Offline .lmap-Generator
├── maps/                      – Kalibrierte Lentikular-Maps
└── shaders/
    ├── video.vert
    ├── passthrough.frag
    ├── sbs_split.frag
    ├── topbottom_split.frag
    ├── mosaic_split.frag
    └── lenticular.frag

```

---

## Architektur-Überblick (Phase 1)

```
SDL2 Window + GL-Kontext (VSync @ Display-Hz)
        │
        ▼
┌─────────────┐   player_render_to_fbo()   ┌─────────────┐
│  libmpv     │ ──────────────────────────▶ │  FBO        │
│  (Dekoder,  │   Video-Frame als Textur    │  (RGBA8)    │
│   A/V-Sync) │                             └──────┬──────┘
└─────────────┘                                    │ fbo_texture
                                                   ▼
                                          ┌─────────────────┐
                                          │  passthrough.frag│
                                          │  (→ Phase 2:     │
                                          │  lenticular.frag)│
                                          └────────┬────────┘
                                                   │
                                                   ▼
                                          Bildschirm (FBO 0)
```

---

## Phase-Roadmap

- **Phase 1** ✅ – Basis-Player, FBO-Pipeline, Passthrough-Shader
- **Phase 2** ✅ – View-Splitting (SBS/Top-Bottom/Mosaik), Format-Erkennung, INI-Config
- **Phase 3** ✅ – Lentikular-Map (.png/.lmap), `lenticular_map.frag`, `gen_lmap`
- **Phase 4** – Tracking-Thread, `trackOffset` Uniform per Frame
- **Phase 5** – Platform-Tests Linux + Windows
