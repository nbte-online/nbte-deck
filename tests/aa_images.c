/* aa_images.c - host tool: writes the site's app icons as <ImageID>.png into a folder, for Deck_ALL_Images.zip
 * (res/make_images.py zips them). ImageID = index in AA_ICONS + 1 (aa_icon_image), each AA_ICON_PX px.
 *   aa_images OUTDIR */
#include <stdio.h>
#include <stdlib.h>
#include "aa_ui.h"

int main(int argc, char **argv) {
    if (argc < 2) { fprintf(stderr, "usage: %s OUTDIR\n", argv[0]); return 2; }
    const int s = AA_ICON_PX;
    static unsigned char px[AA_ICON_PX * AA_ICON_PX * 4];
    size_t cap = nbte_png_max_size(s, s), ws = nbte_png_work_size(s);
    unsigned char *out = malloc(cap), *work = malloc(ws);
    int count = 0;
    for (int image = 1;; image++) {
        NbteCanvas c;
        for (size_t i = 0; i < sizeof px; i++) px[i] = 0;        /* transparent around the rounded corners */
        nbte_canvas_init(&c, px, s, s, s * 4);
        if (!aa_draw_icon_image(&c, 0, 0, s, image)) break;
        size_t n = nbte_png_encode(&c, out, cap, work, ws);
        char path[512];
        snprintf(path, sizeof path, "%s/%d.png", argv[1], image);
        FILE *o = fopen(path, "wb");
        if (!o || fwrite(out, 1, n, o) != n) { perror(path); return 1; }
        fclose(o);
        count++;
    }
    printf("%d icons\n", count);
    return 0;
}
