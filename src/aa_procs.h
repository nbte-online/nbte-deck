/* aa_procs.h - which of the owner's apps run on the head unit now, their memory and CPU time (T58, NBT-54).
 *
 * The list comes from the unit's own tool: pidin -F "%a|%n|%d|" prints "<pid>|<path>|<data size>|" a line. Only the
 * programs in an app's folder (.../Plugins/<App>/...) and the browser engine's folder are kept, summed per app: the
 * stock programs never appear, so nothing here can stop one. The CPU time is each process's own clock.
 *
 *   aa_procs_parse(&now, text);  aa_procs_clocks(&now, now_ms());  aa_procs_usage(&now, &before);
 *
 * No drawing and no I/O but the clock read, so the host test feeds it the text of a real unit.
 */
#ifndef AA_PROCS_H
#define AA_PROCS_H

#include <stddef.h>

enum { AA_PROC_APPS = 24, AA_PROC_PIDS = 8 };

typedef struct {
    char app[33];                 /* the app's folder in Plugins */
    int pid[AA_PROC_PIDS], npid;
    long kb;                      /* the data of all its processes */
    long cpu_ms;                  /* the CPU time they used so far, -1 = not known */
    int percent;                  /* of one core since the reading before, -1 = no reading before */
} AaProc;

typedef struct {
    AaProc p[AA_PROC_APPS];       /* by app name, so the rows stay in place */
    int n;
    long at_ms;                   /* when the clocks were read */
} AaProcs;

void aa_procs_parse(AaProcs *list, const char *text);
void aa_procs_clocks(AaProcs *list, long at_ms);
void aa_procs_usage(AaProcs *list, const AaProcs *before);
const AaProc *aa_procs_find(const AaProcs *list, const char *app);
/* "<app> TAB <KB> TAB <percent>" lines for aa_ctl_running */
void aa_procs_lines(const AaProcs *list, char *out, size_t n);
/* the "FreeMem:668Mb/2048Mb" of "pidin info" in MB, -1 when it is not there */
int aa_procs_free_mb(const char *text);

#endif
