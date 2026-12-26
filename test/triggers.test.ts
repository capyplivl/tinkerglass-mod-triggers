// Host tests: the engine (engine_driver.c) and the editor, built for this machine with tinkerglass's own
// sources. Run from a tinkerglass checkout (TINKERGLASS, default ../tinkerglass), Linux with cc:
//   pnpm exec tsx --test ../tinkerglass-mod-triggers/test/triggers.test.ts
import assert from "node:assert/strict";
import { execFileSync, spawnSync } from "node:child_process";
import { existsSync, mkdirSync, mkdtempSync, readFileSync, rmSync, symlinkSync, writeFileSync } from "node:fs";
import { tmpdir } from "node:os";
import { dirname, join, resolve } from "node:path";
import { after, before, test } from "node:test";
import { fileURLToPath } from "node:url";
import { loops, parseRules, parseSettings, printRules } from "../web/rules.ts";

const MOD = resolve(dirname(fileURLToPath(import.meta.url)), "..");
const TG = resolve(process.env.TINKERGLASS ?? join(MOD, "../tinkerglass"));
const TMP = mkdtempSync(join(tmpdir(), "triggers-"));
const FLAGS = ["-DTG_HOST", "-g", "-O1", "-fsanitize=address,undefined", "-fno-sanitize-recover=undefined", "-Wall", "-Wextra",
  "-Wno-unused-parameter", "-Wno-format-truncation", "-std=gnu11", "-I", join(TG, "device/sdk"), "-I", join(TG, "device/runtime/common"), "-I", join(TG, "device/lib/ui")];
const TGC = join(TG, "device/runtime/common/tgc.c");

const SETTINGS = [
  "tinkerglass-settings\t1",
  "mod\ttriggers\tTriggers", "bool\ttriggers\tenabled\t1\tOn", "live\ttriggers\tenabled",
  "int\ttriggers\trelease_s\t3\tWait\t0|30|1|s", "live\ttriggers\trelease_s",
  "mod\tnames\tOnly names", "string\tnames\tssid\tx\tName", "live\tnames\tssid",
  "mod\tqol\tQuality of Life",
  "bool\tqol\tbat\t0\tOSD: hide goggles battery", "live\tqol\tbat",
  "bool\tqol\tair\t0\tOSD: hide aircraft telemetry", "live\tqol\tair",
  "bool\tqol\tdead\t0\tNeeds a restart",
  "enum\tqol\tfcc\tAuto\tFCC mode\tAuto|Off|On", "live\tqol\tfcc",
  "mod\tsounds\tButton sounds", "int\tsounds\tvolume\t50\tBuzzer volume\t10|200|10|%", "live\tsounds\tvolume",
  "mod\tnetwork\tNetwork", "mod\tbackpack\tBackpack", "mod\tscreencast\tScreen Cast", "mod\tguerradr_elrs_joy\tELRS Joy", "",
].join("\n");
const MENU = [
  "core.settings.0\t1\ttinkerglass\t\t\tmods/core.settings/bin/x\t\ttoggle\tx",
  "triggers.0\t300\tTriggers\t\t\tmods/triggers/bin/triggers\t\tapp\t",
  "network.0\t10\tNetwork\t\t\tmods/network/bin/network\ttoggle\ttoggle\tnetwork/network.state",
  "backpack.0\t10\tELRS Backpack\t\t\tmods/backpack/bin/backpack\ttoggle\ttoggle\tbackpack/backpack.state",
  "backpack.1\t11\tRecenter head tracking\t\t\tmods/backpack/bin/backpack\trecenter\taction\t",
  "screencast.0\t12\tScreen Cast\t\t\tmods/screencast/bin/screencast_bridge\t\ttoggle\tnetwork/cast",
  "guerradr_elrs_joy.0\t320\tELRS Joy\t\t\tmods/guerradr_elrs_joy/bin/elrs_joyd\ttoggle\ttoggle\tguerradr_elrs_joy/daemon.pid", "",
].join("\n");

function root(): string {
  const r = mkdtempSync(join(TMP, "root-"));
  mkdirSync(join(r, "vendor/tinkerglass/v1"), { recursive: true });
  symlinkSync("v1", join(r, "vendor/tinkerglass/current"));
  writeFileSync(join(r, "vendor/tinkerglass/v1/settings"), SETTINGS);
  writeFileSync(join(r, "vendor/tinkerglass/v1/menu"), MENU);
  for (const d of ["config", "data", "run/display", "run/menu", "log"]) mkdirSync(join(r, "data/tinkerglass", d), { recursive: true });
  return r;
}
const rulesFile = (r: string) => join(r, "data/tinkerglass/data/triggers/rules.txt");

function edit(r: string, keys: string, dump?: string) {
  const p = spawnSync(join(TMP, "editor"), [], {
    encoding: "utf8",
    env: { ...process.env, TG_ROOT: r, TG_RUN_ROOT: join(r, "data/tinkerglass/run"), TG_UI_KEYS: keys, TG_UI_FONTS: join(TG, "device/lib/ui/font"), ...(dump ? { TG_UI_DUMP: dump } : {}) },
  });
  assert.equal(p.status, 0, p.stdout + p.stderr);
  return existsSync(rulesFile(r)) ? readFileSync(rulesFile(r), "utf8") : null;
}

before(() => {
  execFileSync("cc", [...FLAGS, "-rdynamic", "-o", join(TMP, "engine"), join(MOD, "test/engine_driver.c"), TGC, "-ldl", "-lpthread"], { stdio: "inherit" });
  execFileSync("cc", [...FLAGS, "-o", join(TMP, "editor"), join(MOD, "editor.c"), join(TG, "device/lib/ui/ui.c"), join(TG, "device/lib/ui/draw.c"), TGC, "-lm", "-lpthread"], { stdio: "inherit" });
});
after(() => rmSync(TMP, { recursive: true, force: true }));

test("the engine: triggers, AND and OR, order, waiting, giving back", () => {
  const p = spawnSync(join(TMP, "engine"), [], { encoding: "utf8", env: { ...process.env, TG_ROOT: root() } });
  assert.equal(p.status, 0, p.stdout + p.stderr);
  assert.match(p.stdout, /engine ok/);
});

// New rule; add a trigger (the first: Drone connected); down past it to "Add a setting"; the mod, the setting
const FIRST = "OK,DOWN,OK,OK,DOWN,DOWN,OK,OK,OK,BACK,BACK,BACK";

test("the editor makes the OSD rule from clicks alone", () => {
  assert.equal(edit(root(), FIRST), "triggers\t1\nrule\ton\tall\nif\tis\tconnected\nset\tqol\tbat\t1\t=0\n");
});

test("the editor adds a second trigger, OR, a turned trigger, and deletes", () => {
  const r = root();
  edit(r, FIRST);
  // open the rule, add "Drone motors" (second in the list), turn it, then Triggers needed: any
  const text = edit(r, "OK,DOWN,DOWN,OK,DOWN,OK,RIGHT,UP,UP,OK,BACK,BACK");
  assert.equal(text, "triggers\t1\nrule\ton\tany\nif\tis\tconnected\nif\tnot\tarmed\nset\tqol\tbat\t1\t=0\n");
  assert.equal(edit(r, "OK,UP,OK,LEFT,OK,BACK"), "triggers\t1\n");
});

test("a rule left empty is not kept; a damaged file is not replaced unasked", () => {
  assert.equal(edit(root(), "OK,BACK,BACK"), "triggers\t1\n");
  const r = root();
  mkdirSync(dirname(rulesFile(r)), { recursive: true });
  writeFileSync(rulesFile(r), "garbage\n");
  assert.equal(edit(r, "BACK"), "garbage\n");
});

test("the panel reads and writes what the editor does", () => {
  const text = "triggers\t1\nrule\ton\tany\nif\tis\tconnected\nif\tnot\taircraft\t141\nif\tis\tbattery\t30\nset\tqol\tbat\t1\t=0\nset\tqol\tfcc\tOn\nrule\toff\tall\n";
  assert.equal(printRules(parseRules(text)), text);
  const r = root();
  mkdirSync(dirname(rulesFile(r)), { recursive: true });
  writeFileSync(rulesFile(r), text);
  assert.equal(edit(r, "OK,BACK,BACK"), text);
  assert.equal(parseRules("triggers\t1\nrule\ton\tall\nif\tis\tmoon\nset\tqol\tbat\t1\n")[0].on, false);
  assert.throws(() => parseRules("garbage"));
});

test("the editor: a controller switch as a button turns a mod on", () => {
  const r = root();
  // trigger 9 (Controller), CH5, High; the setting: Network, its switch; then "Applies"
  const text = edit(r, `OK,DOWN,OK,${"DOWN,".repeat(8)}OK,OK,OK,DOWN,DOWN,OK,DOWN,DOWN,OK,OK,BACK,DOWN,DOWN,RIGHT,BACK,BACK`);
  assert.equal(text, "triggers\t1\nrule\ton\tall\ttoggle\nif\tis\trc\t5\t3\nset\tnetwork\t@0\t1\t=0\n");
});

test("the editor: when another mod is on, run an action", () => {
  // trigger 11 (Another mod), Network (the third: Quality of Life, Button sounds), its switch, On; Backpack's second entry
  const text = edit(root(), `OK,DOWN,OK,${"DOWN,".repeat(10)}OK,DOWN,DOWN,OK,OK,OK,DOWN,DOWN,OK,DOWN,DOWN,DOWN,OK,DOWN,OK,BACK,BACK`);
  assert.equal(text, "triggers\t1\nrule\ton\tall\nif\tis\tsetting\tnetwork\t@0\t1\nset\tbackpack\t!1\t1\n");
});

test("the new triggers go through the panel and the editor unchanged; loops are seen; the menu is read", () => {
  const text = "triggers\t1\nrule\ton\tall\ttoggle\nif\tis\trc\t5\t3\nif\tnot\trc_link\nif\tis\tsetting\tqol\tfcc\tOff\nif\tis\tosd\tLOW BATTERY\nif\tis\tflight\t3\nif\tnot\ttemp\t80\nset\tnetwork\t@0\t1\t=0\nset\tbackpack\t!1\t1\n";
  const rules = parseRules(text);
  assert.equal(printRules(rules), text);
  const r = root();
  mkdirSync(dirname(rulesFile(r)), { recursive: true });
  writeFileSync(rulesFile(r), text);
  assert.equal(edit(r, "OK,BACK,BACK"), text);
  for (const bad of ["rc\t17\t1", "rc\t5\t4", "setting\tqol\t!0\t1", "osd\t", "flight\tx", "connected\t1"])
    assert.equal(parseRules(`triggers\t1\nrule\ton\tall\nif\tis\t${bad}\n`)[0].on, false, bad);
  assert.equal(parseRules("triggers\t1\nrule\ton\tall\tmoon\n")[0].on, false);
  assert.deepEqual(loops(rules), [false]);
  assert.deepEqual(loops(parseRules("triggers\t1\nrule\ton\tall\nif\tis\tsetting\ta\tx\t1\nset\tb\ty\t1\nrule\ton\tall\nif\tis\tsetting\tb\ty\t1\nset\ta\tx\t1\nrule\ton\tall\nif\tis\trc_link\nset\tguerradr_elrs_joy\t@0\t0\n")), [true, true, true]);
  const mods = parseSettings(SETTINGS, MENU, "triggers");
  assert.deepEqual(mods.map((m) => m.id), ["names", "qol", "sounds", "network", "backpack", "screencast", "guerradr_elrs_joy"].filter((m) => m !== "names"));
  assert.deepEqual(mods.find((m) => m.id === "backpack")!.fields.map((f) => [f.key, f.type, f.label]),
    [["@0", "bool", "Switch: ELRS Backpack"], ["!1", "action", "Run: Recenter head tracking"]]);
  assert.equal(mods.find((m) => m.id === "qol")!.fields.find((f) => f.key === "dead")!.live, false);
});
