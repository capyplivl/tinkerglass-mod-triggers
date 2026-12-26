/*
 * triggers — changes other mods' settings when something happens (Goggles 3, fw 01.00.1600).
 *
 * Two halves. The UI's thread reads DJI's own state four times a second (sample()): Embedded Wizard
 * objects may only be touched there. A thread of ours does the rest, since it writes files: it
 * reads the rules (rules.h), decides which apply and stores the settings that follow, through
 * tinkerglass's own tgc_cfg_set; the mod a setting belongs to hears of it as it does of a change in
 * the console.
 *
 * A setting is written only when what the rules want of it changes, so a change made by hand
 * stays until a rule next starts or stops applying.
 *
 * SPDX-License-Identifier: AGPL-3.0-or-later
 */
#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif
#include <errno.h>
#include <fcntl.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/file.h>
#include <time.h>
#include <unistd.h>

#include "tg.h"
#include "tg_status.h"
#include "tg_sym.h"
#include "tgc.h"
#include "rules.h"
#include "entries.h"
#include "rc.h"

TG_MOD("triggers");

#define EXPORT __attribute__((visibility("default")))
#define TICK_MS 250
#define RC_TICK_MS 100          /* while a rule listens to the controller */
#define BATTERY_MS 10000        /* DJI logs it about every two seconds */
#define TEMP_MS 5000
#define SETTING_MS 500
#define SAME_FLIGHT_MS 5000     /* a link lost for less does not start the flight time anew */
#define PRESS_MS 10000          /* a mod's switch may take so long to follow */
#define SOC_MONITOR "/sys/devices/platform/soc/f8100000.apb/f8046000.omc"
#define ANALOG_MS 1000
#define RETRY_MS 5000
#define BATCH 32                /* tgc_cfg_set's most keys */

static const tg_host *H;
static int g_active;                    /* the symbols are there: sample() may run */
static int g_signal[T_COUNT];           /* written by the UI's thread */
static int g_reload = 1;                /* the rules or our settings changed */

/* ---- DJI's state (UI thread) ---------------------------------------------- */

static struct {
    int (*count)(void *);
    void *(*at)(void *, int);
    void *(*auto_obj)(void *, void *);
    void *vmt_osd;
    void *status, *status_class;
    int (*connected)(void *), (*motors)(void *);
    void *product, *product_class;
    int (*product_type)(void *);
    void **recorder, **camera;          /* the instances DJI makes; never made by us */
    int (*recorder_state)(void *), (*camera_state)(void *);
    void *(*vst)(void);
    int (*vst_state)(void *);
} U;

/* RecordManager::getRecState: 1 idle, 2 starting, 3 recording, 4 stopping. CameraManager's: 1 and 2
 * are what DJI's checkIsRecording() takes for recording (both as the Bookmark Recording mod found). */
#define GOGGLES_RECORDS(s) ((s) == 2 || (s) == 3)
#define DRONE_RECORDS(s)   ((s) == 1 || (s) == 2)

static void put(int trigger, int v) { __atomic_store_n(&g_signal[trigger], v, __ATOMIC_RELAXED); }

static int has_osd(void *root) {
    for (int i = 0, n = U.count(root); i < n; i++) {
        void *v = U.at(root, i);
        if (v && *(void **)v == U.vmt_osd) return 1;
    }
    return 0;
}

static void sample(void *root) {
    /* before the UI has built its OSD its objects are not to be asked for */
    if (!root || !has_osd(root)) return;
    void *s = U.connected ? U.auto_obj(U.status, U.status_class) : NULL;
    if (s) {
        const int link = (U.connected(s) & 0xff) != 0;
        put(T_CONNECTED, link);
        if (U.motors) put(T_ARMED, link && (U.motors(s) & 0xff));
        void *p = link && U.product_type ? U.auto_obj(U.product, U.product_class) : NULL;
        if (!link) put(T_AIRCRAFT, U.product_type ? 0 : -1);
        else if (p) put(T_AIRCRAFT, U.product_type(p));
        if (U.camera_state) put(T_AIR_REC, link && *U.camera && DRONE_RECORDS(U.camera_state(*U.camera)));
    }
    if (U.recorder_state) put(T_GOGGLES_REC, *U.recorder && GOGGLES_RECORDS(U.recorder_state(*U.recorder)));
    if (U.vst_state) {
        void *m = U.vst();
        if (m) put(T_REAL_VIEW, U.vst_state(m) & 1);
    }
}

/* every round of the UI's loop, as core.display and other mods chain it */
EXPORT int CoreRoot__DoesNeedUpdate(void *root) {
    static int (*real)(void *);
    static int64_t next;
    if (!real) real = (int (*)(void *))tg_sym_next("CoreRoot__DoesNeedUpdate", NULL);
    if (__atomic_load_n(&g_active, __ATOMIC_ACQUIRE)) {
        int64_t now = tgc_mono_ms();
        if (now >= next) { next = now + TICK_MS; sample(root); }
    }
    return real ? real(root) : 0;
}

/* ---- the flight controller's OSD (DJI's display-port thread) ---------------- */

/* dji_glasses hands every display-port message to DisplayPortProcess, which draws it: 0x14 bytes of
 * header (the length last), then MSP's: 2 clear, 3 write (row, column, attribute, text), 4 draw. Read
 * on its way through, as the HUD mod does; the other mods in this chain and DJI get it unchanged. */
#define OSD_ROWS 24
#define OSD_COLS 64
#define OSD_STALE_MS 3000       /* nothing written for so long: no flight controller there */
#define OSD_SETTLED_MS 150
static pthread_mutex_t g_osd_mu = PTHREAD_MUTEX_INITIALIZER;
static char g_draft[OSD_ROWS][OSD_COLS + 1], g_osd[OSD_ROWS][OSD_COLS + 1];     /* being written, and the last whole one */
static int64_t g_osd_at;
static int g_osd_open, g_osd_used;

static void osd_commit(void) {
    if (g_osd_open) memcpy(g_osd, g_draft, sizeof g_osd);
    g_osd_open = 0;
}
static void osd_clear(char (*c)[OSD_COLS + 1]) {
    for (int i = 0; i < OSD_ROWS; i++) { memset(c[i], ' ', OSD_COLS); c[i][OSD_COLS] = 0; }
}

static void osd_feed(const unsigned char *msg, int64_t now) {
    uint32_t len;
    memcpy(&len, msg + 0x10, sizeof len);
    const unsigned char *d = msg + 0x14;
    if (!len || len > 4096 || d[0] < 2 || d[0] > 4) return;
    pthread_mutex_lock(&g_osd_mu);
    if (!g_osd_at || now - g_osd_at > OSD_STALE_MS) { osd_clear(g_draft); g_osd_open = 0; }
    if (d[0] == 4) osd_commit();
    else if (d[0] == 2) { osd_commit(); osd_clear(g_draft); }
    else if (len > 4 && d[1] < OSD_ROWS && d[2] < OSD_COLS) {
        for (uint32_t i = 4; i < len && d[2] + i - 4 < OSD_COLS; i++)
            g_draft[d[1]][d[2] + i - 4] = d[i] >= ' ' && d[i] < 0x7f ? (char)d[i] : ' ';
        g_osd_open = 1;
        g_osd_at = now;
    }
    pthread_mutex_unlock(&g_osd_mu);
}

EXPORT int DisplayPortProcess(void *self, void *msg, void *arg) {
    static int (*real)(void *, void *, void *);
    if (!real) real = (int (*)(void *, void *, void *))tg_sym_next("DisplayPortProcess", NULL);
    if (msg && __atomic_load_n(&g_osd_used, __ATOMIC_RELAXED)) osd_feed(msg, tgc_mono_ms());
    return real ? real(self, msg, arg) : 0;
}

static int letter(char c) { return (c >= '0' && c <= '9') || (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z'); }

/* the text as words of its own: AIR is not in AIRSPEED. 1, 0, or -1 without an OSD */
static int osd_shows(const char *text, int64_t now) {
    size_t n = strlen(text);
    int found = 0;
    pthread_mutex_lock(&g_osd_mu);
    int live = g_osd_at && now - g_osd_at <= OSD_STALE_MS;
    if (now - g_osd_at > OSD_SETTLED_MS) osd_commit();          /* one that never says "draw" */
    for (int i = 0; live && n && !found && i < OSD_ROWS; i++)
        for (const char *p = g_osd[i]; !found && (p = strcasestr(p, text)); p++)
            found = !(p > g_osd[i] && letter(p[-1]) && letter(*text)) && !(letter(p[n]) && letter(text[n - 1]));
    pthread_mutex_unlock(&g_osd_mu);
    return live ? found : -1;
}

/* Each trigger needs its own symbols; one that lacks them stays unknown and its rules do nothing. */
static void resolve(void) {
    *(void **)&U.count = tg_sym("CoreGroup_CountViews");
    *(void **)&U.at = tg_sym("CoreGroup_GetViewAtIndex");
    *(void **)&U.auto_obj = tg_sym("EwGetAutoObject");
    U.vmt_osd = tg_sym("__vmt_DuOSDView");
    if (!U.count || !U.at || !U.auto_obj || !U.vmt_osd) {
        TG_LOG(H, TG_WARN, "DJI's UI is not the expected one: most triggers do not work");
        return;
    }
    U.status = tg_sym("DuOSDgCommonStatus");
    U.status_class = tg_sym("__vmt_DuOSDCommonStatus");
    if (U.status && U.status_class) {
        *(void **)&U.connected = tg_sym("DuOSDCommonStatus_OnGetIsUavConnectedProp");
        *(void **)&U.motors = tg_sym("DuOSDCommonStatus_OnGetIsMotorUpProp");
    }
    U.product = tg_sym("DeviceMiscgProductType");
    U.product_class = tg_sym("__vmt_DeviceMiscProductType");
    if (U.product && U.product_class) *(void **)&U.product_type = tg_sym("DeviceMiscProductType_OnGetValue");
    U.recorder = tg_sym("_ZN13RecordManager9mInstanceE");
    if (U.recorder) *(void **)&U.recorder_state = tg_sym("_ZN13RecordManager11getRecStateEv");
    U.camera = tg_sym("_ZN13CameraManager9mInstanceE");
    if (U.camera) *(void **)&U.camera_state = tg_sym("_ZN13CameraManager20getCameraRecordStateEv");
    *(void **)&U.vst = tg_sym("_ZN10VstManager11getInstanceEv");
    if (U.vst) *(void **)&U.vst_state = tg_sym("_ZNK10VstManager11getVstStateEv");
    TG_LOG(H, TG_INFO, "triggers: drone %d, motors %d, type %d, recording %d, drone recording %d, Real View %d",
           !!U.connected, !!U.motors, !!U.product_type, !!U.recorder_state, !!U.camera_state, !!U.vst_state);
    __atomic_store_n(&g_active, 1, __ATOMIC_RELEASE);
}

/* ---- triggers that are read from files (our thread) ------------------------ */

static int rules_use(const rules_t *rs, int trigger) {
    for (int i = 0; i < rs->n; i++)
        for (int k = 0; rs->r[i].on && k < rs->r[i].nconds; k++)
            if (rs->r[i].c[k].trigger == trigger) return 1;
    return 0;
}

/* The Analog mod's service holds this lock while the radio is analog (its entry.c looks the same way). */
static int analog_runs(void) {
    char p[TGC_PATH_MAX];
    if (H->path(TG_PATH_KIND_DATA, "analog", p, (int)sizeof p - 16) < 0) return -1;
    strcat(p, "/service.lock");
    int fd = open(p, O_RDWR | O_CLOEXEC);
    if (fd < 0) return errno == ENOENT ? 0 : -1;
    int held = flock(fd, LOCK_SH | LOCK_NB) != 0;
    close(fd);
    return held;
}

/* The goggles' own charge in % and whether it charges, or -1: the pack MCU's last complete report in dji_sys's
 * log, as tgc_battery of SDK 1.9 reads it (the published platform is older). The log can grow by 30 KB/s: up to 1 MiB back. */
static int battery_read(int *charging) {
    char path[TGC_PATH_MAX];
    FILE *f = fopen(tgc_path(path, sizeof path, TG_PATH_BLACKBOX_LOG), "re");
    *charging = -1;
    if (!f) return -1;
    int soc = -1;
    long size = fseek(f, 0, SEEK_END) == 0 ? ftell(f) : 0;
    for (long want = 64 << 10; size > 0 && soc < 0 && want <= 1 << 20; want *= 4) {
        long take = size > want ? want : size;
        char *buf = malloc((size_t)take + 1);
        if (!buf || fseek(f, size - take, SEEK_SET) != 0) { free(buf); break; }
        size_t got = fread(buf, 1, (size_t)take, f);
        for (size_t i = 0; i < got; i++) if (!buf[i]) buf[i] = ' ';     /* a power cut can leave NULs */
        buf[got] = 0;
        for (char *q = strstr(buf, "real_soc:"); q && strchr(q, '\n'); q = strstr(q + 1, "real_soc:")) {
            int v;
            if (sscanf(q, "real_soc:%d", &v) != 1 || v < 0 || v > 100) continue;
            soc = v;
            const char *c = strstr(q, "bat_on_charge:");
            *charging = c && c < strchr(q, '\n') && sscanf(c, "bat_on_charge:%d", &v) == 1 ? v != 0 : -1;
        }
        free(buf);
        if (take == size) break;
    }
    fclose(f);
    return soc;
}

/* degrees C, the median of the SoC monitor's sensors as the console shows it from SDK 1.7 on, or -1 */
static int temp_read(void) {
    char rel[TGC_PATH_MAX], p[TGC_PATH_MAX], b[32];
    int t[8], n = 0;
    if (tgc_read(tgc_path(p, sizeof p, SOC_MONITOR "/start"), b, sizeof b) < 0 || atoi(b) == 0) return -1;
    for (; n < 8; n++) {
        snprintf(rel, sizeof rel, SOC_MONITOR "/temp%d", n);
        if (tgc_read(tgc_path(p, sizeof p, rel), b, sizeof b) <= 0) break;
        int v = atoi(b), i = n;
        for (; i > 0 && t[i - 1] > v; i--) t[i] = t[i - 1];
        t[i] = v;
    }
    int c = n ? (t[n / 2] + 500) / 1000 : -1;
    return c > 0 && c < 200 ? c : -1;
}

/* 1 when the setting is so (a number: at least so much), 0 not, -1 no such setting */
static int setting_is(const rule_cond *c) {
    tgc_cfg_field f;
    char v[TGC_CFG_VALUE];
    if (!any_field(c->mod, c->key, &f) || any_get(c->mod, c->key, v, sizeof v) < 0) return -1;
    return strcmp(f.type, "int") ? !strcmp(v, c->text) : atoi(v) >= atoi(c->text);
}

static rc_t g_rc;

static void read_signals(rules_t *rs, signals_t *g, int64_t now) {
    static int64_t battery_at, analog_at, temp_at, setting_at, armed_at, disarmed_at;
    static int battery = -1, charging = -1, analog = -1, temp = -1;
    for (int i = 0; i < T_COUNT; i++) g->v[i] = __atomic_load_n(&g_signal[i], __ATOMIC_RELAXED);
    if (!rules_use(rs, T_ANALOG)) { analog_at = 0; analog = -1; }
    else if (!analog_at || now - analog_at >= ANALOG_MS) { analog_at = now; analog = analog_runs(); }
    g->v[T_ANALOG] = analog;
    if (!rules_use(rs, T_BATTERY) && !rules_use(rs, T_CHARGING)) { battery_at = 0; battery = charging = -1; }
    else if (!battery_at || now - battery_at >= BATTERY_MS) {
        battery_at = now;
        battery = battery_read(&charging);
    }
    g->v[T_BATTERY] = battery;
    g->v[T_CHARGING] = charging;
    if (!rules_use(rs, T_TEMP)) { temp_at = 0; temp = -1; }
    else if (!temp_at || now - temp_at >= TEMP_MS) { temp_at = now; temp = temp_read(); }
    g->v[T_TEMP] = temp;
    if (g->v[T_ARMED] != 0) disarmed_at = 0;
    else if (!disarmed_at) disarmed_at = now;
    if (g->v[T_ARMED] == 1 && !armed_at) armed_at = now;
    if (disarmed_at && now - disarmed_at >= SAME_FLIGHT_MS) armed_at = 0;
    g->v[T_FLIGHT] = g->v[T_ARMED] < 0 ? -1 : armed_at ? (int)((now - armed_at) / 60000) : 0;

    static int was_busy;
    if (rules_use(rs, T_RC) || rules_use(rs, T_RC_LINK)) rc_poll(&g_rc, now, 20);
    else { rc_drop(&g_rc); rc_unknown(&g_rc, -1); g_rc.busy = 0; }
    if (g_rc.busy && !was_busy) TG_LOG(H, TG_WARN, "%s (and close ELRS Sticks): ELRS Joy serves one mod at a time", RC_BUSY_TEXT);
    was_busy = g_rc.busy;
    g->v[T_RC] = -1;
    g->v[T_RC_LINK] = g_rc.link;
    memcpy(g->rc, g_rc.pos, sizeof g->rc);

    __atomic_store_n(&g_osd_used, rules_use(rs, T_OSD), __ATOMIC_RELAXED);
    const int look = !setting_at || now - setting_at >= SETTING_MS;
    if (look) setting_at = now;
    for (int i = 0; i < rs->n; i++) {
        for (int k = 0; rs->r[i].on && k < rs->r[i].nconds; k++) {
            rule_cond *c = &rs->r[i].c[k];
            if (c->trigger == T_OSD) c->now = osd_shows(c->text, now);
            else if (c->trigger == T_SETTING && (look || c->now < 0)) c->now = setting_is(c);
        }
    }
}

/* ---- the settings ---------------------------------------------------------- */

/* What the rules last wanted of a setting: written, or found to be so already. */
typedef struct { char mod[34], key[40], value[RULE_VALUE]; int have, again; int64_t retry, busy; } target_t;
#define TARGETS_MAX (RULES_MAX * SETS_MAX)
static target_t g_target[TARGETS_MAX];
static int g_ntargets, g_enabled = 1;
static rules_t g_rules, g_next_rules;

static target_t *target(const char *mod, const char *key) {
    for (int i = 0; i < g_ntargets; i++)
        if (!strcmp(g_target[i].mod, mod) && !strcmp(g_target[i].key, key)) return &g_target[i];
    return NULL;
}

/* 1: to be written; 0: it is so already, or cannot be (said once). */
static int wanted(const char *mod, const char *key, const char *value) {
    tgc_cfg_field f;
    char cur[TGC_CFG_VALUE], norm[TGC_CFG_VALUE];
    if (!strcmp(mod, H->mod_id)) return 0;
    if (!any_field(mod, key, &f)) {
        TG_LOG(H, TG_WARN, "%s has no setting %s (not installed, or another version)", mod, key);
        return 0;
    }
    if (!f.live) { TG_LOG(H, TG_WARN, "%s.%s needs a UI restart: left alone", mod, key); return 0; }
    if (*key == '!') return 1;
    if (tgc_cfg_normalize(&f, value, norm, sizeof norm)) {
        TG_LOG(H, TG_WARN, "%s.%s cannot be \"%s\": left alone", mod, key, value);
        return 0;
    }
    return any_get(mod, key, cur, sizeof cur) < 0 || strcmp(cur, norm) != 0;
}

/* All changes of one mod in one write: it hears of them once. 0, or -1. */
static int store(const char *mod, int n, const char *const *keys, const char *const *values) {
    char bad[TGC_CFG_KEY], text[256] = "";
    size_t len = 0;
    if (tgc_cfg_set(mod, n, keys, values, NULL, bad, sizeof bad) < 0) {
        TG_LOG(H, TG_WARN, "cannot store the settings of %s: %s", mod, strerror(errno));
        return -1;
    }
    for (int i = 0; i < n && len < sizeof text; i++) len += (size_t)snprintf(text + len, sizeof text - len, " %s=%s", keys[i], values[i]);
    TG_LOG(H, TG_INFO, "%s:%s", mod, text);
    return 0;
}

/* A mod's switch or action: pressed, once. A switch that did not follow is left alone, since a second
 * press may as well undo a slow first one. */
static void press(const char *mod, const char *key, const char *value) {
    const entry_t *e = entry_find(mod, key);
    if (!e || entry_press(e) < 0) TG_LOG(H, TG_WARN, "cannot press %s of %s: %s", key, mod, strerror(errno));
    else TG_LOG(H, TG_INFO, "%s: %s%s", mod, e->label, *key == '!' ? "" : *value == '1' ? " on" : " off");
}

/* A pressed switch is not looked at again before it followed. */
static int settling(target_t *t, int64_t now) {
    char cur[8];
    if (!t->busy) return 0;
    if (now < t->busy && any_get(t->mod, t->key, cur, sizeof cur) >= 0 && strcmp(cur, t->value)) return 1;
    if (now >= t->busy) TG_LOG(H, TG_WARN, "%s: its switch did not follow", t->mod);
    t->busy = 0;
    return 0;
}

static void apply(int64_t now) {
    int due[TARGETS_MAX], ndue = 0;
    for (int i = 0; i < g_ntargets; i++) {
        target_t *t = &g_target[i];
        const char *v;
        if (settling(t, now)) continue;
        if (!rules_want(&g_rules, t->mod, t->key, 0, &v)) { t->have = 0; continue; }
        if (t->have && !strcmp(t->value, v)) continue;
        if (t->retry && now < t->retry) continue;
        snprintf(t->value, sizeof t->value, "%s", v);
        t->have = 1;
        t->retry = 0;
        if (!wanted(t->mod, t->key, t->value)) continue;
        if (*t->key == '@' || *t->key == '!') {
            press(t->mod, t->key, t->value);
            if (*t->key == '@') t->busy = now + PRESS_MS;
        } else due[ndue++] = i;
    }
    while (ndue) {
        const char *mod = g_target[due[0]].mod, *keys[BATCH], *values[BATCH];
        int mine[BATCH], n = 0, left = 0;
        for (int i = 0; i < ndue; i++) {
            target_t *t = &g_target[due[i]];
            if (n < BATCH && !strcmp(t->mod, mod)) { mine[n] = due[i]; keys[n] = t->key; values[n++] = t->value; }
            else due[left++] = due[i];
        }
        if (store(mod, n, keys, values) < 0)
            for (int i = 0; i < n; i++) { g_target[mine[i]].have = 0; g_target[mine[i]].retry = now + RETRY_MS; }
        ndue = left;
    }
}

/* A setting no rule names any more, while one held it: its otherwise value, since nobody would give it back
 * later. Not when it was changed by hand meanwhile. */
static void give_back(const target_t *t) {
    const char *back, *key = t->key;
    char cur[TGC_CFG_VALUE];
    if (!t->have || *t->key == '!' || !rules_want(&g_rules, t->mod, t->key, 1, &back) || !strcmp(back, t->value)) return;
    if (any_get(t->mod, t->key, cur, sizeof cur) < 0 || strcmp(cur, t->value)) return;
    if (!wanted(t->mod, t->key, back)) return;
    if (*key == '@') press(t->mod, key, back);
    else store(t->mod, 1, &key, &back);
}

/* The rules anew. */
static void load(void) {
    static char text[RULES_TEXT_MAX];
    char p[TGC_PATH_MAX], v[8];
    rules_t *next = &g_next_rules;
    memset(next, 0, sizeof *next);
    const int on = g_enabled = H->cfg_get(NULL, "enabled", v, sizeof v) <= 0 || v[0] == '1';
    if (H->path(TG_PATH_KIND_DATA, NULL, p, (int)sizeof p - 16) > 0) {
        strcat(p, "/" RULES_FILE);
        long n = tgc_read(p, text, sizeof text);
        if (n > 0 && rules_parse(text, next) < 0) TG_LOG(H, TG_WARN, "%s is not a rules file", RULES_FILE);
    }
    if (!on) for (int i = 0; i < next->n; i++) next->r[i].on = 0;
    rules_loops(next);
    for (int i = 0; i < next->n; i++) {
        if (next->r[i].loop) TG_LOG(H, TG_WARN, "rule %d changes what it waits for: it does nothing", i + 1);
        for (int k = 0; k < next->r[i].nconds; k++) next->r[i].c[k].now = -1;
    }
    rules_carry(next, &g_rules);
    for (int i = 0; i < g_ntargets; i++) g_target[i].again = 0;
    for (int i = 0; i < next->n; i++) {
        for (int k = 0; next->r[i].on && !next->r[i].loop && next->r[i].nconds && k < next->r[i].nsets; k++) {
            const rule_set *s = &next->r[i].s[k];
            target_t *t = target(s->mod, s->key);
            if (t) t->again = 1;
        }
    }
    int n = 0;
    for (int i = 0; i < g_ntargets; i++) {
        target_t *t = &g_target[i];
        if (t->again) g_target[n++] = *t;
        else give_back(t);
    }
    g_ntargets = n;
    g_rules = *next;
    for (int i = 0; i < g_rules.n; i++) {
        const rule_t *r = &g_rules.r[i];
        for (int k = 0; r->on && !r->loop && r->nconds && k < r->nsets; k++) {
            if (target(r->s[k].mod, r->s[k].key)) continue;
            target_t *t = &g_target[g_ntargets++];
            memset(t, 0, sizeof *t);
            snprintf(t->mod, sizeof t->mod, "%s", r->s[k].mod);
            snprintf(t->key, sizeof t->key, "%s", r->s[k].key);
        }
    }
    TG_LOG(H, TG_INFO, "%d rule(s), %d setting(s)%s", g_rules.n, g_ntargets, on ? "" : ", switched off");
}

/* ---- Home, the mod's page, the editor's and the panel's live view ---------- */

static void status(const signals_t *g) {
    static char last[TG_HOME_STATUS_MAX], path[TGC_PATH_MAX], self[64];
    char text[TG_HOME_STATUS_MAX];
    int n, on = 0, held = 0;
    if (!*path) {
        if (H->path(TG_PATH_KIND_RUN, NULL, path, (int)sizeof path - 16) < 0) return;
        strcat(path, "/" TG_HOME_STATUS);
        tg_status_self(self, sizeof self);
    }
    for (int i = 0; i < g_rules.n; i++) { on += g_rules.r[i].on; held += g_rules.r[i].on && g_rules.r[i].held == 1; }
    n = snprintf(text, sizeof text, "%stone=%s\n", self, held ? "green" : on ? "blue" : "grey");
    if (!g_enabled) n += snprintf(text + n, sizeof text - n, "value=Off\ndetail=Switched off in its settings\n");
    else if (!g_rules.n) n += snprintf(text + n, sizeof text - n, "value=No rules yet\ndetail=Edit rules makes the first one\n");
    else n += snprintf(text + n, sizeof text - n, "value=%d of %d active\ndetail=%s%s\n", held, on, g_rc.busy ? "" : "Drone ",
                       g_rc.busy ? RC_BUSY_TEXT : g->v[T_CONNECTED] < 0 ? "state not known" : !g->v[T_CONNECTED] ? "not connected" :
                       g->v[T_ARMED] == 1 ? "connected, armed" : "connected");
    n += snprintf(text + n, sizeof text - n, "signals=");
    /* not the ones that change all the time: the file is on flash */
    for (int i = 0; i < T_COUNT; i++)
        if (i != T_TEMP && i != T_FLIGHT && i != T_RC && i != T_SETTING && i != T_OSD)
            n += snprintf(text + n, sizeof text - n, "%s%s:%d", i ? "," : "", TRIGGERS[i].id, g->v[i]);
    n += snprintf(text + n, sizeof text - n, "\nrules=");
    for (int i = 0; i < g_rules.n; i++) n += snprintf(text + n, sizeof text - n, "%s%d", i ? "," : "", g_rules.r[i].loop ? -2 : g_rules.r[i].on ? g_rules.r[i].held : -1);
    snprintf(text + n, sizeof text - n, "\n");
    if (strcmp(text, last) && tg_status_store(path, text) == 0) snprintf(last, sizeof last, "%s", text);
}

/* ---- */

static void turn(int64_t now) {
    static int release_ms = 3000;
    signals_t g;
    if (__atomic_exchange_n(&g_reload, 0, __ATOMIC_ACQ_REL)) {
        char v[16];
        if (H->cfg_get(NULL, "release_s", v, sizeof v) > 0) release_ms = atoi(v) * 1000;
        load();
    }
    read_signals(&g_rules, &g, now);
    rules_step(&g_rules, &g, now, release_ms);
    apply(now);
    status(&g);
}

static void *worker(void *arg) {
    (void)arg;
    /* DJI's libraries are loaded after us */
    for (int i = 0; i < 100 && !(tg_sym("CoreGroup_CountViews") && tg_sym("_ZN10VstManager11getInstanceEv")); i++) tgc_sleep_ms(100);
    resolve();
    for (;;) {
        turn(tgc_mono_ms());
        tgc_sleep_ms(rules_use(&g_rules, T_RC) ? RC_TICK_MS : TICK_MS);
    }
    return NULL;
}

EXPORT void tg_mod_changed(int what) {
    (void)what;
    __atomic_store_n(&g_reload, 1, __ATOMIC_RELEASE);
}

EXPORT int tg_mod_init(const tg_host *host) {
    H = host;
    rc_init(&g_rc);
    entries_load(H->mod_id);
    for (int i = 0; i < T_COUNT; i++) g_signal[i] = -1;
#ifndef TG_HOST
    pthread_t t;
    pthread_attr_t a;
    pthread_attr_init(&a);
    pthread_attr_setdetachstate(&a, PTHREAD_CREATE_DETACHED);
    pthread_attr_setstacksize(&a, 1 << 20);
    int rc = pthread_create(&t, &a, worker, NULL);
    pthread_attr_destroy(&a);
    if (rc) { TG_LOG(H, TG_ERROR, "no thread: %s", strerror(rc)); return -1; }
#else
    (void)worker;
#endif
    return 0;
}
