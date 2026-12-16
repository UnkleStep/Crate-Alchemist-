// The plugin window: a transport strip (Listen, tempo, key, when switches
// land), then one card per slot. Each card has ON, solo, lock, its ranked
// picks, a waveform with the playhead, pan and volume knobs, Reroll, and a
// handle you drag into your DAW (or a Maschine pad) to drop the WAV.
#pragma once
#include <juce_audio_utils/juce_audio_utils.h>

#include "PluginProcessor.h"

class CrateEditor : public juce::AudioProcessorEditor,
                    private juce::ChangeListener,
                    private juce::Timer
{
public:
    explicit CrateEditor (CrateProcessor&);
    ~CrateEditor() override;

    void paint (juce::Graphics&) override;
    void resized() override;

private:
    // Knobs and buttons drawn in the rack's own style.
    struct Look : juce::LookAndFeel_V4
    {
        Look();
        void drawRotarySlider (juce::Graphics&, int x, int y, int w, int h, float pos, float start, float end, juce::Slider&) override;
        void drawButtonBackground (juce::Graphics&, juce::Button&, const juce::Colour&, bool over, bool down) override;
    };

    // Drag this out of the plugin to drop the pick's WAV.
    class DragHandle : public juce::Component
    {
    public:
        DragHandle (CrateProcessor& p, int slot) : proc (p), index (slot) { setMouseCursor (juce::MouseCursor::DraggingHandCursor); }
        void paint (juce::Graphics&) override;
        void mouseDrag (const juce::MouseEvent&) override;
        void mouseUp (const juce::MouseEvent&) override { dragging = false; }

    private:
        CrateProcessor& proc;
        int index;
        bool dragging = false;
    };

    // The loop's outline with the host's playhead running over it. Click to switch ON/OFF.
    class WaveView : public juce::Component
    {
    public:
        WaveView (CrateProcessor& p, int slot, juce::Colour c) : proc (p), index (slot), colour (c) {}
        void paint (juce::Graphics&) override;
        void mouseUp (const juce::MouseEvent&) override { if (onClick) onClick(); }
        std::function<void()> onClick;

    private:
        CrateProcessor& proc;
        int index;
        juce::Colour colour;
    };

    struct Card
    {
        juce::Colour colour;
        juce::ToggleButton use;
        juce::TextButton on { "ON" }, solo { "S" }, lock { "Lock" };
        juce::ComboBox picks;
        juce::Label why, meta;
        std::unique_ptr<WaveView> wave;
        juce::Slider pan { juce::Slider::RotaryVerticalDrag, juce::Slider::NoTextBox };
        juce::Slider volume { juce::Slider::RotaryVerticalDrag, juce::Slider::NoTextBox };
        juce::Label panLabel, volLabel;
        juce::TextButton reroll { "Reroll" };
        std::unique_ptr<DragHandle> handle;
        juce::Rectangle<int> bounds;
    };

    void changeListenerCallback (juce::ChangeBroadcaster*) override;
    void timerCallback() override;
    void refresh();
    void refreshCard (int i);
    void refreshHint (int i);
    void refreshLive (int i);
    void chooseIndex();
    void chooseFolder();
    void chooseSaveFolder();

    CrateProcessor& proc;
    Look look;
    juce::TextButton listen { "Listen" };
    juce::ComboBox bars;
    juce::Label status, heard, library, tempo, beatLabel;
    juce::TextButton indexBtn { "Index file..." }, folderBtn { "Samples folder..." }, saveBtn { "Save all..." };
    juce::ComboBox key, quantize;
    juce::ToggleButton unify { "Re-pitch Bass and Keys" };
    juce::TextButton rerollAll { "Reroll all" };
    std::array<Card, CrateProcessor::numSlots> cards;
    std::unique_ptr<juce::FileChooser> chooser;
    bool updating = false;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (CrateEditor)
};
