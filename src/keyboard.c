/* keyboard.c - keyboard-qnx, the USB keyboard reader of App Installer: sends keys to the plugin (NBT-143).
 *
 *   keyboard-qnx PARENT_PID        started by speller_keys.hpp while a stock text field is on screen
 *
 * A process of its own, because the USB library may block or fail and must not take the HMI with it. Standard output
 * is a pipe to the plugin: one record per key (speller_key.h). Standard error is a log that says only that a keyboard
 * came or went, never what was typed. Ends when the plugin stops it, or when the HMI is gone.
 */
#include "nbte_keyboard.h"
#include "qnxmini.h"
#include "speller_key.h"

static pid_t g_parent;

static void on_key(void *context, const struct nbte_key *key)
{
    char record[SPELLER_KEY_SIZE];
    (void)context;
    if (speller_key(key, record) && write(1, record, sizeof record) != sizeof record)
        _exit(1);                   /* nobody reads any more */
}

static int parent_gone(void)
{
    return kill(g_parent, 0) != 0;
}

static void say(const char *line)
{
    write(2, line, strlen(line));
    write(2, "\n", 1);
}

int main(int argc, char **argv)
{
    const char *error;
    g_parent = argc > 1 ? (pid_t)strtol(argv[1], 0, 10) : 0;
    if (g_parent <= 1) {
        say("usage: keyboard-qnx PARENT_PID");
        return 64;
    }
    error = nbte_keyboard_run(on_key, 0, parent_gone, say);
    if (error)
        say(error);
    return error ? 1 : 0;
}
