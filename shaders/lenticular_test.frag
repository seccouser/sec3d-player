#version 330 core
// ---------------------------------------------------------------------------
// lenticular_test.frag – F5 Rot/Schwarz-Kalibration (Referenz redblackTest)
//
// Nur R-Subpixel bei logischem View 0 → rot, alles andere schwarz.
// Kein Mosaic, kein Vollbild-Rot – feines Streifenmuster zur Phasenjustage.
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
uniform int   u_screenFineX;
uniform int   u_screenFineY;

int posmod(int a, int b) {
    if (b == 0) return 0;
    int r = a % b;
    return (r < 0) ? (r + abs(b)) : r;
}

void main()
{
    int safeViews = max(u_numViews, 1);
    float safeWn  = max(u_wn, 1.0);
    float wz_f    = u_wz;

    int height = int(max(u_displaySize.y, 1.0));
    int yt     = int(gl_FragCoord.y);
    if (u_flipAngle == 1) {
        yt = (height - 1) - int(gl_FragCoord.y);
    }

    float phys_x = gl_FragCoord.x + float(u_screenOffsetX);
    float phys_y = float(yt) - float(u_screenOffsetY);
    float phys_int_part = floor(phys_y * wz_f / safeWn);

    float base_this = phys_x * 3.0 + phys_int_part;
    ivec3 sr_this = ivec3(int(base_this), int(base_this) + 1, int(base_this) + 2);
    ivec3 iwert  = ivec3(
        posmod(sr_this.x, safeViews),
        posmod(sr_this.y, safeViews),
        posmod(sr_this.z, safeViews)
    );

    int effectiveMstart = u_mstart + u_screenFineX + u_screenFineY;
    iwert += ivec3(effectiveMstart);
    iwert = ivec3(
        posmod(iwert.r, safeViews),
        posmod(iwert.g, safeViews),
        posmod(iwert.b, safeViews)
    );

    vec3 col = vec3(0.0);
    if (iwert.r == 0) col.r = 1.0;
    FragColor = vec4(col, 1.0);
}
