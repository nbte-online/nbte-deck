/* aa_version.h - "is the catalog's version newer than the installed one" for the app screens (aa_ui.c, aa_ctl.c).
 *
 * Versions are dotted numbers with an optional "-suffix" (1.6.2, 0.2.0-alpha.1). The numbers compare as numbers; with
 * equal numbers a version without a suffix is the newer one (0.2.0 > 0.2.0-alpha.1), two suffixes compare as text.
 * Why not strcmp: a build newer than the catalog (a developer's unit, a release not yet listed) must not be offered
 * an "Update" back to the older catalog version.
 */
#ifndef AA_VERSION_H
#define AA_VERSION_H

static inline long aa_version_part(const char **s) {
    long v = 0;
    while (**s >= '0' && **s <= '9') v = v * 10 + (*(*s)++ - '0');
    if (**s == '.') (*s)++;
    return v;
}

/* 1 when LATEST is a newer version than HAVE; 0 when equal, older or LATEST is empty */
static inline int aa_version_newer(const char *latest, const char *have) {
    if (!latest || !latest[0]) return 0;
    if (!have || !have[0] || have[0] == '-') return 1;
    const char *a = latest, *b = have;
    while ((*a >= '0' && *a <= '9') || (*b >= '0' && *b <= '9')) {
        long x = aa_version_part(&a), y = aa_version_part(&b);
        if (x != y) return x > y;
    }
    if (*a == '-' && *b != '-') return 0;          /* a pre-release of the same numbers is older */
    if (*a != '-' && *b == '-') return 1;
    for (; *a && *a == *b; a++, b++) {}
    return (unsigned char)*a > (unsigned char)*b;
}

#endif
