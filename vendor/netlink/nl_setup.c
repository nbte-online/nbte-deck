/* nl_setup.c - steps of the internet paths and parsers for the tool output; see nl_setup.h. */
#include "qnxmini.h"
#include "nl_setup.h"

static const char *const kKeys[NL_PATH_COUNT] = {"none", "bt-phone", "wifi-client", "esp-usb", "esp-bt", "lte-usb",
                                                "usb-setup", "wifi-stick"};
static const char *const kTitles[NL_PATH_COUNT] = {"No setup", "iPhone via Bluetooth", "iPhone Wi-Fi hotspot",
                                                   "ESP32 via USB", "ESP32 via Bluetooth", "LTE USB modem",
                                                   "iPhone via USB (test)", "USB Wi-Fi stick"};

const char *nl_path_key(int path) { return path > 0 && path < NL_PATH_COUNT ? kKeys[path] : kKeys[0]; }
const char *nl_path_title(int path) { return path > 0 && path < NL_PATH_COUNT ? kTitles[path] : kTitles[0]; }

int nl_path_parse(const char *key) {
    for (int i = 1; key && i < NL_PATH_COUNT; i++)
        if (i != NL_PATH_BT_PHONE && i != NL_PATH_ESP_BT && !strcmp(key, kKeys[i])) return i;
    return NL_PATH_NONE;
}

int nl_path_uses_pan(int path) { return path == NL_PATH_BT_PHONE || path == NL_PATH_ESP_BT; }
int nl_path_needs_hotspot(int path) {
    return path == NL_PATH_WIFI || path == NL_PATH_ESP_USB || path == NL_PATH_STICK;
}

void nl_facts_init(NlFacts *f) {
    memset(f, 0, sizeof *f);
    f->coded = -1;
}

/* ---- plans -------------------------------------------------------------------------------------------------- */
/* Steps are added in order; the first one not done is the current step and decides the action and the hints. */
typedef struct {
    NlPlan *p;
    int found;                  /* the current step has been reached */
} Builder;

/* -> 1 when this step is the current one (the caller then fills action and hints) */
static int step(Builder *b, const char *label, int done) {
    NlPlan *p = b->p;
    if (p->nsteps >= NL_SETUP_MAX_STEPS) return 0;
    int i = p->nsteps++;
    p->label[i] = label;
    if (b->found) { p->state[i] = NL_STEP_TODO; return 0; }
    if (done) { p->state[i] = NL_STEP_OK; return 0; }
    p->state[i] = NL_STEP_NOW;
    p->current = i;
    b->found = 1;
    return 1;
}

static void hints(NlPlan *p, const char *first, const char *second) {
    p->hint[0] = first;
    p->hint[1] = second;
}

static const char *const kWait = "Automatic, please wait...";

static void coding_step(Builder *b, const NlFacts *f, int confirmed, const char *label, int done) {
    NlPlan *p = b->p;
    if (!step(b, label, done)) return;
    if (f->coding_written && f->coding_unsure) {
        hints(p, "The unit did not confirm it.", "Restart it, then look here again");
    } else if (f->coding_written && f->coding_undone) {
        hints(p, "Change undone. Restart the unit:", "hold the volume knob ~30 s");
    } else if (f->coding_written) {
        hints(p, "Coded. Restart the head unit:", "hold the volume knob ~30 s");
    } else if (f->coded < 0) {
        p->action = NL_ACT_READ_CODING;
        if (f->coding_error) {
            hints(p, "Could not read the coding.", "Press Try again");
            p->user = NL_USER_RETRY;
        } else {
            hints(p, "Reading the coding...", 0);
        }
    } else if (f->coded == 1) {                      /* only the Wi-Fi path: its proof is the interface */
        hints(p, "Coded, waiting for the Wi-Fi.", "Nothing in 2 min? Restart again");
    } else {
        p->needs_confirm = 1;
        if (confirmed) {
            p->action = NL_ACT_WRITE_CODING;
            if (f->coding_wait) hints(p, "The unit is still starting.", "Waiting, nothing is written yet");
            else hints(p, "Writing the coding...", "A backup is saved first");
            return;
        }
        p->user = NL_USER_CODING;
        if (f->coding_lost) hints(p, "The unit dropped the change.", "Try once more, else use E-Sys");
        else hints(p, "Needs one coding change.", 0);    /* row 2: why the last try failed, if it did */
    }
}

static void address_step(Builder *b, const NlFacts *f) {
    if (!step(b, "Get an address", f->iface_ip[0] != 0)) return;
    b->p->action = NL_ACT_DHCP;
    hints(b->p, kWait, 0);
}

static void firewall_step(Builder *b, const NlFacts *f) {
    if (!step(b, "Open the firewall", f->firewall_open || f->online)) return;
    b->p->action = NL_ACT_FIREWALL;
    hints(b->p, kWait, 0);
}

static void internet_step(Builder *b, const NlFacts *f, const char *fail1, const char *fail2) {
    if (!step(b, "Check the internet", f->online)) return;
    b->p->action = NL_ACT_CHECK;
    if (f->checked) {
        hints(b->p, fail1, fail2);
        b->p->user = NL_USER_RETRY;
    } else {
        hints(b->p, "Checking the internet...", 0);
    }
}

static void hotspot_step(Builder *b, const NlFacts *f) {
    if (!step(b, "Choose the hotspot", f->hotspot_known)) return;
    hints(b->p, "Turn on the iPhone hotspot,", "choose it, type the password");
    b->p->user = NL_USER_HOTSPOT;
}

static void plan_pan(Builder *b, const NlFacts *f, int confirmed, int esp) {
    coding_step(b, f, confirmed, "Coding: Bluetooth PAN", f->coded == 1 && !f->coding_written);
    if (step(b, esp ? "Connect the ESP32" : "Connect the iPhone", f->iface[0] != 0)) {
        if (esp) hints(b->p, "Power on the ESP32 NBTE-Link,", "pair it in Mobile devices");
        else hints(b->p, "iPhone: Personal Hotspot on,", "then pair in Mobile devices");
    }
    address_step(b, f);
    firewall_step(b, f);
    internet_step(b, f, "No internet over Bluetooth:", esp ? "is the ESP32 online?" : "is mobile data on?");
}

static void plan_wifi(Builder *b, const NlFacts *f, int confirmed) {
    coding_step(b, f, confirmed, "Coding: Wi-Fi client", f->iface[0] != 0);
    hotspot_step(b, f);
    if (step(b, "Join the hotspot", f->joined)) {
        b->p->action = NL_ACT_JOIN;
        hints(b->p, "Joining the iPhone hotspot...", "Wrong password? Enter it again");
        b->p->user = NL_USER_HOTSPOT;
    }
    firewall_step(b, f);                 /* before the address: the stock rules block DHCP too */
    address_step(b, f);
    if (f->join_unsure && f->firewall_open && !f->iface_ip[0]) {
        hints(b->p, "The hotspot does not let us in:", "wrong password, or it is off");
        b->p->user = NL_USER_HOTSPOT;
    }
    internet_step(b, f, "No internet over Wi-Fi:", "is mobile data on?");
}

static void plan_esp_usb(Builder *b, const NlFacts *f) {
    if (step(b, "Plug in the ESP32", f->usb_found)) hints(b->p, "Plug the ESP32 into a car", "USB port");
    if (step(b, "Start the USB network", f->usb_stack)) {
        b->p->action = NL_ACT_USB_STACK;
        hints(b->p, kWait, 0);
    }
    address_step(b, f);
    hotspot_step(b, f);
    if (step(b, "Send it to the ESP32", f->esp_told)) {
        b->p->action = NL_ACT_TELL_ESP;
        hints(b->p, kWait, 0);
    }
    internet_step(b, f, "ESP32 has no internet: is the", "iPhone hotspot on?");
}

/* The hint rows of "Join the hotspot": what stands in the way, by the word of the driver program. */
static void stick_join_hints(NlPlan *p, int word) {
    p->user = NL_USER_HOTSPOT;
    switch (word) {
    case NL_STICK_NOT_FOUND: hints(p, "The hotspot is not seen:", "is it on?"); break;
    case NL_STICK_PASSWORD: hints(p, "Wrong password:", "choose the hotspot again"); break;
    case NL_STICK_SECURITY: hints(p, "Turn on Maximize Compatibility", "in the iPhone hotspot settings"); break;
    case NL_STICK_REFUSED:
    case NL_STICK_SILENT: hints(p, "The hotspot does not answer:", "turn it off and on again"); break;
    default: hints(p, "Joining the hotspot...", 0); break;
    }
}

/* No firewall step: like the ESP32 this is our own network stack, which has no rules. */
static void plan_stick(Builder *b, const NlFacts *f) {
    if (step(b, "Plug in the Wi-Fi stick", f->usb_found))
        hints(b->p, "Plug the stick straight into", "the car's USB port, no hub");
    if (step(b, "Start the stick", f->usb_stack)) {
        b->p->action = NL_ACT_USB_STACK;
        if (f->stick == NL_STICK_FAILED) hints(b->p, "The stick does not start:", "take it out and put it in again");
        else hints(b->p, kWait, 0);
    }
    hotspot_step(b, f);
    if (step(b, "Join the hotspot", f->joined)) stick_join_hints(b->p, f->stick);
    address_step(b, f);
    internet_step(b, f, "No internet over Wi-Fi:", "is mobile data on?");
}

static void plan_lte(Builder *b, const NlFacts *f) {
    if (step(b, "Plug in the LTE stick", f->usb_found)) {
        if (f->usb_present) hints(b->p, "No CDC-ECM HiLink stick.", "Modem mode? Switch to HiLink.");
        else hints(b->p, "No USB device detected.", "Check the stick and USB port.");
    }
    if (step(b, "Bring up ecm0", f->usb_stack)) {
        b->p->action = NL_ACT_USB_STACK;
        hints(b->p, kWait, 0);
    }
    if (step(b, "Open the firewall", f->firewall_open)) {
        b->p->action = NL_ACT_FIREWALL;
        hints(b->p, kWait, 0);
    }
    address_step(b, f);
    internet_step(b, f, "Check the SIM and coverage.", 0);
}

static void plan_iphone(Builder *b, const NlFacts *f) {
    static const char *const labels[] = {
        "Variant A: NCM driver, own stack", "Variant B: main stack (lab only)", "Variant C: ECM driver",
        "Variant D: USB mode switch (lab only)", "Variant E: Own ipheth driver"
    };
    NlPlan *p = b->p;
    if (step(b, "Plug in the iPhone", f->usb_found))
        hints(p, "Unlock, Trust, Hotspot on. CarPlay may take USB.",
              "Settings > General > CarPlay: off for this car");
    for (int i = 0; i < NL_USB_VARIANTS; i++) {
        int active = i == f->usb_variant;
        if (step(b, labels[i], !active || f->online)) {
            p->action = !f->iface[0] ? NL_ACT_USB_STACK : !f->iface_ip[0] ? NL_ACT_DHCP : NL_ACT_CHECK;
            hints(p, !f->iface[0] ? kWait : !f->iface_ip[0] ? "Getting an address..." : "Checking the internet...", 0);
        }
        if (f->usb_failed & (1 << i)) p->state[i + 1] = NL_STEP_FAIL;
        else if (!active) p->state[i + 1] = NL_STEP_TODO;
    }
    if (f->usb_found && f->usb_hold) {
        p->action = NL_ACT_NONE;
        p->user = NL_USER_RETRY;
        hints(p, "The last variant gave no internet.", "Try again starts this one.");
    }
    if (f->usb_failed == NL_USB_ALL_FAILED) {
        p->action = NL_ACT_NONE;
        hints(p, "All variants failed.", "Report in Diag: usb-setup.txt");
    }
}

void nl_setup_plan(int path, const NlFacts *f, int confirmed, NlPlan *p) {
    memset(p, 0, sizeof *p);
    Builder b = {p, 0};
    switch (path) {
    case NL_PATH_USB_SETUP: plan_iphone(&b, f); break;
    case NL_PATH_LTE_USB: plan_lte(&b, f); break;
    case NL_PATH_BT_PHONE: plan_pan(&b, f, confirmed, 0); break;
    case NL_PATH_ESP_BT: plan_pan(&b, f, confirmed, 1); break;
    case NL_PATH_WIFI: plan_wifi(&b, f, confirmed); break;
    case NL_PATH_ESP_USB: plan_esp_usb(&b, f); break;
    case NL_PATH_STICK: plan_stick(&b, f); break;
    default: hints(p, "Choose how the internet comes in", 0); break;     /* row 2: the status */
    }
    if (!b.found) {
        p->current = p->nsteps;
        if (p->nsteps) hints(p, "Kept after a restart.", 0);
    }
}

static const char *user_key(int user) {
    switch (user) {
    case NL_USER_CODING: return "coding";
    case NL_USER_HOTSPOT: return "hotspot";
    case NL_USER_RETRY: return "retry";
    default: return "";
    }
}

int nl_setup_screen(int path, const NlPlan *p, int can_undo, const char *status, char *out, int cap) {
    static const char *const marks[] = {"--", ">>", "ok", "!!"};
    if (!status) status = "";
    int k = snprintf(out, (size_t)cap, "%s\n", nl_path_title(path));
    for (int i = 0; i < NL_SETUP_MAX_STEPS && k < cap; i++) {
        if (i < p->nsteps) k += snprintf(out + k, (size_t)(cap - k), "%s %s\n", marks[p->state[i]], p->label[i]);
        else k += snprintf(out + k, (size_t)(cap - k), "\n");
    }
    if (k < cap) k += snprintf(out + k, (size_t)(cap - k), "%s\n%s\n%s\n", p->hint[0] ? p->hint[0] : "",
                               p->hint[1] ? p->hint[1] : status, status);
    if (k < cap) {
        if (!p->nsteps) k += snprintf(out + k, (size_t)(cap - k), "No path chosen\n");
        else if (p->current >= p->nsteps) k += snprintf(out + k, (size_t)(cap - k), "Done: the internet works\n");
        else k += snprintf(out + k, (size_t)(cap - k), "Step %d/%d: %s\n", p->current + 1, p->nsteps,
                           p->label[p->current]);
    }
    if (k < cap) k += snprintf(out + k, (size_t)(cap - k), "%s\n%s\n", user_key(p->user), can_undo ? "undo" : "");
    return k < cap ? k : cap - 1;
}

/* ---- tool output -------------------------------------------------------------------------------------------- */
static int lower(int c) { return c >= 'A' && c <= 'Z' ? c + 32 : c; }

static int contains_ci(const char *s, const char *word) {
    for (; *s; s++) {
        int i = 0;
        while (word[i] && lower((unsigned char)s[i]) == word[i]) i++;
        if (!word[i]) return 1;
    }
    return 0;
}

static int equals_ci(const char *s, const char *word) {
    while (*s && *word && lower((unsigned char)*s) == *word) { s++; word++; }
    return !*s && !*word;
}

/* 1 on, 0 off, -1 unclear */
static int classify(const char *v) {
    static const char *const off_words[] = {"nicht", "not_", "not ", "inactive", "deaktiv", "disabled", 0};
    static const char *const off_values[] = {"0", "00", "0x0", "0x00", "off", "no", "false", 0};
    static const char *const on_values[] = {"1", "01", "0x1", "0x01", "on", "yes", "true", 0};
    for (int i = 0; off_words[i]; i++) if (contains_ci(v, off_words[i])) return 0;
    for (int i = 0; off_values[i]; i++) if (equals_ci(v, off_values[i])) return 0;
    for (int i = 0; on_values[i]; i++) if (equals_ci(v, on_values[i])) return 1;
    if (contains_ci(v, "aktiv") || contains_ci(v, "active") || contains_ci(v, "enabled") || contains_ci(v, "va_"))
        return 1;
    return -1;
}

static int is_command_echo(const char *line, const char *at) {
    static const char *const cmds[] = {"getc", "setc", "caflist", "dumpc", 0};
    for (int i = 0; cmds[i]; i++) {
        const char *c = strstr(line, cmds[i]);
        if (c && c < at) return 1;
    }
    return 0;
}

/* "  KEY: value" of sysetshellevo's getc block -> value (trimmed) or 0 */
static const char *block_field(char *line, const char *key) {
    while (*line == ' ' || *line == '\t') line++;
    size_t k = strlen(key);
    if (strncmp(line, key, k) || line[k] != ':') return 0;
    char *v = line + k + 1;
    while (*v == ' ' || *v == '\t') v++;
    int n = (int)strlen(v);
    while (n && (v[n - 1] == '\r' || v[n - 1] == ' ' || v[n - 1] == '\t')) v[--n] = 0;
    return v;
}

/* the block of `name` (" NAME: group / FUNC: name / ... / VALUE: x"): -> 1 found, group and value copied */
static int coding_block(const char *text, const char *name, char *group, int gcap, char *value, int vcap) {
    char cur_group[64] = "";
    int in_block = 0;
    for (const char *line = text; line && *line;) {
        const char *end = strchr(line, '\n');
        size_t len = end ? (size_t)(end - line) : strlen(line);
        char buf[256];
        const char *v;
        if (len >= sizeof buf) len = sizeof buf - 1;
        memcpy(buf, line, len);
        buf[len] = 0;
        line = end ? end + 1 : 0;
        if ((v = block_field(buf, "NAME"))) { snprintf(cur_group, sizeof cur_group, "%s", v); in_block = 0; }
        else if ((v = block_field(buf, "FUNC"))) in_block = !strcmp(v, name);
        else if (in_block && (v = block_field(buf, "VALUE")) && *v) {
            if (group) snprintf(group, (size_t)gcap, "%s", cur_group);
            if (value) snprintf(value, (size_t)vcap, "%s", v);
            return 1;
        }
    }
    return 0;
}

int nl_coding_group(const char *text, const char *name, char *group, int cap) {
    char value[64];
    group[0] = 0;
    return coding_block(text, name, group, cap, value, sizeof value) && group[0];
}

int nl_coding_value(const char *text, const char *name, char *raw, int cap) {
    size_t nlen = strlen(name);
    char value[64];
    if (coding_block(text, name, 0, 0, value, sizeof value)) {
        if (raw) snprintf(raw, (size_t)cap, "%s", value);
        return classify(value);
    }
    for (const char *line = text; line && *line;) {
        const char *end = strchr(line, '\n');
        size_t len = end ? (size_t)(end - line) : strlen(line);
        char buf[256];
        if (len >= sizeof buf) len = sizeof buf - 1;
        memcpy(buf, line, len);
        buf[len] = 0;
        line = end ? end + 1 : 0;
        char *at = strstr(buf, name);
        if (!at || is_command_echo(buf, at)) continue;
        if (at > buf && (at[-1] == '_' || (at[-1] >= 'A' && at[-1] <= 'Z'))) continue;    /* another parameter */
        char *v = at + nlen;
        if (*v == '_' || (*v >= 'A' && *v <= 'Z')) continue;
        while (*v == ' ' || *v == '\t') v++;
        if (*v == '=' || *v == ':') v++;
        while (*v == ' ' || *v == '\t' || *v == '"' || *v == '\'') v++;
        int n = (int)strlen(v);
        while (n && (v[n - 1] == '\r' || v[n - 1] == ' ' || v[n - 1] == '\t' || v[n - 1] == '"' || v[n - 1] == '\'')) v[--n] = 0;
        if (!n) continue;
        if (raw) snprintf(raw, (size_t)cap, "%s", v);
        return classify(v);
    }
    if (raw && cap) raw[0] = 0;
    return -1;
}

static int is_sep(int c) {
    return c == ' ' || c == '\t' || c == '\n' || c == '\r' || c == ',' || c == ';' || c == '=' || c == ':' ||
           c == '(' || c == ')' || c == '"' || c == '\'' || c == '<' || c == '>' || c == '[' || c == ']';
}

int nl_coding_on_value(const char *text, const char *name, char *out, int cap) {
    char fallback[48] = "";
    size_t nlen = strlen(name);
    for (const char *s = text; *s;) {
        while (*s && is_sep((unsigned char)*s)) s++;
        const char *start = s;
        while (*s && !is_sep((unsigned char)*s)) s++;
        size_t len = (size_t)(s - start);
        char tok[64];
        if (!len || len >= sizeof tok) continue;
        memcpy(tok, start, len);
        tok[len] = 0;
        if (classify(tok) == 0 || !strcmp(tok, name)) continue;
        char *at = strstr(tok, name);
        if (at && at[nlen] == '.' && at[nlen + 1] && classify(at + nlen + 1) == 1) {   /* caflist GROUP.FUNC.AKTIV */
            snprintf(out, (size_t)cap, "%s", at + nlen + 1);
            return 1;
        }
        if (at && at > tok && at[-1] != '.' && !at[nlen]) {       /* "va_PAN_PROFILE", not "GROUP.PAN_PROFILE" */
            snprintf(out, (size_t)cap, "%s", tok);
            return 1;
        }
        if (!fallback[0] && (equals_ci(tok, "aktiv") || equals_ci(tok, "active")))
            snprintf(fallback, sizeof fallback, "%s", tok);
    }
    if (!fallback[0]) return 0;
    snprintf(out, (size_t)cap, "%s", fallback);
    return 1;
}

int nl_coding_ready(const char *text) {
    static const char key[] = "#STATE:";
    const char *at = strstr(text, key);
    if (!at) return -1;
    at += sizeof key - 1;
    while (*at == ' ' || *at == '\t') at++;
    return !strncmp(at, "FullyOperable", 13);
}

static int change_id(const char *text, const char *key) {
    int id = -1;
    size_t n = strlen(key);
    for (const char *at = text; (at = strstr(at, key));) {
        at += n;
        id = *at >= '0' && *at <= '9' ? (int)strtol(at, 0, 0) : -1;      /* "0x1a#LAST ..." or "INVALID" */
    }
    return id;
}

int nl_coding_pending_id(const char *text) { return change_id(text, "#PENDING CHANGE_ID="); }
int nl_coding_stored_id(const char *text) { return change_id(text, "#LAST STORED CHANGE_ID="); }

int nl_coding_stored(const char *text, int pending, int before) {
    if (strstr(text, "Store will be executed only")) return NL_STORE_REFUSED;
    int last = nl_coding_stored_id(text), now = nl_coding_pending_id(text);
    if (now >= 0) pending = now;
    if (pending < 0 && last < 0) return NL_STORE_UNKNOWN;
    /* both numbers arrive late: the ones of the previous change prove nothing about ours */
    if (last < 0 || last == before) return NL_STORE_LATE;
    return last == pending || pending == before ? NL_STORE_DONE : NL_STORE_LATE;
}

int nl_ifconfig_find(const char *text, const char *prefix, const char *skip, char *name, int ncap, char *ip, int icap) {
    size_t plen = strlen(prefix);
    int found = 0;
    name[0] = ip[0] = 0;
    for (const char *line = text; line && *line;) {
        const char *end = strchr(line, '\n');
        size_t len = end ? (size_t)(end - line) : strlen(line);
        if (line[0] != ' ' && line[0] != '\t' && len) {             /* "pan0: flags=..." starts an interface */
            if (found) break;
            const char *colon = memchr(line, ':', len);
            size_t nl = colon ? (size_t)(colon - line) : 0;
            if (nl && nl < (size_t)ncap && !strncmp(line, prefix, plen)) {
                char cand[32];
                snprintf(cand, sizeof cand, "%.*s", (int)nl, line);
                if (!skip || strcmp(cand, skip)) {
                    snprintf(name, (size_t)ncap, "%s", cand);
                    found = 1;
                }
            }
        } else if (found) {
            const char *in = strstr(line, "inet ");
            if (in && in < line + len && !ip[0]) {
                in += 5;
                int i = 0;
                while (i + 1 < icap && ((in[i] >= '0' && in[i] <= '9') || in[i] == '.')) { ip[i] = in[i]; i++; }
                ip[i] = 0;
                if (!strcmp(ip, "0.0.0.0")) ip[0] = 0;       /* dhcp.client still waits for an address */
            }
        }
        line = end ? end + 1 : 0;
    }
    return found;
}

/* Runs the body once per line of `text`, with the line (cut to the buffer) in `buf`. */
#define FOR_EACH_LINE(text, buf)                                                                                  \
    for (const char *line_ = (text), *end_; line_ && *line_; line_ = end_ ? end_ + 1 : 0)                        \
        if ((end_ = strchr(line_, '\n')), snprintf(buf, sizeof buf, "%.*s",                                      \
                                                   (int)(end_ ? end_ - line_ : (long)strlen(line_)), line_) >= 0)

/* "Key   : 0x02 (...)" -> the number after the colon when the line starts with `key`, else -1 */
static long field(const char *line, const char *key) {
    line += strspn(line, " \t");
    if (strncmp(line, key, strlen(key))) return -1;
    const char *c = strchr(line, ':');
    return c ? strtol(c + 1, 0, 0) : -1;
}

int nl_usb_iphone(const char *text, char *classes, int cap) {
    long vendor = -1, cls = -1, sub = -1;
    int pid = 0, iface = 0, used = 0;
    if (cap > 0) classes[0] = 0;
    while (text && *text) {
        char buf[192];
        const char *end = strchr(text, '\n');
        size_t n = end ? (size_t)(end - text) : strlen(text);
        if (n >= sizeof buf) n = sizeof buf - 1;
        memcpy(buf, text, n);
        buf[n] = 0;
        text = end ? end + 1 : 0;
        const char *s = buf + strspn(buf, " \t");
        if (!strncmp(s, "USB ", 4) || field(s, "Device Address") >= 0) {
            if (pid) break;
            vendor = -1;
        } else if (field(s, "Vendor") >= 0) vendor = field(s, "Vendor");
        else if (!pid && vendor == 0x05ac && field(s, "Product") >= 0x12a0 && field(s, "Product") <= 0x12af)
            pid = (int)field(s, "Product");
        if (!pid) continue;
        if (!strncmp(s, "Interface", 9)) iface = 1;
        if (!iface) continue;
        if (!strncmp(s, "Interface ", 10)) s += 10;
        if (field(s, "Class") >= 0) { cls = field(s, "Class"); sub = -1; }
        else if (contains_ci(s, "subclass") || contains_ci(s, "sub class")) sub = field(s, "");
        else if (field(s, "Protocol") >= 0) {
            long proto = field(s, "Protocol");
            if (cls >= 0 && cls <= 255 && sub >= 0 && sub <= 255 && proto <= 255 && used + 9 < cap)
                used += snprintf(classes + used, (size_t)(cap - used), "%s%02x/%02x/%02x",
                                 used ? " " : "", (unsigned)cls, (unsigned)sub, (unsigned)proto);
            cls = sub = -1;
        }
    }
    return pid;
}

static int is_net_device(long cls, long vendor) { return cls == 0x02 || cls == 0xef || vendor == 0x303a; }

static int is_busy(int bus, int dev, const int *busy, int nbusy) {
    for (int i = 0; i < nbusy; i++) if (busy[i] == NL_USB_ID(bus, dev)) return 1;
    return 0;
}

static int find_usb(const char *text, const int *busy, int nbusy, int *bus, int *dev, int *present) {
    long product = -1;
    int ecm = 0;
    int cur_bus = 0, cur_dev = -1;
    long vendor = -1, cls = -1;
    for (const char *line = text; line;) {
        const char *end = strchr(line, '\n');
        char buf[160];
        size_t len = end ? (size_t)(end - line) : strlen(line);
        if (len >= sizeof buf) len = sizeof buf - 1;
        memcpy(buf, line, len);
        buf[len] = 0;
        line = end ? end + 1 : 0;
        long address = field(buf, "Device Address");
        int new_bus = !strncmp(buf, "USB ", 4);
        if (address < 0 && !new_bus) {
            if (field(buf, "Vendor") >= 0) vendor = field(buf, "Vendor");
            else if (field(buf, "Product") >= 0) product = field(buf, "Product");
            else if (field(buf, "Class") >= 0) cls = field(buf, "Class");
            else if (cls == 2 && (field(buf, "Subclass") == 6 || field(buf, "SubClass") == 6)) ecm = 1;
            if (contains_ci(buf, "cdc-ecm") || contains_ci(buf, "ethernet networking control")) ecm = 1;
            if (line) continue;
        }
        /* The previous device is complete. */
        int hilink = ecm || (vendor == 0x3566 && product == 0x2001) ||
                     (vendor == 0x12d1 && (product == 0x14db || product == 0x155e));
        if (present && cur_dev >= 0 && cls != 9) *present = 1;
        if (cur_dev >= 0 && !is_busy(cur_bus, cur_dev, busy, nbusy) &&
            (present ? hilink : is_net_device(cls, vendor))) {
            *bus = cur_bus;
            *dev = cur_dev;
            return 1;
        }
        ecm = 0;
        product = vendor = cls = -1;
        cur_dev = (int)address;
        if (new_bus) cur_bus = (int)strtol(buf + 4, 0, 10);
    }
    return 0;
}

/* one finished device of nl_usb_list */
static int list_device(char *out, int cap, int used, int bus, int dev, const long id[3]) {
    if (dev < 0 || id[2] == 9 || used >= cap - 1) return used;
    char cls[16] = "";                              /* a device that answers no descriptor has no class line */
    if (id[2] >= 0) snprintf(cls, sizeof cls, " class %02x", (unsigned)(id[2] & 0xff));
    int n = snprintf(out + used, (size_t)(cap - used), "%s%d:%d %04x:%04x%s", used ? ", " : "", bus, dev,
                     (unsigned)(id[0] & 0xffff), (unsigned)(id[1] & 0xffff), cls);
    return used + n < cap ? used + n : cap - 1;
}

void nl_usb_list(const char *text, char *out, int cap) {
    static const char *const names[3] = {"Vendor", "Product", "Class"};
    char buf[160];
    int bus = 0, dev = -1, used = 0;
    long id[3] = {0, 0, -1};
    out[0] = 0;
    FOR_EACH_LINE(text, buf) {
        const char *s = buf + strspn(buf, " \t");
        long address = field(s, "Device Address");
        int new_bus = !strncmp(s, "USB ", 4);
        if (address >= 0 || new_bus) {
            used = list_device(out, cap, used, bus, dev, id);
            dev = (int)address;
            id[0] = id[1] = 0;
            id[2] = -1;
            if (new_bus) bus = (int)strtol(s + 4, 0, 10);
            continue;
        }
        for (int i = 0; i < 3; i++)                 /* the first class is the device's, the later ones interfaces' */
            if (field(s, names[i]) >= 0 && (i < 2 || id[2] < 0)) id[i] = field(s, names[i]);
    }
    used = list_device(out, cap, used, bus, dev, id);
    if (!used) snprintf(out, (size_t)cap, "nothing");
}

int nl_usb_find_net(const char *text, const int *busy, int nbusy, int *bus, int *dev) {
    return find_usb(text, busy, nbusy, bus, dev, 0);
}

int nl_usb_find_lte(const char *text, const int *busy, int nbusy, int *bus, int *dev, int *present) {
    *present = 0;
    return find_usb(text, busy, nbusy, bus, dev, present);
}

/* An LTE stick in the port while another path is chosen. -> 1 a HiLink stick (or any CDC-ECM device that is not
 * an ESP32: Espressif 0x303a, gadget 0x0525), 2 a modem of a known modem maker without CDC-ECM (not in HiLink
 * mode), 0 anything else - a phone on the port for CarPlay must not read as a modem. */
int nl_usb_lte_plugged(const char *text) {
    static const char *const esp[] = {"0x303a", "0x303A", "0x0525"};
    static const char *const modem[] = {"0x12d1", "0x19d2", "0x2c7c", "0x1e0e", "0x05c6", "0x3566"};
    int bus, dev, present = 0;
    for (unsigned i = 0; i < sizeof esp / sizeof esp[0]; i++)
        if (strstr(text, esp[i])) return 0;
    if (nl_usb_find_lte(text, 0, 0, &bus, &dev, &present)) return 1;
    for (unsigned i = 0; i < sizeof modem / sizeof modem[0]; i++)
        if (strstr(text, modem[i])) return 2;
    return 0;
}

int nl_usb_find_serial(const char *text, int *vendor, int *product) {
    long v = -1, pr = -1;
    for (const char *line = text; line;) {
        const char *end = strchr(line, '\n');
        char buf[160];
        size_t len = end ? (size_t)(end - line) : strlen(line);
        if (len >= sizeof buf) len = sizeof buf - 1;
        memcpy(buf, line, len);
        buf[len] = 0;
        line = end ? end + 1 : 0;
        if (field(buf, "Device Address") >= 0 || !strncmp(buf, "USB ", 4)) v = pr = -1;
        else if (field(buf, "Vendor") >= 0) v = field(buf, "Vendor");
        else if (field(buf, "Product") >= 0) pr = field(buf, "Product");
        if (pr >= 0 && (v == 0x10c4 || v == 0x1a86 || v == 0x0403)) {
            *vendor = (int)v;
            *product = (int)pr;
            return 1;
        }
    }
    return 0;
}

static int known_stick(long vendor, long product) {
    static const unsigned short known[][2] = {
        {0x0bda, 0xb812}, {0x0bda, 0xb82c}, {0x0bda, 0x2102}, {0x7392, 0xb822}, {0x7392, 0xc822},
        {0x7392, 0xd822}, {0x7392, 0xe822}, {0x7392, 0xf822}, {0x0bda, 0xb81a}, {0x0b05, 0x1841},
        {0x0b05, 0x184c}, {0x0b05, 0x19aa}, {0x0b05, 0x1870}, {0x0b05, 0x1874}, {0x2001, 0x331e},
        {0x2001, 0x331c}, {0x2001, 0x331f}, {0x13b1, 0x0043}, {0x13b1, 0x0045}, {0x2357, 0x012d},
        {0x2357, 0x0138}, {0x2357, 0x0115}, {0x2357, 0x012e}, {0x2357, 0x0116}, {0x2357, 0x0117},
        {0x0846, 0x9055}, {0x0e66, 0x0025}, {0x04ca, 0x8602}, {0x20f4, 0x808a}, {0x20f4, 0x805a},
        {0x056e, 0x4011}, {0x2c4e, 0x0107}, {0x2c4e, 0x010a}, {0x2001, 0x3322}, {0x0411, 0x03d1},
        {0x0411, 0x03d0},
    };
    for (unsigned i = 0; i < sizeof known / sizeof known[0]; i++)
        if (vendor == known[i][0] && product == known[i][1]) return 1;
    return 0;
}

int nl_usb_find_stick(const char *text, int *vendor, int *product) {
    char buf[160];
    long v = -1, pr = -1;
    FOR_EACH_LINE(text, buf) {
        const char *s = buf + strspn(buf, " \t");
        if (field(s, "Device Address") >= 0 || !strncmp(s, "USB ", 4)) v = pr = -1;
        else if (field(s, "Vendor") >= 0) v = field(s, "Vendor");
        else if (field(s, "Product") >= 0) pr = field(s, "Product");
        if (!known_stick(v, pr)) continue;
        *vendor = (int)v;
        *product = (int)pr;
        return 1;
    }
    return 0;
}

int nl_stick_word(const char *status) {
    static const char *const words[] = {"", "off", "starting", "no-stick", "failed", "choose", "not-found", "joining",
                                        "password", "security", "refused", "silent", "address", "online"};
    size_t n = status ? strcspn(status, " \r\n") : 0;
    for (int i = 1; n && i < (int)(sizeof words / sizeof words[0]); i++)
        if (strlen(words[i]) == n && !strncmp(status, words[i], n)) return i;
    return NL_STICK_NONE;
}

/* One dotted IPv4 address at *text; steps over it and the blanks after it. */
static int take_address(const char **text, char out[16]) {
    size_t n = strspn(*text, "0123456789.");
    int parts = 1;
    if (n < 7 || n > 15) return 0;
    memcpy(out, *text, n);
    out[n] = 0;
    for (const char *s = out; *s; s++) parts += *s == '.';
    *text += n;
    *text += strspn(*text, " \r\n");
    return parts == 4;
}

int nl_stick_lease(const char *text, char ip[16], char gateway[16], char mask[16]) {
    return text && take_address(&text, ip) && take_address(&text, gateway) && take_address(&text, mask) && !*text;
}

int nl_slip_encode(int kind, const unsigned char *in, int n, unsigned char *out, int cap) {
    int k = 0;
    if (cap < 3) return -1;
    out[k++] = 0xC0;
    for (int i = -1; i < n; i++) {
        unsigned char b = i < 0 ? (unsigned char)kind : in[i];
        if (k + 3 > cap) return -1;
        if (b == 0xC0) { out[k++] = 0xDB; out[k++] = 0xDC; }
        else if (b == 0xDB) { out[k++] = 0xDB; out[k++] = 0xDD; }
        else out[k++] = b;
    }
    out[k++] = 0xC0;
    return k;
}

int nl_slip_feed(NlSlip *s, unsigned char b) {
    if (b == 0xC0) {
        int n = s->over ? 0 : s->len;
        s->len = s->esc = s->over = 0;
        return n;
    }
    if (s->esc) {
        s->esc = 0;
        b = b == 0xDC ? 0xC0 : b == 0xDD ? 0xDB : b;
    } else if (b == 0xDB) {
        s->esc = 1;
        return 0;
    }
    if (s->len < (int)sizeof s->buf) s->buf[s->len++] = b;
    else s->over = 1;
    return 0;
}

int nl_packet_whole(const unsigned char *p, int n) {
    int head = n >= 20 ? (p[0] & 15) * 4 : 0;
    if (head < 20 || head > n || p[0] >> 4 != 4 || (p[2] << 8 | p[3]) != n) return 0;
    unsigned sum = 0;
    for (int i = 0; i < head; i += 2) sum += (unsigned)(p[i] << 8 | p[i + 1]);
    while (sum >> 16) sum = (sum & 0xFFFF) + (sum >> 16);
    return sum == 0xFFFF;
}

int nl_esp_reply_check(char *text) {
    size_t n = strlen(text);
    unsigned x = 0;
    while (n && (text[n - 1] == '\n' || text[n - 1] == '\r')) text[--n] = 0;
    if (n < 4 || text[n - 4] != ' ' || text[n - 3] != '*') return 0;
    char *end;
    long want = strtol(text + n - 2, &end, 16);
    if (*end) return 0;
    for (size_t i = 0; i < n - 4; i++) x ^= (unsigned char)text[i];
    if ((long)x != want) return 0;
    text[n - 4] = 0;
    return 1;
}

const char *nl_esp_reply_file(const char *text) {
    if (!strncmp(text, "ok nbt_esp32 ", 13)) return "esp-status";
    if (!strncmp(text, "ok scan", 7) || !strncmp(text, "err scan", 8)) return "esp-scan";
    return "esp-reply";
}

/* the number after `key` in `s`, -1 when missing */
static long after(const char *s, const char *key) {
    const char *k = strstr(s, key);
    return k ? strtol(k + strlen(key), 0, 10) : -1;
}

/* Each pidin line holds one process: "<pid> <path> <args>". */

int nl_pidin_usb_busy(const char *text, int *busy, int max) {
    char buf[512];
    int n = 0;
    FOR_EACH_LINE(text, buf) {
        if (n >= max || !strstr(buf, "devnp-ecm") || !strstr(buf, "devnum=")) continue;
        long b = after(buf, "busnum="), d = after(buf, "devnum=");
        busy[n++] = NL_USB_ID(b < 0 ? 0 : (int)b, (int)d);
    }
    return n;
}

int nl_pidin_find(const char *text, const char *word1, const char *word2, int *pids, int max) {
    char buf[512];
    int n = 0;
    FOR_EACH_LINE(text, buf) {
        if (n >= max || !strstr(buf, word1) || (word2 && !strstr(buf, word2))) continue;
        long pid = strtol(buf, 0, 10);
        if (pid > 0) pids[n++] = (int)pid;
    }
    return n;
}

int nl_pf_has_pass(const char *text, const char *iface) {
    char buf[512], on[40];
    snprintf(on, sizeof on, " on %s ", iface);
    FOR_EACH_LINE(text, buf) {
        size_t n = strlen(buf);
        if (n + 1 < sizeof buf) { buf[n] = ' '; buf[n + 1] = 0; }       /* "pass quick on pan0" at the line end */
        if (!strncmp(buf, "pass", 4) && strstr(buf, on)) return 1;
    }
    return 0;
}

int nl_pf_rules_only(const char *text, char *out, int cap) {
    static const char *const kinds[] = {"pass", "block", "match", "anchor", "scrub", "antispoof", 0};
    char buf[512];
    int n = 0;
    out[0] = 0;
    FOR_EACH_LINE(text, buf) {
        int rule = 0;
        for (int i = 0; kinds[i] && !rule; i++) {
            size_t k = strlen(kinds[i]);
            rule = !strncmp(buf, kinds[i], k) && (buf[k] == ' ' || buf[k] == 0);
        }
        int len = (int)strlen(buf);
        if (!rule || n + len + 2 > cap) continue;
        memcpy(out + n, buf, (size_t)len);
        n += len;
        out[n++] = '\n';
        out[n] = 0;
    }
    return n;
}

int nl_form_encode(const char *in, char *out, int cap) {
    static const char hex[] = "0123456789ABCDEF";
    int n = 0;
    for (const unsigned char *p = (const unsigned char *)in; *p; p++) {
        int plain = (*p >= '0' && *p <= '9') || (*p >= 'A' && *p <= 'Z') || (*p >= 'a' && *p <= 'z') || *p == '-' || *p == '_' || *p == '.' || *p == '~';
        if (n + (plain || *p == ' ' ? 1 : 3) >= cap) { if (cap > 0) out[0] = 0; return -1; }
        if (plain) out[n++] = (char)*p;
        else if (*p == ' ') out[n++] = '+';
        else { out[n++] = '%'; out[n++] = hex[*p >> 4]; out[n++] = hex[*p & 15]; }
    }
    if (cap > 0) out[n] = 0;
    return n;
}

int nl_coding_on_from_off(const char *raw, char *out, int cap) {
    static const char *const suffixes[] = {"_nicht_aktiv", "_not_active", "_inactive", 0};
    size_t n = strlen(raw);
    for (int i = 0; suffixes[i]; i++) {
        size_t s = strlen(suffixes[i]);
        if (n > s && !strcmp(raw + n - s, suffixes[i])) {
            snprintf(out, (size_t)cap, "%.*s", (int)(n - s), raw);
            return 1;
        }
    }
    return 0;
}

int nl_hotspot_ok(const char *ssid, const char *psk) {
    size_t sl = strlen(ssid), pl = strlen(psk);
    return sl && sl < NL_SSID_BYTES && pl >= 8 && pl <= 63 && !strpbrk(ssid, "\n\r") && !strpbrk(psk, "\n\r");
}

int nl_speller_text(const unsigned char *p, unsigned n, char *out, int cap) {
    if (!p || n < 4 || cap < 1) return -1;
    unsigned units = (unsigned)p[2] << 8 | p[3];
    if (n != 4 + 2 * units) return -1;
    int len = 0;
    for (unsigned i = 0; i < units; i++) {
        unsigned long cp = (unsigned)p[4 + 2 * i] << 8 | p[5 + 2 * i];
        if (cp >= 0xD800 && cp < 0xDC00) {                         /* high surrogate: needs the low one next */
            if (i + 1 >= units) return -1;
            unsigned lo = (unsigned)p[6 + 2 * i] << 8 | p[7 + 2 * i];
            if (lo < 0xDC00 || lo >= 0xE000) return -1;
            cp = 0x10000 + ((cp - 0xD800) << 10) + (lo - 0xDC00);
            i++;
        } else if (cp >= 0xDC00 && cp < 0xE000) {
            return -1;
        }
        unsigned char b[4];
        int k;
        if (cp < 0x80) { b[0] = (unsigned char)cp; k = 1; }
        else if (cp < 0x800) { b[0] = (unsigned char)(0xC0 | cp >> 6); b[1] = (unsigned char)(0x80 | (cp & 0x3F)); k = 2; }
        else if (cp < 0x10000) {
            b[0] = (unsigned char)(0xE0 | cp >> 12); b[1] = (unsigned char)(0x80 | (cp >> 6 & 0x3F));
            b[2] = (unsigned char)(0x80 | (cp & 0x3F)); k = 3;
        } else {
            b[0] = (unsigned char)(0xF0 | cp >> 18); b[1] = (unsigned char)(0x80 | (cp >> 12 & 0x3F));
            b[2] = (unsigned char)(0x80 | (cp >> 6 & 0x3F)); b[3] = (unsigned char)(0x80 | (cp & 0x3F)); k = 4;
        }
        if (len + k >= cap) return -1;
        for (int j = 0; j < k; j++) out[len++] = (char)b[j];
    }
    out[len] = 0;
    return len;
}

int nl_scan_names(const char *reply, char names[][NL_SSID_BYTES], int max) {
    const char *p = reply ? strchr(reply, ':') : 0;
    int count = 0;
    if (!p || strncmp(reply, "ok scan", 7)) return 0;
    p++;
    while (*p && count < max) {
        const char *end = strstr(p, " | "), *stop;
        if (!end) end = p + strlen(p);
        while (p < end && *p == ' ') p++;
        stop = end;
        while (stop > p && (stop[-1] == '\n' || stop[-1] == '\r' || stop[-1] == ' ')) stop--;
        if (stop > p && stop[-1] == ')') {                       /* " (-48)" */
            const char *open_paren = stop - 1;
            while (open_paren > p && *open_paren != '(') open_paren--;
            if (*open_paren == '(' && open_paren == p) stop = p;          /* a hidden network: no name */
            else if (*open_paren == '(' && open_paren[-1] == ' ') stop = open_paren - 1;
        }
        size_t n = (size_t)(stop - p);
        if (n > 0 && n < NL_SSID_BYTES) {
            int seen = 0;
            for (int i = 0; i < count && !seen; i++) seen = strlen(names[i]) == n && !strncmp(names[i], p, n);
            if (!seen) {
                memcpy(names[count], p, n);
                names[count++][n] = 0;
            }
        }
        p = *end ? end + 3 : end;
    }
    return count;
}

int nl_xml_value(const char *xml, const char *tag, char *out, int cap) {
    char open[48], close[48];
    snprintf(open, sizeof open, "<%s>", tag);
    snprintf(close, sizeof close, "</%s>", tag);
    out[0] = 0;
    const char *p = strstr(xml, open);
    if (!p) return 0;
    p += strlen(open);
    const char *end = strstr(p, close);
    if (!end || end <= p || end - p >= cap) return 0;
    for (const char *q = p; q < end; q++) if ((unsigned char)*q < 32 || *q == '<') return 0;
    memcpy(out, p, (size_t)(end - p));
    out[end - p] = 0;
    return 1;
}

void nl_lte_line(const char *state, const char *network, char *out, int cap) {
    char sim[12], conn[12], bars[8], name[96];
    nl_xml_value(state, "ConnectionStatus", conn, sizeof conn);
    nl_xml_value(state, "SignalIcon", bars, sizeof bars);
    nl_xml_value(network, "FullName", name, sizeof name);
    const char *msg = 0;
    if (!nl_xml_value(state, "SimStatus", sim, sizeof sim)) msg = "status unavailable";
    else if (!strcmp(sim, "0")) msg = "no SIM";
    else if (strcmp(sim, "1")) msg = "PIN required";
    else if (!strcmp(bars, "0")) msg = "searching (no signal)";
    if (msg) { snprintf(out, (size_t)cap, "LTE: %s", msg); return; }
    const char *link = !strcmp(conn, "901") ? "connected" : !strcmp(conn, "902") ? "disconnected" :
                       !strcmp(conn, "900") ? "connecting" : "unknown";
    char icon = bars[0] >= '0' && bars[0] <= '5' && !bars[1] ? bars[0] : '?';
    snprintf(out, (size_t)cap, "LTE: %s, signal %c/5%s%s", link, icon, name[0] ? ", " : "", name);
}
