#include "PluginEditor.h"

#include <cmath>

namespace
{
const juce::Colour bg { 0xff14110d }, panel { 0xff221d16 }, panelHi { 0xff2b251c }, border { 0xff3d3323 },
    text { 0xfff3ede1 }, dim { 0xffb5a98c }, faint { 0xff7d7460 }, accent { 0xffe8a33d }, teal { 0xff5fd4c0 };

juce::Colour partColour (const std::string& type)
{
    if (type == "drums") return juce::Colour (0xffe8a33d);
    if (type == "bass")  return juce::Colour (0xff5fd4c0);
    if (type == "keys")  return juce::Colour (0xffef8a72);
    return juce::Colour (0xffb59cf0);
}

juce::String pickText (const crate::Match& m)
{
    juce::String s = juce::String (m.score) + "  " + juce::String (m.sample->name);
    if (! m.caution.empty())
        s << "  *";
    return s;
}
} // namespace

// ---------------------------------------------------------------- look

CrateEditor::Look::Look()
{
    setColour (juce::ComboBox::backgroundColourId, juce::Colour (0xff1b1712));
    setColour (juce::ComboBox::outlineColourId, border);
    setColour (juce::ComboBox::textColourId, text);
    setColour (juce::ComboBox::arrowColourId, dim);
    setColour (juce::PopupMenu::backgroundColourId, panelHi);
    setColour (juce::PopupMenu::highlightedBackgroundColourId, accent.withAlpha (0.3f));
    setColour (juce::TextButton::buttonColourId, juce::Colour (0xff1b1712));
    setColour (juce::TextButton::buttonOnColourId, accent);
    setColour (juce::TextButton::textColourOffId, dim);
    setColour (juce::TextButton::textColourOnId, juce::Colour (0xff16120c));
    setColour (juce::ToggleButton::textColourId, text);
    setColour (juce::ToggleButton::tickColourId, accent);
    setColour (juce::Label::textColourId, dim);
}

void CrateEditor::Look::drawRotarySlider (juce::Graphics& g, int x, int y, int w, int h, float pos, float start, float end, juce::Slider& s)
{
    const auto r = juce::Rectangle<int> (x, y, w, h).toFloat().reduced (3.0f);
    const float radius = juce::jmin (r.getWidth(), r.getHeight()) * 0.5f;
    const auto c = r.getCentre();
    const float ang = start + pos * (end - start);
    const bool bipolar = s.getMinimum() < 0.0;
    const float from = bipolar ? (start + end) * 0.5f : start;

    juce::Path track;
    track.addCentredArc (c.x, c.y, radius - 2.0f, radius - 2.0f, 0.0f, start, end, true);
    g.setColour (border);
    g.strokePath (track, juce::PathStrokeType (3.5f, juce::PathStrokeType::curved, juce::PathStrokeType::rounded));
    if (std::abs (ang - from) > 0.01f)
    {
        juce::Path val;
        val.addCentredArc (c.x, c.y, radius - 2.0f, radius - 2.0f, 0.0f, juce::jmin (from, ang), juce::jmax (from, ang), true);
        g.setColour (s.findColour (juce::Slider::rotarySliderFillColourId));
        g.strokePath (val, juce::PathStrokeType (3.5f, juce::PathStrokeType::curved, juce::PathStrokeType::rounded));
    }
    const float capR = radius * 0.62f;
    g.setColour (panelHi);
    g.fillEllipse (c.x - capR, c.y - capR, capR * 2, capR * 2);
    g.setColour (border);
    g.drawEllipse (c.x - capR, c.y - capR, capR * 2, capR * 2, 1.0f);
    const auto tip = c.getPointOnCircumference (capR * 0.85f, ang), base = c.getPointOnCircumference (capR * 0.3f, ang);
    g.setColour (text);
    g.drawLine ({ base, tip }, 2.0f);
}

void CrateEditor::Look::drawButtonBackground (juce::Graphics& g, juce::Button& b, const juce::Colour& colour, bool over, bool down)
{
    auto r = b.getLocalBounds().toFloat().reduced (0.5f);
    auto fill = b.getToggleState() ? b.findColour (juce::TextButton::buttonOnColourId) : colour;
    if (down)
        fill = fill.darker (0.15f);
    g.setColour (fill);
    g.fillRoundedRectangle (r, 6.0f);
    g.setColour (over ? b.findColour (juce::TextButton::buttonOnColourId) : border);
    g.drawRoundedRectangle (r, 6.0f, 1.0f);
}

// ---------------------------------------------------------------- drag handle

void CrateEditor::DragHandle::paint (juce::Graphics& g)
{
    const bool ready = proc.getExportFile (index).existsAsFile();
    auto r = getLocalBounds().toFloat().reduced (0.5f);
    g.setColour (juce::Colour (0xff1b1712));
    g.fillRoundedRectangle (r, 6.0f);
    g.setColour (ready ? accent : faint.withAlpha (0.5f));
    g.drawRoundedRectangle (r, 6.0f, 1.0f);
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

// ---------------------------------------------------------------- waveform

void CrateEditor::WaveView::paint (juce::Graphics& g)
{
    auto r = getLocalBounds().toFloat();
    g.setColour (juce::Colours::black.withAlpha (0.3f));
    g.fillRoundedRectangle (r, 7.0f);
    const auto& pk = proc.getPeaks (index);
    const bool audible = proc.isPickAudible (index);
    if (pk.empty())
    {
        g.setColour (faint);
        g.setFont (juce::FontOptions (11.5f));
        g.drawFittedText (proc.getSlot (index).enabled ? "No pick yet" : "Slot off", getLocalBounds(), juce::Justification::centred, 1);
        return;
    }
    const float w = r.getWidth(), h = r.getHeight(), mid = h * 0.5f;
    const int n = (int) pk.size();
    const float bw = w / (float) n;
    g.setColour (colour.withAlpha (audible ? 0.95f : 0.35f));
    for (int i = 0; i < n; ++i)
    {
        const float v = juce::jmax (0.04f, pk[(size_t) i]) * (mid - 4.0f);
        g.fillRect (i * bw, mid - v, juce::jmax (1.0f, bw - 0.6f), v * 2.0f);
    }
    const float ph = proc.getPickPhase (index);
    if (ph >= 0.0f)
    {
        g.setColour (text.withAlpha (audible ? 0.9f : 0.35f));
        g.fillRect (ph * w - 1.0f, 0.0f, 2.0f, h);
    }
    g.setColour (faint);
    g.setFont (juce::FontOptions (10.0f));
    const int b = proc.getLoopBars (index);
    if (b > 0)
        g.drawText (juce::String (b) + (b == 1 ? " bar" : " bars"), getLocalBounds().reduced (6, 3), juce::Justification::bottomRight);
}

// ---------------------------------------------------------------- editor

CrateEditor::CrateEditor (CrateProcessor& p)
    : AudioProcessorEditor (&p), proc (p)
{
    setLookAndFeel (&look);
    auto style = [] (juce::Label& l, float size, juce::Colour c)
    {
        l.setFont (juce::FontOptions (size));
        l.setColour (juce::Label::textColourId, c);
    };

    addAndMakeVisible (listen);
    listen.setColour (juce::TextButton::buttonColourId, accent);
    listen.setColour (juce::TextButton::textColourOffId, juce::Colour (0xff16120c));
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

    for (auto* l : { &status, &library })
    {
        addAndMakeVisible (*l);
        style (*l, 12.5f, dim);
    }
    addAndMakeVisible (heard);
    style (heard, 15.0f, text);
    addAndMakeVisible (tempo);
    style (tempo, 15.0f, accent);
    tempo.setJustificationType (juce::Justification::centredRight);
    addAndMakeVisible (beatLabel);
    style (beatLabel, 15.0f, teal);
    beatLabel.setJustificationType (juce::Justification::centredRight);

    addAndMakeVisible (indexBtn);
    indexBtn.onClick = [this] { chooseIndex(); };
    addAndMakeVisible (folderBtn);
    folderBtn.onClick = [this] { chooseFolder(); };
    addAndMakeVisible (saveBtn);
    saveBtn.onClick = [this] { chooseSaveFolder(); };

    addAndMakeVisible (key);
    key.addItem ("Key: follow the Keys pick", 1);
    for (int m = 0; m < 2; ++m)
        for (int r = 0; r < 12; ++r)
            key.addItem ("Key: " + juce::String (crate::SHARP_NAMES[r]) + (m == 0 ? " major" : " minor"), 2 + m * 12 + r);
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

    addAndMakeVisible (quantize);
    quantize.addItem ("Switch on: now", 1);
    quantize.addItem ("Switch on: next beat", 2);
    quantize.addItem ("Switch on: next bar", 3);
    quantize.onChange = [this] { if (! updating) proc.setQuantize (quantize.getSelectedId() - 1); };
    quantize.setTooltip ("When an ON/OFF or solo change lands while your track plays");

    addAndMakeVisible (rerollAll);
    rerollAll.setColour (juce::TextButton::buttonColourId, accent);
    rerollAll.setColour (juce::TextButton::textColourOffId, juce::Colour (0xff16120c));
    rerollAll.onClick = [this] { proc.rerollAll(); };

    for (int i = 0; i < CrateProcessor::numSlots; ++i)
    {
        auto& c = cards[(size_t) i];
        c.colour = partColour (proc.getSlot (i).type);
        c.use.setButtonText (proc.getSlot (i).label);
        c.use.setColour (juce::ToggleButton::textColourId, c.colour);
        c.use.setColour (juce::ToggleButton::tickColourId, c.colour);
        c.use.setTooltip ("Use this slot");
        c.use.onClick = [this, i] { if (! updating) proc.setSlotEnabled (i, cards[(size_t) i].use.getToggleState()); };

        c.on.setClickingTogglesState (true);
        c.on.setColour (juce::TextButton::buttonOnColourId, c.colour);
        c.on.setTooltip ("Bring it in or out while it plays");
        c.on.onClick = [this, i] { proc.setPickOn (i, cards[(size_t) i].on.getToggleState()); refreshLive (i); };
        c.solo.setClickingTogglesState (true);
        c.solo.setColour (juce::TextButton::buttonOnColourId, c.colour);
        c.solo.setTooltip ("Solo");
        c.solo.onClick = [this, i] { proc.setPickSolo (i, cards[(size_t) i].solo.getToggleState()); };
        c.lock.setClickingTogglesState (true);
        c.lock.setColour (juce::TextButton::buttonOnColourId, c.colour);
        c.lock.setTooltip ("Keep this pick when you press Reroll all");
        c.lock.onClick = [this, i] { proc.setLocked (i, cards[(size_t) i].lock.getToggleState()); };

        c.picks.onChange = [this, i]
        {
            if (updating)
                return;
            const int k = cards[(size_t) i].picks.getSelectedItemIndex();
            const auto& list = proc.getRanked (i);
            if (k >= 0 && k < (int) list.size())
                proc.choosePick (i, list[(size_t) k].sample->relPath);
        };
        style (c.why, 11.5f, dim);
        c.why.setJustificationType (juce::Justification::topLeft);
        c.why.setMinimumHorizontalScale (1.0f);
        style (c.meta, 11.0f, faint);

        c.wave = std::make_unique<WaveView> (proc, i, c.colour);
        c.wave->onClick = [this, i] { proc.setPickOn (i, ! proc.isPickOn (i)); refreshLive (i); };

        for (auto* s : { &c.pan, &c.volume })
        {
            s->setColour (juce::Slider::rotarySliderFillColourId, c.colour);
            s->setRotaryParameters (juce::MathConstants<float>::pi * 1.25f, juce::MathConstants<float>::pi * 2.75f, true);
            s->setDoubleClickReturnValue (true, s == &c.pan ? 0.0 : 0.8);
            s->setMouseDragSensitivity (160);
        }
        c.pan.setRange (-1.0, 1.0);
        c.pan.onValueChange = [this, i] { proc.setPickPan (i, (float) cards[(size_t) i].pan.getValue()); refreshLive (i); };
        c.volume.setRange (0.0, 1.5);
        c.volume.onValueChange = [this, i] { proc.setPickVolume (i, (float) cards[(size_t) i].volume.getValue()); refreshLive (i); };
        for (auto* l : { &c.panLabel, &c.volLabel })
        {
            style (*l, 10.5f, faint);
            l->setJustificationType (juce::Justification::centred);
        }

        c.reroll.setColour (juce::TextButton::buttonColourId, c.colour.withAlpha (0.22f));
        c.reroll.setColour (juce::TextButton::textColourOffId, text);
        c.reroll.setTooltip ("Next best match for this slot");
        c.reroll.onClick = [this, i] { proc.nextPick (i); };
        c.handle = std::make_unique<DragHandle> (proc, i);

        for (juce::Component* comp : std::initializer_list<juce::Component*> { &c.use, &c.on, &c.solo, &c.lock, &c.picks, &c.why, &c.meta, c.wave.get(),
                                                                                &c.pan, &c.volume, &c.panLabel, &c.volLabel, &c.reroll, c.handle.get() })
            addAndMakeVisible (comp);
    }

    proc.addChangeListener (this);
    startTimerHz (30);
    setSize (1140, 660);
    setResizable (true, true);
    setResizeLimits (900, 600, 1800, 1100);
    refresh();
}

CrateEditor::~CrateEditor()
{
    proc.removeChangeListener (this);
    setLookAndFeel (nullptr);
}

void CrateEditor::paint (juce::Graphics& g)
{
    g.fillAll (bg);
    // transport strip
    g.setColour (juce::Colour (0xff1b1712));
    g.fillRoundedRectangle (juce::Rectangle<float> (10.0f, 10.0f, (float) getWidth() - 20.0f, 132.0f), 12.0f);
    g.setColour (border);
    g.drawRoundedRectangle (juce::Rectangle<float> (10.0f, 10.0f, (float) getWidth() - 20.0f, 132.0f), 12.0f, 1.0f);
    // brand
    g.setColour (accent);
    g.fillRoundedRectangle (22.0f, 20.0f, 30.0f, 30.0f, 8.0f);
    g.setColour (juce::Colour (0xff16120c));
    g.setFont (juce::FontOptions (13.0f, juce::Font::bold));
    g.drawText ("CA", 22, 20, 30, 30, juce::Justification::centred);
    g.setColour (text);
    g.setFont (juce::FontOptions (16.0f, juce::Font::bold));
    g.drawText ("Crate Alchemist", 60, 18, 200, 20, juce::Justification::centredLeft);
    g.setColour (faint);
    g.setFont (juce::FontOptions (11.0f));
    g.drawText ("LISTEN RACK", 60, 36, 200, 14, juce::Justification::centredLeft);

    // cards
    for (int i = 0; i < CrateProcessor::numSlots; ++i)
    {
        const auto& c = cards[(size_t) i];
        const auto r = c.bounds.toFloat();
        if (r.isEmpty())
            continue;
        const bool on = proc.getSlot (i).enabled;
        juce::ColourGradient grad (panel.overlaidWith (c.colour.withAlpha (on ? 0.16f : 0.06f)), r.getX(), r.getY(), panel, r.getX(), r.getY() + r.getHeight() * 0.5f, false);
        g.setGradientFill (grad);
        g.fillRoundedRectangle (r, 14.0f);
        g.setColour (c.colour.withAlpha (on ? 0.45f : 0.15f));
        g.drawRoundedRectangle (r, 14.0f, 1.2f);
        g.setColour (c.colour.withAlpha (on ? 0.9f : 0.3f));
        g.fillRoundedRectangle (r.getX() + 14.0f, r.getY(), r.getWidth() - 28.0f, 3.0f, 1.5f);
    }
}

void CrateEditor::resized()
{
    auto area = getLocalBounds().reduced (22, 18);

    // transport strip
    auto row1 = area.removeFromTop (34);
    row1.removeFromLeft (200);
    listen.setBounds (row1.removeFromLeft (100).reduced (0, 2));
    row1.removeFromLeft (8);
    bars.setBounds (row1.removeFromLeft (92).reduced (0, 4));
    row1.removeFromLeft (14);
    beatLabel.setBounds (row1.removeFromRight (70));
    tempo.setBounds (row1.removeFromRight (120));
    heard.setBounds (row1);
    area.removeFromTop (6);
    auto row2 = area.removeFromTop (28);
    indexBtn.setBounds (row2.removeFromLeft (112));
    row2.removeFromLeft (6);
    folderBtn.setBounds (row2.removeFromLeft (132));
    row2.removeFromLeft (10);
    saveBtn.setBounds (row2.removeFromRight (100));
    row2.removeFromRight (8);
    quantize.setBounds (row2.removeFromRight (170));
    row2.removeFromRight (8);
    unify.setBounds (row2.removeFromRight (180));
    row2.removeFromRight (4);
    key.setBounds (row2.removeFromRight (190));
    row2.removeFromRight (8);
    library.setBounds (row2);
    area.removeFromTop (4);
    status.setBounds (area.removeFromTop (22));
    area.removeFromTop (18);

    // reroll all along the bottom
    auto foot = area.removeFromBottom (44);
    rerollAll.setBounds (foot.removeFromLeft (180).reduced (0, 2));
    area.removeFromBottom (12);

    // the cards
    const int gap = 12;
    const int cw = (area.getWidth() - gap * (CrateProcessor::numSlots - 1)) / CrateProcessor::numSlots;
    for (int i = 0; i < CrateProcessor::numSlots; ++i)
    {
        auto& c = cards[(size_t) i];
        c.bounds = area.removeFromLeft (cw);
        area.removeFromLeft (gap);
        auto r = c.bounds.reduced (11, 12);

        auto top = r.removeFromTop (24);
        c.lock.setBounds (top.removeFromRight (48));
        c.use.setBounds (top);
        r.removeFromTop (6);
        auto modes = r.removeFromTop (26);
        c.on.setBounds (modes.removeFromLeft (54));
        modes.removeFromLeft (6);
        c.solo.setBounds (modes.removeFromLeft (30));
        r.removeFromTop (8);
        c.wave->setBounds (r.removeFromTop (juce::jlimit (56, 110, r.getHeight() / 4)));
        r.removeFromTop (8);
        c.picks.setBounds (r.removeFromTop (26));
        r.removeFromTop (3);
        c.meta.setBounds (r.removeFromTop (16));
        auto footRow = r.removeFromBottom (30);
        c.handle->setBounds (footRow.removeFromRight (52));
        footRow.removeFromRight (6);
        c.reroll.setBounds (footRow);
        r.removeFromBottom (8);
        auto knobs = r.removeFromBottom (70);
        auto labels = knobs.removeFromBottom (14);
        const int kw = knobs.getWidth() / 2;
        c.pan.setBounds (knobs.removeFromLeft (kw).withSizeKeepingCentre (52, 52));
        c.volume.setBounds (knobs.withSizeKeepingCentre (52, 52));
        c.panLabel.setBounds (labels.removeFromLeft (kw));
        c.volLabel.setBounds (labels);
        c.why.setBounds (r.reduced (0, 2));
    }
    repaint();
}

void CrateEditor::changeListenerCallback (juce::ChangeBroadcaster*) { refresh(); }

void CrateEditor::timerCallback()
{
    const auto st = proc.getListenState();
    if (st == CrateProcessor::ListenState::capturing)
        listen.setButtonText ("Stop " + juce::String (juce::roundToInt (proc.getListenProgress() * 100.0f)) + "%");
    tempo.setText (juce::String (proc.getHostBpm(), 1) + " BPM", juce::dontSendNotification);
    if (proc.isHostPlaying())
    {
        const double ppq = juce::jmax (0.0, proc.getHostPpq());
        beatLabel.setText (juce::String ((int) std::floor (ppq / 4.0) + 1) + "." + juce::String ((int) std::floor (std::fmod (ppq, 4.0)) + 1), juce::dontSendNotification);
    }
    else
        beatLabel.setText ("stopped", juce::dontSendNotification);
    for (int i = 0; i < CrateProcessor::numSlots; ++i)
    {
        refreshLive (i);
        cards[(size_t) i].wave->repaint();
        if (proc.isRendering (i) || (juce::Time::getMillisecondCounter() / 125) % 8 == 0)
        {
            refreshHint (i);
            cards[(size_t) i].handle->repaint();
        }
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
        heard.setText ("Heard: " + juce::String (crate::noteNameFlat (ref->key.pc)) + " " + juce::String (ref->key.mode) + ", "
                           + juce::String (ref->feel.brightnessLabel) + ", " + juce::String (ref->feel.busynessLabel),
                       juce::dontSendNotification);
    else
        heard.setText ("Press Listen while your track plays", juce::dontSendNotification);

    auto& lib = proc.getLibrary();
    folderBtn.setColour (juce::TextButton::buttonColourId,
                         lib.rootFolder() == juce::File() && ! lib.data().samples.empty() ? accent.darker (0.3f) : juce::Colour (0xff1b1712));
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
    quantize.setSelectedId (proc.getQuantize() + 1, juce::dontSendNotification);

    for (int i = 0; i < CrateProcessor::numSlots; ++i)
        refreshCard (i);
    repaint();
}

void CrateEditor::refreshCard (int i)
{
    auto& c = cards[(size_t) i];
    const auto& slot = proc.getSlot (i);
    c.use.setToggleState (slot.enabled, juce::dontSendNotification);
    c.picks.clear (juce::dontSendNotification);
    const auto& list = proc.getRanked (i);
    int selected = -1;
    for (size_t k = 0; k < list.size() && k < 200; ++k)
    {
        const auto& m = list[k];
        c.picks.addItem (pickText (m), (int) k + 1);
        if (m.sample->relPath == slot.pickPath)
            selected = (int) k;
    }
    juce::String meta;
    if (selected >= 0)
    {
        c.picks.setSelectedItemIndex (selected, juce::dontSendNotification);
        const auto& s = *list[(size_t) selected].sample;
        const double b = s.effBpm();
        meta << (std::abs (b - std::round (b)) < 0.05 ? juce::String (juce::roundToInt (b)) : juce::String (b, 1)) << " bpm  ·  " << juce::String (s.effKey());
    }
    else
        c.picks.setTextWhenNothingSelected (slot.enabled ? (list.empty() ? "No matches yet" : "Pick a sound") : "Off");
    c.meta.setText (meta, juce::dontSendNotification);
    refreshHint (i);
    for (juce::Component* comp : std::initializer_list<juce::Component*> { &c.picks, &c.on, &c.solo, &c.lock, &c.pan, &c.volume, &c.reroll, c.handle.get(), c.wave.get() })
        comp->setEnabled (slot.enabled);
    c.on.setToggleState (proc.isPickOn (i), juce::dontSendNotification);
    c.solo.setToggleState (proc.isPickSolo (i), juce::dontSendNotification);
    c.lock.setToggleState (proc.isLocked (i), juce::dontSendNotification);
    c.pan.setValue (proc.getPickPan (i), juce::dontSendNotification);
    c.volume.setValue (proc.getPickVolume (i), juce::dontSendNotification);
    refreshLive (i);
    c.handle->repaint();
}

// The fast-changing bits: ON/OFF text, a blink while a switch waits for the beat, knob values.
void CrateEditor::refreshLive (int i)
{
    auto& c = cards[(size_t) i];
    const bool on = proc.isPickOn (i);
    if (c.on.getToggleState() != on)
        c.on.setToggleState (on, juce::dontSendNotification);
    c.on.setButtonText (on ? "ON" : "OFF");
    const bool pending = proc.isPickPending (i);
    const bool blink = pending && (juce::Time::getMillisecondCounter() / 160) % 2 == 0;
    c.on.setAlpha (blink ? 0.45f : 1.0f);
    c.solo.setAlpha (pending && proc.isPickSolo (i) && blink ? 0.45f : 1.0f);
    const float p = proc.getPickPan (i);
    c.panLabel.setText (std::abs (p) < 0.01f ? "PAN  C" : "PAN  " + juce::String (juce::roundToInt (std::abs (p) * 100)) + (p < 0 ? "L" : "R"), juce::dontSendNotification);
    c.volLabel.setText ("VOL  " + juce::String (juce::roundToInt (proc.getPickVolume (i) * 100)) + "%", juce::dontSendNotification);
}

// The lines under a pick: why it was picked, or, when you can't hear it, why not.
void CrateEditor::refreshHint (int i)
{
    auto& c = cards[(size_t) i];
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
                else if (proc.isPickOn (i) && ! proc.isPickAudible (i) && ! proc.isPickPending (i))
                    problem = "Quiet because another card is soloed";
                break;
            case CrateProcessor::PickAudio::none: break;
        }
    }

    juce::String t = problem;
    if (t.isEmpty() && pick != nullptr)
    {
        juce::StringArray why;
        for (const auto& w : pick->why)
            why.add (w);
        if (! pick->caution.empty())
            why.add (pick->caution);
        t = why.joinIntoString ("  ·  ");
    }
    c.why.setColour (juce::Label::textColourId, problem.startsWith ("Silent") ? accent : dim);
    if (c.why.getText() != t)
        c.why.setText (t, juce::dontSendNotification);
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
