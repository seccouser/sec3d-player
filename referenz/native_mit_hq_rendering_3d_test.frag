#version 330 core

in vec2 uv;
out vec4 FragColor;

uniform vec2  iResolution;

// === Lenticular Geometry Parameters ===
uniform int   views = 7;
uniform int   left  = 1;
uniform float wz    = 4.0;
uniform float wn    = 5.0;

// === HQ Mode Parameters ===
uniform int hq        = 0;   // 0 = normal, 1 = HQ logic

// mstart: Verschiebt den Nullpunkt von View 0 in der virtuellen View-Skala.
//         Im HQ-Fall (35 Views) und im Native-Fall (7 Views).
//         Dies ist die zentrale Stelle, die später von einem Tracking-System
//         dynamisch gesetzt werden muss, um den "zentralen View" an die
//         aktuelle Betrachterposition anzupassen.
uniform int mstart    = 0;

// viewstart: Nur für den finalen Sampling-Schritt im Native Mode.
//            Ermöglicht es, die Zuordnung zwischen logischen Views (0-6)
//            und den echten Tiles aus dem Mosaik-Bild zu verschieben,
//            ohne die Geometrie-Phase zu verändern.
uniform int viewstart = 0;   // Shift+F6 / Shift+F7

// F5: Red/Black calibration mode (pure View0 test pattern)
uniform int redblackTest = 0;  // 1 = only light subpixels whose final view == 0 in red, rest black

// Screen-space offsets (in pixels) of the top-left corner of the GLFW window
// on the physical monitor. These come from glfwGetWindowPos.
// In redblackTest (F5) we use them to compute the phase directly in
// absolute physical screen coordinates (the mathematically correct way).
uniform int screenOffsetX = 0;
uniform int screenOffsetY = 0;

// Small live fine-tune offsets (in subpixel units) adjustable with
// Ctrl/Alt + F6/F7 during F5 calibration. These are added after the
// physical geometry calculation.
uniform int screenFineX = 0;
uniform int screenFineY = 0;

// Legacy factor from the old empirical compensation method.
// No longer used in the F5 redblackTest path (we now use direct physical Y).
uniform float screenOffsetYFactor = 1.0;  // legacy, keep for experiments only


// === Mosaic Texture Parameters (for test.mosaic.4x4.jpg etc.) ===
uniform sampler2D mosaicTexture;
uniform int   mosaicCols  = 4;
uniform int   mosaicRows  = 4;
uniform int   textureLayout = 0;   // 0 = grid, 1 = SBS, 2 = Top-Bottom

// Debug mode:
// 0 = normal lenticular view synthesis from mosaic
// 1 = output view indices as 8-bit values (for analysis)
uniform int debugMode = 0;

int posmod(int a, int b) {
    if (b == 0) return 0;
    int r = a % b;
    return (r < 0) ? (r + abs(b)) : r;
}

// Verteilt 'virtualView' (0 .. virtualCount-1) möglichst gleichmäßig
// auf die verfügbaren Source-Views (0 .. sourceCount-1).
// Wichtig für HQ-Modus: 35 virtuelle Views → 16 echte Mosaik-Views
int getDistributedView(int virtualView, int virtualCount, int sourceCount) {
    if (sourceCount <= 0) return 0;
    if (virtualCount <= 0) virtualCount = 1;

    // +0.5 für bessere Rundung → gleichmäßigere Verteilung
    float t = (float(virtualView) + 0.5) / float(virtualCount);
    int src = int(floor(t * float(sourceCount)));
    return posmod(src, sourceCount);
}

vec2 getViewUV(int view) {
    int cols = max(mosaicCols, 1);
    int rows = max(mosaicRows, 1);

    if (textureLayout == 1) {
        cols = 2; rows = 1;
    } else if (textureLayout == 2) {
        cols = 1; rows = 2;
    }

    int tiles = max(cols * rows, 1);
    int tileIndex = posmod(view, tiles);

    int col = tileIndex % cols;
    int row = tileIndex / cols;

    vec2 grid = vec2(float(cols), float(rows));
    return (uv + vec2(float(col), float(row))) / grid;
}

void main() {
    int safeViews = max(views, 1);
    float safeWn  = max(wn, 1.0);

    ivec2 secpos = ivec2(gl_FragCoord.xy);
    int yt = secpos.y;

    if (left == 0) {
        int height = int(max(iResolution.y, 1.0));
        yt = (height - 1) - secpos.y;
    }

    // Use physical screen coordinates so that moving the GLFW window
    // does not change the lenticular alignment (same logic as in F5).
    // The negative sign for Y matches what was determined during calibration.
    float phys_x = gl_FragCoord.x + float(screenOffsetX);
    float phys_y = float(yt) - float(screenOffsetY);

    float phys_int_part = floor(phys_y * wz / safeWn);

    float base_this = phys_x * 3.0 + phys_int_part;

    ivec3 sr_this = ivec3(base_this, base_this + 1.0, base_this + 2.0);
    ivec3 iwert_this = ivec3(
        posmod(sr_this.x, safeViews),
        posmod(sr_this.y, safeViews),
        posmod(sr_this.z, safeViews)
    );

    // === HQ Logic Integration ===
    ivec3 iwert = iwert_this;

    if (hq == 1) {
        // Defensive integer conversions: ensure >= 1 to avoid division/modulo by zero
        int iwn = int(wn);
        int iwz = int(wz);
        int hqviews = iwn * safeViews ;
        int hqviews1 = hqviews - 1;
        int hym=(yt-((yt/iwn) * iwn)) * iwz ;

        // hqwert berechnet einen "gefalteten" vertikalen Index innerhalb eines kleinen Blocks.
        // Zuerst: hym % iwn  →  der Rest nach der Multiplikation mit iwz
        int hqwert = hym - ((hym / iwn) * iwn);

        // Dann wird der Wert "umgedreht" innerhalb des iwn-Bereichs:
        // (iwn-1) - wert   →  erzeugt ein Spiegelbild / Zickzack-Muster
        // Das ist ein typischer Trick bei HQ-Lenticular, um die Subpixel-Verteilung
        // über die vertikale Achse zu verbessern und Artefakte zu reduzieren.
        hqwert = (iwn - 1) - hqwert;

        // Defensive Absolutwert-Berechnung.
        // Nach der Spiegelung "(iwn-1) - x" sollte hqwert eigentlich nie negativ sein,
        // solange die vorherigen Werte korrekt sind.
        // Diese Zeile ist eine Sicherheitsmaßnahme des Original-Autors,
        // falls durch unerwartete Werte (z.B. bei negativen yt oder extremen Parametern)
        // doch ein negativer Wert entstehen sollte.
        // Im Normalbetrieb mit positiven wn/wz/yt ist sie meist redundant.
        if (hqwert < 0) hqwert = hqwert * -1;  // entspricht: hqwert = abs(hqwert);
        // === Kern der HQ-Transformation ===
        // mtmp bildet den ursprünglichen View-Index (0..6) in den hochaufgelösten Raum (0..34) ab.
        // Formel:
        //   mtmp = ((hqviews1 - iwert) * iwn) + hqwert
        //
        // - (hqviews1 - iwert) dreht den View-Index um (große Views werden klein)
        // - Multiplikation mit iwn "streckt" ihn in den feinen vertikalen Raster
        // - + hqwert fügt den feinen vertikalen Versatz hinzu (0..4 bei iwn=5)
        //
        // Ergebnis: Jeder der ursprünglichen 7 Views wird auf mehrere Positionen
        // im 35-View-Raum abgebildet, mit vertikaler Feinverschiebung.
        ivec3 mtmp = ((hqviews1 - iwert) * iwn) + hqwert;

        // === Rücktransformation in den finalen HQ-View-Index ===
        //
        // Innerer Ausdruck:
        //   mtmp - ((mtmp / hqviews) * hqviews)
        //   → Das ist die manuelle Berechnung von  mtmp % hqviews
        //     (positiver Rest, ohne den % Operator zu benutzen).
        //
        // Äußere Operation:
        //   hqviews1 - ( ... )
        //   → Nochmalige Umkehrung, um den finalen Index im 0..hqviews-1 Bereich zu erhalten.
        //
        // Gesamteffekt:
        // Nachdem mtmp den ursprünglichen View + vertikalen Feinversatz in den großen
        // 35-View-Raum "expandiert" hat, wird hier der korrekte "feine" View-Index
        // zurückgewonnen und nochmal gespiegelt.
        //
        // Das Ergebnis ist ein View-Index zwischen 0 und 34, der die HQ-Verteilung
        // mit vertikaler Feinheit enthält.
        iwert = hqviews1 - (mtmp - ((mtmp / hqviews) * hqviews));

        // Always add mstart here (even in redblackTest / F5 mode).
        // This ensures that in HQ mode the red/black pattern shifts according to
        // the full 35-view HQ logic, exactly like the normal mosaic view.
        iwert += ivec3(mstart);
        //
        //    Wichtig: mstart kommt NACH der teuren HQ-Transformation,
        //    aber VOR dem finalen posmod(hqviews). Das ist die korrekte und effiziente Stelle.

        iwert = ivec3(
                      posmod(iwert.r, hqviews),
                      posmod(iwert.g, hqviews),
                      posmod(iwert.b, hqviews)
                      ) ;
    } else {
        // Native mode: mstart shifts the logical view origin (0-6)
        iwert += ivec3(mstart);

        iwert = ivec3(
                      posmod(iwert.r, safeViews),
                      posmod(iwert.g, safeViews),
                      posmod(iwert.b, safeViews)
                      ) ;
    }

    // === View Mapping für Mosaic Sampling ===
    int tiles = max(mosaicCols * mosaicRows, 1);
    if (textureLayout == 1) tiles = 2;
    else if (textureLayout == 2) tiles = 2;

    int mosaicViewR, mosaicViewG, mosaicViewB;

    if (hq == 1) {
        // HQ Mode: 35 virtuelle Views → gleichmäßig auf 16 (oder n) Source Views verteilen
        int virtualCount = int(wn) * safeViews;
        mosaicViewR = getDistributedView(iwert.r, virtualCount, tiles);
        mosaicViewG = getDistributedView(iwert.g, virtualCount, tiles);
        mosaicViewB = getDistributedView(iwert.b, virtualCount, tiles);
    } else {
        // Native Mode: direkte Zuordnung
        // viewstart erlaubt das Verschieben, welcher Source-View (aus dem Mosaik)
        // bei logischem View 0 erscheint. Wird mit Shift+F6 / Shift+F7 gesteuert.
        mosaicViewR = posmod(iwert.r + viewstart, tiles);
        mosaicViewG = posmod(iwert.g + viewstart, tiles);
        mosaicViewB = posmod(iwert.b + viewstart, tiles);
    }

    if (debugMode == 1) {
        // Im Debug-Modus zeigen wir weiterhin die "virtuellen" iwert-Werte (0-34 bei HQ)
        FragColor = vec4(
            float(iwert.r) / 255.0,
            float(iwert.g) / 255.0,
            float(iwert.b) / 255.0,
            1.0
        );
    } else if (redblackTest != 0) {
        // === F5 RED/BLACK CALIBRATION MODE ===
        // Pure geometric test pattern.
        // This must ALWAYS run over the full current output resolution.
        // It is pure shader arithmetic and does not depend on any input texture size.
        //
        // We deliberately re-compute the view indices here using the current iResolution
        // so that the pattern always fills the entire current window, even after resizes.
        // This matches the expectation for a calibration pattern.

        int safeViews = max(views, 1);
        float safeWn  = max(wn, 1.0);

        ivec2 secpos = ivec2(gl_FragCoord.xy);
        int yt = secpos.y;

        if (left == 0) {
            int height = int(max(iResolution.y, 1.0));
            yt = (height - 1) - secpos.y;
        }

        // === Mathematically correct physical coordinate calculation ===
        // Instead of computing local sr and then adding a delta to mstart,
        // we compute the phase directly from physical screen coordinates.
        // This is the clean and exact solution for a geometric test pattern.
        //
        // phys_x / phys_y = where this pixel actually sits on the monitor
        // (independent of where the GLFW window currently is).
        float phys_x = gl_FragCoord.x + float(screenOffsetX);

        // Physical Y calculation using absolute screen coordinates.
        // The negative sign is required because:
        // - glfwGetWindowPos returns Y increasing downward (top of screen = 0)
        // - After the internal lenticular Y flip logic (left flag), adding
        //   screenOffsetY directly would go in the wrong direction.
        // This sign was determined during calibration on the actual hardware.
        float phys_y = float(yt) - float(screenOffsetY);

        float phys_int_part = floor(phys_y * wz / safeWn);

        float base_this = phys_x * 3.0 + phys_int_part;

        ivec3 sr_this = ivec3(base_this, base_this + 1.0, base_this + 2.0);
        ivec3 test_iwert = ivec3(
            posmod(sr_this.x, safeViews),
            posmod(sr_this.y, safeViews),
            posmod(sr_this.z, safeViews)
        );

        // Only the calibrated mstart (F6/F7) + fine tweaks.
        // The window position compensation is already fully handled
        // by using physical coordinates above.
        int effectiveMstart = mstart + screenFineX + screenFineY;
        test_iwert += ivec3(effectiveMstart);
        test_iwert = ivec3(
            posmod(test_iwert.r, safeViews),
            posmod(test_iwert.g, safeViews),
            posmod(test_iwert.b, safeViews)
        );

        // Pure red for the red subpixel if its view is 0, everything else black.
        // This must always fill the current full output area.
        vec3 col = vec3(0.0);
        if (test_iwert.r == 0) col.r = 1.0;

        FragColor = vec4(col, 1.0);
    } else {
        // === REAL MOSAIC VIEW SYNTHESIS ===
        vec3 col;
        col.r = texture(mosaicTexture, getViewUV(mosaicViewR)).r;
        col.g = texture(mosaicTexture, getViewUV(mosaicViewG)).g;
        col.b = texture(mosaicTexture, getViewUV(mosaicViewB)).b;

        FragColor = vec4(col, 1.0);
    }
}
