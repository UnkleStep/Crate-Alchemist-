// Runs the web app's Track Reader (track-core.js) and the C++ port
// (reader_cli) on the same WAV files and prints where they differ.
// usage: node compare_reader.js path/to/track-core.js path/to/reader_cli a.wav b.wav ...
const fs = require('fs');
const { execFileSync } = require('child_process');
const [corePath, cli, ...files] = process.argv.slice(2);
const core = require(require('path').resolve(corePath));
function readWav(file) {
  const b = fs.readFileSync(file); let p = 12, ch = 1, sr = 44100, bits = 16, fmt = 1, data = null;
  while (p < b.length) { const id = b.toString('ascii', p, p + 4), sz = b.readUInt32LE(p + 4);
    if (id === 'fmt ') { fmt = b.readUInt16LE(p + 8); ch = b.readUInt16LE(p + 10); sr = b.readUInt32LE(p + 12); bits = b.readUInt16LE(p + 22); }
    if (id === 'data') { data = b.subarray(p + 8, p + 8 + sz); break; } p += 8 + sz + (sz % 2); }
  const bytes = bits / 8, n = Math.floor(data.length / bytes / ch), chans = [];
  for (let c = 0; c < ch; c++) { const x = new Float32Array(n); for (let i = 0; i < n; i++) { const o = (i * ch + c) * bytes;
    x[i] = fmt === 3 ? data.readFloatLE(o) : bits === 16 ? data.readInt16LE(o) / 32768 : bits === 24 ? data.readIntLE(o, 3) / 8388608 : data.readInt32LE(o) / 2147483648; } chans.push(x); }
  return { sr, chans };
}
// the web app's toAnalysisMono + resample (listen.js / base.html)
function resample(s, from, to) { if (from === to) return s.slice(); const r = to / from, n = Math.round(s.length * r), o = new Float32Array(n);
  for (let i = 0; i < n; i++) { const sp = i / r, i0 = Math.floor(sp), i1 = Math.min(i0 + 1, s.length - 1), f = sp - i0; o[i] = (s[i0] || 0) * (1 - f) + (s[i1] || 0) * f; } return o; }
function toMono(chans, sr, maxS) { const len = Math.min(chans[0].length, Math.round(maxS * sr)); let m = new Float32Array(len);
  for (const ch of chans) for (let i = 0; i < len; i++) m[i] += ch[i] / chans.length;
  if (sr >= 2 * 22050 - 1) { const h = new Float32Array(Math.floor(len / 2)); for (let i = 0; i < h.length; i++) h[i] = 0.5 * (m[2 * i] + m[2 * i + 1]); m = h; sr /= 2; }
  return resample(m, sr, 22050); }
const out = execFileSync(cli, files, { maxBuffer: 1 << 26 }).toString().trim().split('\n');
let same = 0, diffs = 0;
files.forEach((f, i) => {
  const { sr, chans } = readWav(f);
  const js = core.analyze(toMono(chans, sr, 480), 22050);
  const cpp = JSON.parse(out[i].split('\t')[1]);
  const pick = (p) => ({ bpm: p.tempo.bpm, tempoConf: p.tempo.confidence, key: p.key.name, keyConf: p.key.confidence, bright: p.feel.brightness.score,
    busy: p.feel.busyness.score, room: p.feel.mostRoom, low: p.feel.bands.low.fill, mid: p.feel.bands.mid.fill, high: p.feel.bands.high.fill });
  const a = pick(js), b = pick(cpp);
  const bad = Object.keys(a).filter((k) => (typeof a[k] === 'number' ? Math.abs(a[k] - b[k]) > 0.011 : a[k] !== b[k]));
  if (bad.length) { diffs++; console.log('DIFF', f.split('/').pop(), bad.map((k) => `${k}: js ${a[k]} c++ ${b[k]}`).join(', ')); }
  else { same++; console.log('same', f.split('/').pop(), `${a.bpm} bpm, ${a.key}, bright ${a.bright}, busy ${a.busy}`); }
});
console.log(`${same} of ${files.length} tracks read the same in C++ and the web app`);
process.exit(diffs ? 1 : 0);
