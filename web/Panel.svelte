<script lang="ts">
  // The rules by clicking, as the editor on the goggles; both write data/triggers/rules.txt.
  import type { PanelClient } from "#tg/panel";
  import { CHANNELS, LIMITS, loops, OSD_TEXTS, parseRules, parseSettings, POSITIONS, printRules, TRIGGERS, usesController, type Action, type Cond, type Field, type Mod, type Rule } from "./rules.ts";

  let { client }: { client: PanelClient } = $props();

  // the installed version's settings: Goggles 3, then the flat layout
  const CURRENT = ["/vendor/tinkerglass/current", "/data/tinkerglass/current"];
  const STATUS = `/data/tinkerglass/run/${client.manifest.id}/status`;

  let rules = $state<Rule[]>([]);
  let all = $state<Mod[]>([]);
  // what a rule can change, and what it can wait for
  const only = (keep: (f: Field) => boolean) => all.map((m) => ({ ...m, fields: m.fields.filter(keep) })).filter((m) => m.fields.length);
  const mods = $derived(only((f) => f.live));
  const readable = $derived(only((f) => f.type !== "action"));
  let saved = $state("");
  let config = $state<Record<string, string>>({});
  let held = $state<number[]>([]);
  let detail = $state("");
  let signals = $state<Record<string, number>>({});
  let ready = $state(false);
  let busy = $state(false);
  let error = $state("");
  const looped = $derived(loops(rules));
  const text = $derived(printRules(rules));
  const dirty = $derived(ready && text !== saved);

  const message = (e: unknown) => (e instanceof Error ? e.message : String(e));
  const decode = (b: Uint8Array) => new TextDecoder().decode(b);

  async function load() {
    let failure: unknown;
    let settings: string | null = null, menu = "";
    for (const dir of CURRENT) {
      try { settings = decode(await client.readFile(`${dir}/settings`)); } catch (e) { failure ??= e; continue; }
      try { menu = decode(await client.readFile(`${dir}/menu`)); } catch { /* only their settings then */ }
      break;
    }
    if (settings === null) throw failure;
    all = parseSettings(settings, menu, client.manifest.id);
    const file = await client.readData("rules");
    rules = file ? parseRules(decode(file)) : [];
    saved = printRules(rules);
    config = await client.getConfig();
    ready = true;
  }

  async function poll() {
    try {
      const t = decode(await client.readFile(STATUS));
      const line = (k: string) => t.split("\n").find((l) => l.startsWith(`${k}=`))?.slice(k.length + 1) ?? "";
      signals = Object.fromEntries(line("signals").split(",").filter(Boolean).map((s) => [s.split(":")[0], Number(s.split(":")[1])]));
      detail = line("detail");
      held = line("rules").split(",").filter(Boolean).map(Number);
    } catch { signals = {}; held = []; detail = ""; }     // the UI is not running
  }

  $effect(() => {
    load().catch((e) => { error = message(e); });
    let stop = false;
    (async () => { while (!stop) { await poll(); await new Promise((r) => setTimeout(r, 2000)); } })();
    return () => { stop = true; };
  });

  async function save() {
    busy = true;
    error = "";
    const now = text;
    try { await client.writeData("rules", new TextEncoder().encode(now)); saved = now; }
    catch (e) { error = message(e); }
    busy = false;
  }

  async function setting(key: string, value: string) {
    error = "";
    try { await client.setConfig({ [key]: value }); config = { ...config, [key]: value }; }
    catch (e) { error = message(e); }
  }

  const field = (a: Action): Field | undefined => mods.find((m) => m.id === a.mod)?.fields.find((f) => f.key === a.key);
  // a setting once per rule: it cannot have two values
  const free = (r: Rule, m: Mod, own?: Action) => m.fields.filter((f) => !r.sets.some((s) => s !== own && s.mod === m.id && s.key === f.key));

  function choices(f: Field): [string, string][] {
    if (f.type === "action") return [["1", "Run once"]];
    if (f.type === "bool") return [["1", "On"], ["0", "Off"]];
    if (f.type === "enum") return f.options.map((o) => [o, o]);
    const out: [string, string][] = [];
    for (let v = f.min; v <= f.max && out.length < 1000; v += f.step) out.push([String(v), f.unit ? `${v} ${f.unit}` : String(v)]);
    return out;
  }
  function make(m: Mod, f: Field): Action {
    if (f.type === "action") return { mod: m.id, key: f.key, then: "1", other: null };
    const def = f.type === "bool" ? "0" : f.def;
    return { mod: m.id, key: f.key, then: choices(f).find(([v]) => v !== def)?.[0] ?? def, other: def };
  }
  function addSet(r: Rule) {
    const last = mods.findIndex((m) => m.id === r.sets.at(-1)?.mod);
    for (const m of [...(last >= 0 ? [mods[last]] : []), ...mods]) {
      const f = free(r, m)[0];
      if (f) { r.sets.push(make(m, f)); return; }
    }
  }
  function changeMod(r: Rule, i: number, id: string) {
    const m = mods.find((x) => x.id === id), f = m && free(r, m, r.sets[i])[0];
    if (m && f) r.sets[i] = make(m, f);
  }
  function changeKey(r: Rule, i: number, key: string) {
    const m = mods.find((x) => x.id === r.sets[i].mod), f = m?.fields.find((x) => x.key === key);
    if (m && f) r.sets[i] = make(m, f);
  }
  const condField = (c: Cond) => readable.find((m) => m.id === c.args[0])?.fields.find((f) => f.key === c.args[1]);
  function watch(c: Cond, f: Field | undefined, mod: string) {
    if (f) c.args = [mod, f.key, f.type === "bool" ? "1" : choices(f)[0]?.[0] ?? f.def];
  }
  function defaults(id: string): string[] {
    if (id === "rc") return ["5", "3"];
    if (id === "osd") return [OSD_TEXTS[0]];
    if (id === "battery") return ["30"];
    if (id === "flight") return ["3"];
    if (id === "temp") return ["75"];
    if (id === "setting") {
      const m = readable[0], f = m?.fields[0];
      return f ? [m.id, f.key, f.type === "bool" ? "1" : choices(f)[0]?.[0] ?? f.def] : ["", "", ""];
    }
    return TRIGGERS[id].args ? [TRIGGERS[id].args![0][0]] : [];
  }
  function changeTrigger(c: Cond, id: string) {
    c.trigger = id;
    c.args = defaults(id);
  }
  function up(i: number) { [rules[i - 1], rules[i]] = [rules[i], rules[i - 1]]; }
  const add = () => rules.push({ on: true, any: false, toggle: false, conds: [{ trigger: "connected", not: false, args: [] }], sets: [] });

  function badge(r: Rule, i: number): string {
    if (!r.on) return "off";
    if (!r.conds.length || !r.sets.length) return "not complete";
    if (looped[i]) return "does nothing: it changes its own trigger";
    if (dirty) return "not saved";
    return held[i] === 1 ? "active now" : held[i] === 0 ? "waiting" : "";
  }
  const drone = $derived(signals.connected === 1 ? `connected${signals.armed === 1 ? ", armed" : ""}` : signals.connected === 0 ? "not connected" : "not known");
</script>

<div class="stack">
  {#if error}<p class="note warn" role="alert">{error}</p>{/if}
  {#if !ready}
    {#if !error}<p class="muted">Reading the installed mods…</p>{/if}
  {:else}
    <div class="row">
      <label class="row"><input type="checkbox" checked={config.enabled !== "0"} onchange={(e) => setting("enabled", e.currentTarget.checked ? "1" : "0")}> Triggers on</label>
      <label class="row">Wait before switching back
        <select value={config.release_s ?? "3"} onchange={(e) => setting("release_s", e.currentTarget.value)}>
          {#each Array.from({ length: 31 }, (_, n) => String(n)) as n (n)}<option value={n}>{n} s</option>{/each}
        </select></label>
      <span class="small muted">Drone: {drone}</span>
    </div>
    {#if detail.startsWith("Controller in use")}<p class="note warn" role="alert">Another mod reads the controller now. Turn StickTime off and close ELRS Sticks.</p>{/if}

    {#each rules as r, i (r)}
      <section class="note" aria-label={`Rule ${i + 1}`}>
        <div class="row">
          <strong>Rule {i + 1}</strong>
          <label class="row"><input type="checkbox" bind:checked={r.on}> On</label>
          <span class="small muted" class:active={!dirty && r.on && held[i] === 1}>{badge(r, i)}</span>
          <span class="end row">
            {#if i}<button onclick={() => up(i)}>Move up</button>{/if}
            <button onclick={() => rules.splice(i, 1)}>Delete rule</button>
          </span>
        </div>

        <div class="row">
          <span class="lead">When</span>
          {#if r.conds.length > 1}
            <select aria-label="Triggers needed" value={r.any ? "any" : "all"} onchange={(e) => { r.any = e.currentTarget.value === "any"; }}>
              <option value="all">all of these (AND)</option><option value="any">any of these (OR)</option>
            </select>
          {/if}
        </div>
        {#each r.conds as c, k (c)}
          {@const info = TRIGGERS[c.trigger]}
          <div class="row line">
            <select aria-label="Trigger" value={c.trigger} onchange={(e) => changeTrigger(c, e.currentTarget.value)}>
              {#if !info}<option value={c.trigger}>unknown: {c.trigger}</option>{/if}
              {#each Object.entries(TRIGGERS) as [id, t] (id)}<option value={id}>{t.label}</option>{/each}
            </select>
            {#if info}
              {#if c.trigger === "rc"}
                <select aria-label="Channel" value={c.args[0]} onchange={(e) => { c.args[0] = e.currentTarget.value; }}>
                  {#each CHANNELS as [v, label] (v)}<option value={v}>{label}</option>{/each}
                </select>
              {:else if c.trigger === "setting"}
                {@const m = readable.find((x) => x.id === c.args[0])}
                <select aria-label="Watched mod" value={c.args[0]} onchange={(e) => { const x = readable.find((y) => y.id === e.currentTarget.value); watch(c, x?.fields[0], x?.id ?? ""); }}>
                  {#if !m}<option value={c.args[0]}>{c.args[0]} (not installed)</option>{/if}
                  {#each readable as x (x.id)}<option value={x.id}>{x.name}</option>{/each}
                </select>
                <select aria-label="Watched setting" value={c.args[1]} onchange={(e) => watch(c, m?.fields.find((f) => f.key === e.currentTarget.value), c.args[0])}>
                  {#if !condField(c)}<option value={c.args[1]}>{c.args[1]} (not there)</option>{/if}
                  {#each m?.fields ?? [] as x (x.key)}<option value={x.key}>{x.label}</option>{/each}
                </select>
              {/if}
              {@const number = c.trigger === "setting" && condField(c)?.type === "int"}
              <select aria-label="State" value={c.not ? "not" : "is"} onchange={(e) => { c.not = e.currentTarget.value === "not"; }}>
                <option value="is">{number ? "at least" : info.yes}</option><option value="not">{number ? "below" : info.no}</option>
              </select>
              {#if c.trigger === "osd"}
                <input aria-label="Text" list="osd-texts" maxlength="24" value={c.args[0]}
                  onchange={(e) => { const v = e.currentTarget.value.replace(/[^ -~]/g, "").trim(); if (v) c.args[0] = v; e.currentTarget.value = c.args[0]; }}>
              {:else if info.count}
                {@const last = info.count - 1}
                {@const f = condField(c)}
                {@const list = c.trigger === "rc" ? POSITIONS : c.trigger === "setting" ? (f ? choices(f) : []) : info.args ?? []}
                <select aria-label="Value" value={c.args[last]} onchange={(e) => { c.args[last] = e.currentTarget.value; }}>
                  {#if !list.some(([v]) => v === c.args[last])}<option value={c.args[last]}>{c.args[last]}</option>{/if}
                  {#each list as [v, label] (v)}<option value={v}>{label}</option>{/each}
                </select>
              {/if}
            {/if}
            <button aria-label="Remove trigger" onclick={() => r.conds.splice(k, 1)}>Remove</button>
          </div>
        {/each}
        {#if r.conds.length < LIMITS.conds}
          <div class="line"><button onclick={() => r.conds.push({ trigger: r.conds.length ? "armed" : "connected", not: false, args: [] })}>Add trigger</button></div>
        {/if}

        {#if usesController(r)}
          <p class="small line">Needs the ELRS Joy mod, switched on. <strong>Turn StickTime off</strong> and close ELRS Sticks: only one mod at a time can read the controller.</p>
        {/if}
        <label class="row line">The rule applies
          <select value={r.toggle ? "toggle" : "while"} onchange={(e) => { r.toggle = e.currentTarget.value === "toggle"; }}>
            <option value="while">while the triggers are met</option><option value="toggle">on, then off, each time they are met</option>
          </select></label>

        <span class="lead">Then set</span>
        {#each r.sets as s, k (s)}
          {@const f = field(s)}
          {@const m = mods.find((x) => x.id === s.mod)}
          <div class="row line">
            <select aria-label="Mod" value={s.mod} onchange={(e) => changeMod(r, k, e.currentTarget.value)}>
              {#if !m}<option value={s.mod}>{s.mod} (not installed)</option>{/if}
              {#each mods as x (x.id)}<option value={x.id} disabled={x.id !== s.mod && !free(r, x, s).length}>{x.name}</option>{/each}
            </select>
            <select aria-label="Setting" value={s.key} onchange={(e) => changeKey(r, k, e.currentTarget.value)}>
              {#if !f}<option value={s.key}>{s.key} (not there)</option>{/if}
              {#if m}{#each free(r, m, s) as x (x.key)}<option value={x.key}>{x.label}</option>{/each}{/if}
            </select>
            {#if f?.type === "action"}<span class="small muted">once, each time the triggers are met</span>
            {:else if f}
              <label class="row">to <select value={s.then} onchange={(e) => { s.then = e.currentTarget.value; }}>
                {#each choices(f) as [v, label] (v)}<option value={v}>{label}</option>{/each}
              </select></label>
              <label class="row">otherwise <select value={s.other === null ? "keep" : `=${s.other}`}
                onchange={(e) => { const v = e.currentTarget.value; s.other = v === "keep" ? null : v.slice(1); }}>
                {#each choices(f) as [v, label] (v)}<option value={`=${v}`}>{label}</option>{/each}
                <option value="keep">leave as it is</option>
              </select></label>
            {/if}
            <button aria-label="Remove setting" onclick={() => r.sets.splice(k, 1)}>Remove</button>
          </div>
        {/each}
        {#if r.sets.length < LIMITS.sets && mods.length}
          <div class="line"><button onclick={() => addSet(r)}>Add setting</button></div>
        {/if}
      </section>
    {/each}

    {#if !mods.length}<p class="muted">No installed mod has anything a rule can change.</p>{/if}
    <div class="row">
      {#if rules.length < LIMITS.rules}<button onclick={add}>New rule</button>{/if}
      <button disabled={!dirty || busy} onclick={save}>{busy ? "Saving…" : dirty ? "Save rules" : "Saved"}</button>
    </div>
    <p class="small muted">The first rule that applies decides a setting. Settings that need a restart of the UI are not listed.</p>
    <datalist id="osd-texts">{#each OSD_TEXTS as t (t)}<option value={t}></option>{/each}</datalist>
  {/if}
</div>

<style>
  .end { margin-left: auto; }
  .lead { font-weight: 600; }
  .line { padding-left: 12px; }
  .active { color: #2e9e58; opacity: 1; font-weight: 600; }
  p { margin: 0; }
  select { max-width: 100%; }
</style>
