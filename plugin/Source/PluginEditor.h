// The plugin window: Listen, your library, the project key, and five pick
// rows. Each row has its ranked picks, ON, a fader, Next, and a handle you
// drag into your DAW (or a Maschine pad) to drop the rendered WAV.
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

    struct Row
    {
        juce::ToggleButton use;
        juce::ComboBox picks;
        juce::Label why;
        juce::TextButton on { "ON" };
        juce::Slider volume { juce::Slider::LinearHorizontal, juce::Slider::NoTextBox };
        juce::TextButton next { "Next" };
        std::unique_ptr<DragHandle> handle;
    };

    void changeListenerCallback (juce::ChangeBroadcaster*) override;
    void timerCallback() override;
    void refresh();
    void refreshRow (int i);
    void refreshHint (int i);
    void chooseIndex();
    void chooseFolder();
    void chooseSaveFolder();

    CrateProcessor& proc;
    juce::TextButton listen { "Listen" };
    juce::ComboBox bars;
    juce::Label status, heard, library, tempo;
    juce::TextButton indexBtn { "Index file..." }, folderBtn { "Samples folder..." }, saveBtn { "Save all..." };
    juce::ComboBox key;
    juce::ToggleButton unify { "Re-pitch Bass and Keys" };
    std::array<Row, CrateProcessor::numSlots> rows;
    std::unique_ptr<juce::FileChooser> chooser;
    bool updating = false;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (CrateEditor)
};
