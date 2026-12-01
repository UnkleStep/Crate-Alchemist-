#include "PluginEditor.h"

namespace
{
const juce::Colour bg { 0xff15161a }, panel { 0xff1f2127 }, text { 0xffe8e6e1 }, dim { 0xff9a9890 }, accent { 0xffe0a84a };

juce::String pickText (const crate::Match& m, int shift)
{
    juce::String s = juce::String (m.score) + "  " + juce::String (m.sample->name);
    if (shift != 0)
        s << "  (" << crate::fmtShift (shift) << ")";
    if (! m.caution.empty())
        s << "  *";
    return s;
}
} // namespace

// ---------------------------------------------------------------- drag handle

void CrateEditor::DragHandle::paint (juce::Graphics& g)
{
    const bool ready = proc.getExportFile (index).existsAsFile();
    g.setColour (ready ? accent : dim.withAlpha (0.4f));
    g.drawRoundedRectangle (getLocalBounds().toFloat().reduced (1.5f), 4.0f, 1.2f);
    g.setFont (juce::FontOptions (12.0f));
    g.drawFittedText (proc.isRendering (index) ? "..." : "Drag", getLocalBounds(), juce::Justification::centred, 1);
}

void CrateEditor::DragHandle::mouseDrag (const juce::MouseEvent& e)
{
    if (dragging || e.getDistanceFromDragStart() < 6)
        return;
    const auto f = proc.getExportFile (index);
    if (! f.existsAsFile())
        return;
    dragging = true;
    juce::DragAndDropContainer::performExternalDragDropOfFiles ({ f.getFullPathName() }, false, this);
}

// ---------------------------------------------------------------- editor

CrateEditor::CrateEditor (CrateProcessor& p)
    : AudioProcessorEditor (&p), proc (p)
{
    auto style = [] (juce::Label& l, float size, juce::Colour c)
    {
        l.setFont (juce::FontOptions (size));
        l.setColour (juce::Label::textColourId, c);
    };

    addAndMakeVisible (listen);
    listen.onClick = [this]
    {
        if (proc.getListenState() != CrateProcessor::ListenState::idle)
            proc.cancelListening();
        else
            proc.startListening (bars.getSelectedId());
        refresh();
    };
    addAndMakeVisible (bars);
    for (int b : { 4, 8, 16 })
        bars.addItem (juce::String (b) + " bars", b);
    bars.setSelectedId (proc.getListenBars() == 4 || proc.getListenBars() == 16 ? proc.getListenBars() : 8, juce::dontSendNotification);

    addAndMakeVisible (status);
    style (status, 13.0f, dim);
    addAndMakeVisible (heard);
    style (heard, 15.0f, text);
    addAndMakeVisible (library);
    style (library, 13.0f, dim);
    addAndMakeVisible (tempo);
    style (tempo, 13.0f, dim);
    tempo.setJustificationType (juce::Justification::centredRight);

    addAndMakeVisible (indexBtn);
    indexBtn.onClick = [this] { chooseIndex(); };
    addAndMakeVisible (folderBtn);
    folderBtn.onClick = [this] { chooseFolder(); };
    addAndMakeVisible (saveBtn);
    saveBtn.onClick = [this] { chooseSaveFolder(); };

    addAndMakeVisible (key);
    key.addItem ("Follow the Keys pick", 1);
    for (int m = 0; m < 2; ++m)
        for (int r = 0; r < 12; ++r)
            key.addItem (juce::String (crate::SHARP_NAMES[r]) + (m == 0 ? " major" : " minor"), 2 + m * 12 + r);
    key.onChange = [this]
    {
        if (updating)
            return;
        const int id = key.getSelectedId();
        if (id <= 1)
            proc.setProjectKey (std::nullopt);
        else
            proc.setProjectKey (crate::Key { (id - 2) % 12, id >= 14 ? "minor" : "major" });
    };
    addAndMakeVisible (unify);
    unify.onClick = [this] { if (! updating) proc.setUnifyKey (unify.getToggleState()); };

    for (int i = 0; i < CrateProcessor::numSlots; ++i)
    {
        auto& r = rows[(size_t) i];
        r.use.setButtonText (proc.getSlot (i).label);
        r.use.onClick = [this, i] { if (! updating) proc.setSlotEnabled (i, rows[(size_t) i].use.getToggleState()); };
        r.picks.onChange = [this, i]
        {
            if (updating)
                return;
            const int k = rows[(size_t) i].picks.getSelectedItemIndex();
            const auto& list = proc.getRanked (i);
            if (k >= 0 && k < (int) list.size())
                proc.choosePick (i, list[(size_t) k].sample->relPath);
        };
        style (r.why, 12.0f, dim);
        r.on.setClickingTogglesState (true);
        r.on.setColour (juce::TextButton::buttonOnColourId, accent);
        r.on.onClick = [this, i] { proc.setPickOn (i, rows[(size_t) i].on.getToggleState()); };
        r.volume.setRange (0.0, 1.0);
        r.volume.onValueChange = [this, i] { proc.setPickVolume (i, (float) rows[(size_t) i].volume.getValue()); };
        r.next.onClick = [this, i] { proc.nextPick (i); };
        r.handle = std::make_unique<DragHandle> (proc, i);
        for (juce::Component* c : std::initializer_list<juce::Component*> { &r.use, &r.picks, &r.why, &r.on, &r.volume, &r.next, r.handle.get() })
            addAndMakeVisible (c);
    }

    proc.addChangeListener (this);
    startTimerHz (8);
    setSize (780, 560);
    setResizable (true, true);
    setResizeLimits (640, 500, 1400, 900);
    refresh();
}

CrateEditor::~CrateEditor()
{
    proc.removeChangeListener (this);
}

void CrateEditor::paint (juce::Graphics& g)
{
    g.fillAll (bg);
    g.setColour (panel);
    g.fillRoundedRectangle (getLocalBounds().reduced (10).withTop (178).toFloat(), 8.0f);
    g.setColour (accent);
    g.setFont (juce::FontOptions (20.0f, juce::Font::bold));
    g.drawText ("Crate Alchemist Listen", 16, 10, 400, 28, juce::Justification::centredLeft);
}

void CrateEditor::resized()
{
    auto area = getLocalBounds().reduced (16);
    area.removeFromTop (32);

    auto top = area.removeFromTop (30);
    listen.setBounds (top.removeFromLeft (110));
    top.removeFromLeft (8);
    bars.setBounds (top.removeFromLeft (100));
    top.removeFromLeft (12);
    tempo.setBounds (top.removeFromRight (140));
    heard.setBounds (top);

    status.setBounds (area.removeFromTop (24));
    area.removeFromTop (4);

    auto lib = area.removeFromTop (28);
    indexBtn.setBounds (lib.removeFromLeft (120));
    lib.removeFromLeft (8);
    folderBtn.setBounds (lib.removeFromLeft (140));
    lib.removeFromLeft (12);
    library.setBounds (lib);
    area.removeFromTop (8);

    auto proj = area.removeFromTop (28);
    key.setBounds (proj.removeFromLeft (190));
    proj.removeFromLeft (12);
    unify.setBounds (proj.removeFromLeft (200));
    saveBtn.setBounds (proj.removeFromRight (110));

    area.removeFromTop (22);
    const int rowH = juce::jmax (52, area.getHeight() / CrateProcessor::numSlots);
    for (auto& r : rows)
    {
        auto row = area.removeFromTop (rowH).reduced (8, 4);
        auto line = row.removeFromTop (26);
        r.use.setBounds (line.removeFromLeft (90));
        r.handle->setBounds (line.removeFromRight (56));
        line.removeFromRight (6);
        r.next.setBounds (line.removeFromRight (56));
        line.removeFromRight (6);
        r.volume.setBounds (line.removeFromRight (110));
        line.removeFromRight (6);
        r.on.setBounds (line.removeFromRight (44));
        line.removeFromRight (8);
        r.picks.setBounds (line);
        r.why.setBounds (row.withTrimmedLeft (90).removeFromTop (20));
    }
}

void CrateEditor::changeListenerCallback (juce::ChangeBroadcaster*) { refresh(); }

void CrateEditor::timerCallback()
{
    const auto st = proc.getListenState();
    if (st == CrateProcessor::ListenState::capturing)
        listen.setButtonText ("Stop " + juce::String (juce::roundToInt (proc.getListenProgress() * 100.0f)) + "%");
    tempo.setText (juce::String (proc.getHostBpm(), 1) + " BPM (host)", juce::dontSendNotification);
    for (int i = 0; i < CrateProcessor::numSlots; ++i)
    {
        refreshHint (i);
        rows[(size_t) i].handle->repaint();
    }
}

void CrateEditor::refresh()
{
    const juce::ScopedValueSetter<bool> svs (updating, true);
    switch (proc.getListenState())
    {
        case CrateProcessor::ListenState::idle:      listen.setButtonText ("Listen"); break;
        case CrateProcessor::ListenState::waiting:   listen.setButtonText ("Waiting..."); break;
        case CrateProcessor::ListenState::capturing: listen.setButtonText ("Stop"); break;
        case CrateProcessor::ListenState::analyzing: listen.setButtonText ("Reading..."); break;
    }
    status.setText (proc.getStatus(), juce::dontSendNotification);

    if (const auto& ref = proc.getReference())
        heard.setText (juce::String (crate::noteNameFlat (ref->key.pc)) + " " + juce::String (ref->key.mode) + "  ·  "
                           + juce::String (ref->feel.brightnessLabel) + ", " + juce::String (ref->feel.busynessLabel),
                       juce::dontSendNotification);
    else
        heard.setText ("Not listened yet", juce::dontSendNotification);

    auto& lib = proc.getLibrary();
    folderBtn.setColour (juce::TextButton::buttonColourId,
                         lib.rootFolder() == juce::File() && ! lib.data().samples.empty() ? accent.darker (0.3f)
                                                                                          : getLookAndFeel().findColour (juce::TextButton::buttonColourId));
    const int total = (int) lib.data().samples.size();
    library.setText (total == 0 ? juce::String ("No index file loaded")
                                : juce::String (total) + " sounds" + (lib.rootFolder() == juce::File() ? juce::String (", pick your samples folder")
                                                                                                       : ", folder: " + lib.rootFolder().getFileName()),
                     juce::dontSendNotification);

    if (auto k = proc.getProjectKey())
        key.setSelectedId (2 + (k->mode == "minor" ? 12 : 0) + k->root, juce::dontSendNotification);
    else
        key.setSelectedId (1, juce::dontSendNotification);
    unify.setToggleState (proc.getUnifyKey(), juce::dontSendNotification);

    for (int i = 0; i < CrateProcessor::numSlots; ++i)
        refreshRow (i);
}

void CrateEditor::refreshRow (int i)
{
    auto& r = rows[(size_t) i];
    const auto& slot = proc.getSlot (i);
    r.use.setToggleState (slot.enabled, juce::dontSendNotification);
    r.picks.clear (juce::dontSendNotification);
    const auto& list = proc.getRanked (i);
    int selected = -1;
    for (size_t k = 0; k < list.size() && k < 200; ++k)
    {
        const auto& m = list[k];
        r.picks.addItem (pickText (m, 0), (int) k + 1);
        if (m.sample->relPath == slot.pickPath)
            selected = (int) k;
    }
    if (selected >= 0)
        r.picks.setSelectedItemIndex (selected, juce::dontSendNotification);
    else
        r.picks.setTextWhenNothingSelected (slot.enabled ? (list.empty() ? "No matches yet" : "Pick a sound") : "Off");
    refreshHint (i);
    for (juce::Component* c : std::initializer_list<juce::Component*> { &r.picks, &r.on, &r.volume, &r.next, r.handle.get() })
        c->setEnabled (slot.enabled);
    r.on.setToggleState (proc.isPickOn (i), juce::dontSendNotification);
    r.volume.setValue (proc.getPickVolume (i), juce::dontSendNotification);
    r.handle->repaint();
}

// The line under a pick: why it was picked, or, when you can't hear it, why not.
void CrateEditor::refreshHint (int i)
{
    auto& r = rows[(size_t) i];
    const auto& slot = proc.getSlot (i);
    const crate::Match* pick = nullptr;
    for (const auto& m : proc.getRanked (i))
        if (m.sample->relPath == slot.pickPath)
            pick = &m;

    juce::String problem;
    if (slot.enabled && pick != nullptr)
    {
        switch (proc.getPickAudio (i))
        {
            case CrateProcessor::PickAudio::noFolder:   problem = "Silent: press Samples folder... and pick the folder that holds your packs"; break;
            case CrateProcessor::PickAudio::notFound:   problem = proc.isScanning() ? "Looking for this file..." : "Silent: can't find this file in " + proc.getLibrary().rootFolder().getFileName(); break;
            case CrateProcessor::PickAudio::unreadable: problem = "Silent: couldn't read this file"; break;
            case CrateProcessor::PickAudio::loading:    problem = "Getting it ready..."; break;
            case CrateProcessor::PickAudio::ready:
                if (proc.isPickOn (i) && ! proc.isHostPlaying())
                    problem = "Press play in your DAW to hear it";
                break;
            case CrateProcessor::PickAudio::none: break;
        }
    }

    juce::String text = problem;
    if (text.isEmpty() && pick != nullptr)
    {
        juce::StringArray why;
        for (const auto& w : pick->why)
            why.add (w);
        if (! pick->caution.empty())
            why.add (pick->caution);
        text = why.joinIntoString ("  ·  ");
    }
    r.why.setColour (juce::Label::textColourId, problem.startsWith ("Silent") ? accent : dim);
    if (r.why.getText() != text)
        r.why.setText (text, juce::dontSendNotification);
}

void CrateEditor::chooseIndex()
{
    chooser = std::make_unique<juce::FileChooser> ("Choose the index file you saved from Crate Alchemist", juce::File(), "*.json");
    chooser->launchAsync (juce::FileBrowserComponent::openMode | juce::FileBrowserComponent::canSelectFiles,
                          [this] (const juce::FileChooser& fc)
                          {
                              if (fc.getResult().existsAsFile())
                                  proc.loadIndex (fc.getResult());
                          });
}

void CrateEditor::chooseFolder()
{
    chooser = std::make_unique<juce::FileChooser> ("Choose the folder that holds your sample packs");
    chooser->launchAsync (juce::FileBrowserComponent::openMode | juce::FileBrowserComponent::canSelectDirectories,
                          [this] (const juce::FileChooser& fc)
                          {
                              if (fc.getResult().isDirectory())
                                  proc.setSamplesFolder (fc.getResult());
                          });
}

void CrateEditor::chooseSaveFolder()
{
    chooser = std::make_unique<juce::FileChooser> ("Save the picks as WAVs into...");
    chooser->launchAsync (juce::FileBrowserComponent::openMode | juce::FileBrowserComponent::canSelectDirectories,
                          [this] (const juce::FileChooser& fc)
                          {
                              if (fc.getResult().isDirectory())
                                  proc.saveAll (fc.getResult());
                          });
}
