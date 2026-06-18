# sec3d-player

Lentikular-3D-Player auf Basis von **libmpv** (Dekodierung) und **SDL2/OpenGL** (eigener Render-Loop @ Display-Hz).

Build-Anleitung: [BUILD.md](BUILD.md)

---

## Schnellstart

```bash
mkdir build && cd build
cmake .. && make -j4

# Lentikular-3D (Vollbild auf Monitor 0):
./sec3d-player video.mosaic.4x4.mp4 --lenticular --views 11 --wn 5 --wz 4 --reverse

# Mit INI-Konfiguration:
./sec3d-player video.mp4 --config ../configs/display_profile.conf --lenticular

# Fenster-Modus (Kalibrierung / Test):
./sec3d-player video.mp4 --lenticular --window --views 11 --wn 5 --wz 4 --reverse
```

> **Hinweis:** Im Lentikular-Modus startet der Player standardmäßig im **Vollbild** (1:1 Subpixel). Mit `--window` bleibt er im Fenster – nützlich zum Ausrichten auf dem Lentikular-Display.

---

## Tastenbelegung

### Wiedergabe

| Taste | Aktion |
|-------|--------|
| **Leertaste** | Pause / Weiter |
| **← / →** | ±5 Sekunden seeken |
| **Q / Esc** | Beenden |

### Anzeigemodus

| Taste | Aktion |
|-------|--------|
| **F3** | 2D-Quelle (Passthrough, kein 3D) |
| **F4** | Lentikular-3D (Native/HQ oder Map) |
| **F5** | Testbild Rot/Schwarz (Kalibrierung) |
| **F8** | HQ ↔ Native umschalten (nur Calc-Modus, nicht Map) |

### Lentikular-Phase / Tracking

| Taste | Aktion | Gültig in |
|-------|--------|-----------|
| **F6** | Phase +1 | F4/F5 (Calc) bzw. trackOffset (Map) |
| **F7** | Phase −1 | F4/F5 (Calc) bzw. trackOffset (Map) |
| **Shift+F6** | viewstart +1 | F4, nur **Native** (F8 aus) |
| **Shift+F7** | viewstart −1 | F4, nur **Native** (F8 aus) |

**Calc-Modus (Native/HQ):** F6/F7 ändern `mstart` (View-Startversatz / Phase).

**Map-Modus:** F6/F7 ändern `trackOffset`.

**HQ-Modus (Standard):** F6/F7 in Schritten von 1/wn native View (feineres Tracking). Bereich: `0 … (wn × views − 1)`.

**Native-Modus (F8):** F6/F7 in ganzen View-Schritten (`0 … views − 1`). Zusätzlich Shift+F6/F7 für `viewstart` (Tile-Versatz im Mosaik).

### Split-Vorschau (ohne Lentikular)

| Taste | Aktion |
|-------|--------|
| **[ / ]** | View wechseln (SBS / Mosaik-Vorschau) |

### Sonstiges

| Taste | Aktion |
|-------|--------|
| **F** | Vollbild umschalten (nur mit `--window`; bei Start-Vollbild deaktiviert) |
| **R** | Shader Hot-Reload (GLSL-Dateien neu laden) |
| **Mausrad** | Lautstärke ±5 % |

### OSD (Steuerleiste)

Eigene On-Screen-Display – ähnlich dem mpv40-Player, unabhängig von libmpv:

| Element | Funktion |
|---------|----------|
| Obere Leiste | Dateiname |
| Pause / Play | Klick auf Symbol (oder Leertaste) |
| Skip ±5 s | Klick auf Vor/Zurück-Symbole |
| Fortschrittsbalken | Klicken / Ziehen zum Seeken |
| Zeitanzeige | Aktuelle Position / Restzeit |
| Lautstärke | Anzeige in %, Mausrad zum Regeln |
| Vollbild | Klick rechts (wenn `--window`, sonst deaktiviert) |

Die OSD blendet sich nach **4 Sekunden** ohne Mausbewegung aus (bleibt bei Pause sichtbar). Mausbewegung über die Leisten blendet sie wieder ein.

Deaktivieren: `--no-osd`

---

## Kommandozeilen-Optionen

```
sec3d-player <video> [Optionen]
```

CLI-Argumente **überschreiben** Werte aus `--config`.

### Allgemein

| Option | Beschreibung | Standard |
|--------|--------------|----------|
| `--config <datei>` | INI-Konfiguration laden | – |
| `--format <fmt>` | Videoformat erzwingen | `auto` |
| `--view N` | View-Index für Split-Vorschau | `0` |
| `--display N` | Ziel-Monitor (0 = primär) | `0` |
| `--window` | Fenster-Modus erzwingen | Vollbild bei `--lenticular` |
| `--no-osd` | Eigene Steuerleiste ausblenden | an |
| `--testshader` | Nur Test-Shader (F5), kein Video nötig | aus |
| `--frag <pfad>` | Eigenen Fragment-Shader laden | – |

### Videoformat (`--format`)

| Wert | Bedeutung |
|------|-----------|
| `auto` | Erkennung aus Dateiname |
| `sbs` | Side-by-Side |
| `topbottom` | Top-Bottom |
| `mosaic` | Mosaik-Grid |
| `tri5` | Tri5 (2×3) |
| `tri8` | Tri8 (3×3) |
| `passthrough` | Kein View-Split |

**Auto-Erkennung aus Dateiname:**

| Muster | Format |
|--------|--------|
| `*.mosaic.NxM.*` | Mosaik N×M |
| `*.rmosaic.NxM.*` | Mosaik (reverse) |
| `*sbs*` | Side-by-Side |
| `*top*` / `*bottom*` | Top-Bottom |
| `*.tri5.*` | Tri5 |
| `*.tri8.*` | Tri8 |

### Lentikular

| Option | Beschreibung | Standard |
|--------|--------------|----------|
| `--lenticular` | Lentikular-Shader aktivieren | aus |
| `--views N` | Anzahl Views (`numViews`) | `7` |
| `--wn N` | Horizontaler Winkelanteil | `5` |
| `--wz N` | Vertikaler Winkelanteil | `4` |
| `--flip` | Winkelrichtung umkehren (kippt rechts) | links |
| `--mstart N` | View-Startversatz (Phase) | `0` |
| `--mosaic NxM` | Mosaik-Grid, z. B. `4x4` | `4x4` |
| `--reverse` | View-0 unten-rechts (rmosaic) | aus |
| `--calc` | Berechnungs-Shader (Native/HQ) | Standard |
| `--map <datei>` | Map-Modus (.png / .lmap) | – |
| `--map-generate` | Map zur Laufzeit generieren | aus |
| `--hq` | HQ-Modus beim Start | an |
| `--native` | Nur Native-Views (kein HQ) | aus |

### Beispiele

```bash
# Berechnungs-Modus (Native/HQ):
./sec3d-player video.rmosaic.4x4.mp4 --lenticular --calc \
  --views 11 --wn 5 --wz 4 --reverse

# Map-Modus mit kalibrierter Map:
./sec3d-player video.mp4 --lenticular --map maps/display.lmap

# Map zur Laufzeit erzeugen:
./sec3d-player video.mp4 --lenticular --map-generate --views 7 --wn 5 --wz 4

# Zweiter Monitor, Fenster-Modus:
./sec3d-player video.mp4 --lenticular --display 1 --window
```

---

## INI-Konfiguration

Datei laden mit `--config configs/display_profile.conf`.

Beispiel: [configs/display_profile.conf](configs/display_profile.conf)

### `[video]`

| Key | Werte | Beschreibung | Standard |
|-----|-------|--------------|----------|
| `format` | `auto`, `sbs`, `topbottom`, `mosaic`, `tri5`, `tri8`, `passthrough` | Quellformat | `auto` |
| `view_index` | Integer | View für Split-Vorschau | `0` |

### `[mosaic]`

| Key | Beschreibung | Standard |
|-----|--------------|----------|
| `cols` | Spalten im Mosaik-Grid | `4` |
| `rows` | Zeilen im Mosaik-Grid | `4` |
| `reverse` | `true` = View-0 unten-rechts | `false` |

### `[lenticular]`

| Key | Werte | Beschreibung | Standard |
|-----|-------|--------------|----------|
| `enabled` | `true` / `false` | Lentikular-Modus beim Start | `false` |
| `mode` | `calc`, `map` | Shader-Modus | `calc` |
| `map_file` | Pfad | Kalibrierte Map (.png / .lmap) | – |
| `map_generate` | `true` / `false` | Map aus Formel erzeugen | `false` |
| `hq` | `true` / `false` | HQ-Modus (feinere F6/F7-Schritte) | `true` |
| `views` | Integer | Anzahl Views | `7` |
| `wn` | Integer | Horizontaler Winkelanteil | `5` |
| `wz` | Integer | Vertikaler Winkelanteil | `4` |
| `flip` | `true` / `false` | Winkelrichtung umkehren | `false` |
| `mstart` | Integer | Start-Phase / View-Versatz | `0` |

### `[display]`

| Key | Beschreibung | Standard |
|-----|--------------|----------|
| `monitor` | Monitor-Index (0 = primär) | `0` |
| `window` | `true` = Fenster statt Vollbild | `false` |

---

## Lentikular-Parameter (Referenz)

Diese Parameter steuern die Subpixel-Geometrie auf dem Lentikular-Display.

| Parameter | CLI / Config | Bedeutung |
|-----------|--------------|-----------|
| **views** | `--views` / `views` | Anzahl nativer Views (z. B. 7 oder 11) |
| **wn** | `--wn` / `wn` | Horizontaler Winkelanteil (secwn) |
| **wz** | `--wz` / `wz` | Vertikaler Winkelanteil (secwz) |
| **flip** | `--flip` / `flip` | Lentikular-Kipprichtung |
| **mstart** | `--mstart` / `mstart`, **F6/F7** | Phase / View-Startversatz (Tracking) |
| **viewstart** | **Shift+F6/F7** (Native) | Tile-Versatz im Mosaik beim Sampling |
| **trackOffset** | **F6/F7** (Map-Modus) | Phase im Map-Modus |
| **hq** | `--hq` / `--native`, **F8** | HQ = wn×views virtuelle Positionen |
| **mosaic cols/rows** | `--mosaic` / `[mosaic]` | Grid im Quellvideo |
| **reverse** | `--reverse` / `[mosaic]` | rmosaic-Layout |

### Shader-Modi

| Modus | Shader | Beschreibung |
|-------|--------|--------------|
| **calc** (Standard) | `lenticular_native_hq.frag` | Berechnung aus wn/wz/views (Native + HQ) |
| **map** | `lenticular_map.frag` | Lookup aus kalibrierter Textur (.png / .lmap) |
| **test** (F5) | `lenticular_test.frag` | Rot/Schwarz-Kalibrierungsmuster |

### Automatische Bildschirm-Ausrichtung

`screenOffsetX/Y` werden zur Laufzeit aus der Fensterposition auf dem Monitor berechnet (physische Koordinaten). Das Lentikular-Muster bleibt beim **Verschieben**, **Vergrößern** und **Vollbild** an derselben Stelle auf dem Display – unabhängig von Fenstergröße.

`screenFineX/Y` sind feine Subpixel-Korrekturen (intern, Standard `0`; noch nicht per Config/Tasten).

---

## Map-Dateien

| Format | Beschreibung |
|--------|--------------|
| `.lmap` | Binär: `LMAP` + Version + Breite + Höhe + RGBA8 |
| `.png` | RGBA8, R/G/B = View-Index pro Subpixel |

Map offline erzeugen:

```bash
./gen_lmap maps/display.lmap 3840 2160 11 5 4
#                              Breite Höhe views wn wz
```

Maps liegen in `maps/` (1:1 zur nativen Display-Auflösung empfohlen).

---

## Projektdateien

| Pfad | Inhalt |
|------|--------|
| `src/` | Player, Renderer, Config, Map-Loader, Screen-Mapping |
| `shaders/` | GLSL-Shader (Hot-Reload mit **R**) |
| `configs/` | Beispiel-INI |
| `maps/` | Kalibrierte Lentikular-Maps |
| `referenz/` | Referenz-Shader aus mpv40_355_ud |
| `BUILD.md` | Build, Architektur, Roadmap |
| `analyse_mpv40_355_ud.md` | Analyse der alten SECCO-Version |
