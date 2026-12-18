/* addapps_preview.c - host tool: draws the "Add apps" screen from a model file into a PNG (design review, tests).
 *   addapps_preview MODEL.txt OUT.png [FONT.ttf] [WIDTH HEIGHT]   (no font: the built-in bitmap font)
 *   AA_LANG=ru: the texts in Russian */
#include <stdio.h>
#include <stdlib.h>
#include "aa_ui.h"
#include "aa_lang.h"

static unsigned char *slurp(const char *path, long *len) {
    FILE *fp = fopen(path, "rb");
    if (!fp) return NULL;
    fseek(fp, 0, SEEK_END);
    *len = ftell(fp);
    fseek(fp, 0, SEEK_SET);
    unsigned char *b = malloc((size_t)*len + 1);
    if (fread(b, 1, (size_t)*len, fp) != (size_t)*len) { fclose(fp); free(b); return NULL; }
    fclose(fp);
    b[*len] = 0;
    return b;
}

int main(int argc, char **argv) {
    if (argc < 3) { fprintf(stderr, "usage: %s MODEL OUT.png [FONT] [W H]\n", argv[0]); return 2; }
    aa_lang_set(getenv("AA_LANG"));
    int w = argc > 5 ? atoi(argv[4]) : 1440, h = argc > 5 ? atoi(argv[5]) : 540;
    long len = 0, flen = 0;
    char *model = (char *)slurp(argv[1], &len);
    if (!model) { perror(argv[1]); return 1; }
    static AaModel m;
    aa_parse(&m, model);
    static NbteFont font;
    NbteFont *fp = NULL;
    unsigned char *fb = argc > 3 && argv[3][0] ? slurp(argv[3], &flen) : NULL;
    static unsigned char cache[1 << 20];
    if (fb && nbte_ttf_init(&font, fb, (uint32_t)flen, cache, sizeof cache) == 0) fp = &font;
    NbteCanvas c;
    unsigned char *px = calloc((size_t)w * h, 4);
    nbte_canvas_init(&c, px, w, h, w * 4);
    aa_draw(&c, fp, &m);
    size_t cap = nbte_png_max_size(w, h), ws = nbte_png_work_size(w);
    unsigned char *out = malloc(cap), *work = malloc(ws);
    size_t n = nbte_png_encode(&c, out, cap, work, ws);
    FILE *o = fopen(argv[2], "wb");
    if (!o || fwrite(out, 1, n, o) != n) { perror(argv[2]); return 1; }
    fclose(o);
    return 0;
}
