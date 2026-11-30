#include "Audition.h"

#include <cmath>

void AuditionEngine::prepare (double sr)
{
    sampleRate = sr;
    // about a 6 ms glide, so toggles don't click
    rampCoeff = 1.0f - std::exp (-1.0f / (float) (0.006 * sr));
}

void AuditionEngine::setLoop (int slot, std::unique_ptr<juce::AudioBuffer<float>> loop)
{
    auto& s = slots[(size_t) slot];
    {
        const juce::SpinLock::ScopedLockType sl (s.lock);
        std::swap (s.loop, loop);
    }
    // the old loop is freed here, on the message thread
}

void AuditionEngine::process (juce::AudioBuffer<float>& buffer, bool playing, double ppq, double bpm)
{
    const int n = buffer.getNumSamples();
    const int outCh = buffer.getNumChannels();
    if (n == 0 || outCh == 0)
        return;

    const double samplesPerBeat = bpm > 0 ? sampleRate * 60.0 / bpm : 0.0;
    const double startPos = playing && samplesPerBeat > 0 ? ppq * samplesPerBeat : 0.0;

    for (auto& s : slots)
    {
        const float target = playing && s.on.load() ? s.volume.load() : 0.0f;
        if (target == 0.0f && s.gain < 1.0e-5f)
        {
            s.gain = 0.0f;
            continue;
        }
        const juce::SpinLock::ScopedTryLockType sl (s.lock);
        if (! sl.isLocked() || s.loop == nullptr || s.loop->getNumSamples() == 0)
            continue;

        const auto& loop = *s.loop;
        const int len = loop.getNumSamples();
        const int loopCh = loop.getNumChannels();
        // where the host's playhead sits inside this pick's loop
        long long pos = (long long) std::floor (startPos);
        pos %= len;
        if (pos < 0)
            pos += len;

        float g = s.gain;
        for (int i = 0; i < n; ++i)
        {
            g += (target - g) * rampCoeff;
            const int idx = (int) pos;
            for (int c = 0; c < outCh; ++c)
                buffer.addSample (c, i, loop.getSample (juce::jmin (c, loopCh - 1), idx) * g);
            if (++pos >= len)
                pos = 0;
        }
        s.gain = g;
    }
}
