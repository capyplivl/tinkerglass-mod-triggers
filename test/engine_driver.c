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
static int h_cfg(const char *m, const char *k, char *o, int n) { return tgc_cfg_get(m ? m : "capyplivl_triggers", k, o, (size_t)n); }
static int h_path(int kind, const char *m, char *o, int n) {
    char a[400];
    snprintf(a, sizeof a, "%s/%s", kind == TG_PATH_KIND_RUN ? TG_PATH_RUN : TG_PATH_DATA, m ? m : "capyplivl_triggers");
    tgc_path(o, (size_t)n, a);
    tgc_mkdirs(o, 0755);
    return (int)strlen(o);
}
static tg_host host = { .sdk = "x", .mod_id = "capyplivl_triggers", .log = h_log, .cfg_get = h_cfg, .path = h_path };

static int64_t now = 1000;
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
    rules("triggers\t1\nrule\ton\tall\nif\tnot\tconnected\nset\tqol\tfcc\tMaybe\nset\tqol\tdead\t1\nset\tgone\tx\t1\nset\tcapyplivl_triggers\tenabled\t0\nset\tqol\tair\t1\t=0\n");
    run_ms(250); CHECK(is("fcc", "Auto") && is("dead", "0") && is("air", "1"));

    /* switched off: given back */
    user("capyplivl_triggers", "enabled", "0"); tg_mod_changed(TG_CHANGED_CONFIG);
    run_ms(250); CHECK(is("air", "0"));
    user("capyplivl_triggers", "enabled", "1");

    /* a trigger of a newer version: its rule must not apply without it */
    rules("triggers\t1\nrule\ton\tall\nif\tnot\tconnected\nif\tis\tmoon\nset\tqol\tair\t1\t=0\n");
    run_ms(1000); CHECK(is("air", "0"));

    /* the battery, with its hysteresis, and the analog service's lock */
    rules_t *r = &g_rules;
    char text[] = "triggers\t1\nrule\ton\tall\nif\tis\tbattery\t30\nset\tqol\tair\t1\n";
    CHECK(rules_parse(text, r) == 0);
    signals_t g; for (int i = 0; i < T_COUNT; i++) g.v[i] = -1;
    CHECK(rule_eval(&r->r[0], &g) == -1);
    g.v[T_BATTERY] = 30; CHECK(rule_eval(&r->r[0], &g) == 0);
    g.v[T_BATTERY] = 29; CHECK(rule_eval(&r->r[0], &g) == 1);
    g.v[T_BATTERY] = 32; CHECK(rule_eval(&r->r[0], &g) == 1);
    g.v[T_BATTERY] = 33; CHECK(rule_eval(&r->r[0], &g) == 0);
    CHECK(analog_runs() == 0);
    char p[600]; h_path(TG_PATH_KIND_DATA, "analog", p, 500); strcat(p, "/service.lock");
    int fd = open(p, O_RDWR | O_CREAT, 0644); CHECK(fd >= 0 && analog_runs() == 0);
    flock(fd, LOCK_EX); CHECK(analog_runs() == 1);
    /* the last complete report counts, not one still being written */
    CHECK(battery_read() == -1);
    tgc_path(p, sizeof p, "/blackbox/system"); CHECK(tgc_mkdirs(p, 0755) == 0); strcat(p, "/system.log");
    CHECK(tgc_write_str(p, "DUSS7F  : 1,10,real_soc:97,bat_on_charge:1\nx\nDUSS7F  : 1,10,real_soc:42,bat_on_charge:0\ny real_soc:9") == 0);
    CHECK(battery_read() == 42);
    puts("engine ok");
    return 0;
}
