/*
 * rules.h — the rules file (data/triggers/rules.txt) and what follows from it. Shared by the
 * engine (engine.c), the editor on the goggles (editor.c) and the host tests; no I/O here. The web
 * panel reads and writes the same text (web/rules.ts).
 *
 *   triggers<TAB>1
 *   rule<TAB>on|off<TAB>all|any[<TAB>toggle]
 *   if<TAB>is|not<TAB><trigger>[<TAB><argument>...]
 *   set<TAB><mod><TAB><key><TAB><value while it applies>[<TAB>=<value otherwise>]
 *
 * `if` and `set` lines belong to the rule above them. Without the last field the setting is left
 * as it is when the rule stops applying. Anything that cannot be read exactly switches its rule off:
 * a rule that lost a condition would apply more often than its owner asked for.
 *
 * A toggle rule starts applying when its triggers are met and stops the next time they are met anew.
 * Keys that start with @ and ! are a mod's menu entries (entries.h): "@0" its switch, a bool as any
 * other, and "!1" an action, run once each time the rule's triggers are met.
 *
 * SPDX-License-Identifier: AGPL-3.0-or-later
 */
#ifndef TRIGGERS_RULES_H
#define TRIGGERS_RULES_H

#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define RULES_MAX 24
#define CONDS_MAX 6
#define SETS_MAX 16
#define RULES_TEXT_MAX 65536
#define RULES_FILE "rules.txt"
#define RULE_VALUE 96       /* TGC_CFG_VALUE */
#define BATTERY_HYSTERESIS 3    /* percent: the reading wobbles around the threshold */

#define TEMP_HYSTERESIS 3
#define OSD_TEXT_MAX 24
#define RC_CHANNELS 16
#define RC_MOD "guerradr_elrs_joy"

enum { T_CONNECTED, T_ARMED, T_AIRCRAFT, T_GOGGLES_REC, T_AIR_REC, T_REAL_VIEW, T_ANALOG, T_BATTERY,
       T_RC, T_RC_LINK, T_SETTING, T_OSD, T_FLIGHT, T_CHARGING, T_TEMP, T_COUNT, T_UNKNOWN = T_COUNT };
enum { RC_LOW = 1, RC_MID, RC_HIGH };

typedef struct {
    const char *id;         /* in the file */
    const char *label, *yes, *no;
    int args;               /* how many it takes */
} trigger_info;

static const trigger_info TRIGGERS[T_COUNT] = {
    [T_CONNECTED]   = { "connected", "Drone", "connected", "not connected", 0 },
    [T_ARMED]       = { "armed", "Drone motors", "armed", "not armed", 0 },
    [T_AIRCRAFT]    = { "aircraft", "Connected drone", "is", "is not", 1 },
    [T_GOGGLES_REC] = { "goggles_rec", "Goggles recording", "on", "off", 0 },
    [T_AIR_REC]     = { "air_rec", "Drone recording", "on", "off", 0 },
    [T_REAL_VIEW]   = { "real_view", "Real View", "open", "closed", 0 },
    [T_ANALOG]      = { "analog", "Analog mode", "on", "off", 0 },
    [T_BATTERY]     = { "battery", "Goggles battery", "below", "not below", 1 },
    [T_RC]          = { "rc", "Controller", "is", "is not", 2 },                   /* channel, position */
    [T_RC_LINK]     = { "rc_link", "Controller link", "connected", "not connected", 0 },
    [T_SETTING]     = { "setting", "Another mod", "is", "is not", 3 },              /* mod, key, value */
    [T_OSD]         = { "osd", "Flight controller OSD", "shows", "does not show", 1 },
    [T_FLIGHT]      = { "flight", "Flight time", "over", "not over", 1 },
    [T_CHARGING]    = { "charging", "Goggles charging", "on", "off", 0 },
    [T_TEMP]        = { "temp", "Goggles temperature", "over", "not over", 1 },
};
static const char *const RC_POS[] = { "?", "low", "middle", "high" };

/* DJI's product types, as in tinkerglass's Aircraft List mod */
static const struct { int type; const char *name; } AIRCRAFT[] = {
    { 141, "O4 Air Unit Pro" }, { 140, "O4 Air Unit" }, { 124, "O3 Air Unit" }, { 152, "Avata 2" },
    { 159, "Avata 360" }, { 289, "Avata" }, { 182, "Neo" }, { 158, "Neo 2" }, { 120, "Air 3" }, { 126, "Mini 4 Pro" },
};
#define NAIRCRAFT ((int)(sizeof AIRCRAFT / sizeof AIRCRAFT[0]))
static const int BATTERY_STEPS[] = { 10, 20, 30, 40, 50, 60, 70, 80, 90 };
#define NBATTERY ((int)(sizeof BATTERY_STEPS / sizeof BATTERY_STEPS[0]))
static const int FLIGHT_STEPS[] = { 1, 2, 3, 4, 5, 6, 8, 10, 15, 20 };      /* minutes */
static const int TEMP_STEPS[] = { 50, 55, 60, 65, 70, 75, 80, 85, 90 };     /* degrees C */
#define NFLIGHT ((int)(sizeof FLIGHT_STEPS / sizeof FLIGHT_STEPS[0]))
#define NTEMP ((int)(sizeof TEMP_STEPS / sizeof TEMP_STEPS[0]))
/* what Betaflight and INAV print: the flight modes, then warnings */
static const char *const OSD_TEXTS[] = { "ANGL", "HOR", "ACRO", "AIR", "RESC", "HEAD", "!FS!", "MANU", "CRUZ", "RTH",
                                         "LOW BATTERY", "LAND NOW", "CRASH FLIP", "BEEPER ON" };
#define NOSD ((int)(sizeof OSD_TEXTS / sizeof OSD_TEXTS[0]))

typedef struct {
    int trigger, neg, arg, pos;         /* rc: arg the channel, pos its position */
    char mod[34], key[40], text[RULE_VALUE];    /* setting: whose, which, its value; osd: the text */
    /* the engine's: */
    int now;                /* setting, osd: read by it; -1 not known */
    int low;                /* battery, temperature: past the threshold until clearly back */
    int was;                /* met, a moment's loss bridged */
    int64_t since;          /* not met since then, while it still counts; 0: it does not */
} rule_cond;

typedef struct {
    char mod[34], key[40];
    char then[RULE_VALUE], other[RULE_VALUE];
    int keep;               /* no `other`: leave it as it is */
} rule_set;

typedef struct {
    int on, any, toggle, nconds, nsets;
    rule_cond c[CONDS_MAX];
    rule_set s[SETS_MAX];
    int held;               /* the engine's: applies 1, does not 0, not known yet -1 */
    int last;               /* its triggers: met 1, not 0, not known yet -1 */
    int fired;              /* they came to be met while we watched: actions run on that, not on finding them so */
    int loop;               /* its settings lead back to its own trigger: never applies */
} rule_t;

typedef struct { int n; rule_t r[RULES_MAX]; } rules_t;

/* What the triggers read; -1: not known. aircraft: the connected drone's type, 0 without one. battery: percent. */
typedef struct { int v[T_COUNT]; int rc[RC_CHANNELS]; } signals_t;      /* rc: RC_LOW.., -1 not known */

/* ---- the file ------------------------------------------------------------- */

static inline int rules_split(char *line, char **t, int max) {
    int n = 0;
    for (char *s = line; s;) {
        if (n == max) return max + 1;
        t[n++] = s;
        s = strchr(s, '\t');
        if (s) *s++ = 0;
    }
    return n;
}

static inline int rules_copy(char *dst, size_t n, const char *src) {
    return snprintf(dst, n, "%s", src) < (int)n;
}

static inline int rules_number(const char *s, int *out) {
    char *end = NULL;
    long v = strtol(s, &end, 10);
    if (!*s || *end || v <= 0 || v > 100000) return 0;
    *out = (int)v;
    return 1;
}

/* The arguments of c's trigger: 1 when they are what it takes. */
static inline int cond_args(rule_cond *c, int trigger, char **a) {
    if (trigger == T_SETTING)
        return *a[0] && *a[1] && *a[1] != '!' && rules_copy(c->mod, sizeof c->mod, a[0]) &&
               rules_copy(c->key, sizeof c->key, a[1]) && rules_copy(c->text, sizeof c->text, a[2]);
    if (trigger == T_OSD) return *a[0] && strlen(a[0]) <= OSD_TEXT_MAX && rules_copy(c->text, sizeof c->text, a[0]);
    if (trigger == T_RC)
        return rules_number(a[0], &c->arg) && rules_number(a[1], &c->pos) && c->arg <= RC_CHANNELS && c->pos <= RC_HIGH;
    return !TRIGGERS[trigger].args || rules_number(a[0], &c->arg);
}

/* 0, or -1 when it is not a rules file (out is then empty). text is taken apart. */
static inline int rules_parse(char *text, rules_t *out) {
    memset(out, 0, sizeof *out);
    rule_t *r = NULL;
    int head = 0;
    for (char *line = text, *next; line && *line; line = next) {
        next = strchr(line, '\n');
        if (next) *next++ = 0;
        size_t len = strlen(line);
        if (len && line[len - 1] == '\r') line[len - 1] = 0;
        if (!*line) continue;
        char *t[6];
        int n = rules_split(line, t, 6);
        if (!head) {
            if (n != 2 || strcmp(t[0], "triggers") || strcmp(t[1], "1")) return -1;
            head = 1;
        } else if (!strcmp(t[0], "rule")) {
            if (out->n == RULES_MAX) break;     /* the rest is lower in priority */
            r = &out->r[out->n++];
            r->held = r->last = -1;
            r->toggle = n == 4 && !strcmp(t[3], "toggle");
            r->on = (n == 3 || r->toggle) && !strcmp(t[1], "on") && (!strcmp(t[2], "all") || !strcmp(t[2], "any"));
            r->any = n >= 3 && !strcmp(t[2], "any");
        } else if (!r) {
            continue;
        } else if (!strcmp(t[0], "if")) {
            if (r->nconds == CONDS_MAX) { r->on = 0; continue; }
            rule_cond *c = &r->c[r->nconds++];
            c->trigger = T_UNKNOWN;
            c->neg = n >= 3 && !strcmp(t[1], "not");
            for (int i = 0; n >= 3 && i < T_COUNT; i++)
                if (!strcmp(t[2], TRIGGERS[i].id) && n == 3 + TRIGGERS[i].args && cond_args(c, i, t + 3)) c->trigger = i;
            if (c->trigger == T_UNKNOWN || (strcmp(t[1], "is") && strcmp(t[1], "not"))) r->on = 0;
        } else if (!strcmp(t[0], "set")) {
            if (r->nsets == SETS_MAX) { r->on = 0; continue; }
            rule_set *s = &r->s[r->nsets++];
            int ok = (n == 4 || (n == 5 && t[4][0] == '='));
            s->keep = n != 5;
            ok = ok && rules_copy(s->mod, sizeof s->mod, t[1]) && rules_copy(s->key, sizeof s->key, t[2]) &&
                 rules_copy(s->then, sizeof s->then, t[3]) && (s->keep || rules_copy(s->other, sizeof s->other, t[4] + 1));
            if (!ok) { r->nsets--; r->on = 0; }
        } else r->on = 0;
    }
    return head ? 0 : -1;
}

/* Its length, or -1 when it does not fit. */
static inline int rules_print(const rules_t *rs, char *out, size_t cap) {
    size_t n = 0;
#define PUT(...) do { \
        int w_ = snprintf(out + n, cap - n, __VA_ARGS__); \
        if (w_ < 0 || (size_t)w_ >= cap - n) return -1; \
        n += (size_t)w_; \
    } while (0)
    PUT("triggers\t1\n");
    for (int i = 0; i < rs->n; i++) {
        const rule_t *r = &rs->r[i];
        PUT("rule\t%s\t%s%s\n", r->on ? "on" : "off", r->any ? "any" : "all", r->toggle ? "\ttoggle" : "");
        for (int k = 0; k < r->nconds; k++) {
            const rule_cond *c = &r->c[k];
            const char *id = c->trigger < T_COUNT ? TRIGGERS[c->trigger].id : "unknown";
            PUT("if\t%s\t%s", c->neg ? "not" : "is", id);
            if (c->trigger == T_SETTING) PUT("\t%s\t%s\t%s", c->mod, c->key, c->text);
            else if (c->trigger == T_OSD) PUT("\t%s", c->text);
            else if (c->trigger == T_RC) PUT("\t%d\t%d", c->arg, c->pos);
            else if (c->trigger < T_COUNT && TRIGGERS[c->trigger].args) PUT("\t%d", c->arg);
            PUT("\n");
        }
        for (int k = 0; k < r->nsets; k++) {
            const rule_set *s = &r->s[k];
            if (s->keep) PUT("set\t%s\t%s\t%s\n", s->mod, s->key, s->then);
            else PUT("set\t%s\t%s\t%s\t=%s\n", s->mod, s->key, s->then, s->other);
        }
    }
#undef PUT
    return (int)n;
}

/* ---- what applies --------------------------------------------------------- */

static inline int cond_eval(rule_cond *c, const signals_t *g) {
    if (c->trigger >= T_COUNT) return -1;
    int v = c->trigger == T_SETTING || c->trigger == T_OSD ? c->now
          : c->trigger == T_RC ? g->rc[c->arg - 1] : g->v[c->trigger];
    if (v < 0) return -1;
    if (c->trigger == T_AIRCRAFT) v = v == c->arg;
    else if (c->trigger == T_RC) v = v == c->pos;
    else if (c->trigger == T_FLIGHT) v = v >= c->arg;
    else if (c->trigger == T_BATTERY) v = c->low = v < c->arg + (c->low ? BATTERY_HYSTERESIS : 0);
    else if (c->trigger == T_TEMP) v = c->low = v > c->arg - (c->low ? TEMP_HYSTERESIS : 0);
    return !!v != c->neg;
}

/* How long a trigger must be gone to count as gone: a link that drops for a moment does not switch
 * everything back and forth, and a warning in the OSD blinks. A switch or a setting means it at once. */
static inline int cond_delay(const rule_cond *c, int release_ms) {
    if (c->trigger == T_RC || c->trigger == T_SETTING) return 0;
    if (c->trigger == T_OSD) return release_ms < 1000 ? release_ms : 1000;
    return release_ms;
}

static inline int cond_step(rule_cond *c, const signals_t *g, int64_t now, int release_ms) {
    int v = cond_eval(c, g);
    if (v < 0) { c->since = 0; return -1; }
    if (!v && c->was) {
        if (!c->since) c->since = now ? now : 1;
        if (now - c->since < cond_delay(c, release_ms)) return 1;
    }
    c->since = 0;
    return c->was = v;
}

/* 1, 0, or -1 when that depends on something not known. A rule without a trigger never applies. */
static inline int rule_eval(rule_t *r, const signals_t *g, int64_t now, int release_ms) {
    int unknown = !r->nconds, hit = 0, miss = 0;
    for (int i = 0; i < r->nconds; i++) {
        int v = cond_step(&r->c[i], g, now, release_ms);
        if (v < 0) unknown = 1;
        else if (v) hit = 1;
        else miss = 1;
    }
    if (r->any ? hit : miss) return r->any;
    return unknown ? -1 : !r->any;
}

/* Take the signals in. While its triggers are not known a rule stays as it was. */
static inline void rules_step(rules_t *rs, const signals_t *g, int64_t now, int release_ms) {
    for (int i = 0; i < rs->n; i++) {
        rule_t *r = &rs->r[i];
        int v = r->on && !r->loop ? rule_eval(r, g, now, release_ms) : -1;
        if (v < 0) continue;
        int came = v && r->last == 0;
        r->fired = came || (v && r->fired);
        if (!r->toggle) r->held = v;
        else if (came) r->held = r->held != 1;
        else if (r->held < 0) r->held = 0;
        r->last = v;
    }
}

static inline int cond_reads(const rule_cond *c, const rule_set *s) {
    if (*s->key == '!') return 0;
    if (c->trigger == T_SETTING) return !strcmp(c->mod, s->mod) && !strcmp(c->key, s->key);
    /* the controller comes through its mod: a rule cannot switch that by it */
    return (c->trigger == T_RC || c->trigger == T_RC_LINK) && !strcmp(s->mod, RC_MOD) && *s->key == '@';
}

/* Rules whose settings lead back to their own triggers, also through other rules, would switch for ever. */
static inline void rules_loops(rules_t *rs) {
    uint32_t next[RULES_MAX] = { 0 };
    for (int a = 0; a < rs->n; a++)
        for (int b = 0; b < rs->n && rs->r[a].on; b++)
            for (int k = 0; rs->r[b].on && k < rs->r[b].nconds; k++)
                for (int s = 0; s < rs->r[a].nsets; s++)
                    if (cond_reads(&rs->r[b].c[k], &rs->r[a].s[s])) next[a] |= 1u << b;
    for (int k = 0; k < rs->n; k++)
        for (int a = 0; a < rs->n; a++) if (next[a] >> k & 1) next[a] |= next[k];
    for (int a = 0; a < rs->n; a++) rs->r[a].loop = next[a] >> a & 1;
}

/* The state of the rules that stayed the same: saving another one must not switch these. */
static inline void rules_carry(rules_t *to, const rules_t *from) {
    for (int i = 0; i < to->n && i < from->n; i++) {
        rule_t *r = &to->r[i];
        const rule_t *o = &from->r[i];
        int same = r->on == o->on && r->any == o->any && r->toggle == o->toggle && r->loop == o->loop && r->nconds == o->nconds;
        for (int k = 0; same && k < r->nconds; k++) {
            const rule_cond *a = &r->c[k], *b = &o->c[k];
            same = a->trigger == b->trigger && a->neg == b->neg && a->arg == b->arg && a->pos == b->pos &&
                   !strcmp(a->mod, b->mod) && !strcmp(a->key, b->key) && !strcmp(a->text, b->text);
        }
        if (!same) continue;
        memcpy(r->c, o->c, sizeof r->c);
        r->held = o->held;
        r->last = o->last;
        r->fired = o->fired;
    }
}

/* What a setting should be: 1 and the value, or 0 when the rules have nothing to say. The first
 * rule that applies wins, then the first one that says what it is otherwise. released: as if no
 * rule applied. */
static inline int rules_want(const rules_t *rs, const char *mod, const char *key, int released, const char **value) {
    const char *other = NULL;
    int unknown = 0;
    for (int i = 0; i < rs->n; i++) {
        const rule_t *r = &rs->r[i];
        if (!r->on || !r->nconds || r->loop) continue;
        for (int k = 0; k < r->nsets; k++) {
            const rule_set *s = &r->s[k];
            if (strcmp(s->mod, mod) || strcmp(s->key, key)) continue;
            if (*key == '!') {
                if (!released && r->fired && r->last == 1) { *value = "1"; return 1; }
                break;
            }
            int held = released ? 0 : r->held;
            if (held == 1) { *value = s->then; return 1; }
            if (held < 0) unknown = 1;
            else if (!other && !s->keep) other = s->other;
            break;
        }
    }
    if (unknown || !other) return 0;
    *value = other;
    return 1;
}

/* the trigger's sentence: "Drone connected", "Goggles battery below 30 %" */
static inline void cond_state(const rule_cond *c, char *out, size_t n) {
    if (c->trigger >= T_COUNT) { snprintf(out, n, "unknown trigger"); return; }
    const char *w = c->neg ? TRIGGERS[c->trigger].no : TRIGGERS[c->trigger].yes;
    if (c->trigger == T_BATTERY) snprintf(out, n, "%s %d %%", w, c->arg);
    else if (c->trigger == T_FLIGHT) snprintf(out, n, "%s %d min", w, c->arg);
    else if (c->trigger == T_TEMP) snprintf(out, n, "%s %d °C", w, c->arg);
    else if (c->trigger == T_OSD) snprintf(out, n, "%s %s", w, c->text);
    else if (c->trigger == T_AIRCRAFT) {
        for (int i = 0; i < NAIRCRAFT; i++)
            if (AIRCRAFT[i].type == c->arg) { snprintf(out, n, "%s %s", w, AIRCRAFT[i].name); return; }
        snprintf(out, n, "%s type %d", w, c->arg);
    } else snprintf(out, n, "%s", w);
}

#endif
