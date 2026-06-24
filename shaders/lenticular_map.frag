#version 330 core
// ---------------------------------------------------------------------------
// lenticular_map.frag – Lentikular-Rendering via Lookup-Map (Phase 3)
//
// Die Map-Textur (lenticularMap) codiert pro Display-Pixel und RGB-Subpixel,
// welcher View aus dem Mosaik-Video angezeigt werden soll.
// R/G/B-Kanal = normalisierter View-Index (0..1 → 0..numViews-1).
// ---------------------------------------------------------------------------
out vec4 FragColor;
in  vec2 TexCoord;

uniform sampler2D videoTex;
uniform sampler2D lenticularMap;

uniform int   u_numViews;
uniform int   u_mstart;
uniform int   u_flipAngle;
uniform float u_trackOffset;
uniform vec2  u_displaySize;

uniform int   u_mosaicCols;
uniform int   u_mosaicRows;
uniform int   u_mosaicReverse;

uniform int   u_screenOffsetX;
uniform int   u_screenOffsetY;
uniform int   u_heightAdjust;
uniform vec2  u_calibSize;
uniform vec2  u_mapSize;       // Kalibrierte Map-Auflösung (Monitor-Pixel)

// ---------------------------------------------------------------------------
int posmod(int a, int b) {
    if (b == 0) return 0;
    int r = a % b;
    return (r < 0) ? (r + abs(b)) : r;
}

int decodeView(float channel, int numViews) {
    int nv = max(numViews, 1);
    return clamp(int(floor(channel * float(nv))), 0, nv - 1);
}

vec2 mapLookupCoord() {
    int height = int(max(u_displaySize.y, 1.0));
    int yt     = int(gl_FragCoord.y);
    if (u_flipAngle != 0) {
        yt = (height - 1) - yt;
    }

    float phys_x = gl_FragCoord.x + float(u_screenOffsetX);
    float phys_y = float(yt) - float(u_screenOffsetY);
    if (u_flipAngle == 0) {
        phys_y += float(u_heightAdjust);
    }

    vec2 mapSz = max(u_mapSize, vec2(1.0));
    return vec2((phys_x + 0.5) / mapSz.x, (phys_y + 0.5) / mapSz.y);
}

vec2 mosaicContentUV() {
    vec2 cur = max(u_displaySize, vec2(1.0));
    vec2 cal = max(u_calibSize, vec2(1.0));
    int h  = int(cur.y);
    int yt = int(gl_FragCoord.y);
    if (u_flipAngle != 0) {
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

void main()
{
    int safeViews = max(u_numViews, 1);
    int track     = int(floor(u_trackOffset + 0.5));

    vec4 mapVal = texture(lenticularMap, mapLookupCoord());

    ivec3 iwert = ivec3(
        decodeView(mapVal.r, safeViews),
        decodeView(mapVal.g, safeViews),
        decodeView(mapVal.b, safeViews)
    );

    iwert += ivec3(u_mstart + track);
    iwert  = ivec3(
        posmod(iwert.x, safeViews),
        posmod(iwert.y, safeViews),
        posmod(iwert.z, safeViews)
    );

    vec3 col;
    col.r = texture(videoTex, getViewUV(iwert.r)).r;
    col.g = texture(videoTex, getViewUV(iwert.g)).g;
    col.b = texture(videoTex, getViewUV(iwert.b)).b;

    FragColor = vec4(col, 1.0);
}
