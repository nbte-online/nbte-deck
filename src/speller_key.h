/* speller_key.h - what a key of the USB keyboard means for the stock text field on screen (NBT-143).
 *
 * The reader process (keyboard.c) sends one record per key through its standard output, the plugin (speller_keys.hpp)
 * hands it to nbte_speller.hpp as text. A record always has SPELLER_KEY_SIZE bytes, so the plugin never sees half a
 * character. Host test: tests/speller_key_host.c.
 */
#ifndef SPELLER_KEY_H
#define SPELLER_KEY_H

#include "nbte_keys.h"

#ifdef QNX_TARGET
#include "qnxmini.h"
#else
#include <string.h>
#endif

#define SPELLER_KEY_SIZE 4          /* UTF-8 of the letter or a control character, then zeros: a string */

/* Fills `record`; 1 when the key does something in a text field, 0 when it is to be dropped. */
static inline int speller_key(const struct nbte_key *key, char record[SPELLER_KEY_SIZE])
{
    memset(record, 0, SPELLER_KEY_SIZE);
    if (key->name && !strcmp(key->name, "backspace"))
        record[0] = key->ctrl ? '\f' : '\b';
    else if (key->ctrl || key->alt)
        return 0;                   /* a shortcut, not text */
    else if (!key->name)
        memcpy(record, key->text, SPELLER_KEY_SIZE - 1);
    else if (!strcmp(key->name, "enter"))
        record[0] = '\n';
    else if (!strcmp(key->name, "space"))
        record[0] = ' ';
    return record[0] != 0;
}

#endif
