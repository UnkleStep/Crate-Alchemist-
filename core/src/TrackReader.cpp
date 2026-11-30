// Port of track-core.js. Arrays that are Float32Array in the JS are float
// here and everything else is double, so results match the browser closely.
#include <cstdint>
#include <cstddef>
#include "crate/TrackReader.h"

#include <algorithm>
#include <cmath>
#include <functional>
#include <limits>

namespace crate {
namespace {

constexpr double PI = 3.14159265358979323846;
const char* NOTE_NAMES[12] = {"C", "C#", "D", "Eb", "E", "F", "F#", "G", "Ab", "A", "Bb", "B"};

struct KeyProfile { double major[12]; double minor[12]; };
const KeyProfile PROFILES[2] = {
    {{6.35, 2.23, 3.48, 2.33, 4.38, 4.09, 2.52, 5.19, 2.39, 3.66, 2.29, 2.88},
     {6.33, 2.68, 3.52, 5.38, 2.60, 3.53, 2.54, 4.75, 3.98, 2.69, 3.34, 3.17}},
    {{0.748, 0.060, 0.488, 0.082, 0.670, 0.460, 0.096, 0.715, 0.104, 0.366, 0.057, 0.400},
     {0.712, 0.084, 0.474, 0.618, 0.049, 0.460, 0.105, 0.747, 0.404, 0.067, 0.133, 0.330}},
};

double jsRound(double v) { return std::floor(v + 0.5); }
double round1(double v) { return jsRound(v * 10) / 10; }
double round2(double v) { return jsRound(v * 100) / 100; }
double round3(double v) { return jsRound(v * 1000) / 1000; }
double clampd(double v, double lo, double hi) { return v < lo ? lo : v > hi ? hi : v; }
std::string label3(double c) { return c >= 0.66 ? "high" : c >= 0.33 ? "medium" : "low"; }
double pow2Near(double x) { return std::pow(2.0, jsRound(std::log(x) / std::log(2.0))); }

std::vector<float> hann(int n) {
    std::vector<float> w(n);
    for (int i = 0; i < n; i++) w[i] = float(0.5 - 0.5 * std::cos((2 * PI * i) / n));
    return w;
}

struct FFT {
    int n;
    std::vector<uint32_t> rev;
    std::vector<double> cs, sn;
    explicit FFT(int size) : n(size), rev(size), cs(size / 2), sn(size / 2) {
        int levels = int(jsRound(std::log(double(n)) / std::log(2.0)));
        for (int i = 0; i < n; i++) {
            uint32_t r = 0, x = uint32_t(i);
            for (int b = 0; b < levels; b++) { r = (r << 1) | (x & 1); x >>= 1; }
            rev[i] = r;
        }
        for (int k = 0; k < n / 2; k++) { cs[k] = std::cos((2 * PI * k) / n); sn[k] = -std::sin((2 * PI * k) / n); }
    }
    void run(std::vector<double>& re, std::vector<double>& im) const {
        for (int i = 0; i < n; i++) {
            int j = int(rev[i]);
            if (j > i) { std::swap(re[i], re[j]); std::swap(im[i], im[j]); }
        }
        for (int size = 2; size <= n; size <<= 1) {
            int half = size >> 1, step = n / size;
            for (int i = 0; i < n; i += size) {
                for (int j = 0, k = 0; j < half; j++, k += step) {
                    int a = i + j, bb = a + half;
                    double tre = re[bb] * cs[k] - im[bb] * sn[k];
                    double tim = re[bb] * sn[k] + im[bb] * cs[k];
                    re[bb] = re[a] - tre; im[bb] = im[a] - tim;
                    re[a] += tre; im[a] += tim;
                }
            }
        }
    }
};

using FrameFn = std::function<void(const std::vector<float>& mag, int frame, double rms)>;

int stft(const float* x, size_t len, int n, int hop, const FrameFn& onFrame) {
    FFT fft(n);
    std::vector<float> win = hann(n);
    std::vector<double> re(n), im(n);
    std::vector<float> mag(n / 2 + 1);
    int frames = std::max(1, int(std::floor((double(len) - n) / hop)) + 1);
    for (int f = 0; f < frames; f++) {
        size_t off = size_t(f) * size_t(hop);
        double sum = 0;
        for (int i = 0; i < n; i++) {
            double v = off + i < len ? double(x[off + i]) : 0.0;
            sum += v * v;
            re[i] = v * win[i]; im[i] = 0;
        }
        fft.run(re, im);
        for (int k = 0; k <= n / 2; k++) mag[k] = float(std::sqrt(re[k] * re[k] + im[k] * im[k]));
        onFrame(mag, f, std::sqrt(sum / n));
    }
    return frames;
}

double median(std::vector<double> a) {
    if (a.empty()) return 0;
    std::sort(a.begin(), a.end());
    size_t m = a.size() >> 1;
    return a.size() % 2 ? a[m] : 0.5 * (a[m - 1] + a[m]);
}

double pearson(const double* a, const double* b, int n) {
    double ma = 0, mb = 0;
    for (int i = 0; i < n; i++) { ma += a[i]; mb += b[i]; }
    ma /= n; mb /= n;
    double num = 0, da = 0, db = 0;
    for (int i = 0; i < n; i++) { double x = a[i] - ma, y = b[i] - mb; num += x * y; da += x * x; db += y * y; }
    return (da != 0 && db != 0) ? num / std::sqrt(da * db) : 0;
}

// ---------- tempo ----------
struct Onsets { std::vector<float> env; double fps = 0; double rawPeak = 0; };

Onsets onsetEnvelope(const float* x, size_t len, double sr) {
    int n = int(pow2Near(sr * 0.046)), hop = n / 4;
    double fps = sr / hop;
    std::vector<float> prev, cur;
    bool havePrev = false;
    std::vector<double> env;
    int kMax = int(std::min(double(n / 2), std::floor((8000 / sr) * n)));
    stft(x, len, n, hop, [&](const std::vector<float>& mag, int, double) {
        cur.assign(size_t(std::max(kMax, 0)), 0.0f);
        for (int k = 1; k < kMax; k++) cur[k] = float(std::log(1 + 100 * double(mag[k])));
        double flux = 0;
        if (havePrev) for (int k = 1; k < kMax; k++) { double d = double(cur[k]) - double(prev[k]); if (d > 0) flux += d; }
        env.push_back(flux);
        prev.swap(cur);
        havePrev = true;
    });
    int w = std::max(1, int(jsRound(fps * 0.2)));
    size_t L = env.size();
    std::vector<float> out(L);
    std::vector<double> csum(L + 1, 0.0);
    for (size_t i = 0; i < L; i++) csum[i + 1] = csum[i] + env[i];
    double peak = 0;
    for (size_t i = 0; i < L; i++) {
        size_t lo = i >= size_t(w) ? i - size_t(w) : 0, hi = std::min(L, i + size_t(w) + 1);
        double v = env[i] - (csum[hi] - csum[lo]) / double(hi - lo);
        out[i] = v > 0 ? float(v) : 0.0f;
        if (out[i] > peak) peak = out[i];
    }
    if (peak > 0) for (size_t i = 0; i < L; i++) out[i] = float(double(out[i]) / peak);
    return {out, fps, peak};
}

double sampleAt(const std::vector<float>& env, double t) {
    double fi = std::floor(t);
    if (fi < 0 || fi + 1 >= double(env.size())) return 0;
    size_t i = size_t(fi);
    double f = t - fi;
    return double(env[i]) * (1 - f) + double(env[i + 1]) * f;
}

struct Comb { double score; double phase; };

Comb combScore(const std::vector<float>& env, double fps, double bpm) {
    double period = (60 * fps) / bpm, best = -1, bestPhase = 0;
    int phases = std::max(8, int(jsRound(period)));
    for (int p = 0; p < phases; p++) {
        double phase = (double(p) / phases) * period, s = 0;
        int c = 0;
        for (double t = phase; t < double(env.size()) - 1; t += period) { s += sampleAt(env, t); c++; }
        s = c ? s / c : 0;
        if (s > best) { best = s; bestPhase = phase; }
    }
    return {best, bestPhase};
}

double autocorr(const std::vector<float>& env, double lag) {
    long i0 = long(std::floor(lag));
    double f = lag - double(i0), s = 0;
    long n = long(env.size());
    for (long i = 0; i + i0 + 1 < n; i++) s += double(env[i]) * (double(env[i + i0]) * (1 - f) + double(env[i + i0 + 1]) * f);
    return s / double(n);
}

bool isMultiple(double a, double b) {
    double r = a > b ? a / b : b / a;
    return std::fabs(r - jsRound(r)) < 0.04 || std::fabs(r - 1.5) < 0.04;
}

TempoResult estimateTempo(const float* x, size_t len, double sr, const ReaderOptions& o, Onsets& outOnsets) {
    outOnsets = onsetEnvelope(x, len, sr);
    const auto& env = outOnsets.env;
    double fps = outOnsets.fps;
    double minBpm = o.minBpm, maxBpm = o.maxBpm, center = o.centerBpm;
    double zero = autocorr(env, 0);
    if (zero == 0) zero = 1;
    struct Cand { double bpm, raw, score; };
    std::vector<Cand> cands;
    for (double bpm = minBpm; bpm <= maxBpm + 1e-9; bpm += 0.5) {
        double lag = (60 * fps) / bpm;
        double s = autocorr(env, lag) + 0.5 * autocorr(env, 2 * lag) + 0.25 * autocorr(env, lag / 2);
        double prior = std::exp(-0.5 * std::pow(std::log(bpm / center) / std::log(2.0) / 1.0, 2));
        cands.push_back({bpm, s / zero, (s / zero) * (0.6 + 0.4 * prior)});
    }
    std::vector<Cand> coarse = cands;
    std::stable_sort(coarse.begin(), coarse.end(), [](const Cand& a, const Cand& b) { return b.score < a.score; });
    struct Ref { double bpm, comb, score; };
    std::vector<Ref> refined;
    std::vector<double> seen;
    for (size_t ci = 0; ci < coarse.size() && refined.size() < 4; ci++) {
        double c0 = coarse[ci].bpm;
        bool near = false;
        for (double b : seen) if (std::fabs(b - c0) < 3) { near = true; break; }
        if (near) continue;
        seen.push_back(c0);
        double bestB = c0, bestS = -1;
        for (double bpm = c0 - 1.5; bpm <= c0 + 1.5; bpm += 0.05) {
            double cs = combScore(env, fps, bpm).score;
            if (cs > bestS) { bestS = cs; bestB = bpm; }
        }
        double prior2 = std::exp(-0.5 * std::pow(std::log(bestB / center) / std::log(2.0) / 1.0, 2));
        refined.push_back({bestB, bestS, bestS * (0.6 + 0.4 * prior2) * (0.5 + coarse[ci].raw)});
    }
    std::stable_sort(refined.begin(), refined.end(), [](const Ref& a, const Ref& b) { return b.score < a.score; });
    const Ref& best = refined[0];
    double rawBpm = best.bpm;
    double rounded = jsRound(rawBpm);
    double bpmOut = std::fabs(rawBpm - rounded) <= 0.3 ? rounded : jsRound(rawBpm * 10) / 10;
    Comb grid = combScore(env, fps, bpmOut);

    std::vector<double> sample;
    for (double bpm = minBpm; bpm <= maxBpm; bpm += 3.7) sample.push_back(combScore(env, fps, bpm).score);
    double med = median(sample);
    if (med == 0) med = 1e-9;
    double ratio = grid.score / med;
    double conf = clampd((ratio - 1.15) / 1.0, 0, 1);
    if (refined.size() > 1 && refined[1].score > 0.92 * best.score && !isMultiple(refined[1].bpm, best.bpm)) conf *= 0.7;

    TempoResult t;
    t.bpm = bpmOut;
    t.raw = round2(rawBpm);
    t.confidence = round2(conf);
    t.confidenceLabel = label3(conf);
    if (bpmOut / 2 >= 50) t.alternatives.push_back(round1(bpmOut / 2));
    if (bpmOut * 2 <= 220) t.alternatives.push_back(round1(bpmOut * 2));
    t.beatOffsetSec = round3(grid.phase / fps);
    return t;
}

// ---------- key, tuning and spectrum ----------
struct Spectral {
    double chroma[12] = {}, bassChroma[12] = {}, startChroma[12] = {};
    int tuningCents = 0;
    std::vector<double> avgPow;
    double binHz = 0, centroidHz = 0;
};

Spectral spectralPass(const float* x, size_t len, double sr) {
    int n = int(pow2Near(sr * 0.186)), hop = n / 2;
    double binHz = sr / n;
    int kLo = std::max(2, int(std::floor(60 / binHz)));
    int kHi = std::min(n / 2 - 1, int(std::ceil(2200 / binHz)));
    struct Peak { double p, m; };
    std::vector<std::vector<Peak>> peaks;
    std::vector<double> frameRms;
    Spectral sp;
    sp.avgPow.assign(size_t(n / 2 + 1), 0.0);
    double centroidNum = 0, centroidDen = 0;
    std::vector<float> logMag(size_t(n / 2 + 1), 0.0f);
    stft(x, len, n, hop, [&](const std::vector<float>& mag, int, double rms) {
        frameRms.push_back(rms);
        double frameMax = 0;
        for (int k = 1; k <= n / 2; k++) {
            sp.avgPow[k] += double(mag[k]) * double(mag[k]);
            if (mag[k] > frameMax) frameMax = mag[k];
            logMag[k] = float(std::log(double(mag[k]) + 1e-12));
        }
        double num = 0, den = 0;
        for (int k = 1; k <= n / 2; k++) { num += k * binHz * double(mag[k]); den += mag[k]; }
        if (den > 0) { centroidNum += (num / den) * rms; centroidDen += rms; }
        std::vector<Peak> list;
        double floorV = frameMax * 0.01;
        for (int k = kLo; k <= kHi; k++) {
            double m = mag[k];
            if (m > floorV && m > mag[k - 1] && m >= mag[k + 1]) {
                double a = logMag[k - 1], b = logMag[k], c = logMag[k + 1];
                double denom = a - 2 * b + c, d = denom != 0 ? (0.5 * (a - c)) / denom : 0;
                if (d > 0.5 || d < -0.5) d = 0;
                double freq = (k + d) * binHz;
                list.push_back({69 + 12 * std::log(freq / 440) / std::log(2.0), m});
            }
        }
        for (size_t a1 = 0; a1 < list.size(); a1++) {
            for (size_t b1 = 0; b1 < a1; b1++) {
                double diff = list[a1].p - list[b1].p;
                if ((std::fabs(diff - 19.02) < 0.3 || std::fabs(diff - 27.86) < 0.3 || std::fabs(diff - 31.02) < 0.3) && list[b1].m >= list[a1].m * 0.7) {
                    list[a1].m *= 0.25;
                    break;
                }
            }
        }
        peaks.push_back(std::move(list));
    });

    double sx = 0, sy = 0;
    for (const auto& list : peaks)
        for (const auto& pk : list) {
            double ang = 2 * PI * (pk.p - jsRound(pk.p));
            sx += pk.m * std::cos(ang); sy += pk.m * std::sin(ang);
        }
    double tuning = (sx != 0 || sy != 0) ? std::atan2(sy, sx) / (2 * PI) : 0;

    double rmsMed = median(frameRms);
    size_t firstLoud = 0;
    while (firstLoud < frameRms.size() && frameRms[firstLoud] < rmsMed * 0.3) firstLoud++;
    size_t startEnd = firstLoud + size_t(jsRound((2.5 * sr) / hop));
    for (size_t f = 0; f < peaks.size(); f++) {
        if (frameRms[f] < rmsMed * 0.1) continue;
        bool atStart = f >= firstLoud && f < startEnd;
        double fr[12] = {}, total = 0;
        for (const auto& pk : peaks[f]) {
            double q = pk.p - tuning, nearest = jsRound(q), dev = std::fabs(q - nearest);
            if (dev > 0.35) continue;
            double w = std::sqrt(pk.m) * (1 - dev / 0.35);
            int pc = ((int(nearest) % 12) + 12) % 12;
            fr[pc] += w; total += w;
            if (nearest < 55) { sp.bassChroma[pc] += w; if (atStart) sp.startChroma[pc] += w; }
        }
        if (total > 0) for (int i = 0; i < 12; i++) sp.chroma[i] += fr[i] / total;
    }
    sp.tuningCents = int(jsRound(tuning * 100));
    sp.binHz = binHz;
    sp.centroidHz = centroidDen != 0 ? centroidNum / centroidDen : 0;
    return sp;
}

KeyResult estimateKey(const Spectral& sp) {
    double total = 0;
    for (double v : sp.chroma) total += v;
    struct R { int pc; std::string mode; double r; };
    std::vector<R> results;
    for (int pc = 0; pc < 12; pc++) {
        for (const char* mode : {"major", "minor"}) {
            double r = 0;
            for (const auto& prof : PROFILES) {
                const double* src = std::string(mode) == "major" ? prof.major : prof.minor;
                double rot[12];
                for (int i = 0; i < 12; i++) rot[i] = src[(i - pc + 12) % 12];
                r += pearson(sp.chroma, rot, 12);
            }
            results.push_back({pc, mode, r / 2});
        }
    }
    double bt = 0, st = 0;
    for (int i = 0; i < 12; i++) { bt += sp.bassChroma[i]; st += sp.startChroma[i]; }
    if (bt > 0) for (auto& k : results) k.r += 0.12 * (sp.bassChroma[k.pc] / bt);
    if (st > 0) for (auto& k : results) k.r += 0.1 * (sp.startChroma[k.pc] / st);
    std::stable_sort(results.begin(), results.end(), [](const R& a, const R& b) { return b.r < a.r; });
    const R& best = results[0];
    const R& next = results[1];
    int relPc = best.mode == "minor" ? (best.pc + 3) % 12 : (best.pc + 9) % 12;
    std::string relMode = best.mode == "minor" ? "major" : "minor";
    const R* rel = nullptr;
    for (const auto& k : results) if (k.pc == relPc && k.mode == relMode) { rel = &k; break; }
    bool relativeClose = rel && rel == &results[1] && best.r - rel->r < 0.3;
    double margin = best.r - next.r;
    double tonal = clampd((best.r - 0.45) / 0.4, 0, 1);
    double conf = clampd(0.55 * tonal + 0.45 * clampd(margin / 0.12, 0, 1), 0, 1);
    if (total == 0) conf = 0;

    KeyResult k;
    k.pc = best.pc;
    k.mode = best.mode;
    k.confidence = round2(conf);
    k.confidenceLabel = label3(conf);
    for (size_t i = 0; i < 3 && i < results.size(); i++) k.candidates.push_back({results[i].pc, results[i].mode, round2(results[i].r)});
    if (rel) { k.hasRelative = true; k.relativePc = rel->pc; k.relativeMode = rel->mode; k.relativeClose = relativeClose; }
    k.tuningCents = sp.tuningCents;
    double maxC = 0;
    for (double v : sp.chroma) maxC = std::max(maxC, v);
    if (maxC == 0) maxC = 1;
    for (double v : sp.chroma) k.chroma.push_back(round2(v / maxC));
    return k;
}

// ---------- feel ----------
void bandLevels(const Spectral& sp, FeelResult& out) {
    struct B { const char* name; double lo, hi; Band* dst; double lvl; };
    B bands[3] = {{"low", 20, 250, &out.low, 0}, {"mid", 250, 4000, &out.mid, 0}, {"high", 4000, 11000, &out.high, 0}};
    double best = -std::numeric_limits<double>::infinity();
    size_t L = sp.avgPow.size();
    for (auto& b : bands) {
        double hi = std::min(b.hi, sp.binHz * double(L - 1));
        double e = 0;
        for (size_t k = 1; k < L; k++) { double f = double(k) * sp.binHz; if (f >= b.lo && f < hi) e += sp.avgPow[k]; }
        double octaves = std::log(hi / b.lo) / std::log(2.0);
        b.lvl = 10 * std::log(e / octaves + 1e-20) / std::log(10.0);
        if (b.lvl > best) best = b.lvl;
    }
    for (auto& b : bands) {
        double rel = b.lvl - best;
        b.dst->relativeDb = round1(rel);
        b.dst->fill = round2(clampd(1 + rel / 30, 0, 1));
        b.dst->label = rel > -8 ? "full" : rel > -20 ? "some" : "light";
    }
    // the quietest band (first wins a tie, as in the JS sort)
    const B* open = &bands[0];
    for (const auto& b : bands) if (b.dst->relativeDb < open->dst->relativeDb) open = &b;
    out.mostRoom = open->dst->label == "full" ? "" : open->name;
}

int countOnsets(const std::vector<float>& env, double fps) {
    long w = long(jsRound(fps * 0.15)), gap = long(jsRound(fps * 0.05));
    long count = 0, last = -1000000000L, n = long(env.size());
    for (long i = 1; i < n - 1; i++) {
        if (env[i] <= env[i - 1] || env[i] < env[i + 1]) continue;
        double s = 0; long c = 0;
        for (long j = std::max(0L, i - w); j < std::min(n, i + w + 1); j++) { s += env[j]; c++; }
        if (env[i] > s / c + 0.06 && env[i] > 0.08 && i - last >= gap) { count++; last = i; }
    }
    return int(count);
}

FeelResult estimateFeel(const float* x, size_t len, double sr, double bpm, const Onsets& on, const Spectral& sp) {
    FeelResult f;
    double dur = double(len) / sr;
    int onsets = countOnsets(on.env, on.fps);
    double beats = (dur * bpm) / 60;
    double perBeat = beats > 0 ? onsets / beats : 0;
    f.busynessLabel = perBeat < 1 ? "sparse" : perBeat < 2 ? "steady" : perBeat < 3 ? "busy" : "dense";
    double c = sp.centroidHz;
    double bright = clampd(std::log(c / 500) / std::log(5000.0 / 500), 0, 1);
    if (std::isnan(bright)) bright = 0;
    f.brightnessLabel = bright < 0.2 ? "dark" : bright < 0.4 ? "warm" : bright < 0.6 ? "balanced" : bright < 0.8 ? "bright" : "crisp";
    double peak = 0, sum = 0;
    for (size_t i = 0; i < len; i++) { double a = std::fabs(double(x[i])); if (a > peak) peak = a; sum += double(x[i]) * double(x[i]); }
    double rms = std::sqrt(sum / double(std::max<size_t>(1, len)));
    bandLevels(sp, f);
    f.brightness = round2(bright);
    f.centroidHz = jsRound(c);
    f.onsetsPerBeat = round2(perBeat);
    f.busyness = round2(clampd(perBeat / 4, 0, 1));
    f.rmsDb = round1(20 * std::log(rms + 1e-12) / std::log(10.0));
    f.peakDb = round1(20 * std::log(peak + 1e-12) / std::log(10.0));
    return f;
}

Json bandJson(const Band& b) {
    Json j = Json::object();
    j.set("relativeDb", b.relativeDb); j.set("fill", b.fill); j.set("label", b.label);
    return j;
}
Band bandFrom(const Json& j) { Band b; b.relativeDb = j["relativeDb"].num(); b.fill = j["fill"].num(); b.label = j["label"].str(); return b; }

} // namespace

const char* noteNameFlat(int pc) { return NOTE_NAMES[((pc % 12) + 12) % 12]; }

std::string camelot(int pc, const std::string& mode) {
    int majorPc = mode == "minor" ? (pc + 3) % 12 : pc;
    int num = (((majorPc * 7) % 12) + 7) % 12 + 1;
    return std::to_string(num) + (mode == "minor" ? "A" : "B");
}

Profile analyzeTrack(const float* mono, size_t length, double sr, const ReaderOptions& opts) {
    size_t cap = size_t(opts.maxSeconds * sr);
    size_t len = length > cap ? cap : length;
    Profile p;
    Onsets on;
    p.tempo = estimateTempo(mono, len, sr, opts, on);
    Spectral sp = spectralPass(mono, len, sr);
    p.key = estimateKey(sp);
    p.feel = estimateFeel(mono, len, sr, p.tempo.bpm, on, sp);
    p.durationSec = round2(double(length) / sr);
    p.analyzedSec = round2(double(len) / sr);
    return p;
}

FeelResult feelOnly(const float* mono, size_t length, double sr, double bpm) {
    Onsets on = onsetEnvelope(mono, length, sr);
    Spectral sp = spectralPass(mono, length, sr);
    FeelResult f = estimateFeel(mono, length, sr, bpm > 0 ? bpm : 120, on, sp);
    if (on.rawPeak < 2) { f.onsetsPerBeat = 0; f.busyness = 0; f.busynessLabel = "sparse"; }
    return f;
}

std::vector<float> toAnalysisMono(const std::vector<std::vector<float>>& channels, double sr, double maxSeconds) {
    if (channels.empty()) return {};
    size_t len = std::min(channels[0].size(), size_t(jsRound(maxSeconds * sr)));
    std::vector<float> mono(len, 0.0f);
    double nc = double(channels.size());
    for (const auto& ch : channels)
        for (size_t i = 0; i < len; i++) mono[i] = float(double(mono[i]) + double(ch[i]) / nc);
    if (sr >= 2 * kAnalysisRate - 1) {
        std::vector<float> half(len / 2);
        for (size_t i = 0; i < half.size(); i++) half[i] = float(0.5 * (double(mono[2 * i]) + double(mono[2 * i + 1])));
        mono.swap(half);
        sr = sr / 2;
    }
    if (sr == kAnalysisRate) return mono;
    double ratio = kAnalysisRate / sr;
    size_t outLen = size_t(jsRound(double(mono.size()) * ratio));
    std::vector<float> out(outLen);
    size_t n = mono.size();
    for (size_t i = 0; i < outLen; i++) {
        double srcPos = double(i) / ratio;
        size_t i0 = size_t(std::floor(srcPos));
        size_t i1 = n ? std::min(i0 + 1, n - 1) : 0;
        double frac = srcPos - double(i0);
        double a = i0 < n ? double(mono[i0]) : 0.0, b = i1 < n ? double(mono[i1]) : 0.0;
        out[i] = float(a * (1 - frac) + b * frac);
    }
    return out;
}

// ---------- JSON, in the web app's shape ----------
Json Profile::toJson() const {
    Json j = Json::object();
    j.set("kind", "crate-alchemist-reference");
    j.set("version", 1);
    j.set("durationSec", durationSec);
    j.set("analyzedSec", analyzedSec);
    Json t = Json::object();
    t.set("bpm", tempo.bpm); t.set("raw", tempo.raw); t.set("confidence", tempo.confidence);
    t.set("confidenceLabel", tempo.confidenceLabel);
    Json alts = Json::array(); for (double a : tempo.alternatives) alts.push(a);
    t.set("alternatives", alts); t.set("beatOffsetSec", tempo.beatOffsetSec);
    j.set("tempo", t);
    Json k = Json::object();
    k.set("tonic", noteNameFlat(key.pc)); k.set("pc", key.pc); k.set("mode", key.mode);
    k.set("name", std::string(noteNameFlat(key.pc)) + " " + key.mode);
    k.set("camelot", camelot(key.pc, key.mode));
    k.set("confidence", key.confidence); k.set("confidenceLabel", key.confidenceLabel);
    Json cands = Json::array();
    for (const auto& c : key.candidates) {
        Json cj = Json::object();
        cj.set("name", std::string(noteNameFlat(c.pc)) + " " + c.mode); cj.set("pc", c.pc); cj.set("mode", c.mode); cj.set("fit", c.fit);
        cands.push(cj);
    }
    k.set("candidates", cands);
    if (key.hasRelative) {
        Json r = Json::object();
        r.set("name", std::string(noteNameFlat(key.relativePc)) + " " + key.relativeMode);
        r.set("camelot", camelot(key.relativePc, key.relativeMode));
        r.set("close", key.relativeClose);
        k.set("relative", r);
    } else k.set("relative", nullptr);
    k.set("tuningCents", key.tuningCents);
    Json chroma = Json::array(); for (double v : key.chroma) chroma.push(v);
    k.set("chroma", chroma);
    j.set("key", k);
    Json f = Json::object();
    Json br = Json::object(); br.set("score", feel.brightness); br.set("centroidHz", feel.centroidHz); br.set("label", feel.brightnessLabel);
    Json bu = Json::object(); bu.set("onsetsPerBeat", feel.onsetsPerBeat); bu.set("score", feel.busyness); bu.set("label", feel.busynessLabel);
    Json bands = Json::object(); bands.set("low", bandJson(feel.low)); bands.set("mid", bandJson(feel.mid)); bands.set("high", bandJson(feel.high));
    f.set("brightness", br); f.set("busyness", bu); f.set("bands", bands);
    f.set("mostRoom", feel.mostRoom.empty() ? Json() : Json(feel.mostRoom));
    f.set("rmsDb", feel.rmsDb); f.set("peakDb", feel.peakDb);
    j.set("feel", f);
    return j;
}

Profile Profile::fromJson(const Json& j) {
    Profile p;
    p.durationSec = j["durationSec"].num();
    p.analyzedSec = j["analyzedSec"].num();
    const Json& t = j["tempo"];
    p.tempo.bpm = t["bpm"].num(); p.tempo.raw = t["raw"].num(); p.tempo.confidence = t["confidence"].num();
    p.tempo.confidenceLabel = t["confidenceLabel"].str(); p.tempo.beatOffsetSec = t["beatOffsetSec"].num();
    for (size_t i = 0; i < t["alternatives"].size(); i++) p.tempo.alternatives.push_back(t["alternatives"][i].num());
    const Json& k = j["key"];
    p.key.pc = int(k["pc"].num()); p.key.mode = k["mode"].str(); p.key.confidence = k["confidence"].num();
    p.key.confidenceLabel = k["confidenceLabel"].str(); p.key.tuningCents = int(k["tuningCents"].num());
    for (size_t i = 0; i < k["candidates"].size(); i++) {
        const Json& c = k["candidates"][i];
        p.key.candidates.push_back({int(c["pc"].num()), c["mode"].str(), c["fit"].num()});
    }
    for (size_t i = 0; i < k["chroma"].size(); i++) p.key.chroma.push_back(k["chroma"][i].num());
    const Json& f = j["feel"];
    p.feel.brightness = f["brightness"]["score"].num(); p.feel.centroidHz = f["brightness"]["centroidHz"].num();
    p.feel.brightnessLabel = f["brightness"]["label"].str();
    p.feel.onsetsPerBeat = f["busyness"]["onsetsPerBeat"].num(); p.feel.busyness = f["busyness"]["score"].num();
    p.feel.busynessLabel = f["busyness"]["label"].str();
    p.feel.low = bandFrom(f["bands"]["low"]); p.feel.mid = bandFrom(f["bands"]["mid"]); p.feel.high = bandFrom(f["bands"]["high"]);
    p.feel.mostRoom = f["mostRoom"].str();
    p.feel.rmsDb = f["rmsDb"].num(); p.feel.peakDb = f["peakDb"].num();
    return p;
}

} // namespace crate
