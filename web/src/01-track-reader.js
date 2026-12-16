/* Crate Alchemist Track Reader: analysis core.
   Pure JS, no dependencies. Reads a mono Float32Array and returns a
   "reference profile": tempo, key and feel. Runs in the browser and in Node. */
var TrackReaderCore = (function () {
  'use strict';

  var NOTE_NAMES = ['C', 'C#', 'D', 'Eb', 'E', 'F', 'F#', 'G', 'Ab', 'A', 'Bb', 'B'];

  // Two well-known key profiles (Krumhansl-Kessler, Temperley). Averaging them is steadier than either alone.
  var PROFILES = [
    {
      major: [6.35, 2.23, 3.48, 2.33, 4.38, 4.09, 2.52, 5.19, 2.39, 3.66, 2.29, 2.88],
      minor: [6.33, 2.68, 3.52, 5.38, 2.60, 3.53, 2.54, 4.75, 3.98, 2.69, 3.34, 3.17]
    },
    {
      major: [0.748, 0.060, 0.488, 0.082, 0.670, 0.460, 0.096, 0.715, 0.104, 0.366, 0.057, 0.400],
      minor: [0.712, 0.084, 0.474, 0.618, 0.049, 0.460, 0.105, 0.747, 0.404, 0.067, 0.133, 0.330]
    }
  ];

  // ---------- small helpers ----------
  function pow2Near(x) { return Math.pow(2, Math.round(Math.log(x) / Math.LN2)); }

  function hann(n) {
    var w = new Float32Array(n);
    for (var i = 0; i < n; i++) w[i] = 0.5 - 0.5 * Math.cos((2 * Math.PI * i) / n);
    return w;
  }

  // In-place iterative radix-2 FFT.
  function makeFFT(n) {
    var levels = Math.round(Math.log(n) / Math.LN2);
    var rev = new Uint32Array(n);
    for (var i = 0; i < n; i++) {
      var r = 0, x = i;
      for (var b = 0; b < levels; b++) { r = (r << 1) | (x & 1); x >>= 1; }
      rev[i] = r;
    }
    var cos = new Float64Array(n / 2), sin = new Float64Array(n / 2);
    for (var k = 0; k < n / 2; k++) { cos[k] = Math.cos((2 * Math.PI * k) / n); sin[k] = -Math.sin((2 * Math.PI * k) / n); }
    return function (re, im) {
      var i, j, t;
      for (i = 0; i < n; i++) {
        j = rev[i];
        if (j > i) { t = re[i]; re[i] = re[j]; re[j] = t; t = im[i]; im[i] = im[j]; im[j] = t; }
      }
      for (var size = 2; size <= n; size <<= 1) {
        var half = size >> 1, step = n / size;
        for (i = 0; i < n; i += size) {
          for (j = 0, k = 0; j < half; j++, k += step) {
            var a = i + j, bb = a + half;
            var tre = re[bb] * cos[k] - im[bb] * sin[k];
            var tim = re[bb] * sin[k] + im[bb] * cos[k];
            re[bb] = re[a] - tre; im[bb] = im[a] - tim;
            re[a] += tre; im[a] += tim;
          }
        }
      }
    };
  }

  // Calls onFrame(mag, frameIndex, frameRms) for each STFT frame.
  function stft(x, n, hop, onFrame) {
    var fft = makeFFT(n), win = hann(n);
    var re = new Float64Array(n), im = new Float64Array(n), mag = new Float32Array(n / 2 + 1);
    var frames = Math.max(1, Math.floor((x.length - n) / hop) + 1);
    for (var f = 0; f < frames; f++) {
      var off = f * hop, sum = 0;
      for (var i = 0; i < n; i++) {
        var v = off + i < x.length ? x[off + i] : 0;
        sum += v * v;
        re[i] = v * win[i]; im[i] = 0;
      }
      fft(re, im);
      for (var k = 0; k <= n / 2; k++) mag[k] = Math.sqrt(re[k] * re[k] + im[k] * im[k]);
      onFrame(mag, f, Math.sqrt(sum / n));
    }
    return frames;
  }

  function median(arr) {
    var a = Array.prototype.slice.call(arr).sort(function (p, q) { return p - q; });
    if (!a.length) return 0;
    var m = a.length >> 1;
    return a.length % 2 ? a[m] : 0.5 * (a[m - 1] + a[m]);
  }

  function pearson(a, b) {
    var n = a.length, ma = 0, mb = 0, i;
    for (i = 0; i < n; i++) { ma += a[i]; mb += b[i]; }
    ma /= n; mb /= n;
    var num = 0, da = 0, db = 0;
    for (i = 0; i < n; i++) { var x = a[i] - ma, y = b[i] - mb; num += x * y; da += x * x; db += y * y; }
    return da && db ? num / Math.sqrt(da * db) : 0;
  }

  function clamp(v, lo, hi) { return v < lo ? lo : v > hi ? hi : v; }

  // ---------- naming ----------
  function keyName(pc, mode) { return NOTE_NAMES[pc] + ' ' + mode; }

  function camelot(pc, mode) {
    var majorPc = mode === 'minor' ? (pc + 3) % 12 : pc;
    var num = (((majorPc * 7) % 12) + 7) % 12 + 1;
    return num + (mode === 'minor' ? 'A' : 'B');
  }

  function allKeys() {
    var out = [];
    for (var pc = 0; pc < 12; pc++) {
      out.push({ tonic: NOTE_NAMES[pc], pc: pc, mode: 'major', name: keyName(pc, 'major'), camelot: camelot(pc, 'major') });
      out.push({ tonic: NOTE_NAMES[pc], pc: pc, mode: 'minor', name: keyName(pc, 'minor'), camelot: camelot(pc, 'minor') });
    }
    return out;
  }

  // ---------- tempo ----------
  function onsetEnvelope(x, sr) {
    var n = pow2Near(sr * 0.046), hop = n / 4;
    var fps = sr / hop;
    var prev = null, env = [];
    var kMax = Math.min(n / 2, Math.floor((8000 / sr) * n));
    stft(x, n, hop, function (mag) {
      var cur = new Float32Array(kMax);
      for (var k = 1; k < kMax; k++) cur[k] = Math.log(1 + 100 * mag[k]);
      var flux = 0;
      if (prev) for (k = 1; k < kMax; k++) { var d = cur[k] - prev[k]; if (d > 0) flux += d; }
      env.push(flux);
      prev = cur;
    });
    // subtract a local mean (about 0.4 s) and keep the positive part
    var w = Math.max(1, Math.round(fps * 0.2)), out = new Float32Array(env.length), csum = new Float64Array(env.length + 1);
    for (var i = 0; i < env.length; i++) csum[i + 1] = csum[i] + env[i];
    var peak = 0;
    for (i = 0; i < env.length; i++) {
      var lo = Math.max(0, i - w), hi = Math.min(env.length, i + w + 1);
      var v = env[i] - (csum[hi] - csum[lo]) / (hi - lo);
      out[i] = v > 0 ? v : 0;
      if (out[i] > peak) peak = out[i];
    }
    if (peak > 0) for (i = 0; i < out.length; i++) out[i] /= peak;
    return { env: out, fps: fps, rawPeak: peak };
  }

  function sampleAt(env, t) {
    var i = Math.floor(t);
    if (i < 0 || i + 1 >= env.length) return 0;
    var f = t - i;
    return env[i] * (1 - f) + env[i + 1] * f;
  }

  // Score how well a beat grid at this BPM lines up with the onsets (best phase wins).
  function combScore(env, fps, bpm, wantPhase) {
    var period = (60 * fps) / bpm, best = -1, bestPhase = 0;
    var phases = Math.max(8, Math.round(period));
    for (var p = 0; p < phases; p++) {
      var phase = (p / phases) * period, s = 0, c = 0;
      for (var t = phase; t < env.length - 1; t += period) {
        s += sampleAt(env, t);
        c++;
      }
      s = c ? s / c : 0;
      if (s > best) { best = s; bestPhase = phase; }
    }
    return wantPhase ? { score: best, phase: bestPhase } : best;
  }

  function autocorr(env, lag) {
    var i0 = Math.floor(lag), f = lag - i0, s = 0, n = env.length;
    for (var i = 0; i + i0 + 1 < n; i++) s += env[i] * (env[i + i0] * (1 - f) + env[i + i0 + 1] * f);
    return s / n;
  }

  function estimateTempo(x, sr, opts) {
    var o = onsetEnvelope(x, sr), env = o.env, fps = o.fps;
    var minBpm = opts.minBpm || 60, maxBpm = opts.maxBpm || 180, center = opts.centerBpm || 105;
    var zero = autocorr(env, 0) || 1;
    var cands = [], bpm;
    for (bpm = minBpm; bpm <= maxBpm + 1e-9; bpm += 0.5) {
      var lag = (60 * fps) / bpm;
      // reward lags whose double and half also line up (a real beat has both)
      var s = autocorr(env, lag) + 0.5 * autocorr(env, 2 * lag) + 0.25 * autocorr(env, lag / 2);
      var prior = Math.exp(-0.5 * Math.pow(Math.log(bpm / center) / Math.LN2 / 1.0, 2));
      cands.push({ bpm: bpm, raw: s / zero, score: (s / zero) * (0.6 + 0.4 * prior) });
    }
    var coarse = cands.slice().sort(function (a, b) { return b.score - a.score; });
    // refine the top few with the beat-grid comb, which is far more precise than one lag
    var refined = [];
    var seen = [];
    for (var ci = 0; ci < coarse.length && refined.length < 4; ci++) {
      var c0 = coarse[ci].bpm;
      if (seen.some(function (b) { return Math.abs(b - c0) < 3; })) continue;
      seen.push(c0);
      var bestB = c0, bestS = -1;
      for (bpm = c0 - 1.5; bpm <= c0 + 1.5; bpm += 0.05) {
        var cs = combScore(env, fps, bpm, false);
        if (cs > bestS) { bestS = cs; bestB = bpm; }
      }
      var prior2 = Math.exp(-0.5 * Math.pow(Math.log(bestB / center) / Math.LN2 / 1.0, 2));
      refined.push({ bpm: bestB, comb: bestS, score: bestS * (0.6 + 0.4 * prior2) * (0.5 + coarse[ci].raw) });
    }
    refined.sort(function (a, b) { return b.score - a.score; });
    var best = refined[0];
    var rawBpm = best.bpm;
    // most beats are whole numbers; snap when we're close
    var rounded = Math.round(rawBpm);
    var bpmOut = Math.abs(rawBpm - rounded) <= 0.3 ? rounded : Math.round(rawBpm * 10) / 10;
    var grid = combScore(env, fps, bpmOut, true);

    // confidence: how far the grid score stands above a typical (wrong) tempo
    var sample = [];
    for (bpm = minBpm; bpm <= maxBpm; bpm += 3.7) sample.push(combScore(env, fps, bpm, false));
    var med = median(sample) || 1e-9;
    var ratio = grid.score / med;
    var conf = clamp((ratio - 1.15) / 1.0, 0, 1);
    var second = refined[1];
    if (second && second.score > 0.92 * best.score && !isMultiple(second.bpm, best.bpm)) conf *= 0.7;

    var alts = [];
    if (bpmOut / 2 >= 50) alts.push(round1(bpmOut / 2));
    if (bpmOut * 2 <= 220) alts.push(round1(bpmOut * 2));
    return {
      bpm: bpmOut,
      raw: round2(rawBpm),
      confidence: round2(conf),
      confidenceLabel: label3(conf),
      alternatives: alts,
      beatOffsetSec: round3(grid.phase / fps),
      onsetEnv: env,
      fps: fps
    };
  }

  function isMultiple(a, b) {
    var r = a > b ? a / b : b / a;
    return Math.abs(r - Math.round(r)) < 0.04 || Math.abs(r - 1.5) < 0.04;
  }

  // ---------- key, tuning and spectrum (one long-window pass) ----------
  function spectralPass(x, sr) {
    var n = pow2Near(sr * 0.186), hop = n / 2;
    var binHz = sr / n;
    var kLo = Math.max(2, Math.floor(60 / binHz)), kHi = Math.min(n / 2 - 1, Math.ceil(2200 / binHz));
    var peaks = []; // per frame: [{p (fractional midi), m}]
    var frameRms = [];
    var avgPow = new Float64Array(n / 2 + 1);
    var centroidNum = 0, centroidDen = 0;
    var logMag = new Float32Array(n / 2 + 1);
    stft(x, n, hop, function (mag, f, rms) {
      frameRms.push(rms);
      var frameMax = 0, k;
      for (k = 1; k <= n / 2; k++) {
        avgPow[k] += mag[k] * mag[k];
        if (mag[k] > frameMax) frameMax = mag[k];
        logMag[k] = Math.log(mag[k] + 1e-12);
      }
      // brightness: magnitude-weighted spectral centroid, weighted by frame loudness
      var num = 0, den = 0;
      for (k = 1; k <= n / 2; k++) { num += k * binHz * mag[k]; den += mag[k]; }
      if (den > 0) { centroidNum += (num / den) * rms; centroidDen += rms; }
      // tonal peaks for key
      var list = [];
      var floor = frameMax * 0.01;
      for (k = kLo; k <= kHi; k++) {
        var m = mag[k];
        if (m > floor && m > mag[k - 1] && m >= mag[k + 1]) {
          var a = logMag[k - 1], b = logMag[k], c = logMag[k + 1];
          var denom = a - 2 * b + c, d = denom ? (0.5 * (a - c)) / denom : 0;
          if (d > 0.5 || d < -0.5) d = 0;
          var freq = (k + d) * binHz;
          list.push({ p: 69 + 12 * Math.log(freq / 440) / Math.LN2, m: m });
        }
      }
      // a 3rd or 5th harmonic lands on a different note name (the fifth, the major third),
      // so turn down peaks that are just overtones of a lower, louder peak
      for (var a1 = 0; a1 < list.length; a1++) {
        for (var b1 = 0; b1 < a1; b1++) {
          var diff = list[a1].p - list[b1].p;
          if ((Math.abs(diff - 19.02) < 0.3 || Math.abs(diff - 27.86) < 0.3 || Math.abs(diff - 31.02) < 0.3) && list[b1].m >= list[a1].m * 0.7) {
            list[a1].m *= 0.25;
            break;
          }
        }
      }
      peaks.push(list);
    });

    // tuning offset: circular mean of how far peaks sit from equal-tempered notes
    var sx = 0, sy = 0;
    peaks.forEach(function (list) {
      list.forEach(function (pk) {
        var ang = 2 * Math.PI * (pk.p - Math.round(pk.p));
        sx += pk.m * Math.cos(ang); sy += pk.m * Math.sin(ang);
      });
    });
    var tuning = sx || sy ? Math.atan2(sy, sx) / (2 * Math.PI) : 0; // in semitones, -0.5..0.5

    // chroma: sum peak energy per pitch class, normalizing each frame so drum hits can't dominate
    var chroma = new Float64Array(12), bassChroma = new Float64Array(12), startChroma = new Float64Array(12);
    var rmsMed = median(frameRms) || 0;
    // the opening couple of seconds of a bounce usually sits on the home chord
    var firstLoud = 0;
    while (firstLoud < frameRms.length && frameRms[firstLoud] < rmsMed * 0.3) firstLoud++;
    var startEnd = firstLoud + Math.round((2.5 * sr) / hop);
    peaks.forEach(function (list, f) {
      if (frameRms[f] < rmsMed * 0.1) return; // skip near-silence
      var atStart = f >= firstLoud && f < startEnd;
      var fr = new Float64Array(12), total = 0;
      list.forEach(function (pk) {
        var q = pk.p - tuning, nearest = Math.round(q), dev = Math.abs(q - nearest);
        if (dev > 0.35) return;
        var w = Math.sqrt(pk.m) * (1 - dev / 0.35);
        var pc = ((nearest % 12) + 12) % 12;
        fr[pc] += w; total += w;
        if (nearest < 55) { bassChroma[pc] += w; if (atStart) startChroma[pc] += w; } // below about G3
      });
      if (total > 0) for (var i = 0; i < 12; i++) chroma[i] += fr[i] / total;
    });

    return {
      chroma: chroma,
      bassChroma: bassChroma,
      startChroma: startChroma,
      tuningCents: Math.round(tuning * 100),
      avgPow: avgPow,
      binHz: binHz,
      centroidHz: centroidDen ? centroidNum / centroidDen : 0
    };
  }

  function estimateKey(sp) {
    var chroma = Array.prototype.slice.call(sp.chroma);
    var total = chroma.reduce(function (a, b) { return a + b; }, 0);
    var results = [];
    for (var pc = 0; pc < 12; pc++) {
      ['major', 'minor'].forEach(function (mode) {
        var r = 0;
        PROFILES.forEach(function (prof) {
          var rot = [];
          for (var i = 0; i < 12; i++) rot.push(prof[mode][(i - pc + 12) % 12]);
          r += pearson(chroma, rot);
        });
        results.push({ pc: pc, mode: mode, r: r / PROFILES.length });
      });
    }
    // bass hint: a strong root in the low end nudges the tonic (helps major vs. relative minor)
    var bt = 0, i;
    for (i = 0; i < 12; i++) bt += sp.bassChroma[i];
    if (bt > 0) results.forEach(function (k) { k.r += 0.12 * (sp.bassChroma[k.pc] / bt); });
    var st = 0;
    for (i = 0; i < 12; i++) st += sp.startChroma[i];
    if (st > 0) results.forEach(function (k) { k.r += 0.1 * (sp.startChroma[k.pc] / st); });
    results.sort(function (a, b) { return b.r - a.r; });
    var best = results[0], next = results[1];
    // relative major/minor share every note; flag when the call between them is close
    var relPc = best.mode === 'minor' ? (best.pc + 3) % 12 : (best.pc + 9) % 12;
    var relMode = best.mode === 'minor' ? 'major' : 'minor';
    var rel = results.filter(function (k) { return k.pc === relPc && k.mode === relMode; })[0];
    var relativeClose = !!rel && results[1] === rel && best.r - rel.r < 0.3;
    var margin = best.r - next.r;
    // confidence blends how clear the winner is with how tonal the track is at all
    var tonal = clamp((best.r - 0.45) / 0.4, 0, 1);
    var conf = clamp(0.55 * tonal + 0.45 * clamp(margin / 0.12, 0, 1), 0, 1);
    if (total === 0) conf = 0;
    var cands = results.slice(0, 3).map(function (k) {
      return { name: keyName(k.pc, k.mode), tonic: NOTE_NAMES[k.pc], pc: k.pc, mode: k.mode, camelot: camelot(k.pc, k.mode), fit: round2(k.r) };
    });
    var maxC = Math.max.apply(null, chroma) || 1;
    return {
      tonic: NOTE_NAMES[best.pc],
      pc: best.pc,
      mode: best.mode,
      name: keyName(best.pc, best.mode),
      camelot: camelot(best.pc, best.mode),
      confidence: round2(conf),
      confidenceLabel: label3(conf),
      candidates: cands,
      relative: rel ? { name: keyName(rel.pc, rel.mode), camelot: camelot(rel.pc, rel.mode), close: relativeClose } : null,
      tuningCents: sp.tuningCents,
      chroma: chroma.map(function (v) { return round2(v / maxC); })
    };
  }

  // ---------- feel ----------
  function bandLevels(sp) {
    var bands = { low: [20, 250], mid: [250, 4000], high: [4000, 11000] };
    var out = {}, best = -Infinity, name;
    for (name in bands) {
      var lo = bands[name][0], hi = Math.min(bands[name][1], sp.binHz * (sp.avgPow.length - 1));
      var e = 0;
      for (var k = 1; k < sp.avgPow.length; k++) {
        var f = k * sp.binHz;
        if (f >= lo && f < hi) e += sp.avgPow[k];
      }
      var octaves = Math.log(hi / lo) / Math.LN2;
      var lvl = 10 * Math.log(e / octaves + 1e-20) / Math.LN10; // energy per octave, dB
      out[name] = { rangeHz: [lo, Math.round(hi)], perOctaveDb: lvl };
      if (lvl > best) best = lvl;
    }
    for (name in out) {
      var rel = out[name].perOctaveDb - best;
      out[name].relativeDb = round1(rel);
      out[name].fill = round2(clamp(1 + rel / 30, 0, 1));
      out[name].label = rel > -8 ? 'full' : rel > -20 ? 'some' : 'light';
      delete out[name].perOctaveDb;
    }
    var open = Object.keys(out).sort(function (a, b) { return out[a].relativeDb - out[b].relativeDb; })[0];
    return { bands: out, mostRoom: out[open].label === 'full' ? null : open };
  }

  function countOnsets(env, fps) {
    // adaptive peak picking: a peak above the local mean plus a margin, at most one per 50 ms
    var w = Math.round(fps * 0.15), gap = Math.round(fps * 0.05), count = 0, last = -1e9;
    for (var i = 1; i < env.length - 1; i++) {
      if (env[i] <= env[i - 1] || env[i] < env[i + 1]) continue;
      var s = 0, c = 0;
      for (var j = Math.max(0, i - w); j < Math.min(env.length, i + w + 1); j++) { s += env[j]; c++; }
      if (env[i] > s / c + 0.06 && env[i] > 0.08 && i - last >= gap) { count++; last = i; }
    }
    return count;
  }

  function estimateFeel(x, sr, tempo, sp) {
    var dur = x.length / sr;
    var onsets = countOnsets(tempo.onsetEnv, tempo.fps);
    var beats = (dur * tempo.bpm) / 60;
    var perBeat = beats > 0 ? onsets / beats : 0;
    var busyLabel = perBeat < 1 ? 'sparse' : perBeat < 2 ? 'steady' : perBeat < 3 ? 'busy' : 'dense';
    var c = sp.centroidHz;
    var bright = clamp(Math.log(c / 500) / Math.log(5000 / 500), 0, 1);
    var brightLabel = bright < 0.2 ? 'dark' : bright < 0.4 ? 'warm' : bright < 0.6 ? 'balanced' : bright < 0.8 ? 'bright' : 'crisp';
    var peak = 0, sum = 0;
    for (var i = 0; i < x.length; i++) { var a = Math.abs(x[i]); if (a > peak) peak = a; sum += x[i] * x[i]; }
    var rms = Math.sqrt(sum / Math.max(1, x.length));
    var bl = bandLevels(sp);
    return {
      brightness: { score: round2(bright), centroidHz: Math.round(c), label: brightLabel },
      busyness: { onsetsPerBeat: round2(perBeat), score: round2(clamp(perBeat / 4, 0, 1)), label: busyLabel },
      bands: bl.bands,
      mostRoom: bl.mostRoom,
      rmsDb: round1(20 * Math.log(rms + 1e-12) / Math.LN10),
      peakDb: round1(20 * Math.log(peak + 1e-12) / Math.LN10)
    };
  }

  // ---------- public ----------
  function analyze(mono, sr, opts) {
    opts = opts || {};
    var maxSec = opts.maxSeconds || 480;
    var x = mono.length > maxSec * sr ? mono.subarray(0, maxSec * sr) : mono;
    var tempo = estimateTempo(x, sr, opts);
    var sp = spectralPass(x, sr);
    var key = estimateKey(sp);
    var feel = estimateFeel(x, sr, tempo, sp);
    delete tempo.onsetEnv; delete tempo.fps;
    return {
      kind: 'crate-alchemist-reference',
      version: 1,
      durationSec: round2(mono.length / sr),
      analyzedSec: round2(x.length / sr),
      tempo: tempo,
      key: key,
      feel: feel
    };
  }

  // feel only, for short sample loops in a crate: brightness, busyness, bands
  function feelOnly(mono, sr, bpm) {
    var o = onsetEnvelope(mono, sr);
    var sp = spectralPass(mono, sr);
    var f = estimateFeel(mono, sr, { onsetEnv: o.env, fps: o.fps, bpm: bpm || 120 }, sp);
    // a held note or pad has almost no attacks; don't let rescaled noise read as busy
    if (o.rawPeak < 2) f.busyness = { onsetsPerBeat: 0, score: 0, label: 'sparse' };
    return f;
  }

  function round1(v) { return Math.round(v * 10) / 10; }
  function round2(v) { return Math.round(v * 100) / 100; }
  function round3(v) { return Math.round(v * 1000) / 1000; }
  function label3(c) { return c >= 0.66 ? 'high' : c >= 0.33 ? 'medium' : 'low'; }

  return { analyze: analyze, feelOnly: feelOnly, allKeys: allKeys, camelot: camelot, keyName: keyName, NOTE_NAMES: NOTE_NAMES };
})();
if (typeof module !== 'undefined') module.exports = TrackReaderCore;
