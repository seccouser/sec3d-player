#version 330 core
// ---------------------------------------------------------------------------
// mosaic_split.frag – Mosaik/Tri5/Tri8: eine View fullscreen anzeigen
// ---------------------------------------------------------------------------
in  vec2 TexCoord;
out vec4 FragColor;

uniform sampler2D videoTex;
uniform int       u_viewIndex;
uniform int       u_mosaicCols;
uniform int       u_mosaicRows;
uniform int       u_mosaicReverse;

int posmod(int a, int b) {
    if (b == 0) return 0;
    int r = a % b;
    return (r < 0) ? (r + abs(b)) : r;
}

vec2 getViewUV(int view)
{
    int cols  = max(u_mosaicCols, 1);
    int rows  = max(u_mosaicRows, 1);
    int tiles = max(cols * rows, 1);

    int tileIndex = posmod(view, tiles);

    int col, row;
    if (u_mosaicReverse != 0) {
        // rmosaic: Tile 0 = unten-rechts
        col = (cols - 1) - (tileIndex % cols);
        row = tileIndex / cols;
    } else {
        // Standard: Tile 0 = oben-links
        col = tileIndex % cols;
        row = (rows - 1) - (tileIndex / cols);
    }

    vec2 grid = vec2(float(cols), float(rows));
    return (TexCoord + vec2(float(col), float(row))) / grid;
}

void main()
{
    FragColor = texture(videoTex, getViewUV(u_viewIndex));
}
