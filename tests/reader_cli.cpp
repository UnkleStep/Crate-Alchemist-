// Prints the Track Reader profile of a WAV as JSON, the way the web app
// reads a dropped bounce (mono, 22.05 kHz, first 8 minutes).
#include <cstdio>
#include "Wav.h"
#include "crate/TrackReader.h"

int main(int argc, char** argv) {
    if (argc < 2) { std::fprintf(stderr, "usage: reader_cli file.wav [...]\n"); return 2; }
    for (int i = 1; i < argc; i++) {
        WavData w = readWav(argv[i]);
        auto mono = crate::toAnalysisMono(w.channels, w.sampleRate, 480);
        crate::Profile p = crate::analyzeTrack(mono.data(), mono.size(), crate::kAnalysisRate);
        std::printf("%s\t%s\n", argv[i], p.toJson().dump().c_str());
    }
    return 0;
}
