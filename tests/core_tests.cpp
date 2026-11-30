// Core tests: the C++ port must rank a library exactly like the web app
// (fixtures exported from the web app's own test run), and the reader and
// renderer must behave on synthetic signals.
#include <cmath>
#include <cstdio>
#include <fstream>
#include <sstream>
#include <string>

#include "crate/Json.h"
#include "crate/Matcher.h"
#include "crate/Render.h"
#include "crate/TrackReader.h"

using namespace crate;

static int failures = 0, checks = 0;
#define CHECK(cond, ...)                                              \
    do {                                                              \
        ++checks;                                                     \
        if (!(cond)) { ++failures; std::printf("FAIL: " __VA_ARGS__); std::printf("\n"); } \
    } while (0)

static std::string readFile(const std::string& path) {
    std::ifstream f(path, std::ios::binary);
    std::stringstream ss; ss << f.rdbuf();
    return ss.str();
}

static void testMatcherAgainstWebApp(const std::string& dir) {
    Library lib = Library::fromIndexJson(readFile(dir + "/crate-index.json"));
    Json ex = Json::parse(readFile(dir + "/expected-listen.json"));
    CHECK(lib.samples.size() == 13, "index should hold 13 samples, got %zu", lib.samples.size());

    Project p;
    p.targetBpm = ex["project"]["targetBpm"].num();
    p.unifyKey = ex["project"]["unifyKey"].boolean();
    if (ex["project"]["manualKey"].boolean()) p.manualKey = parseKey(ex["project"]["projectKey"].str());

    Reference ref;
    ref.bpm = ex["reference"]["bpm"].num();
    ref.pc = int(ex["reference"]["pc"].num());
    ref.mode = ex["reference"]["mode"].str();
    ref.feel = Profile::fromJson(ex["reference"]["profile"]).feel;

    std::vector<Slot> slots = defaultSlots();
    const Json& exSlots = ex["slots"];
    for (size_t i = 0; i < exSlots.size(); i++) {
        slots[i].enabled = exSlots[i]["enabled"].boolean();
        slots[i].pickPath = exSlots[i]["pick"].str();
    }
    int compared = 0;
    for (size_t i = 0; i < exSlots.size(); i++) {
        auto ranked = rankForSlot(slots[i], p, ref, slots, lib);
        const Json& want = exSlots[i]["ranking"];
        CHECK(ranked.size() == want.size(), "%s: %zu candidates, web app has %zu", slots[i].key.c_str(), ranked.size(), want.size());
        for (size_t r = 0; r < ranked.size() && r < want.size(); r++) {
            const Match& m = ranked[r];
            const Json& w = want[r];
            std::string why, wantWhy;
            for (auto& s : m.why) why += s + "; ";
            for (size_t k = 0; k < w["why"].size(); k++) wantWhy += w["why"][k].str() + "; ";
            bool same = m.sample->relPath == w["relPath"].str() && m.score == int(w["score"].num()) && why == wantWhy && m.caution == w["caution"].str();
            CHECK(same, "%s #%zu: got %s %d [%s] {%s}, web app %s %d [%s] {%s}", slots[i].key.c_str(), r + 1,
                  m.sample->relPath.c_str(), m.score, why.c_str(), m.caution.c_str(),
                  w["relPath"].str().c_str(), int(w["score"].num()), wantWhy.c_str(), w["caution"].str().c_str());
            compared++;
        }
        if (!ranked.empty())
            std::printf("  %-7s top pick %-40s %3d  %s\n", slots[i].label.c_str(), ranked[0].sample->name.c_str(), ranked[0].score,
                        ranked[0].why.empty() ? "" : ranked[0].why[0].c_str());
    }
    std::printf("matcher: compared %d ranked picks with the web app\n", compared);
}

static void testKeys() {
    CHECK(camelot(9, "minor") == "8A", "A minor should be 8A");
    CHECK(camelot(0, "major") == "8B", "C major should be 8B");
    CHECK(camelotCompatible("A minor", "C major"), "relative keys are compatible");
    CHECK(camelotCompatible("A minor", "E minor"), "neighbours are compatible");
    CHECK(!camelotCompatible("A minor", "F# minor"), "A minor and F# minor are not neighbours");
    CHECK(semitonesToProjectKey("G minor", Key{2, "minor"}, true) == -5, "G minor to D minor, bass goes down 5");
    CHECK(semitonesToProjectKey("C major", Key{2, "minor"}, false) == 5, "C major into D minor aims at F major (+5), got %d",
          semitonesToProjectKey("C major", Key{2, "minor"}, false));
    CHECK(naturalBars(5.217, 92) == 2, "5.2 s at 92 bpm is 2 bars");
}

static double zeroCrossingHz(const std::vector<float>& x, double sr) {
    size_t a = x.size() / 4, b = 3 * x.size() / 4;
    int n = 0;
    for (size_t i = a + 1; i < b; i++) if (x[i - 1] < 0 && x[i] >= 0) n++;
    return n / (double(b - a) / sr);
}

static void testRender() {
    const double sr = 44100;
    std::vector<float> sine(size_t(sr * 2));
    for (size_t i = 0; i < sine.size(); i++) sine[i] = float(0.5 * std::sin(2 * 3.14159265358979 * 220 * i / sr));
    Channels in{sine};
    RenderRequest rq;
    rq.sampleBpm = 100; rq.targetBpm = 80; rq.semitones = 3; rq.tonal = true; rq.outRate = 48000;
    Channels out = renderPick(in, sr, rq, false);
    double wantLen = 2 * (100.0 / 80) * 48000;
    CHECK(std::fabs(double(out[0].size()) - wantLen) < 48000 * 0.01, "stretched length %zu, want %.0f", out[0].size(), wantLen);
    double hz = zeroCrossingHz(out[0], 48000), want = 220 * std::pow(2, 3 / 12.0);
    CHECK(std::fabs(hz - want) / want < 0.01, "re-pitched to %.1f Hz, want %.1f", hz, want);
    rq.bars = 2;
    out = renderPick(in, sr, rq, false);
    CHECK(out[0].size() == size_t(std::floor(2 * 4 * 60 / 80.0 * 48000 + 0.5)), "2 bars at 80 bpm is exactly %zu samples", out[0].size());
    rq.tonal = false; rq.semitones = 0; rq.bars = 0;
    out = renderPick(in, sr, rq, false);
    hz = zeroCrossingHz(out[0], 48000);
    CHECK(std::fabs(hz - 220) / 220 < 0.01, "WSOLA keeps pitch: %.1f Hz", hz);
}

static void testReaderSynthetic() {
    // 24 s at 22.05k: a C major triad held under a kick on every beat at 120 bpm
    const double sr = kAnalysisRate;
    std::vector<float> x(size_t(sr * 24), 0.0f);
    const double notes[] = {261.63, 329.63, 392.00, 130.81};
    for (size_t i = 0; i < x.size(); i++) {
        double t = i / sr, v = 0;
        for (double f : notes) v += 0.12 * std::sin(2 * 3.14159265358979 * f * t);
        double beatT = std::fmod(t, 0.5);
        v += 0.6 * std::exp(-beatT * 30) * std::sin(2 * 3.14159265358979 * 60 * beatT);
        x[i] = float(v);
    }
    Profile p = analyzeTrack(x.data(), x.size(), sr);
    CHECK(std::fabs(p.tempo.bpm - 120) < 1 || std::fabs(p.tempo.bpm - 60) < 1, "tempo %.1f, want 120", p.tempo.bpm);
    bool keyOk = (p.key.pc == 0 && p.key.mode == "major") || (p.key.pc == 9 && p.key.mode == "minor");
    CHECK(keyOk, "key %s %s, want C major (or A minor)", noteNameFlat(p.key.pc), p.key.mode.c_str());
    std::printf("reader (synthetic): %.1f bpm, %s %s, %s, %s\n", p.tempo.bpm, noteNameFlat(p.key.pc), p.key.mode.c_str(),
                p.feel.brightnessLabel.c_str(), p.feel.busynessLabel.c_str());
    Json round = Json::parse(p.toJson().dump());
    Profile q = Profile::fromJson(round);
    CHECK(q.tempo.bpm == p.tempo.bpm && q.key.pc == p.key.pc && q.feel.busynessLabel == p.feel.busynessLabel, "profile JSON round trip");
}

int main(int argc, char** argv) {
    std::string fixtures = argc > 1 ? argv[1] : "tests/fixtures";
    try {
        testKeys();
        testRender();
        testReaderSynthetic();
        testMatcherAgainstWebApp(fixtures);
    } catch (const std::exception& e) {
        std::printf("FAIL: exception %s\n", e.what());
        failures++;
    }
    std::printf("%d of %d checks passed\n", checks - failures, checks);
    return failures ? 1 : 0;
}
