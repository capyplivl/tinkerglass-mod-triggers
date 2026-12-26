/*
 * triggers — the rule editor on the goggles (Mods > Triggers > Edit rules).
 *
 * Rules are made by picking from lists only: triggers, a mod, one of its live settings or its switch, the
 * values. What can be picked comes from the installed mods' settings (tgc_cfg_fields) and menu entries
 * (entries.h), so a new mod needs nothing here. The rules file is written when a rule's page is left; the engine picks it up within
 * half a second.
 *
 * SPDX-License-Identifier: AGPL-3.0-or-later
 */
#include <errno.h>
#include <stdlib.h>
#include <string.h>

#include "tg_status.h"
#include "tg_ui.h"
#include "tgc.h"
#include "rules.h"
#include "entries.h"

#define MOD_ID "triggers"
#define MODS_MAX 48
#define FIELDS_MAX 44
#define ROWS_MAX 48
#define POLL_MS 1000
#define NOTE_MS 2500

#define STICKTIME "Turn StickTime off: only one mod at a time can read the controller"

typedef struct { char id[34], name[64]; int sets, reads; } mod_t;      /* has something to set, to be a trigger */

static rules_t g_rules;
static mod_t g_mods[MODS_MAX];
static int g_nmods;
static tg_ui *U;
static const char *g_note;
static int g_note_failed, g_exit;
static int g_signals[T_COUNT], g_held[RULES_MAX], g_live;

/* ---- files ----------------------------------------------------------------- */

static void data_file(char *out, size_t n) {
    char dir[TGC_PATH_MAX];
    tgc_join(dir, sizeof dir, TG_PATH_DATA, MOD_ID);
    tgc_mkdirs(dir, 0771);
    snprintf(out, n, "%s/%s", dir, RULES_FILE);
}

/* 0, or -1 when a file is there that is not ours to overwrite */
static int rules_load(void) {
    static char text[RULES_TEXT_MAX];
    char p[TGC_PATH_MAX + 16];
    data_file(p, sizeof p);
    if (!tgc_exists(p)) return 0;
    long n = tgc_read(p, text, sizeof text);
    return n < 0 ? -1 : n == 0 ? 0 : rules_parse(text, &g_rules);
}

static void rules_save(void) {
    static char text[RULES_TEXT_MAX], old[RULES_TEXT_MAX];
    char p[TGC_PATH_MAX + 16];
    data_file(p, sizeof p);
    int n = rules_print(&g_rules, text, sizeof text);
    if (n >= 0 && tgc_read(p, old, sizeof old) == n && !strcmp(old, text)) return;
    g_note_failed = n < 0 || tgc_write_atomic(p, text, (size_t)n, 0644) < 0;
    g_note = g_note_failed ? "Not saved" : "Saved";
    if (g_note_failed) tgc_log('E', MOD_ID, "cannot save the rules: %s", n < 0 ? "too long" : strerror(errno));
}

/* A mod's settings, then its switch and actions. */
static int fields_of(const char *mod, tgc_cfg_field *f, int max) {
    int n = tgc_cfg_fields(mod, f, max);
    if (n < 0) n = 0;
    if (n > max) n = max;
    for (int i = 0; i < g_nentries && n < max; i++)
        if (!strcmp(g_entry[i].mod, mod)) entry_field(&g_entry[i], &f[n++]);
    return n;
}
static int can_set(const tgc_cfg_field *f) { return f->live && strcmp(f->type, "string"); }
static int can_read(const tgc_cfg_field *f) { return strcmp(f->type, "string") && strcmp(f->type, "action"); }

/* The mods with something to pick, by the names the console shows. */
static void mods_load(void) {
    static char text[65536];
    static tgc_cfg_field f[FIELDS_MAX];
    char p[TGC_PATH_MAX], abs[TGC_PATH_MAX];
    snprintf(abs, sizeof abs, "%s/%s", tgc_current_dir(), TG_FILE_SETTINGS);
    if (tgc_read(tgc_path(p, sizeof p, abs), text, sizeof text) < 0) return;
    for (char *line = text, *next; line && *line && g_nmods < MODS_MAX; line = next) {
        next = strchr(line, '\n');
        if (next) *next++ = 0;
        char *t[4];
        if (rules_split(line, t, 4) != 3 || strcmp(t[0], "mod") || !strcmp(t[1], MOD_ID)) continue;
        int sets = 0, reads = 0;
        for (int i = 0, n = fields_of(t[1], f, FIELDS_MAX); i < n; i++) { sets += can_set(&f[i]); reads += can_read(&f[i]); }
        if (!sets && !reads) continue;
        mod_t *m = &g_mods[g_nmods++];
        m->sets = sets;
        m->reads = reads;
        snprintf(m->id, sizeof m->id, "%s", t[1]);
        snprintf(m->name, sizeof m->name, "%s", t[2]);
    }
}

static const char *mod_name(const char *id) {
    for (int i = 0; i < g_nmods; i++) if (!strcmp(g_mods[i].id, id)) return g_mods[i].name;
    return id;
}

/* The engine's view, from its status file: 1 when something changed. */
static int live_load(void) {
    static char last[TG_HOME_STATUS_MAX + 1];
    char p[TGC_PATH_MAX], text[TG_HOME_STATUS_MAX + 1] = "";
    tg_status st;
    tgc_join(p, sizeof p, TG_PATH_RUN, MOD_ID "/" TG_HOME_STATUS);
    if (tg_status_read(p, text, sizeof text) == 0) {
        tg_status_parse(text, &st);
        if (!tg_status_writer_alive(&st)) text[0] = 0;
    }
    if (g_live >= 0 && !strcmp(text, last)) return 0;
    snprintf(last, sizeof last, "%s", text);
    g_live = text[0] != 0;
    for (int i = 0; i < T_COUNT; i++) g_signals[i] = -1;
    for (int i = 0; i < RULES_MAX; i++) g_held[i] = -1;
    const char *s = strstr(text, "\nsignals="), *r = strstr(text, "\nrules=");
    for (int i = 0; s && i < T_COUNT; i++) {
        char key[32];
        snprintf(key, sizeof key, "%s:", TRIGGERS[i].id);
        const char *at = strstr(s, key), *end = strchr(s + 1, '\n');
        if (at && (!end || at < end)) g_signals[i] = atoi(at + strlen(key));
    }
    if (r) r += 7;
    for (int i = 0; r && *r && *r != '\n' && i < RULES_MAX; i++) {
        g_held[i] = atoi(r);
        r += strcspn(r, ",\n");
        if (*r == ',') r++;
    }
    return 1;
}

/* ---- values ---------------------------------------------------------------- */

static int option(const tgc_cfg_field *f, int i, char *out, size_t n) {
    const char *s = f->opts;
    for (; i > 0 && s; i--) { s = strchr(s, '|'); if (s) s++; }
    if (!s || !*s) return 0;
    snprintf(out, n, "%.*s", (int)strcspn(s, "|"), s);
    return 1;
}
static int option_int(const tgc_cfg_field *f, int i, int dflt) {
    char b[24];
    return option(f, i, b, sizeof b) ? atoi(b) : dflt;
}

/* as the pilot reads it: On, 35 %, the option itself */
static void value_text(const tgc_cfg_field *f, const char *v, char *out, size_t n) {
    char unit[24] = "";
    if (f && !strcmp(f->type, "action")) snprintf(out, n, "Run once");
    else if (f && !strcmp(f->type, "bool")) snprintf(out, n, "%s", v[0] == '1' ? "On" : "Off");
    else if (f && !strcmp(f->type, "int") && option(f, 3, unit, sizeof unit)) snprintf(out, n, "%s %s", v, unit);
    else snprintf(out, n, "%s", v);
}

/* The next value to either side; an enum and a switch go round, a number stops at its ends. 0: no further. */
static int value_step(const tgc_cfg_field *f, char *v, size_t n, int dir) {
    if (!strcmp(f->type, "bool")) { snprintf(v, n, "%d", v[0] != '1'); return 1; }
    if (!strcmp(f->type, "int")) {
        int lo = option_int(f, 0, 0), hi = option_int(f, 1, 100), step = option_int(f, 2, 1), x = atoi(v) + dir * (step > 0 ? step : 1);
        if (x < lo || x > hi) return 0;
        snprintf(v, n, "%d", x);
        return 1;
    }
    char o[RULE_VALUE];
    int count = 0, cur = 0;
    while (option(f, count, o, sizeof o)) { if (!strcmp(o, v)) cur = count; count++; }
    if (count) option(f, (cur + dir + count) % count, v, n);
    return count > 0;
}

/* A condition as the pilot reads it: what it looks at, and what that must be. */
static void cond_label(const rule_cond *c, char *out, size_t n) {
    tgc_cfg_field f;
    if (c->trigger == T_RC) snprintf(out, n, "Controller CH%d", c->arg);
    else if (c->trigger == T_SETTING) snprintf(out, n, "%s: %s", mod_name(c->mod), any_field(c->mod, c->key, &f) ? f.label : c->key);
    else snprintf(out, n, "%s", c->trigger < T_COUNT ? TRIGGERS[c->trigger].label : "Unknown trigger");
}
static void cond_value(const rule_cond *c, char *out, size_t n) {
    tgc_cfg_field f;
    char v[TGC_CFG_VALUE + 24];
    if (c->trigger == T_RC) snprintf(out, n, "%s%s", c->neg ? "not " : "", RC_POS[c->pos]);
    else if (c->trigger == T_SETTING) {
        int known = any_field(c->mod, c->key, &f), number = known && !strcmp(f.type, "int");
        value_text(known ? &f : NULL, c->text, v, sizeof v);
        snprintf(out, n, "%s%s", number ? c->neg ? "below " : "at least " : c->neg ? "not " : "", v);
    } else cond_state(c, out, n);
}

/* What a rule is likely to be made for: the other state of a switch or a list; it goes back to today's. */
static void set_defaults(rule_set *s, const tgc_cfg_field *f) {
    if (!strcmp(f->type, "action")) { strcpy(s->then, "1"); s->other[0] = 0; s->keep = 1; return; }
    if (any_get(s->mod, s->key, s->other, sizeof s->other) < 0) snprintf(s->other, sizeof s->other, "%s", f->def);
    snprintf(s->then, sizeof s->then, "%s", s->other);
    if (!strcmp(f->type, "bool")) { strcpy(s->then, "1"); strcpy(s->other, "0"); }
    else if (!value_step(f, s->then, sizeof s->then, 1)) value_step(f, s->then, sizeof s->then, -1);
    s->keep = 0;
}

/* ---- screens --------------------------------------------------------------- */

typedef struct {
    const char *title, *status, *hint;
    tg_ui_item it[ROWS_MAX];
    int what[ROWS_MAX];         /* the row's meaning to its screen */
    char text[ROWS_MAX][3][160];
    int n, sel;
} view_t;

static tg_ui_item *row(view_t *v, int kind, int what, const char *label) {
    static tg_ui_item spare;
    if (v->n == ROWS_MAX) return &spare;
    tg_ui_item *it = &v->it[v->n];
    memset(it, 0, sizeof *it);
    it->kind = kind;
    snprintf(v->text[v->n][0], sizeof v->text[0][0], "%s", label);
    it->label = v->text[v->n][0];
    v->what[v->n++] = what;
    return it;
}
static void row_value(view_t *v, tg_ui_item *it, const char *s) {
    if (it < v->it || it >= v->it + ROWS_MAX) return;
    char *t = v->text[it - v->it][1];
    snprintf(t, sizeof v->text[0][1], "%s", s);
    it->value = t;
}
static void row_detail(view_t *v, tg_ui_item *it, const char *s) {
    if (it < v->it || it >= v->it + ROWS_MAX) return;
    char *t = v->text[it - v->it][2];
    snprintf(t, sizeof v->text[0][2], "%s", s);
    it->detail = t;
}

static void show(view_t *v) {
    static const tg_ui_tab tabs[] = { { .label = "Triggers", .icon = TG_ICON_SETTINGS } };
    static const tg_ui_line gone = { "Not running", "restart UI", TG_UI_DOT_RED };
    tg_ui_line live[2] = {
        { "Drone", g_signals[T_CONNECTED] < 0 ? "unknown" : g_signals[T_CONNECTED] ? "connected" : "no link",
          g_signals[T_CONNECTED] == 1 ? TG_UI_DOT_GREEN : TG_UI_DOT_GREY },
        { "Motors", g_signals[T_ARMED] < 0 ? "unknown" : g_signals[T_ARMED] ? "armed" : "off",
          g_signals[T_ARMED] == 1 ? TG_UI_DOT_GREEN : TG_UI_DOT_GREY },
    };
    v->sel = tg_ui_move(v->it, v->n, v->sel, 0);
    if (v->sel < 0) v->sel = 0;
    tg_ui_screen s = {
        .tabs = tabs, .ntabs = 1, .focus = 1, .dim_rail = 1,
        .head = { v->title, g_note, g_note_failed, v->status },
        .live = g_live ? live : &gone, .nlive = g_live ? 2 : 1,
        .items = v->it, .n = v->n, .sel = v->sel, .hint = v->hint,
    };
    tg_ui_pane(U, &s);
    tg_ui_present(U);
}

/* Wait for a key for this view: UP and DOWN are done here. TG_UI_NONE: draw again (the live state changed). */
static int view_key(view_t *v) {
    int64_t note_end = g_note ? tgc_mono_ms() + NOTE_MS : 0;
    for (;;) {
        int k = tg_ui_key(U, POLL_MS);
        if (k == TG_UI_EXIT) g_exit = 1;
        if (k == TG_UI_UP || k == TG_UI_DOWN) {
            int to = tg_ui_move(v->it, v->n, v->sel, k == TG_UI_UP ? -1 : 1);
            if (to >= 0) v->sel = to;
            g_note = NULL;
            show(v);
            continue;
        }
        if (k != TG_UI_NONE) { g_note = NULL; return k; }
        int changed = live_load() | (tg_ui_load_palette(U) > 0);
        if (note_end && tgc_mono_ms() >= note_end) { g_note = NULL; changed = 1; note_end = 0; }
        if (changed) return TG_UI_NONE;
    }
}

/* A full-width list: names of settings do not fit the toolkit's dropdown. The index, or -1. */
static int choose(const char *title, const char *const *names, const char *const *details, int n, int cur) {
    static view_t v;
    v.sel = cur > 0 ? cur : 0;
    for (;;) {
        v.n = 0;
        v.title = title;
        v.status = NULL;
        v.hint = "BACK  cancel";
        for (int i = 0; i < n; i++) {
            tg_ui_item *it = row(&v, TG_ITEM_ACTION, i, names[i]);
            if (details && details[i]) row_detail(&v, it, details[i]);
        }
        if (!v.n) row(&v, TG_ITEM_NOTE, -1, "Nothing to choose here.");
        show(&v);
        int k = view_key(&v);
        if (g_exit || k == TG_UI_BACK || k == TG_UI_LEFT) return -1;
        if ((k == TG_UI_OK || k == TG_UI_RIGHT) && n) return v.what[v.sel];
    }
}

/* ---- picking --------------------------------------------------------------- */

/* one of the steps, or -1 */
static int pick_step(const char *title, const char *fmt, const int *steps, int n, int now) {
    char text[16][24];
    const char *a[16];
    int cur = 0;
    for (int i = 0; i < n; i++) {
        snprintf(text[i], sizeof text[i], fmt, steps[i]);
        a[i] = text[i];
        if (steps[i] == now) cur = i;
    }
    int i = choose(title, a, NULL, n, cur);
    return i < 0 ? -1 : steps[i];
}

/* A mod with something to set, or to read. Its index, or -1. */
static int pick_mod(const char *now, int reads) {
    const char *names[MODS_MAX];
    int at[MODS_MAX], n = 0, cur = 0;
    for (int i = 0; i < g_nmods; i++) {
        if (!(reads ? g_mods[i].reads : g_mods[i].sets)) continue;
        if (!strcmp(g_mods[i].id, now)) cur = n;
        names[n] = g_mods[i].name;
        at[n++] = i;
    }
    int k = choose("Choose a mod", names, NULL, n, cur);
    return k < 0 ? -1 : at[k];
}

/* Another mod's setting as a trigger: whose, which, its value. */
static int pick_state(rule_cond *c, const rule_cond *old) {
    static tgc_cfg_field f[FIELDS_MAX];
    static char text[ROWS_MAX][64], value[ROWS_MAX][RULE_VALUE];
    const char *names[ROWS_MAX];
    int at[FIELDS_MAX], n = 0, cur = 0, m = pick_mod(old->mod, 1);
    if (m < 0) return -1;
    for (int i = 0, count = fields_of(g_mods[m].id, f, FIELDS_MAX); i < count; i++) {
        if (!can_read(&f[i])) continue;
        if (!strcmp(old->mod, g_mods[m].id) && !strcmp(old->key, f[i].key)) cur = n;
        names[n] = f[i].label;
        at[n++] = i;
    }
    int k = choose(g_mods[m].name, names, NULL, n, cur);
    if (k < 0) return -1;
    const tgc_cfg_field *w = &f[at[k]];
    int number = !strcmp(w->type, "int");
    n = 0;
    if (number) {
        int lo = option_int(w, 0, 0), hi = option_int(w, 1, 100), step = option_int(w, 2, 1);
        if (step < 1) step = 1;
        int skip = ((hi - lo) / step + ROWS_MAX) / ROWS_MAX;        /* so many of its steps to a row */
        for (int v = lo; v <= hi && n < ROWS_MAX; v += step * skip) snprintf(value[n++], sizeof value[0], "%d", v);
    } else if (!strcmp(w->type, "bool")) { strcpy(value[n++], "1"); strcpy(value[n++], "0"); }
    else while (n < ROWS_MAX && option(w, n, value[n], sizeof value[0])) n++;
    cur = 0;
    for (int i = 0; i < n; i++) {
        char t[TGC_CFG_VALUE + 24];
        value_text(w, value[i], t, sizeof t);
        snprintf(text[i], sizeof text[i], "%s%.48s", number ? "At least " : "", t);
        names[i] = text[i];
        if (!strcmp(old->text, value[i])) cur = i;
    }
    int i = choose(w->label, names, NULL, n, cur);
    if (i < 0) return -1;
    snprintf(c->mod, sizeof c->mod, "%s", g_mods[m].id);
    snprintf(c->key, sizeof c->key, "%s", w->key);
    snprintf(c->text, sizeof c->text, "%s", value[i]);
    return 0;
}

static int pick_trigger(rule_cond *c) {
    static const char *const about[T_COUNT] = {
        [T_CONNECTED] = "The video link to a drone or air unit is up",
        [T_ARMED] = "The motors run",
        [T_AIRCRAFT] = "Which drone or air unit is connected",
        [T_GOGGLES_REC] = "The goggles record to their SD card",
        [T_AIR_REC] = "The drone or air unit records",
        [T_REAL_VIEW] = "The front cameras' view is open",
        [T_ANALOG] = "The Analog mod receives instead of O4",
        [T_BATTERY] = "The charge of the goggles' battery",
        [T_RC] = "A switch or stick, through the ELRS Joy mod. Turn StickTime off",
        [T_RC_LINK] = "ELRS Joy receives the controller. Turn StickTime off",
        [T_SETTING] = "Another mod is switched on, or one of its settings is so",
        [T_OSD] = "The drone's OSD shows a flight mode or a warning (Betaflight, INAV)",
        [T_FLIGHT] = "Minutes since the motors were armed",
        [T_CHARGING] = "The goggles' battery charges",
        [T_TEMP] = "The processor's temperature",
    };
    const char *names[T_COUNT];
    for (int i = 0; i < T_COUNT; i++) names[i] = TRIGGERS[i].label;
    int t = choose("Choose a trigger", names, about, T_COUNT, c->trigger < T_COUNT ? c->trigger : 0);
    if (t < 0) return -1;
    rule_cond c2 = { .trigger = t, .neg = c->trigger == t ? c->neg : 0 };
    const int arg = c->trigger == t ? c->arg : 0;
    if (t == T_AIRCRAFT) {
        const char *a[NAIRCRAFT];
        int cur = 0;
        for (int i = 0; i < NAIRCRAFT; i++) { a[i] = AIRCRAFT[i].name; if (AIRCRAFT[i].type == arg) cur = i; }
        int i = choose("Which drone", a, NULL, NAIRCRAFT, cur);
        if (i < 0) return -1;
        c2.arg = AIRCRAFT[i].type;
    } else if (t == T_BATTERY) {
        if ((c2.arg = pick_step("Goggles battery", "Below %d %%", BATTERY_STEPS, NBATTERY, arg ? arg : 30)) < 0) return -1;
    } else if (t == T_FLIGHT) {
        if ((c2.arg = pick_step("Flight time", "Over %d min", FLIGHT_STEPS, NFLIGHT, arg ? arg : 3)) < 0) return -1;
    } else if (t == T_TEMP) {
        if ((c2.arg = pick_step("Goggles temperature", "Over %d °C", TEMP_STEPS, NTEMP, arg ? arg : 75)) < 0) return -1;
    } else if (t == T_OSD) {
        int cur = 0;
        for (int i = 0; i < NOSD && c->trigger == t; i++) if (!strcmp(OSD_TEXTS[i], c->text)) cur = i;
        int i = choose("The OSD shows", OSD_TEXTS, NULL, NOSD, cur);
        if (i < 0) return -1;
        strcpy(c2.text, OSD_TEXTS[i]);
    } else if (t == T_RC) {
        static const char *const sticks[] = { "roll", "pitch", "throttle", "yaw" };
        static const char *const where[] = { "Low", "Middle", "High" };
        char text[RC_CHANNELS][32];
        const char *a[RC_CHANNELS];
        for (int i = 0; i < RC_CHANNELS; i++) {
            snprintf(text[i], sizeof text[i], i < 4 ? "CH%d (%s)" : "CH%d", i + 1, i < 4 ? sticks[i] : "");
            a[i] = text[i];
        }
        int i = choose("Which channel", a, NULL, RC_CHANNELS, arg ? arg - 1 : 4);
        if (i < 0) return -1;
        int p = choose("In which position", where, NULL, 3, arg ? c->pos - 1 : 2);
        if (p < 0) return -1;
        c2.arg = i + 1;
        c2.pos = p + 1;
    } else if (t == T_SETTING && pick_state(&c2, c) < 0) return -1;
    *c = c2;
    return 0;
}

static int pick_setting(rule_set *s, const rule_t *r) {
    static tgc_cfg_field f[FIELDS_MAX];
    static char now[FIELDS_MAX][64];
    const char *names[FIELDS_MAX], *details[FIELDS_MAX];
    int at[FIELDS_MAX], cur = 0, m = pick_mod(s->mod, 0);
    if (m < 0) return -1;
    int count = fields_of(g_mods[m].id, f, FIELDS_MAX), n = 0;
    for (int i = 0; i < count; i++) {
        if (!can_set(&f[i])) continue;
        int taken = 0;          /* one rule cannot want two values of a setting */
        for (int k = 0; k < r->nsets; k++)
            taken |= &r->s[k] != s && !strcmp(r->s[k].mod, g_mods[m].id) && !strcmp(r->s[k].key, f[i].key);
        if (taken) continue;
        char v[TGC_CFG_VALUE], t[TGC_CFG_VALUE + 24];
        if (any_get(g_mods[m].id, f[i].key, v, sizeof v) < 0) snprintf(v, sizeof v, "%s", f[i].def);
        value_text(&f[i], v, t, sizeof t);
        snprintf(now[n], sizeof now[n], "Now: %.50s", t);
        if (!strcmp(s->mod, g_mods[m].id) && !strcmp(s->key, f[i].key)) cur = n;
        if (!strcmp(f[i].type, "action")) strcpy(now[n], "Once, each time the triggers are met");
        details[n] = now[n];
        names[n] = f[i].label;
        at[n++] = i;
    }
    int k = choose(g_mods[m].name, names, details, n, cur);
    if (k < 0) return -1;
    if (!strcmp(s->mod, g_mods[m].id) && !strcmp(s->key, f[at[k]].key)) return 0;
    snprintf(s->mod, sizeof s->mod, "%s", g_mods[m].id);
    snprintf(s->key, sizeof s->key, "%s", f[at[k]].key);
    set_defaults(s, &f[at[k]]);
    return 0;
}

/* ---- one setting of a rule -------------------------------------------------- */

static void drop_set(rule_t *r, int i) {
    memmove(&r->s[i], &r->s[i + 1], (size_t)(r->nsets - i - 1) * sizeof r->s[0]);
    r->nsets--;
}
static void drop_cond(rule_t *r, int i) {
    memmove(&r->c[i], &r->c[i + 1], (size_t)(r->nconds - i - 1) * sizeof r->c[0]);
    r->nconds--;
}

/* left and right through the values; `other` has one more, before the first: leave it as it is */
static void set_step(rule_set *s, const tgc_cfg_field *f, int other, int dir) {
    if (!other) { value_step(f, s->then, sizeof s->then, dir); return; }
    char first[RULE_VALUE], last[RULE_VALUE];
    if (!strcmp(f->type, "bool")) { strcpy(first, "0"); strcpy(last, "1"); }
    else if (!strcmp(f->type, "int")) {
        int lo = option_int(f, 0, 0), hi = option_int(f, 1, 100), step = option_int(f, 2, 1);
        snprintf(first, sizeof first, "%d", lo);
        snprintf(last, sizeof last, "%d", step > 0 ? lo + (hi - lo) / step * step : hi);
    } else {
        if (!option(f, 0, first, sizeof first)) return;
        for (int i = 0; option(f, i, last, sizeof last); i++) {}
    }
    if (s->keep) { s->keep = 0; strcpy(s->other, dir > 0 ? first : last); }
    else if (!strcmp(s->other, dir > 0 ? last : first)) s->keep = 1;
    else if (!value_step(f, s->other, sizeof s->other, dir)) s->keep = 1;
}

static void edit_set(rule_t *r, int i) {
    enum { WHICH, THEN, OTHER, REMOVE };
    static view_t v;
    v.sel = *r->s[i].key != '!';
    while (!g_exit) {
        rule_set *s = &r->s[i];
        tgc_cfg_field f;
        char t[TGC_CFG_VALUE + 32];
        int known = any_field(s->mod, s->key, &f);
        v.n = 0;
        v.title = mod_name(s->mod);
        v.status = NULL;
        v.hint = "BACK  done";
        tg_ui_item *it = row(&v, TG_ITEM_SUBMENU, WHICH, known ? f.label : s->key);
        row_detail(&v, it, known ? "Change another setting instead" : "Not installed: this does nothing. OK chooses another");
        if (known && *s->key != '!') {
            it = row(&v, TG_ITEM_CHOICE, THEN, "While the rule applies");
            value_text(&f, s->then, t, sizeof t);
            row_value(&v, it, t);
            it = row(&v, TG_ITEM_CHOICE, OTHER, "Otherwise");
            value_text(&f, s->other, t, sizeof t);
            row_value(&v, it, s->keep ? "Leave as it is" : t);
        }
        row(&v, TG_ITEM_ACTION, REMOVE, "Remove from the rule")->danger = 1;
        show(&v);
        int k = view_key(&v), what = v.what[v.sel];
        if (k == TG_UI_BACK) return;
        if (what == THEN || what == OTHER) {
            if (k == TG_UI_LEFT || k == TG_UI_RIGHT || k == TG_UI_OK) set_step(s, &f, what == OTHER, k == TG_UI_LEFT ? -1 : 1);
        } else if (k == TG_UI_LEFT) return;
        else if (k == TG_UI_OK || k == TG_UI_RIGHT) {
            if (what == WHICH) pick_setting(s, r);
            else if (k == TG_UI_OK) { drop_set(r, i); return; }
        }
    }
}

/* ---- one rule ---------------------------------------------------------------- */

static int complete(const rule_t *r) { return r->nconds && r->nsets; }

/* The trigger's row: OK changes or removes it, left and right turn it round. */
static void cond_menu(rule_t *r, int i) {
    static const char *const opts[] = { "Choose another trigger", "Remove this trigger" };
    char label[96];
    cond_label(&r->c[i], label, sizeof label);
    int k = tg_ui_dropdown(U, label, opts, 2, 0);
    if (k == -2) g_exit = 1;
    else if (k == 0) pick_trigger(&r->c[i]);
    else if (k == 1) drop_cond(r, i);
}

static void edit_rule(int index) {
    enum { ON, MATCH, ADD_COND, ADD_SET, MODE, UP, DELETE, COND = 100, SET = 200 };
    static view_t v;
    v.sel = 0;
    while (!g_exit) {
        rule_t *r = &g_rules.r[index];
        char title[32], t[2 * RULE_VALUE + 64], a[TGC_CFG_VALUE + 24], b[TGC_CFG_VALUE + 24];
        snprintf(title, sizeof title, "Rule %d", index + 1);
        v.n = 0;
        v.title = title;
        rules_loops(&g_rules);
        v.status = r->loop ? "it changes its own trigger: does nothing" : complete(r) ? NULL : "not complete yet";
        v.hint = "BACK  save";
        tg_ui_item *it = row(&v, TG_ITEM_TOGGLE, ON, "Rule is on");
        row_value(&v, it, r->on ? "1" : "0");
        row(&v, TG_ITEM_HEADER, -1, "WHEN");
        if (r->nconds > 1) {
            it = row(&v, TG_ITEM_CHOICE, MATCH, "Triggers needed");
            row_value(&v, it, r->any ? "any (OR)" : "all (AND)");
        }
        for (int i = 0; i < r->nconds; i++) {
            const rule_cond *c = &r->c[i];
            cond_label(c, t, sizeof t);
            it = row(&v, TG_ITEM_CHOICE, COND + i, t);
            cond_value(c, t, sizeof t);
            row_value(&v, it, t);
        }
        int rc = 0;
        for (int i = 0; i < r->nconds; i++) rc |= r->c[i].trigger == T_RC || r->c[i].trigger == T_RC_LINK;
        if (rc) row(&v, TG_ITEM_NOTE, -1, STICKTIME);
        if (r->nconds < CONDS_MAX) row(&v, TG_ITEM_ACTION, ADD_COND, r->nconds ? "Add another trigger" : "Add a trigger");
        row(&v, TG_ITEM_HEADER, -1, "THEN SET");
        for (int i = 0; i < r->nsets; i++) {
            const rule_set *s = &r->s[i];
            tgc_cfg_field f;
            int known = any_field(s->mod, s->key, &f);
            it = row(&v, TG_ITEM_SUBMENU, SET + i, known ? f.label : s->key);
            value_text(known ? &f : NULL, s->then, a, sizeof a);
            value_text(known ? &f : NULL, s->other, b, sizeof b);
            snprintf(t, sizeof t, "%s  ·  otherwise %s%s", mod_name(s->mod), *s->key == '!' ? "nothing" : s->keep ? "left as it is" : b, known ? "" : "  ·  not installed");
            row_detail(&v, it, t);
            row_value(&v, it, a);
        }
        if (r->nsets < SETS_MAX) row(&v, TG_ITEM_ACTION, ADD_SET, r->nsets ? "Add another setting" : "Add a setting");
        row(&v, TG_ITEM_HEADER, -1, "THIS RULE");
        it = row(&v, TG_ITEM_CHOICE, MODE, "Applies");
        row_value(&v, it, r->toggle ? "on / off each time" : "while met");
        row_detail(&v, it, r->toggle ? "The triggers switch it on, and off the next time, as a button" : "As long as the triggers are met");
        if (index) row_detail(&v, row(&v, TG_ITEM_ACTION, UP, "Move up"), "The first rule that applies decides a setting");
        row(&v, TG_ITEM_ACTION, DELETE, "Delete this rule")->danger = 1;
        show(&v);

        int k = view_key(&v), what = v.what[v.sel], ok = k == TG_UI_OK || k == TG_UI_RIGHT;
        if (k == TG_UI_BACK) break;
        if (k == TG_UI_NONE) continue;
        if (what == ON && (ok || k == TG_UI_LEFT)) r->on = !r->on;
        else if (what == MATCH && (ok || k == TG_UI_LEFT)) r->any = !r->any;
        else if (what == MODE && (ok || k == TG_UI_LEFT)) r->toggle = !r->toggle;
        else if (what >= SET && ok) edit_set(r, what - SET);
        else if (what >= COND && what < SET) {
            if (k == TG_UI_OK) cond_menu(r, what - COND);
            else r->c[what - COND].neg = !r->c[what - COND].neg;
        } else if (k == TG_UI_LEFT) break;
        else if (what == ADD_COND && ok) {
            rule_cond c = { .trigger = r->nconds ? T_UNKNOWN : T_CONNECTED };
            if (pick_trigger(&c) == 0) {
                r->c[r->nconds++] = c;
                v.sel = 1 + (r->nconds > 1) + r->nconds;        /* on the new one: right turns it round */
            }
        } else if (what == ADD_SET && ok) {
            rule_set s;
            memset(&s, 0, sizeof s);
            if (r->nsets) snprintf(s.mod, sizeof s.mod, "%s", r->s[r->nsets - 1].mod);
            if (pick_setting(&s, r) == 0) { r->s[r->nsets++] = s; if (*s.key != '!') edit_set(r, r->nsets - 1); }
        } else if (what == UP && k == TG_UI_OK) {
            static rule_t tmp;
            tmp = g_rules.r[index - 1];
            g_rules.r[index - 1] = g_rules.r[index];
            g_rules.r[index--] = tmp;
        } else if (what == DELETE && k == TG_UI_OK) {
            int yes = tg_ui_dialog(U, "Delete this rule?", "Settings it holds now go back to their otherwise value.", "Delete", "Keep", 1);
            if (yes < 0) g_exit = 1;
            if (yes != 1) continue;
            memmove(&g_rules.r[index], &g_rules.r[index + 1], (size_t)(g_rules.n - index - 1) * sizeof g_rules.r[0]);
            g_rules.n--;
            rules_save();
            return;
        }
    }
    rule_t *r = &g_rules.r[index];
    if (!r->nconds && !r->nsets && index == g_rules.n - 1) g_rules.n--;     /* left before it was anything */
    rules_save();
}

/* ---- the list of rules -------------------------------------------------------- */

static void rule_title(const rule_t *r, char *out, size_t n) {
    if (!r->nconds) { snprintf(out, n, "No trigger yet"); return; }
    size_t len = 0;
    out[0] = 0;
    for (int i = 0; i < r->nconds && len < n; i++) {
        char t[194];
        char what[96], is[96];
        cond_label(&r->c[i], what, sizeof what);
        cond_value(&r->c[i], is, sizeof is);
        snprintf(t, sizeof t, "%s %s", what, is);
        len += (size_t)snprintf(out + len, n - len, "%s%s", i ? r->any ? " or " : " and " : "", t);
    }
}

static void rule_detail(const rule_t *r, char *out, size_t n) {
    if (!r->nsets) { snprintf(out, n, "No setting yet"); return; }
    tgc_cfg_field f;
    char v[TGC_CFG_VALUE + 24];
    const rule_set *s = &r->s[0];
    int known = any_field(s->mod, s->key, &f);
    value_text(known ? &f : NULL, s->then, v, sizeof v);
    int len = snprintf(out, n, "%s: %s", known ? f.label : s->key, v);
    if (r->nsets > 1 && len > 0 && (size_t)len < n) snprintf(out + len, n - (size_t)len, "  ·  %d more", r->nsets - 1);
}

int main(void) {
    enum { NEW = 1000 };
    static view_t v;
    g_live = -1;
    int bad = rules_load() < 0;
    entries_load(MOD_ID);
    mods_load();
    live_load();
    U = tg_ui_open_popup(MOD_ID);
    if (!U) return 1;
    tg_ui_load_palette(U);
    tg_ui_key_sounds(U);
    if (bad && tg_ui_dialog(U, "The rules cannot be read", "The file with the rules is damaged. Start with no rules? The old file is replaced once you save one.",
                            "Start anew", "Close", 1) != 1) { tg_ui_close(U); return 0; }
    while (!g_exit) {
        v.n = 0;
        v.title = "Triggers";
        v.status = NULL;
        v.hint = "BACK  close";
        rules_loops(&g_rules);
        for (int i = 0; i < g_rules.n; i++) {
            const rule_t *r = &g_rules.r[i];
            char t[160];
            rule_title(r, t, sizeof t);
            tg_ui_item *it = row(&v, TG_ITEM_SUBMENU, i, t);
            rule_detail(r, t, sizeof t);
            row_detail(&v, it, t);
            const int held = r->on && complete(r) && g_held[i] == 1;
            it->dot = held ? TG_UI_DOT_GREEN : TG_UI_DOT_GREY;
            row_value(&v, it, !r->on ? "off" : !complete(r) ? "not complete" : r->loop ? "changes itself" : held ? "active" : "");
        }
        if (!g_rules.n) row(&v, TG_ITEM_NOTE, -1, "A rule changes other mods' settings while its triggers are met.");
        if (g_rules.n < RULES_MAX) row(&v, TG_ITEM_ACTION, NEW, "New rule");
        show(&v);
        int k = view_key(&v), what = v.what[v.sel];
        if (k == TG_UI_BACK || k == TG_UI_LEFT) break;
        if (k != TG_UI_OK && k != TG_UI_RIGHT) continue;
        if (what == NEW) {
            what = g_rules.n++;
            memset(&g_rules.r[what], 0, sizeof g_rules.r[0]);
            g_rules.r[what].on = 1;
        }
        edit_rule(what);
    }
    tg_ui_close(U);
    return 0;
}
