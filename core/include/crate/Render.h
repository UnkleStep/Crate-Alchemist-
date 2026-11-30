// Rendering a pick: tempo-match and re-pitch in one pass, then loop it to a
// whole number of bars. Same algorithms as the web app's export: WSOLA for
// drums (keeps transients), phase vocoder for tonal parts.
#pragma once
#include <vector>

namespace crate {

using Channels = std::vector<std::vector<float>>;

std::vector<float> resampleLinear(const std::vector<float>& in, double fromRate, double toRate);
std::vector<float> timeStretchWsola(const std::vector<float>& in, double alpha, int frameSize = 2048);
std::vector<float> timeStretchPV(const std::vector<float>& in, double alpha, int frameSize = 4096);

// alpha = sampleBpm / targetBpm (output length = alpha * input length).
std::vector<float> stretchAndShift(const std::vector<float>& in, double sampleRate, double alpha, int semitones, bool tonal);

struct RenderRequest {
    double sampleBpm = 120;     // the pick's effective tempo
    double targetBpm = 120;     // the host's tempo
    int semitones = 0;          // re-pitch (Bass and Keys only)
    bool tonal = true;          // false for drums
    double outRate = 44100;     // the host's sample rate, or 44100 for export
    int bars = 0;               // 0 = keep the stretched length
};

// Returns channels at outRate. With bars > 0 it is looped to exactly
// bars * 4 beats at targetBpm. fadeEnd adds the web app's 20 ms end fade
// (for exports); leave it off for seamless looping playback.
Channels renderPick(const Channels& in, double inRate, const RenderRequest& rq, bool fadeEnd);

Channels loopToLength(const Channels& in, double sampleRate, double targetSeconds, bool fadeEnd);

} // namespace crate
