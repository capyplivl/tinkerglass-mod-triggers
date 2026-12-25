<script lang="ts">
  // The rules by clicking, as the editor on the goggles; both write data/capyplivl_triggers/rules.txt.
  import type { PanelClient } from "#tg/panel";
  import { LIMITS, parseRules, parseSettings, printRules, TRIGGERS, type Action, type Cond, type Field, type Mod, type Rule } from "./rules.ts";

  let { client }: { client: PanelClient } = $props();

  // the installed version's settings: Goggles 3, then the flat layout
  const SETTINGS = ["/vendor/tinkerglass/current/settings", "/data/tinkerglass/current/settings"];
  const STATUS = `/data/tinkerglass/run/${client.manifest.id}/status`;

  let rules = $state<Rule[]>([]);
  let mods = $state<Mod[]>([]);
  let saved = $state("");
  let config = $state<Record<string, string>>({});
  let held = $state<number[]>([]);
  let signals = $state<Record<string, number>>({});
  let ready = $state(false);
  let busy = $state(false);
  let error = $state("");
  const text = $derived(printRules(rules));
  const dirty = $derived(ready && text !== saved);

  const message = (e: unknown) => (e instanceof Error ? e.message : String(e));
  const decode = (b: Uint8Array) => new TextDecoder().decode(b);

  async function load() {
    let failure: unknown;
    let settings: string | null = null;
    for (const path of SETTINGS) {
      try { settings = decode(await client.readFile(path)); break; } catch (e) { failure ??= e; }
    }
    if (settings === null) throw failure;
    mods = parseSettings(settings, client.manifest.id);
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
      held = line("rules").split(",").filter(Boolean).map(Number);
    } catch { signals = {}; held = []; }     // the UI is not running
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
    if (f.type === "bool") return [["1", "On"], ["0", "Off"]];
    if (f.type === "enum") return f.options.map((o) => [o, o]);
    const out: [string, string][] = [];
    for (let v = f.min; v <= f.max && out.length < 1000; v += f.step) out.push([String(v), f.unit ? `${v} ${f.unit}` : String(v)]);
    return out;
  }
  function make(m: Mod, f: Field): Action {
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
  function changeTrigger(c: Cond, id: string) {
    c.trigger = id;
    c.arg = TRIGGERS[id].args ? (id === "battery" ? 30 : TRIGGERS[id].args![0][0]) : 0;
  }
  function up(i: number) { [rules[i - 1], rules[i]] = [rules[i], rules[i - 1]]; }
  const add = () => rules.push({ on: true, any: false, conds: [{ trigger: "connected", not: false, arg: 0 }], sets: [] });

  function badge(r: Rule, i: number): string {
    if (!r.on) return "off";
    if (!r.conds.length || !r.sets.length) return "not complete";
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
              <select aria-label="State" value={c.not ? "not" : "is"} onchange={(e) => { c.not = e.currentTarget.value === "not"; }}>
                <option value="is">{info.yes}</option><option value="not">{info.no}</option>
              </select>
              {#if info.args}
                <select aria-label="Value" value={String(c.arg)} onchange={(e) => { c.arg = Number(e.currentTarget.value); }}>
                  {#if !info.args.some(([v]) => v === c.arg)}<option value={String(c.arg)}>{c.arg}</option>{/if}
                  {#each info.args as [v, label] (v)}<option value={String(v)}>{label}</option>{/each}
                </select>
              {/if}
            {/if}
            <button aria-label="Remove trigger" onclick={() => r.conds.splice(k, 1)}>Remove</button>
          </div>
        {/each}
        {#if r.conds.length < LIMITS.conds}
          <div class="line"><button onclick={() => r.conds.push({ trigger: r.conds.length ? "armed" : "connected", not: false, arg: 0 })}>Add trigger</button></div>
        {/if}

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
            {#if f}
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

    {#if !mods.length}<p class="muted">No installed mod has a setting that applies live.</p>{/if}
    <div class="row">
      {#if rules.length < LIMITS.rules}<button onclick={add}>New rule</button>{/if}
      <button disabled={!dirty || busy} onclick={save}>{busy ? "Saving…" : dirty ? "Save rules" : "Saved"}</button>
    </div>
    <p class="small muted">The first rule that applies decides a setting. Settings that need a restart of the UI are not listed.</p>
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
