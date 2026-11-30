// Track Reader: tempo, key and feel from a mono signal.
// A line-for-line port of the web app's TrackReaderCore (track-core.js), so
// the plugin hears a track the same way the browser does.
#pragma once
#include <string>
#include <vector>

#include "crate/Json.h"

namespace crate {

struct TempoResult {
    double bpm = 0, raw = 0, confidence = 0, beatOffsetSec = 0;
    std::string confidenceLabel;
    std::vector<double> alternatives;
};

struct KeyCandidate { int pc = 0; std::string mode; double fit = 0; };

struct KeyResult {
    int pc = 0;
    std::string mode = "major";   // "major" | "minor"
    double confidence = 0;
    std::string confidenceLabel;
    std::vector<KeyCandidate> candidates;
    bool hasRelative = false, relativeClose = false;
    int relativePc = 0; std::string relativeMode;
    int tuningCents = 0;
    std::vector<double> chroma;   // 12 values, max = 1
};

struct Band { double relativeDb = 0, fill = 0; std::string label; };

struct FeelResult {
    double brightness = 0;        // 0..1
    double centroidHz = 0;
    std::string brightnessLabel;  // dark warm balanced bright crisp
    double onsetsPerBeat = 0;
    double busyness = 0;          // 0..1
    std::string busynessLabel;    // sparse steady busy dense
    Band low, mid, high;
    std::string mostRoom;         // "", "low", "mid", "high"
    double rmsDb = 0, peakDb = 0;
};

struct Profile {
    double durationSec = 0, analyzedSec = 0;
    TempoResult tempo;
    KeyResult key;
    FeelResult feel;
    Json toJson() const;
    static Profile fromJson(const Json& j);   // reads the web app's reference profile
};

struct ReaderOptions {
    double minBpm = 60, maxBpm = 180, centerBpm = 105;
    double maxSeconds = 480;
};

// The analysis sample rate the web app uses (mono, 22.05 kHz).
constexpr double kAnalysisRate = 22050.0;

Profile analyzeTrack(const float* mono, size_t length, double sampleRate, const ReaderOptions& opts = {});
FeelResult feelOnly(const float* mono, size_t length, double sampleRate, double bpm);

// Mixdown + the web app's downsample to 22.05 kHz (cheap low-pass, then linear resample).
std::vector<float> toAnalysisMono(const std::vector<std::vector<float>>& channels, double sampleRate, double maxSeconds);

const char* noteNameFlat(int pc);   // the reader's names: C C# D Eb E F F# G Ab A Bb B
std::string camelot(int pc, const std::string& mode);

} // namespace crate
