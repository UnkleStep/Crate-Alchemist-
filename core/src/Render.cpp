#include <cstdint>
#include <cstddef>
#include "crate/Render.h"

#include <algorithm>
#include <cmath>

namespace crate {
namespace {

constexpr double PI = 3.14159265358979323846;
double jsRound(double v) { return std::floor(v + 0.5); }

std::vector<float> hannSym(int N) {
    std::vector<float> w(N);
    for (int i = 0; i < N; i++) w[i] = float(0.5 - 0.5 * std::cos((2 * PI * i) / (N - 1)));
    return w;
}

void fft(std::vector<float>& re, std::vector<float>& im) {
    int n = int(re.size());
    for (int i = 1, j = 0; i < n; i++) {
        int bit = n >> 1;
        for (; j & bit; bit >>= 1) j ^= bit;
        j ^= bit;
        if (i < j) { std::swap(re[i], re[j]); std::swap(im[i], im[j]); }
    }
    for (int len = 2; len <= n; len <<= 1) {
        double ang = (-2 * PI) / len, wr = std::cos(ang), wi = std::sin(ang);
        for (int i = 0; i < n; i += len) {
            double cr = 1, ci = 0;
            for (int j = 0; j < len / 2; j++) {
                double ur = re[i + j], ui = im[i + j];
                double vr = re[i + j + len / 2] * cr - im[i + j + len / 2] * ci;
                double vi = re[i + j + len / 2] * ci + im[i + j + len / 2] * cr;
                re[i + j] = float(ur + vr); im[i + j] = float(ui + vi);
                re[i + j + len / 2] = float(ur - vr); im[i + j + len / 2] = float(ui - vi);
                double nr = cr * wr - ci * wi, ni = cr * wi + ci * wr;
                cr = nr; ci = ni;
            }
        }
    }
}

void ifft(std::vector<float>& re, std::vector<float>& im) {
    size_t n = re.size();
    for (size_t i = 0; i < n; i++) im[i] = -im[i];
    fft(re, im);
    for (size_t i = 0; i < n; i++) { re[i] /= float(n); im[i] = -im[i] / float(n); }
}

} // namespace

std::vector<float> resampleLinear(const std::vector<float>& in, double fromRate, double toRate) {
    if (fromRate == toRate) return in;
    double ratio = toRate / fromRate;
    size_t outLen = size_t(jsRound(double(in.size()) * ratio));
    std::vector<float> out(outLen);
    size_t n = in.size();
    for (size_t i = 0; i < outLen; i++) {
        double src = double(i) / ratio;
        size_t i0 = size_t(std::floor(src));
        size_t i1 = n ? std::min(i0 + 1, n - 1) : 0;
        double frac = src - double(i0);
        double a = i0 < n ? in[i0] : 0.0, b = i1 < n ? in[i1] : 0.0;
        out[i] = float(a * (1 - frac) + b * frac);
    }
    return out;
}

std::vector<float> timeStretchWsola(const std::vector<float>& x, double alpha, int frameSize) {
    if (std::fabs(alpha - 1) < 0.005) return x;
    int synthesisHop = frameSize / 4;
    double analysisHopIdeal = synthesisHop / alpha;
    int searchWindow = synthesisHop / 2;
    int overlapLen = frameSize - synthesisHop;
    auto win = hannSym(frameSize);
    size_t targetLen = std::max<size_t>(1, size_t(std::floor(double(x.size()) * alpha)));
    size_t outLen = targetLen + size_t(frameSize);
    std::vector<float> out(outLen, 0.0f), weight(outLen, 0.0f), frame(frameSize), prev(frameSize);
    bool havePrev = false;
    double nominalPos = 0;
    size_t outPos = 0;
    long len = long(x.size());
    while (nominalPos < double(len - frameSize) && outPos + size_t(frameSize) < outLen) {
        long nominalInt = long(jsRound(nominalPos));
        long bestOffset = nominalInt;
        double tailEnergy = 0;
        if (havePrev) for (int i = 0; i < overlapLen; i++) tailEnergy += double(prev[synthesisHop + i]) * prev[synthesisHop + i];
        if (havePrev && tailEnergy > overlapLen * 1e-6) {
            double bestScore = -1e300;
            long lo = std::max(0L, nominalInt - searchWindow), hi = std::min(len - frameSize, nominalInt + searchWindow);
            for (long cand = lo; cand <= hi; cand++) {
                double dot = 0, ce = 0;
                for (int i = 0; i < overlapLen; i++) { double s = x[size_t(cand + i)]; dot += s * prev[synthesisHop + i]; ce += s * s; }
                double score = dot / std::sqrt(ce * tailEnergy + 1e-9) - 1e-7 * std::fabs(double(cand - nominalInt));
                if (score > bestScore) { bestScore = score; bestOffset = cand; }
            }
        }
        for (int i = 0; i < frameSize; i++) {
            long idx = bestOffset + i;
            frame[i] = (idx >= 0 && idx < len ? x[size_t(idx)] : 0.0f) * win[i];
        }
        for (int i = 0; i < frameSize; i++)
            if (outPos + i < outLen) { out[outPos + i] += frame[i]; weight[outPos + i] += win[i]; }
        prev = frame; havePrev = true;
        outPos += size_t(synthesisHop);
        nominalPos += analysisHopIdeal;
    }
    for (size_t i = 0; i < outLen; i++) out[i] = weight[i] > 1e-6f ? out[i] / weight[i] : 0.0f;
    out.resize(targetLen);
    return out;
}

std::vector<float> timeStretchPV(const std::vector<float>& x, double alpha, int frameSize) {
    if (std::fabs(alpha - 1) < 0.002) return x;
    int hopS = frameSize / 4;
    double hopA = hopS / alpha;
    auto win = hannSym(frameSize);
    size_t targetLen = std::max<size_t>(1, size_t(std::floor(double(x.size()) * alpha)));
    size_t outLen = targetLen + size_t(frameSize);
    std::vector<float> out(outLen, 0.0f), norm(outLen, 0.0f);
    int half = frameSize / 2;
    std::vector<float> prevPhase(half + 1, 0.0f), accPhase(half + 1, 0.0f), expect(half + 1), mag(half + 1);
    const double twoPi = 2 * PI;
    for (int k = 0; k <= half; k++) expect[k] = float((twoPi * k * hopA) / frameSize);
    std::vector<float> re(frameSize), im(frameSize), sre(frameSize), sim(frameSize);
    size_t outPos = 0;
    int frameIdx = 0;
    while (outPos + size_t(frameSize) < outLen) {
        size_t aPos = size_t(jsRound(frameIdx * hopA));
        if (aPos + size_t(frameSize) > x.size()) break;
        for (int i = 0; i < frameSize; i++) { re[i] = x[aPos + i] * win[i]; im[i] = 0; }
        fft(re, im);
        for (int k = 0; k <= half; k++) {
            mag[k] = float(std::hypot(re[k], im[k]));
            double phase = std::atan2(im[k], re[k]);
            if (frameIdx == 0) accPhase[k] = float(phase);
            else {
                double delta = phase - prevPhase[k] - expect[k];
                delta -= twoPi * jsRound(delta / twoPi);
                double trueOmega = (twoPi * k) / frameSize + delta / hopA;
                accPhase[k] = float(accPhase[k] + trueOmega * hopS);
            }
            prevPhase[k] = float(phase);
        }
        std::fill(sre.begin(), sre.end(), 0.0f);
        std::fill(sim.begin(), sim.end(), 0.0f);
        for (int k = 0; k <= half; k++) {
            sre[k] = float(mag[k] * std::cos(accPhase[k]));
            sim[k] = float(mag[k] * std::sin(accPhase[k]));
            if (k > 0 && k < half) { sre[frameSize - k] = sre[k]; sim[frameSize - k] = -sim[k]; }
        }
        ifft(sre, sim);
        for (int i = 0; i < frameSize; i++)
            if (outPos + i < outLen) { out[outPos + i] += sre[i] * win[i]; norm[outPos + i] += win[i] * win[i]; }
        outPos += size_t(hopS);
        frameIdx++;
    }
    for (size_t i = 0; i < outLen; i++) out[i] = norm[i] > 1e-6f ? out[i] / norm[i] : 0.0f;
    out.resize(targetLen);
    return out;
}

std::vector<float> stretchAndShift(const std::vector<float>& in, double sampleRate, double alpha, int semitones, bool tonal) {
    double r = std::pow(2.0, semitones / 12.0);
    auto stretched = tonal ? timeStretchPV(in, alpha * r) : timeStretchWsola(in, alpha * r);
    if (std::fabs(r - 1) < 1e-6) return stretched;
    return resampleLinear(stretched, sampleRate * r, sampleRate);
}

Channels loopToLength(const Channels& in, double sampleRate, double targetSeconds, bool fadeEnd) {
    size_t targetLen = size_t(jsRound(targetSeconds * sampleRate));
    Channels out(in.size(), std::vector<float>(targetLen, 0.0f));
    if (in.empty() || in[0].empty()) return out;
    size_t crossfade = std::min(size_t(jsRound(0.015 * sampleRate)), in[0].size() / 4);
    for (size_t c = 0; c < in.size(); c++) {
        const auto& src = in[c];
        size_t pos = 0;
        while (pos < targetLen) {
            size_t chunk = std::min(src.size(), targetLen - pos);
            for (size_t i = 0; i < chunk; i++) {
                float v = src[i];
                if (pos > 0 && i < crossfade) v *= float(i) / float(crossfade);
                out[c][pos + i] += v;
            }
            pos += chunk;
        }
        if (fadeEnd) {
            size_t fl = std::min(size_t(jsRound(0.02 * sampleRate)), targetLen);
            for (size_t i = 0; i < fl; i++) out[c][targetLen - fl + i] *= float(fl - i) / float(fl);
        }
    }
    return out;
}

Channels renderPick(const Channels& in, double inRate, const RenderRequest& rq, bool fadeEnd) {
    double alpha = rq.sampleBpm / rq.targetBpm;
    Channels out;
    for (const auto& ch : in) {
        auto processed = stretchAndShift(ch, inRate, alpha, rq.semitones, rq.tonal);
        out.push_back(resampleLinear(processed, inRate, rq.outRate));
    }
    if (rq.bars > 0) out = loopToLength(out, rq.outRate, rq.bars * 4 * 60.0 / rq.targetBpm, fadeEnd);
    return out;
}

} // namespace crate
