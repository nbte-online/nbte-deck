/* speller_key_host.c - checks which keys of a USB keyboard reach a stock text field, and as what (speller_key.h). */
#include "speller_key.h"

#include <assert.h>
#include <stdio.h>

static struct nbte_key named(const char *name, int ctrl)
{
    struct nbte_key key = {name, "", ctrl, 0, 0};
    return key;
}

static void expect(struct nbte_key key, const char *text)
{
    char record[SPELLER_KEY_SIZE];
    int used = speller_key(&key, record);
    assert(used == (text[0] != 0));
    assert(!strcmp(record, text));
}

int main(void)
{
    struct nbte_key latin = {0, "a", 0, 0, 0}, cyrillic = {0, "\xd1\x97", 0, 0, 0}, copy = {0, "c", 1, 0, 0};
    expect(latin, "a");
    expect(cyrillic, "\xd1\x97");
    expect(copy, "");
    expect(named("space", 0), " ");
    expect(named("enter", 0), "\n");
    expect(named("backspace", 0), "\b");
    expect(named("backspace", 1), "\f");
    expect(named("left", 0), "");
    puts("speller keys ok");
    return 0;
}
