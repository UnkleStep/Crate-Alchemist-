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
        s.hasLoop.store (s.loop != nullptr && s.loop->getNumSamples() > 0);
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

    // ON/OFF and solo changes wait for the next beat or bar line. Find where
    // in this block that line falls (n = not in this block).
    const int q = quantize.load();
    int switchAt = 0;
    if (playing && q != now && samplesPerBeat > 0)
    {
        const double grid = q == bar ? 4.0 : 1.0;
        double next = std::ceil (ppq / grid - 1.0e-9) * grid;
        const double offset = (next - ppq) * samplesPerBeat;
        switchAt = offset < (double) n ? juce::jmax (0, (int) std::floor (offset)) : n;
    }

    bool changed = false;
    for (int k = 0; k < numSlots; ++k)
    {
        auto& s = slots[(size_t) k];
        const bool w = s.want.load(), so = s.solo.load();
        if (w != s.live || so != liveSolo[k])
            changed = true;
    }
    // the state that applies from switchAt on (and before it, the old one)
    const bool applyNow = changed && switchAt < n;
    bool anySoloOld = false, anySoloNew = false;
    for (int k = 0; k < numSlots; ++k)
    {
        auto& s = slots[(size_t) k];
        const bool hasLoop = s.hasLoop.load();
        anySoloOld = anySoloOld || (liveSolo[k] && hasLoop);
        anySoloNew = anySoloNew || (s.solo.load() && hasLoop);
    }

    for (int k = 0; k < numSlots; ++k)
    {
        auto& s = slots[(size_t) k];
        const bool newOn = s.want.load(), newSolo = s.solo.load();
        const bool oldAud = s.live && (! anySoloOld || liveSolo[k]);
        const bool newAud = newOn && (! anySoloNew || newSolo);
        const float vol = s.volume.load();
        const float t0 = playing && oldAud ? vol : 0.0f;
        const float t1 = playing && (applyNow ? newAud : oldAud) ? vol : 0.0f;
        const int cut = applyNow ? switchAt : n;
        if (applyNow)
        {
            s.live = newOn;
            liveSolo[k] = newSolo;
        }
        s.pending.store (s.live != newOn || liveSolo[k] != newSolo);
        s.audible.store (applyNow ? newAud : oldAud);

        const juce::SpinLock::ScopedTryLockType sl (s.lock);
        if (! sl.isLocked() || s.loop == nullptr || s.loop->getNumSamples() == 0)
        {
            s.phase.store (-1.0f);
            continue;
        }
        const auto& loop = *s.loop;
        const int len = loop.getNumSamples();
        const int loopCh = loop.getNumChannels();
        // where the host's playhead sits inside this pick's loop
        long long pos = (long long) std::floor (startPos);
        pos %= len;
        if (pos < 0)
            pos += len;
        s.phase.store (playing ? (float) pos / (float) len : -1.0f);

        if (t0 == 0.0f && t1 == 0.0f && s.gain < 1.0e-5f)
        {
            s.gain = 0.0f;
            continue;
        }
        // balance pan: the far side fades, the near side stays at full level
        const float p = s.pan.load();
        const float gl = outCh > 1 ? (p > 0.0f ? 1.0f - p : 1.0f) : 1.0f;
        const float gr = outCh > 1 ? (p < 0.0f ? 1.0f + p : 1.0f) : 1.0f;

        float g = s.gain;
        for (int i = 0; i < n; ++i)
        {
            const float target = i < cut ? t0 : t1;
            g += (target - g) * rampCoeff;
            const int idx = (int) pos;
            for (int c = 0; c < outCh; ++c)
                buffer.addSample (c, i, loop.getSample (juce::jmin (c, loopCh - 1), idx) * g * (c == 0 ? gl : c == 1 ? gr : 1.0f));
            if (++pos >= len)
                pos = 0;
        }
        s.gain = g;
    }
}
