/* The engine against a temp root and a pretended DJI UI (exported below, found as on the goggles). */
#include "../engine.c"
#include <assert.h>
#include <sys/stat.h>

#define CHECK(c) do { if (!(c)) { fprintf(stderr, "%s:%d: %s\n", __FILE__, __LINE__, #c); exit(1); } } while (0)

static int link_up, motors, type = 141, rec = 1, cam, vst;
static int osd_vmt_storage, writes;
void *__vmt_DuOSDView = &osd_vmt_storage;       /* only its address counts */
static void *osd_view = &__vmt_DuOSDView;
static int osd_there;
int CoreGroup_CountViews(void *g) { (void)g; return osd_there; }
void *CoreGroup_GetViewAtIndex(void *g, int i) { (void)g; (void)i; return &osd_view; }
char DuOSDgCommonStatus, __vmt_DuOSDCommonStatus, DeviceMiscgProductType, __vmt_DeviceMiscProductType;
void *EwGetAutoObject(void *o, void *c) { (void)c; CHECK(osd_there); return o; }
/* bytes above the low one are garbage, as DJI's bool getters may leave them */
int DuOSDCommonStatus_OnGetIsUavConnectedProp(void *s) { CHECK(s == &DuOSDgCommonStatus); return 0x100 | link_up; }
int DuOSDCommonStatus_OnGetIsMotorUpProp(void *s) { (void)s; return 0x100 | motors; }
int DeviceMiscProductType_OnGetValue(void *s) { CHECK(s == &DeviceMiscgProductType); return type; }
void *_ZN13RecordManager9mInstanceE = &rec, *_ZN13CameraManager9mInstanceE = &cam;
int _ZN13RecordManager11getRecStateEv(void *s) { return *(int *)s; }
int _ZN13CameraManager20getCameraRecordStateEv(void *s) { return *(int *)s; }
void *_ZN10VstManager11getInstanceEv(void) { return &vst; }
int _ZNK10VstManager11getVstStateEv(void *s) { return *(int *)s; }

static void h_log(char l, const char *c, const char *f, ...) {
    va_list a; char t[600];
    va_start(a, f); vsnprintf(t, sizeof t, f, a); va_end(a);
    if (strstr(t, "qol:")) writes++;
    printf("%c %s %s\n", l, c, t);
}
static int h_cfg(const char *m, const char *k, char *o, int n) { return tgc_cfg_get(m ? m : "triggers", k, o, (size_t)n); }
static int h_path(int kind, const char *m, char *o, int n) {
    char a[400];
    snprintf(a, sizeof a, "%s/%s", kind == TG_PATH_KIND_RUN ? TG_PATH_RUN : TG_PATH_DATA, m ? m : "triggers");
    tgc_path(o, (size_t)n, a);
    tgc_mkdirs(o, 0755);
    return (int)strlen(o);
}
static tg_host host = { .sdk = "x", .mod_id = "triggers", .log = h_log, .cfg_get = h_cfg, .path = h_path };

static int64_t now = 1000;

/* ELRS Joy: greets one client at a time with a snapshot, as its serve loop does; "hog" keeps the turn */
static int joy_fd = -1, joy_hog, joy_link = 1, joy_clients;
static float joy_ch[16];
static void joy_up(void) {
    char p[600]; h_path(TG_PATH_KIND_RUN, RC_MOD, p, 500); strcat(p, "/stream.sock"); unlink(p);
    struct sockaddr_un a = { .sun_family = AF_UNIX };
    CHECK(strlen(p) < sizeof a.sun_path); strcpy(a.sun_path, p);
    joy_fd = socket(AF_UNIX, SOCK_STREAM | SOCK_NONBLOCK, 0);
    CHECK(bind(joy_fd, (struct sockaddr *)&a, sizeof a) == 0 && listen(joy_fd, 4) == 0);
}
static void *joy(void *arg) {
    (void)arg;
    for (;;) {
        usleep(500);
        int l = __atomic_load_n(&joy_fd, __ATOMIC_ACQUIRE), c;
        if (l < 0 || __atomic_load_n(&joy_hog, __ATOMIC_ACQUIRE) || (c = accept(l, NULL, NULL)) < 0) continue;
        unsigned char b[84] = "ELRJ";
        b[4] = 1; b[5] = (unsigned char)joy_link;
        if (joy_link) memcpy(b + 20, joy_ch, sizeof joy_ch);
        send(c, b, 40, MSG_NOSIGNAL); usleep(200); send(c, b + 40, 44, MSG_NOSIGNAL);        /* in two parts */
        joy_clients++;
        char x; while (recv(c, &x, 1, 0) > 0) {}
        close(c);
    }
    return NULL;
}
/* core.menu: the launch requests written since the last call */
static const char *pressed(void) {
    static char all[600];
    char prefix[600], paths[TG_REQUEST_MAX][TG_REQUEST_PATH], line[200];
    all[0] = 0;
    tgc_join(prefix, sizeof prefix, TG_PATH_RUN, TG_FILE_LAUNCH);
    for (int i = 0, n = tg_request_list(prefix, paths, TG_REQUEST_MAX); i < n; i++)
        if (tg_request_take(paths[i], line, sizeof line) > 0) { line[strcspn(line, "\n")] = 0; strcat(all, line); strcat(all, ";"); }
    return all;
}
#define PRESSED(want) do { const char *p_ = pressed(); if (strcmp(p_, want)) { fprintf(stderr, "%d: pressed %s, want %s\n", __LINE__, p_, want); exit(1); } } while (0)
static void mod_state(const char *file, int on) {
    char p[600], v[32]; h_path(TG_PATH_KIND_RUN, "network", p, 500); tgc_join(p, sizeof p, TG_PATH_RUN, file);
    if (!on) { unlink(p); return; }
    snprintf(v, sizeof v, "%d\n", (int)getpid()); CHECK(tgc_write_str(p, v) == 0);
}
/* DJI's own handler, behind ours */
static void osd(int cmd, int row, int col, const char *t) {
    unsigned char m[200] = { 0 };
    uint32_t len = cmd == 3 ? 4 + (uint32_t)strlen(t) : 1;
    memcpy(m + 0x10, &len, 4); m[0x14] = (unsigned char)cmd; m[0x15] = (unsigned char)row; m[0x16] = (unsigned char)col;
    if (cmd == 3) memcpy(m + 0x18, t, strlen(t));
    osd_feed(m, now);
}

static void run_ms(int ms) { for (int i = 0; i < ms; i += TICK_MS) { now += TICK_MS; sample(&host); turn(now); } }
static void rules(const char *t) { char p[600]; h_path(TG_PATH_KIND_DATA, NULL, p, 500); strcat(p, "/rules.txt"); CHECK(tgc_write_str(p, t) == 0); tg_mod_changed(TG_CHANGED_DATA); }
static int is(const char *k, const char *want) { char v[96]; CHECK(tgc_cfg_get("qol", k, v, sizeof v) >= 0); if (strcmp(v, want)) fprintf(stderr, "%s=%s, want %s\n", k, v, want); return !strcmp(v, want); }
static void user(const char *m, const char *k, const char *v) { CHECK(tgc_cfg_set(m, 1, &k, &v, NULL, NULL, 0) == 0); }

int main(void) {
    tg_mod_init(&host);
    resolve();
    CHECK(g_active);
    user("qol", "bat", "1");
    rules("triggers\t1\nrule\ton\tall\nif\tis\tconnected\nset\tqol\tbat\t1\t=0\nset\tqol\tair\t1\t=0\n");
    run_ms(1000);
    CHECK(is("bat", "1"));                      /* the UI has no OSD yet: not known, nothing done */
    osd_there = 1;
    run_ms(500); CHECK(is("bat", "0"));         /* left over from a power cut: put right */
    writes = 0;
    link_up = 1; run_ms(250); CHECK(is("bat", "1") && is("air", "1"));
    CHECK(writes == 1);                         /* both in one write */
    link_up = 0; run_ms(1500); link_up = 1; run_ms(5000);
    CHECK(writes == 1);                         /* a short loss changes nothing */
    user("qol", "bat", "0"); run_ms(5000); CHECK(is("bat", "0"));       /* by hand: it stays */
    link_up = 0; run_ms(2750); CHECK(is("air", "1"));
    run_ms(750); CHECK(is("air", "0"));
    link_up = 1; run_ms(250); CHECK(is("bat", "1"));

    /* the rule goes while it holds: given back, except what was changed by hand */
    user("qol", "bat", "0"); user("qol", "bat", "1");
    rules("triggers\t1\n"); run_ms(250); CHECK(is("bat", "0") && is("air", "0"));

    /* AND, OR, not */
    rules("triggers\t1\nrule\ton\tall\nif\tis\tconnected\nif\tnot\tarmed\nset\tqol\tair\t1\t=0\n"
          "rule\ton\tany\nif\tis\tgoggles_rec\nif\tis\treal_view\nif\tis\tair_rec\nset\tqol\tbat\t1\t=0\n");
    run_ms(250); CHECK(is("air", "1") && is("bat", "0"));
    motors = 1; run_ms(3500); CHECK(is("air", "0"));
    rec = 3; run_ms(250); CHECK(is("bat", "1"));
    rec = 1; vst = 1; run_ms(5000); CHECK(is("bat", "1"));
    vst = 0; run_ms(3500); CHECK(is("bat", "0"));
    cam = 1; run_ms(250); CHECK(is("bat", "1"));
    cam = 0; run_ms(3500); CHECK(is("bat", "0"));

    /* the first rule that applies wins; "leave it" writes nothing back */
    rules("triggers\t1\nrule\ton\tall\nif\tis\taircraft\t141\nset\tqol\tfcc\tOn\nrule\ton\tall\nif\tis\tconnected\nset\tqol\tfcc\tOff\t=Auto\n");
    run_ms(250); CHECK(is("fcc", "On"));
    type = 140; run_ms(3500); CHECK(is("fcc", "Off"));
    link_up = 0; run_ms(3500); CHECK(is("fcc", "Auto"));

    /* what cannot be: another version's value, a setting that needs a restart, a missing mod, our own */
    rules("triggers\t1\nrule\ton\tall\nif\tnot\tconnected\nset\tqol\tfcc\tMaybe\nset\tqol\tdead\t1\nset\tgone\tx\t1\nset\ttriggers\tenabled\t0\nset\tqol\tair\t1\t=0\n");
    run_ms(250); CHECK(is("fcc", "Auto") && is("dead", "0") && is("air", "1"));

    /* switched off: given back */
    user("triggers", "enabled", "0"); tg_mod_changed(TG_CHANGED_CONFIG);
    run_ms(250); CHECK(is("air", "0"));
    user("triggers", "enabled", "1");

    /* a trigger of a newer version: its rule must not apply without it */
    rules("triggers\t1\nrule\ton\tall\nif\tnot\tconnected\nif\tis\tmoon\nset\tqol\tair\t1\t=0\n");
    run_ms(1000); CHECK(is("air", "0"));

    /* the battery, with its hysteresis, and the analog service's lock */
    rules_t *r = &g_rules;
    char text[] = "triggers\t1\nrule\ton\tall\nif\tis\tbattery\t30\nset\tqol\tair\t1\n";
    CHECK(rules_parse(text, r) == 0);
    signals_t g; for (int i = 0; i < T_COUNT; i++) g.v[i] = -1;
    CHECK(rule_eval(&r->r[0], &g, 1, 0) == -1);
    g.v[T_BATTERY] = 30; CHECK(rule_eval(&r->r[0], &g, 1, 0) == 0);
    g.v[T_BATTERY] = 29; CHECK(rule_eval(&r->r[0], &g, 1, 0) == 1);
    g.v[T_BATTERY] = 32; CHECK(rule_eval(&r->r[0], &g, 1, 0) == 1);
    g.v[T_BATTERY] = 33; CHECK(rule_eval(&r->r[0], &g, 1, 0) == 0);
    CHECK(analog_runs() == 0);
    char p[600]; h_path(TG_PATH_KIND_DATA, "analog", p, 500); strcat(p, "/service.lock");
    int fd = open(p, O_RDWR | O_CREAT, 0644); CHECK(fd >= 0 && analog_runs() == 0);
    flock(fd, LOCK_EX); CHECK(analog_runs() == 1);
    /* the last complete report counts, not one still being written */
    int charging; CHECK(battery_read(&charging) == -1 && charging == -1);
    tgc_path(p, sizeof p, "/blackbox/system"); CHECK(tgc_mkdirs(p, 0755) == 0); strcat(p, "/system.log");
    CHECK(tgc_write_str(p, "DUSS7F  : 1,10,real_soc:97,bat_on_charge:1\nx\nDUSS7F  : 1,10,real_soc:42,bat_on_charge:0\ny real_soc:9") == 0);
    CHECK(battery_read(&charging) == 42 && charging == 0);
    /* the wide ones are read only when asked for */
    tgc_path(p, sizeof p, SOC_MONITOR); CHECK(tgc_mkdirs(p, 0755) == 0);
    char q[700];
    const char *const soc[][2] = { { "start", "1" }, { "temp0", "91000" }, { "temp1", "70000" }, { "temp2", "72400" } };
    for (int i = 0; i < 4; i++) { snprintf(q, sizeof q, "%s/%s", p, soc[i][0]); CHECK(tgc_write_str(q, soc[i][1]) == 0); }
    CHECK(temp_read() == 72);

    user("qol", "air", "0"); user("qol", "bat", "0"); link_up = 1; motors = 0;
    /* another mod's switch and setting: at once, no waiting */
    rules("triggers\t1\nrule\ton\tall\nif\tis\tsetting\tnetwork\t@0\t1\nset\tqol\tair\t1\t=0\n"
          "rule\ton\tall\nif\tis\tsetting\tsounds\tvolume\t100\nset\tqol\tbat\t1\t=0\n");
    run_ms(1000); CHECK(is("air", "0") && is("bat", "0"));
    mod_state("network/network.state", 1); user("sounds", "volume", "150");
    run_ms(750); CHECK(is("air", "1") && is("bat", "1"));
    mod_state("network/network.state", 0); user("sounds", "volume", "90");
    run_ms(750); CHECK(is("air", "0") && is("bat", "0"));
    PRESSED("");

    /* switching a mod: one press, none while it follows, back again; an action once each time, not at the start */
    motors = 1;
    rules("triggers\t1\nrule\ton\tall\nif\tis\tarmed\nset\tnetwork\t@0\t1\t=0\nset\tbackpack\t!1\t1\n");
    run_ms(500); PRESSED("network.0;");
    run_ms(2000); PRESSED("");
    mod_state("network/network.state", 1); run_ms(1000); PRESSED("");
    motors = 0; run_ms(3500); PRESSED("network.0;");
    mod_state("network/network.state", 0); run_ms(500);
    motors = 1; run_ms(500); { const char *a = pressed(); CHECK(strstr(a, "network.0;") && strstr(a, "backpack.1;") && strlen(a) == 21); }
    run_ms(PRESS_MS + 1000); PRESSED("");       /* it never came on: not pressed again */
    motors = 0; run_ms(3500); PRESSED("");      /* it is off already */
    /* Screen Cast must be told which way */
    rules("triggers\t1\nrule\ton\tall\nif\tis\tarmed\nset\tscreencast\t@0\t1\t=0\n");
    motors = 1; run_ms(500); PRESSED("screencast.0 --network;");
    mod_state("network/cast", 1); run_ms(500);
    motors = 0; run_ms(3500); PRESSED("screencast.0 --stop;");

    /* loops, also over two rules, stay still; the third rule works */
    rules("triggers\t1\nrule\ton\tall\nif\tnot\tsetting\tqol\tair\t1\nset\tqol\tair\t1\t=0\n");
    writes = 0; run_ms(3000); CHECK(writes == 0 && g_rules.r[0].loop);
    rules("triggers\t1\nrule\ton\tall\nif\tis\tsetting\tqol\tair\t1\nset\tqol\tbat\t1\t=0\n"
          "rule\ton\tall\nif\tnot\tsetting\tqol\tbat\t1\nset\tqol\tair\t1\t=0\n"
          "rule\ton\tall\nif\tis\tsetting\tqol\tair\t0\nset\tqol\tfcc\tOn\n"
          "rule\ton\tall\nif\tis\trc\t5\t3\nset\tguerradr_elrs_joy\t@0\t0\n");
    run_ms(3000); CHECK(g_rules.r[0].loop && g_rules.r[1].loop && !g_rules.r[2].loop && g_rules.r[3].loop && is("fcc", "On") && is("air", "0"));

    /* the controller */
    pthread_t th; pthread_create(&th, NULL, joy, NULL);
    rules("triggers\t1\nrule\ton\tall\nif\tis\trc\t5\t3\nset\tqol\tair\t1\t=0\n"
          "rule\ton\tall\ttoggle\nif\tis\trc\t6\t3\nset\tqol\tbat\t1\t=0\n"
          "rule\ton\tall\nif\tis\trc\t3\t2\nset\tqol\tfcc\tOff\t=Auto\n");
    run_ms(500); CHECK(is("air", "0") && g_rc.link == 0 && !g_rc.busy);     /* no ELRS Joy */
    joy_ch[4] = 1; joy_ch[5] = 1; joy_ch[2] = 0.5f;
    joy_up(); run_ms(1000); CHECK(is("air", "1") && g_rc.link == 1 && is("fcc", "Off"));
    CHECK(is("bat", "0"));                              /* held when we came: no press */
    joy_ch[4] = 0; joy_ch[2] = 0; run_ms(500); CHECK(is("air", "0") && is("fcc", "Auto"));
    joy_ch[5] = -1; run_ms(500); CHECK(is("bat", "0"));
    joy_ch[5] = 1; run_ms(500); CHECK(is("bat", "1"));
    joy_ch[5] = -1; run_ms(500); CHECK(is("bat", "1"));
    joy_ch[5] = 1; run_ms(500); CHECK(is("bat", "0"));
    joy_ch[5] = -1; run_ms(500); joy_ch[5] = 1; run_ms(500); CHECK(is("bat", "1"));
    /* another rule is saved: this one stays switched on */
    rules("triggers\t1\nrule\ton\tall\nif\tis\trc\t5\t3\nset\tqol\tair\t1\t=0\n"
          "rule\ton\tall\ttoggle\nif\tis\trc\t6\t3\nset\tqol\tbat\t1\t=0\n");
    run_ms(500); CHECK(is("bat", "1"));
    /* StickTime has the stream: nothing moves, the status says so, one connection waits; then it goes on */
    joy_ch[4] = 1; run_ms(500); CHECK(is("air", "1"));
    joy_hog = 1; joy_ch[4] = -1; usleep(3000); run_ms(500); int waiting = joy_clients;
    run_ms(5000); CHECK(g_rc.busy && g_rc.link == -1 && is("air", "1") && joy_clients <= waiting + 1);
    h_path(TG_PATH_KIND_RUN, NULL, p, 500); strcat(p, "/status");
    char st[TG_HOME_STATUS_MAX]; CHECK(tgc_read(p, st, sizeof st) > 0 && strstr(st, "detail=" RC_BUSY_TEXT));
    joy_hog = 0; usleep(5000); run_ms(500); CHECK(!g_rc.busy && is("air", "0"));
    /* the radio goes: as it was */
    joy_ch[4] = 1; run_ms(500); CHECK(is("air", "1"));
    joy_link = 0; run_ms(1000); CHECK(g_rc.link == 0 && is("air", "1"));
    rules("triggers\t1\n"); run_ms(250); CHECK(g_rc.fd < 0 && is("air", "0"));

    CHECK(rc_position(0, 0.40f, -1) == RC_HIGH && rc_position(0, 0.30f, RC_HIGH) == RC_HIGH && rc_position(0, 0.30f, RC_MID) == RC_MID);
    CHECK(rc_position(2, 0.1f, -1) == RC_LOW && rc_position(2, 0.5f, -1) == RC_MID && rc_position(0, 0.0f / 0.0f, 1) == -1);

    /* the flight controller's OSD: whole words, whole screens, a blink bridged, gone when it falls silent */
    rules("triggers\t1\nrule\ton\tall\nif\tis\tosd\tAIR\nset\tqol\tair\t1\t=0\n");
    run_ms(250);
    osd(2, 0, 0, ""); osd(3, 4, 60, "AIRSPEED"); osd(3, 5, 3, "AIRX"); osd(4, 0, 0, ""); run_ms(500); CHECK(is("air", "0"));
    osd(2, 0, 0, ""); osd(3, 5, 3, "\x01" "AIR "); osd(4, 0, 0, ""); run_ms(250); CHECK(is("air", "1"));
    osd(2, 0, 0, ""); osd(3, 9, 9, "x"); osd(4, 0, 0, ""); run_ms(500); CHECK(is("air", "1"));
    run_ms(1000); CHECK(is("air", "0"));
    osd(3, 5, 3, "AIR"); run_ms(500); CHECK(is("air", "1"));                    /* no "draw" at all */
    osd(3, 23, 200 & 63, "AIR"); osd(3, 40, 0, "AIR"); run_ms(5000); CHECK(is("air", "1") && osd_shows("AIR", now) == -1);
    unsigned char m[0x18] = { 0 };
    CHECK(DisplayPortProcess(NULL, m, NULL) == 0);

    /* the flight time: from arming, a lost link of a moment bridged */
    rules("triggers\t1\nrule\ton\tall\nif\tis\tflight\t2\nset\tqol\tfcc\tOn\t=Auto\n");
    motors = 0; run_ms(6000); motors = 1; run_ms(60000); CHECK(is("fcc", "Auto"));
    motors = 0; run_ms(2000); motors = 1; run_ms(59000); CHECK(is("fcc", "On"));
    motors = 0; run_ms(9000); CHECK(is("fcc", "Auto"));

    /* what the parser refuses is off */
    const char *const bad[] = { "rc\t17\t1", "rc\t5\t4", "rc\t5", "setting\tqol\t!0\t1", "setting\tqol\tair", "osd\t", "flight\tx", "temp" };
    for (size_t i = 0; i < sizeof bad / sizeof bad[0]; i++) {
        char t[200]; snprintf(t, sizeof t, "triggers\t1\nrule\ton\tall\nif\tis\t%s\n", bad[i]);
        memset(r, 0, sizeof *r); CHECK(rules_parse(t, r) == 0 && r->n == 1 && !r->r[0].on);
    }
    puts("engine ok");
    return 0;
}
