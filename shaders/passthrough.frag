#version 330 core
// ---------------------------------------------------------------------------
// passthrough.frag – Phase 1: direktes Durchreichen des Video-Frames
//
// Phase 2+: dieser Shader wird durch lenticular_map.frag ersetzt, der:
//   - die Lentikular-Map-Textur (lenticularMap) auswertet
//   - das Tracking-Offset (uniform float trackOffset) berücksichtigt
//   - aus dem Multi-View-Video-Frame den richtigen View-Ausschnitt sampelt
// ---------------------------------------------------------------------------

in  vec2  TexCoord;
out vec4  FragColor;

uniform sampler2D videoTex;  // Das gerenderte Video-Frame von libmpv (FBO-Textur)

void main()
{
    FragColor = texture(videoTex, TexCoord);
}
