/* Exercise daemon deadlines without sleeping or changing the host clock. */
#define main deck_main
#include "../src/deck.c"
#undef main
#include <assert.h>

int main(void) {
    strcpy(g_data, ".");
    strcpy(g_state, ".");
    assert(write_atomic("incoming.pkg", "abc", 3, 0600) == 0);
    strcpy(g_aa_job, "TestApp");
    g_aa_job_seen = 100;
    g_xfer.active = 1;
    g_xfer.size = 100;
    g_xfer.last_data = 100;
    aa_job_step(150);
    assert(g_aa_job_seen == 100);
    transfer_tick(159);
    assert(g_xfer.active && exists("incoming.pkg"));
    transfer_tick(160);
    assert(!g_xfer.active && !exists("incoming.pkg"));
    write_screen();
    assert(strstr(g_last_screen, "Transfer stopped: no data\nfrom the site. Nothing\nwas changed."));
    aa_job_step(279);
    assert(g_aa_job[0]);
    aa_job_step(280);
    assert(!g_aa_job[0] && strstr(g_aa.error, "No answer"));
    return 0;
}
