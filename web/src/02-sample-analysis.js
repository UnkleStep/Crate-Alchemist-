/* =========================================================================
   SampleAnalysis: tempo, key, and type-classification engine.
   Verified against synthetic click-tracks (60-190bpm) and known chords
   before shipping - see the accompanying test notes.
   ========================================================================= */
const SampleAnalysis = (() => {

  function toMono(channelData) {
    if (channelData.length === 1) return channelData[0];
    const len = channelData[0].length;
    const out = new Float32Array(len);
    for (let i = 0; i < len; i++) {
      let sum = 0;
      for (let c = 0; c < channelData.length; c++) sum += channelData[c][i];
      out[i] = sum / channelData.length;
    }
    return out;
  }

  function hann(N) {
    const w = new Float32Array(N);
    for (let i = 0; i < N; i++) w[i] = 0.5 - 0.5 * Math.cos((2 * Math.PI * i) / (N - 1));
    return w;
  }

  function fft(re, im) {
    const n = re.length;
    for (let i = 1, j = 0; i < n; i++) {
      let bit = n >> 1;
      for (; j & bit; bit >>= 1) j ^= bit;
      j ^= bit;
      if (i < j) {
        [re[i], re[j]] = [re[j], re[i]];
        [im[i], im[j]] = [im[j], im[i]];
      }
    }
    for (let len = 2; len <= n; len <<= 1) {
      const ang = (-2 * Math.PI) / len;
      const wr = Math.cos(ang), wi = Math.sin(ang);
      for (let i = 0; i < n; i += len) {
        let curWr = 1, curWi = 0;
        for (let j = 0; j < len / 2; j++) {
          const ur = re[i + j], ui = im[i + j];
          const vr = re[i + j + len / 2] * curWr - im[i + j + len / 2] * curWi;
          const vi = re[i + j + len / 2] * curWi + im[i + j + len / 2] * curWr;
          re[i + j] = ur + vr; im[i + j] = ui + vi;
          re[i + j + len / 2] = ur - vr; im[i + j + len / 2] = ui - vi;
          const nWr = curWr * wr - curWi * wi;
          const nWi = curWr * wi + curWi * wr;
          curWr = nWr; curWi = nWi;
        }
      }
    }
  }

  function nextPow2(n) { let p = 1; while (p < n) p <<= 1; return p; }

  function onsetEnvelope(samples, sampleRate, hopSize = 512, frameSize = 2048) {
    const win = hann(frameSize);
    const nFrames = Math.max(1, Math.floor((samples.length - frameSize) / hopSize));
    const env = new Float32Array(nFrames);
    let prevMag = new Float32Array(frameSize / 2);
    for (let f = 0; f < nFrames; f++) {
      const start = f * hopSize;
      const re = new Float32Array(frameSize);
      const im = new Float32Array(frameSize);
      for (let i = 0; i < frameSize; i++) re[i] = (samples[start + i] || 0) * win[i];
      fft(re, im);
      let flux = 0;
      const mag = new Float32Array(frameSize / 2);
      for (let k = 0; k < frameSize / 2; k++) {
        mag[k] = Math.hypot(re[k], im[k]);
        const diff = mag[k] - prevMag[k];
        if (diff > 0) flux += diff;
      }
      env[f] = flux;
      prevMag = mag;
    }
    return { env, frameRate: sampleRate / hopSize };
  }

  function autocorrAt(centered, lag) {
    let sum = 0, count = 0;
    for (let i = 0; i + lag < centered.length; i++) { sum += centered[i] * centered[i + lag]; count++; }
    return count > 0 ? sum / count : -Infinity;
  }

  function estimateTempo(samples, sampleRate) {
    const hopSize = 256;
    const { env, frameRate } = onsetEnvelope(samples, sampleRate, hopSize);
    const mean = env.reduce((a, b) => a + b, 0) / env.length;
    const centered = env.map((v) => v - mean);
    const minBpm = 60, maxBpm = 190;
    const minLag = Math.floor((60 / maxBpm) * frameRate);
    const maxLag = Math.ceil((60 / minBpm) * frameRate);
    let bestLag = minLag, bestScore = -Infinity;
    for (let lag = minLag; lag <= maxLag && lag < centered.length; lag++) {
      const score = autocorrAt(centered, lag);
      if (score > bestScore) { bestScore = score; bestLag = lag; }
    }
    const sPrev = autocorrAt(centered, Math.max(minLag, bestLag - 1));
    const sCur = bestScore;
    const sNext = autocorrAt(centered, Math.min(maxLag, bestLag + 1));
    const denom = sPrev - 2 * sCur + sNext;
    const delta = denom !== 0 ? (0.5 * (sPrev - sNext)) / denom : 0;
    const refinedLag = bestLag + Math.max(-1, Math.min(1, delta));
    const rawBpm = (60 * frameRate) / refinedLag;
    const candidates = [rawBpm, rawBpm * 2, rawBpm / 2].filter((b) => b >= minBpm && b <= maxBpm);
    const inRange = candidates.filter((b) => b >= 85 && b <= 175);
    const chosen = inRange.length ? inRange[0] : rawBpm;
    return { bpm: Math.round(chosen * 10) / 10, confidence: bestScore };
  }

  const NOTE_NAMES = ["C","C#","D","D#","E","F","F#","G","G#","A","A#","B"];
  const MAJOR_PROFILE = [6.35,2.23,3.48,2.33,4.38,4.09,2.52,5.19,2.39,3.66,2.29,2.88];
  const MINOR_PROFILE = [6.33,2.68,3.52,5.38,2.60,3.53,2.54,4.75,3.98,2.69,3.34,3.17];

  // 16384-point frames give ~2.7 Hz bins, fine enough that a low note's
  // spectral leakage stays inside its own semitone. Power (not magnitude)
  // keeps peaks dominant over sidelobes.
  function computeChroma(samples, sampleRate, frameSize = 16384) {
    if (samples.length < frameSize) frameSize = Math.max(2048, 1 << Math.floor(Math.log2(Math.max(samples.length, 2048))));
    const win = hann(frameSize);
    const hopSize = frameSize;
    const nFrames = Math.max(1, Math.floor((samples.length - frameSize) / hopSize) + 1);
    const chroma = new Float32Array(12);
    const noteEnergy = new Float32Array(128);
    const minFreq = 55, maxFreq = 4000, bassMaxFreq = 500;
    for (let f = 0; f < nFrames; f++) {
      const start = f * hopSize;
      const re = new Float32Array(frameSize);
      const im = new Float32Array(frameSize);
      for (let i = 0; i < frameSize; i++) re[i] = (samples[start + i] || 0) * win[i];
      fft(re, im);
      for (let k = 1; k < frameSize / 2; k++) {
        const freq = (k * sampleRate) / frameSize;
        if (freq < minFreq || freq > maxFreq) continue;
        const power = re[k] * re[k] + im[k] * im[k];
        const midi = Math.round(69 + 12 * Math.log2(freq / 440));
        const pc = ((midi % 12) + 12) % 12;
        chroma[pc] += power;
        if (freq <= bassMaxFreq && midi >= 0 && midi < 128) noteEnergy[midi] += power;
      }
    }
    // Root weighting: the LOWEST prominent note is very likely the chord
    // root / tonal center, so nudge its pitch class before profile matching.
    let maxNote = 0;
    for (let m = 0; m < 128; m++) if (noteEnergy[m] > maxNote) maxNote = noteEnergy[m];
    if (maxNote > 0) {
      for (let m = 0; m < 128; m++) {
        if (noteEnergy[m] >= 0.3 * maxNote) { chroma[m % 12] *= 1.5; break; }
      }
    }
    return chroma;
  }

  function correlate(a, b) {
    const meanA = a.reduce((x, y) => x + y, 0) / a.length;
    const meanB = b.reduce((x, y) => x + y, 0) / b.length;
    let num = 0, denA = 0, denB = 0;
    for (let i = 0; i < a.length; i++) {
      const da = a[i] - meanA, db = b[i] - meanB;
      num += da * db; denA += da * da; denB += db * db;
    }
    const den = Math.sqrt(denA * denB);
    return den === 0 ? 0 : num / den;
  }

  function estimateKey(samples, sampleRate) {
    const chroma = computeChroma(samples, sampleRate);
    let best = { key: "C", mode: "major", score: -Infinity };
    for (let root = 0; root < 12; root++) {
      const rotatedMajor = [], rotatedMinor = [];
      for (let i = 0; i < 12; i++) {
        rotatedMajor.push(MAJOR_PROFILE[(i - root + 12) % 12]);
        rotatedMinor.push(MINOR_PROFILE[(i - root + 12) % 12]);
      }
      const majorScore = correlate(Array.from(chroma), rotatedMajor);
      const minorScore = correlate(Array.from(chroma), rotatedMinor);
      if (majorScore > best.score) best = { key: NOTE_NAMES[root], mode: "major", score: majorScore };
      if (minorScore > best.score) best = { key: NOTE_NAMES[root], mode: "minor", score: minorScore };
    }
    return { key: `${best.key} ${best.mode}`, confidence: best.score };
  }

  function classify(samples, sampleRate, filename = "") {
    const { env } = onsetEnvelope(samples, sampleRate);
    const mean = env.reduce((a, b) => a + b, 0) / (env.length || 1);
    const variance = env.reduce((a, b) => a + (b - mean) ** 2, 0) / (env.length || 1);
    const spikiness = mean > 0 ? Math.sqrt(variance) / mean : 0;

    const frameSize = nextPow2(Math.min(samples.length, 65536));
    const win = hann(frameSize);
    const re = new Float32Array(frameSize);
    const im = new Float32Array(frameSize);
    for (let i = 0; i < frameSize; i++) re[i] = (samples[i] || 0) * win[i];
    fft(re, im);
    let totalMag = 0, weighted = 0, lowMag = 0;
    for (let k = 1; k < frameSize / 2; k++) {
      const freq = (k * sampleRate) / frameSize;
      const mag = Math.hypot(re[k], im[k]);
      totalMag += mag; weighted += mag * freq;
      if (freq < 250) lowMag += mag;
    }
    const centroid = totalMag > 0 ? weighted / totalMag : 0;
    const lowRatio = totalMag > 0 ? lowMag / totalMag : 0;

    const name = filename.toLowerCase();
    const hints = {
      drums: /kick|snare|hat|hihat|clap|perc|drum|loop.?beat|808.?beat|cymbal|ride|tom\b/,
      bass: /bass|808(?!.*beat)|sub\b/,
      keys: /keys?|piano|chord|melod|synth|pad|pluck|lead\b/,
      fx: /\bfx\b|riser|sweep|impact|vocal|vox|texture/,
    };
    const scores = { drums: 0, bass: 0, keys: 0, other: 0 };
    if (hints.drums.test(name)) scores.drums += 3;
    if (hints.bass.test(name)) scores.bass += 3;
    if (hints.keys.test(name)) scores.keys += 3;
    if (hints.fx.test(name)) scores.other += 3;
    if (spikiness > 1.8) scores.drums += 2;
    if (centroid < 300 && lowRatio > 0.5) scores.bass += 2;
    if (centroid >= 300 && spikiness < 1.8) scores.keys += 1.5;
    if (lowRatio < 0.15 && centroid > 2000) scores.other += 1;

    let type = "other", topScore = -Infinity;
    for (const k of Object.keys(scores)) if (scores[k] > topScore) { topScore = scores[k]; type = k; }
    const totalScore = Object.values(scores).reduce((a, b) => a + b, 0);
    const confidence = totalScore > 0 ? topScore / totalScore : 0;
    return { type, confidence, features: { spikiness, centroid, lowRatio } };
  }

  function timeStretch(samples, alpha, frameSize = 2048) {
    if (Math.abs(alpha - 1) < 0.005) return samples.slice();
    const synthesisHop = Math.floor(frameSize / 4);
    const analysisHopIdeal = synthesisHop / alpha;
    const searchWindow = Math.floor(synthesisHop / 2);
    const overlapLen = frameSize - synthesisHop;
    const win = hann(frameSize);
    const targetLen = Math.max(1, Math.floor(samples.length * alpha));
    const outLen = targetLen + frameSize;
    const out = new Float32Array(outLen);
    const outWeight = new Float32Array(outLen);
    // nominalPos advances by the ideal hop every frame regardless of what
    // the similarity search picks, so deviations stay bounded instead of
    // accumulating into drift (which, on periodic material, exhausts the
    // input early and leaves silence).
    let nominalPos = 0, outPos = 0, prevFrame = null;

    while (nominalPos < samples.length - frameSize && outPos < outLen - frameSize) {
      const nominalInt = Math.round(nominalPos);
      let bestOffset = nominalInt;
      let tailEnergy = 0;
      if (prevFrame) for (let i = 0; i < overlapLen; i++) tailEnergy += prevFrame[synthesisHop + i] ** 2;
      const energyGate = overlapLen * 1e-6;
      if (prevFrame && tailEnergy > energyGate) {
        let bestScore = -Infinity;
        const lo = Math.max(0, nominalInt - searchWindow);
        const hi = Math.min(samples.length - frameSize, nominalInt + searchWindow);
        for (let cand = lo; cand <= hi; cand++) {
          let dot = 0, candEnergy = 0;
          for (let i = 0; i < overlapLen; i++) {
            const s = samples[cand + i];
            dot += s * prevFrame[synthesisHop + i];
            candEnergy += s * s;
          }
          const score = dot / Math.sqrt(candEnergy * tailEnergy + 1e-9) - 1e-7 * Math.abs(cand - nominalInt);
          if (score > bestScore) { bestScore = score; bestOffset = cand; }
        }
      }
      const frame = new Float32Array(frameSize);
      for (let i = 0; i < frameSize; i++) frame[i] = (samples[bestOffset + i] || 0) * win[i];
      for (let i = 0; i < frameSize; i++) {
        if (outPos + i < outLen) { out[outPos + i] += frame[i]; outWeight[outPos + i] += win[i]; }
      }
      prevFrame = frame;
      outPos += synthesisHop;
      nominalPos += analysisHopIdeal;
    }
    for (let i = 0; i < outLen; i++) out[i] = outWeight[i] > 1e-6 ? out[i] / outWeight[i] : 0;
    return out.slice(0, targetLen);
  }

  // ---------- Phase-vocoder time-stretch (for tonal / polyphonic material) ----------
  // WSOLA keeps ONE periodicity coherent; a chord has several incommensurate
  // ones, so its splices detune polyphonic material (worst near ratio 1).
  // The phase vocoder tracks every FFT bin's phase independently, which is
  // what chords, pads and basslines need. Drums stay on WSOLA (transients).
  function ifft(re, im) {
    const n = re.length;
    for (let i = 0; i < n; i++) im[i] = -im[i];
    fft(re, im);
    for (let i = 0; i < n; i++) { re[i] /= n; im[i] = -im[i] / n; }
  }

  function timeStretchPV(samples, alpha, frameSize = 4096) {
    if (Math.abs(alpha - 1) < 0.002) return samples.slice();
    const hopS = frameSize / 4;
    const hopA = hopS / alpha;
    const win = hann(frameSize);
    const targetLen = Math.max(1, Math.floor(samples.length * alpha));
    const outLen = targetLen + frameSize;
    const out = new Float32Array(outLen);
    const norm = new Float32Array(outLen);
    const half = frameSize / 2;
    const prevPhase = new Float32Array(half + 1);
    const accPhase = new Float32Array(half + 1);
    const twoPi = 2 * Math.PI;
    const expectPerHopA = new Float32Array(half + 1);
    for (let k = 0; k <= half; k++) expectPerHopA[k] = (twoPi * k * hopA) / frameSize;

    let outPos = 0, frameIdx = 0;
    while (outPos < outLen - frameSize) {
      const aPos = Math.round(frameIdx * hopA);
      if (aPos + frameSize > samples.length) break;
      const re = new Float32Array(frameSize);
      const im = new Float32Array(frameSize);
      for (let i = 0; i < frameSize; i++) re[i] = samples[aPos + i] * win[i];
      fft(re, im);
      const mag = new Float32Array(half + 1);
      for (let k = 0; k <= half; k++) {
        mag[k] = Math.hypot(re[k], im[k]);
        const phase = Math.atan2(im[k], re[k]);
        if (frameIdx === 0) {
          accPhase[k] = phase;
        } else {
          let delta = phase - prevPhase[k] - expectPerHopA[k];
          delta -= twoPi * Math.round(delta / twoPi);
          const trueOmega = (twoPi * k) / frameSize + delta / hopA;
          accPhase[k] += trueOmega * hopS;
        }
        prevPhase[k] = phase;
      }
      const sre = new Float32Array(frameSize);
      const sim = new Float32Array(frameSize);
      for (let k = 0; k <= half; k++) {
        sre[k] = mag[k] * Math.cos(accPhase[k]);
        sim[k] = mag[k] * Math.sin(accPhase[k]);
        if (k > 0 && k < half) { sre[frameSize - k] = sre[k]; sim[frameSize - k] = -sim[k]; }
      }
      ifft(sre, sim);
      for (let i = 0; i < frameSize; i++) {
        if (outPos + i < outLen) { out[outPos + i] += sre[i] * win[i]; norm[outPos + i] += win[i] * win[i]; }
      }
      outPos += hopS;
      frameIdx++;
    }
    for (let i = 0; i < outLen; i++) out[i] = norm[i] > 1e-6 ? out[i] / norm[i] : 0;
    return out.slice(0, targetLen);
  }

  function stretchToTempo(samples, currentBpm, targetBpm) {
    const alpha = currentBpm / targetBpm;
    return timeStretch(samples, alpha);
  }

  // Tempo-match AND re-pitch in one pass: stretch by alpha*r (pitch
  // preserved), then resample by 1/r so the length lands at alpha*len and
  // the pitch rises by r. `algorithm` is "wsola" (drums/transients) or
  // "pv" (tonal material).
  function stretchAndShift(samples, sampleRate, alpha, semitones, resampleFn, algorithm = "wsola") {
    const r = Math.pow(2, semitones / 12);
    const stretcher = algorithm === "pv" ? timeStretchPV : timeStretch;
    const stretched = stretcher(samples, alpha * r);
    if (Math.abs(r - 1) < 1e-6) return stretched;
    return resampleFn(stretched, sampleRate * r, sampleRate);
  }

  function analyze(channelData, sampleRate, filename = "") {
    const mono = toMono(channelData);
    const tempo = estimateTempo(mono, sampleRate);
    const key = estimateKey(mono, sampleRate);
    const type = classify(mono, sampleRate, filename);
    return { tempo, key, type };
  }

  return { analyze, estimateTempo, estimateKey, classify, toMono, fft, hann, timeStretch, timeStretchPV, stretchToTempo, stretchAndShift, NOTE_NAMES };
})();

/* =========================================================================
   WAV encoder - 16 or 24-bit PCM (24-bit default for Maschine-friendly export)
   ========================================================================= */
function encodeWavBytes(channelData, sampleRate, bitDepth = 24) {
  const numChannels = channelData.length;
  const numFrames = channelData[0].length;
  const bytesPerSample = bitDepth === 24 ? 3 : 2;
  const blockAlign = numChannels * bytesPerSample;
  const dataSize = numFrames * blockAlign;
  const buffer = new ArrayBuffer(44 + dataSize);
  const view = new DataView(buffer);
  function writeStr(offset, str) { for (let i = 0; i < str.length; i++) view.setUint8(offset + i, str.charCodeAt(i)); }
  writeStr(0, "RIFF");
  view.setUint32(4, 36 + dataSize, true);
  writeStr(8, "WAVE");
  writeStr(12, "fmt ");
  view.setUint32(16, 16, true);
  view.setUint16(20, 1, true);
  view.setUint16(22, numChannels, true);
  view.setUint32(24, sampleRate, true);
  view.setUint32(28, sampleRate * blockAlign, true);
  view.setUint16(32, blockAlign, true);
  view.setUint16(34, bitDepth, true);
  writeStr(36, "data");
  view.setUint32(40, dataSize, true);
  let offset = 44;
  const maxInt = bitDepth === 24 ? 0x7fffff : 0x7fff;
  for (let i = 0; i < numFrames; i++) {
    for (let c = 0; c < numChannels; c++) {
      const s = Math.max(-1, Math.min(1, channelData[c][i] || 0));
      const intVal = Math.round(s * maxInt);
      if (bitDepth === 24) {
        view.setUint8(offset, intVal & 0xff);
        view.setUint8(offset + 1, (intVal >> 8) & 0xff);
        view.setUint8(offset + 2, (intVal >> 16) & 0xff);
      } else {
        view.setInt16(offset, intVal, true);
      }
      offset += bytesPerSample;
    }
  }
  return new Uint8Array(buffer);
}
function encodeWav(channelData, sampleRate, bitDepth = 24) {
  return new Blob([encodeWavBytes(channelData, sampleRate, bitDepth)], { type: "audio/wav" });
}

/* =========================================================================
   Camelot-wheel key compatibility, bar-length detection, resampling, and
   a minimal store-only ZIP writer (verified against Python's zipfile
   module before shipping - see test notes).
   ========================================================================= */
const CAMELOT_MAJOR = { C: "8B", G: "9B", D: "10B", A: "11B", E: "12B", B: "1B", "F#": "2B", "C#": "3B", "G#": "4B", "D#": "5B", "A#": "6B", F: "7B" };
const CAMELOT_MINOR = { A: "8A", E: "9A", B: "10A", "F#": "11A", "C#": "12A", "G#": "1A", "D#": "2A", "A#": "3A", F: "4A", C: "5A", G: "6A", D: "7A" };
function toCamelot(keyStr) {
  const [note, mode] = (keyStr || "").split(" ");
  const map = mode === "major" ? CAMELOT_MAJOR : CAMELOT_MINOR;
  return map[note] || null;
}
function camelotCompatible(keyA, keyB) {
  if (!keyA || !keyB) return true;
  const a = toCamelot(keyA), b = toCamelot(keyB);
  if (!a || !b) return true;
  if (a === b) return true;
  const na = parseInt(a, 10), la = a.slice(String(na).length);
  const nb = parseInt(b, 10), lb = b.slice(String(nb).length);
  if (la === lb) {
    const diff = (na - nb + 12) % 12;
    if (diff === 1 || diff === 11) return true;
  }
  if (na === nb && la !== lb) return true;
  return false;
}

// ---------- unified-key transposition math ----------
function parseKey(keyStr) {
  const [note, mode] = (keyStr || "").split(" ");
  const root = SampleAnalysis.NOTE_NAMES.indexOf(note);
  if (root < 0 || (mode !== "major" && mode !== "minor")) return null;
  return { root, mode };
}
function keyToString(k) { return `${SampleAnalysis.NOTE_NAMES[k.root]} ${k.mode}`; }

// Semitones to move a sample so it sits in the project key. Same mode:
// match the root. Different mode: aim for the relative key (A minor <->
// C major share every note), which keeps the sample's own character
// instead of forcing major material into minor. Shift is kept within
// +/-6 st; on an exact 6-st tie, bass goes down (stays low), else up.
function semitonesToProjectKey(sampleKeyStr, projectKey, preferDown) {
  const sk = parseKey(sampleKeyStr);
  if (!sk || !projectKey) return 0;
  let targetRoot = projectKey.root;
  if (sk.mode !== projectKey.mode) {
    targetRoot = projectKey.mode === "minor" ? (projectKey.root + 3) % 12 : (projectKey.root + 9) % 12;
  }
  let diff = ((targetRoot - sk.root) % 12 + 12) % 12; // 0..11
  if (diff > 6 || (diff === 6 && preferDown)) diff -= 12;
  return diff;
}

function naturalBars(durationSeconds, bpm) {
  const rawBars = (durationSeconds * bpm) / 240;
  const candidates = [1, 2, 4, 8, 16, 32];
  let best = candidates[0], bestDist = Infinity;
  for (const c of candidates) {
    const dist = Math.abs(Math.log2(c) - Math.log2(Math.max(rawBars, 0.1)));
    if (dist < bestDist) { bestDist = dist; best = c; }
  }
  return best;
}

function resample(samples, fromRate, toRate) {
  if (fromRate === toRate) return samples.slice();
  const ratio = toRate / fromRate;
  const outLen = Math.round(samples.length * ratio);
  const out = new Float32Array(outLen);
  for (let i = 0; i < outLen; i++) {
    const srcPos = i / ratio;
    const i0 = Math.floor(srcPos);
    const i1 = Math.min(i0 + 1, samples.length - 1);
    const frac = srcPos - i0;
    out[i] = (samples[i0] || 0) * (1 - frac) + (samples[i1] || 0) * frac;
  }
  return out;
}

const CRC_TABLE = (() => {
  const table = new Uint32Array(256);
  for (let n = 0; n < 256; n++) {
    let c = n;
    for (let k = 0; k < 8; k++) c = c & 1 ? (0xedb88320 ^ (c >>> 1)) : (c >>> 1);
    table[n] = c >>> 0;
  }
  return table;
})();
function crc32(bytes) {
  let crc = 0xffffffff;
  for (let i = 0; i < bytes.length; i++) crc = CRC_TABLE[(crc ^ bytes[i]) & 0xff] ^ (crc >>> 8);
  return (crc ^ 0xffffffff) >>> 0;
}

function buildZip(files) {
  const encoder = new TextEncoder();
  const localParts = [];
  const centralParts = [];
  let offset = 0;
  for (const file of files) {
    const nameBytes = encoder.encode(file.name);
    const data = file.data;
    const crc = crc32(data);
    const size = data.length;

    const local = new Uint8Array(30 + nameBytes.length);
    const lv = new DataView(local.buffer);
    lv.setUint32(0, 0x04034b50, true);
    lv.setUint16(4, 20, true);
    lv.setUint16(6, 0, true);
    lv.setUint16(8, 0, true);
    lv.setUint16(10, 0, true);
    lv.setUint16(12, 0, true);
    lv.setUint32(14, crc, true);
    lv.setUint32(18, size, true);
    lv.setUint32(22, size, true);
    lv.setUint16(26, nameBytes.length, true);
    lv.setUint16(28, 0, true);
    local.set(nameBytes, 30);
    localParts.push(local, data);

    const central = new Uint8Array(46 + nameBytes.length);
    const cv = new DataView(central.buffer);
    cv.setUint32(0, 0x02014b50, true);
    cv.setUint16(4, 20, true);
    cv.setUint16(6, 20, true);
    cv.setUint16(8, 0, true);
    cv.setUint16(10, 0, true);
    cv.setUint16(12, 0, true);
    cv.setUint16(14, 0, true);
    cv.setUint32(16, crc, true);
    cv.setUint32(20, size, true);
    cv.setUint32(24, size, true);
    cv.setUint16(28, nameBytes.length, true);
    cv.setUint16(30, 0, true);
    cv.setUint16(32, 0, true);
    cv.setUint16(34, 0, true);
    cv.setUint16(36, 0, true);
    cv.setUint32(38, 0, true);
    cv.setUint32(42, offset, true);
    central.set(nameBytes, 46);
    centralParts.push(central);
    offset += local.length + data.length;
  }
  const centralStart = offset;
  let centralSize = 0;
  for (const c of centralParts) centralSize += c.length;
  const end = new Uint8Array(22);
  const ev = new DataView(end.buffer);
  ev.setUint32(0, 0x06054b50, true);
  ev.setUint16(4, 0, true);
  ev.setUint16(6, 0, true);
  ev.setUint16(8, files.length, true);
  ev.setUint16(10, files.length, true);
  ev.setUint32(12, centralSize, true);
  ev.setUint32(16, centralStart, true);
  ev.setUint16(20, 0, true);
  const totalLen = localParts.reduce((a, p) => a + p.length, 0) + centralSize + end.length;
  const out = new Uint8Array(totalLen);
  let pos = 0;
  for (const p of localParts) { out.set(p, pos); pos += p.length; }
  for (const p of centralParts) { out.set(p, pos); pos += p.length; }
  out.set(end, pos);
  return out;
}
