// Crate Alchemist Listen: an insert effect that passes your audio through
// untouched, listens to a few bars of it, and lines up picks from your
// sample library that match its key, tempo and feel. The picks play in time
// with the host, and each one can be dragged out as a WAV.
#pragma once
#include <juce_audio_processors/juce_audio_processors.h>

#include <array>
#include <atomic>
#include <memory>
#include <optional>

#include "Audition.h"
#include "SampleLibrary.h"
#include "crate/Matcher.h"
#include "crate/TrackReader.h"

class CrateProcessor : public juce::AudioProcessor,
                       public juce::ChangeBroadcaster,
                       private juce::Timer
{
public:
    static constexpr int numSlots = AuditionEngine::numSlots;

    enum class ListenState { idle, waiting, capturing, analyzing };
    // Whether a pick's audio is ready to play, and if not, why.
    enum class PickAudio { none, noFolder, notFound, loading, ready, unreadable };

    CrateProcessor();
    ~CrateProcessor() override;

    // ---------- AudioProcessor ----------
    void prepareToPlay (double sampleRate, int samplesPerBlock) override;
    void releaseResources() override {}
    bool isBusesLayoutSupported (const BusesLayout& layouts) const override;
    void processBlock (juce::AudioBuffer<float>&, juce::MidiBuffer&) override;
    using AudioProcessor::processBlock;

    juce::AudioProcessorEditor* createEditor() override;
    bool hasEditor() const override { return true; }

    const juce::String getName() const override { return "Crate Alchemist Listen"; }
    bool acceptsMidi() const override { return false; }
    bool producesMidi() const override { return false; }
    bool isMidiEffect() const override { return false; }
    double getTailLengthSeconds() const override { return 0.0; }

    int getNumPrograms() override { return 1; }
    int getCurrentProgram() override { return 0; }
    void setCurrentProgram (int) override {}
    const juce::String getProgramName (int) override { return {}; }
    void changeProgramName (int, const juce::String&) override {}

    void getStateInformation (juce::MemoryBlock& destData) override;
    void setStateInformation (const void* data, int sizeInBytes) override;

    // ---------- what the editor uses (message thread only) ----------
    void startListening (int bars);
    void cancelListening();
    ListenState getListenState() const { return (ListenState) listenState.load(); }
    float getListenProgress() const;
    int getListenBars() const { return listenBars; }

    juce::String loadIndex (const juce::File& file);
    void setSamplesFolder (const juce::File& folder);
    SampleLibrary& getLibrary() { return library; }

    const std::optional<crate::Profile>& getReference() const { return reference; }
    double getHostBpm() const { return hostBpm.load(); }
    double getHostPpq() const { return hostPpq.load(); }

    void setProjectKey (std::optional<crate::Key> key);
    std::optional<crate::Key> getProjectKey() const { return project.manualKey; }
    void setUnifyKey (bool on);
    bool getUnifyKey() const { return project.unifyKey; }

    const crate::Slot& getSlot (int i) const { return slots[(size_t) i]; }
    const std::vector<crate::Match>& getRanked (int i) const { return ranked[(size_t) i]; }
    void choosePick (int slot, const std::string& relPath);
    void nextPick (int slot);
    void setSlotEnabled (int slot, bool on);

    void setPickOn (int slot, bool on) { audition.setOn (slot, on); }
    bool isPickOn (int slot) const { return audition.isOn (slot); }
    void setPickVolume (int slot, float v) { audition.setVolume (slot, v); }
    float getPickVolume (int slot) const { return audition.getVolume (slot); }
    void setPickSolo (int slot, bool on) { audition.setSolo (slot, on); }
    bool isPickSolo (int slot) const { return audition.isSolo (slot); }
    void setPickPan (int slot, float p) { audition.setPan (slot, p); }
    float getPickPan (int slot) const { return audition.getPan (slot); }
    bool isPickPending (int slot) const { return audition.isPending (slot); }
    bool isPickAudible (int slot) const { return audition.isAudible (slot); }
    float getPickPhase (int slot) const { return audition.getPhase (slot); }
    void setQuantize (int q) { audition.setQuantize (q); }
    int getQuantize() const { return audition.getQuantize(); }

    // Lock keeps a pick when you press Reroll all.
    void setLocked (int slot, bool on) { locked[(size_t) slot] = on; }
    bool isLocked (int slot) const { return locked[(size_t) slot]; }
    // New picks for every slot that's in use and not locked.
    void rerollAll();
    // A small outline of the rendered loop, for the card's waveform.
    const std::vector<float>& getPeaks (int slot) const { return peaks[(size_t) slot]; }
    int getLoopBars (int slot) const { return loopBars[(size_t) slot]; }

    // The rendered WAV for drag-out (44.1 kHz, 24-bit), or a non-existent File while it renders.
    juce::File getExportFile (int slot) const { return exportFiles[(size_t) slot]; }
    bool isRendering (int slot) const { return pickAudio[(size_t) slot] == PickAudio::loading; }
    PickAudio getPickAudio (int slot) const { return pickAudio[(size_t) slot]; }
    bool isHostPlaying() const { return hostPlaying.load(); }
    bool isScanning() const { return scanning; }
    // Writes every ready pick into a folder. Returns how many were written.
    int saveAll (const juce::File& folder);

    juce::String getStatus() const { return status; }

private:
    void timerCallback() override;
    void finishCapture();
    void applyReference (crate::Profile profile);
    void rerank (bool autoPick);
    void renderSlot (int slot);
    void renderAll();
    void setStatus (const juce::String& s);
    void scanFolder();
    crate::Reference makeReference() const;

    SampleLibrary library;
    AuditionEngine audition;

    crate::Project project;
    std::vector<crate::Slot> slots = crate::defaultSlots();
    std::array<std::vector<crate::Match>, numSlots> ranked;
    std::optional<crate::Profile> reference;
    juce::String status { "Load your index file and samples folder, then press Listen while your track plays." };

    // Listen capture: the audio thread fills a mono buffer sized on the message thread.
    std::vector<float> capture;
    std::atomic<int> listenState { (int) ListenState::idle };
    std::atomic<int> captureWritten { 0 };
    std::atomic<bool> audioWriting { false };
    int captureTarget = 0;
    int listenBars = 8;
    bool analysisLaunched = false;

    // Host transport, written by the audio thread.
    std::atomic<double> hostBpm { 120.0 };
    std::atomic<bool> hostPlaying { false };
    std::atomic<double> hostPpq { 0.0 };
    double renderedBpm = 0.0, lastSeenBpm = 0.0;
    int bpmSteadyTicks = 0;
    double currentSampleRate = 44100.0;
    double freeRunPpq = 0.0; // standalone app only

    // Background work: analysis and rendering.
    juce::ThreadPool pool { 2 };
    std::shared_ptr<std::atomic<bool>> alive = std::make_shared<std::atomic<bool>> (true);
    std::array<int, numSlots> renderGen {};
    std::array<PickAudio, numSlots> pickAudio {};
    bool scanning = false;
    std::array<juce::File, numSlots> exportFiles;
    std::array<juce::String, numSlots> renderedKey;
    std::array<bool, numSlots> locked {};
    std::array<std::vector<float>, numSlots> peaks;
    std::array<int, numSlots> loopBars {};
    juce::File exportFolder;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (CrateProcessor)
};
