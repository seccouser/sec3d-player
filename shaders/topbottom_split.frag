#version 330 core
// ---------------------------------------------------------------------------
// topbottom_split.frag – Top-Bottom: eine View fullscreen anzeigen
// View 0 = obere Hälfte, View 1 = untere Hälfte
// (OpenGL-Texcoord: unten=0, oben=1)
// ---------------------------------------------------------------------------
in  vec2 TexCoord;
out vec4 FragColor;

uniform sampler2D videoTex;
uniform int       u_viewIndex;

void main()
{
    vec2 uv = TexCoord;
    uv.y = uv.y * 0.5 + float(u_viewIndex) * 0.5;
    FragColor = texture(videoTex, uv);
}
