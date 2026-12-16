/* =========================================================================
   Library: scanning, saved analysis, typed search and saved packs.
   (Carried over from the earlier Crate Alchemist page; the rack UI in
   04-rack.js provides renderLibrary / renderSlots / renderIndexRow.)
   ========================================================================= */
const samples = new Map(); // id -> record
let audioCtx = null;
function getCtx() { if (!audioCtx) audioCtx = new (window.AudioContext || window.webkitAudioContext)(); return audioCtx; }

// Corrections are kept with the saved analysis index (see AnalysisIndex),
// so a fix you make to a tempo, key or part sticks across sessions.
const correctionsCache = new Map();
function loadCorrection(id) { return correctionsCache.get(id) || null; }
function saveCorrection(id, data) { correctionsCache.set(id, data); stemCache.clear(); AnalysisIndex.patch(id, { corrected: data }); }

function makeId(file) { return `${file.webkitRelativePath || file.name}|${file.size}|${file.lastModified}`; }
function fmtDuration(s) { const m = Math.floor(s / 60); const sec = Math.round(s % 60); return `${m}:${String(sec).padStart(2, "0")}`; }
function toast(msg) {
  const t = document.getElementById("toast");
  t.textContent = msg;
  t.classList.add("show");
  clearTimeout(toast._h);
  toast._h = setTimeout(() => t.classList.remove("show"), 2400);
}
function effField(rec, field) {
  return (rec.corrected && rec.corrected[field] != null) ? rec.corrected[field] : rec[field];
}
function escapeHtml(s) { return (s || "").replace(/[&<>"']/g, (c) => ({ "&": "&amp;", "<": "&lt;", ">": "&gt;", '"': "&quot;", "'": "&#39;" }[c])); }
function escapeAttr(s) { return escapeHtml(s); }
function fmtBpm(b) { return Math.abs(b - Math.round(b)) < 0.05 ? String(Math.round(b)) : b.toFixed(1); }
function sharpKeyName(pc, mode) { return `${SampleAnalysis.NOTE_NAMES[pc]} ${mode}`; }
function fmtShift(st) { return st === 0 ? "" : `${st > 0 ? "+" : ""}${st} st`; }
function slugify(s) { return (s || "").toLowerCase().replace(/[^a-z0-9]+/g, "-").replace(/(^-|-$)/g, ""); }
function packOf(rec) { const p = (rec.relPath || "").split("/"); return p.length > 1 ? p[0] : "Loose files"; }

/* ---------- ingest ---------- */
async function handleFiles(fileList) {
  const files = Array.from(fileList).filter((f) => /\.(wav|mp3|aif|aiff|flac|m4a|ogg|webm)$/i.test(f.name));
  if (!files.length) { toast("No audio files found in that selection."); return; }
  const bar = document.getElementById("progressBar");
  const fill = document.getElementById("progressFill");
  const label = document.getElementById("progressLabel");
  const count = document.getElementById("progressCount");
  bar.classList.add("active");
  let done = 0;
  let reused = 0;
  for (const file of files) {
    const existing = samples.get(makeId(file));
    if (existing && !existing.error) { done++; continue; }
    label.textContent = `Reading "${file.name}"`;
    count.textContent = `${done}/${files.length}`;
    fill.style.width = `${Math.round((done / files.length) * 100)}%`;
    await new Promise((r) => setTimeout(r, 0));
    try {
      if (await analyzeAndStore(file)) reused++;
    } catch (err) {
      const id = makeId(file);
      samples.set(id, { id, name: file.name, relPath: file.webkitRelativePath || file.name, error: true, errorMsg: String(err && err.message || err) });
    }
    done++;
  }
  fill.style.width = "100%";
  count.textContent = `${done}/${files.length}`;
  setTimeout(() => bar.classList.remove("active"), 600);
  renderLibrary();
  renderSlots();
  renderIndexRow();
  onLibraryGrew();
  toast(`Loaded ${files.length} sample${files.length === 1 ? "" : "s"}${reused ? ` (${reused} from saved analysis)` : ""}.`);
}

async function analyzeAndStore(file) {
  const id = makeId(file);
  const arrayBuffer = await file.arrayBuffer();
  const ctx = getCtx();
  const audioBuffer = await ctx.decodeAudioData(arrayBuffer.slice(0));
  const channelData = [];
  for (let c = 0; c < audioBuffer.numberOfChannels; c++) channelData.push(audioBuffer.getChannelData(c));
  const relPath = file.webkitRelativePath || file.name;
  // Saved analysis means only the decode above is needed; returns true then.
  const cached = await AnalysisIndex.get(id);
  let a;
  if (cached) {
    a = cached;
  } else {
    const { tempo, key, type } = SampleAnalysis.analyze(channelData, audioBuffer.sampleRate, relPath);
    const feel = sampleFeel(channelData, audioBuffer.sampleRate, tempo.bpm);
    a = {
      bpm: Math.round(reconcileTempo(tempo.bpm, feel, audioBuffer.duration) * 10) / 10, bpmConf: tempo.confidence,
      key: key.key, keyConf: key.confidence,
      type: type.type, typeConf: type.confidence,
      feel,
      corrected: loadCorrection(id) || {},
    };
    await AnalysisIndex.put(id, { ...a, relPath, duration: audioBuffer.duration });
  }
  const correction = loadCorrection(id) || a.corrected || {};
  correctionsCache.set(id, correction);

  const rec = {
    id, name: file.name, relPath,
    duration: audioBuffer.duration,
    sampleRate: audioBuffer.sampleRate,
    numChannels: audioBuffer.numberOfChannels,
    bpm: a.bpm, bpmConf: a.bpmConf,
    key: a.key, keyConf: a.keyConf,
    type: a.type, typeConf: a.typeConf,
    feel: a.feel || null,
    corrected: correction,
    buffer: audioBuffer,
  };
  samples.set(id, rec);
  return !!cached;
}

/* =========================================================================
   Saved analysis index
   Tempo, key, part and feel for every sample are kept in this browser
   (IndexedDB), keyed by path + size + modified time, so a rescan only has
   to decode audio, not analyze it again. Nothing leaves the device.
   ========================================================================= */
const ANALYSIS_VERSION = 2;
const AnalysisIndex = (() => {
  const mem = new Map();
  let dbp = null;
  let persistent = false;
  function open() {
    if (dbp) return dbp;
    dbp = new Promise((res) => {
      try {
        if (!window.indexedDB) return res(null);
        // v2 adds "packs": the folders you've saved (a pointer to each folder,
        // never the audio itself)
        const rq = window.indexedDB.open("crate-alchemist", 2);
        rq.onupgradeneeded = () => {
          const db = rq.result;
          if (!db.objectStoreNames.contains("analysis")) db.createObjectStore("analysis");
          if (!db.objectStoreNames.contains("packs")) db.createObjectStore("packs", { keyPath: "id" });
        };
        rq.onsuccess = () => { persistent = true; rq.result.onversionchange = () => { try { rq.result.close(); } catch (e) {} }; res(rq.result); };
        rq.onerror = () => res(null);
        rq.onblocked = () => res(null);
      } catch (e) { res(null); }
    });
    return dbp;
  }
  function req(db, mode, fn) {
    return new Promise((res) => {
      try {
        const tx = db.transaction("analysis", mode);
        const r = fn(tx.objectStore("analysis"));
        if (r) { r.onsuccess = () => res(r.result); r.onerror = () => res(null); }
        else { tx.oncomplete = () => res(true); tx.onerror = () => res(null); }
      } catch (e) { res(null); }
    });
  }
  async function get(id) {
    if (mem.has(id)) return mem.get(id);
    const db = await open();
    if (!db) return null;
    const v = await req(db, "readonly", (s) => s.get(id));
    if (v && v.v === ANALYSIS_VERSION) { mem.set(id, v); return v; }
    return null;
  }
  async function put(id, val) {
    const rec = { ...val, v: ANALYSIS_VERSION };
    mem.set(id, rec);
    const db = await open();
    if (db) await req(db, "readwrite", (s) => s.put(rec, id));
  }
  async function patch(id, fields) {
    const cur = (await get(id)) || null;
    if (!cur) return;
    await put(id, { ...cur, ...fields });
  }
  async function all() {
    const db = await open();
    const out = new Map(mem);
    if (db) {
      const keys = (await req(db, "readonly", (s) => s.getAllKeys())) || [];
      const vals = (await req(db, "readonly", (s) => s.getAll())) || [];
      keys.forEach((k, i) => { if (vals[i] && vals[i].v === ANALYSIS_VERSION) out.set(k, vals[i]); });
    }
    return out;
  }
  async function clear() {
    mem.clear();
    const db = await open();
    if (db) await req(db, "readwrite", (s) => s.clear());
  }
  async function importEntries(entries) {
    let n = 0;
    for (const [id, val] of entries) {
      if (!val || typeof val !== "object" || typeof id !== "string") continue;
      if (typeof val.bpm !== "number" || typeof val.key !== "string" || typeof val.type !== "string") continue;
      await put(id, val);
      n++;
    }
    return n;
  }
  return { open, get, put, patch, all, clear, importEntries, isPersistent: () => persistent };
})();

// Mono, 22.05 kHz copy for feel analysis (same path for samples and the reference,
// so their brightness and busyness are measured the same way).
const FEEL_SR = 22050;
function toAnalysisMono(channels, sr, maxSeconds) {
  const len = Math.min(channels[0].length, Math.round((maxSeconds || 1e9) * sr));
  let mono = new Float32Array(len);
  for (let c = 0; c < channels.length; c++) {
    const ch = channels[c];
    for (let i = 0; i < len; i++) mono[i] += ch[i] / channels.length;
  }
  if (sr >= 2 * FEEL_SR - 1) {
    // average neighbours first, a cheap low-pass so the downsample doesn't alias
    const half = new Float32Array(Math.floor(len / 2));
    for (let i = 0; i < half.length; i++) half[i] = 0.5 * (mono[2 * i] + mono[2 * i + 1]);
    mono = half;
    sr = sr / 2;
  }
  return resample(mono, sr, FEEL_SR);
}
function sampleFeel(channels, sr, bpm) {
  try {
    const mono = toAnalysisMono(channels, sr, 30);
    if (mono.length < FEEL_SR * 0.25) return null;
    // the Track Reader core also gives a second tempo opinion for loops
    const prof = TrackReaderCore.analyze(mono, FEEL_SR, { maxSeconds: 30 });
    const f = prof.feel;
    return {
      bright: f.brightness.score, centroid: Math.max(20, f.brightness.centroidHz), brightLabel: f.brightness.label,
      busy: f.busyness.score, busyLabel: f.busyness.label,
      low: f.bands.low.fill, mid: f.bands.mid.fill, high: f.bands.high.fill,
      loudest: ["low", "mid", "high"].sort((a, b) => f.bands[b].fill - f.bands[a].fill)[0],
      tempo2: prof.tempo.bpm, tempo2Conf: prof.tempo.confidence,
    };
  } catch (e) { return null; }
}

// The September tempo reader is tuned for drum loops; tonal loops sometimes
// read off. Loops are cut to whole bars (1, 2, 4, 8...), so when the Track
// Reader core disagrees, keep whichever tempo makes the loop's length land
// closer to a whole power-of-two number of bars.
function reconcileTempo(bpm, feel, duration) {
  if (!feel || !feel.tempo2 || feel.tempo2Conf < 0.5 || !duration) return bpm;
  const t = feel.tempo2;
  if ([bpm, bpm * 2, bpm / 2].some((b) => Math.abs(b - t) / t < 0.03)) return bpm;
  const offGrid = (b) => { const l = Math.log2(Math.max(0.25, (duration * b) / 240)); return Math.abs(l - Math.round(l)); };
  return offGrid(t) + 0.05 < offGrid(bpm) ? t : bpm;
}

// A loop at half or double the project tempo plays at its natural speed:
// pick whichever of bpm, 2x, 1/2x sits closest to the target.
function effectiveBpm(rec) {
  const bpm = effField(rec, "bpm");
  const opts = [bpm, bpm * 2, bpm / 2];
  return opts.reduce((a, b) => (Math.abs(Math.log(b / targetBpm)) < Math.abs(Math.log(a / targetBpm)) ? b : a));
}

/* ---------- percentiles ---------- */
function sortedPool(values) { return Float64Array.from(values).sort(); }
function percentileIn(sorted, v) {
  const n = sorted.length;
  if (n < 2) return 0.5;
  let lo = 0, hi = n;
  while (lo < hi) { const m = (lo + hi) >> 1; if (sorted[m] < v) lo = m + 1; else hi = m; }
  const below = lo;
  let hi2 = lo;
  while (hi2 < n && sorted[hi2] === v) hi2++;
  const equal = hi2 - lo;
  return (below + 0.5 * Math.max(0, equal - 1)) / (n - 1);
}

/* =========================================================================
   Typed search: "warm analog bassline", "dark keys 90 bpm A minor", "8A"
   Part, tone and groove words are read from the sound; tempo and key from
   the analysis; every other word is matched against file and folder names.
   ========================================================================= */
const SEARCH_ROLES = {
  drums: ["drum", "drums", "beat", "beats", "kick", "kicks", "snare", "snares", "hat", "hats", "hihat", "hihats", "perc", "percussion", "break", "breaks", "breakbeat", "groove", "top", "tops", "clap", "claps", "shaker", "cymbal", "ride", "tom", "toms"],
  bass: ["bass", "bassline", "basslines", "sub", "subs", "808", "808s", "reese", "lowend"],
  keys: ["keys", "key", "piano", "pianos", "rhodes", "chord", "chords", "pad", "pads", "organ", "ep", "epiano", "wurli", "wurlitzer", "keyboard", "clav", "synth", "synths"],
  other: ["vocal", "vocals", "vox", "voice", "fx", "sfx", "guitar", "guitars", "string", "strings", "brass", "horn", "horns", "flute", "lead", "leads", "melody", "melodies", "pluck", "plucks", "arp", "arps", "bell", "bells", "texture", "ambience", "riser"],
};
const SEARCH_TONE = {
  warm: -1, dark: -1, mellow: -1, soft: -1, muted: -1, smooth: -1, round: -1, mild: -1, deep: -1, moody: -1,
  bright: 1, crisp: 1, airy: 1, shiny: 1, sparkly: 1, sharp: 1, glassy: 1, shimmering: 1, clear: 1,
};
const SEARCH_TEXTURE = ["analog", "analogue", "vintage", "tape", "dusty", "lofi", "lo-fi", "retro", "old", "vinyl", "saturated", "gritty"];
const SEARCH_BUSY = {
  busy: 1, fast: 1, rolling: 1, dense: 1, energetic: 1, hype: 1, driving: 1, bouncy: 1, choppy: 1,
  sparse: -1, minimal: -1, chill: -1, laid: -1, laidback: -1, simple: -1, calm: -1, relaxed: -1,
};
const SEARCH_WEIGHT = { heavy: 1, big: 1, punchy: 1, fat: 1, thick: 1, boomy: 1, thin: -1, light: -1, small: -1 };
const SEARCH_STOP = new Set(["a", "an", "the", "with", "and", "some", "loop", "loops", "sample", "samples", "of", "in", "for", "that", "like", "me", "find", "show", "kind", "sound", "sounds", "sounding", "vibe", "type", "style", "one", "ones", "back", "please"]);

function parseQuery(q) {
  const out = { roles: new Set(), roleWords: [], tone: 0, toneWord: "", texture: [], busy: 0, busyWord: "", weight: 0, weightWord: "", key: null, mode: null, bpm: null, words: [], any: false };
  let s = (q || "").toLowerCase().replace(/[“”"]/g, " ").replace(/\s+/g, " ").trim();
  if (!s) return out;
  out.any = true;
  // tempo: "90 bpm", "90bpm", "85-95 bpm", "around 90 bpm"
  s = s.replace(/(\d{2,3})\s*(?:-|to|–)\s*(\d{2,3})\s*bpm/, (m, a, b) => { out.bpm = { lo: +a, hi: +b, label: `${a}–${b} bpm` }; return " "; });
  s = s.replace(/(\d{2,3})\s*bpm/, (m, a) => { out.bpm = { lo: +a * 0.95, hi: +a * 1.05, label: `about ${a} bpm` }; return " "; });
  s = s.replace(/\bslow\b/, () => { if (!out.bpm) out.bpm = { lo: 0, hi: 95, label: "slow (under 95 bpm)" }; return " "; });
  s = s.replace(/\b(fast|uptempo|up-tempo)\b/, () => { if (!out.bpm) out.bpm = { lo: 128, hi: 999, label: "fast (128+ bpm)" }; out.busy = out.busy || 0; return " "; });
  // camelot: "8a"
  s = s.replace(/\b(1[0-2]|[1-9])([ab])\b/, (m, n, l) => {
    const want = `${n}${l.toUpperCase()}`;
    for (const mode of ["major", "minor"]) for (let pc = 0; pc < 12; pc++) {
      if (toCamelot(sharpKeyName(pc, mode)) === want) { out.key = { root: pc, mode }; }
    }
    return " ";
  });
  // key names: "a minor", "f# min", "bb major", "am", "c#m", "ebmaj"
  const FLAT = { db: "C#", eb: "D#", gb: "F#", ab: "G#", bb: "A#" };
  s = s.replace(/\b([a-g])(#|b|♯|♭)?\s*(major|minor|maj|min|m)\b/, (m, n, acc, md) => {
    let name = n.toUpperCase();
    if (acc === "#" || acc === "♯") name += "#";
    else if (acc === "b" || acc === "♭") name = FLAT[n + "b"] || name;
    const root = SampleAnalysis.NOTE_NAMES.indexOf(name);
    if (root >= 0) out.key = { root, mode: /^maj/.test(md) ? "major" : "minor" };
    return " ";
  });
  s = s.replace(/\b(minor|major)\b/, (m, md) => { out.mode = md; return " "; });
  s = s.replace(/\b(sad|emotional|melancholy|melancholic)\b/, () => { if (!out.mode) out.mode = "minor"; out.tone = out.tone || -1; out.toneWord = out.toneWord || "moody"; return " "; });
  s = s.replace(/\b(happy|uplifting|joyful|sunny)\b/, () => { if (!out.mode) out.mode = "major"; return " "; });
  s = s.replace(/\blaid[\s-]back\b/, " laidback ");
  for (const raw of s.split(/[\s,;/+]+/)) {
    const w = raw.replace(/^[^a-z0-9#-]+|[^a-z0-9#]+$/g, "");
    if (!w || SEARCH_STOP.has(w)) continue;
    let used = false;
    for (const [role, list] of Object.entries(SEARCH_ROLES)) {
      if (list.includes(w)) { out.roles.add(role); out.roleWords.push(w); used = true; }
    }
    if (w in SEARCH_TONE) { out.tone = SEARCH_TONE[w]; out.toneWord = w; used = true; }
    if (SEARCH_TEXTURE.includes(w)) { out.texture.push(w); used = true; }
    if (w in SEARCH_BUSY) { out.busy = SEARCH_BUSY[w]; out.busyWord = w; used = true; }
    if (w in SEARCH_WEIGHT) { out.weight = SEARCH_WEIGHT[w]; out.weightWord = w; used = true; }
    // "deep" is also a tone word; "key" as a role only when it's alone in the query
    if (!used || SEARCH_TEXTURE.includes(w)) out.words.push(w);
  }
  if (out.roleWords.length === 1 && out.roleWords[0] === "key" && (out.key || out.mode)) { out.roles.delete("keys"); out.roleWords = []; }
  return out;
}

function describeQuery(pq) {
  const parts = [];
  if (pq.roles.size) parts.push([...pq.roles].join(" or "));
  if (pq.tone) parts.push(`${pq.toneWord} tone`);
  if (pq.texture.length) parts.push(`${pq.texture.join(", ")} (from names, leaning warmer)`);
  if (pq.busy) parts.push(`${pq.busyWord} groove`);
  if (pq.weight) parts.push(`${pq.weightWord} low end`);
  if (pq.key) parts.push(`${keyToString(pq.key)} or a key that fits`);
  else if (pq.mode) parts.push(pq.mode);
  if (pq.bpm) parts.push(pq.bpm.label);
  const free = pq.words.filter((w) => !pq.texture.includes(w));
  if (free.length) parts.push(`“${free.join(" ")}” in names`);
  return parts.join(" · ");
}

function nameHas(rec, w) {
  const hay = rec.relPath.toLowerCase();
  if (hay.includes(w)) return true;
  if (w.length > 3 && w.endsWith("s") && hay.includes(w.slice(0, -1))) return true;
  return false;
}

// Percentiles of tone/groove within each part, so "warm bass" means warm for a bass.
function feelPercentiles(list) {
  const byType = {};
  list.forEach((r) => { if (r.feel) (byType[effField(r, "type")] ||= []).push(r.feel); });
  const pools = {};
  for (const [t, peers] of Object.entries(byType)) {
    pools[t] = { bright: sortedPool(peers.map((x) => Math.log(x.centroid || 500))), busy: sortedPool(peers.map((x) => x.busy)), low: sortedPool(peers.map((x) => x.low)) };
  }
  const out = new Map();
  list.forEach((r) => {
    if (!r.feel) return;
    const p = pools[effField(r, "type")];
    out.set(r.id, { bright: percentileIn(p.bright, Math.log(r.feel.centroid || 500)), busy: percentileIn(p.busy, r.feel.busy), low: percentileIn(p.low, r.feel.low) });
  });
  return out;
}

function searchScore(rec, pq, pct) {
  let score = 0;
  const hits = [];
  const type = effField(rec, "type");
  // part
  if (pq.roles.size) {
    if (pq.roles.has(type)) {
      score += 4; hits.push(type);
      const inName = pq.roleWords.find((w) => nameHas(rec, w));
      if (inName) { score += 1.5; hits.push(`“${inName}” in name`); }
    }
    else if (pq.roleWords.some((w) => nameHas(rec, w))) { score += 3; hits.push(`“${pq.roleWords.find((w) => nameHas(rec, w))}” in name`); }
    else return null;
  }
  // tempo
  if (pq.bpm) {
    const bpm = effField(rec, "bpm");
    const ok = [bpm, bpm * 2, bpm / 2].some((b) => b >= pq.bpm.lo && b <= pq.bpm.hi);
    if (!ok) return null;
    score += 2; hits.push(`${fmtBpm(bpm)} bpm`);
  }
  // key
  const sk = parseKey(effField(rec, "key"));
  if (pq.key) {
    if (type === "drums") { if (!pq.roles.has("drums")) return null; }
    else if (!sk) return null;
    else {
      const want = keyToString(pq.key), have = effField(rec, "key");
      const relRoot = pq.key.mode === "minor" ? (pq.key.root + 3) % 12 : (pq.key.root + 9) % 12;
      if (sk.root === pq.key.root && sk.mode === pq.key.mode) { score += 3; hits.push(have); }
      else if (sk.mode !== pq.key.mode && sk.root === relRoot) { score += 2.5; hits.push(`${have}, same notes`); }
      else if (camelotCompatible(want, have)) { score += 1.5; hits.push(`${have}, fits`); }
      else return null;
    }
  } else if (pq.mode) {
    if (type === "drums" && !pq.roles.has("drums")) return null;
    if (sk && sk.mode === pq.mode) { score += 1.5; hits.push(pq.mode); } else score -= 1;
  }
  // tone and groove, from the sound
  const p = pct.get(rec.id);
  if (pq.tone && p) {
    const fit = pq.tone < 0 ? 1 - p.bright : p.bright;
    if (fit >= 0.55) { score += 1 + 2 * fit; hits.push(`${pq.toneWord} tone`); } else score -= 1;
  }
  if (pq.texture.length && p && !pq.tone) {
    if (p.bright <= 0.5) { score += 1; hits.push("warmer tone"); }
  }
  if (pq.busy && p) {
    const fit = pq.busy > 0 ? p.busy : 1 - p.busy;
    if (fit >= 0.55) { score += 1 + 1.5 * fit; hits.push(`${pq.busyWord} groove`); } else score -= 0.5;
  }
  if (pq.weight && p) {
    const fit = pq.weight > 0 ? p.low : 1 - p.low;
    if (fit >= 0.55) { score += 1 + fit; hits.push(`${pq.weightWord} low end`); } else score -= 0.5;
  }
  // free words, from file and folder names
  let wordHits = 0;
  pq.words.forEach((w) => { if (nameHas(rec, w)) { wordHits++; score += 2.5; hits.push(`“${w}” in name`); } });
  const parsedSomething = pq.roles.size || pq.tone || pq.busy || pq.weight || pq.key || pq.mode || pq.bpm || pq.texture.length;
  if (!parsedSomething && pq.words.length && !wordHits) return null;
  return { score, hits };
}

/* =========================================================================
   Saved packs
   In Chrome and Edge the app can remember which sample folders you use. It
   keeps a pointer to each folder (a folder handle) in this browser's
   storage, never the audio. On your next visit one click on "Reload my
   packs" asks the browser for permission to read them again.
   Browsers without this (Firefox, Safari) keep the regular folder picker.
   ========================================================================= */
const Packs = (() => {
  const supported = typeof window.showDirectoryPicker === "function";
  const AUDIO = /\.(wav|mp3|aif|aiff|flac|m4a|ogg|webm)$/i;
  let list = [];            // [{ id, name, handle, added, files }]
  const loaded = new Set(); // pack ids read this visit
  const state = {};         // id -> "granted" | "prompt" | "denied" | "missing"
  let busy = false;

  async function store(mode, fn) {
    const db = await AnalysisIndex.open();
    if (!db || !db.objectStoreNames.contains("packs")) return null;
    return new Promise((res) => {
      try {
        const tx = db.transaction("packs", mode);
        const r = fn(tx.objectStore("packs"));
        if (r) { r.onsuccess = () => res(r.result); r.onerror = () => res(null); }
        else { tx.oncomplete = () => res(true); tx.onerror = () => res(null); }
      } catch (e) { res(null); }
    });
  }
  async function refresh() {
    const rows = (await store("readonly", (s) => s.getAll())) || [];
    list = rows.filter((p) => p && p.handle).sort((a, b) => a.added - b.added);
    for (const p of list) {
      try { state[p.id] = await p.handle.queryPermission({ mode: "read" }); }
      catch (e) { state[p.id] = "missing"; }
    }
  }
  const save = (p) => store("readwrite", (s) => s.put(p));
  const del = (id) => store("readwrite", (s) => s.delete(id));

  // Walk a folder and give each audio file the same "Pack/sub/file.wav" path
  // the folder picker would, so saved analysis lines up either way.
  async function collect(dir, prefix, out) {
    for await (const h of dir.values()) {
      if (h.name.startsWith(".")) continue;
      const path = `${prefix}/${h.name}`;
      if (h.kind === "directory") await collect(h, path, out);
      else if (AUDIO.test(h.name)) {
        try {
          const f = await h.getFile();
          try { Object.defineProperty(f, "webkitRelativePath", { value: path, configurable: true }); }
          catch (e) {}
          out.push(f.webkitRelativePath === path ? f : {
            name: f.name, size: f.size, lastModified: f.lastModified, type: f.type, webkitRelativePath: path,
            arrayBuffer: () => f.arrayBuffer(),
          });
        } catch (e) { /* unreadable file: skip */ }
      }
    }
    return out;
  }

  async function ask(p) {
    try {
      let perm = await p.handle.queryPermission({ mode: "read" });
      if (perm !== "granted") perm = await p.handle.requestPermission({ mode: "read" });
      state[p.id] = perm;
      return perm === "granted";
    } catch (e) {
      // the folder moved or was deleted, or the click expired before this prompt
      state[p.id] = e && e.name === "NotFoundError" ? "missing" : (state[p.id] || "prompt");
      return false;
    }
  }

  // Ask for every pack first (each Allow is part of the same click), then read them.
  async function load(ids) {
    if (busy) return;
    const todo = list.filter((p) => !ids || ids.includes(p.id));
    if (!todo.length) return;
    busy = true; render();
    const ok = [];
    for (const p of todo) if (await ask(p)) ok.push(p);
    let files = [];
    const read = [];
    for (const p of ok) {
      const got = await collect(p.handle, p.handle.name, []).catch(() => null);
      if (!got) { state[p.id] = "missing"; continue; }
      p.files = got.length; save(p); read.push(p);
      files = files.concat(got);
    }
    if (files.length) await handleFiles(files);
    else if (todo.length && !ok.length) toast("The browser didn't allow it. Click Reload to try again.");
    read.forEach((p) => loaded.add(p.id));
    busy = false;
    render();
  }

  async function add() {
    if (!supported) { document.getElementById("folderInput").click(); return; }
    let handle;
    try { handle = await window.showDirectoryPicker({ id: "crate-alchemist", mode: "read" }); }
    catch (e) { return; } // cancelled
    for (const p of list) {
      let same = false;
      try { same = await p.handle.isSameEntry(handle); } catch (e) {}
      if (same) {
        if (loaded.has(p.id)) { toast(`"${p.name}" is already saved and loaded.`); return; }
        return load([p.id]);
      }
    }
    const p = { id: `${Date.now().toString(36)}-${Math.random().toString(36).slice(2, 7)}`, name: handle.name, handle, added: Date.now(), files: 0 };
    const stored = await save(p);
    list.push(p);
    state[p.id] = "granted";
    if (!stored) toast("This browser won't keep the folder, so it's for this visit only.");
    await load([p.id]);
  }

  async function remove(id) {
    const p = list.find((x) => x.id === id);
    if (!p) return;
    if (!confirm(`Forget the pack "${p.name}"? Its sounds leave the library now. The files on your drive aren't touched.`)) return;
    await del(id);
    list = list.filter((x) => x.id !== id);
    loaded.delete(id);
    // drop its sounds unless another saved pack has the same folder name
    if (!list.some((x) => x.name === p.name)) {
      const prefix = `${p.name}/`;
      const gone = new Set();
      samples.forEach((r, k) => { if ((r.relPath || "").startsWith(prefix)) gone.add(k); });
      gone.forEach((k) => samples.delete(k));
      slotState.forEach((s) => { if (gone.has(s.sampleId)) s.sampleId = null; });
      if (gone.size) { renderLibrary(); renderSlots(); }
    }
    render();
  }

  function render() {
    const host = document.getElementById("packsHost");
    if (!host) return;
    if (!supported) { host.innerHTML = ""; return; }
    if (!list.length) {
      host.innerHTML = `<div class="packs"><span class="packs-title">Saved packs</span> <span class="hint">None yet. Folders you add are saved here, so next time it's one click to load them again. Only the folder location is kept, not your audio.</span></div>`;
      return;
    }
    const waiting = list.filter((p) => !loaded.has(p.id) && state[p.id] !== "missing");
    const rows = list.map((p) => {
      const st = loaded.has(p.id) ? `loaded${p.files ? `, ${p.files} sounds` : ""}`
        : state[p.id] === "missing" ? "can't find this folder now" : "not loaded yet";
      return `<div class="pack-row ${loaded.has(p.id) ? "on" : ""}">
        <span class="pack-name">${escapeHtml(p.name)}</span>
        <span class="pack-state">${st}</span>
        ${loaded.has(p.id) ? "" : `<button class="btn small ghost pack-load" data-id="${p.id}">Load</button>`}
        <button class="btn small ghost pack-del" data-id="${p.id}" title="Forget this pack">✕</button>
      </div>`;
    }).join("");
    host.innerHTML = `
      <div class="packs">
        <div class="packs-head">
          <span class="packs-title">Saved packs</span>
          ${waiting.length ? `<button class="btn small primary" id="packsReload" ${busy ? "disabled" : ""}>${busy ? "Loading…" : waiting.length === list.length ? "⟳ Reload my packs" : `⟳ Load the other ${waiting.length}`}</button>` : ""}
          <button class="btn small ghost" id="packsAdd" ${busy ? "disabled" : ""}>+ Add a pack</button>
        </div>
        ${rows}
        ${waiting.length ? `<div class="hint">Your browser asks you to Allow reading each saved folder once per visit. Saving one parent folder that holds your packs means one click.</div>` : ""}
      </div>`;
    const rl = host.querySelector("#packsReload");
    if (rl) rl.addEventListener("click", () => load(waiting.map((p) => p.id)));
    host.querySelector("#packsAdd").addEventListener("click", add);
    host.querySelectorAll(".pack-load").forEach((b) => b.addEventListener("click", () => load([b.getAttribute("data-id")])));
    host.querySelectorAll(".pack-del").forEach((b) => b.addEventListener("click", () => remove(b.getAttribute("data-id"))));
  }

  // On open: list saved packs; if the browser still allows them (some
  // versions offer "Allow on every visit"), load them straight away.
  async function init() {
    if (!supported) return;
    await refresh();
    render();
    const ready = list.filter((p) => state[p.id] === "granted");
    if (ready.length) await load(ready.map((p) => p.id));
  }

  return { supported, init, add, load, remove, render, waitingCount: () => list.filter((p) => !loaded.has(p.id) && state[p.id] !== "missing").length, _list: () => list };
})();
