#version 330 core
// ---------------------------------------------------------------------------
// lenticular.frag – Subpixel-genaues Lentikular-Rendering
//
// Tile-Mapping: direkt nach Referenz-Shader (view N → tile N, kein Reverse).
// Lentikular-Formel: identisch mit Referenz-Shader (Subpixel-Level).
// ---------------------------------------------------------------------------
out vec4 FragColor;
in  vec2 TexCoord;

uniform sampler2D videoTex;

// Lentikular-Parameter
uniform int  u_numViews;
uniform int  u_wz;
uniform int  u_wn;
uniform int  u_flipAngle;
uniform int  u_mstart;
uniform vec2 u_displaySize;
uniform vec2 u_calibSize;
uniform int  u_heightAdjust;

// Mosaic-Konfiguration
uniform int  u_mosaicCols;
uniform int  u_mosaicRows;
uniform int  u_mosaicReverse;

// ---------------------------------------------------------------------------
// Positives Modulo
// ---------------------------------------------------------------------------
int posmod(int a, int b) {
    if (b == 0) return 0;
    int r = a % b;
    return (r < 0) ? (r + abs(b)) : r;
}

vec2 mosaicContentUV() {
    vec2 cur = max(u_displaySize, vec2(1.0));
    vec2 cal = max(u_calibSize, vec2(1.0));
    int h  = int(cur.y);
    int yt = int(gl_FragCoord.y);
    if (u_flipAngle == 1) {
        yt = (h - 1) - int(gl_FragCoord.y);
    }

    float uv_x = gl_FragCoord.x / cur.x;

    float uv_y;
    if (u_flipAngle == 0) {
        float sync_y = float(yt) + float(u_heightAdjust);
        float lo  = float(u_heightAdjust);
        float hi  = cal.y - 1.0;
        float span = max(hi - lo, 1.0);
        uv_y = (sync_y - lo) / span;
    } else {
        uv_y = float(yt) / max(cur.y - 1.0, 1.0);
    }

    return vec2(uv_x, clamp(uv_y, 0.0, 1.0));
}

// ---------------------------------------------------------------------------
// Tile-UV berechnen
// ---------------------------------------------------------------------------
vec2 getViewUV(int view)
{
    int cols  = max(u_mosaicCols, 1);
    int rows  = max(u_mosaicRows, 1);
    int tiles = max(cols * rows, 1);

    int tileIndex = posmod(view, tiles);
    int col, row;
    if (u_mosaicReverse != 0) {
        col = (cols - 1) - (tileIndex % cols);
        row = (rows - 1) - (tileIndex / cols);
    } else {
        col = tileIndex % cols;
        row = tileIndex / cols;
    }

    vec2 grid = vec2(float(cols), float(rows));
    return (TexCoord + vec2(float(col), float(row))) / grid;
}

// ---------------------------------------------------------------------------
// main
// ---------------------------------------------------------------------------
void main()
{
    int safeViews = max(u_numViews, 1);
    float safeWn  = float(max(u_wn, 1));
    float wz_f    = float(u_wz);

    ivec2 secpos = ivec2(gl_FragCoord.xy);

    int yt = secpos.y;
    if (u_flipAngle == 1) {
        int height = int(max(u_displaySize.y, 1.0));
        yt = (height - 1) - secpos.y;
    }

    float zwischen_yt = float(yt) * wz_f;
    int sr = (secpos.x * 3) + int(zwischen_yt / safeWn);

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

    // Subpixel-genaues Sampling: R/G/B je aus eigenem View-Tile
    vec3 col;
    col.r = texture(videoTex, getViewUV(iwert.r)).r;
    col.g = texture(videoTex, getViewUV(iwert.g)).g;
    col.b = texture(videoTex, getViewUV(iwert.b)).b;

    FragColor = vec4(col, 1.0);
}
