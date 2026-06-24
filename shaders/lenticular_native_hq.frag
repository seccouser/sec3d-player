#version 330 core
// ---------------------------------------------------------------------------
// lenticular_native_hq.frag – Native + HQ Lentikular (Referenz: native_mit_hq_rendering_3d_test.frag)
//
// u_hq == 0 : Native (7 Views) – F6/F7 = mstart
// u_hq == 1 : HQ (wn×views virtuelle Views, z.B. 35) – feinere Tracking-Schritte
// ---------------------------------------------------------------------------
out vec4 FragColor;
in  vec2 TexCoord;

uniform sampler2D videoTex;
uniform vec2  u_displaySize;

uniform int   u_numViews;
uniform int   u_flipAngle;
uniform float u_wz;
uniform float u_wn;

uniform int   u_hq;           // 0 = native, 1 = HQ
uniform int   u_mstart;
uniform int   u_viewstart;    // Native: Tile-Versatz (Shift+F6/F7)

uniform int   u_mosaicCols;
uniform int   u_mosaicRows;
uniform int   u_mosaicReverse;

uniform int   u_screenOffsetX;
uniform int   u_screenOffsetY;
uniform int   u_screenFineX;
uniform int   u_screenFineY;
uniform int   u_heightAdjust;    // ref_h - cur_h (flip=0: Resize-Kompensation)
uniform vec2  u_calibSize;       // Start-Fenstergröße (Mosaic-UV, unabhängig von TexCoord)
uniform int   u_debugViews;      // 1 = F5 Rot/Schwarz (nur R-Subpixel bei View 0)

int posmod(int a, int b) {
    if (b == 0) return 0;
    int r = a % b;
    return (r < 0) ? (r + abs(b)) : r;
}

int getDistributedView(int virtualView, int virtualCount, int sourceCount) {
    if (sourceCount <= 0) return 0;
    if (virtualCount <= 0) virtualCount = 1;
    float t = (float(virtualView) + 0.5) / float(virtualCount);
    int src = int(floor(t * float(sourceCount)));
    return posmod(src, sourceCount);
}

// Mosaic-Position bei Resize (nur noch für Tests/Map; HQ nutzt TexCoord).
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

vec2 getViewUV(int view) {
    int cols  = max(u_mosaicCols, 1);
    int rows  = max(u_mosaicRows, 1);
    int tiles = max(cols * rows, 1);

    int tileIndex = posmod(view, tiles);

    int col, row;
    if (u_mosaicReverse != 0) {
        col = (cols - 1) - (tileIndex % cols);
        row = (rows - 1) - (tileIndex / cols);
    } else {
        /* Wie referenz/native_mit_hq_rendering_3d_test.frag (kein Zeilen-Flip). */
        col = tileIndex % cols;
        row = tileIndex / cols;
    }

    vec2 grid = vec2(float(cols), float(rows));
    /* Referenz nutzt interpoliertes uv (TexCoord), nicht gl_FragCoord. */
    return (TexCoord + vec2(float(col), float(row))) / grid;
}

void main() {
    int safeViews = max(u_numViews, 1);
    float safeWn  = max(u_wn, 1.0);
    float wz_f    = u_wz;

    int height = int(max(u_displaySize.y, 1.0));
    int yt     = int(gl_FragCoord.y);
    if (u_flipAngle == 1) {
        yt = (height - 1) - int(gl_FragCoord.y);
    }

    /* Phasenberechnung wie referenz/native_mit_hq_rendering_3d_test.frag (normal path). */
    float phys_x = gl_FragCoord.x + float(u_screenOffsetX);
    float phys_y = float(yt) - float(u_screenOffsetY);
    float phys_int_part = floor(phys_y * wz_f / safeWn);

    float base_this = phys_x * 3.0 + phys_int_part;
    ivec3 sr_this = ivec3(int(base_this), int(base_this) + 1, int(base_this) + 2);
    ivec3 iwert_this = ivec3(
        posmod(sr_this.x, safeViews),
        posmod(sr_this.y, safeViews),
        posmod(sr_this.z, safeViews)
    );

    ivec3 iwert = iwert_this;

    if (u_hq != 0) {
        int iwn = int(u_wn);
        int iwz = int(wz_f);
        int hqviews  = iwn * safeViews;
        int hqviews1 = hqviews - 1;
        int hym = (yt - ((yt / iwn) * iwn)) * iwz;

        int hqwert = hym - ((hym / iwn) * iwn);
        hqwert = (iwn - 1) - hqwert;
        if (hqwert < 0) hqwert = -hqwert;

        ivec3 mtmp = ((hqviews1 - iwert) * iwn) + hqwert;
        iwert = hqviews1 - (mtmp - ((mtmp / hqviews) * hqviews));

        iwert += ivec3(u_mstart);
        iwert = ivec3(
            posmod(iwert.r, hqviews),
            posmod(iwert.g, hqviews),
            posmod(iwert.b, hqviews)
        );
    } else {
        iwert += ivec3(u_mstart);
        iwert = ivec3(
            posmod(iwert.r, safeViews),
            posmod(iwert.g, safeViews),
            posmod(iwert.b, safeViews)
        );
    }

    int tiles = max(u_mosaicCols * u_mosaicRows, 1);
    int mosaicViewR, mosaicViewG, mosaicViewB;

    if (u_hq != 0) {
        int virtualCount = int(u_wn) * safeViews;
        mosaicViewR = getDistributedView(iwert.r, virtualCount, tiles);
        mosaicViewG = getDistributedView(iwert.g, virtualCount, tiles);
        mosaicViewB = getDistributedView(iwert.b, virtualCount, tiles);
    } else {
        mosaicViewR = posmod(iwert.r + u_viewstart, tiles);
        mosaicViewG = posmod(iwert.g + u_viewstart, tiles);
        mosaicViewB = posmod(iwert.b + u_viewstart, tiles);
    }

    if (u_debugViews != 0) {
        /* Wie referenz redblackTest: nur R-Subpixel bei View 0 rot, Rest schwarz. */
        vec3 col = vec3(0.0);
        if (iwert.r == 0) col.r = 1.0;
        FragColor = vec4(col, 1.0);
        return;
    }

    vec3 col;
    col.r = texture(videoTex, getViewUV(mosaicViewR)).r;
    col.g = texture(videoTex, getViewUV(mosaicViewG)).g;
    col.b = texture(videoTex, getViewUV(mosaicViewB)).b;

    FragColor = vec4(col, 1.0);
}
