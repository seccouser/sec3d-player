#version 330 core
// ---------------------------------------------------------------------------
// video.vert – Fullscreen-Quad Vertex Shader
//
// Renders a screen-filling quad.  Used by every post-processing pass.
// Vertex layout:  attrib 0 = position (vec2),  attrib 1 = texcoord (vec2)
// ---------------------------------------------------------------------------

layout(location = 0) in vec2 aPos;
layout(location = 1) in vec2 aTexCoord;

out vec2 TexCoord;

void main()
{
    gl_Position = vec4(aPos, 0.0, 1.0);
    TexCoord    = aTexCoord;
}
