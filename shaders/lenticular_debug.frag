#version 330 core
// ---------------------------------------------------------------------------
// lenticular_debug.frag – View-Index Diagnose
//
// Zeigt die berechneten View-Indizes als FARBEN (kein Mosaic-Sampling!):
//   View 0 → ROT        (1.0, 0.0, 0.0)
//   View 1 → GRÜN       (0.0, 1.0, 0.0)
//   View 2 → BLAU       (0.0, 0.0, 1.0)
//   View 3 → GELB       (1.0, 1.0, 0.0)
//   View 4 → CYAN       (0.0, 1.0, 1.0)   ← MUSS bei 7 Views auftauchen!
//   View 5 → MAGENTA    (1.0, 0.0, 1.0)
//   View 6 → WEISS      (1.0, 1.0, 1.0)
//   View 7 → ORANGE     (1.0, 0.5, 0.0)   ← DARF bei numViews=7 NIE erscheinen!
//   View 8+ → DUNKELGRAU
//
// VERWENDUNG:
//   ./sec3d-player --testshader --frag shaders/lenticular_debug.frag \
//                  --views 7 --wn 5 --wz 4
//
//   → Vor dem Display bewegen: alle 7 Farben (0=ROT bis 6=WEISS) sollen sichtbar sein.
//   → Wenn ORANGE (View 7) erscheint: u_numViews kommt als 8 an → Uniform-Bug!
//   → Wenn CYAN (View 4) NICHT erscheint: Formel-Bug.
//
// Das obere Drittel zeigt die R-Subpixel-Zuordnung (View aus dem R-Kanal).
// Das mittlere Drittel zeigt den G-Subpixel.
// Das untere Drittel zeigt den B-Subpixel.
// ---------------------------------------------------------------------------
out vec4 FragColor;
in  vec2 TexCoord;

uniform int  u_numViews;
uniform int  u_wz;
uniform int  u_wn;
uniform int  u_flipAngle;
uniform int  u_mstart;
uniform vec2 u_displaySize;

int posmod(int a, int b) {
    if (b == 0) return 0;
    int r = a % b;
    return (r < 0) ? (r + abs(b)) : r;
}

vec3 viewColor(int v) {
    if (v == 0) return vec3(1.0, 0.0, 0.0);   // ROT
    if (v == 1) return vec3(0.0, 1.0, 0.0);   // GRÜN
    if (v == 2) return vec3(0.0, 0.0, 1.0);   // BLAU
    if (v == 3) return vec3(1.0, 1.0, 0.0);   // GELB
    if (v == 4) return vec3(0.0, 1.0, 1.0);   // CYAN  ← muss da sein!
    if (v == 5) return vec3(1.0, 0.0, 1.0);   // MAGENTA
    if (v == 6) return vec3(1.0, 1.0, 1.0);   // WEISS
    if (v == 7) return vec3(1.0, 0.5, 0.0);   // ORANGE ← Alarm-Farbe!
    return vec3(0.15, 0.15, 0.15);             // >7: Dunkelgrau
}

void main()
{
    int safeViews = max(u_numViews, 1);
    float safeWn  = float(max(u_wn, 1));
    float wz_f    = float(u_wz);

    ivec2 px     = ivec2(gl_FragCoord.xy);
    int   height = int(max(u_displaySize.y, 1.0));

    int yt = px.y;
    if (u_flipAngle == 1) {
        yt = (height - 1) - px.y;
    }

    float zwischen_yt = float(yt) * wz_f;
    int sr = (px.x * 3) + int(zwischen_yt / safeWn);

    ivec3 secrgb = ivec3(sr, sr + 1, sr + 2);
    ivec3 iwert  = ivec3(
        posmod(secrgb.x, safeViews),
        posmod(secrgb.y, safeViews),
        posmod(secrgb.z, safeViews)
    );
    iwert += ivec3(u_mstart);
    iwert  = ivec3(
        posmod(iwert.x, safeViews),
        posmod(iwert.y, safeViews),
        posmod(iwert.z, safeViews)
    );

    // Bild in 3 horizontale Streifen aufteilen:
    //   Oben  (y > 2/3): R-Subpixel-View-Farbe
    //   Mitte (1/3..2/3): G-Subpixel-View-Farbe
    //   Unten (y < 1/3): B-Subpixel-View-Farbe
    vec3 col;
    if (px.y >= height * 2 / 3) {
        col = viewColor(iwert.r);
    } else if (px.y >= height / 3) {
        col = viewColor(iwert.g);
    } else {
        col = viewColor(iwert.b);
    }

    FragColor = vec4(col, 1.0);
}
