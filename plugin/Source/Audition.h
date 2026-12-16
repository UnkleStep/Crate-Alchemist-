// Plays the picks over your project, locked to the host's beat grid.
// Every pick loops from the host's bar 1, so a pick that comes in lands on
// the beat wherever the playhead is. ON/OFF and solo wait for the next beat
// or bar (or happen now), and only move gains, so nothing ever restarts.
#pragma once
#include <juce_audio_basics/juce_audio_basics.h>

#include <array>
#include <atomic>
#include <memory>

class AuditionEngine
{
public:
    static constexpr int numSlots = 5;
    enum Quantize { now = 0, beat = 1, bar = 2 };

    void prepare (double sampleRate);

    // Message thread: swap in a freshly rendered loop for a slot (or nullptr to clear it).
    void setLoop (int slot, std::unique_ptr<juce::AudioBuffer<float>> loop);
    void setOn (int slot, bool on)        { slots[(size_t) slot].want.store (on); }
    void setSolo (int slot, bool on)      { slots[(size_t) slot].solo.store (on); }
    void setVolume (int slot, float gain) { slots[(size_t) slot].volume.store (gain); }
    void setPan (int slot, float pan)     { slots[(size_t) slot].pan.store (juce::jlimit (-1.0f, 1.0f, pan)); }
    void setQuantize (int q)              { quantize.store (juce::jlimit (0, 2, q)); }
    bool isOn (int slot) const            { return slots[(size_t) slot].want.load(); }
    bool isSolo (int slot) const          { return slots[(size_t) slot].solo.load(); }
    // true while an ON/OFF change waits for the next beat or bar
    bool isPending (int slot) const       { return slots[(size_t) slot].pending.load(); }
    // whether the slot is sounding (ON, and not silenced by another slot's solo)
    bool isAudible (int slot) const       { return slots[(size_t) slot].audible.load(); }
    float getVolume (int slot) const      { return slots[(size_t) slot].volume.load(); }
    float getPan (int slot) const         { return slots[(size_t) slot].pan.load(); }
    int getQuantize() const               { return quantize.load(); }
    // Where the playhead sits inside a slot's loop, 0..1 (or -1 when silent).
    float getPhase (int slot) const       { return slots[(size_t) slot].phase.load(); }

    // Audio thread: adds the picks into the buffer. Silent while the host is stopped.
    void process (juce::AudioBuffer<float>& buffer, bool playing, double ppqAtBlockStart, double bpm);

private:
    struct Slot
    {
        std::unique_ptr<juce::AudioBuffer<float>> loop;
        juce::SpinLock lock;
        std::atomic<bool> want { false }, solo { false }, pending { false }, audible { false }, hasLoop { false };
        std::atomic<float> volume { 0.8f }, pan { 0.0f }, phase { -1.0f };
        bool live = false;  // the ON state the audio thread has applied
        float gain = 0.0f;  // smoothed, audio thread only
    };
    std::array<Slot, numSlots> slots;
    std::atomic<int> quantize { beat };
    bool liveSolo[numSlots] {};
    double sampleRate = 44100.0;
    float rampCoeff = 0.01f;
};
