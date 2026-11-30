// Listen matching: rank a sample library against a reference track, slot by
// slot, with the same 0-100 score and short reasons as the web app
// (matchSample / rankForSlot / eligibleForSlot in listen.js and base.html).
#pragma once
#include <map>
#include <optional>
#include <string>
#include <vector>

#include "crate/Json.h"
#include "crate/TrackReader.h"

namespace crate {

// ---------- keys (the web app's sample keys use sharps: "D# minor") ----------
struct Key { int root = 0; std::string mode = "major"; };
extern const char* const SHARP_NAMES[12];
std::optional<Key> parseKey(const std::string& s);
std::string keyToString(const Key& k);
bool camelotCompatible(const std::string& keyA, const std::string& keyB);
int semitonesToProjectKey(const std::string& sampleKey, const Key& projectKey, bool preferDown);
std::string fmtShift(int st);
int naturalBars(double durationSeconds, double bpm);

// ---------- the library, as the web app's index file stores it ----------
struct SampleFeel {
    double bright = 0, centroid = 0, busy = 0, low = 0, mid = 0, high = 0;
    std::string loudest;
};

struct Sample {
    std::string id, relPath, name;
    double duration = 0;
    double bpm = 0;
    std::string key, type;
    std::optional<SampleFeel> feel;
    // the user's corrections win over the analysis
    std::optional<double> fixBpm;
    std::optional<std::string> fixKey, fixType;

    double effBpm() const { return fixBpm ? *fixBpm : bpm; }
    const std::string& effKey() const { return fixKey ? *fixKey : key; }
    const std::string& effType() const { return fixType ? *fixType : type; }
};

struct Library {
    std::vector<Sample> samples;
    // Reads "crate-alchemist-index.json" (Save index file in the web app).
    static Library fromIndexJson(const std::string& text);
    const Sample* byPath(const std::string& relPath) const;
};

// ---------- project and slots ----------
struct Slot { std::string key, label, type; bool enabled = true; std::string pickPath; };

std::vector<Slot> defaultSlots();   // Drums, Bass, Keys, Extra, Extra 2

struct Project {
    double targetBpm = 120;
    std::optional<Key> manualKey;   // unset = follow the track (or the Keys pick)
    bool unifyKey = true;           // re-pitch Bass and Keys into the project key
};

struct Reference {
    double bpm = 0;
    int pc = 0;
    std::string mode = "major";
    FeelResult feel;
    bool hasFeel = true;
};

struct Match {
    const Sample* sample = nullptr;
    int score = 0;
    std::vector<std::string> why;   // up to two short reasons
    std::string caution;
};

double effectiveBpm(const Sample& s, double targetBpm);
std::optional<Key> resolveProjectKey(const Project& p, const std::vector<Slot>& slots, const Library& lib);
int slotShift(const Slot& slot, const Sample& s, const Project& p, const std::vector<Slot>& slots, const Library& lib);
std::vector<const Sample*> eligibleForSlot(const Slot& slot, const Project& p, const std::vector<Slot>& slots, const Library& lib);
std::vector<Match> rankForSlot(const Slot& slot, const Project& p, const Reference& ref, const std::vector<Slot>& slots, const Library& lib);

} // namespace crate
