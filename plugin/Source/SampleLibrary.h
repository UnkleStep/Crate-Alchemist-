// The plugin's view of your sample library: the analysis comes from the web
// app's index file ("Save index file"), the audio from your packs folder.
#pragma once
#include <juce_audio_formats/juce_audio_formats.h>

#include "crate/Matcher.h"
#include "crate/Render.h"

class SampleLibrary
{
public:
    SampleLibrary();

    // Reads crate-alchemist-index.json. Returns an empty string on success,
    // otherwise a short reason.
    juce::String loadIndex (const juce::File& jsonFile);
    void setRoot (const juce::File& folder) { root = folder; }

    const crate::Library& data() const { return lib; }
    const juce::File& indexFile() const { return index; }
    const juce::File& rootFolder() const { return root; }

    // The file on disk for a sample, or a non-existent File when it can't be found.
    juce::File fileFor (const std::string& relPath) const;
    int countFound() const;

    // Decodes a file to float channels (any format JUCE reads: WAV, AIFF, FLAC, MP3, OGG).
    bool readAudio (const juce::File& file, crate::Channels& out, double& sampleRate) const;

private:
    crate::Library lib;
    juce::File index, root;
    juce::AudioFormatManager formats;
};
