#include <cstdint>
#include <cstddef>
#include "crate/Matcher.h"

#include <algorithm>
#include <cctype>
#include <cmath>

namespace crate {
namespace {

double jsRound(double v) { return std::floor(v + 0.5); }

const std::map<std::string, std::string>& camelotMajor() {
    static const std::map<std::string, std::string> m = {{"C", "8B"}, {"G", "9B"}, {"D", "10B"}, {"A", "11B"}, {"E", "12B"}, {"B", "1B"},
        {"F#", "2B"}, {"C#", "3B"}, {"G#", "4B"}, {"D#", "5B"}, {"A#", "6B"}, {"F", "7B"}};
    return m;
}
const std::map<std::string, std::string>& camelotMinor() {
    static const std::map<std::string, std::string> m = {{"A", "8A"}, {"E", "9A"}, {"B", "10A"}, {"F#", "11A"}, {"C#", "12A"}, {"G#", "1A"},
        {"D#", "2A"}, {"A#", "3A"}, {"F", "4A"}, {"C", "5A"}, {"G", "6A"}, {"D", "7A"}};
    return m;
}
std::string toCamelot(const std::string& keyStr) {
    auto sp = keyStr.find(' ');
    std::string note = keyStr.substr(0, sp), mode = sp == std::string::npos ? "" : keyStr.substr(sp + 1);
    const auto& m = mode == "major" ? camelotMajor() : camelotMinor();
    auto it = m.find(note);
    return it == m.end() ? "" : it->second;
}

// Close to the browser's localeCompare for file paths: punctuation, then
// digits, then letters; case only breaks ties.
int collateClass(unsigned char c) { return std::isalpha(c) ? 2 : std::isdigit(c) ? 1 : 0; }
bool localeLess(const std::string& a, const std::string& b) {
    size_t n = std::min(a.size(), b.size());
    for (size_t i = 0; i < n; i++) {
        unsigned char x = (unsigned char)a[i], y = (unsigned char)b[i];
        int cx = collateClass(x), cy = collateClass(y);
        if (cx != cy) return cx < cy;
        int lx = std::tolower(x), ly = std::tolower(y);
        if (lx != ly) return lx < ly;
    }
    if (a.size() != b.size()) return a.size() < b.size();
    for (size_t i = 0; i < n; i++)
        if (a[i] != b[i]) return std::islower((unsigned char)a[i]) && !std::islower((unsigned char)b[i]);
    return false;
}

const Slot* findSlot(const std::vector<Slot>& slots, const std::string& key) {
    for (const auto& s : slots) if (s.key == key) return &s;
    return nullptr;
}
bool shiftedSlot(const std::string& key) { return key == "bass" || key == "keys"; }

double sortedPercentile(const std::vector<double>& sorted, double v) {
    size_t n = sorted.size();
    if (n < 2) return 0.5;
    size_t lo = std::lower_bound(sorted.begin(), sorted.end(), v) - sorted.begin();
    size_t hi2 = lo;
    while (hi2 < n && sorted[hi2] == v) hi2++;
    double equal = double(hi2 - lo);
    return (double(lo) + 0.5 * std::max(0.0, equal - 1)) / double(n - 1);
}

const char* roomWords(const std::string& band) {
    return band == "low" ? "down low" : band == "mid" ? "in the middle" : band == "high" ? "up top" : "";
}

struct Why { double w; std::string t; };

Match matchSample(const Slot& slot, const Sample& rec, const std::vector<double>& poolBright, const std::vector<double>& poolBusy,
                  const std::string& usedElsewhere, const Project& p, const Reference& ref, const std::vector<Slot>& slots, const Library& lib) {
    const FeelResult& f = ref.feel;
    std::vector<Why> why;
    std::vector<std::string> cautions;
    bool isDrumSlot = slot.key == "drums";

    // tempo
    double bpm = rec.effBpm();
    double eff = effectiveBpm(rec, p.targetBpm);
    double dist = std::fabs(std::log(eff / p.targetBpm));
    double tempo = std::max(0.0, 1 - dist / std::log(1.35));
    long pct = long(jsRound((std::exp(dist) - 1) * 100));
    std::string relation = std::fabs(eff - bpm) > 0.01 ? (eff > bpm ? "half-time" : "double-time") : "";
    if (pct <= 1) why.push_back({0.3 * tempo, relation.empty() ? "same tempo" : relation + ", same groove"});
    else if (pct <= 6) why.push_back({0.25 * tempo, (relation.empty() ? "" : relation + ", ") + "nudged " + std::to_string(pct) + "%"});
    if (pct > 12) cautions.push_back("stretched " + std::to_string(pct) + "%");

    // key
    std::optional<double> key;
    std::optional<Key> pk = p.manualKey ? resolveProjectKey(p, slots, lib) : std::optional<Key>(Key{ref.pc, ref.mode});
    std::optional<Key> sk = parseKey(rec.effKey());
    std::string projName = pk ? keyToString(*pk) : "";
    bool isRefKey = pk && pk->root == ref.pc && pk->mode == ref.mode;
    if (!isDrumSlot && rec.effType() != "drums") {
        if (!pk || !sk) key = 0.5;
        else {
            bool sameKey = sk->root == pk->root && sk->mode == pk->mode;
            int relRoot = pk->mode == "minor" ? (pk->root + 3) % 12 : (pk->root + 9) % 12;
            bool relative = sk->mode != pk->mode && sk->root == relRoot;
            if (sameKey) { key = 1; why.push_back({0.3, isRefKey ? "in " + projName + " like the track" : "in " + projName}); }
            else if (relative) { key = 0.95; why.push_back({0.28, isRefKey ? "same notes as the track" : "same notes as " + projName}); }
            else if (p.unifyKey && shiftedSlot(slot.key)) {
                auto rk = resolveProjectKey(p, slots, lib);
                int st = semitonesToProjectKey(rec.effKey(), rk ? *rk : *pk, slot.key == "bass");
                key = std::max(0.0, 1 - std::abs(st) / 8.0);
                if (std::abs(st) <= 2) why.push_back({0.2, "small re-pitch into " + projName});
                else cautions.push_back("re-pitched " + fmtShift(st));
            } else if (camelotCompatible(projName, rec.effKey())) { key = 0.75; why.push_back({0.2, "neighbour key on the wheel"}); }
            else { key = 0.15; cautions.push_back("may clash with " + projName); }
        }
    }

    // role
    double role = 1;
    const auto& rf = rec.feel;
    if (slot.type == "other") {
        const std::string& t = rec.effType();
        role = t == "other" ? 0.85 : t == "keys" ? 0.6 : t == "drums" ? 0.4 : t == "bass" ? 0.25 : 0.5;
        if (ref.hasFeel && !f.mostRoom.empty() && rf && rf->loudest == f.mostRoom) {
            role += 0.3;
            why.push_back({0.15, std::string("fills the open space ") + roomWords(f.mostRoom)});
        }
    }
    if (!usedElsewhere.empty()) { role = 0; cautions.push_back("already in " + usedElsewhere); }

    // feel
    double feel = 0.5;
    if (ref.hasFeel && rf) {
        double brightP = sortedPercentile(poolBright, std::log(rf->centroid != 0 ? rf->centroid : 500));
        double busyP = sortedPercentile(poolBusy, rf->busy);
        double b = 1 - std::fabs(brightP - f.brightness);
        double u = 1 - std::fabs(busyP - f.busyness);
        double wB = slot.key == "drums" ? 0.4 : slot.key == "bass" ? 0.6 : slot.key == "keys" ? 0.7 : 0.5;
        feel = wB * b + (1 - wB) * u;
        if (b >= 0.75) why.push_back({0.25 * b * wB, f.brightnessLabel + " like the track"});
        else if (b < 0.35) cautions.push_back(brightP > f.brightness ? "brighter than the track" : "darker than the track");
        if (u >= 0.75 && (slot.key == "drums" || slot.key == "bass")) why.push_back({0.25 * u * (1 - wB), f.busynessLabel + " like the track's groove"});
        else if (u < 0.3 && slot.key == "drums") cautions.push_back(busyP > f.busyness ? "busier than the track" : "sparser than the track");
    }

    double wT, wK, wR, wF;
    if (!key) { wT = 0.38; wK = 0; wR = 0.17; wF = 0.45; }
    else { wT = 0.3; wK = 0.3; wR = 0.15; wF = 0.25; }
    double total = wT * tempo + wK * (key ? *key : 0) + wR * std::min(1.0, role) + wF * feel;
    std::stable_sort(why.begin(), why.end(), [](const Why& a, const Why& b) { return b.w < a.w; });
    Match m;
    m.sample = &rec;
    m.score = int(jsRound(100 * total));
    for (size_t i = 0; i < why.size() && i < 2; i++) m.why.push_back(why[i].t);
    m.caution = cautions.empty() ? "" : cautions[0];
    return m;
}

} // namespace

const char* const SHARP_NAMES[12] = {"C", "C#", "D", "D#", "E", "F", "F#", "G", "G#", "A", "A#", "B"};

std::optional<Key> parseKey(const std::string& s) {
    auto sp = s.find(' ');
    if (sp == std::string::npos) return std::nullopt;
    std::string note = s.substr(0, sp), mode = s.substr(sp + 1);
    if (mode != "major" && mode != "minor") return std::nullopt;
    for (int i = 0; i < 12; i++) if (note == SHARP_NAMES[i]) return Key{i, mode};
    return std::nullopt;
}

std::string keyToString(const Key& k) { return std::string(SHARP_NAMES[((k.root % 12) + 12) % 12]) + " " + k.mode; }

bool camelotCompatible(const std::string& keyA, const std::string& keyB) {
    if (keyA.empty() || keyB.empty()) return true;
    std::string a = toCamelot(keyA), b = toCamelot(keyB);
    if (a.empty() || b.empty()) return true;
    if (a == b) return true;
    int na = std::stoi(a), nb = std::stoi(b);
    char la = a.back(), lb = b.back();
    if (la == lb) {
        int diff = ((na - nb) % 12 + 12) % 12;
        if (diff == 1 || diff == 11) return true;
    }
    return na == nb && la != lb;
}

int semitonesToProjectKey(const std::string& sampleKey, const Key& projectKey, bool preferDown) {
    auto sk = parseKey(sampleKey);
    if (!sk) return 0;
    int targetRoot = projectKey.root;
    if (sk->mode != projectKey.mode) targetRoot = projectKey.mode == "minor" ? (projectKey.root + 3) % 12 : (projectKey.root + 9) % 12;
    int diff = ((targetRoot - sk->root) % 12 + 12) % 12;
    if (diff > 6 || (diff == 6 && preferDown)) diff -= 12;
    return diff;
}

std::string fmtShift(int st) { return st == 0 ? "" : (st > 0 ? "+" : "") + std::to_string(st) + " st"; }

int naturalBars(double durationSeconds, double bpm) {
    double rawBars = (durationSeconds * bpm) / 240;
    const int cands[] = {1, 2, 4, 8, 16, 32};
    int best = 1;
    double bestDist = 1e300;
    for (int c : cands) {
        double d = std::fabs(std::log2(double(c)) - std::log2(std::max(rawBars, 0.1)));
        if (d < bestDist) { bestDist = d; best = c; }
    }
    return best;
}

Library Library::fromIndexJson(const std::string& text) {
    Json j = Json::parse(text);
    if (j["kind"].str() != "crate-alchemist-index" || !j["entries"].isArray()) throw std::runtime_error("not a Crate Alchemist index file");
    Library lib;
    const Json& entries = j["entries"];
    for (size_t i = 0; i < entries.size(); i++) {
        const Json& e = entries[i];
        const Json& v = e[1];
        if (!v.isObject()) continue;
        Sample s;
        s.id = e[0].str();
        s.relPath = v["relPath"].str();
        if (s.relPath.empty()) s.relPath = s.id.substr(0, s.id.find('|'));
        auto slash = s.relPath.find_last_of("/\\");
        s.name = slash == std::string::npos ? s.relPath : s.relPath.substr(slash + 1);
        s.duration = v["duration"].num();
        s.bpm = v["bpm"].num();
        s.key = v["key"].str();
        s.type = v["type"].str();
        if (v["feel"].isObject()) {
            const Json& f = v["feel"];
            SampleFeel sf;
            sf.bright = f["bright"].num(); sf.centroid = f["centroid"].num(); sf.busy = f["busy"].num();
            sf.low = f["low"].num(); sf.mid = f["mid"].num(); sf.high = f["high"].num(); sf.loudest = f["loudest"].str();
            s.feel = sf;
        }
        const Json& c = v["corrected"];
        if (c["bpm"].isNumber()) s.fixBpm = c["bpm"].num();
        if (c["key"].isString()) s.fixKey = c["key"].str();
        if (c["type"].isString()) s.fixType = c["type"].str();
        if (s.effBpm() <= 0) continue;
        lib.samples.push_back(std::move(s));
    }
    return lib;
}

const Sample* Library::byPath(const std::string& relPath) const {
    for (const auto& s : samples) if (s.relPath == relPath) return &s;
    return nullptr;
}

std::vector<Slot> defaultSlots() {
    return {{"drums", "Drums", "drums", true, ""}, {"bass", "Bass", "bass", true, ""}, {"keys", "Keys", "keys", true, ""},
            {"extra", "Extra", "other", true, ""}, {"extra2", "Extra 2", "other", false, ""}};
}

double effectiveBpm(const Sample& s, double targetBpm) {
    double bpm = s.effBpm();
    double opts[3] = {bpm, bpm * 2, bpm / 2};
    double a = opts[0];
    for (int i = 1; i < 3; i++)
        if (std::fabs(std::log(opts[i] / targetBpm)) < std::fabs(std::log(a / targetBpm))) a = opts[i];
    return a;
}

std::optional<Key> resolveProjectKey(const Project& p, const std::vector<Slot>& slots, const Library& lib) {
    if (p.manualKey) return p.manualKey;
    const Slot* keys = findSlot(slots, "keys");
    if (keys && keys->enabled && !keys->pickPath.empty())
        if (const Sample* s = lib.byPath(keys->pickPath)) return parseKey(s->effKey());
    return std::nullopt;
}

int slotShift(const Slot& slot, const Sample& s, const Project& p, const std::vector<Slot>& slots, const Library& lib) {
    if (!p.unifyKey || !shiftedSlot(slot.key)) return 0;
    auto pk = resolveProjectKey(p, slots, lib);
    if (!pk) return 0;
    return semitonesToProjectKey(s.effKey(), *pk, slot.key == "bass");
}

std::vector<const Sample*> eligibleForSlot(const Slot& slot, const Project& p, const std::vector<Slot>& slots, const Library& lib) {
    struct Scored { const Sample* s; double dist; };
    std::vector<Scored> scored;
    for (const auto& s : lib.samples) {
        if (slot.type != "other" && s.effType() != slot.type) continue;
        double bpm = s.effBpm();
        double ratios[3] = {bpm / p.targetBpm, (bpm * 2) / p.targetBpm, (bpm / 2) / p.targetBpm};
        double best = ratios[0];
        for (int i = 1; i < 3; i++) if (std::fabs(std::log(ratios[i])) < std::fabs(std::log(best))) best = ratios[i];
        double d = std::fabs(std::log(best));
        if (d < std::log(1.35)) scored.push_back({&s, d});
    }
    std::stable_sort(scored.begin(), scored.end(), [](const Scored& a, const Scored& b) { return a.dist < b.dist; });
    std::vector<const Sample*> list;
    for (const auto& x : scored) list.push_back(x.s);
    // with re-pitching off, the bass sticks to keys that sit with the Keys pick
    if (!p.unifyKey && slot.key == "bass") {
        const Slot* keys = findSlot(slots, "keys");
        if (keys && keys->enabled && !keys->pickPath.empty())
            if (const Sample* kr = lib.byPath(keys->pickPath)) {
                std::vector<const Sample*> locked;
                for (auto* s : list) if (camelotCompatible(kr->effKey(), s->effKey())) locked.push_back(s);
                if (!locked.empty()) list = locked;
            }
    }
    return list;
}

std::vector<Match> rankForSlot(const Slot& slot, const Project& p, const Reference& ref, const std::vector<Slot>& slots, const Library& lib) {
    auto eligible = eligibleForSlot(slot, p, slots, lib);
    std::vector<double> bright, busy;
    for (auto* s : eligible)
        if (s->feel) { bright.push_back(std::log(s->feel->centroid != 0 ? s->feel->centroid : 500)); busy.push_back(s->feel->busy); }
    std::sort(bright.begin(), bright.end());
    std::sort(busy.begin(), busy.end());
    std::map<std::string, std::string> used;
    for (const auto& s : slots)
        if (&s != &slot && s.key != slot.key && s.enabled && !s.pickPath.empty()) used[s.pickPath] = s.label;
    std::vector<Match> out;
    for (auto* s : eligible) {
        auto it = used.find(s->relPath);
        out.push_back(matchSample(slot, *s, bright, busy, it == used.end() ? "" : it->second, p, ref, slots, lib));
    }
    std::stable_sort(out.begin(), out.end(), [](const Match& a, const Match& b) {
        if (a.score != b.score) return a.score > b.score;
        return localeLess(a.sample->relPath, b.sample->relPath);
    });
    return out;
}

} // namespace crate
