/*
 * rules.h — the rules file (data/capyplivl_triggers/rules.txt) and what follows from it. Shared by the
 * engine (engine.c), the editor on the goggles (editor.c) and the host tests; no I/O here. The web
 * panel reads and writes the same text (web/rules.ts).
 *
 *   triggers<TAB>1
 *   rule<TAB>on|off<TAB>all|any
 *   if<TAB>is|not<TAB><trigger>[<TAB><argument>]
 *   set<TAB><mod><TAB><key><TAB><value while it applies>[<TAB>=<value otherwise>]
 *
 * `if` and `set` lines belong to the rule above them. Without the last field the setting is left
 * as it is when the rule stops applying. Anything that cannot be read exactly switches its rule off:
 * a rule that lost a condition would apply more often than its owner asked for.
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

enum { T_CONNECTED, T_ARMED, T_AIRCRAFT, T_GOGGLES_REC, T_AIR_REC, T_REAL_VIEW, T_ANALOG, T_BATTERY, T_COUNT,
       T_UNKNOWN = T_COUNT };

typedef struct {
    const char *id;         /* in the file */
    const char *label, *yes, *no;
    int arg;                /* takes an argument */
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
};

/* DJI's product types, as in tinkerglass's Aircraft List mod */
static const struct { int type; const char *name; } AIRCRAFT[] = {
    { 141, "O4 Air Unit Pro" }, { 140, "O4 Air Unit" }, { 124, "O3 Air Unit" }, { 152, "Avata 2" },
    { 159, "Avata 360" }, { 289, "Avata" }, { 182, "Neo" }, { 158, "Neo 2" }, { 120, "Air 3" }, { 126, "Mini 4 Pro" },
};
#define NAIRCRAFT ((int)(sizeof AIRCRAFT / sizeof AIRCRAFT[0]))
static const int BATTERY_STEPS[] = { 10, 20, 30, 40, 50, 60, 70, 80, 90 };
#define NBATTERY ((int)(sizeof BATTERY_STEPS / sizeof BATTERY_STEPS[0]))

typedef struct {
    int trigger, neg, arg;
    int low;                /* battery: below the threshold until it is clearly above */
} rule_cond;

typedef struct {
    char mod[34], key[40];
    char then[RULE_VALUE], other[RULE_VALUE];
    int keep;               /* no `other`: leave it as it is */
} rule_set;

typedef struct {
    int on, any, nconds, nsets;
    rule_cond c[CONDS_MAX];
    rule_set s[SETS_MAX];
    int held;               /* the engine's: applies 1, does not 0, not known yet -1 */
    int64_t since;          /* false since then, while it is still held; 0: it is not */
} rule_t;

typedef struct { int n; rule_t r[RULES_MAX]; } rules_t;

/* What the triggers read; -1: not known. aircraft: the connected drone's type, 0 without one. battery: percent. */
typedef struct { int v[T_COUNT]; } signals_t;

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
            r->held = -1;
            r->on = n == 3 && !strcmp(t[1], "on") && (!strcmp(t[2], "all") || !strcmp(t[2], "any"));
            r->any = n == 3 && !strcmp(t[2], "any");
        } else if (!r) {
            continue;
        } else if (!strcmp(t[0], "if")) {
            if (r->nconds == CONDS_MAX) { r->on = 0; continue; }
            rule_cond *c = &r->c[r->nconds++];
            c->trigger = T_UNKNOWN;
            c->neg = n >= 3 && !strcmp(t[1], "not");
            for (int i = 0; n >= 3 && i < T_COUNT; i++) {
                char *end = NULL;
                if (strcmp(t[2], TRIGGERS[i].id) || n != 3 + TRIGGERS[i].arg) continue;
                if (TRIGGERS[i].arg) {
                    c->arg = (int)strtol(t[3], &end, 10);
                    if (!*t[3] || *end || c->arg <= 0) break;
                }
                c->trigger = i;
            }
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
        PUT("rule\t%s\t%s\n", r->on ? "on" : "off", r->any ? "any" : "all");
        for (int k = 0; k < r->nconds; k++) {
            const rule_cond *c = &r->c[k];
            const char *id = c->trigger < T_COUNT ? TRIGGERS[c->trigger].id : "unknown";
            if (c->trigger < T_COUNT && TRIGGERS[c->trigger].arg) PUT("if\t%s\t%s\t%d\n", c->neg ? "not" : "is", id, c->arg);
            else PUT("if\t%s\t%s\n", c->neg ? "not" : "is", id);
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
    int v = g->v[c->trigger];
    if (v < 0) return -1;
    if (c->trigger == T_AIRCRAFT) v = v == c->arg;
    else if (c->trigger == T_BATTERY) v = c->low = v < c->arg + (c->low ? BATTERY_HYSTERESIS : 0);
    return !!v != c->neg;
}

/* 1, 0, or -1 when that depends on something not known. A rule without a trigger never applies. */
static inline int rule_eval(rule_t *r, const signals_t *g) {
    int unknown = !r->nconds, hit = 0, miss = 0;
    for (int i = 0; i < r->nconds; i++) {
        int v = cond_eval(&r->c[i], g);
        if (v < 0) unknown = 1;
        else if (v) hit = 1;
        else miss = 1;
    }
    if (r->any ? hit : miss) return r->any;
    return unknown ? -1 : !r->any;
}

/* Take the signals in: a rule applies at once and stops release_ms after its triggers did (a link
 * that drops for a moment does not switch everything back and forth). While they are not known it
 * stays as it was. */
static inline void rules_step(rules_t *rs, const signals_t *g, int64_t now, int release_ms) {
    for (int i = 0; i < rs->n; i++) {
        rule_t *r = &rs->r[i];
        int v = r->on ? rule_eval(r, g) : -1;
        if (v == 1) { r->held = 1; r->since = 0; }
        else if (v == 0) {
            if (r->held == 1 && !r->since) r->since = now ? now : 1;
            if (r->held != 1 || now - r->since >= release_ms) { r->held = 0; r->since = 0; }
        } else r->since = 0;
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
        if (!r->on || !r->nconds) continue;
        for (int k = 0; k < r->nsets; k++) {
            const rule_set *s = &r->s[k];
            if (strcmp(s->mod, mod) || strcmp(s->key, key)) continue;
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
    else if (c->trigger == T_AIRCRAFT) {
        for (int i = 0; i < NAIRCRAFT; i++)
            if (AIRCRAFT[i].type == c->arg) { snprintf(out, n, "%s %s", w, AIRCRAFT[i].name); return; }
        snprintf(out, n, "%s type %d", w, c->arg);
    } else snprintf(out, n, "%s", w);
}

static inline void cond_text(const rule_cond *c, char *out, size_t n) {
    char st[64];
    cond_state(c, st, sizeof st);
    if (c->trigger >= T_COUNT) snprintf(out, n, "%s", st);
    else snprintf(out, n, "%s %s", TRIGGERS[c->trigger].label, st);
}

#endif
