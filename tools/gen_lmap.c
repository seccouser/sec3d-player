// ---------------------------------------------------------------------------
// gen_lmap – Lentikular-Map offline erzeugen (ohne OpenGL)
//
// Verwendung:
//   gen_lmap <ausgabe.lmap> <breite> <hoehe> [views] [wn] [wz] [--flip]
// ---------------------------------------------------------------------------
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "map_loader.h"

static void usage(const char *prog)
{
    fprintf(stderr,
        "gen_lmap – Lentikular-Map (.lmap) offline erzeugen\n\n"
        "Verwendung:\n"
        "  %s <ausgabe.lmap> <breite> <hoehe> [views] [wn] [wz] [--flip]\n\n"
        "Standard: views=7 wn=5 wz=4\n\n"
        "Beispiel:\n"
        "  %s maps/display.lmap 3840 2160 7 5 4\n",
        prog, prog);
}

int main(int argc, char *argv[])
{
    if (argc < 4) { usage(argv[0]); return 1; }

    const char *out   = argv[1];
    int width         = atoi(argv[2]);
    int height        = atoi(argv[3]);
    int views         = argc > 4 ? atoi(argv[4]) : 7;
    int wn            = argc > 5 ? atoi(argv[5]) : 5;
    int wz            = argc > 6 ? atoi(argv[6]) : 4;
    int flip          = 0;

    for (int i = 4; i < argc; i++) {
        if (strcmp(argv[i], "--flip") == 0) flip = 1;
    }

    if (width <= 0 || height <= 0) {
        fprintf(stderr, "Ungültige Größe: %dx%d\n", width, height);
        return 1;
    }

    if (!lenticular_map_write_file(out, width, height, views, wn, wz, flip))
        return 1;

    return 0;
}
