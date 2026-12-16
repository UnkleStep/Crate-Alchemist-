/* =========================================================================
   The rack: slot cards, picking, a shared transport clock, live ON/OFF,
   per-slot reroll / lock / pan / volume, your track in sync, saved sets,
   export.
   ========================================================================= */
const EXPORT_SR = 44100; // Maschine's default project rate
const MAX_SLOTS = 8;
const PARTS = { drums: "Drums", bass: "Bass", keys: "Keys", other: "Extra" };
const PICK_PRIORITY = { drums: 0, keys: 1, bass: 2, other: 3 };

let targetBpm = 120;
let tempoTouched = false;
const SETTINGS_KEY = "crate-alchemist-rack";
const settings = (() => {
  const d = { key: "auto", quantize: "beat", variety: 35, master: 85, cratesOpen: true, listen: true };
  try { return Object.assign(d, JSON.parse(localStorage.getItem(SETTINGS_KEY) || "{}")); } catch (e) { return d; }
})();
function saveSettings() { try { localStorage.setItem(SETTINGS_KEY, JSON.stringify(settings)); } catch (e) {} }

let slotSeq = 0;
function newSlot(type, extra) {
  return Object.assign({ id: `s${++slotSeq}`, type, sampleId: null, locked: false, on: true, solo: false, vol: 80, pan: 0,
    keyMatch: type === "bass" || type === "keys", folder: "*", back: [], pendingAt: 0, busy: false }, extra || {});
}
let slotState = ["drums", "bass", "keys", "other"].map((t) => newSlot(t));
let selectedId = null;
const undoStack = [];

function slotById(id) { return slotState.find((s) => s.id === id); }
function slotRec(slot) { return slot && slot.sampleId ? samples.get(slot.sampleId) || null : null; }
function slotName(slot) {
  const same = slotState.filter((s) => s.type === slot.type);
  return same.length > 1 ? `${PARTS[slot.type]} ${same.indexOf(slot) + 1}` : PARTS[slot.type];
}
function nextFrame() { return new Promise((r) => requestAnimationFrame(() => setTimeout(r, 0))); }

/* ---------- project key ---------- */
function isManualKey() { return settings.key !== "auto"; }
function keySourceSlot() { return slotState.find((s) => s.type === "keys" && slotRec(s)) || null; }
function resolveProjectKey() {
  if (isManualKey()) return parseKey(settings.key);
  const ks = keySourceSlot();
  return ks ? parseKey(effField(slotRec(ks), "key")) : null;
}
function slotShift(slot, rec) {
  if (!rec || !slot.keyMatch || slot.type === "drums") return 0;
  const pk = resolveProjectKey();
  if (!pk) return 0;
  return semitonesToProjectKey(effField(rec, "key"), pk, slot.type === "bass");
}

/* ---------- picking ---------- */
// Tempo first: anything needing more than ~35% stretch is out (half and
// double time count as close). Then key: a slot with Key match on ranks
// sounds by how small a re-pitch they need; with it off, bass and keys
// stay on keys that sit well with the project key.
function eligibleForSlot(slot) {
  let list = Array.from(samples.values()).filter((r) => !r.error);
  list = list.filter((r) => slot.type === "other" || effField(r, "type") === slot.type);
  if (slot.folder && slot.folder !== "*") list = list.filter((r) => packOf(r) === slot.folder);
  let scored = list.map((r) => {
    const bpm = effField(r, "bpm");
    const ratios = [bpm / targetBpm, (bpm * 2) / targetBpm, (bpm / 2) / targetBpm];
    const best = ratios.reduce((a, b) => (Math.abs(Math.log(b)) < Math.abs(Math.log(a)) ? b : a));
    return { r, dist: Math.abs(Math.log(best)) };
  }).filter((x) => x.dist < Math.log(1.35));
  const pk = resolveProjectKey();
  const definesKey = !isManualKey() && keySourceSlot() === slot;
  if (slot.keyMatch && slot.type !== "drums" && pk && !definesKey) {
    return scored.map((x) => ({ ...x, cost: x.dist + 0.04 * Math.abs(semitonesToProjectKey(effField(x.r, "key"), pk, slot.type === "bass")) }))
      .sort((a, b) => a.cost - b.cost).map((x) => x.r);
  }
  scored.sort((a, b) => a.dist - b.dist);
  list = scored.map((x) => x.r);
  if (!slot.keyMatch && (slot.type === "bass" || slot.type === "keys") && pk && !definesKey) {
    const fits = list.filter((r) => camelotCompatible(keyToString(pk), effField(r, "key")));
    if (fits.length) list = fits;
  }
  return list;
}

function pushBack(slot, id) {
  if (!id) return;
  slot.back.push(id);
  if (slot.back.length > 30) slot.back.shift();
}
function pickForSlot(slot, avoidCurrent) {
  const prev = slot.sampleId;
  let pool = listenOn() ? rankForSlot(slot).filter((m) => m.score > 0).map((m) => m.r) : eligibleForSlot(slot);
  if (!pool.length) { slot.sampleId = null; return false; }
  // don't deal the same sound into two slots when there's another choice
  const inUse = new Set(slotState.filter((s) => s !== slot && s.sampleId).map((s) => s.sampleId));
  const v = settings.variety / 100;
  let chosen;
  if (avoidCurrent && prev && v < 0.1) {
    // low variety: step through the ranking in order, skipping sounds used elsewhere
    const i = pool.findIndex((r) => r.id === prev);
    for (let n = 1; n <= pool.length && !chosen; n++) { const r = pool[(i + n) % pool.length]; if (!inUse.has(r.id)) chosen = r; }
    chosen = chosen || pool[(i + 1) % pool.length];
  } else {
    if (avoidCurrent && prev && pool.length > 1) pool = pool.filter((r) => r.id !== prev);
    const fresh = pool.filter((r) => !inUse.has(r.id));
    if (fresh.length) pool = fresh;
    const k = Math.max(1, Math.min(pool.length, Math.round(1 + v * Math.max(0, pool.length * 0.6 - 1))));
    chosen = pool[Math.floor(Math.random() * k)];
  }
  slot.sampleId = chosen.id;
  if (prev && prev !== chosen.id) pushBack(slot, prev);
  return true;
}
function snapshot() { return slotState.map((s) => ({ id: s.id, sampleId: s.sampleId })); }
function pushUndo() { undoStack.push(snapshot()); if (undoStack.length > 40) undoStack.shift(); }
function undo() {
  const snap = undoStack.pop();
  if (!snap) { toast("Nothing to undo yet."); return; }
  snap.forEach((x) => { const s = slotById(x.id); if (s) s.sampleId = x.sampleId; });
  renderSlots();
}
function rerollAll(avoidCurrent = true) {
  if (!samples.size) { toast("Add a folder of samples first."); return; }
  if (!tempoTouched) { const b = suggestLibraryTempo(); if (b) setBpm(b, true); }
  pushUndo();
  slotState.filter((s) => !s.locked).sort((a, b) => PICK_PRIORITY[a.type] - PICK_PRIORITY[b.type]).forEach((s) => pickForSlot(s, avoidCurrent));
  renderSlots();
  const empty = slotState.filter((s) => !s.sampleId && !s.locked).length;
  if (empty) toast(`${empty} slot${empty === 1 ? "" : "s"} found nothing near ${fmtBpm(targetBpm)} bpm${slotState.some((s) => s.folder !== "*") ? " in its folder" : ""}.`);
}
function rerollSlot(slot) {
  if (!samples.size) { toast("Add a folder of samples first."); return; }
  pushUndo();
  if (!pickForSlot(slot, true)) toast(`Nothing for ${slotName(slot)} near ${fmtBpm(targetBpm)} bpm.`);
  renderSlots();
}
function backSlot(slot) {
  const id = slot.back.pop();
  if (!id || !samples.get(id)) { toast("No earlier pick in this slot."); return; }
  pushUndo();
  slot.sampleId = id;
  renderSlots();
}
function suggestLibraryTempo() {
  const drumBpms = Array.from(samples.values()).filter((r) => !r.error && effField(r, "type") === "drums").map((r) => effField(r, "bpm"));
  if (!drumBpms.length) return null;
  drumBpms.sort((a, b) => a - b);
  return Math.round(drumBpms[Math.floor(drumBpms.length / 2)]);
}

/* ---------- Listen: rank against your track ---------- */
let reference = null; // { name, buffer, profile, bpm, pc, mode, startBar, nudgeBeats, on, vol, loop, keyWasSet }
function listenOn() { return !!reference && settings.listen; }
const ROOM_WORDS = { low: "down low", mid: "in the middle", high: "up top" };
function refFeel() { return reference && reference.profile.feel; }

function matchSample(slot, rec, pool, usedElsewhere) {
  const f = refFeel();
  const why = [];
  const cautions = [];
  const isDrumSlot = slot.type === "drums";
  const bpm = effField(rec, "bpm");
  const eff = effectiveBpm(rec);
  const dist = Math.abs(Math.log(eff / targetBpm));
  const tempo = Math.max(0, 1 - dist / Math.log(1.35));
  const pct = Math.round((Math.exp(dist) - 1) * 100);
  const relation = Math.abs(eff - bpm) > 0.01 ? (eff > bpm ? "half-time" : "double-time") : "";
  if (pct <= 1) why.push({ w: 0.3 * tempo, t: relation ? `${relation}, same groove` : "same tempo" });
  else if (pct <= 6) why.push({ w: 0.25 * tempo, t: `${relation ? relation + ", " : ""}nudged ${pct}%` });
  if (pct > 12) cautions.push(`stretched ${pct}%`);

  let key = null;
  const pk = isManualKey() ? resolveProjectKey() : { root: reference.pc, mode: reference.mode };
  const sk = parseKey(effField(rec, "key"));
  const projName = pk ? keyToString(pk) : "";
  const isRefKey = pk && pk.root === reference.pc && pk.mode === reference.mode;
  if (!isDrumSlot && effField(rec, "type") !== "drums") {
    if (!pk || !sk) key = 0.5;
    else {
      const sameKey = sk.root === pk.root && sk.mode === pk.mode;
      const relRoot = pk.mode === "minor" ? (pk.root + 3) % 12 : (pk.root + 9) % 12;
      const relative = sk.mode !== pk.mode && sk.root === relRoot;
      if (sameKey) { key = 1; why.push({ w: 0.3, t: isRefKey ? `in ${projName} like the track` : `in ${projName}` }); }
      else if (relative) { key = 0.95; why.push({ w: 0.28, t: isRefKey ? "same notes as the track" : `same notes as ${projName}` }); }
      else if (slot.keyMatch) {
        const st = semitonesToProjectKey(effField(rec, "key"), pk, slot.type === "bass");
        key = Math.max(0, 1 - Math.abs(st) / 8);
        if (Math.abs(st) <= 2) why.push({ w: 0.2, t: `small re-pitch into ${projName}` });
        else cautions.push(`re-pitched ${fmtShift(st)}`);
      } else if (camelotCompatible(projName, effField(rec, "key"))) { key = 0.75; why.push({ w: 0.2, t: "neighbour key on the wheel" }); }
      else { key = 0.15; cautions.push(`may clash with ${projName}`); }
    }
  }

  let role = 1;
  const rf = rec.feel;
  if (slot.type === "other") {
    const t = effField(rec, "type");
    role = { other: 0.85, keys: 0.6, drums: 0.4, bass: 0.25 }[t] || 0.5;
    if (f && f.mostRoom && rf && rf.loudest === f.mostRoom) { role += 0.3; why.push({ w: 0.15, t: `fills the open space ${ROOM_WORDS[f.mostRoom]}` }); }
  }
  if (usedElsewhere) { role = 0; cautions.push(`already in ${usedElsewhere}`); }

  let feel = 0.5;
  if (f && rf) {
    const brightP = percentileIn(pool.bright, Math.log(rf.centroid || 500));
    const busyP = percentileIn(pool.busy, rf.busy);
    const b = 1 - Math.abs(brightP - f.brightness.score);
    const u = 1 - Math.abs(busyP - f.busyness.score);
    const wB = { drums: 0.4, bass: 0.6, keys: 0.7 }[slot.type] ?? 0.5;
    feel = wB * b + (1 - wB) * u;
    if (b >= 0.75) why.push({ w: 0.25 * b * wB, t: `${f.brightness.label} like the track` });
    else if (b < 0.35) cautions.push(brightP > f.brightness.score ? "brighter than the track" : "darker than the track");
    if (u >= 0.75 && (slot.type === "drums" || slot.type === "bass")) why.push({ w: 0.25 * u * (1 - wB), t: `${f.busyness.label} like the track's groove` });
    else if (u < 0.3 && slot.type === "drums") cautions.push(busyP > f.busyness.score ? "busier than the track" : "sparser than the track");
  }

  const W = key == null ? { tempo: 0.38, key: 0, role: 0.17, feel: 0.45 } : { tempo: 0.3, key: 0.3, role: 0.15, feel: 0.25 };
  const total = W.tempo * tempo + W.key * (key || 0) + W.role * Math.min(1, role) + W.feel * feel;
  why.sort((a, b) => b.w - a.w);
  return { r: rec, score: Math.round(100 * total), why: why.slice(0, 2).map((x) => x.t), caution: cautions[0] || "" };
}
function rankForSlot(slot) {
  const eligible = eligibleForSlot(slot);
  const feels = eligible.map((r) => r.feel).filter(Boolean);
  const pool = { bright: sortedPool(feels.map((x) => Math.log(x.centroid || 500))), busy: sortedPool(feels.map((x) => x.busy)) };
  const used = new Map();
  slotState.forEach((s) => { if (s !== slot && s.sampleId) used.set(s.sampleId, slotName(s)); });
  return eligible.map((r) => matchSample(slot, r, pool, used.get(r.id)))
    .sort((a, b) => b.score - a.score || a.r.relPath.localeCompare(b.r.relPath));
}
function matchFor(slot, rec) {
  if (!listenOn() || !rec) return null;
  return rankForSlot(slot).find((x) => x.r.id === rec.id) || null;
}

/* ---------- stems: tempo-matched, re-pitched, looped to whole bars ---------- */
const stemCache = new Map();
function renderSlotStem(slot, rec) {
  const bpm = effectiveBpm(rec);
  const semitones = slotShift(slot, rec);
  const algorithm = effField(rec, "type") === "drums" ? "wsola" : "pv";
  const cacheKey = `${rec.id}|${bpm}|${targetBpm}|${semitones}|${algorithm}`;
  if (stemCache.has(cacheKey)) return { channels: stemCache.get(cacheKey), semitones };
  const nativeSr = rec.buffer.sampleRate;
  const alpha = bpm / targetBpm;
  const outChannels = [];
  for (let c = 0; c < rec.buffer.numberOfChannels; c++) {
    const processed = SampleAnalysis.stretchAndShift(rec.buffer.getChannelData(c), nativeSr, alpha, semitones, resample, algorithm);
    outChannels.push(resample(processed, nativeSr, EXPORT_SR));
  }
  stemCache.set(cacheKey, outChannels);
  if (stemCache.size > 40) stemCache.delete(stemCache.keys().next().value);
  return { channels: outChannels, semitones };
}
function loopToLength(channelArrays, sampleRate, targetSeconds) {
  const targetLen = Math.round(targetSeconds * sampleRate);
  const crossfadeLen = Math.min(Math.round(0.015 * sampleRate), Math.floor((channelArrays[0].length || 1) / 4));
  const out = channelArrays.map(() => new Float32Array(targetLen));
  for (let c = 0; c < channelArrays.length; c++) {
    const src = channelArrays[c];
    if (!src.length) continue;
    let pos = 0;
    while (pos < targetLen) {
      const chunk = Math.min(src.length, targetLen - pos);
      for (let i = 0; i < chunk; i++) {
        let v = src[i];
        if (pos > 0 && i < crossfadeLen) v *= i / crossfadeLen;
        out[c][pos + i] += v;
      }
      pos += chunk;
    }
  }
  return out;
}
function laneBars(rec) { return Math.min(16, naturalBars(rec.duration, effectiveBpm(rec))); }
function laneSig(slot, rec) { return `${rec.id}|${slotShift(slot, rec)}|${effField(rec, "bpm")}|${targetBpm}`; }
const loopCache = new Map();
function loopedStem(slot, rec) {
  const sig = laneSig(slot, rec);
  if (loopCache.has(sig)) return loopCache.get(sig);
  const { channels, semitones } = renderSlotStem(slot, rec);
  const bars = laneBars(rec);
  const out = { channels: loopToLength(channels, EXPORT_SR, (bars * 240) / targetBpm), bars, semitones, sig };
  loopCache.set(sig, out);
  if (loopCache.size > 32) loopCache.delete(loopCache.keys().next().value);
  return out;
}

/* =========================================================================
   Engine: one clock (t0) for everything. Every lane loops a whole number
   of bars and is started at its place on that clock, so lanes of
   different lengths, your track and anything swapped in later all stay
   locked together. ON/OFF and solo only move a gain, at the next beat or
   bar (or now), so nothing restarts. A reroll swaps in at the next bar.
   ========================================================================= */
const Engine = (() => {
  const st = { ctx: null, playing: false, t0: 0, master: null, lanes: new Map(), ref: null, raf: 0 };
  const beatSec = () => 60 / targetBpm;
  const barSec = () => 240 / targetBpm;
  const now = () => (st.ctx ? st.ctx.currentTime : 0);

  function ensureMaster() {
    const ctx = getCtx();
    st.ctx = ctx;
    if (st.master) return;
    const g = ctx.createGain();
    g.gain.value = settings.master / 100;
    const comp = ctx.createDynamicsCompressor(); // a safety limiter so stacked parts don't clip
    comp.threshold.value = -2; comp.knee.value = 2; comp.ratio.value = 20; comp.attack.value = 0.003; comp.release.value = 0.15;
    g.connect(comp); comp.connect(ctx.destination);
    st.master = { g, comp };
  }
  function anySolo() { return slotState.some((s) => s.solo && slotRec(s)); }
  function audible(slot) { return slot.on && (!anySolo() || slot.solo); }
  function boundary(kind) {
    const t = now() + 0.03;
    if (!st.playing || kind === "now") return t;
    const g = kind === "bar" ? barSec() : beatSec();
    return st.t0 + Math.max(0, Math.ceil((t - st.t0) / g - 1e-9)) * g;
  }
  function setAt(param, v, when) {
    try { param.cancelScheduledValues(when); param.setTargetAtTime(v, when, 0.005); } catch (e) { param.value = v; }
  }
  function retire(lane, when) {
    try { lane.mute.gain.cancelScheduledValues(when); lane.mute.gain.setTargetAtTime(0, when, 0.005); lane.src.stop(when + 0.1); }
    catch (e) { try { lane.src.stop(); } catch (_) {} }
  }
  function phaseOffset(when, loopDur) { let off = (when - st.t0) % loopDur; if (off < 0) off += loopDur; return off; }

  function startLane(slot, when) {
    const rec = slotRec(slot);
    if (!rec) return;
    const ctx = st.ctx;
    const stem = loopedStem(slot, rec);
    const buf = ctx.createBuffer(stem.channels.length, stem.channels[0].length, EXPORT_SR);
    for (let c = 0; c < stem.channels.length; c++) buf.copyToChannel(stem.channels[c], c);
    const loopDur = stem.bars * barSec();
    const src = ctx.createBufferSource();
    src.buffer = buf; src.loop = true; src.loopStart = 0; src.loopEnd = Math.min(loopDur, buf.duration);
    const mute = ctx.createGain();
    const vol = ctx.createGain(); vol.gain.value = slot.vol / 100;
    const pan = ctx.createStereoPanner ? ctx.createStereoPanner() : null;
    src.connect(mute); mute.connect(vol);
    if (pan) { pan.pan.value = slot.pan / 100; vol.connect(pan); pan.connect(st.master.g); } else vol.connect(st.master.g);
    const target = audible(slot) ? 1 : 0;
    mute.gain.setValueAtTime(0, Math.max(0, when - 0.01));
    mute.gain.setTargetAtTime(target, when, 0.004);
    src.start(when, phaseOffset(when, loopDur));
    const old = st.lanes.get(slot.id);
    if (old) retire(old, when);
    st.lanes.set(slot.id, { src, mute, vol, pan, sig: stem.sig, loopDur, bars: stem.bars, startAt: when, target });
  }

  function refStartSec() {
    const beat = 60 / reference.bpm;
    let g = reference.profile.tempo.beatOffsetSec || 0;
    while (g >= beat) g -= beat;
    let t = Math.max(0, g) + (reference.startBar - 1) * 4 * beat + reference.nudgeBeats * beat;
    while (t < 0) t += 4 * beat;
    return Math.min(t, Math.max(0, reference.buffer.duration - 0.5));
  }
  function refLoopInfo() {
    const start = refStartSec();
    const bar = (4 * 60) / reference.bpm;
    const avail = Math.max(1, Math.floor((reference.buffer.duration - start) / bar + 1e-6));
    let bars = reference.loop === "song" ? avail : Math.min(parseInt(reference.loop, 10), avail);
    const unit = Math.max(1, ...slotState.filter((s) => slotRec(s)).map((s) => laneBars(slotRec(s))));
    if (bars >= unit) bars = Math.floor(bars / unit) * unit;
    return { start, bars: Math.max(1, bars), sec: Math.max(1, bars) * bar, avail };
  }
  function refSig() { return [reference.name, reference.bpm, reference.startBar, reference.nudgeBeats, reference.loop].join("|"); }
  function startRef(when) {
    const ctx = st.ctx;
    const L = refLoopInfo();
    const src = ctx.createBufferSource();
    src.buffer = reference.buffer; src.loop = true; src.loopStart = L.start; src.loopEnd = L.start + L.sec;
    const mute = ctx.createGain();
    const vol = ctx.createGain(); vol.gain.value = reference.vol / 100;
    src.connect(mute); mute.connect(vol); vol.connect(st.master.g);
    const target = reference.on ? 1 : 0;
    mute.gain.setValueAtTime(0, Math.max(0, when - 0.01));
    mute.gain.setTargetAtTime(target, when, 0.004);
    src.start(when, L.start + phaseOffset(when, L.sec));
    if (st.ref) retire(st.ref, when);
    st.ref = { src, mute, vol, sig: refSig(), target, loopDur: L.sec };
  }

  async function play() {
    const live = slotState.filter((s) => slotRec(s));
    if (!live.length && !reference) { toast("Fill a slot first: add a folder, then press Reroll all."); return; }
    ensureMaster();
    if (st.ctx.state === "suspended") { try { await st.ctx.resume(); } catch (e) {} }
    stopPreview();
    st.playing = true;
    renderTransport();
    await nextFrame();
    live.forEach((s) => loopedStem(s, slotRec(s))); // render first, so every part starts together
    if (!st.playing) return;
    st.t0 = now() + 0.1;
    if (reference) startRef(st.t0);
    live.forEach((s) => startLane(s, st.t0));
    tick();
  }
  function stop() {
    st.playing = false;
    cancelAnimationFrame(st.raf);
    st.lanes.forEach((l) => { try { l.src.stop(); } catch (e) {} });
    st.lanes.clear();
    if (st.ref) { try { st.ref.src.stop(); } catch (e) {} st.ref = null; }
    slotState.forEach((s) => { s.pendingAt = 0; });
    renderTransport();
    renderSlots(true);
  }
  function toggle() { return st.playing ? stop() : play(); }

  // Bring the running lanes in line with the slots. New or changed picks are
  // rendered, then come in at the next bar (or straight away with "Now").
  let syncTimer = 0;
  function sync() {
    if (!st.playing) return;
    const keep = new Set();
    const todo = [];
    slotState.forEach((s) => {
      const rec = slotRec(s);
      if (!rec) return;
      keep.add(s.id);
      const lane = st.lanes.get(s.id);
      if (!lane || lane.sig !== laneSig(s, rec)) todo.push(s);
    });
    const swapKind = settings.quantize === "now" ? "now" : "bar";
    st.lanes.forEach((lane, id) => { if (!keep.has(id)) { retire(lane, boundary(swapKind)); st.lanes.delete(id); } });
    if (reference && (!st.ref || st.ref.sig !== refSig())) startRef(boundary("bar"));
    if (!reference && st.ref) { retire(st.ref, boundary("now")); st.ref = null; }
    applyGains();
    if (!todo.length) return;
    todo.forEach((s) => { s.busy = true; });
    clearTimeout(syncTimer);
    syncTimer = setTimeout(() => {
      todo.forEach((s) => { const rec = slotRec(s); if (rec) loopedStem(s, rec); });
      if (!st.playing) { todo.forEach((s) => { s.busy = false; }); return; }
      const when = boundary(swapKind);
      todo.forEach((s) => {
        s.busy = false;
        const rec = slotRec(s);
        const lane = st.lanes.get(s.id);
        if (rec && (!lane || lane.sig !== laneSig(s, rec))) { startLane(s, when); markPending(s, when); }
      });
      renderSlots(true);
    }, 20);
  }
  // ON/OFF and solo: schedule each changed gain on the chosen grid.
  function applyGains(kind) {
    if (!st.playing) return;
    const when = boundary(kind || settings.quantize);
    slotState.forEach((s) => {
      const lane = st.lanes.get(s.id);
      if (!lane) return;
      const t = audible(s) ? 1 : 0;
      if (t !== lane.target) { setAt(lane.mute.gain, t, when); lane.target = t; markPending(s, when); }
    });
    if (st.ref && reference) {
      const t = reference.on ? 1 : 0;
      if (t !== st.ref.target) { setAt(st.ref.mute.gain, t, when); st.ref.target = t; }
    }
  }
  function setLevel(slot) {
    const lane = st.lanes.get(slot.id);
    if (!lane || !st.ctx) return;
    setAt(lane.vol.gain, slot.vol / 100, now());
    if (lane.pan) setAt(lane.pan.pan, slot.pan / 100, now());
  }
  function setRefLevel() { if (st.ref && st.ctx) setAt(st.ref.vol.gain, reference.vol / 100, now()); }
  function setMaster() { if (st.master && st.ctx) setAt(st.master.g.gain, settings.master / 100, now()); }

  // A tempo change keeps your place: same bar and beat, new speed.
  async function retempo(oldBpm) {
    if (!st.playing) return;
    const live = slotState.filter((s) => slotRec(s));
    live.forEach((s) => loopedStem(s, slotRec(s)));
    const when = now() + 0.06;
    const beats = (when - st.t0) / (60 / oldBpm);
    st.t0 = when - beats * beatSec();
    live.forEach((s) => startLane(s, when));
    if (reference) startRef(when);
  }

  function markPending(slot, when) {
    const wait = when - now();
    if (wait < 0.06) return;
    slot.pendingAt = when;
    updateCardState(slot);
    setTimeout(() => { if (slot.pendingAt === when) { slot.pendingAt = 0; updateCardState(slot); } }, wait * 1000 + 30);
  }
  function barAt(when) { return Math.floor((when - st.t0) / barSec() + 1e-6) + 1; }

  function tick() {
    cancelAnimationFrame(st.raf);
    const step = () => {
      if (!st.playing) return;
      const t = now();
      const pos = Math.max(0, t - st.t0);
      const bar = Math.floor(pos / barSec()) + 1;
      const beat = Math.floor((pos % barSec()) / beatSec()) + 1;
      const pn = document.getElementById("posNum");
      if (pn) pn.textContent = `${bar}.${beat}`;
      document.querySelectorAll("#leds i").forEach((el, i) => { el.classList.toggle("lit", t >= st.t0 && i === beat - 1); el.classList.toggle("one", i === 0); });
      st.lanes.forEach((lane, id) => {
        const ph = document.getElementById(`ph-${id}`);
        if (!ph) return;
        if (t < lane.startAt) { ph.style.opacity = 0; return; }
        ph.style.opacity = lane.target ? 0.9 : 0.35;
        ph.style.left = `${(phaseOffset(t, lane.loopDur) / lane.loopDur) * 100}%`;
      });
      const rph = document.getElementById("ph-track");
      if (rph && st.ref) { rph.style.opacity = st.ref.target ? 0.9 : 0.35; rph.style.left = `${(phaseOffset(t, st.ref.loopDur) / st.ref.loopDur) * 100}%`; }
      st.raf = requestAnimationFrame(step);
    };
    st.raf = requestAnimationFrame(step);
  }

  return { play, stop, toggle, sync, applyGains, setLevel, setRefLevel, setMaster, retempo, audible, barAt, refLoopInfo,
    isPlaying: () => st.playing, laneOf: (id) => st.lanes.get(id) };
})();

/* ---------- tempo ---------- */
function setBpm(b, quiet) {
  if (!isFinite(b)) return;
  const old = targetBpm;
  targetBpm = Math.round(Math.max(50, Math.min(200, b)) * 10) / 10;
  tempoTouched = true;
  document.getElementById("bpmInput").value = fmtBpm(targetBpm);
  if (old !== targetBpm) {
    Engine.retempo(old);
    renderSlots();
    if (!quiet && reference && Math.abs(targetBpm - reference.bpm) > 0.05) toast(`Your track reads ${fmtBpm(reference.bpm)} bpm, so it won't line up at ${fmtBpm(targetBpm)}.`);
  }
}
const taps = [];
function tap() {
  const t = performance.now();
  if (taps.length && t - taps[taps.length - 1] > 2000) taps.length = 0;
  taps.push(t);
  if (taps.length > 5) taps.shift();
  const b = document.getElementById("tapBtn");
  b.classList.add("hit"); setTimeout(() => b.classList.remove("hit"), 90);
  if (taps.length >= 3) {
    const gaps = taps.slice(1).map((x, i) => x - taps[i]);
    setBpm(60000 / (gaps.reduce((a, c) => a + c, 0) / gaps.length));
  }
}

/* ---------- knobs ---------- */
function knobSvg(value, min, max, bipolar) {
  const a0 = -135, a1 = 135;
  const frac = (value - min) / (max - min);
  const ang = a0 + frac * (a1 - a0);
  const pt = (deg, r) => { const rad = ((deg - 90) * Math.PI) / 180; return [19 + r * Math.cos(rad), 19 + r * Math.sin(rad)]; };
  const arc = (from, to, r) => {
    if (Math.abs(to - from) < 0.5) return "";
    const [x0, y0] = pt(from, r), [x1, y1] = pt(to, r);
    const large = Math.abs(to - from) > 180 ? 1 : 0;
    return `M${x0.toFixed(2)} ${y0.toFixed(2)} A${r} ${r} 0 ${large} ${to > from ? 1 : 0} ${x1.toFixed(2)} ${y1.toFixed(2)}`;
  };
  const startA = bipolar ? 0 : a0;
  const [tx, ty] = pt(ang, 9);
  const [tx2, ty2] = pt(ang, 4);
  return `<svg class="knob" viewBox="0 0 38 38"><path class="track" d="${arc(a0, a1, 15)}"/>${arc(Math.min(startA, ang), Math.max(startA, ang), 15) ? `<path class="val" d="${arc(Math.min(startA, ang), Math.max(startA, ang), 15)}"/>` : ""}<circle class="cap" cx="19" cy="19" r="10.5"/><line class="tick" x1="${tx2.toFixed(2)}" y1="${ty2.toFixed(2)}" x2="${tx.toFixed(2)}" y2="${ty.toFixed(2)}"/></svg>`;
}
function fmtKnob(kind, v) {
  if (kind === "pan") return v === 0 ? "C" : `${Math.abs(v)}${v < 0 ? "L" : "R"}`;
  return `${v}%`;
}
// A knob: drag up/down (Shift for fine), wheel, double-click to reset.
function mountKnob(el, opts) {
  const draw = () => { el.innerHTML = `${knobSvg(opts.get(), opts.min, opts.max, opts.bipolar)}<span class="knob-label">${opts.label}</span><span class="knob-val">${fmtKnob(opts.kind, opts.get())}</span>`; };
  const set = (v) => { v = Math.round(Math.max(opts.min, Math.min(opts.max, v))); if (v !== opts.get()) { opts.set(v); draw(); } };
  draw();
  el.addEventListener("pointerdown", (e) => {
    e.preventDefault();
    el.setPointerCapture(e.pointerId);
    let lastY = e.clientY;
    const move = (ev) => { const dy = lastY - ev.clientY; lastY = ev.clientY; set(opts.get() + dy * ((opts.max - opts.min) / (ev.shiftKey ? 600 : 160))); };
    const up = () => { el.removeEventListener("pointermove", move); el.removeEventListener("pointerup", up); el.removeEventListener("pointercancel", up); };
    el.addEventListener("pointermove", move); el.addEventListener("pointerup", up); el.addEventListener("pointercancel", up);
  });
  el.addEventListener("wheel", (e) => { e.preventDefault(); set(opts.get() + (e.deltaY < 0 ? 1 : -1) * (opts.step || 2)); }, { passive: false });
  el.addEventListener("dblclick", () => set(opts.def));
  el.title = `${opts.label}: drag up or down, double-click to reset`;
}

/* ---------- waveforms ---------- */
const peakCache = new Map();
function peaksFor(rec, n) {
  const key = `${rec.id}|${n}`;
  if (peakCache.has(key)) return peakCache.get(key);
  const data = rec.buffer.getChannelData(0);
  const step = Math.max(1, Math.floor(data.length / n));
  const out = new Float32Array(n);
  let max = 1e-6;
  for (let x = 0; x < n; x++) {
    let p = 0;
    for (let i = x * step, e = Math.min(data.length, (x + 1) * step); i < e; i += 2) { const v = Math.abs(data[i]); if (v > p) p = v; }
    out[x] = p; if (p > max) max = p;
  }
  for (let x = 0; x < n; x++) out[x] /= max;
  peakCache.set(key, out);
  return out;
}
function drawWave(canvas, rec, color) {
  const dpr = window.devicePixelRatio || 1;
  const w = canvas.clientWidth || 220, h = canvas.clientHeight || 66;
  canvas.width = Math.round(w * dpr); canvas.height = Math.round(h * dpr);
  const g = canvas.getContext("2d");
  g.scale(dpr, dpr);
  const n = Math.max(40, Math.floor(w / 2.5));
  const pk = peaksFor(rec, n);
  g.fillStyle = color;
  const bw = w / n;
  for (let i = 0; i < n; i++) {
    const v = Math.max(0.04, pk[i]) * (h / 2 - 4);
    g.fillRect(i * bw + 0.4, h / 2 - v, Math.max(1, bw - 1), v * 2);
  }
}
function partColor(type) { return getComputedStyle(document.documentElement).getPropertyValue(`--c-${type}`).trim() || "#b59cf0"; }

/* ---------- drag a slot's loop out as a WAV ---------- */
function stemFileName(slot, rec) { return `${slugify(slotName(slot))}_${slugify(rec.name.replace(/\.[^.]+$/, ""))}_${fmtBpm(targetBpm)}bpm.wav`; }
function prepareDrag(slot) {
  const rec = slotRec(slot);
  if (!rec) return null;
  const sig = laneSig(slot, rec);
  if (slot.drag && slot.drag.sig === sig) return slot.drag;
  if (slot.drag) URL.revokeObjectURL(slot.drag.url);
  const stem = loopedStem(slot, rec);
  const url = URL.createObjectURL(encodeWav(stem.channels, EXPORT_SR, 24));
  slot.drag = { sig, url, name: stemFileName(slot, rec) };
  return slot.drag;
}

/* ---------- rendering the rack ---------- */
function renderSlots(fromEngine) {
  renderRack();
  if (!fromEngine) Engine.sync();
}
function packList() { return Array.from(new Set(Array.from(samples.values()).filter((r) => !r.error).map(packOf))).sort(); }

function cardHtml(slot, idx) {
  const rec = slotRec(slot);
  const m = rec ? matchFor(slot, rec) : null;
  const shift = rec ? slotShift(slot, rec) : 0;
  const lane = Engine.laneOf(slot.id);
  const packs = packList();
  const eligibleCount = samples.size ? eligibleForSlot(slot).length : 0;
  const parts = Object.entries(PARTS).map(([t, l]) => `<option value="${t}" ${t === slot.type ? "selected" : ""}>${l}</option>`).join("");
  const folderOpts = [`<option value="*">All folders</option>`].concat(packs.map((p) => `<option value="${escapeAttr(p)}" ${slot.folder === p ? "selected" : ""}>${escapeHtml(p)}</option>`)).join("");
  const pickOpts = rec || eligibleCount ? (listenOn() ? rankForSlot(slot).slice(0, 60).map((x) => `<option value="${escapeAttr(x.r.id)}" ${x.r.id === slot.sampleId ? "selected" : ""}>${x.score} · ${escapeHtml(x.r.name)}</option>`)
    : eligibleForSlot(slot).slice(0, 80).map((r) => `<option value="${escapeAttr(r.id)}" ${r.id === slot.sampleId ? "selected" : ""}>${escapeHtml(r.name)} (${fmtBpm(effField(r, "bpm"))})</option>`)).join("") : "";
  const muted = !Engine.audible(slot);
  const empty = !samples.size ? "Add a folder to fill this slot" : eligibleCount ? "Press Reroll to fill it" : `No ${slot.type === "other" ? "sounds" : PARTS[slot.type].toLowerCase()} near ${fmtBpm(targetBpm)} bpm${slot.folder !== "*" ? " in this folder" : ""}`;
  return `
  <div class="card part-${slot.type} ${slot.id === selectedId ? "selected" : ""} ${muted ? "muted" : ""} ${slot.pendingAt ? "pending" : ""}" data-slot="${slot.id}">
    <div class="card-top">
      <select class="part-sel" data-act="part" title="What this slot draws from">${parts}</select>
      <span class="slot-num" title="Keyboard: ${idx + 1} toggles, Shift+${idx + 1} solos">${idx + 1}</span>
      <span class="spacer"></span>
      <button class="ic lock ${slot.locked ? "on" : ""}" data-act="lock" title="${slot.locked ? "Locked: Reroll all keeps this pick" : "Lock this pick"}">
        <svg viewBox="0 0 24 24"><rect x="5" y="11" width="14" height="10" rx="2"/>${slot.locked ? '<path d="M8 11V7a4 4 0 0 1 8 0v4"/>' : '<path d="M8 11V7a4 4 0 0 1 7.5-2"/>'}</svg></button>
      <button class="ic" data-act="remove" title="Remove this slot"><svg viewBox="0 0 24 24"><path d="M6 6l12 12M18 6L6 18"/></svg></button>
    </div>
    <div class="modes">
      <button class="on-btn ${slot.on ? "on" : ""}" data-act="on" title="Bring it in or out while it plays">${slot.on ? "ON" : "OFF"}</button>
      <button class="mode ${slot.solo ? "on" : ""}" data-act="solo" title="Solo">S</button>
      <button class="mode ${slot.keyMatch && slot.type !== "drums" ? "on" : ""}" data-act="key" ${slot.type === "drums" ? "disabled" : ""} title="Key match: re-pitch into the project key">♪ Key</button>
      <span class="spacer"></span>
      ${slot.pendingAt ? `<span class="pending-tag">bar ${Engine.barAt(slot.pendingAt)}</span>` : slot.busy ? `<span class="pending-tag">readying…</span>` : ""}
    </div>
    <div class="wave" data-act="on" title="Click to switch on or off">
      ${rec ? `<canvas id="wv-${slot.id}"></canvas><div class="ph" id="ph-${slot.id}"></div><span class="bars-tag">${laneBars(rec)} bar${laneBars(rec) === 1 ? "" : "s"}</span>` : `<div class="empty">${escapeHtml(empty)}</div>`}
    </div>
    <div class="meta">
      ${rec ? `<div class="s-name" title="${escapeAttr(rec.relPath)}">${m ? `<span class="match-badge" title="How well it fits your track, out of 100">${m.score}</span>` : ""}${escapeHtml(rec.name)}</div>
        <div class="s-sub"><span>${fmtBpm(effField(rec, "bpm"))} bpm</span><span>${escapeHtml(effField(rec, "key"))}</span>${shift ? `<span class="shift-tag" title="Re-pitched into the project key">${fmtShift(shift)}</span>` : ""}</div>
        ${m && (m.why.length || m.caution) ? `<div class="s-why">${[...m.why.map(escapeHtml), m.caution ? `<span class="caution">${escapeHtml(m.caution)}</span>` : ""].filter(Boolean).join(" · ")}</div>` : ""}`
      : `<div class="s-sub">${eligibleCount ? `${eligibleCount} sound${eligibleCount === 1 ? "" : "s"} fit` : ""}</div>`}
    </div>
    <div class="ctrl-row">
      <select class="folder-sel" data-act="folder" title="Only pick from this folder">${folderOpts}</select>
      <div class="knob-wrap" data-knob="pan"></div>
      <div class="knob-wrap" data-knob="vol"></div>
    </div>
    <div class="card-foot">
      <button class="ic" data-act="back" title="Previous pick in this slot" ${slot.back.length ? "" : "disabled"}><svg viewBox="0 0 24 24"><path d="M9 14L4 9l5-5"/><path d="M4 9h11a5 5 0 0 1 0 10h-3"/></svg></button>
      <button class="reroll" data-act="reroll" ${samples.size ? "" : "disabled"} title="New pick for this slot">
        <svg viewBox="0 0 24 24"><path d="M3 12a9 9 0 0 1 15.5-6.2L21 8"/><path d="M21 3v5h-5"/><path d="M21 12a9 9 0 0 1-15.5 6.2L3 16"/><path d="M3 21v-5h5"/></svg>Reroll</button>
      <span class="ic pick-wrap" title="Choose a sound for this slot">☰<select class="pick-sel" data-act="pick">${pickOpts ? `<option value="">Choose…</option>${pickOpts}` : `<option value="">Nothing fits yet</option>`}</select></span>
      <button class="ic drag" data-act="drag" draggable="${rec ? "true" : "false"}" ${rec ? "" : "disabled"} title="Drag into your DAW or onto a Maschine pad, or click to save the WAV"><svg viewBox="0 0 24 24"><path d="M12 3v12"/><path d="M7 10l5 5 5-5"/><path d="M5 21h14"/></svg></button>
    </div>
  </div>`;
}

function trackCardHtml() {
  const r = reference;
  const L = Engine.refLoopInfo();
  const tempoOff = Math.abs(targetBpm - r.bpm) > 0.05;
  const relPc = r.mode === "minor" ? (r.pc + 3) % 12 : (r.pc + 9) % 12;
  const relMode = r.mode === "minor" ? "major" : "minor";
  const f = r.profile.feel;
  const loopOpts = [["4", "4 bars"], ["8", "8 bars"], ["16", "16 bars"], ["song", "whole song"]].map(([v, t]) => `<option value="${v}" ${r.loop === v ? "selected" : ""}>${t}</option>`).join("");
  return `
  <div class="card part-track ${r.on ? "" : "muted"}" data-track="1">
    <div class="card-top"><span class="part-sel" style="cursor:default">Your track</span><span class="spacer"></span>
      <button class="ic" data-tact="remove" title="Remove your track"><svg viewBox="0 0 24 24"><path d="M6 6l12 12M18 6L6 18"/></svg></button></div>
    <div class="modes">
      <button class="on-btn ${r.on ? "on" : ""}" data-tact="on">${r.on ? "ON" : "OFF"}</button>
      <button class="mode ${settings.listen ? "on" : ""}" data-tact="listen" title="Rank picks against this track">Match</button>
      <button class="mode" data-tact="half" title="Half the tempo">½</button>
      <button class="mode" data-tact="double" title="Double the tempo">×2</button>
    </div>
    <div class="wave" data-tact="on"><canvas id="wv-track"></canvas><div class="ph" id="ph-track"></div><span class="bars-tag">${L.bars} of ${L.avail} bars</span></div>
    <div class="meta">
      <div class="s-name" title="${escapeAttr(r.name)}">${escapeHtml(r.name)}</div>
      <div class="s-sub"><span>${fmtBpm(r.bpm)} bpm</span><span>${escapeHtml(sharpKeyName(r.pc, r.mode))} (${TrackReaderCore.camelot(r.pc, r.mode)})</span><span>${escapeHtml(f.brightness.label)}</span><span>${escapeHtml(f.busyness.label)}</span></div>
      ${tempoOff ? `<div class="track-note warn">The rack is at ${fmtBpm(targetBpm)} bpm, so your track won't line up.</div>` : ""}
    </div>
    <div class="track-ctrls">
      <label>From bar <input type="number" min="1" max="${L.avail}" value="${r.startBar}" data-tact="bar" /></label>
      <label>Loop <select data-tact="loop">${loopOpts}</select></label>
      <span>Line-up <button class="mode" data-tact="nudgeL" title="One beat earlier">◀</button> ${r.nudgeBeats > 0 ? "+" : ""}${r.nudgeBeats} <button class="mode" data-tact="nudgeR" title="One beat later">▶</button></span>
      <button class="mode" data-tact="rel" title="Use the relative key">${escapeHtml(sharpKeyName(relPc, relMode))}</button>
    </div>
    <div class="ctrl-row"><span class="spacer"></span><div class="knob-wrap" data-tknob="vol"></div></div>
  </div>`;
}

function renderRack() {
  const host = document.getElementById("rack");
  const cards = [];
  if (reference) cards.push(trackCardHtml());
  slotState.forEach((s, i) => cards.push(cardHtml(s, i)));
  if (slotState.length < MAX_SLOTS) {
    cards.push(`<div class="add-card"><div>Add a slot</div><div class="add-types">${Object.entries(PARTS).map(([t, l]) => `<button data-add="${t}">+ ${l}</button>`).join("")}</div></div>`);
  }
  host.innerHTML = cards.join("");
  // wire slot cards
  host.querySelectorAll(".card[data-slot]").forEach((el) => {
    const slot = slotById(el.getAttribute("data-slot"));
    const rec = slotRec(slot);
    if (rec) { const cv = el.querySelector("canvas"); if (cv) drawWave(cv, rec, partColor(slot.type)); }
    el.addEventListener("pointerdown", () => { if (selectedId !== slot.id) { selectedId = slot.id; host.querySelectorAll(".card.selected").forEach((c) => c.classList.remove("selected")); el.classList.add("selected"); } });
    el.querySelectorAll("[data-act]").forEach((b) => {
      const act = b.getAttribute("data-act");
      if (act === "part") b.addEventListener("change", () => { slot.type = b.value; slot.keyMatch = slot.type === "bass" || slot.type === "keys"; slot.back = []; pickForSlot(slot, false); renderSlots(); });
      else if (act === "folder") b.addEventListener("change", () => { slot.folder = b.value; renderSlots(); });
      else if (act === "pick") b.addEventListener("change", () => { if (b.value) { pushUndo(); pushBack(slot, slot.sampleId); slot.sampleId = b.value; renderSlots(); } });
      else if (act === "drag") {
        b.addEventListener("pointerenter", () => { if (rec) setTimeout(() => prepareDrag(slot), 0); });
        b.addEventListener("dragstart", (e) => {
          const d = prepareDrag(slot);
          if (!d) { e.preventDefault(); return; }
          e.dataTransfer.effectAllowed = "copy";
          e.dataTransfer.setData("DownloadURL", `audio/wav:${d.name}:${d.url}`);
          e.dataTransfer.setData("text/uri-list", d.url);
        });
        b.addEventListener("click", () => { const d = prepareDrag(slot); if (d) downloadUrl(d.url, d.name); });
      } else b.addEventListener("click", (e) => { e.stopPropagation(); slotAction(slot, act); });
    });
    mountKnob(el.querySelector('[data-knob="pan"]'), { label: "Pan", kind: "pan", min: -100, max: 100, def: 0, bipolar: true, step: 5, get: () => slot.pan, set: (v) => { slot.pan = v; Engine.setLevel(slot); } });
    mountKnob(el.querySelector('[data-knob="vol"]'), { label: "Vol", kind: "vol", min: 0, max: 150, def: 80, step: 3, get: () => slot.vol, set: (v) => { slot.vol = v; Engine.setLevel(slot); } });
  });
  // your track
  const tc = host.querySelector(".card[data-track]");
  if (tc) wireTrackCard(tc);
  host.querySelectorAll("[data-add]").forEach((b) => b.addEventListener("click", () => {
    const s = newSlot(b.getAttribute("data-add"));
    slotState.push(s);
    selectedId = s.id;
    if (samples.size) pickForSlot(s, false);
    renderSlots();
  }));
}
// light refresh of one card's live state, without rebuilding the rack
function updateCardState(slot) {
  const el = document.querySelector(`.card[data-slot="${slot.id}"]`);
  if (!el) return;
  el.classList.toggle("muted", !Engine.audible(slot));
  el.classList.toggle("pending", !!slot.pendingAt);
  const on = el.querySelector(".on-btn");
  if (on) { on.classList.toggle("on", slot.on); on.textContent = slot.on ? "ON" : "OFF"; }
  const solo = el.querySelector('[data-act="solo"]');
  if (solo) solo.classList.toggle("on", slot.solo);
  const modes = el.querySelector(".modes");
  let tag = modes.querySelector(".pending-tag");
  const want = slot.pendingAt ? `bar ${Engine.barAt(slot.pendingAt)}` : "";
  if (want && !tag) { tag = document.createElement("span"); tag.className = "pending-tag"; modes.appendChild(tag); }
  if (tag) { if (want) tag.textContent = want; else if (!slot.busy) tag.remove(); }
}
function refreshAllCardStates() { slotState.forEach(updateCardState); }

function slotAction(slot, act) {
  if (act === "on") { slot.on = !slot.on; Engine.applyGains(); refreshAllCardStates(); }
  else if (act === "solo") { slot.solo = !slot.solo; Engine.applyGains(); refreshAllCardStates(); }
  else if (act === "lock") { slot.locked = !slot.locked; renderRack(); }
  else if (act === "key") { slot.keyMatch = !slot.keyMatch; renderSlots(); }
  else if (act === "reroll") rerollSlot(slot);
  else if (act === "back") backSlot(slot);
  else if (act === "remove") {
    if (slotState.length <= 1) { toast("Keep at least one slot."); return; }
    slotState = slotState.filter((s) => s !== slot);
    if (selectedId === slot.id) selectedId = null;
    renderSlots();
  }
}

function wireTrackCard(el) {
  const r = reference;
  const cv = el.querySelector("canvas");
  if (cv) drawWave(cv, { id: `ref|${r.name}`, buffer: r.buffer }, partColor("track"));
  el.querySelectorAll("[data-tact]").forEach((b) => {
    const act = b.getAttribute("data-tact");
    if (act === "bar") b.addEventListener("change", () => { const v = parseInt(b.value, 10); r.startBar = Math.max(1, isNaN(v) ? 1 : v); renderSlots(); });
    else if (act === "loop") b.addEventListener("change", () => { r.loop = b.value; renderSlots(); });
    else b.addEventListener("click", () => {
      if (act === "on") { r.on = !r.on; Engine.applyGains(); el.classList.toggle("muted", !r.on); const ob = el.querySelector(".on-btn"); ob.classList.toggle("on", r.on); ob.textContent = r.on ? "ON" : "OFF"; return; }
      if (act === "listen") { settings.listen = !settings.listen; saveSettings(); }
      if (act === "half") { r.bpm = Math.round(r.bpm * 5) / 10; applyReferenceToProject(); }
      if (act === "double") { r.bpm = Math.round(r.bpm * 20) / 10; applyReferenceToProject(); }
      if (act === "rel") { r.pc = r.mode === "minor" ? (r.pc + 3) % 12 : (r.pc + 9) % 12; r.mode = r.mode === "minor" ? "major" : "minor"; applyReferenceToProject(); }
      if (act === "nudgeL") r.nudgeBeats--;
      if (act === "nudgeR") r.nudgeBeats++;
      if (act === "remove") {
        if (r.keyWasSet && settings.key === r.keyWasSet) { settings.key = "auto"; document.getElementById("keySelect").value = "auto"; }
        reference = null;
        document.getElementById("refStatus").innerHTML = "";
      }
      renderSlots();
    });
  });
  mountKnob(el.querySelector('[data-tknob="vol"]'), { label: "Vol", kind: "vol", min: 0, max: 150, def: 80, step: 3, get: () => r.vol, set: (v) => { r.vol = v; Engine.setRefLevel(); } });
}

async function loadReference(file) {
  const host = document.getElementById("refStatus");
  host.innerHTML = `<div class="ref-status">Reading tempo, key and feel of “${escapeHtml(file.name)}”…</div>`;
  try {
    const ab = await file.arrayBuffer();
    const buffer = await getCtx().decodeAudioData(ab.slice(0));
    await nextFrame();
    const chans = [];
    for (let c = 0; c < buffer.numberOfChannels; c++) chans.push(buffer.getChannelData(c));
    const profile = TrackReaderCore.analyze(toAnalysisMono(chans, buffer.sampleRate, 480), FEEL_SR);
    reference = { name: file.name, buffer, profile, bpm: profile.tempo.bpm, pc: profile.key.pc, mode: profile.key.mode, startBar: 1, nudgeBeats: 0, on: true, vol: 80, loop: "8", keyWasSet: null };
    settings.listen = true;
    applyReferenceToProject();
    const notes = [];
    if (profile.tempo.confidence < 0.33) notes.push("The tempo is a best guess. If it feels twice as fast or slow, use ½ or ×2 on its card.");
    if (profile.key.confidence < 0.33 || (profile.key.relative && profile.key.relative.close)) notes.push("The key is close between this and its relative key. They share the same notes, so picks work either way.");
    host.innerHTML = `<div class="ref-status">Read ${escapeHtml(file.name)}: ${fmtBpm(reference.bpm)} bpm, ${escapeHtml(sharpKeyName(reference.pc, reference.mode))}. It's the first card in the rack.${notes.map((n) => `<br>${escapeHtml(n)}`).join("")}</div>`;
    if (samples.size && !slotState.some((s) => s.locked)) rerollAll(false); else renderSlots();
  } catch (err) {
    console.error(err);
    host.innerHTML = `<div class="ref-status err">Couldn't read that file. Try exporting the bounce as a WAV.</div>`;
  }
}
function applyReferenceToProject() {
  if (!reference) return;
  setBpm(reference.bpm, true);
  settings.key = sharpKeyName(reference.pc, reference.mode);
  reference.keyWasSet = settings.key;
  document.getElementById("keySelect").value = settings.key;
}

/* ---------- transport UI ---------- */
function renderTransport() {
  document.getElementById("playBtn").classList.toggle("on", Engine.isPlaying());
  if (!Engine.isPlaying()) {
    document.getElementById("posNum").textContent = "1.1";
    document.querySelectorAll("#leds i").forEach((el) => el.classList.remove("lit"));
  }
  document.querySelectorAll("#quantSeg button").forEach((b) => b.classList.toggle("on", b.getAttribute("data-q") === settings.quantize));
}

/* ---------- saved sets ---------- */
const SETS_KEY = "crate-alchemist-sets";
function readSets() { try { return JSON.parse(localStorage.getItem(SETS_KEY) || "[]"); } catch (e) { return []; } }
function writeSets(list) { try { localStorage.setItem(SETS_KEY, JSON.stringify(list)); return true; } catch (e) { return false; } }
function saveSet() {
  if (!slotState.some((s) => slotRec(s))) { toast("Fill a slot before saving a set."); return; }
  const list = readSets();
  const def = `Set ${list.length + 1} · ${fmtBpm(targetBpm)} bpm`;
  const name = window.prompt("Name this set", def);
  if (name === null) return;
  list.unshift({
    name: name.trim() || def, ts: Date.now(), bpm: targetBpm, key: settings.key,
    slots: slotState.map((s) => { const r = slotRec(s); return { type: s.type, sampleId: s.sampleId, relPath: r ? r.relPath : null, locked: s.locked, on: s.on, vol: s.vol, pan: s.pan, keyMatch: s.keyMatch, folder: s.folder }; }),
  });
  if (writeSets(list.slice(0, 60))) toast(`Saved “${name.trim() || def}”.`); else toast("This browser wouldn't save it.");
  renderSetsMenu();
}
function loadSet(i) {
  const set = readSets()[i];
  if (!set) return;
  const byPath = new Map(Array.from(samples.values()).filter((r) => !r.error).map((r) => [r.relPath, r.id]));
  let missing = 0;
  pushUndo();
  slotState = set.slots.slice(0, MAX_SLOTS).map((x) => {
    const id = x.sampleId && samples.get(x.sampleId) ? x.sampleId : (x.relPath && byPath.get(x.relPath)) || null;
    if ((x.sampleId || x.relPath) && !id) missing++;
    return newSlot(x.type, { sampleId: id, locked: !!x.locked, on: x.on !== false, vol: x.vol ?? 80, pan: x.pan ?? 0, keyMatch: !!x.keyMatch, folder: x.folder || "*" });
  });
  settings.key = set.key || "auto";
  document.getElementById("keySelect").value = settings.key;
  setBpm(set.bpm, true);
  renderSlots();
  document.getElementById("setsMenu").classList.remove("open");
  toast(missing ? `Loaded “${set.name}”. ${missing} sound${missing === 1 ? " isn't" : "s aren't"} loaded right now; load its pack and open the set again.` : `Loaded “${set.name}”.`);
}
function renderSetsMenu() {
  const menu = document.getElementById("setsMenu");
  const list = readSets();
  menu.innerHTML = list.length ? list.map((s, i) => `<div class="menu-item"><span class="mi-name" data-load="${i}" title="Load this set">${escapeHtml(s.name)}</span><span class="mi-sub">${s.slots.length} slots</span><button class="ic" data-del="${i}" title="Delete this set">✕</button></div>`).join("")
    : `<div class="menu-empty">No saved sets yet. Press Save set to keep the combo you're hearing.</div>`;
  menu.querySelectorAll("[data-load]").forEach((b) => b.addEventListener("click", () => loadSet(+b.getAttribute("data-load"))));
  menu.querySelectorAll("[data-del]").forEach((b) => b.addEventListener("click", (e) => {
    e.stopPropagation();
    const l = readSets(); const s = l[+b.getAttribute("data-del")];
    if (s && confirm(`Delete the set “${s.name}”?`)) { l.splice(+b.getAttribute("data-del"), 1); writeSets(l); renderSetsMenu(); }
  }));
}

/* ---------- export ---------- */
function exportBars(list) { return Math.max(4, ...list.map((s) => laneBars(slotRec(s)))); }
// Renders the slots through the same gains and pans you hear, offline.
async function renderMix(list, bars) {
  const sec = (bars * 240) / targetBpm;
  const len = Math.round(sec * EXPORT_SR);
  const ctx = new OfflineAudioContext(2, len, EXPORT_SR);
  list.forEach((s) => {
    const stem = loopedStem(s, slotRec(s));
    const buf = ctx.createBuffer(stem.channels.length, stem.channels[0].length, EXPORT_SR);
    stem.channels.forEach((ch, c) => buf.copyToChannel(ch, c));
    const src = ctx.createBufferSource(); src.buffer = buf; src.loop = true; src.loopEnd = Math.min(buf.duration, (stem.bars * 240) / targetBpm);
    const g = ctx.createGain(); g.gain.value = s.vol / 100;
    const p = ctx.createStereoPanner(); p.pan.value = s.pan / 100;
    src.connect(g); g.connect(p); p.connect(ctx.destination);
    src.start(0);
  });
  const out = await ctx.startRendering();
  const ch = [out.getChannelData(0), out.getChannelData(1)];
  let peak = 0;
  ch.forEach((c) => { for (let i = 0; i < c.length; i++) { const v = Math.abs(c[i]); if (v > peak) peak = v; } });
  if (peak > 0.891) ch.forEach((c) => { const k = 0.891 / peak; for (let i = 0; i < c.length; i++) c[i] *= k; });
  return ch;
}
async function exportMix() {
  const list = slotState.filter((s) => slotRec(s) && Engine.audible(s));
  if (!list.length) { toast("Switch at least one filled slot ON first."); return; }
  toast("Rendering the mix…");
  await nextFrame();
  const bars = exportBars(list);
  const ch = await renderMix(list, bars);
  downloadBlob(encodeWav(ch, EXPORT_SR, 24), `crate-alchemist_mix_${fmtBpm(targetBpm)}bpm_${bars}bars.wav`);
}
async function exportStems() {
  const all = slotState.filter((s) => slotRec(s));
  if (!all.length) { toast("Fill a slot first."); return; }
  toast("Building the zip…");
  await nextFrame();
  const bars = exportBars(all);
  const sec = (bars * 240) / targetBpm;
  const enc = new TextEncoder();
  const audibleList = all.filter((s) => Engine.audible(s));
  const files = [{ name: "readme.txt", data: enc.encode(buildReadme(all, bars)) }];
  if (audibleList.length) files.push({ name: "mixdown.wav", data: encodeWavBytes(await renderMix(audibleList, bars), EXPORT_SR, 24) });
  all.forEach((s, i) => {
    const stem = loopedStem(s, slotRec(s));
    files.push({ name: `stems/${String(i + 1).padStart(2, "0")}_${stemFileName(s, slotRec(s))}`, data: encodeWavBytes(loopToLength(stem.channels, EXPORT_SR, sec), EXPORT_SR, 24) });
  });
  downloadBlob(new Blob([buildZip(files)], { type: "application/zip" }), `crate-alchemist_${fmtBpm(targetBpm)}bpm_${bars}bars.zip`);
}
function buildReadme(all, bars) {
  const pk = resolveProjectKey();
  return [
    "Crate Alchemist rack export", "===========================", "",
    `Tempo: ${fmtBpm(targetBpm)} bpm`, `Length: ${bars} bars`, `Project key: ${pk ? keyToString(pk) : "not set"}`, "Format: 44.1kHz / 24-bit WAV",
    ...(reference ? [`Matched to: ${reference.name} (read as ${fmtBpm(reference.bpm)} bpm, ${sharpKeyName(reference.pc, reference.mode)})`] : []),
    "", "Slots:",
    ...all.map((s, i) => { const r = slotRec(s); const sh = slotShift(s, r); return `  ${i + 1}. ${slotName(s)}: ${r.name}${sh ? ` (was ${effField(r, "key")}, re-pitched ${fmtShift(sh)})` : ""}${Engine.audible(s) ? "" : " [off in the mix]"}`; }),
    "", "The stems are at full level. mixdown.wav uses the ON/OFF, volume and pan you set.",
    "In Maschine: Browser > Files, add this folder as a location, then drag any WAV onto a pad.",
  ].join("\n");
}
function downloadUrl(url, filename) {
  const a = document.createElement("a");
  a.href = url; a.download = filename;
  document.body.appendChild(a); a.click(); document.body.removeChild(a);
  toast(`Saved ${filename}`);
}
function downloadBlob(blob, filename) {
  const url = URL.createObjectURL(blob);
  downloadUrl(url, filename);
  setTimeout(() => URL.revokeObjectURL(url), 8000);
}

/* ---------- library (crates) ---------- */
let filterState = { search: "", type: "all", sortBy: "relPath", sortDir: "asc" };
let searchHits = new Map();
function getFilteredSorted() {
  let list = Array.from(samples.values()).filter((r) => !r.error);
  if (filterState.type !== "all") list = list.filter((r) => effField(r, "type") === filterState.type);
  searchHits = new Map();
  const pq = parseQuery(filterState.search);
  const read = document.getElementById("searchRead");
  if (pq.any) {
    const pct = feelPercentiles(Array.from(samples.values()).filter((r) => !r.error));
    const scored = [];
    list.forEach((r) => { const s = searchScore(r, pq, pct); if (s) { scored.push({ r, s: s.score }); searchHits.set(r.id, s.hits); } });
    scored.sort((a, b) => b.s - a.s || a.r.relPath.localeCompare(b.r.relPath));
    if (read) read.textContent = `Looking for: ${describeQuery(pq) || filterState.search} — ${scored.length} match${scored.length === 1 ? "" : "es"}, best first.`;
    if (!filterState.sortTouched) return scored.map((x) => x.r);
    list = scored.map((x) => x.r);
  } else if (read) read.textContent = "";
  const val = (r) => filterState.sortBy === "bpm" ? effField(r, "bpm") : filterState.sortBy === "key" ? effField(r, "key") : filterState.sortBy === "type" ? effField(r, "type") : filterState.sortBy === "duration" ? r.duration : r.relPath;
  list.sort((a, b) => {
    let av = val(a), bv = val(b);
    if (typeof av === "string") { av = av.toLowerCase(); bv = bv.toLowerCase(); }
    return av < bv ? (filterState.sortDir === "asc" ? -1 : 1) : av > bv ? (filterState.sortDir === "asc" ? 1 : -1) : 0;
  });
  return list;
}
function drawSpark(canvas, rec) {
  const g = canvas.getContext("2d");
  const w = canvas.width, h = canvas.height;
  const pk = peaksFor(rec, w);
  g.clearRect(0, 0, w, h);
  g.fillStyle = "#5fd4c0";
  for (let x = 0; x < w; x++) { const v = Math.max(0.5, pk[x] * (h / 2 - 1)); g.fillRect(x, h / 2 - v, 1, v * 2); }
}
function renderLibrary() {
  const host = document.getElementById("libraryHost");
  const all = Array.from(samples.values()).filter((r) => !r.error);
  document.getElementById("libCount").textContent = `${all.length} sample${all.length === 1 ? "" : "s"}`;
  if (!all.length) {
    document.getElementById("searchRead").textContent = "";
    host.innerHTML = `<div class="empty-state">No samples loaded yet. Add a folder above: tempo, key and part are read automatically, and you can fix any of them here by clicking the value.</div>`;
    return;
  }
  const list = getFilteredSorted();
  if (!list.length && filterState.search) { host.innerHTML = `<div class="empty-state">Nothing in your crates matches that yet. Try fewer words, or a part (drums, bass, keys) plus a tone (warm, bright).</div>`; return; }
  const shown = list.slice(0, 400);
  host.innerHTML = `<div class="lib-table-scroll"><table class="lib"><thead><tr><th></th><th data-sort="relPath">Sample</th><th data-sort="type">Part</th><th data-sort="bpm">BPM</th><th data-sort="key">Key</th><th data-sort="duration">Len</th><th>Wave</th></tr></thead>
    <tbody>${shown.map(rowHtml).join("")}</tbody></table></div>${list.length > shown.length ? `<div class="hint" style="margin-top:6px;">Showing the first ${shown.length} of ${list.length}. Search to narrow it down.</div>` : ""}`;
  host.querySelectorAll("thead th[data-sort]").forEach((th) => th.addEventListener("click", () => {
    const key = th.getAttribute("data-sort");
    filterState.sortTouched = true;
    if (filterState.sortBy === key) filterState.sortDir = filterState.sortDir === "asc" ? "desc" : "asc"; else { filterState.sortBy = key; filterState.sortDir = "asc"; }
    renderLibrary();
  }));
  const trs = host.querySelectorAll("table.lib tbody tr");
  shown.forEach((r, i) => {
    const tr = trs[i];
    if (!tr) return;
    const cv = tr.querySelector("canvas"); if (cv) drawSpark(cv, r);
    tr.querySelector(".type-badge").addEventListener("click", () => cycleType(r));
    const bpmCell = tr.querySelector(".bpm-edit"); bpmCell.addEventListener("click", () => editField(r, "bpm", bpmCell));
    const keyCell = tr.querySelector(".key-edit"); keyCell.addEventListener("click", () => editField(r, "key", keyCell));
    const pv = tr.querySelector(".pv"); pv.addEventListener("click", () => togglePreview(r, pv));
    tr.querySelector(".use-btn").addEventListener("click", () => useInSlot(r));
  });
  if (currentPreview.btn && !document.body.contains(currentPreview.btn)) currentPreview.btn = null;
}
function rowHtml(r) {
  const type = effField(r, "type"), bpm = effField(r, "bpm"), key = effField(r, "key");
  const c = r.corrected || {};
  const hits = searchHits.get(r.id);
  return `<tr>
    <td><div class="row-btns"><button class="preview-btn pv" title="Preview">▶</button><button class="preview-btn use-btn" title="Put in the selected slot">+</button></div></td>
    <td><div class="fname" title="${escapeAttr(r.relPath)}">${escapeHtml(r.name)}</div><span class="fpath">${escapeHtml(r.relPath.replace(/\/[^/]*$/, "") || "—")}</span>${hits && hits.length ? `<span class="row-why">${escapeHtml(hits.slice(0, 3).join(" · "))}</span>` : ""}</td>
    <td><span class="type-badge ${type}" title="Click to correct">${type}${c.type != null ? "*" : ""}</span></td>
    <td class="cell-num cell-editable bpm-edit ${r.bpmConf < 0.001 ? "conf-low" : ""}">${bpm}${c.bpm != null ? '<span class="corrected-dot"></span>' : ""}</td>
    <td class="cell-num cell-editable key-edit">${escapeHtml(key)}${c.key != null ? '<span class="corrected-dot"></span>' : ""}</td>
    <td class="cell-num">${fmtDuration(r.duration)}</td>
    <td><canvas class="spark" width="110" height="24"></canvas></td>
  </tr>`;
}
const TYPES = ["drums", "bass", "keys", "other"];
function afterCorrection() { loopCache.clear(); renderLibrary(); renderSlots(); }
function cycleType(r) {
  const next = TYPES[(TYPES.indexOf(effField(r, "type")) + 1) % TYPES.length];
  r.corrected = r.corrected || {}; r.corrected.type = next;
  saveCorrection(r.id, r.corrected);
  afterCorrection();
}
function editField(r, field, cellEl) {
  const input = document.createElement("input");
  input.className = "edit-input"; input.value = effField(r, field);
  cellEl.innerHTML = ""; cellEl.appendChild(input); input.focus(); input.select();
  let done = false;
  function commit() {
    if (done) return; done = true;
    const val = input.value.trim();
    if (field === "bpm") { const n = parseFloat(val); if (!isNaN(n) && n > 0) { r.corrected = r.corrected || {}; r.corrected.bpm = n; } }
    else if (val) { r.corrected = r.corrected || {}; r.corrected.key = val; }
    saveCorrection(r.id, r.corrected);
    afterCorrection();
  }
  input.addEventListener("keydown", (e) => { if (e.key === "Enter") commit(); if (e.key === "Escape") { done = true; renderLibrary(); } });
  input.addEventListener("blur", commit);
}
let currentPreview = { source: null, id: null, btn: null };
function stopPreview() {
  if (currentPreview.source) { try { currentPreview.source.stop(); } catch (e) {} }
  if (currentPreview.btn) { currentPreview.btn.textContent = "▶"; currentPreview.btn.classList.remove("playing"); }
  currentPreview = { source: null, id: null, btn: null };
}
function togglePreview(rec, btn) {
  const was = currentPreview.id === rec.id;
  stopPreview();
  if (was) return;
  const ctx = getCtx();
  if (ctx.state === "suspended") ctx.resume();
  const src = ctx.createBufferSource();
  src.buffer = rec.buffer; src.connect(ctx.destination);
  src.onended = () => { if (currentPreview.id === rec.id) stopPreview(); };
  src.start();
  currentPreview = { source: src, id: rec.id, btn };
  btn.textContent = "■"; btn.classList.add("playing");
}
function useInSlot(rec) {
  const type = effField(rec, "type");
  let slot = slotById(selectedId);
  if (!slot) slot = slotState.find((s) => s.type === type && !s.locked) || slotState.find((s) => s.type === "other" && !s.locked);
  if (!slot && slotState.length < MAX_SLOTS) { slot = newSlot(type); slotState.push(slot); }
  if (!slot) { toast("Select a slot first (click its card)."); return; }
  pushUndo();
  pushBack(slot, slot.sampleId);
  slot.sampleId = rec.id;
  selectedId = slot.id;
  renderSlots();
  toast(`Put ${rec.name} in ${slotName(slot)}.`);
}
async function renderIndexRow() {
  const host = document.getElementById("indexRow");
  if (!host) return;
  const all = await AnalysisIndex.all();
  const where = AnalysisIndex.isPersistent() ? "saved in this browser" : "kept for this session (this browser won't store it, so save the index file to keep it)";
  host.innerHTML = `<span>Analysis for <b>${all.size}</b> sample${all.size === 1 ? "" : "s"} ${where}. The plugin reads the index file.</span>
    <button class="btn small ghost" id="idxSave">Save index file</button>
    <button class="btn small ghost" id="idxLoad">Load index file</button>
    <button class="btn small ghost" id="idxForget">Forget saved analysis</button>
    <input type="file" id="idxInput" accept=".json,application/json" />`;
  document.getElementById("idxSave").addEventListener("click", async () => {
    const entries = Array.from((await AnalysisIndex.all()).entries());
    downloadBlob(new Blob([JSON.stringify({ kind: "crate-alchemist-index", version: ANALYSIS_VERSION, entries })], { type: "application/json" }), "crate-alchemist-index.json");
  });
  document.getElementById("idxLoad").addEventListener("click", () => document.getElementById("idxInput").click());
  document.getElementById("idxInput").addEventListener("change", async (e) => {
    const file = e.target.files && e.target.files[0];
    if (!file) return;
    try {
      const data = JSON.parse(await file.text());
      if (!data || data.kind !== "crate-alchemist-index" || !Array.isArray(data.entries)) throw new Error("not an index file");
      const n = await AnalysisIndex.importEntries(data.entries);
      toast(`Loaded analysis for ${n} sample${n === 1 ? "" : "s"}. Add the folder to use it.`);
    } catch (err) { toast("That isn't a Crate Alchemist index file."); }
    renderIndexRow();
  });
  document.getElementById("idxForget").addEventListener("click", async () => {
    if (!window.confirm("Forget the saved analysis and corrections? Your sample files aren't touched; the next scan just analyzes them again.")) return;
    await AnalysisIndex.clear();
    correctionsCache.clear();
    toast("Saved analysis cleared.");
    renderIndexRow();
  });
}

// First sounds in: fill the empty rack straight away, like dealing a hand.
function onLibraryGrew() {
  if (samples.size && !slotState.some((s) => s.sampleId)) {
    rerollAll(false);
    if (slotState.some((s) => s.sampleId)) toast("Dealt a starting combo. Press Space to play, then switch slots on and off as it runs.");
  }
}

/* ---------- wiring ---------- */
(function wire() {
  const $ = (id) => document.getElementById(id);
  // key list
  const keySel = $("keySelect");
  for (const mode of ["minor", "major"]) for (const n of SampleAnalysis.NOTE_NAMES) { const o = document.createElement("option"); o.value = `${n} ${mode}`; o.textContent = `${n} ${mode}`; keySel.appendChild(o); }
  keySel.value = settings.key;
  keySel.addEventListener("change", () => { settings.key = keySel.value; saveSettings(); renderSlots(); });
  $("playBtn").addEventListener("click", () => Engine.toggle());
  const bpmIn = $("bpmInput");
  bpmIn.addEventListener("change", () => setBpm(parseFloat(bpmIn.value)));
  bpmIn.addEventListener("keydown", (e) => { if (e.key === "Enter") bpmIn.blur(); });
  $("bpmDown").addEventListener("click", (e) => setBpm(targetBpm - (e.shiftKey ? 0.1 : 1)));
  $("bpmUp").addEventListener("click", (e) => setBpm(targetBpm + (e.shiftKey ? 0.1 : 1)));
  $("tapBtn").addEventListener("click", tap);
  const vr = $("variety");
  vr.value = settings.variety; $("varietyVal").textContent = settings.variety;
  vr.addEventListener("input", () => { settings.variety = +vr.value; $("varietyVal").textContent = vr.value; saveSettings(); });
  $("quantSeg").addEventListener("click", (e) => { const b = e.target.closest("button"); if (!b) return; settings.quantize = b.getAttribute("data-q"); saveSettings(); renderTransport(); });
  mountKnob($("masterKnob"), { label: "Master", kind: "vol", min: 0, max: 120, def: 85, step: 3, get: () => settings.master, set: (v) => { settings.master = v; Engine.setMaster(); saveSettings(); } });
  $("saveSetBtn").addEventListener("click", saveSet);
  $("setsBtn").addEventListener("click", (e) => { e.stopPropagation(); renderSetsMenu(); $("setsMenu").classList.toggle("open"); });
  document.addEventListener("click", (e) => { if (!e.target.closest(".menu-anchor")) $("setsMenu").classList.remove("open"); });
  $("exportMixBtn").addEventListener("click", exportMix);
  $("stemsBtn").addEventListener("click", exportStems);
  $("rerollAllBtn").addEventListener("click", () => rerollAll(true));
  $("undoBtn").addEventListener("click", undo);
  // sources
  $("pickFolderBtn").addEventListener("click", () => (Packs.supported ? Packs.add() : $("folderInput").click()));
  $("pickFilesBtn").addEventListener("click", () => $("filesInput").click());
  $("folderInput").addEventListener("change", (e) => handleFiles(e.target.files));
  $("filesInput").addEventListener("change", (e) => handleFiles(e.target.files));
  const box = $("listenBox"), refIn = $("refInput");
  $("refPickBtn").addEventListener("click", () => refIn.click());
  refIn.addEventListener("change", (e) => { const f = e.target.files && e.target.files[0]; if (f) loadReference(f); refIn.value = ""; });
  box.addEventListener("dragover", (e) => { e.preventDefault(); box.classList.add("drag"); });
  box.addEventListener("dragleave", () => box.classList.remove("drag"));
  box.addEventListener("drop", (e) => { e.preventDefault(); box.classList.remove("drag"); const f = e.dataTransfer && e.dataTransfer.files && e.dataTransfer.files[0]; if (f) loadReference(f); });
  // crates
  const crates = $("crates");
  const setCrates = () => { crates.classList.toggle("closed", !settings.cratesOpen); $("cratesToggle").textContent = settings.cratesOpen ? "Hide" : "Show"; };
  setCrates();
  $("cratesToggle").addEventListener("click", () => { settings.cratesOpen = !settings.cratesOpen; saveSettings(); setCrates(); });
  let searchTimer = null;
  $("searchInput").addEventListener("input", (e) => { filterState.search = e.target.value; filterState.sortTouched = false; clearTimeout(searchTimer); searchTimer = setTimeout(renderLibrary, samples.size > 300 ? 180 : 0); });
  $("typeChips").addEventListener("click", (e) => {
    const chip = e.target.closest(".chip"); if (!chip) return;
    document.querySelectorAll("#typeChips .chip").forEach((c) => c.classList.remove("active"));
    chip.classList.add("active"); filterState.type = chip.getAttribute("data-type"); renderLibrary();
  });
  // keyboard
  document.addEventListener("keydown", (e) => {
    const tag = (e.target && e.target.tagName) || "";
    if (/INPUT|SELECT|TEXTAREA/.test(tag) || e.metaKey || e.ctrlKey || e.altKey) return;
    if (e.code === "Space") { e.preventDefault(); Engine.toggle(); return; }
    const n = /^Digit([1-8])$/.exec(e.code);
    if (n) { const s = slotState[+n[1] - 1]; if (s) slotAction(s, e.shiftKey ? "solo" : "on"); return; }
    if (e.key === "r" || e.key === "R") rerollAll(true);
    if (e.key === "z" || e.key === "Z") undo();
  });
  window.addEventListener("resize", () => { clearTimeout(wire._rt); wire._rt = setTimeout(() => renderRack(), 150); });
  if (!("webkitdirectory" in document.createElement("input")) && !Packs.supported) $("topHint").innerHTML = "This browser can't read folders. Use <b>Add files</b> to pick several samples at once, or open this page in Chrome or Edge.";
  setBpm(120, true); tempoTouched = false;
  renderTransport();
  renderSlots();
  renderLibrary();
  renderIndexRow();
  Packs.init();
})();
