/* aa_procs.c - see aa_procs.h. */
#ifdef QNX_TARGET
#include "qnxmini.h"
/* the unit's libc has both; qnxmini.h does not declare them */
struct process_time { unsigned seconds; int nanoseconds; };
int clock_getcpuclockid(int pid, int *clock_id);
int clock_gettime(int clock_id, struct process_time *time);
#else
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#endif
#include "aa_procs.h"

static const char PLUGINS[] = "/Plugins/", ENGINE[] = "/browser-wk/";

/* the app a program belongs to, by its path; 0 for a program of the unit */
static int app_of(const char *path, char *app, size_t n) {
    if (strstr(path, ENGINE)) return snprintf(app, n, "Browser") > 0;
    const char *folder = strstr(path, PLUGINS);
    if (!folder) return 0;
    folder += sizeof PLUGINS - 1;
    const char *end = strchr(folder, '/');
    if (!end || end == folder || (size_t)(end - folder) >= n) return 0;
    snprintf(app, n, "%.*s", (int)(end - folder), folder);
    return 1;
}

/* "564K", "8M" -> KB */
static long size_kb(const char *text) {
    char *unit;
    long value = strtol(text, &unit, 10);
    return *unit == 'M' ? value * 1024 : *unit == 'K' ? value : value / 1024;
}

/* the app's entry, made in its place by name when it is new; 0 when the list is full */
static AaProc *entry(AaProcs *list, const char *app) {
    int at = 0;
    while (at < list->n && strcmp(list->p[at].app, app) < 0) at++;
    if (at < list->n && !strcmp(list->p[at].app, app)) return &list->p[at];
    if (list->n >= AA_PROC_APPS) return 0;
    memmove(&list->p[at + 1], &list->p[at], (size_t)(list->n - at) * sizeof list->p[0]);
    list->n++;
    AaProc *made = &list->p[at];
    memset(made, 0, sizeof *made);
    snprintf(made->app, sizeof made->app, "%s", app);
    made->cpu_ms = made->percent = -1;
    return made;
}

/* A line that is not "<pid>|<path>|<size>|" (the heading, pidin's own complaints) is passed over. */
void aa_procs_parse(AaProcs *list, const char *text) {
    memset(list, 0, sizeof *list);
    for (const char *line = text; line && *line; line = strchr(line, '\n') ? strchr(line, '\n') + 1 : 0) {
        char copy[300], app[33], *path, *size;
        size_t len = strcspn(line, "\n");
        if (len >= sizeof copy) continue;
        memcpy(copy, line, len);
        copy[len] = 0;
        int pid = (int)strtol(copy, &path, 10);
        if (pid <= 1 || *path != '|' || !(size = strchr(path + 1, '|'))) continue;
        *path = '/';                                 /* pidin leaves the first slash of a path out */
        *size++ = 0;
        AaProc *p = app_of(path, app, sizeof app) ? entry(list, app) : 0;
        if (!p || p->npid >= AA_PROC_PIDS) continue;
        p->pid[p->npid++] = pid;
        p->kb += size_kb(size);
    }
}

/* the CPU time process pid used so far, in ms; -1 when it is gone (and always on the host) */
static long cpu_ms(int pid) {
#ifdef QNX_TARGET
    int clock_id;
    struct process_time t;
    if (clock_getcpuclockid(pid, &clock_id) || clock_gettime(clock_id, &t)) return -1;
    return (long)t.seconds * 1000 + t.nanoseconds / 1000000;
#else
    (void)pid;
    return -1;
#endif
}

void aa_procs_clocks(AaProcs *list, long at_ms) {
    list->at_ms = at_ms;
    for (int i = 0; i < list->n; i++) {
        AaProc *p = &list->p[i];
        p->cpu_ms = 0;
        for (int k = 0; k < p->npid; k++) {
            long ms = cpu_ms(p->pid[k]);
            if (ms >= 0) p->cpu_ms += ms;
        }
    }
}

const AaProc *aa_procs_find(const AaProcs *list, const char *app) {
    for (int i = 0; i < list->n; i++)
        if (!strcmp(list->p[i].app, app)) return &list->p[i];
    return 0;
}

/* Two readings give the load; an app whose processes changed between them has no load yet. */
void aa_procs_usage(AaProcs *list, const AaProcs *before) {
    long passed = list->at_ms - before->at_ms;
    for (int i = 0; i < list->n; i++) {
        AaProc *p = &list->p[i];
        const AaProc *old = aa_procs_find(before, p->app);
        p->percent = -1;
        if (!old || passed <= 0 || old->npid != p->npid || memcmp(old->pid, p->pid, sizeof p->pid)) continue;
        if (p->cpu_ms >= old->cpu_ms && old->cpu_ms >= 0)
            p->percent = (int)(((p->cpu_ms - old->cpu_ms) * 100 + passed / 2) / passed);
    }
}

void aa_procs_lines(const AaProcs *list, char *out, size_t n) {
    size_t k = 0;
    out[0] = 0;
    for (int i = 0; i < list->n && k + 64 < n; i++)
        k += (size_t)snprintf(out + k, n - k, "%s\t%ld\t%d\n", list->p[i].app, list->p[i].kb, list->p[i].percent);
}

int aa_procs_free_mb(const char *text) {
    const char *found = strstr(text, "FreeMem:");
    return found ? (int)strtol(found + 8, 0, 10) : -1;
}
