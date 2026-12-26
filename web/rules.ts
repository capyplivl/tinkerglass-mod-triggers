// The rules file, as rules.h reads and writes it (the format is described there).
export interface Cond { trigger: string; not: boolean; args: string[] }
export interface Action { mod: string; key: string; then: string; other: string | null }   // null: leave it as it is
export interface Rule { on: boolean; any: boolean; toggle: boolean; conds: Cond[]; sets: Action[] }

export const LIMITS = { rules: 24, conds: 6, sets: 16 };

const steps = (list: number[], unit: string): [string, string][] => list.map((n) => [String(n), `${n} ${unit}`]);

// count: how many arguments the trigger takes; args: what its only one can be
export const TRIGGERS: Record<string, { label: string; yes: string; no: string; count: number; args?: [string, string][] }> = {
  connected: { label: "Drone", yes: "connected", no: "not connected", count: 0 },
  armed: { label: "Drone motors", yes: "armed", no: "not armed", count: 0 },
  aircraft: {
    label: "Connected drone", yes: "is", no: "is not", count: 1,
    args: [["141", "O4 Air Unit Pro"], ["140", "O4 Air Unit"], ["124", "O3 Air Unit"], ["152", "Avata 2"], ["159", "Avata 360"],
      ["289", "Avata"], ["182", "Neo"], ["158", "Neo 2"], ["120", "Air 3"], ["126", "Mini 4 Pro"]],
  },
  goggles_rec: { label: "Goggles recording", yes: "on", no: "off", count: 0 },
  air_rec: { label: "Drone recording", yes: "on", no: "off", count: 0 },
  real_view: { label: "Real View", yes: "open", no: "closed", count: 0 },
  analog: { label: "Analog mode", yes: "on", no: "off", count: 0 },
  battery: { label: "Goggles battery", yes: "below", no: "not below", count: 1, args: steps([10, 20, 30, 40, 50, 60, 70, 80, 90], "%") },
  rc: { label: "Controller (ELRS Joy)", yes: "is", no: "is not", count: 2 },     // channel, position
  rc_link: { label: "Controller link (ELRS Joy)", yes: "connected", no: "not connected", count: 0 },
  setting: { label: "Another mod", yes: "is", no: "is not", count: 3 },          // mod, setting, value
  osd: { label: "Flight controller OSD", yes: "shows", no: "does not show", count: 1 },     // the text
  flight: { label: "Flight time", yes: "over", no: "not over", count: 1, args: steps([1, 2, 3, 4, 5, 6, 8, 10, 15, 20], "min") },
  charging: { label: "Goggles charging", yes: "on", no: "off", count: 0 },
  temp: { label: "Goggles temperature", yes: "over", no: "not over", count: 1, args: steps([50, 55, 60, 65, 70, 75, 80, 85, 90], "°C") },
};
export const CHANNELS: [string, string][] = Array.from({ length: 16 }, (_, i) =>
  [String(i + 1), `CH${i + 1}${["roll", "pitch", "throttle", "yaw"][i] ? ` (${["roll", "pitch", "throttle", "yaw"][i]})` : ""}`]);
export const POSITIONS: [string, string][] = [["1", "low"], ["2", "in the middle"], ["3", "high"]];
export const OSD_TEXTS = ["ANGL", "HOR", "ACRO", "AIR", "RESC", "HEAD", "!FS!", "MANU", "CRUZ", "RTH", "LOW BATTERY", "LAND NOW", "CRASH FLIP", "BEEPER ON"];
export const usesController = (r: Rule) => r.conds.some((c) => c.trigger === "rc" || c.trigger === "rc_link");

/** What the engine takes (rules.h, cond_args). */
function argsOk(trigger: string, a: string[]): boolean {
  const number = (s: string, max = 100000) => /^\d+$/.test(s) && Number(s) > 0 && Number(s) <= max;
  if (a.length !== TRIGGERS[trigger].count) return false;
  if (trigger === "setting") return !!a[0] && !!a[1] && !a[1].startsWith("!");
  if (trigger === "osd") return !!a[0] && a[0].length <= 24;
  if (trigger === "rc") return number(a[0], 16) && number(a[1], 3);
  return a.every((s) => number(s));
}

/** Rules that lead back to their own triggers, also through other rules: the engine leaves them off (rules_loops). */
export function loops(rules: Rule[]): boolean[] {
  const next = rules.map((a) => rules.map((b) => a.on && b.on && b.conds.some((c) => a.sets.some((s) => !s.key.startsWith("!") && (
    c.trigger === "setting" ? c.args[0] === s.mod && c.args[1] === s.key
      : (c.trigger === "rc" || c.trigger === "rc_link") && s.mod === "guerradr_elrs_joy" && s.key.startsWith("@"))))));
  for (let k = 0; k < rules.length; k++) for (const row of next) if (row[k]) next[k].forEach((v, i) => { row[i] ||= v; });
  return next.map((row, i) => row[i]);
}

export function parseRules(text: string): Rule[] {
  const lines = text.split(/\r?\n/).filter(Boolean);
  if (!lines.length) return [];
  if (lines[0] !== "triggers\t1") throw new Error("not a rules file");
  const rules: Rule[] = [];
  for (const line of lines.slice(1)) {
    const t = line.split("\t");
    const r = rules.at(-1);
    if (t[0] === "rule") {
      const ok = (t.length === 3 || (t.length === 4 && t[3] === "toggle")) && (t[2] === "all" || t[2] === "any");
      rules.push({ on: ok && t[1] === "on", any: t[2] === "any", toggle: t[3] === "toggle", conds: [], sets: [] });
    }
    else if (!r) continue;
    else if (t[0] === "if") {
      const trigger = t[2] ?? "unknown", args = t.slice(3);
      // a rule that lost a condition would apply more often than asked for
      if (!Object.hasOwn(TRIGGERS, trigger) || !argsOk(trigger, args)) r.on = false;
      r.conds.push({ trigger, not: t[1] === "not", args });
    } else if (t[0] === "set" && (t.length === 4 || (t.length === 5 && t[4].startsWith("="))))
      r.sets.push({ mod: t[1], key: t[2], then: t[3], other: t.length === 5 ? t[4].slice(1) : null });
    else r.on = false;
  }
  return rules;
}

export function printRules(rules: Rule[]): string {
  const out = ["triggers\t1"];
  for (const r of rules) {
    out.push(`rule\t${r.on ? "on" : "off"}\t${r.any ? "any" : "all"}${r.toggle ? "\ttoggle" : ""}`);
    for (const c of r.conds) out.push(["if", c.not ? "not" : "is", c.trigger, ...c.args].join("\t"));
    for (const s of r.sets) out.push(`set\t${s.mod}\t${s.key}\t${s.then}${s.other === null ? "" : `\t=${s.other}`}`);
  }
  return out.join("\n") + "\n";
}

export interface Field { key: string; type: "bool" | "int" | "enum" | "action"; live: boolean; def: string; label: string; options: string[]; min: number; max: number; step: number; unit: string }
export interface Mod { id: string; name: string; fields: Field[] }

/** The installed mods' settings (the version's `settings` file, as tgc_cfg_fields reads it), then their
 *  switches and actions (its `menu` file, as entries.h does). */
export function parseSettings(text: string, menu: string, self: string): Mod[] {
  const mods = new Map<string, Mod>();
  const live = new Set<string>();
  const fields: { mod: string; f: Field }[] = [];
  for (const line of text.split("\n")) {
    const t = line.split("\t");
    if (t[0] === "mod") mods.set(t[1], { id: t[1], name: t[2], fields: [] });
    else if (t[0] === "live") live.add(`${t[1]}\t${t[2]}`);
    else if (t[0] === "bool" || t[0] === "int" || t[0] === "enum") {
      const o = (t[5] ?? "").split("|");
      fields.push({ mod: t[1], f: {
        key: t[2], type: t[0], live: false, def: t[3], label: t[4], options: t[0] === "enum" ? o : [],
        min: Number(o[0]) || 0, max: Number(o[1]) || 0, step: Number(o[2]) || 1, unit: t[0] === "int" ? o[3] ?? "" : "",
      } });
    }
  }
  for (const { mod, f } of fields) if (mod !== self) mods.get(mod)?.fields.push({ ...f, live: live.has(`${mod}\t${f.key}`) });
  for (const line of menu.split("\n")) {
    const t = line.split("\t"), dot = t[0].lastIndexOf("."), id = t[0].slice(0, dot);
    if (id === self || id.startsWith("core.") || (t[7] !== "toggle" && t[7] !== "action")) continue;
    const toggle = t[7] === "toggle";
    mods.get(id)?.fields.push({ key: `${toggle ? "@" : "!"}${t[0].slice(dot + 1)}`, type: toggle ? "bool" : "action", live: true, def: "0",
      label: `${toggle ? "Switch" : "Run"}: ${t[2]}`, options: [], min: 0, max: 0, step: 1, unit: "" });
  }
  return [...mods.values()].filter((m) => m.fields.length);
}
