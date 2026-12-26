/*
 * entries.h — the menu entries of other mods as settings: a mod's switch (menu kind "toggle") is a bool
 * with the key "@<n>", an action is "!<n>", n being the entry's number in its mod.json. They come from
 * the installed version's menu file, and are started the way the console starts them: with a launch
 * request to core.menu. Shared by the engine and the editor.
 *
 * SPDX-License-Identifier: AGPL-3.0-or-later
 */
#ifndef TRIGGERS_ENTRIES_H
#define TRIGGERS_ENTRIES_H

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "tg_contract.h"
#include "tg_request.h"
#include "tg_status.h"
#include "tgc.h"

typedef struct { char mod[34], key[40], label[64], state[96]; } entry_t;
static entry_t g_entry[TG_LIMIT_MENU_ENTRIES];
static int g_nentries;

static void entries_load(const char *self) {
    static char text[TG_LIMIT_MENU_ENTRIES * 1024];
    char p[TGC_PATH_MAX], abs[TGC_PATH_MAX];
    g_nentries = 0;
    snprintf(abs, sizeof abs, "%s/%s", tgc_current_dir(), TG_FILE_MENU);
    if (tgc_read(tgc_path(p, sizeof p, abs), text, sizeof text) < 0) return;
    /* id, priority, label, subtitle, icon, run, args, kind, state */
    for (char *line = text, *next; line && *line && g_nentries < TG_LIMIT_MENU_ENTRIES; line = next) {
        next = strchr(line, '\n');
        if (next) *next++ = 0;
        char *t[9], *rest = line;
        int n = 0;
        while (n < 9 && (t[n] = strsep(&rest, "\t"))) n++;
        char *dot = strrchr(t[0], '.');
        if (n < 8 || !dot || !strncmp(t[0], "core.", 5)) continue;
        int toggle = !strcmp(t[7], "toggle") && n == 9 && *t[8] && !strstr(t[8], "..");
        if (!toggle && strcmp(t[7], "action")) continue;
        *dot = 0;
        if (!strcmp(t[0], self)) continue;
        entry_t *e = &g_entry[g_nentries++];
        snprintf(e->mod, sizeof e->mod, "%s", t[0]);
        snprintf(e->key, sizeof e->key, "%c%s", toggle ? '@' : '!', dot + 1);
        snprintf(e->label, sizeof e->label, "%s: %s", toggle ? "Switch" : "Run", t[2]);
        snprintf(e->state, sizeof e->state, "%s", toggle ? t[8] : "");
    }
}

static const entry_t *entry_find(const char *mod, const char *key) {
    for (int i = 0; i < g_nentries; i++)
        if (!strcmp(g_entry[i].mod, mod) && !strcmp(g_entry[i].key, key)) return &g_entry[i];
    return NULL;
}

static void entry_field(const entry_t *e, tgc_cfg_field *f) {
    memset(f, 0, sizeof *f);
    snprintf(f->type, sizeof f->type, "%s", *e->key == '@' ? "bool" : "action");
    snprintf(f->key, sizeof f->key, "%s", e->key);
    snprintf(f->label, sizeof f->label, "%s", e->label);
    strcpy(f->def, "0");
    f->live = 1;
}

/* on while the process its state file names lives, as the console shows it */
static int entry_on(const entry_t *e) {
    char p[TGC_PATH_MAX], b[1024];
    tg_status s;
    if (tg_status_read(tgc_join(p, sizeof p, TG_PATH_RUN, e->state), b, sizeof b) < 0) return 0;
    tg_status_parse(b, &s);
    if (!s.pid) s.pid = strtol(b, NULL, 10);
    return s.pid > 1 && tg_status_writer_alive(&s);
}

/* a press on it: 0, or -1 with errno */
static inline int entry_press(const entry_t *e) {
    char prefix[TGC_PATH_MAX], path[TG_REQUEST_PATH], line[96];
    /* Screen Cast is a switch only for a press on the goggles; a request says which way */
    const char *arg = strcmp(e->mod, "screencast") || *e->key != '@' ? "" : entry_on(e) ? " --stop" : " --network";
    int n = snprintf(line, sizeof line, "%s.%s%s\n", e->mod, e->key + 1, arg);
    tgc_join(prefix, sizeof prefix, TG_PATH_RUN, TG_FILE_LAUNCH);
    return tg_request_put(prefix, "triggers", line, (size_t)n, path, sizeof path);
}

/* tgc_cfg_field_get and tgc_cfg_get, entries included */
static int any_field(const char *mod, const char *key, tgc_cfg_field *f) {
    if (*key != '@' && *key != '!') return tgc_cfg_field_get(mod, key, f);
    const entry_t *e = entry_find(mod, key);
    if (e) entry_field(e, f);
    return e != NULL;
}
static int any_get(const char *mod, const char *key, char *out, size_t n) {
    if (*key != '@' && *key != '!') return tgc_cfg_get(mod, key, out, n);
    const entry_t *e = entry_find(mod, key);
    return e ? snprintf(out, n, "%d", *key == '@' && entry_on(e)) : -1;
}

#endif
