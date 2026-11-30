// Plays the picks over your project, locked to the host's beat grid.
// Every pick loops from the host's bar 1, so a pick that comes in lands on
// the beat wherever the playhead is. ON/OFF and the faders only move gains,
// so nothing ever restarts.
#pragma once
#include <juce_audio_basics/juce_audio_basics.h>

#include <array>
#include <atomic>
#include <memory>

class AuditionEngine
{
public:
    static constexpr int numSlots = 5;

    void prepare (double sampleRate);

    // Message thread: swap in a freshly rendered loop for a slot (or nullptr to clear it).
    void setLoop (int slot, std::unique_ptr<juce::AudioBuffer<float>> loop);
    void setOn (int slot, bool on)        { slots[(size_t) slot].on.store (on); }
    void setVolume (int slot, float gain) { slots[(size_t) slot].volume.store (gain); }
    bool isOn (int slot) const            { return slots[(size_t) slot].on.load(); }
    float getVolume (int slot) const      { return slots[(size_t) slot].volume.load(); }

    // Audio thread: adds the picks into the buffer. Silent while the host is stopped.
    void process (juce::AudioBuffer<float>& buffer, bool playing, double ppqAtBlockStart, double bpm);

private:
    struct Slot
    {
        std::unique_ptr<juce::AudioBuffer<float>> loop;
        juce::SpinLock lock;
        std::atomic<bool> on { false };
        std::atomic<float> volume { 0.8f };
        float gain = 0.0f; // smoothed, audio thread only
    };
    std::array<Slot, numSlots> slots;
    double sampleRate = 44100.0;
    float rampCoeff = 0.01f;
};
