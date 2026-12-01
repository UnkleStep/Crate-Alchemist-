#include "SampleLibrary.h"

SampleLibrary::SampleLibrary()
{
    formats.registerBasicFormats();
}

juce::String SampleLibrary::loadIndex (const juce::File& jsonFile)
{
    if (! jsonFile.existsAsFile())
        return "That file isn't there any more.";
    try
    {
        lib = crate::Library::fromIndexJson (jsonFile.loadFileAsString().toStdString());
    }
    catch (const std::exception&)
    {
        return "That isn't a Crate Alchemist index file. Use Save index file in the web app.";
    }
    index = jsonFile;
    return {};
}

juce::File SampleLibrary::fileFor (const std::string& relPath) const
{
    if (root == juce::File())
        return {};
    const auto rel = juce::String (relPath).replaceCharacter ('\\', '/');
    // relPath starts with the pack folder's own name ("MyPack/Bass/x.wav"),
    // so the root is the folder that holds your packs. Also accept the pack
    // folder itself, or one level up.
    const juce::File tries[] = {
        root.getChildFile (rel),
        root.getChildFile (rel.fromFirstOccurrenceOf ("/", false, false)),
        root.getParentDirectory().getChildFile (rel),
    };
    for (auto& f : tries)
        if (f.existsAsFile())
            return f;

    // Fall back to the file name, anywhere under the folder. With several
    // files of the same name, take the one whose folders match the most.
    if (names == nullptr)
        return {};
    const auto it = names->find (rel.fromLastOccurrenceOf ("/", false, false).toLowerCase().toStdString());
    if (it == names->end() || it->second.empty())
        return {};
    juce::StringArray want;
    want.addTokens (rel.toLowerCase(), "/", {});
    juce::File best;
    int bestScore = -1;
    for (const auto& f : it->second)
    {
        int score = 0;
        auto dir = f.getParentDirectory();
        for (int k = want.size() - 2; k >= 0 && dir != root && dir.getParentDirectory() != dir; --k)
        {
            if (dir.getFileName().toLowerCase() != want[k])
                break;
            ++score;
            dir = dir.getParentDirectory();
        }
        if (score > bestScore && f.existsAsFile())
        {
            best = f;
            bestScore = score;
        }
    }
    return best;
}

std::shared_ptr<const SampleLibrary::NameIndex> SampleLibrary::scanNames (const juce::File& folder)
{
    auto index = std::make_shared<NameIndex>();
    int seen = 0;
    for (const auto& entry : juce::RangedDirectoryIterator (folder, true, "*.wav;*.aif;*.aiff;*.flac;*.mp3;*.ogg", juce::File::findFiles))
    {
        const auto f = entry.getFile();
        (*index)[f.getFileName().toLowerCase().toStdString()].push_back (f);
        if (++seen >= 300000)
            break;
    }
    return index;
}

int SampleLibrary::countFound() const
{
    int n = 0;
    for (const auto& s : lib.samples)
        if (fileFor (s.relPath).existsAsFile())
            ++n;
    return n;
}

bool SampleLibrary::readAudio (const juce::File& file, crate::Channels& out, double& sampleRate) const
{
    std::unique_ptr<juce::AudioFormatReader> reader (const_cast<juce::AudioFormatManager&> (formats).createReaderFor (file));
    if (reader == nullptr || reader->lengthInSamples <= 0)
        return false;
    const int len = (int) juce::jmin<juce::int64> (reader->lengthInSamples, (juce::int64) reader->sampleRate * 120);
    const int ch = (int) juce::jlimit (1u, 2u, reader->numChannels);
    juce::AudioBuffer<float> buf ((int) reader->numChannels, len);
    reader->read (&buf, 0, len, 0, true, true);
    out.assign ((size_t) ch, std::vector<float> ((size_t) len));
    for (int c = 0; c < ch; ++c)
        std::copy (buf.getReadPointer (c), buf.getReadPointer (c) + len, out[(size_t) c].begin());
    sampleRate = reader->sampleRate;
    return true;
}
