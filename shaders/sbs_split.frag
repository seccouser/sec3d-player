#version 330 core
// ---------------------------------------------------------------------------
// sbs_split.frag – Side-by-Side: eine View fullscreen anzeigen
// View 0 = linke Hälfte, View 1 = rechte Hälfte
// ---------------------------------------------------------------------------
in  vec2 TexCoord;
out vec4 FragColor;

uniform sampler2D videoTex;
uniform int       u_viewIndex;

void main()
{
    vec2 uv = TexCoord;
    uv.x = (uv.x + float(u_viewIndex)) * 0.5;
    FragColor = texture(videoTex, uv);
}
