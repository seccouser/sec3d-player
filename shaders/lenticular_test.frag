#version 330 core
// ---------------------------------------------------------------------------
// lenticular_test.frag – Subpixel-Test (Native + HQ, Referenz-kompatibel)
// ---------------------------------------------------------------------------
out vec4 FragColor;
in  vec2 TexCoord;

uniform int   u_numViews;
uniform float u_wz;
uniform float u_wn;
uniform int   u_flipAngle;
uniform int   u_mstart;
uniform int   u_hq;
uniform vec2  u_displaySize;
uniform int   u_screenOffsetX;
uniform int   u_screenOffsetY;
uniform int   u_heightAdjust;

int posmod(int a, int b) {
    if (b == 0) return 0;
    int r = a % b;
    return (r < 0) ? (r + abs(b)) : r;
}

ivec3 apply_hq_transform(ivec3 iwert, int yt, int safeViews, float safeWn, float wz_f) {
    int iwn = int(safeWn);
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
    return ivec3(
        posmod(iwert.r, hqviews),
        posmod(iwert.g, hqviews),
        posmod(iwert.b, hqviews)
    );
}

void main()
{
    int safeViews = max(u_numViews, 1);
    float safeWn  = float(max(u_wn, 1));
    float wz_f    = float(u_wz);
    int hqviews   = int(safeWn) * safeViews;

    ivec2 px     = ivec2(gl_FragCoord.xy);
    int   height = int(max(u_displaySize.y, 1.0));

    if (px.y >= height / 2) {
        int period = (u_hq != 0) ? max(hqviews, 1) : safeViews;
        int stripe = px.x / max(period / 8, 1);
        if ((stripe % 2) == 0)
            FragColor = vec4(1.0, 0.0, 0.0, 1.0);
        else
            FragColor = vec4(0.0, 0.0, 0.0, 1.0);
        return;
    }

    int yt = px.y;
    if (u_flipAngle == 1) {
        yt = (height - 1) - px.y;
    }

    float phys_x = gl_FragCoord.x + float(u_screenOffsetX);
    float phys_y = float(yt) - float(u_screenOffsetY);
    if (u_flipAngle == 0) {
        phys_y += float(u_heightAdjust);
    }
    float phys_int_part = floor(phys_y * wz_f / safeWn);

    float base_this = phys_x * 3.0 + phys_int_part;
    ivec3 sr_this = ivec3(int(base_this), int(base_this) + 1, int(base_this) + 2);
    ivec3 iwert  = ivec3(
        posmod(sr_this.x, safeViews),
        posmod(sr_this.y, safeViews),
        posmod(sr_this.z, safeViews)
    );

    if (u_hq != 0) {
        iwert = apply_hq_transform(iwert, yt, safeViews, safeWn, wz_f);
    } else {
        iwert += ivec3(u_mstart);
        iwert = ivec3(
            posmod(iwert.r, safeViews),
            posmod(iwert.g, safeViews),
            posmod(iwert.b, safeViews)
        );
    }

    vec4 color = vec4(0.0, 0.0, 0.0, 1.0);
    if (iwert.r == 0) color = vec4(1.0, 0.0, 0.0, 1.0);
    FragColor = color;
}
