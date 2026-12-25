// The rules file, as rules.h reads and writes it (the format is described there).
export interface Cond { trigger: string; not: boolean; arg: number }
export interface Action { mod: string; key: string; then: string; other: string | null }   // null: leave it as it is
export interface Rule { on: boolean; any: boolean; conds: Cond[]; sets: Action[] }

export const LIMITS = { rules: 24, conds: 6, sets: 16 };

export const TRIGGERS: Record<string, { label: string; yes: string; no: string; args?: [number, string][] }> = {
  connected: { label: "Drone", yes: "connected", no: "not connected" },
  armed: { label: "Drone motors", yes: "armed", no: "not armed" },
  aircraft: {
    label: "Connected drone", yes: "is", no: "is not",
    args: [[141, "O4 Air Unit Pro"], [140, "O4 Air Unit"], [124, "O3 Air Unit"], [152, "Avata 2"], [159, "Avata 360"],
      [289, "Avata"], [182, "Neo"], [158, "Neo 2"], [120, "Air 3"], [126, "Mini 4 Pro"]],
  },
  goggles_rec: { label: "Goggles recording", yes: "on", no: "off" },
  air_rec: { label: "Drone recording", yes: "on", no: "off" },
  real_view: { label: "Real View", yes: "open", no: "closed" },
  analog: { label: "Analog mode", yes: "on", no: "off" },
  battery: { label: "Goggles battery", yes: "below", no: "not below", args: [10, 20, 30, 40, 50, 60, 70, 80, 90].map((n) => [n, `${n} %`]) },
};

export function parseRules(text: string): Rule[] {
  const lines = text.split(/\r?\n/).filter(Boolean);
  if (!lines.length) return [];
  if (lines[0] !== "triggers\t1") throw new Error("not a rules file");
  const rules: Rule[] = [];
  for (const line of lines.slice(1)) {
    const t = line.split("\t");
    const r = rules.at(-1);
    if (t[0] === "rule") rules.push({ on: t[1] === "on", any: t[2] === "any", conds: [], sets: [] });
    else if (!r) continue;
    else if (t[0] === "if") {
      const info = Object.hasOwn(TRIGGERS, t[2] ?? "") ? TRIGGERS[t[2]] : undefined;
      const arg = info?.args ? Number(t[3]) : 0;
      // a rule that lost a condition would apply more often than asked for
      if (!info || !Number.isInteger(arg) || t.length !== (info.args ? 4 : 3)) r.on = false;
      r.conds.push({ trigger: t[2] ?? "unknown", not: t[1] === "not", arg: Number.isInteger(arg) ? arg : 0 });
    } else if (t[0] === "set" && (t.length === 4 || (t.length === 5 && t[4].startsWith("="))))
      r.sets.push({ mod: t[1], key: t[2], then: t[3], other: t.length === 5 ? t[4].slice(1) : null });
    else r.on = false;
  }
  return rules;
}

export function printRules(rules: Rule[]): string {
  const out = ["triggers\t1"];
  for (const r of rules) {
    out.push(`rule\t${r.on ? "on" : "off"}\t${r.any ? "any" : "all"}`);
    for (const c of r.conds) out.push(`if\t${c.not ? "not" : "is"}\t${c.trigger}${TRIGGERS[c.trigger]?.args ? `\t${c.arg}` : ""}`);
    for (const s of r.sets) out.push(`set\t${s.mod}\t${s.key}\t${s.then}${s.other === null ? "" : `\t=${s.other}`}`);
  }
  return out.join("\n") + "\n";
}

export interface Field { key: string; type: "bool" | "int" | "enum"; def: string; label: string; options: string[]; min: number; max: number; step: number; unit: string }
export interface Mod { id: string; name: string; fields: Field[] }

/** The installed mods' settings that apply live (the version's `settings` file, as tgc_cfg_fields reads it). */
export function parseSettings(text: string, self: string): Mod[] {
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
        key: t[2], type: t[0], def: t[3], label: t[4], options: t[0] === "enum" ? o : [],
        min: Number(o[0]) || 0, max: Number(o[1]) || 0, step: Number(o[2]) || 1, unit: t[0] === "int" ? o[3] ?? "" : "",
      } });
    }
  }
  for (const { mod, f } of fields) if (live.has(`${mod}\t${f.key}`) && mod !== self) mods.get(mod)?.fields.push(f);
  return [...mods.values()].filter((m) => m.fields.length);
}
