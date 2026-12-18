/* aa_lang.h - the Apps and App Installer screens in the head unit's language.
 *
 * The Deck HMI plugin (deck_app.cpp) asks the HMI for its language and writes a short code ("ru", "en", ...) to
 * AA_LANG_PATH. deck-qnx and addapps-qnx read it with aa_lang_load() and pass every English text through aa_tr():
 * the translation when there is one, else the text itself. Format strings ("Downloading %s") are translated whole,
 * so a translation keeps the same conversions in the same order. Only Russian has a table so far.
 */
#ifndef AA_LANG_H
#define AA_LANG_H

#define AA_LANG_PATH "/dev/shmem/nbtdeck/hmi_lang"

/* reads AA_LANG_PATH again (a missing file = English); -> 1 when the language changed */
int aa_lang_load(void);
/* sets the language by code ("ru", "en"; tests and the preview) */
void aa_lang_set(const char *code);
/* the current code: "en" or "ru" */
const char *aa_lang(void);
/* en in the current language; en itself when there is no translation */
const char *aa_tr(const char *en);

#endif
