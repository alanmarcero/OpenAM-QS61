#include "VirtualSoundRom.h"
#include "Qs61WaveMap.h"
#include "WaveRecipes.h"
#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>
#include <limits>
#include <utility>

namespace qs61 {

static_assert(static_cast<uint8_t>(WaveTimbre::SilentNull) == detail::kSilentNull,
              "WaveTimbre enum indices must match Qs61WaveMap.h");

namespace {

constexpr double kTwoPi = 6.28318530717958647692;
constexpr double kMaxHarmCeilingHz = 19500.0;
constexpr double kMinSynthHz = 27.5;
constexpr double kMaxSynthHz = 12000.0;

constexpr size_t kVirtualHeaderWordCount = 0x20000u;
constexpr size_t kEpromMaxCopyBytes = 0x80000u;
constexpr uint32_t kVirtualZoneAddrStart = 0x040000u;
constexpr uint32_t kVirtualZoneAddrLimit = 0x19F000u; // Strictly below EPROM override range 0x1A188E..0x794E34
constexpr uint32_t kZoneAddrStride = 0x40u;           // 22,464 unique slots; exceeds max possible ROM descriptors
constexpr uint32_t kMaxLoopOff18 = 0x3FFFBu;          // Fits 18-bit descriptor loopOff with 4-sample one-shot guard
constexpr int kMaxSynthLen = 131072;                  // Up to 2.73 s @ 48 kHz
constexpr double kRefHwGain = 207.0;                  // (51 << 2) | 3, matching GrndPianoL gainBits 0xCC
constexpr uint32_t kMinWaveWords = 15u;               // 8 + ((1+1)>>1) + 6*1*1
constexpr int kMaxKeyZones = 128;
constexpr int kMaxVelLayers = 3;                      // Firmware 0x003D0B..0x003D30 / 0x002D4F..0x002D6A supports 1..3
constexpr uint16_t kSampleTypeMono = 0x0001u;
constexpr uint16_t kSampleTypeRight = 0x0002u;
constexpr uint16_t kSampleTypeLeft = 0x0004u;
constexpr uint32_t kDummyHeaderLen = 4096u;           // Waves played through an override only need a looped header
constexpr uint32_t kDummyHeaderLoopOff = 2048u;
constexpr int kLoopMatchWindow = 1024;                 // Samples compared to fit a static loop
constexpr double kLoopSearchSeconds = 0.04;            // Longer than one period of the lowest key
constexpr double kLoopLevel = 0.25;                    // A static loop starts before the note falls 12 dB
constexpr int kRecipeKeyZones = 14;
constexpr double kRecipeLowKey = 18.0;                // The outer zones extend to the ends of the keyboard
constexpr double kRecipeKeySpan = 84.0;
constexpr std::array<uint16_t, kMaxVelLayers> kStackVelSplits = { 0x8080u, 0x6080u, 0x4060u }; // Two-layer split as in PwrH/MGtr2

struct ZoneLayout {
    int numZones;
    std::array<uint8_t, 12> splits;
    std::array<uint8_t, 12> roots;
};

constexpr ZoneLayout kZones12 = {
    12,
    { 38, 44, 50, 56, 62, 68, 74, 79, 83, 87, 91, 0x80 },
    { 35, 41, 47, 53, 59, 65, 71, 77, 81, 85, 89, 94 }
};
constexpr ZoneLayout kZones8 = { 8, { 38, 46, 54, 62, 70, 78, 86, 0x80, 0, 0, 0, 0 }, { 33, 42, 50, 58, 66, 74, 82, 91, 0, 0, 0, 0 } };
constexpr ZoneLayout kZones6 = { 6, { 42, 52, 62, 72, 82, 0x80, 0, 0, 0, 0, 0, 0 },   { 36, 47, 57, 67, 77, 88, 0, 0, 0, 0, 0, 0 } };
constexpr ZoneLayout kZones5 = { 5, { 44, 56, 68, 80, 0x80, 0, 0, 0, 0, 0, 0, 0 },    { 36, 50, 62, 74, 86, 0, 0, 0, 0, 0, 0, 0 } };
constexpr ZoneLayout kZones4 = { 4, { 48, 62, 76, 0x80, 0, 0, 0, 0, 0, 0, 0, 0 },     { 40, 55, 69, 84, 0, 0, 0, 0, 0, 0, 0, 0 } };
constexpr ZoneLayout kZones1 = { 1, { 0x80, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0 },        { 60, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0 } };

struct DrumKitSlot {
    uint8_t split;
    uint8_t root;
    WaveTimbre timbre;
};

constexpr std::array<DrumKitSlot, 24> kGmDrumKit24 = {{
    { 36,   36, WaveTimbre::DrumKick },
    { 37,   37, WaveTimbre::DrumSnare },
    { 38,   38, WaveTimbre::DrumSnare },
    { 39,   39, WaveTimbre::DrumPerc },
    { 40,   40, WaveTimbre::DrumSnare },
    { 41,   41, WaveTimbre::DrumTom },
    { 42,   42, WaveTimbre::DrumHatClosed },
    { 43,   43, WaveTimbre::DrumTom },
    { 44,   44, WaveTimbre::DrumHatClosed },
    { 45,   45, WaveTimbre::DrumTom },
    { 46,   46, WaveTimbre::DrumHatOpen },
    { 48,   47, WaveTimbre::DrumTom },
    { 49,   49, WaveTimbre::DrumCrash },
    { 50,   50, WaveTimbre::DrumTom },
    { 53,   51, WaveTimbre::DrumCrash },
    { 54,   54, WaveTimbre::DrumPerc },
    { 55,   55, WaveTimbre::DrumCrash },
    { 56,   56, WaveTimbre::DrumPerc },
    { 59,   57, WaveTimbre::DrumCrash },
    { 64,   62, WaveTimbre::DrumPerc },
    { 68,   66, WaveTimbre::DrumPerc },
    { 75,   72, WaveTimbre::DrumPerc },
    { 81,   78, WaveTimbre::DrumPerc },
    { 0x80, 84, WaveTimbre::DrumPerc },
}};

constexpr std::array<DrumKitSlot, 8> kGmDrumKit8 = {{
    { 36,   36, WaveTimbre::DrumKick },
    { 40,   38, WaveTimbre::DrumSnare },
    { 44,   42, WaveTimbre::DrumHatClosed },
    { 46,   46, WaveTimbre::DrumHatOpen },
    { 48,   47, WaveTimbre::DrumTom },
    { 50,   50, WaveTimbre::DrumTom },
    { 59,   49, WaveTimbre::DrumCrash },
    { 0x80, 62, WaveTimbre::DrumPerc },
}};

struct WaveLayer {
    Qs61WaveSpec spec;
    const WaveRecipe* recipe;
    const std::vector<Sf2Zone>* zones;
};

struct WaveEmitDesc {
    double rootMidi = 60.0;
    float pitchOffset = 0.0f;
    const WaveRecipe* recipe = nullptr;
    uint16_t gainBits = 0x00D0u;
    uint32_t headerLen = 18000u;
    uint32_t headerLoopOff = 17996u;
    WaveTimbre timbre = WaveTimbre::AnalogSaw;
    bool isOneShot = false;
    bool stereoRight = false;
    bool softVelocity = false;
    int variation = 0;
    bool hasSf2Zone = false;
    bool sf2NeedsOverride = false;
    Sf2Zone sf2Zone{};
    double sf2EffectiveRoot = 60.0;
    float sf2GainScale = 1.0f;
    Qs61WaveShape shape;
};

struct WavePlan {
    std::vector<uint8_t> splits;
    uint16_t velSplitWord = 0x8080u;
    int numVelLayers = 1;
    std::vector<WaveEmitDesc> descs; // velocity-inner, keyzone-outer: descs[z * nv + v]
};

constexpr uint16_t makeWaveId(int groupId, int waveIdx) noexcept {
    return static_cast<uint16_t>(((groupId & 0xFF) << 8) | (waveIdx & 0xFF));
}

uint16_t readBe16(const uint8_t* p, size_t off) noexcept {
    return static_cast<uint16_t>((static_cast<uint16_t>(p[off]) << 8) | p[off + 1u]);
}

uint32_t readBe32(const uint8_t* p, size_t off) noexcept {
    return (static_cast<uint32_t>(p[off]) << 24)
         | (static_cast<uint32_t>(p[off + 1u]) << 16)
         | (static_cast<uint32_t>(p[off + 2u]) << 8)
         | static_cast<uint32_t>(p[off + 3u]);
}

constexpr uint32_t headerWordCount(int nz, int nv) noexcept {
    return 8u + static_cast<uint32_t>((nz + 1) >> 1) + static_cast<uint32_t>(nz * nv) * 6u;
}

int maxZonesForBudget(uint32_t budgetWords, int nv) noexcept {
    const int safeNv = std::clamp(nv, 1, kMaxVelLayers);
    int best = 1;
    for (int nz = 1; nz <= kMaxKeyZones; ++nz) {
        if (headerWordCount(nz, safeNv) > budgetWords) {
            break;
        }
        best = nz;
    }
    return best;
}

constexpr WaveTimbre timbreFromHint(uint8_t hint) noexcept {
    if (hint > detail::kSilentNull) {
        return WaveTimbre::AnalogSaw;
    }
    return static_cast<WaveTimbre>(hint);
}

std::string padName10(std::string s) {
    while (!s.empty() && s.back() == ' ') s.pop_back();
    if (s.size() > 10u) s.resize(10u);
    while (s.size() < 10u) s.push_back(' ');
    return s;
}

std::string trimCopy(std::string s) {
    while (!s.empty() && s.back() == ' ') s.pop_back();
    size_t i = 0u;
    while (i < s.size() && s[i] == ' ') ++i;
    return s.substr(i);
}

double nextLcgNoise(uint32_t& rng) noexcept {
    rng = rng * 1664525u + 1013904223u;
    return (static_cast<double>(rng >> 16) / 32768.0) - 1.0;
}

constexpr double hwGainLinear(uint8_t gain6) noexcept {
    return static_cast<double>((static_cast<unsigned>(gain6 & 0x3Fu) << 2) | 3u);
}

uint16_t encodeRootWord(double effRoot) noexcept {
    const int fixed = static_cast<int>(std::lround(std::clamp(effRoot, 0.0, 200.0) * 256.0));
    return static_cast<uint16_t>(std::clamp(fixed, 0, 0xC8FF));
}

double computeMaxUpSemitones(double rootMidi, uint8_t keyHi, bool isTopZone) noexcept {
    const double effHi = isTopZone
        ? std::min<double>(static_cast<double>(keyHi), std::max(96.0, rootMidi + 5.0))
        : static_cast<double>(keyHi);
    return std::clamp(effHi - rootMidi, 0.0, 12.0);
}

constexpr unsigned char toLowerAscii(unsigned char c) noexcept {
    return (c >= 'A' && c <= 'Z') ? static_cast<unsigned char>(c + ('a' - 'A')) : c;
}

bool containsAsciiIcase(const std::string& haystack, const char* needle) noexcept {
    const size_t nLen = std::strlen(needle);
    if (nLen == 0u) return true;
    if (nLen > haystack.size()) return false;
    const size_t limit = haystack.size() - nLen;
    for (size_t i = 0; i <= limit; ++i) {
        size_t j = 0;
        while (j < nLen
               && toLowerAscii(static_cast<unsigned char>(haystack[i + j]))
                  == static_cast<unsigned char>(needle[j])) {
            ++j;
        }
        if (j == nLen) return true;
    }
    return false;
}

constexpr bool isDrumTimbre(WaveTimbre t) noexcept {
    return t == WaveTimbre::DrumKick || t == WaveTimbre::DrumSnare
        || t == WaveTimbre::DrumTom || t == WaveTimbre::DrumHatClosed
        || t == WaveTimbre::DrumHatOpen || t == WaveTimbre::DrumCrash
        || t == WaveTimbre::DrumPerc;
}

constexpr bool isLongAcousticTimbre(WaveTimbre t) noexcept {
    const uint8_t idx = static_cast<uint8_t>(t);
    return idx <= static_cast<uint8_t>(WaveTimbre::Glockenspiel)
        || (idx >= static_cast<uint8_t>(WaveTimbre::NylonGuitar)
            && idx <= static_cast<uint8_t>(WaveTimbre::PickBass))
        || t == WaveTimbre::SlapBass
        || t == WaveTimbre::Pizzicato;
}

constexpr uint16_t selectGainBits(int groupId, int waveIdx, WaveTimbre timbre, bool softVelocity) noexcept {
    int gain6 = 52; // 0xD0 calibrated melodic headroom (replaces maxed 0xFC)
    if (groupId == 0 && waveIdx == 1) {
        gain6 = 51; // 0xCC matches reference for EPROM GrndPianoR L/R parity
    }
    if (timbre == WaveTimbre::OrganB3Full || timbre == WaveTimbre::OrganRock
        || timbre == WaveTimbre::BrassSection || timbre == WaveTimbre::SynthBrass
        || timbre == WaveTimbre::SuperSaw || timbre == WaveTimbre::StringsEnsemble
        || timbre == WaveTimbre::WarmPad) {
        gain6 = 50; // 0xC8
    }
    if (isDrumTimbre(timbre) || timbre == WaveTimbre::HatBeatLoop) {
        gain6 = 54; // 0xD8
    }
    if (softVelocity) {
        gain6 = std::max(40, gain6 - 5);
    }
    return static_cast<uint16_t>((gain6 & 0x3F) << 2);
}

std::vector<Sf2Zone> selectSf2ZonesSafe(const SoundFontBank& sf2, uint16_t bank,
                                        uint16_t program, bool stereoRight) {
    const std::vector<Sf2Zone>* zones = nullptr;
    if (bank == detail::kBankDrum) {
        // Never fall back from a missing GM2 drum kit to melodic bank 0 (organ/piano); use kit (128, 0).
        zones = sf2.findPresetZones(detail::kBankDrum, program, false);
        if (zones == nullptr && program != 0u) {
            zones = sf2.findPresetZones(detail::kBankDrum, 0u, false);
        }
    }
    if (bank != detail::kBankDrum) {
        zones = sf2.findPresetZones(bank, program, true);
    }
    if (zones == nullptr || zones->empty()) {
        return {};
    }
    const uint16_t wantedMask = stereoRight
        ? static_cast<uint16_t>(kSampleTypeMono | kSampleTypeRight)
        : static_cast<uint16_t>(kSampleTypeMono | kSampleTypeLeft);
    std::vector<Sf2Zone> filtered;
    filtered.reserve(zones->size());
    for (const Sf2Zone& z : *zones) {
        if ((z.sampleType & wantedMask) != 0u) {
            filtered.push_back(z);
        }
    }
    if (filtered.empty()) {
        filtered = *zones;
    }
    return filtered;
}

int rangeDistance(int value, uint8_t lo, uint8_t hi) noexcept {
    if (value < static_cast<int>(lo)) return static_cast<int>(lo) - value;
    if (value > static_cast<int>(hi)) return value - static_cast<int>(hi);
    return 0;
}

int scoreSf2Zone(const Sf2Zone& z, bool stereoRight) noexcept {
    int score = 0;
    const uint16_t preferredType = stereoRight ? kSampleTypeRight : kSampleTypeLeft;
    if ((z.sampleType & preferredType) != 0u) {
        score += 1000;
    }
    if (z.sampleType == kSampleTypeMono) {
        if ((stereoRight && z.pan > 0) || (!stereoRight && z.pan < 0)) score += 500;
        if ((stereoRight && z.pan < 0) || (!stereoRight && z.pan > 0)) score -= 500;
    }
    score -= static_cast<int>(z.attenuationCb);
    score -= static_cast<int>(z.keyHi) - static_cast<int>(z.keyLo);
    return score;
}

const Sf2Zone* pickBestSf2Zone(const std::vector<Sf2Zone>& zones, int key,
                               int vel, bool stereoRight) noexcept {
    if (zones.empty()) {
        return nullptr;
    }
    const Sf2Zone* best = nullptr;
    int bestKeyDist = (std::numeric_limits<int>::max)();
    int bestVelDist = (std::numeric_limits<int>::max)();
    int bestScore = (std::numeric_limits<int>::min)();
    for (const Sf2Zone& z : zones) {
        const int kd = rangeDistance(key, z.keyLo, z.keyHi);
        if (kd > bestKeyDist) continue;
        const int vd = rangeDistance(vel, z.velLo, z.velHi);
        if (kd == bestKeyDist && vd > bestVelDist) continue;
        const int sc = scoreSf2Zone(z, stereoRight);
        const bool better = (kd < bestKeyDist)
                         || (vd < bestVelDist)
                         || (sc > bestScore)
                         || (sc == bestScore && stereoRight);
        if (!better) continue;
        best = &z;
        bestKeyDist = kd;
        bestVelDist = vd;
        bestScore = sc;
    }
    return best;
}

bool sameSf2Sample(const Sf2Zone& a, const Sf2Zone& b) noexcept {
    return a.start == b.start
        && a.end == b.end
        && a.loopStart == b.loopStart
        && a.loopEnd == b.loopEnd
        && a.sampleModes == b.sampleModes
        && a.rootKey == b.rootKey
        && a.coarseTune == b.coarseTune
        && a.fineTuneCents == b.fineTuneCents
        && a.sampleRate == b.sampleRate;
}

bool isSf2Looping(const Sf2Zone& z, const Qs61WaveSpec& spec) noexcept {
    return !spec.isOneShot
        && (z.sampleModes == 1u || z.sampleModes == 3u)
        && z.loopEnd > z.loopStart;
}

double computeSf2EffectiveRoot(const Sf2Zone& z, const Qs61WaveSpec& spec,
                               int fixedDrumNote, int zoneMidKey) noexcept {
    double baseKey = static_cast<double>(z.rootKey);
    if (fixedDrumNote >= 0) {
        const double drumDelta = static_cast<double>(fixedDrumNote - static_cast<int>(z.rootKey))
                               * (static_cast<double>(z.scaleTuning) / 100.0);
        baseKey = 60.0 - drumDelta;
    }
    if (fixedDrumNote < 0 && z.scaleTuning == 0) {
        baseKey = static_cast<double>(zoneMidKey);
    }
    const double sr = (z.sampleRate > 0u) ? static_cast<double>(z.sampleRate) : 44100.0;
    // A sample recorded at `sr` and played at 48 kHz with phaseInc=1.0 sounds sharper by
    // +12*log2(48000/sr) semitones, so raising effectiveRoot gives phaseInc = sr/48000.
    // Positive SF2 coarseTune/fineTuneCents raise sounding pitch, so subtract them from root.
    return baseKey
         - static_cast<double>(z.coarseTune)
         - static_cast<double>(spec.pitchOffset)
         - static_cast<double>(z.fineTuneCents) / 100.0
         + 12.0 * std::log2(kSampleRate / sr);
}

WaveEmitDesc makeSf2EmitDesc(const Sf2Zone& z, int groupId, int waveIdx,
                             const Qs61WaveSpec& spec, int fixedDrumNote,
                             int zoneMidKey, bool softVel, int variation) noexcept {
    WaveEmitDesc d{};
    const double effRoot = computeSf2EffectiveRoot(z, spec, fixedDrumNote, zoneMidKey);
    const Qs61WaveShape shape = lookupQs61WaveShape(spec);
    const bool looping = shape.isReshaped || isSf2Looping(z, spec);
    const uint32_t rawLen = looping ? (z.loopEnd - z.start) : (z.end - z.start);
    const uint32_t rawLoopOff = looping
        ? (z.loopStart - z.start)
        : ((rawLen > 4u) ? (rawLen - 4u) : 0u);
    const uint32_t rawLoopLen = looping ? (z.loopEnd - z.loopStart) : 0u;
    const bool needsOverride = shape.isReshaped || (rawLoopOff > kMaxLoopOff18)
                            || (rawLen > (kMaxLoopOff18 + 4u))
                            || (looping && rawLoopLen <= 8u);

    d.rootMidi = effRoot;
    d.gainBits = selectGainBits(groupId, waveIdx, timbreFromHint(spec.timbreHint), softVel);
    // Use a looped dummy header when needsOverride is set so firmware does not cut off >262k one-shots early.
    d.headerLen = needsOverride ? kDummyHeaderLen : std::max<uint32_t>(rawLen, 4u);
    d.headerLoopOff = needsOverride ? kDummyHeaderLoopOff : rawLoopOff;
    d.timbre = timbreFromHint(spec.timbreHint);
    d.isOneShot = !looping;
    d.stereoRight = spec.isStereoRight;
    d.softVelocity = softVel;
    d.variation = variation;
    d.hasSf2Zone = !shape.isReshaped;
    d.sf2NeedsOverride = needsOverride;
    d.sf2Zone = z;
    d.sf2EffectiveRoot = effRoot;
    d.sf2GainScale = (fixedDrumNote >= 0) ? kNormalizedPeak / z.peak : z.gain;
    d.shape = shape;
    return d;
}

std::vector<uint8_t> detectDistinctVelocitySplits(const std::vector<Sf2Zone>& zones,
                                                  bool isMultiKeyKit, bool stereoRight) {
    std::vector<int> probeKeys;
    if (isMultiKeyKit) {
        for (int k = 35; k <= 59; ++k) probeKeys.push_back(k);
    }
    if (!isMultiKeyKit) {
        probeKeys = { 28, 36, 48, 60, 72, 84, 96 };
    }
    std::vector<uint8_t> splits;
    std::vector<const Sf2Zone*> prev(probeKeys.size(), nullptr);
    for (size_t i = 0u; i < probeKeys.size(); ++i) {
        prev[i] = pickBestSf2Zone(zones, probeKeys[i], 1, stereoRight);
    }
    for (int v = 2; v <= 127; ++v) {
        bool changed = false;
        for (size_t i = 0u; i < probeKeys.size(); ++i) {
            const Sf2Zone* cur = pickBestSf2Zone(zones, probeKeys[i], v, stereoRight);
            if (cur != nullptr && prev[i] != nullptr && !sameSf2Sample(*cur, *prev[i])) {
                changed = true;
            }
            prev[i] = cur;
        }
        if (changed) {
            splits.push_back(static_cast<uint8_t>(v - 1));
        }
    }
    return splits;
}

struct Sf2KeyRun {
    uint8_t keyLo = 0;
    uint8_t keyHi = 0;
    std::array<const Sf2Zone*, kMaxVelLayers> layers{};
};

bool sameRunLayers(const Sf2KeyRun& a, const Sf2KeyRun& b, int nv) noexcept {
    for (int v = 0; v < nv; ++v) {
        if (a.layers[static_cast<size_t>(v)] == nullptr || b.layers[static_cast<size_t>(v)] == nullptr) {
            if (a.layers[static_cast<size_t>(v)] != b.layers[static_cast<size_t>(v)]) {
                return false;
            }
            continue;
        }
        if (!sameSf2Sample(*a.layers[static_cast<size_t>(v)], *b.layers[static_cast<size_t>(v)])) {
            return false;
        }
    }
    return true;
}

void mergeRunsToFit(std::vector<Sf2KeyRun>& runs, size_t maxNz, bool isMultiKeyKit) {
    while (runs.size() > maxNz && runs.size() > 1u) {
        size_t bestIdx = 0u;
        int bestCost = (std::numeric_limits<int>::max)();
        for (size_t i = 0u; i + 1u < runs.size(); ++i) {
            int cost = static_cast<int>(runs[i + 1u].keyHi) - static_cast<int>(runs[i].keyLo);
            if (isMultiKeyKit && runs[i].keyHi >= 35u && runs[i + 1u].keyLo <= 59u) {
                cost += 256; // Preserve core GM kick/snare/hat/tom/cymbal splits first
            }
            if (cost < bestCost) {
                bestCost = cost;
                bestIdx = i;
            }
        }
        runs[bestIdx].keyHi = runs[bestIdx + 1u].keyHi;
        runs.erase(runs.begin() + static_cast<std::ptrdiff_t>(bestIdx + 1u));
    }
}

int countNaturalKeyZones(const std::vector<Sf2Zone>& zones, bool stereoRight) noexcept {
    int count = 0;
    const Sf2Zone* prev = nullptr;
    for (int k = 0; k < 128; ++k) {
        const Sf2Zone* cur = pickBestSf2Zone(zones, k, 110, stereoRight);
        if (prev == nullptr || cur == nullptr || !sameSf2Sample(*prev, *cur)) {
            ++count;
        }
        prev = cur;
    }
    return std::max(1, count);
}

bool buildSf2WavePlan(std::vector<WaveLayer> layers, int groupId, int waveIdx,
                      bool forceSingleZone, uint32_t budgetWords, WavePlan& outPlan) {
    outPlan = WavePlan{};
    if (std::any_of(layers.begin(), layers.end(), [](const WaveLayer& l) { return l.recipe != nullptr || l.zones->empty(); })) {
        return false;
    }
    const Qs61WaveSpec spec = layers.back().spec;
    const std::vector<Sf2Zone>& zones = *layers.back().zones;
    const int fixedDrum = spec.drumNote;
    if (forceSingleZone || fixedDrum >= 0 || budgetWords < headerWordCount(1, 2)) {
        const int key = (fixedDrum >= 0) ? fixedDrum : 60 + static_cast<int>(std::lround(spec.pitchOffset));
        const Sf2Zone* z = pickBestSf2Zone(zones, key, 110, spec.isStereoRight);
        if (z == nullptr) {
            return false;
        }
        outPlan.splits = { 0x80u };
        outPlan.velSplitWord = 0x8080u;
        outPlan.numVelLayers = 1;
        outPlan.descs.push_back(makeSf2EmitDesc(*z, groupId, waveIdx, spec, fixedDrum, key, false, waveIdx * 13));
        return true;
    }

    const int naturalNz = countNaturalKeyZones(zones, spec.isStereoRight);
    const int minZonesForMultiVel = std::min(naturalNz, spec.isMultiKeyKit ? 16 : 4);
    const bool isStack = layers.size() > 1u;
    std::vector<uint8_t> velSplits;
    if (!isStack) {
        velSplits = detectDistinctVelocitySplits(zones, spec.isMultiKeyKit, spec.isStereoRight);
    }
    int nv = static_cast<int>(layers.size());
    outPlan.velSplitWord = kStackVelSplits[layers.size() - 1u];
    std::array<uint8_t, 2> chosenSplits = { 0x80u, 0x80u };
    std::array<int, kMaxVelLayers> velProbes = { 110, 110, 110 };
    if (velSplits.size() >= 2u && maxZonesForBudget(budgetWords, 3) >= minZonesForMultiVel) {
        nv = 3;
        chosenSplits[0] = velSplits[velSplits.size() / 3u];
        chosenSplits[1] = velSplits[(velSplits.size() * 2u) / 3u];
        if (chosenSplits[1] <= chosenSplits[0]) {
            nv = 2;
            chosenSplits[1] = 0x80u;
        }
    }
    if (nv == 1 && !velSplits.empty() && maxZonesForBudget(budgetWords, 2) >= minZonesForMultiVel) {
        nv = 2;
        chosenSplits[0] = velSplits[velSplits.size() / 2u];
    }
    if (!isStack && nv == 2) {
        outPlan.velSplitWord = static_cast<uint16_t>((static_cast<uint32_t>(chosenSplits[0]) << 8) | 0x80u);
        velProbes[0] = std::max(1, static_cast<int>(chosenSplits[0]) / 2);
        velProbes[1] = std::min(127, (static_cast<int>(chosenSplits[0]) + 128) / 2);
    }
    if (!isStack && nv == 3) {
        outPlan.velSplitWord = static_cast<uint16_t>((static_cast<uint16_t>(chosenSplits[0]) << 8) | chosenSplits[1]);
        velProbes[0] = std::max(1, static_cast<int>(chosenSplits[0]) / 2);
        velProbes[1] = (static_cast<int>(chosenSplits[0]) + static_cast<int>(chosenSplits[1]) + 1) / 2;
        velProbes[2] = std::min(127, (static_cast<int>(chosenSplits[1]) + 128) / 2);
    }

    layers.resize(static_cast<size_t>(nv), layers.back());
    const auto pickLayerZone = [&](int v, int key) {
        const WaveLayer& layer = layers[static_cast<size_t>(v)];
        return pickBestSf2Zone(*layer.zones, key + static_cast<int>(std::lround(layer.spec.pitchOffset)),
                               velProbes[static_cast<size_t>(v)], layer.spec.isStereoRight);
    };

    std::vector<Sf2KeyRun> runs;
    runs.reserve(64u);
    for (int k = 0; k < 128; ++k) {
        Sf2KeyRun cur{};
        cur.keyLo = static_cast<uint8_t>(k);
        cur.keyHi = static_cast<uint8_t>(k);
        for (int v = 0; v < nv; ++v) {
            cur.layers[static_cast<size_t>(v)] = pickLayerZone(v, k);
        }
        if (!runs.empty() && sameRunLayers(runs.back(), cur, nv)) {
            runs.back().keyHi = cur.keyHi;
            continue;
        }
        runs.push_back(cur);
    }

    const size_t maxNz = static_cast<size_t>(maxZonesForBudget(budgetWords, nv));
    mergeRunsToFit(runs, maxNz, spec.isMultiKeyKit);

    outPlan.numVelLayers = nv;
    outPlan.splits.reserve(runs.size());
    outPlan.descs.reserve(runs.size() * static_cast<size_t>(nv));
    for (size_t z = 0u; z < runs.size(); ++z) {
        const bool isLast = (z + 1u == runs.size());
        outPlan.splits.push_back(isLast ? 0x80u : std::min<uint8_t>(runs[z].keyHi, 126u));
        const int midKey = std::clamp((static_cast<int>(runs[z].keyLo) + static_cast<int>(runs[z].keyHi)) / 2, 0, 127);
        for (int v = 0; v < nv; ++v) {
            const Qs61WaveSpec& layerSpec = layers[static_cast<size_t>(v)].spec;
            const bool softVel = (!isStack && nv > 1 && v == 0);
            outPlan.descs.push_back(makeSf2EmitDesc(
                *pickLayerZone(v, midKey), groupId, waveIdx, layerSpec, -1,
                midKey + static_cast<int>(std::lround(layerSpec.pitchOffset)), softVel,
                waveIdx * 13 + static_cast<int>(z) * nv + v));
        }
    }
    return !outPlan.splits.empty();
}

void computeFallbackTiming(WaveTimbre timbre, double rootMidi, bool isOneShot,
                           uint32_t& outLen, uint32_t& outLoopOff) noexcept {
    if (timbre == WaveTimbre::SilentNull) {
        outLen = 4u;
        outLoopOff = 0u;
        return;
    }
    if (!isOneShot && isDrumTimbre(timbre)) {
        outLen = 24000u; // 0.5 s repeating hit for fallback rhythm-loop waves (tapered at 0)
        outLoopOff = 0u;
        return;
    }
    if (isOneShot || isDrumTimbre(timbre)) {
        const uint32_t len = (timbre == WaveTimbre::DrumCrash || timbre == WaveTimbre::DrumHatOpen) ? 36000u : 18000u;
        outLen = len;
        outLoopOff = len - 4u; // <= 8 samples triggers firmware one-shot (0x002F12)
        return;
    }
    const double f0 = std::clamp(midiToHz(rootMidi), kMinSynthHz, kMaxSynthHz);
    const double period = kSampleRate / f0;
    if (isLongAcousticTimbre(timbre)) {
        const uint32_t targetAttack = 69600u;
        const int loopCycles = std::max(8, static_cast<int>(std::lround(21600.0 / period)));
        const uint32_t loopLen = static_cast<uint32_t>(
            std::clamp(static_cast<int>(std::lround(static_cast<double>(loopCycles) * period)), 512, 32768));
        outLoopOff = targetAttack;
        outLen = targetAttack + loopLen;
        return;
    }
    const uint32_t targetAttack = 16800u;
    const int loopCycles = std::max(12, static_cast<int>(std::lround(36000.0 / period)));
    const uint32_t loopLen = static_cast<uint32_t>(
        std::clamp(static_cast<int>(std::lround(static_cast<double>(loopCycles) * period)), 1024, 44000));
    outLoopOff = targetAttack;
    outLen = targetAttack + loopLen;
}

const ZoneLayout* selectFallbackLayout(bool singleOnly, int nv, uint32_t budgetWords) noexcept {
    if (singleOnly) return &kZones1;
    if (budgetWords >= headerWordCount(8, nv)) return &kZones8;
    if (budgetWords >= headerWordCount(6, nv)) return &kZones6;
    if (budgetWords >= headerWordCount(5, nv)) return &kZones5;
    if (budgetWords >= headerWordCount(4, nv)) return &kZones4;
    return &kZones1;
}

WavePlan buildComputedWavePlan(const std::vector<WaveLayer>& layers, int groupId, int waveIdx,
                               bool forceSingleZone, uint32_t budgetWords) {
    WavePlan plan{};
    if (layers.back().recipe != nullptr) {
        plan.numVelLayers = static_cast<int>(layers.size());
        plan.velSplitWord = kStackVelSplits[layers.size() - 1u];

        // Factory presets transpose noise to darken it, which needs a single zone
        const RecipeSource source = layers.back().recipe->source;
        const bool isUnpitched = source == RecipeSource::Noise || source == RecipeSource::Crickets;
        const int nz = isUnpitched ? 1 : std::min(kRecipeKeyZones, maxZonesForBudget(budgetWords, plan.numVelLayers));
        for (int d = 0; d < nz * plan.numVelLayers; ++d) {
            const int z = d / plan.numVelLayers;
            const int layerIdx = d % plan.numVelLayers;
            const double keyLo = kRecipeLowKey + kRecipeKeySpan * z / nz;
            const double keyHi = kRecipeLowKey + kRecipeKeySpan * (z + 1) / nz;
            if (layerIdx == 0) plan.splits.push_back((z + 1 == nz) ? 0x80u : static_cast<uint8_t>(std::lround(keyHi) - 1));

            const WaveLayer& layer = layers[static_cast<size_t>(layerIdx)];
            WaveEmitDesc desc{};
            desc.rootMidi = std::round(0.5 * (keyLo + keyHi));
            desc.pitchOffset = layer.spec.pitchOffset;
            desc.recipe = layer.recipe;
            desc.timbre = timbreFromHint(layer.spec.timbreHint);
            desc.headerLen = kDummyHeaderLen;
            desc.headerLoopOff = kDummyHeaderLoopOff;
            desc.gainBits = selectGainBits(groupId, waveIdx, desc.timbre, false);
            desc.variation = waveIdx * 13 + d;
            plan.descs.push_back(desc);
        }
        return plan;
    }

    const Qs61WaveSpec& spec = layers.back().spec;
    const WaveTimbre baseTimbre = timbreFromHint(spec.timbreHint);
    if (spec.isMultiKeyKit && !forceSingleZone && budgetWords >= headerWordCount(8, 1)) {
        const bool use24 = budgetWords >= headerWordCount(static_cast<int>(kGmDrumKit24.size()), 1);
        const DrumKitSlot* slots = use24 ? kGmDrumKit24.data() : kGmDrumKit8.data();
        const size_t count = use24 ? kGmDrumKit24.size() : kGmDrumKit8.size();
        plan.splits.reserve(count);
        plan.descs.reserve(count);
        for (size_t i = 0u; i < count; ++i) {
            plan.splits.push_back(slots[i].split);
            WaveEmitDesc d{};
            d.rootMidi = static_cast<double>(slots[i].root);
            d.timbre = slots[i].timbre;
            d.isOneShot = true;
            d.gainBits = selectGainBits(groupId, waveIdx, d.timbre, false);
            d.variation = waveIdx * 17 + static_cast<int>(i);
            computeFallbackTiming(d.timbre, d.rootMidi, true, d.headerLen, d.headerLoopOff);
            plan.descs.push_back(d);
        }
        return plan;
    }

    const bool singleOnly = forceSingleZone || spec.drumNote >= 0 || baseTimbre == WaveTimbre::SilentNull;
    const bool isGrndPianoL = (groupId == 0 && waveIdx == 1);
    const int nv = singleOnly ? 1 : static_cast<int>(layers.size());
    const ZoneLayout* layout = (isGrndPianoL && !singleOnly && budgetWords >= headerWordCount(12, 1))
        ? &kZones12
        : selectFallbackLayout(singleOnly, nv, budgetWords);

    plan.numVelLayers = nv;
    plan.velSplitWord = kStackVelSplits[static_cast<size_t>(nv - 1)];
    const int nz = layout->numZones;
    plan.splits.assign(layout->splits.begin(), layout->splits.begin() + nz);
    plan.descs.reserve(static_cast<size_t>(nz * nv));
    for (int z = 0; z < nz; ++z) {
        const double root = static_cast<double>(layout->roots[static_cast<size_t>(z)]);
        for (int v = 0; v < nv; ++v) {
            const Qs61WaveSpec& layerSpec = layers[layers.size() - static_cast<size_t>(nv - v)].spec;
            const bool softVel = (v + 1 < nv);
            WaveEmitDesc d{};
            d.rootMidi = root;
            d.pitchOffset = layerSpec.pitchOffset;
            d.timbre = timbreFromHint(layerSpec.timbreHint);
            d.isOneShot = spec.isOneShot;
            d.stereoRight = spec.isStereoRight;
            d.softVelocity = softVel;
            d.gainBits = selectGainBits(groupId, waveIdx, d.timbre, softVel);
            d.variation = waveIdx * 13 + z * nv + v;
            computeFallbackTiming(d.timbre, d.rootMidi + d.pitchOffset, d.isOneShot, d.headerLen, d.headerLoopOff);
            plan.descs.push_back(d);
        }
    }
    return plan;
}

std::vector<uint32_t> allocateGroupBudgets(const std::vector<uint32_t>& desired,
                                           const std::vector<uint8_t>& fixed,
                                           uint32_t totalWords) {
    const size_t n = desired.size();
    std::vector<uint32_t> budgets(n, kMinWaveWords);
    std::vector<uint8_t> settled(n, 0u);
    uint32_t remaining = totalWords;
    size_t unsettled = 0u;
    for (size_t i = 0u; i < n; ++i) {
        if (fixed[i] != 0u) {
            const uint32_t alloc = std::min(kMinWaveWords, remaining);
            budgets[i] = alloc;
            remaining -= alloc;
            settled[i] = 1u;
            continue;
        }
        ++unsettled;
    }

    // Water-filling gives waves with fewer zones only what they need so multi-zone waves keep full splits.
    bool progress = true;
    while (progress && unsettled > 0u) {
        progress = false;
        const uint32_t share = std::max(kMinWaveWords, remaining / static_cast<uint32_t>(unsettled));
        for (size_t i = 0u; i < n; ++i) {
            if (settled[i] != 0u) continue;
            const uint32_t want = std::max(kMinWaveWords, desired[i]);
            if (want <= share) {
                const uint32_t alloc = std::min(want, remaining);
                budgets[i] = alloc;
                remaining -= alloc;
                settled[i] = 1u;
                --unsettled;
                progress = true;
            }
        }
    }
    if (unsettled > 0u) {
        const uint32_t share = remaining / static_cast<uint32_t>(unsettled);
        for (size_t i = 0u; i < n; ++i) {
            if (settled[i] == 0u) {
                budgets[i] = share;
            }
        }
    }
    return budgets;
}

double computeWindowRms(const std::vector<double>& buf, int start, int count) noexcept {
    if (count <= 0 || start < 0 || start + count > static_cast<int>(buf.size())) {
        return 0.0;
    }
    double sumSq = 0.0;
    for (int i = 0; i < count; ++i) {
        const double x = buf[static_cast<size_t>(start + i)];
        sumSq += x * x;
    }
    return std::sqrt(sumSq / static_cast<double>(count));
}

void applyDcBlocker(std::vector<double>& buf) noexcept {
    if (buf.empty()) {
        return;
    }
    if (buf.size() < 256u) {
        double mean = 0.0;
        for (double x : buf) mean += x;
        mean /= static_cast<double>(buf.size());
        for (double& x : buf) x -= mean;
        return;
    }
    double xm1 = 0.0;
    double ym1 = 0.0;
    for (double& x : buf) {
        const double y = x - xm1 + 0.999 * ym1;
        xm1 = x;
        ym1 = y;
        x = y;
    }
}

void applySeamlessLoopCrossfade(std::vector<double>& buf, int loopStart, int loopLen) noexcept {
    if (loopLen < 64 || loopStart <= 0 || loopStart + loopLen > static_cast<int>(buf.size())) {
        return;
    }
    const int fadeLen = std::min({ loopLen / 4, loopStart / 2, 4096 });
    if (fadeLen < 16) {
        return;
    }

    // Level decaying loop bodies over at least the full fade window so loopEnd matches loopStart with zero jump at k=0.
    const int rmsWin = std::max(fadeLen, std::min(loopLen / 4, 2048));
    const double rmsStart = computeWindowRms(buf, loopStart, rmsWin);
    const double rmsEnd = computeWindowRms(buf, loopStart + loopLen - rmsWin, rmsWin);
    if (rmsStart > 1e-6 && rmsEnd > 1e-6 && std::fabs(rmsStart - rmsEnd) > 0.03 * std::max(rmsStart, rmsEnd)) {
        const double ratio = std::clamp(rmsStart / rmsEnd, 0.25, 24.0);
        const double invSpan = 1.0 / static_cast<double>(std::max(1, loopLen - 1));
        for (int k = 0; k < loopLen; ++k) {
            const double u = static_cast<double>(k) * invSpan;
            buf[static_cast<size_t>(loopStart + k)] *= std::pow(ratio, u);
        }
    }

    const double rmsSrc = computeWindowRms(buf, loopStart - fadeLen, fadeLen);
    const double rmsDst = computeWindowRms(buf, loopStart + loopLen - fadeLen, fadeLen);
    double dot = 0.0;
    for (int i = 0; i < fadeLen; ++i) {
        dot += buf[static_cast<size_t>(loopStart + loopLen - fadeLen + i)]
             * buf[static_cast<size_t>(loopStart - fadeLen + i)];
    }
    const double corr = (rmsSrc > 1e-6 && rmsDst > 1e-6)
        ? std::clamp(dot / (rmsSrc * rmsDst * static_cast<double>(fadeLen)), -0.75, 1.0)
        : 0.0;
    const double pwrDst = rmsDst * rmsDst;
    const double pwrSrc = rmsSrc * rmsSrc;

    // Compensate for cross-correlation while keeping src unscaled so u=1 flows continuously into buf[loopStart].
    for (int i = 0; i < fadeLen; ++i) {
        const double u = static_cast<double>(i) / static_cast<double>(fadeLen);
        const double wEnd = std::cos(0.5 * kPi * u);
        const double wPre = std::sin(0.5 * kPi * u);
        const double targetPwr = wEnd * wEnd * pwrDst + wPre * wPre * pwrSrc;
        const double crossRatio = (targetPwr > 1e-12) ? (2.0 * corr * rmsDst * rmsSrc * wEnd * wPre / targetPwr) : 0.0;
        const double corrGain = 1.0 / std::sqrt(std::max(0.25, 1.0 + crossRatio));
        const int dstIdx = loopStart + loopLen - fadeLen + i;
        const int srcIdx = loopStart - fadeLen + i;
        buf[static_cast<size_t>(dstIdx)] = (buf[static_cast<size_t>(dstIdx)] * wEnd
                                          + buf[static_cast<size_t>(srcIdx)] * wPre) * corrGain;
    }
}

void applyZeroStartLoopTaper(std::vector<double>& buf, int loopLen) noexcept {
    if (loopLen < 64 || loopLen > static_cast<int>(buf.size())) {
        return;
    }
    const int fadeLen = std::min(loopLen / 8, 256);
    if (fadeLen < 8) {
        return;
    }
    for (int i = 0; i < fadeLen; ++i) {
        const double u = static_cast<double>(i) / static_cast<double>(fadeLen);
        const double w = std::sin(0.5 * kPi * u);
        buf[static_cast<size_t>(i)] *= w;
        buf[static_cast<size_t>(loopLen - 1 - i)] *= w;
    }
}

void seedDefaultShortLoopSpectrum(WaveTimbre timbre, int maxH, std::array<double, 16>& coeffB) noexcept {
    if (timbre == WaveTimbre::Vibes || timbre == WaveTimbre::Celesta || timbre == WaveTimbre::Marimba) {
        coeffB[0] = 0.85;
        if (maxH >= 2) coeffB[1] = 0.14;
        if (maxH >= 4) coeffB[3] = 0.18;
        return;
    }
    for (int h = 1; h <= maxH; ++h) {
        coeffB[static_cast<size_t>(h - 1)] = (1.0 / static_cast<double>(h)) * std::exp(-static_cast<double>(h - 1) / 4.0);
    }
}

void fillPeriodicShortLoop(std::vector<double>& buf, WaveTimbre timbre,
                           int loopStartOff, int loopLen,
                           double atkPeriod, double loopPeriod, double maxHarmFreq) {
    if (loopLen <= 0 || loopStartOff < 0 || loopStartOff + loopLen > static_cast<int>(buf.size())) {
        return;
    }
    const double effLoopF0 = kSampleRate / loopPeriod;
    const int maxH = std::min(16, std::max(1, static_cast<int>(maxHarmFreq / effLoopF0)));
    std::array<double, 16> coeffA{};
    std::array<double, 16> coeffB{};

    const bool hasPreLoop = (loopStartOff >= 128);
    if (hasPreLoop) {
        const int win = std::min({ loopStartOff, 1024, std::max(64, static_cast<int>(std::lround(atkPeriod * 4.0))) });
        double wSum = 0.0;
        for (int j = 0; j < win; ++j) {
            const double w = 0.5 * (1.0 - std::cos(kTwoPi * static_cast<double>(j) / static_cast<double>(std::max(1, win - 1))));
            wSum += w;
            const double x = buf[static_cast<size_t>(loopStartOff - win + j)] * w;
            const double rel = static_cast<double>(j - win);
            for (int h = 1; h <= maxH; ++h) {
                const double ang = kTwoPi * static_cast<double>(h) * rel / atkPeriod;
                coeffA[static_cast<size_t>(h - 1)] += x * std::cos(ang);
                coeffB[static_cast<size_t>(h - 1)] += x * std::sin(ang);
            }
        }
        const double inv = (wSum > 1e-12) ? (2.0 / wSum) : 0.0;
        for (int h = 0; h < maxH; ++h) {
            coeffA[static_cast<size_t>(h)] *= inv;
            coeffB[static_cast<size_t>(h)] *= inv;
        }
    }
    if (!hasPreLoop) {
        seedDefaultShortLoopSpectrum(timbre, maxH, coeffB);
    }

    std::vector<double> loop(static_cast<size_t>(loopLen), 0.0);
    for (int k = 0; k < loopLen; ++k) {
        double s = 0.0;
        for (int h = 1; h <= maxH; ++h) {
            const double ang = kTwoPi * static_cast<double>(h) * static_cast<double>(k) / loopPeriod;
            s += coeffA[static_cast<size_t>(h - 1)] * std::cos(ang)
               + coeffB[static_cast<size_t>(h - 1)] * std::sin(ang);
        }
        loop[static_cast<size_t>(k)] = s;
    }

    if (hasPreLoop) {
        const int rmsWin = std::min(loopStartOff, std::max(loopLen, 256));
        const double targetRms = computeWindowRms(buf, loopStartOff - rmsWin, rmsWin);
        const double loopRms = computeWindowRms(loop, 0, loopLen);
        if (loopRms > 1e-9 && targetRms > 1e-9) {
            const double gain = std::clamp(targetRms / loopRms, 0.1, 10.0);
            for (double& x : loop) x *= gain;
        }
        const int xfade = std::min({ 64, loopStartOff / 4, loopLen });
        for (int j = 0; j < xfade; ++j) {
            const double u = static_cast<double>(j) / static_cast<double>(std::max(1, xfade));
            const int dst = loopStartOff - xfade + j;
            const int src = ((loopLen - xfade + j) % loopLen + loopLen) % loopLen;
            buf[static_cast<size_t>(dst)] = buf[static_cast<size_t>(dst)] * std::cos(0.5 * kPi * u)
                                          + loop[static_cast<size_t>(src)] * std::sin(0.5 * kPi * u);
        }
    }
    for (int k = 0; k < loopLen; ++k) {
        buf[static_cast<size_t>(loopStartOff + k)] = loop[static_cast<size_t>(k)];
    }
}

void synthPluckedString(std::vector<double>& buf, double f0, double dampPerSec,
                        double brightness, double pluckPos, double bodyResHz,
                        double bodyMix, double fuzz, uint32_t& rng) {
    // Shrink 2-point averager weight at high f0 so upper octaves retain sustain while staying phase-accurate.
    const double lpBlend = std::clamp(0.5 * (1.0 - 0.85 * std::min(1.0, f0 / 1200.0)), 0.05, 0.5);
    const double exactDelay = std::clamp(kSampleRate / f0 - lpBlend, 4.0, 2200.0);
    const int dInt = static_cast<int>(std::floor(exactDelay));
    const double dFrac = exactDelay - static_cast<double>(dInt);
    const int ringSize = dInt + 4;
    std::vector<double> ring(static_cast<size_t>(ringSize), 0.0);

    const int combTap = std::max(1, static_cast<int>(std::lround(exactDelay * pluckPos)));
    double lp = 0.0;
    double mean = 0.0;
    for (int i = 0; i < dInt; ++i) {
        const double n = nextLcgNoise(rng);
        lp = lp * (1.0 - brightness) + n * brightness;
        ring[static_cast<size_t>(i)] = lp;
        mean += lp;
    }
    mean /= static_cast<double>(std::max(1, dInt));
    for (int i = 0; i < dInt; ++i) {
        ring[static_cast<size_t>(i)] -= mean;
    }
    std::vector<double> combed(static_cast<size_t>(dInt), 0.0);
    for (int i = 0; i < dInt; ++i) {
        combed[static_cast<size_t>(i)] = ring[static_cast<size_t>(i)]
                                       - 0.65 * ring[static_cast<size_t>((i + combTap) % dInt)];
    }
    for (int i = 0; i < dInt; ++i) {
        ring[static_cast<size_t>(i)] = combed[static_cast<size_t>(i)];
    }

    // 2-zero bandpass body resonator: zero gain at DC and Nyquist (avoids all-pole 44x DC gain).
    const double bw = kTwoPi * bodyResHz / kSampleRate;
    const double r = 0.96;
    const double a1 = -2.0 * r * std::cos(bw);
    const double a2 = r * r;
    double bx1 = 0.0, bx2 = 0.0, by1 = 0.0, by2 = 0.0;

    // Start wIdx at dInt so ring[0..dInt-1] are all read before being overwritten (fixes N1 DC offset).
    int wIdx = dInt % ringSize;
    double prevFilt = 0.0;
    const double alpha = (1.0 - dFrac) / (1.0 + dFrac);
    double apState = 0.0;
    const double dampPerPeriod = std::clamp(
        std::pow(std::clamp(dampPerSec, 0.001, 0.999), 1.0 / std::max(f0, 20.0)),
        0.85, 0.99995);

    for (double& outSample : buf) {
        const int rIdx = (wIdx - dInt + ringSize) % ringSize;
        const int rIdxPrev = (rIdx - 1 + ringSize) % ringSize;
        const double s0 = ring[static_cast<size_t>(rIdx)];
        const double s1 = ring[static_cast<size_t>(rIdxPrev)];
        const double delayed = alpha * (s0 - apState) + s1;
        apState = delayed;

        const double filt = ((1.0 - lpBlend) * delayed + lpBlend * prevFilt) * dampPerPeriod;
        prevFilt = delayed;
        ring[static_cast<size_t>(wIdx)] = filt;
        if (++wIdx >= ringSize) wIdx = 0;

        const double body = 0.08 * (delayed - bx2) - a1 * by1 - a2 * by2;
        bx2 = bx1;
        bx1 = delayed;
        by2 = by1;
        by1 = body;

        double y = delayed + body * bodyMix;
        if (fuzz > 0.0) {
            y = std::tanh(y * (1.0 + fuzz * 4.5)) / (1.0 + fuzz * 0.4);
        }
        outSample = y;
    }
}

void synthAcousticPiano(std::vector<double>& buf, double regMidi, double effF0,
                        double maxHarmFreq, double phaseBias, bool stereoRight,
                        double bright, double hammerAmt, double stretchMult,
                        double decayScale, uint32_t& rng) {
    const int len = static_cast<int>(buf.size());
    const double reg = std::clamp((regMidi - 21.0) / 87.0, 0.0, 1.0);
    const double B = (0.00008 + 0.0014 * reg * reg) * stretchMult;
    const int maxK = std::min(30, std::max(1, static_cast<int>(maxHarmFreq / effF0)));

    struct Partial {
        double w1, w2, w3;
        double amp;
        double decayRate;
        double ph1, ph2, ph3;
    };
    std::vector<Partial> parts;
    parts.reserve(static_cast<size_t>(maxK));

    // Keep L/R unison detune and spectral tilt symmetric for TrueStereo parity; decorrelate via phase.
    constexpr double kDetUp = 1.00050;
    constexpr double kDetDn = 0.99951;
    const double baseDecay = (0.65 + 2.15 * reg) * decayScale;

    for (int k = 1; k <= maxK; ++k) {
        const double fk = effF0 * static_cast<double>(k) * std::sqrt(1.0 + B * k * k);
        if (k > 1 && fk >= maxHarmFreq) break;

        const double strikePos = std::fabs(std::sin(kPi * static_cast<double>(k) / 7.2));
        const double rolloff = std::pow(static_cast<double>(k), -(1.05 + (1.0 - bright) * 0.55 - (1.0 - reg) * 0.22));
        const double formant = 1.0 + 0.28 * std::exp(-std::pow((fk - 420.0) / 300.0, 2.0))
                                   + 0.04 * std::exp(-std::pow((fk - 2400.0) / 1400.0, 2.0));
        const double amp = rolloff * (0.35 + 0.65 * strikePos) * formant;
        const double decay = baseDecay * (1.0 + 0.24 * std::pow(static_cast<double>(k - 1), 1.32));

        Partial pt{};
        pt.w1 = kTwoPi * fk / kSampleRate;
        pt.w2 = pt.w1 * kDetUp;
        pt.w3 = pt.w1 * kDetDn;
        pt.amp = amp;
        pt.decayRate = decay;
        pt.ph1 = phaseBias * static_cast<double>(k) * 0.37 + nextLcgNoise(rng) * 0.25;
        pt.ph2 = pt.ph1 + (stereoRight ? 0.9 : 0.4) + nextLcgNoise(rng) * 0.4;
        pt.ph3 = pt.ph1 - (stereoRight ? 0.7 : 0.35) + nextLcgNoise(rng) * 0.4;
        parts.push_back(pt);
    }

    const size_t nParts = parts.size();
    const size_t nUnison = std::min<size_t>(nParts, 8u);
    std::vector<double> c1(nParts), s1(nParts), dc1(nParts), ds1(nParts);
    std::vector<double> c2(nUnison), s2(nUnison), dc2(nUnison), ds2(nUnison);
    std::vector<double> c3(nUnison), s3(nUnison), dc3(nUnison), ds3(nUnison);
    std::vector<double> env(nParts), envMul(nParts), envFloor(nParts);

    for (size_t j = 0u; j < nParts; ++j) {
        c1[j] = std::cos(parts[j].ph1); s1[j] = std::sin(parts[j].ph1);
        dc1[j] = std::cos(parts[j].w1); ds1[j] = std::sin(parts[j].w1);
        if (j < nUnison) {
            c2[j] = std::cos(parts[j].ph2); s2[j] = std::sin(parts[j].ph2);
            dc2[j] = std::cos(parts[j].w2); ds2[j] = std::sin(parts[j].w2);
            c3[j] = std::cos(parts[j].ph3); s3[j] = std::sin(parts[j].ph3);
            dc3[j] = std::cos(parts[j].w3); ds3[j] = std::sin(parts[j].w3);
        }
        env[j] = parts[j].amp;
        envMul[j] = std::exp(-parts[j].decayRate / kSampleRate);
        // Gentle sustain floor prevents high-octave piano zones from collapsing into quantization noise inside the loop.
        envFloor[j] = (j < 2u) ? (parts[j].amp * 0.06) : 0.0;
    }

    double hLp = 0.0, hHp = 0.0;
    const double hCut = std::clamp(0.12 + bright * 0.22 + reg * 0.16, 0.08, 0.55);
    const double woodW = kTwoPi * (145.0 + reg * 180.0) / kSampleRate;

    for (int i = 0; i < len; ++i) {
        const double t = static_cast<double>(i) / kSampleRate;
        const double onset = (i < 600) ? (1.0 - std::exp(-static_cast<double>(i) / 22.0)) : 1.0;

        double sum = 0.0;
        for (size_t j = 0u; j < nUnison; ++j) {
            const double e = env[j];
            if (e < 1e-5) continue;
            sum += e * (0.50 * s1[j] + 0.26 * s2[j] + 0.24 * s3[j]);
            env[j] = std::max(e * envMul[j], envFloor[j]);

            const double nc1 = c1[j] * dc1[j] - s1[j] * ds1[j];
            s1[j] = s1[j] * dc1[j] + c1[j] * ds1[j]; c1[j] = nc1;
            const double nc2 = c2[j] * dc2[j] - s2[j] * ds2[j];
            s2[j] = s2[j] * dc2[j] + c2[j] * ds2[j]; c2[j] = nc2;
            const double nc3 = c3[j] * dc3[j] - s3[j] * ds3[j];
            s3[j] = s3[j] * dc3[j] + c3[j] * ds3[j]; c3[j] = nc3;
        }
        for (size_t j = nUnison; j < nParts; ++j) {
            const double e = env[j];
            if (e < 1.5e-4) continue;
            sum += e * s1[j];
            env[j] = e * envMul[j];

            const double nc1 = c1[j] * dc1[j] - s1[j] * ds1[j];
            s1[j] = s1[j] * dc1[j] + c1[j] * ds1[j]; c1[j] = nc1;
        }

        double knock = 0.0;
        if (hammerAmt > 0.01 && i < 2400) {
            const double n = nextLcgNoise(rng);
            hLp += (n - hLp) * hCut;
            hHp += (hLp - hHp) * 0.04;
            const double felt = (hLp - hHp) * std::exp(-t * 165.0) * 0.55;
            const double wood = std::sin(static_cast<double>(i) * woodW) * std::exp(-t * 95.0) * 0.14;
            knock = (felt + wood) * hammerAmt;
        }
        buf[static_cast<size_t>(i)] = sum * onset + knock;
    }
}

constexpr std::array<double, 9> selectOrganDrawbars(WaveTimbre timbre) noexcept {
    switch (timbre) {
        case WaveTimbre::OrganB3Full: return { 0.75, 0.55, 0.85, 0.65, 0.45, 0.55, 0.30, 0.35, 0.50 };
        case WaveTimbre::OrganB3Perc: return { 0.60, 0.35, 0.90, 0.55, 0.20, 0.30, 0.10, 0.12, 0.15 };
        case WaveTimbre::OrganRock:   return { 0.85, 0.75, 0.95, 0.80, 0.65, 0.70, 0.45, 0.50, 0.65 };
        case WaveTimbre::OrganPipe:   return { 0.60, 0.20, 0.85, 0.70, 0.45, 0.60, 0.35, 0.40, 0.45 };
        default:                      return { 0.20, 0.10, 0.80, 0.55, 0.45, 0.38, 0.30, 0.24, 0.18 };
    }
}

double lockRateToLoop(double desiredHz, int loopLen) noexcept {
    if (loopLen <= 0) {
        return desiredHz;
    }
    const double loopFreq = kSampleRate / static_cast<double>(loopLen);
    if (loopFreq > desiredHz * 1.5) {
        return 0.0; // Avoid forcing rapid audio-rate FM inside short loops
    }
    return std::max(1.0, std::round(desiredHz / loopFreq)) * loopFreq;
}

void renderTimbreBuffer(std::vector<double>& buf, WaveTimbre timbre,
                        double regMidi, double pianoDecayRate, double effF0, double maxHarmFreq,
                        int loopLen, bool isOneShot, bool stereoRight, bool softVelocity, uint32_t seed) {
    const int len = static_cast<int>(buf.size());
    const double w0 = kTwoPi * effF0 / kSampleRate;
    const double phaseBias = stereoRight ? 1.15 : 0.0;
    const double velBright = softVelocity ? 0.80 : 1.0;
    uint32_t rng = seed ^ 0x5A3C9E17u;

    switch (timbre) {
        case WaveTimbre::PianoGrandL:
        case WaveTimbre::PianoGrandR:
            synthAcousticPiano(buf, regMidi, effF0, maxHarmFreq, phaseBias, stereoRight,
                               0.86 * velBright, 0.58 * velBright, 1.0, 0.88 * pianoDecayRate, rng);
            return;
        case WaveTimbre::PianoDarkL:
        case WaveTimbre::PianoDarkR:
            synthAcousticPiano(buf, regMidi, effF0, maxHarmFreq, phaseBias, stereoRight,
                               0.52 * velBright, 0.36 * velBright, 0.95, 0.82, rng);
            return;
        case WaveTimbre::PianoBriteL:
        case WaveTimbre::PianoBriteR:
            synthAcousticPiano(buf, regMidi, effF0, maxHarmFreq, phaseBias, stereoRight,
                               1.00 * velBright, 0.78 * velBright, 1.08, 0.94, rng);
            return;
        case WaveTimbre::PianoNoHammer:
            synthAcousticPiano(buf, regMidi, effF0, maxHarmFreq, phaseBias, stereoRight,
                               0.75 * velBright, 0.0, 1.0, 0.82, rng);
            return;
        case WaveTimbre::PianoSoft:
            synthAcousticPiano(buf, regMidi, effF0, maxHarmFreq, phaseBias, stereoRight,
                               0.45 * velBright, 0.25 * velBright, 0.92, 0.78, rng);
            return;
        case WaveTimbre::PianoTap:
            synthAcousticPiano(buf, regMidi, effF0, maxHarmFreq, phaseBias, stereoRight,
                               0.92 * velBright, 1.05 * velBright, 1.05, 1.05, rng);
            return;
        case WaveTimbre::PianoStretch:
            synthAcousticPiano(buf, regMidi, effF0, maxHarmFreq, phaseBias, stereoRight,
                               0.88 * velBright, 0.65 * velBright, 2.2, 0.90, rng);
            return;
        case WaveTimbre::Spinet:
            synthAcousticPiano(buf, regMidi, effF0, maxHarmFreq, phaseBias, stereoRight,
                               0.98 * velBright, 0.72 * velBright, 1.8, 1.15, rng);
            return;

        case WaveTimbre::ToyPiano: {
            static constexpr double kRatios[] = { 1.0, 2.756, 5.404, 8.933, 13.34 };
            static constexpr double kAmps[]   = { 0.72, 0.42, 0.24, 0.14, 0.08 };
            static constexpr double kDecs[]   = { 2.6,  5.5,  11.0, 19.0, 28.0 };
            for (int i = 0; i < len; ++i) {
                const double t = static_cast<double>(i) / kSampleRate;
                const double onset = (i < 60) ? (static_cast<double>(i) / 60.0) : 1.0;
                double s = 0.0;
                for (int m = 0; m < 5; ++m) {
                    if (m == 0 || effF0 * kRatios[m] < maxHarmFreq) {
                        s += kAmps[m] * std::sin(kTwoPi * effF0 * kRatios[m] * t + phaseBias * m) * std::exp(-t * kDecs[m]);
                    }
                }
                const double clink = (i < 600) ? nextLcgNoise(rng) * 0.22 * std::exp(-t * 220.0) : 0.0;
                buf[static_cast<size_t>(i)] = (s + clink) * onset;
            }
            return;
        }

        case WaveTimbre::RhodesBrite:
        case WaveTimbre::RhodesDark:
        case WaveTimbre::RhodesSoft: {
            const double bark = ((timbre == WaveTimbre::RhodesBrite) ? 1.55
                              : (timbre == WaveTimbre::RhodesDark ? 0.95 : 0.55)) * velBright;
            const double tineAmt = ((timbre == WaveTimbre::RhodesBrite) ? 0.34
                                 : (timbre == WaveTimbre::RhodesDark ? 0.18 : 0.14)) * velBright;
            const bool allowH2 = effF0 * 2.0 < maxHarmFreq;
            const bool allowH3 = effF0 * 3.0 < maxHarmFreq;
            const bool allowT1 = effF0 * 6.27 < maxHarmFreq;
            const bool allowT2 = effF0 * 14.5 < maxHarmFreq;
            for (int i = 0; i < len; ++i) {
                const double t = static_cast<double>(i) / kSampleRate;
                const double onset = (i < 500) ? (1.0 - std::exp(-static_cast<double>(i) / 18.0)) : 1.0;
                const double bodyEnv = std::exp(-t * 1.15);
                const double barkEnv = std::exp(-t * 4.8);
                const double tineEnv = std::exp(-t * 13.5);
                const double p = static_cast<double>(i) * w0 + phaseBias * 0.3;

                double fork = 0.78 * std::sin(p) * bodyEnv;
                if (allowH2) fork += 0.26 * bark * std::sin(2.0 * p + 0.1) * barkEnv;
                if (allowH3) fork += 0.14 * bark * std::sin(3.0 * p) * std::exp(-t * 7.5);
                const double drive = (effF0 * 5.0 < maxHarmFreq) ? (0.45 * bark * barkEnv) : 0.0;
                fork = std::tanh(fork * (1.0 + drive) + 0.06 * barkEnv) - 0.06 * barkEnv;

                double tine = 0.0;
                if (allowT1) tine += 0.65 * std::sin(p * 6.27) * tineEnv;
                if (allowT2) tine += 0.35 * std::sin(p * 14.5) * std::exp(-t * 28.0);
                const double thump = (i < 1000) ? nextLcgNoise(rng) * 0.09 * std::exp(-t * 140.0) : 0.0;
                buf[static_cast<size_t>(i)] = (fork + tine * tineAmt + thump) * onset;
            }
            return;
        }

        case WaveTimbre::Wurly: {
            const double drive = (effF0 * 5.0 < maxHarmFreq) ? 1.45 : 1.0;
            for (int i = 0; i < len; ++i) {
                const double t = static_cast<double>(i) / kSampleRate;
                const double onset = (i < 400) ? (1.0 - std::exp(-static_cast<double>(i) / 15.0)) : 1.0;
                const double e1 = std::exp(-t * 1.35);
                const double e2 = std::exp(-t * 4.5);
                const double e3 = std::exp(-t * 10.5);
                const double p = static_cast<double>(i) * w0 + phaseBias * 0.2;

                double v = 0.68 * std::sin(p) * e1;
                if (effF0 * 2.0 < maxHarmFreq) v += 0.34 * std::sin(2.0 * p + 0.2) * e2;
                if (effF0 * 3.0 < maxHarmFreq) v += 0.26 * std::sin(3.0 * p) * e2;
                if (effF0 * 4.0 < maxHarmFreq) v += 0.16 * std::sin(4.0 * p) * e3;
                if (effF0 * 5.0 < maxHarmFreq) v += 0.14 * std::sin(5.0 * p) * e3;
                if (effF0 * 7.0 < maxHarmFreq) v += 0.08 * std::sin(7.0 * p) * std::exp(-t * 18.0);
                v = std::tanh(v * drive);
                const double click = (i < 800) ? nextLcgNoise(rng) * 0.14 * std::exp(-t * 190.0) : 0.0;
                buf[static_cast<size_t>(i)] = (v + click) * onset;
            }
            return;
        }

        case WaveTimbre::FmPiano:
        case WaveTimbre::FmTines: {
            const bool moreTine = (timbre == WaveTimbre::FmTines);
            // Smoothly taper FM modulation index toward maxHarmFreq so high zones (e.g. FmTines z6) do not alias.
            const double ratio = (effF0 * 14.0 < maxHarmFreq) ? 14.0
                               : (effF0 * 7.0 < maxHarmFreq)  ? 7.0
                               : (effF0 * 3.0 < maxHarmFreq)  ? 3.0 : 1.0;
            const double bodyHeadroom = std::clamp((maxHarmFreq - effF0 * 2.0) / std::max(effF0 * 3.0, 1.0), 0.0, 1.0);
            const double tineHeadroom = std::clamp((maxHarmFreq - effF0 * (ratio + 1.0)) / std::max(effF0 * (ratio * 0.6 + 1.0), 1.0), 0.0, 1.0);
            for (int i = 0; i < len; ++i) {
                const double t = static_cast<double>(i) / kSampleRate;
                const double onset = (i < 400) ? (1.0 - std::exp(-static_cast<double>(i) / 14.0)) : 1.0;
                const double p = static_cast<double>(i) * w0;
                const double pDet = p * (stereoRight ? 1.0014 : 0.9988);

                const double idxBody = (moreTine ? 1.6 : 2.3) * velBright * bodyHeadroom * std::exp(-t * 3.8);
                const double body = std::sin(p + idxBody * std::sin(p)) * std::exp(-t * 1.05);
                const double idxTine = (moreTine ? 3.2 : 2.2) * velBright * tineHeadroom * std::exp(-t * 11.5);
                const double tine = std::sin(pDet + idxTine * std::sin(pDet * ratio)) * std::exp(-t * (moreTine ? 3.2 : 4.8));
                buf[static_cast<size_t>(i)] = (0.68 * body + (moreTine ? 0.42 : 0.30) * tine) * onset;
            }
            return;
        }

        // Plucked strings use per-second damping (converted inside synthPluckedString) so high octaves sustain cleanly.
        case WaveTimbre::Clavinet:        synthPluckedString(buf, effF0, 0.62, 0.72 * velBright, 0.13, 1050.0, 0.35, 0.22, rng); return;
        case WaveTimbre::Harpsichord:     synthPluckedString(buf, effF0, 0.68, 0.88 * velBright, 0.11, 2200.0, 0.20, 0.0,  rng); return;
        case WaveTimbre::NylonGuitar:     synthPluckedString(buf, effF0, 0.55, 0.34 * velBright, 0.22,  195.0, 0.55, 0.0,  rng); return;
        case WaveTimbre::SteelGuitar:     synthPluckedString(buf, effF0, 0.72, 0.76 * velBright, 0.17,  230.0, 0.42, 0.0,  rng); return;
        case WaveTimbre::CleanGuitar:     synthPluckedString(buf, effF0, 0.74, 0.62 * velBright, 0.20,  620.0, 0.18, 0.08, rng); return;
        case WaveTimbre::MutedGuitar:     synthPluckedString(buf, effF0, 0.05, 0.28 * velBright, 0.25,  420.0, 0.25, 0.05, rng); return;
        case WaveTimbre::OverdriveGuitar: synthPluckedString(buf, effF0, 0.82, 0.78 * velBright, 0.16,  850.0, 0.25, 0.65, rng); return;
        case WaveTimbre::DistGuitar:      synthPluckedString(buf, effF0, 0.86, 0.88 * velBright, 0.14, 1100.0, 0.28, 1.35, rng); return;
        case WaveTimbre::Harp:            synthPluckedString(buf, effF0, 0.78, 0.48 * velBright, 0.32,  310.0, 0.30, 0.0,  rng); return;
        case WaveTimbre::Sitar:           synthPluckedString(buf, effF0, 0.76, 0.92 * velBright, 0.08, 1650.0, 0.55, 0.38, rng); return;
        case WaveTimbre::Koto:            synthPluckedString(buf, effF0, 0.50, 0.78 * velBright, 0.14,  920.0, 0.35, 0.0,  rng); return;
        case WaveTimbre::UprightBass:     synthPluckedString(buf, effF0, 0.64, 0.22 * velBright, 0.28,  115.0, 0.70, 0.0,  rng); return;
        case WaveTimbre::FingerBass:      synthPluckedString(buf, effF0, 0.78, 0.42 * velBright, 0.24,  150.0, 0.35, 0.05, rng); return;
        case WaveTimbre::PickBass:        synthPluckedString(buf, effF0, 0.80, 0.74 * velBright, 0.14,  380.0, 0.25, 0.12, rng); return;
        case WaveTimbre::SlapBass:        synthPluckedString(buf, effF0, 0.76, 0.92 * velBright, 0.09, 1400.0, 0.40, 0.28, rng); return;
        case WaveTimbre::Pizzicato:       synthPluckedString(buf, effF0, 0.14, 0.36 * velBright, 0.26,  260.0, 0.65, 0.0,  rng); return;

        case WaveTimbre::Marimba:
        case WaveTimbre::Vibes:
        case WaveTimbre::Xylophone:
        case WaveTimbre::Celesta:
        case WaveTimbre::TubularBell:
        case WaveTimbre::Glockenspiel: {
            const bool isBell = (timbre == WaveTimbre::TubularBell || timbre == WaveTimbre::Glockenspiel);
            const bool isWood = (timbre == WaveTimbre::Marimba || timbre == WaveTimbre::Xylophone);
            const std::array<double, 5> mr = isBell ? std::array<double, 5>{ 1.0, 2.0, 2.40, 2.99, 4.03 }
                                           : isWood ? std::array<double, 5>{ 1.0, 3.98, 9.6, 2.0, 5.2 }
                                                    : std::array<double, 5>{ 1.0, 4.0, 9.9, 2.0, 6.2 };
            const std::array<double, 5> ma = isBell ? std::array<double, 5>{ 0.65, 0.45, 0.38, 0.28, 0.20 }
                                           : isWood ? std::array<double, 5>{ 0.85, 0.28, 0.10, 0.04, 0.02 }
                                                    : std::array<double, 5>{ 0.82, 0.24, 0.12, 0.10, 0.06 };
            const std::array<double, 5> md = isBell ? std::array<double, 5>{ 0.9, 1.6, 2.4, 3.8, 5.5 }
                                           : isWood ? std::array<double, 5>{ 4.5, 18.0, 38.0, 12.0, 30.0 }
                                                    : std::array<double, 5>{ 1.3, 4.5, 11.0, 3.0, 8.0 };
            const bool tinyLoop = (!isOneShot && len < 2048);
            for (int i = 0; i < len; ++i) {
                const double t = static_cast<double>(i) / kSampleRate;
                const double onset = (!tinyLoop && i < 48) ? (static_cast<double>(i) / 48.0) : 1.0;
                double s = 0.0;
                for (int m = 0; m < 5; ++m) {
                    const double ratio = mr[static_cast<size_t>(m)];
                    if (m == 0 || effF0 * ratio < maxHarmFreq) {
                        const double e = tinyLoop ? 1.0 : std::exp(-t * md[static_cast<size_t>(m)]);
                        s += ma[static_cast<size_t>(m)] * std::sin(static_cast<double>(i) * w0 * ratio) * e;
                    }
                }
                const double mallet = (!tinyLoop && i < 700)
                    ? nextLcgNoise(rng) * (isWood ? 0.24 : 0.12) * std::exp(-t * 210.0) : 0.0;
                buf[static_cast<size_t>(i)] = (s + mallet) * onset;
            }
            return;
        }

        case WaveTimbre::OrganB3Full:
        case WaveTimbre::OrganB3Perc:
        case WaveTimbre::OrganRock:
        case WaveTimbre::OrganPipe:
        case WaveTimbre::Accordion: {
            const std::array<double, 9> bars = selectOrganDrawbars(timbre);

            const double baseRotHz = (timbre == WaveTimbre::Accordion) ? 3.8
                                   : (timbre == WaveTimbre::OrganRock) ? 5.2 : 1.4;
            const double rotHz = lockRateToLoop(baseRotHz, loopLen);
            const double rotDepth = (timbre == WaveTimbre::Accordion) ? 0.004 : 0.0018;
            const bool hasClick = (timbre == WaveTimbre::OrganB3Full
                                || timbre == WaveTimbre::OrganB3Perc
                                || timbre == WaveTimbre::OrganRock);
            // Integrate instantaneous frequency so vibrato depth stays constant over time (fixes C3).
            double phase = 0.0;
            double percPhase = 0.0;
            for (int i = 0; i < len; ++i) {
                const double t = static_cast<double>(i) / kSampleRate;
                const double rot = rotDepth * std::sin(kTwoPi * rotHz * t + (timbre == WaveTimbre::Accordion ? 0.0 : phaseBias));
                const double p = phase;
                phase += w0 * (1.0 + rot);
                const double pp = percPhase;
                percPhase += w0 * 3.0;

                double s = 0.0;
                for (int b = 0; b < 9; ++b) {
                    const double amp = bars[static_cast<size_t>(b)];
                    if (amp > 0.0 && (b == 2 || effF0 * kDrawRatios[b] < maxHarmFreq)) {
                        s += amp * std::sin(p * kDrawRatios[b] + static_cast<double>(b) * 0.4);
                    }
                }
                if (timbre == WaveTimbre::OrganB3Perc && effF0 * 3.0 < maxHarmFreq) {
                    s += 0.65 * std::sin(pp) * std::exp(-t * 14.0);
                }
                if (hasClick && i < 400) {
                    s += nextLcgNoise(rng) * 0.22 * std::exp(-t * 320.0);
                }
                if (timbre == WaveTimbre::OrganPipe && i < 4000) {
                    s += nextLcgNoise(rng) * 0.07 * std::exp(-t * 28.0);
                }
                if (timbre == WaveTimbre::OrganRock) {
                    s = std::tanh(s * 0.72);
                }
                buf[static_cast<size_t>(i)] = s * 0.38;
            }
            return;
        }

        case WaveTimbre::FretlessBass: {
            double phase = 0.0;
            for (int i = 0; i < len; ++i) {
                const double t = static_cast<double>(i) / kSampleRate;
                const double vib = 0.003 * std::sin(kTwoPi * 4.5 * t) * (1.0 - std::exp(-t * 4.0));
                const double p = phase;
                phase += w0 * (1.0 + vib);
                const double mwah = std::exp(-std::pow((t - 0.14) / 0.18, 2.0));
                double v = 0.72 * std::sin(p) * std::exp(-t * 0.9);
                if (effF0 * 2.0 < maxHarmFreq) v += (0.28 + 0.25 * mwah) * std::sin(2.0 * p) * std::exp(-t * 1.4);
                if (effF0 * 3.0 < maxHarmFreq) v += (0.14 + 0.18 * mwah) * std::sin(3.0 * p) * std::exp(-t * 2.2);
                if (effF0 * 4.0 < maxHarmFreq) v += 0.08 * std::sin(4.0 * p) * std::exp(-t * 3.5);
                buf[static_cast<size_t>(i)] = v;
            }
            return;
        }

        case WaveTimbre::StringsEnsemble:
        case WaveTimbre::StringsSolo: {
            const int voices = (timbre == WaveTimbre::StringsEnsemble) ? 5 : 1;
            static constexpr double kDet[5] = { 1.0, 1.0038, 0.9964, 1.0072, 0.9931 };
            const double vibRate = lockRateToLoop(5.2, loopLen);
            const int maxH = std::min(14, std::max(1, static_cast<int>(maxHarmFreq / effF0)));
            std::array<double, 5> vPhase{};
            std::array<double, 14> hGain{};
            for (int h = 1; h <= maxH; ++h) {
                const double fk = effF0 * static_cast<double>(h);
                const double body = 1.0 + 0.35 * std::exp(-std::pow((fk - 500.0) / 280.0, 2.0))
                                        + 0.25 * std::exp(-std::pow((fk - 2200.0) / 900.0, 2.0));
                hGain[static_cast<size_t>(h - 1)] = (1.0 / static_cast<double>(h)) * body;
            }
            for (int i = 0; i < len; ++i) {
                const double t = static_cast<double>(i) / kSampleRate;
                // Continuous bow envelope without step cutoff at i=4800 (fixes C5).
                const double bowEnv = 1.0 - std::exp(-t * 14.0);
                double sum = 0.0;
                for (int v = 0; v < voices; ++v) {
                    const double vib = 0.0045 * std::sin(kTwoPi * vibRate * t + static_cast<double>(v) * 1.3 + phaseBias);
                    const double p = vPhase[static_cast<size_t>(v)];
                    vPhase[static_cast<size_t>(v)] += w0 * kDet[v] * (1.0 + vib);
                    double vs = 0.0;
                    for (int h = 1; h <= maxH; ++h) {
                        vs += hGain[static_cast<size_t>(h - 1)] * std::sin(static_cast<double>(h) * p + static_cast<double>(v) * 0.7 * h);
                    }
                    sum += vs;
                }
                buf[static_cast<size_t>(i)] = (sum / static_cast<double>(voices)) * 0.55 * bowEnv;
            }
            return;
        }

        case WaveTimbre::BrassSection:
        case WaveTimbre::Trumpet:
        case WaveTimbre::FrenchHorn:
        case WaveTimbre::SynthBrass: {
            const int maxH = std::min(14, std::max(1, static_cast<int>(maxHarmFreq / effF0)));
            const double hornWarmth = (timbre == WaveTimbre::FrenchHorn) ? 0.55 : 1.0;
            const double bloomRate = (timbre == WaveTimbre::SynthBrass) ? 26.0 : 18.0;
            const bool layered = (timbre == WaveTimbre::BrassSection || timbre == WaveTimbre::SynthBrass);
            double phase = 0.0;
            double phase2 = 0.0;
            for (int i = 0; i < len; ++i) {
                const double t = static_cast<double>(i) / kSampleRate;
                const double bloom = 1.0 - std::exp(-t * bloomRate);
                // Smoothly decaying, phase-integrated lip-slur attack without cutoff jump at i=1200 (fixes C5).
                const double blip = std::exp(-t * 45.0) * 0.015;
                const double p = phase;
                const double p2 = phase2;
                phase += w0 * (1.0 - blip);
                phase2 += w0 * 1.0032 * (1.0 - blip);
                double s = 0.0;
                for (int h = 1; h <= maxH; ++h) {
                    const double fk = effF0 * static_cast<double>(h);
                    const double formant = std::exp(-std::pow((fk - 1250.0 * hornWarmth) / 950.0, 2.0)) * 0.7 + 0.35;
                    const double hEnv = (h == 1) ? 1.0 : std::pow(bloom, 0.55 + static_cast<double>(h) * 0.14);
                    const double a = (1.0 / std::pow(static_cast<double>(h), 0.75)) * formant * hEnv;
                    s += a * (std::sin(static_cast<double>(h) * p) + (layered ? 0.65 * std::sin(static_cast<double>(h) * p2 + 0.8) : 0.0));
                }
                buf[static_cast<size_t>(i)] = s * 0.36;
            }
            return;
        }

        case WaveTimbre::Flute: {
            const double vibRate = lockRateToLoop(5.0, loopLen);
            const bool allowH2 = effF0 * 2.0 < maxHarmFreq;
            const bool allowH3 = effF0 * 3.0 < maxHarmFreq;
            double lp = 0.0;
            double phase = 0.0;
            for (int i = 0; i < len; ++i) {
                const double t = static_cast<double>(i) / kSampleRate;
                const double vib = 0.0045 * std::sin(kTwoPi * vibRate * t) * (1.0 - std::exp(-t * 3.5));
                const double p = phase;
                phase += w0 * (1.0 + vib);
                const double n = nextLcgNoise(rng);
                lp += (n - lp) * 0.32;
                const double chiff = (n - lp) * (0.04 + 0.16 * std::exp(-t * 24.0));
                double tone = 0.76 * std::sin(p);
                if (allowH2) tone += 0.22 * std::sin(2.0 * p);
                if (allowH3) tone += 0.06 * std::sin(3.0 * p);
                buf[static_cast<size_t>(i)] = tone * (1.0 - std::exp(-t * 28.0)) + chiff;
            }
            return;
        }

        case WaveTimbre::Clarinet: {
            for (int i = 0; i < len; ++i) {
                const double t = static_cast<double>(i) / kSampleRate;
                const double p = static_cast<double>(i) * w0;
                const double env = 1.0 - std::exp(-t * 35.0);
                double s = 0.72 * std::sin(p);
                if (effF0 * 2.0 < maxHarmFreq) s += 0.05 * std::sin(2.0 * p);
                if (effF0 * 3.0 < maxHarmFreq) s += 0.36 * std::sin(3.0 * p);
                if (effF0 * 5.0 < maxHarmFreq) s += 0.18 * std::sin(5.0 * p);
                if (effF0 * 7.0 < maxHarmFreq) s += 0.09 * std::sin(7.0 * p);
                buf[static_cast<size_t>(i)] = s * 0.68 * env;
            }
            return;
        }

        case WaveTimbre::Saxophone: {
            const int maxH = std::min(12, std::max(1, static_cast<int>(maxHarmFreq / effF0)));
            const double vibRate = lockRateToLoop(5.4, loopLen);
            double phase = 0.0;
            for (int i = 0; i < len; ++i) {
                const double t = static_cast<double>(i) / kSampleRate;
                const double vib = 0.005 * std::sin(kTwoPi * vibRate * t) * (1.0 - std::exp(-t * 3.0));
                const double p = phase;
                phase += w0 * (1.0 + vib);
                double s = 0.0;
                for (int h = 1; h <= maxH; ++h) {
                    const double fk = effF0 * static_cast<double>(h);
                    const double form = 0.35 + 0.8 * std::exp(-std::pow((fk - 900.0) / 550.0, 2.0));
                    s += (1.0 / std::pow(static_cast<double>(h), 0.8)) * form * std::sin(static_cast<double>(h) * p);
                }
                buf[static_cast<size_t>(i)] = s * 0.55 * (1.0 - std::exp(-t * 26.0));
            }
            return;
        }

        case WaveTimbre::SuperSaw:
        case WaveTimbre::AnalogSaw:
        case WaveTimbre::WarmPad: {
            const int nv = (timbre == WaveTimbre::AnalogSaw) ? 2 : 5;
            static constexpr double kDet[5] = { 1.0, 1.0052, 0.9949, 1.0104, 0.9897 };
            const int maxH = std::min(16, std::max(1, static_cast<int>(maxHarmFreq / effF0)));
            const double roll = (timbre == WaveTimbre::WarmPad) ? 1.45 : 1.0;
            for (int i = 0; i < len; ++i) {
                double s = 0.0;
                for (int v = 0; v < nv; ++v) {
                    const double p = static_cast<double>(i) * w0 * kDet[v] + static_cast<double>(v) * 1.1 + phaseBias;
                    for (int h = 1; h <= maxH; ++h) {
                        s += (((h & 1) ? 1.0 : -1.0) / std::pow(static_cast<double>(h), roll)) * std::sin(static_cast<double>(h) * p);
                    }
                }
                buf[static_cast<size_t>(i)] = (s / static_cast<double>(nv)) * 0.62;
            }
            return;
        }

        case WaveTimbre::SoftRez: {
            const int maxH = std::min(16, std::max(1, static_cast<int>(maxHarmFreq / effF0)));
            double lp1 = 0.0, lp2 = 0.0;
            for (int i = 0; i < len; ++i) {
                const double t = static_cast<double>(i) / kSampleRate;
                const double p = static_cast<double>(i) * w0;
                double s = 0.0;
                for (int h = 1; h <= maxH; ++h) {
                    s += (1.0 / static_cast<double>(h)) * std::sin(static_cast<double>(h) * p);
                }
                const double sweep = 0.12 + 0.38 * std::exp(-t * 3.5);
                const double fb = std::clamp(lp2 * 2.4, -1.8, 1.8);
                lp1 += ((s - fb) - lp1) * sweep;
                lp2 += (lp1 - lp2) * sweep;
                buf[static_cast<size_t>(i)] = std::tanh(lp2 * 0.9);
            }
            return;
        }

        case WaveTimbre::FormantWave:
        case WaveTimbre::ChoirAah:
        case WaveTimbre::ChoirOoh: {
            const double f1 = (timbre == WaveTimbre::ChoirOoh) ? 320.0 : 730.0;
            const double f2 = (timbre == WaveTimbre::ChoirOoh) ? 870.0 : 1120.0;
            const double f3 = 2480.0;
            const int maxH = std::min(22, std::max(1, static_cast<int>(maxHarmFreq / effF0)));
            std::array<double, 22> hGain{};
            for (int h = 1; h <= maxH; ++h) {
                const double fk = effF0 * static_cast<double>(h);
                const double g = std::exp(-std::pow((fk - f1) / 140.0, 2.0))
                               + 0.75 * std::exp(-std::pow((fk - f2) / 220.0, 2.0))
                               + 0.35 * std::exp(-std::pow((fk - f3) / 360.0, 2.0));
                hGain[static_cast<size_t>(h - 1)] = (g > 0.02 || h == 1) ? std::max(g, (h == 1) ? 0.1 : 0.0) : 0.0;
            }
            for (int i = 0; i < len; ++i) {
                const double t = static_cast<double>(i) / kSampleRate;
                const double p1 = static_cast<double>(i) * w0;
                const double p2 = static_cast<double>(i) * w0 * 1.0042 + 1.2;
                const double p3 = static_cast<double>(i) * w0 * 0.9961 + 2.4;
                double s = 0.0;
                for (int h = 1; h <= maxH; ++h) {
                    const double g = hGain[static_cast<size_t>(h - 1)];
                    if (g > 0.0) {
                        s += g * (std::sin(static_cast<double>(h) * p1)
                                + 0.7 * std::sin(static_cast<double>(h) * p2)
                                + 0.7 * std::sin(static_cast<double>(h) * p3));
                    }
                }
                const double breath = nextLcgNoise(rng) * 0.025;
                buf[static_cast<size_t>(i)] = (s * 0.26 + breath) * (1.0 - std::exp(-t * 14.0));
            }
            return;
        }

        case WaveTimbre::NoiseWind:
        case WaveTimbre::SfxSweep: {
            double lp = 0.0;
            double phase = 0.0;
            for (int i = 0; i < len; ++i) {
                const double t = static_cast<double>(i) / kSampleRate;
                lp += (nextLcgNoise(rng) - lp) * (0.08 + 0.35 * std::exp(-t * 3.0));
                const double p = phase;
                phase += w0 * (1.0 + 0.6 * std::exp(-t * 6.0));
                buf[static_cast<size_t>(i)] = lp * 0.75 + 0.30 * std::sin(p);
            }
            return;
        }

        case WaveTimbre::DrumKick:
            for (int i = 0; i < len; ++i) {
                const double t = static_cast<double>(i) / kSampleRate;
                const double env = std::exp(-t * 11.5);
                const double ph = kTwoPi * (48.0 * t + (190.0 / 48.0) * (1.0 - std::exp(-t * 48.0)));
                const double beater = (i < 600) ? nextLcgNoise(rng) * 0.32 * std::exp(-t * 280.0) : 0.0;
                buf[static_cast<size_t>(i)] = std::tanh((std::sin(ph) * 1.05 + beater) * env);
            }
            return;

        case WaveTimbre::DrumSnare: {
            double hp = 0.0;
            for (int i = 0; i < len; ++i) {
                const double t = static_cast<double>(i) / kSampleRate;
                const double shell = (std::sin(kTwoPi * (185.0 * t + 0.35 * (1.0 - std::exp(-t * 60.0)))) * 0.65
                                    + std::sin(kTwoPi * 330.0 * t) * 0.25) * std::exp(-t * 22.0);
                const double n = nextLcgNoise(rng);
                hp += (n - hp) * 0.12;
                const double wires = (n - hp) * std::exp(-t * 13.5) * 0.85;
                buf[static_cast<size_t>(i)] = std::tanh(shell + wires);
            }
            return;
        }

        case WaveTimbre::DrumTom:
            for (int i = 0; i < len; ++i) {
                const double t = static_cast<double>(i) / kSampleRate;
                const double env = std::exp(-t * 9.5);
                const double fBase = std::clamp(effF0 * 0.45, 75.0, 260.0);
                const double ph = kTwoPi * (fBase * t + (fBase * 0.85 / 26.0) * (1.0 - std::exp(-t * 26.0)));
                const double stick = (i < 600) ? nextLcgNoise(rng) * 0.22 * std::exp(-t * 260.0) : 0.0;
                buf[static_cast<size_t>(i)] = (std::sin(ph) * 0.90 + 0.18 * std::sin(ph * 1.59) * std::exp(-t * 18.0) + stick) * env;
            }
            return;

        case WaveTimbre::DrumHatClosed:
        case WaveTimbre::DrumHatOpen:
        case WaveTimbre::DrumCrash: {
            // Band-limited additive odd harmonics replace naive aliasing squares (fixes N12).
            static constexpr double kMetalHz[6] = { 296.0, 417.0, 563.0, 741.0, 987.0, 1324.0 };
            const double decay = (timbre == WaveTimbre::DrumHatClosed) ? 38.0
                               : (timbre == WaveTimbre::DrumHatOpen)   ? 7.5 : 3.2;
            const double hatCeiling = std::min(kMaxHarmCeilingHz, maxHarmFreq);
            double hp = 0.0;
            for (int i = 0; i < len; ++i) {
                const double t = static_cast<double>(i) / kSampleRate;
                double m = 0.0;
                for (double fh : kMetalHz) {
                    const double base = fh * 6.0;
                    for (int h = 1; h <= 7 && base * static_cast<double>(h) < hatCeiling; h += 2) {
                        m += (0.16 / static_cast<double>(h)) * std::sin(kTwoPi * base * static_cast<double>(h) * t);
                    }
                }
                const double raw = m * 0.55 + nextLcgNoise(rng) * 0.65;
                hp += (raw - hp) * 0.35;
                buf[static_cast<size_t>(i)] = (raw - hp) * std::exp(-t * decay);
            }
            return;
        }

        case WaveTimbre::DrumPerc:
            for (int i = 0; i < len; ++i) {
                const double t = static_cast<double>(i) / kSampleRate;
                const double f = 220.0 + static_cast<double>(seed % 7u) * 58.0;
                buf[static_cast<size_t>(i)] = (std::sin(kTwoPi * f * t) * 0.72
                    + 0.32 * std::sin(kTwoPi * f * 1.48 * t)
                    + nextLcgNoise(rng) * 0.20 * std::exp(-t * 80.0)) * std::exp(-t * 17.0);
            }
            return;

        case WaveTimbre::HatBeatLoop: {
            const int stepLen = std::max(1, len / 4);
            const int fadeIn = std::min(32, std::max(1, stepLen / 8));
            const int fadeOut = std::min(64, std::max(1, stepLen / 4));
            double hp = 0.0;
            for (int i = 0; i < len; ++i) {
                const int sub = i % stepLen;
                const double st = static_cast<double>(sub) / kSampleRate;
                const double accent = (((i / stepLen) % 2) == 0) ? 1.0 : 0.55;
                const double raw = nextLcgNoise(rng) * 0.75 + std::sin(kTwoPi * 4850.0 * st) * 0.25;
                hp += (raw - hp) * 0.35;
                double env = std::exp(-st * 42.0) * accent;
                if (sub < fadeIn) {
                    env *= static_cast<double>(sub) / static_cast<double>(fadeIn);
                }
                if (sub >= stepLen - fadeOut) {
                    env *= static_cast<double>(stepLen - 1 - sub) / static_cast<double>(fadeOut);
                }
                if (i >= len - fadeOut) {
                    env *= static_cast<double>(len - 1 - i) / static_cast<double>(fadeOut);
                }
                buf[static_cast<size_t>(i)] = (raw - hp) * env;
            }
            return;
        }

        // Every wave with one of these hints has a recipe
        case WaveTimbre::OrganJazz:
        case WaveTimbre::SynthBass:
        case WaveTimbre::PwmPulse:
        case WaveTimbre::SyncLead:
        case WaveTimbre::SoftChirp:
        case WaveTimbre::DigitalBell:
        case WaveTimbre::TriangleWave:
        case WaveTimbre::SineWave:
        case WaveTimbre::SilentNull:
            return;
    }
}

void writeWaveHeader(std::vector<uint16_t>& words, uint32_t cursor, int groupId, int waveIdx,
                     const std::string& name10, const WavePlan& plan,
                     const std::vector<uint32_t>& startAddrs) {
    const int nz = static_cast<int>(plan.splits.size());
    const int nv = plan.numVelLayers;
    const uint32_t keySplitWords = static_cast<uint32_t>((nz + 1) >> 1);

    words[cursor + 0u] = makeWaveId(groupId, waveIdx);
    for (int c = 0; c < 5; ++c) {
        const uint8_t c0 = static_cast<uint8_t>(name10[static_cast<size_t>(c * 2)]);
        const uint8_t c1 = static_cast<uint8_t>(name10[static_cast<size_t>(c * 2 + 1)]);
        words[cursor + 1u + static_cast<uint32_t>(c)] = static_cast<uint16_t>((static_cast<uint16_t>(c0) << 8) | c1);
    }
    words[cursor + 6u] = static_cast<uint16_t>((((nz - 1) & 0xFF) << 8) | ((nv - 1) & 0xFF));
    words[cursor + 7u] = plan.velSplitWord;

    for (uint32_t kw = 0u; kw < keySplitWords; ++kw) {
        const int b0Idx = static_cast<int>(kw * 2u);
        const int b1Idx = b0Idx + 1;
        const uint8_t b0 = (b0Idx < nz) ? plan.splits[static_cast<size_t>(b0Idx)] : 0x00u;
        const uint8_t b1 = (b1Idx < nz) ? plan.splits[static_cast<size_t>(b1Idx)] : 0x00u;
        words[cursor + 8u + kw] = static_cast<uint16_t>((static_cast<uint16_t>(b0) << 8) | b1);
    }

    const uint32_t descBase = cursor + 8u + keySplitWords;
    for (size_t d = 0u; d < plan.descs.size(); ++d) {
        const WaveEmitDesc& desc = plan.descs[d];
        const uint32_t startAddr = startAddrs[d];
        const uint32_t loopOff = desc.headerLoopOff & 0x3FFFFu;
        const uint32_t endAddr = startAddr + desc.headerLen;
        const uint32_t dOff = descBase + static_cast<uint32_t>(d) * 6u;
        words[dOff + 0u] = encodeRootWord(desc.rootMidi);
        words[dOff + 1u] = static_cast<uint16_t>((desc.gainBits & 0x00FCu) | ((loopOff >> 16) & 0x0003u));
        words[dOff + 2u] = static_cast<uint16_t>(loopOff & 0xFFFFu);
        words[dOff + 3u] = static_cast<uint16_t>(endAddr & 0xFFFFu);
        words[dOff + 4u] = static_cast<uint16_t>((((endAddr >> 16) & 0x7Fu) << 8) | ((startAddr >> 16) & 0x7Fu));
        words[dOff + 5u] = static_cast<uint16_t>(startAddr & 0xFFFFu);
    }
}

size_t hashZoneKey(uint64_t key, size_t mask) noexcept {
    key ^= key >> 30;
    key *= 0xBF58476D1CE4E5B9ULL;
    key ^= key >> 27;
    key *= 0x94D049BB133111EBULL;
    key ^= key >> 31;
    return static_cast<size_t>(key) & mask;
}

constexpr bool shouldShiftBackward(size_t hole, size_t next, size_t home) noexcept {
    return ((next > hole) && (home <= hole || home > next))
        || ((next < hole) && (home <= hole && home > next));
}

} // namespace

bool Qs61SoundRom::FixedKeySet::contains(uint64_t key) const noexcept {
    if (key == kEmpty || slots.empty()) return false;
    const size_t mask = slots.size() - 1u;
    size_t idx = hashZoneKey(key, mask);
    for (size_t probe = 0; probe < slots.size(); ++probe) {
        const uint64_t cur = slots[idx];
        if (cur == kEmpty) return false;
        if (cur == key) return true;
        idx = (idx + 1u) & mask;
    }
    return false;
}

void Qs61SoundRom::FixedKeySet::insert(uint64_t key) noexcept {
    if (key == kEmpty || slots.empty()) return;
    const size_t mask = slots.size() - 1u;
    size_t idx = hashZoneKey(key, mask);
    for (size_t probe = 0; probe < slots.size(); ++probe) {
        const uint64_t cur = slots[idx];
        if (cur == key) return;
        if (cur == kEmpty) {
            slots[idx] = key;
            return;
        }
        idx = (idx + 1u) & mask;
    }
}

void Qs61SoundRom::FixedKeySet::erase(uint64_t key) noexcept {
    if (key == kEmpty || slots.empty()) return;
    const size_t mask = slots.size() - 1u;
    size_t idx = hashZoneKey(key, mask);
    for (size_t probe = 0; probe < slots.size(); ++probe) {
        const uint64_t cur = slots[idx];
        if (cur == kEmpty) return;
        if (cur == key) break;
        idx = (idx + 1u) & mask;
        if (probe + 1u == slots.size()) return;
    }
    // Backward-shift deletion keeps probe chains intact without tombstones.
    size_t hole = idx;
    size_t next = (hole + 1u) & mask;
    for (size_t step = 0; step < slots.size() && slots[next] != kEmpty; ++step) {
        const size_t home = hashZoneKey(slots[next], mask);
        if (shouldShiftBackward(hole, next, home)) {
            slots[hole] = slots[next];
            hole = next;
        }
        next = (next + 1u) & mask;
    }
    slots[hole] = kEmpty;
}

Qs61SoundRom::Qs61SoundRom()
    : virtualHeaderWords_(kVirtualHeaderWordCount, 0u),
      cacheSlots_(kMaxCacheEntries),
      cacheHash_(kCacheHashSize, -1),
      pendingRing_(kMaxPendingJobs) {
    localCompleted_.reserve(kMaxPendingJobs);
    localRetire_.reserve(kMaxPendingJobs);
    readyQueue_.reserve(kMaxPendingJobs);
    retireQueue_.reserve(kMaxPendingJobs);
    initCachePool();
}

Qs61SoundRom::~Qs61SoundRom() {
    {
        std::lock_guard<std::mutex> lock(queueMutex_);
        stopWorker_ = true;
        workEpoch_.fetch_add(1u, std::memory_order_acq_rel);
        pendingHead_ = 0u;
        pendingTail_ = 0u;
        pendingCount_ = 0u;
        inFlightKeys_.clear();
    }
    queueCv_.notify_all();
    if (workerThread_.joinable()) {
        workerThread_.join();
    }
    localRetire_.clear();
    retireQueue_.clear();
}

void Qs61SoundRom::initCachePool() noexcept {
    lruHead_ = -1;
    lruTail_ = -1;
    freeHead_ = 0;
    cacheCount_ = 0u;
    std::fill(cacheHash_.begin(), cacheHash_.end(), static_cast<int16_t>(-1));
    for (size_t i = 0; i < cacheSlots_.size(); ++i) {
        cacheSlots_[i] = CacheSlot{};
        cacheSlots_[i].next = (i + 1u < cacheSlots_.size()) ? static_cast<int16_t>(i + 1u) : static_cast<int16_t>(-1);
    }
}

int16_t Qs61SoundRom::findCacheSlot(uint64_t key) const noexcept {
    const size_t mask = cacheHash_.size() - 1u;
    size_t idx = hashZoneKey(key, mask);
    for (size_t probe = 0; probe < cacheHash_.size(); ++probe) {
        const int16_t slot = cacheHash_[idx];
        if (slot < 0) return -1;
        if (cacheSlots_[static_cast<size_t>(slot)].key == key) return slot;
        idx = (idx + 1u) & mask;
    }
    return -1;
}

void Qs61SoundRom::insertCacheHash(uint64_t key, int16_t slotIdx) noexcept {
    const size_t mask = cacheHash_.size() - 1u;
    size_t idx = hashZoneKey(key, mask);
    for (size_t probe = 0; probe < cacheHash_.size(); ++probe) {
        if (cacheHash_[idx] < 0) {
            cacheHash_[idx] = slotIdx;
            return;
        }
        idx = (idx + 1u) & mask;
    }
}

void Qs61SoundRom::eraseCacheHash(uint64_t key) noexcept {
    const size_t mask = cacheHash_.size() - 1u;
    size_t idx = hashZoneKey(key, mask);
    for (size_t probe = 0; probe < cacheHash_.size(); ++probe) {
        const int16_t slot = cacheHash_[idx];
        if (slot < 0) return;
        if (cacheSlots_[static_cast<size_t>(slot)].key == key) break;
        idx = (idx + 1u) & mask;
        if (probe + 1u == cacheHash_.size()) return;
    }
    size_t hole = idx;
    size_t next = (hole + 1u) & mask;
    for (size_t step = 0; step < cacheHash_.size() && cacheHash_[next] >= 0; ++step) {
        const uint64_t nextKey = cacheSlots_[static_cast<size_t>(cacheHash_[next])].key;
        const size_t home = hashZoneKey(nextKey, mask);
        if (shouldShiftBackward(hole, next, home)) {
            cacheHash_[hole] = cacheHash_[next];
            hole = next;
        }
        next = (next + 1u) & mask;
    }
    cacheHash_[hole] = -1;
}

void Qs61SoundRom::moveSlotToFront(int16_t slotIdx) noexcept {
    if (slotIdx < 0 || slotIdx == lruHead_) return;
    CacheSlot& s = cacheSlots_[static_cast<size_t>(slotIdx)];
    if (s.prev >= 0) cacheSlots_[static_cast<size_t>(s.prev)].next = s.next;
    if (s.next >= 0) cacheSlots_[static_cast<size_t>(s.next)].prev = s.prev;
    if (slotIdx == lruTail_) lruTail_ = s.prev;
    s.prev = -1;
    s.next = lruHead_;
    if (lruHead_ >= 0) cacheSlots_[static_cast<size_t>(lruHead_)].prev = slotIdx;
    lruHead_ = slotIdx;
    if (lruTail_ < 0) lruTail_ = slotIdx;
}

void Qs61SoundRom::retireEntry(SynthWaveCacheEntry&& entry) noexcept {
    if (entry.samples.empty()) return;
    if (!allowSyncSynthesis_ && workerThread_.joinable() && localRetire_.size() < localRetire_.capacity()) {
        localRetire_.push_back(std::move(entry));
    }
}

void Qs61SoundRom::flushRetireQueueLocked(bool& shouldNotify) noexcept {
    if (localRetire_.empty()) return;
    while (!localRetire_.empty() && retireQueue_.size() < retireQueue_.capacity()) {
        retireQueue_.push_back(std::move(localRetire_.back()));
        localRetire_.pop_back();
        shouldNotify = true;
    }
}

void Qs61SoundRom::bumpGeneration(std::atomic<uint32_t>& gen) noexcept {
    uint32_t cur = gen.load(std::memory_order_relaxed);
    uint32_t next = 1u;
    do {
        next = (cur + 1u == 0u) ? 1u : (cur + 1u);
    } while (!gen.compare_exchange_weak(cur, next, std::memory_order_acq_rel, std::memory_order_relaxed));
}

void Qs61SoundRom::ensureWorkerStarted() {
    if (workerThread_.joinable()) {
        return;
    }
    stopWorker_ = false;
    workerThread_ = std::thread(&Qs61SoundRom::workerLoop, this);
}

void Qs61SoundRom::setAllowSyncSynthesis(bool allow) {
    if (!allow) {
        ensureWorkerStarted();
    }
    allowSyncSynthesis_ = allow;
}

void Qs61SoundRom::resetAsyncQueues() {
    {
        std::unique_lock<std::mutex> lock(queueMutex_);
        workEpoch_.fetch_add(1u, std::memory_order_acq_rel);
        pendingHead_ = 0u;
        pendingTail_ = 0u;
        pendingCount_ = 0u;
        readyQueue_.clear();
        inFlightKeys_.clear();
        readyKeys_.clear();
        readyCount_.store(0u, std::memory_order_release);
        // A running job can still read the old SoundFont
        doneCv_.wait(lock, [this]() { return activeWorkerJobs_ == 0; });
    }
    localPendingKeys_.clear();
    localCompleted_.clear();
    doneCv_.notify_all();
}

void Qs61SoundRom::clearCache() {
    resetAsyncQueues();
    bumpGeneration(cacheGeneration_);
    initCachePool();
    localRetire_.clear();
    {
        std::lock_guard<std::mutex> lock(queueMutex_);
        retireQueue_.clear();
    }
}

void Qs61SoundRom::workerLoop() {
    std::vector<SynthWaveCacheEntry> toFree;
    toFree.reserve(kMaxPendingJobs);
    for (;;) {
        SynthJob job{};
        bool hasJob = false;
        {
            std::unique_lock<std::mutex> lock(queueMutex_);
            queueCv_.wait(lock, [this]() {
                return stopWorker_ || pendingCount_ > 0u || !retireQueue_.empty();
            });
            if (!retireQueue_.empty()) {
                toFree.swap(retireQueue_);
            }
            if (!stopWorker_ && pendingCount_ > 0u) {
                job = pendingRing_[pendingHead_];
                pendingHead_ = (pendingHead_ + 1u) % pendingRing_.size();
                --pendingCount_;
                ++activeWorkerJobs_;
                hasJob = true;
            }
        }
        // Destroy evicted/stale sample buffers outside queueMutex_ and off the audio thread.
        if (!toFree.empty()) {
            toFree.clear();
        }
        if (!hasJob) {
            std::lock_guard<std::mutex> lock(queueMutex_);
            if (stopWorker_ && retireQueue_.empty()) return;
            continue;
        }

        SynthWaveCacheEntry entry{};
        bool synthOk = false;
        try {
            entry = executeSynthJob(job);
            synthOk = true;
        } catch (...) {
            synthOk = false;
        }

        {
            std::lock_guard<std::mutex> lock(queueMutex_);
            --activeWorkerJobs_;
            if (job.epoch == workEpoch_.load(std::memory_order_acquire)) {
                bool published = false;
                if (synthOk && !stopWorker_ && readyQueue_.size() < readyQueue_.capacity()) {
                    readyKeys_.insert(job.key);
                    readyQueue_.push_back(CompletedJob{ job.key, job.epoch, std::move(entry) });
                    readyCount_.fetch_add(1u, std::memory_order_release);
                    published = true;
                }
                if (!published) {
                    dropEpoch_.fetch_add(1u, std::memory_order_release);
                }
                inFlightKeys_.erase(job.key);
            }
        }
        doneCv_.notify_all();
    }
}

bool Qs61SoundRom::drainReadyQueue(bool blocking) noexcept {
    const bool hasReady = blocking || readyCount_.load(std::memory_order_acquire) != 0u;
    if (!hasReady && localRetire_.empty()) {
        return false;
    }
    uint32_t epoch = 0u;
    bool notifyWorker = false;
    localCompleted_.clear();
    {
        std::unique_lock<std::mutex> lock(queueMutex_, std::defer_lock);
        if (blocking) {
            lock.lock();
        }
        if (!blocking && !lock.try_lock()) {
            return false;
        }
        flushRetireQueueLocked(notifyWorker);
        if (hasReady && !readyQueue_.empty()) {
            epoch = workEpoch_.load(std::memory_order_acquire);
            localCompleted_.swap(readyQueue_);
            readyKeys_.clear();
            readyCount_.store(0u, std::memory_order_release);
        }
    }
    if (notifyWorker) {
        queueCv_.notify_one();
    }
    bool inserted = false;
    for (CompletedJob& item : localCompleted_) {
        localPendingKeys_.erase(item.key);
        if (item.epoch != epoch || findCacheSlot(item.key) >= 0) {
            retireEntry(std::move(item.entry));
            continue;
        }
        insertCacheEntry(item.key, std::move(item.entry));
        inserted = true;
    }
    localCompleted_.clear();
    if (!localRetire_.empty()) {
        bool notifyAfter = false;
        {
            std::unique_lock<std::mutex> lock(queueMutex_, std::try_to_lock);
            if (lock.owns_lock()) {
                flushRetireQueueLocked(notifyAfter);
            }
        }
        if (notifyAfter) {
            queueCv_.notify_one();
        }
    }
    return inserted;
}

void Qs61SoundRom::waitForPendingSynthesis() {
    {
        std::unique_lock<std::mutex> lock(queueMutex_);
        doneCv_.wait(lock, [this]() { return pendingCount_ == 0u && activeWorkerJobs_ == 0; });
    }
    drainReadyQueue(true);
}

const SynthWaveCacheEntry* Qs61SoundRom::insertCacheEntry(uint64_t key, SynthWaveCacheEntry&& entry) noexcept {
    const int16_t existing = findCacheSlot(key);
    if (existing >= 0) {
        retireEntry(std::move(entry));
        moveSlotToFront(existing);
        return &cacheSlots_[static_cast<size_t>(existing)].entry;
    }
    int16_t slotIdx = freeHead_;
    if (slotIdx >= 0) {
        freeHead_ = cacheSlots_[static_cast<size_t>(slotIdx)].next;
        ++cacheCount_;
    }
    if (slotIdx < 0) {
        slotIdx = lruTail_;
        CacheSlot& victim = cacheSlots_[static_cast<size_t>(slotIdx)];
        eraseCacheHash(victim.key);
        retireEntry(std::move(victim.entry));
        if (victim.prev >= 0) cacheSlots_[static_cast<size_t>(victim.prev)].next = -1;
        lruTail_ = victim.prev;
        if (lruHead_ == slotIdx) lruHead_ = -1;
        bumpGeneration(cacheGeneration_);
    }
    CacheSlot& s = cacheSlots_[static_cast<size_t>(slotIdx)];
    s.key = key;
    s.entry = std::move(entry);
    s.prev = -1;
    s.next = lruHead_;
    if (lruHead_ >= 0) cacheSlots_[static_cast<size_t>(lruHead_)].prev = slotIdx;
    lruHead_ = slotIdx;
    if (lruTail_ < 0) lruTail_ = slotIdx;
    insertCacheHash(key, slotIdx);
    return &s.entry;
}

void Qs61SoundRom::registerZone(VirtualZoneInfo info) {
    const uint64_t key = makeZoneKey(info.startAddr, info.endAddr);
    auto inserted = virtualZonesByKey_.emplace(key, std::move(info));
    if (!inserted.second) {
        return;
    }
    const VirtualZoneInfo& z = inserted.first->second;
    const uint32_t lo = std::min(z.startAddr, z.loopStart);
    const uint32_t hi = (z.endAddr > lo) ? z.endAddr : (lo + 1u);
    zoneRanges_.push_back(ZoneRange{ lo, hi, key });

    const uint64_t loopKey = makeZoneKey(z.loopStart, z.endAddr);
    auto lpIt = loopEndToZoneKey_.find(loopKey);
    if (lpIt == loopEndToZoneKey_.end()) {
        loopEndToZoneKey_.emplace(loopKey, key);
        return;
    }
    // Prefer the wider parent span when multiple headers share (loopStart, endAddr) (e.g. Flute d00..d03).
    const auto prevIt = virtualZonesByKey_.find(lpIt->second);
    if (prevIt != virtualZonesByKey_.end()) {
        const uint32_t prevLo = std::min(prevIt->second.startAddr, prevIt->second.loopStart);
        const uint32_t prevHi = (prevIt->second.endAddr > prevLo) ? prevIt->second.endAddr : (prevLo + 1u);
        if (hi - lo > prevHi - prevLo) {
            lpIt->second = key;
        }
    }
}

void Qs61SoundRom::parseEpromEmbeddedHeaders(const uint8_t* eprom, size_t epromSize,
                                             std::unordered_set<uint16_t>& outOverrideWaveIds) {
    if (eprom == nullptr || epromSize < 0x10744u) {
        return;
    }

    struct RawHeader {
        int grpId = 0;
        int waveIdx = 0;
        int nz = 0;
        int nv = 0;
        size_t descOff = 0;
        std::string name;
        std::vector<uint8_t> splits;
    };
    std::vector<RawHeader> headers;

    size_t off = 0x10002u;
    while (off + 20u < 0x10740u) {
        bool asciiOk = true;
        for (size_t c = 0u; c < 10u; ++c) {
            const uint8_t ch = eprom[off + 2u + c];
            if (ch < 32u || ch >= 127u) {
                asciiOk = false;
                break;
            }
        }
        if (!asciiOk) { off += 2u; continue; }

        const uint16_t w0 = readBe16(eprom, off);
        const uint16_t w6 = readBe16(eprom, off + 12u);
        const int nz = ((w6 >> 8) & 0xFF) + 1;
        const int nv = (w6 & 0xFF) + 1;
        if (nz > 32 || nv > 4) { off += 2u; continue; }

        const size_t ksWords = static_cast<size_t>((nz + 1) >> 1);
        const size_t descOff = off + (8u + ksWords) * 2u;
        const int numDesc = nz * nv;
        if (descOff + static_cast<size_t>(numDesc) * 12u > 0x10744u) break;

        RawHeader hdr{};
        hdr.grpId = (w0 >> 8) & 0xFF;
        hdr.waveIdx = w0 & 0xFF;
        hdr.nz = nz;
        hdr.nv = nv;
        hdr.descOff = descOff;
        hdr.name.assign(reinterpret_cast<const char*>(eprom + off + 2u), 10u);
        hdr.splits.reserve(static_cast<size_t>(nz));
        for (int z = 0; z < nz; ++z) {
            hdr.splits.push_back(eprom[off + 16u + static_cast<size_t>(z)]);
        }
        outOverrideWaveIds.insert(makeWaveId(hdr.grpId, hdr.waveIdx));
        headers.push_back(std::move(hdr));
        off = descOff + static_cast<size_t>(numDesc) * 12u;
    }

    // Register single-layer headers first so Harp (5,13) claims its own descriptors before Nylon/Harp (3,4).
    std::stable_partition(headers.begin(), headers.end(), [](const RawHeader& h) { return h.nv == 1; });

    const bool useSf2 = sf2_.isLoaded();
    for (const RawHeader& hdr : headers) {
        const Qs61WaveSpec* ovSpec = lookupQs61OverrideWave(hdr.name.c_str());
        const Qs61WaveSpec baseSpec = (ovSpec != nullptr) ? *ovSpec : lookupQs61Wave(hdr.grpId, hdr.waveIdx);
        const std::vector<Qs61WaveSpec> layers = resolveQs61Layers(baseSpec);

        const int numDesc = hdr.nz * hdr.nv;
        for (int d = 0; d < numDesc; ++d) {
            const int zIdx = d / hdr.nv;
            const int vIdx = d % hdr.nv;
            const Qs61WaveSpec& spec = layers[std::min(static_cast<size_t>(vIdx), layers.size() - 1u)];

            const size_t p = hdr.descOff + static_cast<size_t>(d) * 12u;
            const uint16_t dw0 = readBe16(eprom, p + 0u);
            const uint16_t dw1 = readBe16(eprom, p + 2u);
            const uint16_t dw2 = readBe16(eprom, p + 4u);
            const uint16_t dw3 = readBe16(eprom, p + 6u);
            const uint16_t dw4 = readBe16(eprom, p + 8u);
            const uint16_t dw5 = readBe16(eprom, p + 10u);

            const int root = (dw0 >> 8) & 0xFF;
            const int fine = dw0 & 0xFF;
            const int8_t lpFine = static_cast<int8_t>((dw1 >> 8) & 0xFFu);
            const uint8_t epromGain = static_cast<uint8_t>((dw1 >> 2) & 0x3Fu);
            const uint32_t loopOff = ((static_cast<uint32_t>(dw1) & 0x03u) << 16) | dw2;
            const uint32_t start = ((static_cast<uint32_t>(dw4) & 0x7Fu) << 16) | dw5;
            const uint32_t end = (((static_cast<uint32_t>(dw4) >> 8) & 0x7Fu) << 16) | dw3;
            const bool neg = (dw4 & 0x0080u) != 0u;
            const uint32_t loopStart = neg ? ((start >= loopOff) ? (start - loopOff) : 0u) : (start + loopOff);
            const uint32_t clampedLoop = (loopStart < end) ? loopStart : start;
            const uint32_t minAddr = std::min(start, clampedLoop);
            const uint32_t span = (end > minAddr) ? (end - minAddr) : 0u;
            const bool isNull = (end <= start) || (span <= 8u);
            const bool descOneShot = spec.isOneShot || (end > clampedLoop && (end - clampedLoop) <= 8u);

            const uint8_t keyLo = (zIdx == 0) ? 0u : static_cast<uint8_t>(std::min<int>(127, hdr.splits[static_cast<size_t>(zIdx - 1)] + 1));
            const uint8_t keyHi = (zIdx == hdr.nz - 1) ? 127u : std::min<uint8_t>(hdr.splits[static_cast<size_t>(zIdx)], 127u);

            VirtualZoneInfo info{};
            info.groupId = hdr.grpId;
            info.waveIdx = hdr.waveIdx;
            info.name = trimCopy(hdr.name);
            info.timbre = isNull ? WaveTimbre::SilentNull : timbreFromHint(spec.timbreHint);
            info.rootMidi = static_cast<double>(root) + static_cast<double>(fine) / 256.0;
            info.pitchOffset = spec.pitchOffset;
            info.recipe = findWaveRecipe(spec.name);
            info.lpFine = lpFine;
            info.epromGain = epromGain;
            info.keyLo = keyLo;
            info.keyHi = keyHi;
            info.maxUpSemitones = computeMaxUpSemitones(info.rootMidi, keyHi, zIdx == hdr.nz - 1);
            info.startAddr = start;
            info.loopStart = clampedLoop;
            info.endAddr = end;
            info.isOneShot = descOneShot;
            info.stereoRight = spec.isStereoRight;
            info.isEpromOverride = true;
            info.softVelocity = (hdr.nv > 1 && vIdx == 0);
            info.variation = d;

            const double comp = (epromGain > 0u) ? std::clamp(kRefHwGain / hwGainLinear(epromGain), 0.7, 2.2) : 1.0;
            info.sf2GainScale = static_cast<float>(comp);
            if (useSf2 && !isNull && info.recipe == nullptr) {
                const auto zones = selectSf2ZonesSafe(sf2_, spec.gmBank, spec.gmProgram, spec.isStereoRight);
                const int midKey = (spec.drumNote >= 0)
                    ? static_cast<int>(spec.drumNote)
                    : (static_cast<int>(keyLo) + static_cast<int>(keyHi)) / 2 + static_cast<int>(std::lround(spec.pitchOffset));
                if (const Sf2Zone* z = pickBestSf2Zone(zones, midKey, 110, spec.isStereoRight)) {
                    const WaveEmitDesc desc = makeSf2EmitDesc(*z, hdr.grpId, hdr.waveIdx, spec, spec.drumNote, midKey, false, d);
                    info.hasSf2Zone = desc.hasSf2Zone;
                    info.sf2NeedsOverride = true;
                    info.sf2Zone = desc.sf2Zone;
                    info.sf2EffectiveRoot = desc.sf2EffectiveRoot;
                    info.sf2GainScale = static_cast<float>(desc.sf2GainScale * comp);
                    info.shape = desc.shape;
                }
            }
            registerZone(std::move(info));
        }
    }
}

void Qs61SoundRom::buildVirtualDirectoryFromEprom(const uint8_t* eprom, size_t epromSize) {
    if (eprom != nullptr && eprom != epromCopy_.data()) {
        const size_t copyLen = std::min(epromSize, kEpromMaxCopyBytes);
        epromCopy_.assign(eprom, eprom + copyLen);
    }
    if (eprom == nullptr || epromSize == 0u) {
        epromCopy_.clear();
    }
    rebuildVirtualDirectory();
}

void Qs61SoundRom::rebuildVirtualDirectory() {
    std::fill(virtualHeaderWords_.begin(), virtualHeaderWords_.end(), uint16_t(0));
    virtualZonesByKey_.clear();
    loopEndToZoneKey_.clear();
    zoneRanges_.clear();
    clearCache();
    virtualWaveCount = 0;

    if (epromCopy_.size() < 0x10900u) {
        return;
    }

    const uint8_t* eprom = epromCopy_.data();
    const size_t epromSize = epromCopy_.size();

    std::unordered_set<uint16_t> overrideWaveIds;
    parseEpromEmbeddedHeaders(eprom, epromSize, overrideWaveIds);

    struct GrpEntry { int id; int count; uint32_t addr; };
    std::vector<GrpEntry> groups;
    for (int g = 0; g < 64; ++g) {
        const int count = eprom[0x10744u + static_cast<size_t>(g)];
        const uint32_t addr = readBe32(eprom, 0x10784u + static_cast<size_t>(g) * 4u);
        if (count > 0 && addr >= 0x00000Au && addr < 0x01FF00u) {
            groups.push_back({ g, count, addr });
        }
    }
    std::sort(groups.begin(), groups.end(), [](const GrpEntry& a, const GrpEntry& b) {
        return a.addr < b.addr;
    });

    std::unordered_map<uint32_t, std::vector<Sf2Zone>> sf2ZoneCache;
    auto getSf2Zones = [&](uint16_t bank, uint16_t program, bool stereoRight) -> const std::vector<Sf2Zone>& {
        const uint32_t ck = (static_cast<uint32_t>(bank) << 17)
                          | (static_cast<uint32_t>(program) << 1)
                          | (stereoRight ? 1u : 0u);
        auto it = sf2ZoneCache.find(ck);
        if (it != sf2ZoneCache.end()) {
            return it->second;
        }
        return sf2ZoneCache.emplace(ck, selectSf2ZonesSafe(sf2_, bank, program, stereoRight)).first->second;
    };

    uint32_t nextZoneAddr = kVirtualZoneAddrStart;
    for (size_t gi = 0u; gi < groups.size(); ++gi) {
        const GrpEntry& grp = groups[gi];
        const uint32_t maxEndWord = (gi + 1u < groups.size()) ? groups[gi + 1u].addr : 0x01FFF0u;
        const uint32_t totalWords = (maxEndWord > grp.addr) ? (maxEndWord - grp.addr) : 0u;
        const bool drumOrRhythmSingleGrp = (grp.id == 24 || grp.id >= 48);

        std::vector<Qs61WaveSpec> specs;
        std::vector<std::vector<WaveLayer>> waveLayers(static_cast<size_t>(grp.count));
        std::vector<uint8_t> fixed(static_cast<size_t>(grp.count), 0u);
        std::vector<uint32_t> desired(static_cast<size_t>(grp.count), kMinWaveWords);
        std::vector<WavePlan> probedPlans(static_cast<size_t>(grp.count));
        specs.reserve(static_cast<size_t>(grp.count));

        for (int w = 1; w <= grp.count; ++w) {
            const size_t wi = static_cast<size_t>(w - 1);
            const Qs61WaveSpec spec = lookupQs61Wave(grp.id, w);
            specs.push_back(spec);
            for (const Qs61WaveSpec& layer : resolveQs61Layers(spec)) {
                waveLayers[wi].push_back({ layer, findWaveRecipe(layer.name),
                                           &getSf2Zones(layer.gmBank, layer.gmProgram, layer.isStereoRight) });
            }
            const bool isOverride = overrideWaveIds.find(makeWaveId(grp.id, w)) != overrideWaveIds.end();
            const bool isSingle = isOverride || drumOrRhythmSingleGrp
                               || spec.drumNote >= 0 || spec.timbreHint == detail::kSilentNull;
            if (isSingle) {
                fixed[wi] = 1u;
                continue;
            }
            if (!buildSf2WavePlan(waveLayers[wi], grp.id, w, false, 1024u, probedPlans[wi])) {
                probedPlans[wi] = buildComputedWavePlan(waveLayers[wi], grp.id, w, false, 1024u);
            }
            desired[wi] = headerWordCount(static_cast<int>(probedPlans[wi].splits.size()), probedPlans[wi].numVelLayers);
        }

        const std::vector<uint32_t> budgets = allocateGroupBudgets(desired, fixed, totalWords);
        uint32_t cursor = grp.addr;

        for (int w = 1; w <= grp.count; ++w) {
            const size_t wi = static_cast<size_t>(w - 1);
            const Qs61WaveSpec& spec = specs[wi];
            const bool isSingle = (fixed[wi] != 0u);
            const uint32_t budget = budgets[wi];

            const std::vector<WaveLayer>& layers = waveLayers[wi];

            WavePlan plan = std::move(probedPlans[wi]);
            if (isSingle || desired[wi] > budget) {
                const bool isSampled = spec.timbreHint != detail::kSilentNull
                                    && buildSf2WavePlan(layers, grp.id, w, isSingle, budget, plan);
                if (!isSampled) plan = buildComputedWavePlan(layers, grp.id, w, isSingle, budget);
            }

            const int nz = static_cast<int>(plan.splits.size());
            const int nv = plan.numVelLayers;
            const uint32_t hWords = headerWordCount(nz, nv);
            if (cursor + hWords > maxEndWord || cursor + hWords > virtualHeaderWords_.size()) {
                break;
            }

            std::vector<uint32_t> startAddrs;
            startAddrs.reserve(plan.descs.size());
            for (size_t d = 0u; d < plan.descs.size(); ++d) {
                startAddrs.push_back(nextZoneAddr);
                nextZoneAddr += kZoneAddrStride;
                if (nextZoneAddr >= kVirtualZoneAddrLimit) {
                    nextZoneAddr = kVirtualZoneAddrStart;
                }
            }

            const std::string name10 = padName10(spec.name != nullptr ? spec.name : "SynthWave");
            writeWaveHeader(virtualHeaderWords_, cursor, grp.id, w, name10, plan, startAddrs);

            const std::string trimmedName = trimCopy(name10);
            for (int z = 0; z < nz; ++z) {
                const uint8_t keyLo = (z == 0) ? 0u : static_cast<uint8_t>(std::min<int>(127, plan.splits[static_cast<size_t>(z - 1)] + 1));
                const uint8_t keyHi = (z == nz - 1) ? 127u : std::min<uint8_t>(plan.splits[static_cast<size_t>(z)], 127u);
                for (int v = 0; v < nv; ++v) {
                    const size_t dIdx = static_cast<size_t>(z * nv + v);
                    const WaveEmitDesc& desc = plan.descs[dIdx];
                    const uint32_t startAddr = startAddrs[dIdx];
                    const uint32_t loopOff = desc.headerLoopOff & 0x3FFFFu;

                    VirtualZoneInfo info{};
                    info.groupId = grp.id;
                    info.waveIdx = w;
                    info.name = trimmedName;
                    info.timbre = desc.timbre;
                    info.rootMidi = desc.rootMidi;
                    info.pitchOffset = desc.pitchOffset;
                    info.recipe = desc.recipe;
                    info.keyLo = keyLo;
                    info.keyHi = keyHi;
                    info.maxUpSemitones = computeMaxUpSemitones(desc.rootMidi, keyHi, z == nz - 1);
                    info.startAddr = startAddr;
                    info.loopStart = startAddr + loopOff;
                    info.endAddr = startAddr + desc.headerLen;
                    info.isOneShot = desc.isOneShot;
                    info.stereoRight = desc.stereoRight;
                    info.softVelocity = desc.softVelocity;
                    info.variation = desc.variation;
                    info.hasSf2Zone = desc.hasSf2Zone;
                    info.sf2NeedsOverride = desc.sf2NeedsOverride;
                    info.sf2Zone = desc.sf2Zone;
                    info.sf2EffectiveRoot = desc.sf2EffectiveRoot;
                    info.sf2GainScale = desc.sf2GainScale;
                    info.shape = desc.shape;
                    registerZone(std::move(info));
                }
            }

            cursor += hWords;
            ++virtualWaveCount;
        }
    }

    std::sort(zoneRanges_.begin(), zoneRanges_.end(), [](const ZoneRange& a, const ZoneRange& b) {
        if (a.lo != b.lo) return a.lo < b.lo;
        return a.hi < b.hi;
    });
}

void Qs61SoundRom::prewarmZoneInfo(const VirtualZoneInfo& zone) {
    const uint64_t key = makeZoneKey(zone.startAddr, zone.endAddr);
    drainReadyQueue(false);
    if (findCacheSlot(key) >= 0) {
        return;
    }
    if (sf2_.isLoaded() && zone.hasSf2Zone) {
        insertCacheEntry(key, buildSf2Entry(zone));
        return;
    }
    SynthJob job = makeSynthJob(key, zone.startAddr, zone.loopStart, zone.endAddr, zone.isOneShot, &zone);
    localPendingKeys_.erase(key);
    insertCacheEntry(key, executeSynthJob(job));
}

void Qs61SoundRom::prewarmCorePianoZones() {
    if (hasExternalRom()) {
        return;
    }
    for (const auto& kv : virtualZonesByKey_) {
        const VirtualZoneInfo& z = kv.second;
        // Skip the unused virtual GrndPianoR zone; firmware loads the 20 EPROM override zones.
        const bool isCorePiano = (z.groupId == 0)
            && (z.waveIdx == 1 || (z.waveIdx == 2 && z.isEpromOverride));
        if (isCorePiano) {
            prewarmZoneInfo(z);
        }
    }
}

void Qs61SoundRom::prewarmForProgram(const std::vector<uint64_t>& keys) {
    if (hasExternalRom()) {
        return;
    }
    for (uint64_t key : keys) {
        const auto it = virtualZonesByKey_.find(key);
        if (it != virtualZonesByKey_.end()) {
            prewarmZoneInfo(it->second);
        }
    }
}

bool Qs61SoundRom::isReady(uint64_t key) const {
    if (hasExternalRom()) {
        return true;
    }
    if (findCacheSlot(key) >= 0) {
        return true;
    }
    const auto zIt = virtualZonesByKey_.find(key);
    if (zIt != virtualZonesByKey_.end() && ((sf2_.isLoaded() && zIt->second.hasSf2Zone)
                                            || zIt->second.timbre == WaveTimbre::SilentNull)) {
        return true;
    }
    std::lock_guard<std::mutex> lock(queueMutex_);
    return readyKeys_.contains(key);
}

bool Qs61SoundRom::isReady(uint32_t startAddr, uint32_t endAddr) const {
    if (hasExternalRom() || (startAddr & 0xFFFFFFu) >= kInternalWordLimit) {
        return true;
    }
    const uint64_t direct = makeZoneKey(startAddr, endAddr);
    if (isReady(direct)) {
        return true;
    }
    const VirtualZoneInfo* parent = findZone(startAddr & 0xFFFFFFu, startAddr & 0xFFFFFFu, endAddr & 0xFFFFFFu);
    if (parent != nullptr) {
        return isReady(makeZoneKey(parent->startAddr, parent->endAddr));
    }
    return false;
}

void Qs61SoundRom::loadExternalRom(const uint8_t* bytes, size_t len, bool littleEndian) {
    if (bytes == nullptr || len < 2u) {
        unloadExternalRom();
        return;
    }
    const size_t maxBytes = static_cast<size_t>(kInternalWordLimit) * 2u;
    const size_t copyLen = std::min(len, maxBytes);
    internalExtRom_.bytes.assign(bytes, bytes + copyLen);
    internalExtRom_.sampleCount = copyLen >> 1;
    internalExtRom_.littleEndian = littleEndian;
    bumpGeneration(cacheGeneration_);
}

void Qs61SoundRom::unloadExternalRom() {
    std::vector<uint8_t>().swap(internalExtRom_.bytes);
    internalExtRom_.sampleCount = 0u;
    internalExtRom_.littleEndian = false;
    if (!epromCopy_.empty()) {
        rebuildVirtualDirectory();
        return;
    }
    bumpGeneration(cacheGeneration_);
}

bool Qs61SoundRom::loadQCard(int slot, const uint8_t* bytes, size_t len, bool littleEndian) {
    if ((slot != 0 && slot != 1) || bytes == nullptr || len < 2u) {
        return false;
    }
    const size_t maxBytes = static_cast<size_t>(kCardWordLimit) * 2u;
    const size_t copyLen = std::min(len, maxBytes);
    RomBank& bank = cardRom_[static_cast<size_t>(slot)];
    bank.bytes.assign(bytes, bytes + copyLen);
    bank.sampleCount = copyLen >> 1;
    bank.littleEndian = littleEndian;
    bumpGeneration(cacheGeneration_);
    return true;
}

void Qs61SoundRom::unloadQCard(int slot) {
    if (slot != 0 && slot != 1) {
        return;
    }
    RomBank& bank = cardRom_[static_cast<size_t>(slot)];
    std::vector<uint8_t>().swap(bank.bytes);
    bank.sampleCount = 0u;
    bank.littleEndian = false;
    bumpGeneration(cacheGeneration_);
}

bool Qs61SoundRom::hasQCard(int slot) const noexcept {
    if (slot != 0 && slot != 1) {
        return false;
    }
    return cardRom_[static_cast<size_t>(slot)].sampleCount > 0u;
}

bool Qs61SoundRom::loadSoundFontFile(const std::string& path) {
    clearCache();
    const bool ok = sf2_.loadFromFile(path);
    if (!epromCopy_.empty()) {
        rebuildVirtualDirectory();
    }
    return ok;
}

bool Qs61SoundRom::loadSoundFontMemory(const uint8_t* data, size_t len) {
    clearCache();
    const bool ok = sf2_.loadFromMemory(data, len);
    if (!epromCopy_.empty()) {
        rebuildVirtualDirectory();
    }
    return ok;
}

void Qs61SoundRom::swapSoundFont(SoundFontBank& bank) {
    clearCache();
    std::swap(sf2_, bank);
    if (!epromCopy_.empty()) {
        rebuildVirtualDirectory();
    }
}

void Qs61SoundRom::unloadSoundFont() {
    clearCache();
    sf2_.unload();
    if (!epromCopy_.empty()) {
        rebuildVirtualDirectory();
    }
}

uint32_t Qs61SoundRom::readBankWord32(const RomBank& bank, uint32_t wordOffset, uint32_t maxWords) noexcept {
    if (bank.sampleCount == 0u || wordOffset + 1u >= maxWords) {
        return 0xFFFFFFFFu;
    }
    const size_t byteOff = static_cast<size_t>(wordOffset) * 2u;
    if (byteOff + 3u >= bank.bytes.size()) {
        return 0xFFFFFFFFu;
    }
    if (bank.littleEndian) {
        const uint32_t w0 = bank.bytes[byteOff] | (static_cast<uint32_t>(bank.bytes[byteOff + 1u]) << 8);
        const uint32_t w1 = bank.bytes[byteOff + 2u] | (static_cast<uint32_t>(bank.bytes[byteOff + 3u]) << 8);
        return (w0 << 16) | w1;
    }
    return readBe32(bank.bytes.data(), byteOff);
}

float Qs61SoundRom::readBankSample(const RomBank& bank, uint32_t wordOffset, uint32_t maxWords) noexcept {
    if (wordOffset >= maxWords || static_cast<size_t>(wordOffset) >= bank.sampleCount) {
        return 0.0f;
    }
    const size_t b = static_cast<size_t>(wordOffset) << 1;
    const uint16_t raw = bank.littleEndian
        ? static_cast<uint16_t>(bank.bytes[b] | (static_cast<uint16_t>(bank.bytes[b + 1u]) << 8))
        : static_cast<uint16_t>((static_cast<uint16_t>(bank.bytes[b]) << 8) | bank.bytes[b + 1u]);
    return static_cast<float>(static_cast<int16_t>(raw)) * (1.0f / 32768.0f);
}

uint32_t Qs61SoundRom::readWord32(uint32_t addr24) const {
    addr24 &= 0xFFFFFFu;
    if (addr24 >= kCardBWordBase) {
        return readBankWord32(cardRom_[1], addr24 - kCardBWordBase, kCardWordLimit);
    }
    if (addr24 >= kCardAWordBase) {
        return readBankWord32(cardRom_[0], addr24 - kCardAWordBase, kCardWordLimit);
    }
    if (internalExtRom_.sampleCount > 0u) {
        return readBankWord32(internalExtRom_, addr24, kInternalWordLimit);
    }
    if (addr24 + 1u < virtualHeaderWords_.size()) {
        return (static_cast<uint32_t>(virtualHeaderWords_[addr24]) << 16)
             | static_cast<uint32_t>(virtualHeaderWords_[addr24 + 1u]);
    }
    return 0u;
}

float Qs61SoundRom::readExternalSample(uint32_t sampleIndex) const {
    if (sampleIndex >= kAddressWordLimit) {
        return 0.0f;
    }
    if (sampleIndex >= kCardBWordBase) {
        return readBankSample(cardRom_[1], sampleIndex - kCardBWordBase, kCardWordLimit);
    }
    if (sampleIndex >= kCardAWordBase) {
        return readBankSample(cardRom_[0], sampleIndex - kCardAWordBase, kCardWordLimit);
    }
    return readBankSample(internalExtRom_, sampleIndex, kInternalWordLimit);
}

const VirtualZoneInfo* Qs61SoundRom::findZone(uint32_t startAddr, uint32_t loopStart, uint32_t endAddr) const {
    const auto exact = virtualZonesByKey_.find(makeZoneKey(startAddr, endAddr));
    if (exact != virtualZonesByKey_.end()) {
        return &exact->second;
    }
    // O(1) legato (st == lp) lookup via parent (loopStart, endAddr).
    const auto byLoop = loopEndToZoneKey_.find(makeZoneKey(startAddr, endAddr));
    if (byLoop != loopEndToZoneKey_.end()) {
        const auto parent = virtualZonesByKey_.find(byLoop->second);
        if (parent != virtualZonesByKey_.end()) {
            return &parent->second;
        }
    }
    if (loopStart != startAddr) {
        const auto byLoopArg = loopEndToZoneKey_.find(makeZoneKey(loopStart, endAddr));
        if (byLoopArg != loopEndToZoneKey_.end()) {
            const auto parent = virtualZonesByKey_.find(byLoopArg->second);
            if (parent != virtualZonesByKey_.end()) {
                return &parent->second;
            }
        }
    }
    if (zoneRanges_.empty()) {
        return nullptr;
    }

    // Fallback sorted-range scan (upper_bound on lo), preferring exact endAddr then smallest span.
    const auto ub = std::upper_bound(
        zoneRanges_.begin(), zoneRanges_.end(), startAddr,
        [](uint32_t addr, const ZoneRange& r) { return addr < r.lo; });
    const VirtualZoneInfo* best = nullptr;
    bool bestExactEnd = false;
    uint32_t bestSpan = (std::numeric_limits<uint32_t>::max)();
    for (auto it = ub; it != zoneRanges_.begin();) {
        --it;
        if (it->hi <= startAddr) {
            if (startAddr - it->lo > 0x80000u) {
                break;
            }
            continue;
        }
        const bool exactEnd = (it->hi == endAddr);
        const uint32_t span = it->hi - it->lo;
        if (!best || (exactEnd && !bestExactEnd) || (exactEnd == bestExactEnd && span < bestSpan)) {
            const auto found = virtualZonesByKey_.find(it->key);
            if (found != virtualZonesByKey_.end()) {
                best = &found->second;
                bestExactEnd = exactEnd;
                bestSpan = span;
                if (exactEnd) {
                    return best;
                }
            }
        }
    }
    return best;
}

SynthWaveCacheEntry Qs61SoundRom::buildSf2Entry(const VirtualZoneInfo& zone) const {
    SynthWaveCacheEntry entry{};
    const int16_t* basePtr = sf2_.sampleData();
    const Sf2Zone& z = zone.sf2Zone;
    if (basePtr == nullptr || z.end <= z.start || z.end > sf2_.sampleCount()) {
        return entry;
    }
    const bool looping = (z.sampleModes == 1u || z.sampleModes == 3u)
                      && z.loopEnd > z.loopStart
                      && z.loopStart >= z.start
                      && z.loopEnd <= z.end
                      && !zone.isOneShot;
    const uint32_t rawLen = looping ? (z.loopEnd - z.start) : (z.end - z.start);
    const uint32_t lpStart = looping ? (z.loopStart - z.start) : 0u;
    const uint32_t lpEnd = looping ? (z.loopEnd - z.start) : rawLen;
    const uint32_t baseAddr = std::min(zone.startAddr, zone.loopStart);

    entry.externalPtr = basePtr + z.start;
    entry.baseAddr = baseAddr;
    entry.length = static_cast<int>(std::min<uint32_t>(rawLen, static_cast<uint32_t>((std::numeric_limits<int>::max)())));
    entry.loopStartOffset = static_cast<int>(lpStart);
    entry.loopLength = looping ? static_cast<int>(lpEnd - lpStart) : 0;
    entry.isOneShot = !looping;
    entry.gainScale = zone.sf2GainScale;

    if (zone.isEpromOverride || zone.sf2NeedsOverride) {
        entry.hasPlaybackOverride = true;
        entry.overrideSamples = basePtr + z.start;
        entry.overrideLen = rawLen;
        entry.overrideLoopStart = lpStart;
        entry.overrideLoopEnd = lpEnd;
        entry.overrideIsOneShot = !looping;
        entry.overridePitchScale = zone.isEpromOverride
            ? std::pow(2.0, (zone.rootMidi - zone.sf2EffectiveRoot) / 12.0)
            : 1.0;
        entry.overrideLoopPitchUndo = zone.isEpromOverride
            ? std::pow(2.0, -static_cast<double>(zone.lpFine) / (256.0 * 12.0))
            : 1.0;
        entry.overrideGain = zone.sf2GainScale;
    }
    return entry;
}

Qs61SoundRom::SynthJob Qs61SoundRom::makeSynthJob(uint64_t key, uint32_t startAddr, uint32_t loopStart,
                                                  uint32_t endAddr, bool isOneShot,
                                                  const VirtualZoneInfo* zone) const {
    SynthJob job{};
    job.key = key;
    if (zone != nullptr) {
        job.timbre = zone->timbre;
        job.recipe = zone->recipe;
        job.rootMidi = zone->rootMidi + zone->pitchOffset;
        const double clampedLo = (zone->keyLo == 0u) ? std::max(21.0, zone->rootMidi - 6.0) : static_cast<double>(zone->keyLo);
        const double clampedHi = (zone->keyHi >= 127u) ? std::min(108.0, std::max(96.0, zone->rootMidi + 4.0)) : static_cast<double>(zone->keyHi);
        job.midKey = 0.5 * (clampedLo + clampedHi) + zone->pitchOffset;
        job.lpFine = zone->lpFine;
        job.epromGain = zone->epromGain;
        job.maxUpSemitones = zone->maxUpSemitones;
        job.loopStart = zone->loopStart;
        job.endAddr = zone->endAddr;
        job.baseAddr = std::min(zone->startAddr, zone->loopStart);
        job.isOneShot = zone->isOneShot;
        job.stereoRight = zone->stereoRight;
        job.isEpromOverride = zone->isEpromOverride;
        job.softVelocity = zone->softVelocity;
        job.seed = zone->startAddr ^ (static_cast<uint32_t>(zone->variation) * 2654435761u);
        job.sf2GainScale = zone->sf2GainScale;
        if (sf2_.isLoaded() && zone->shape.isReshaped) {
            job.sf2Samples = sf2_.sampleData();
            job.sf2Zone = zone->sf2Zone;
            job.shape = zone->shape;
            job.sf2PitchScale = std::exp2((zone->rootMidi - zone->sf2EffectiveRoot) / 12.0);
        }
        return job;
    }
    const uint32_t effLoop = (loopStart < endAddr) ? loopStart : startAddr;
    job.timbre = inferTimbreFromHint(startAddr, isOneShot);
    job.rootMidi = 60.0;
    job.maxUpSemitones = 7.0;
    job.loopStart = effLoop;
    job.endAddr = endAddr;
    job.baseAddr = std::min(startAddr, effLoop);
    job.isOneShot = isOneShot;
    job.seed = startAddr ^ static_cast<uint32_t>(((startAddr >> 8) & 31u) * 2654435761u);
    return job;
}

const SynthWaveCacheEntry* Qs61SoundRom::resolveVirtualWave(uint32_t startAddr, uint32_t loopStart,
                                                            uint32_t endAddr, bool isOneShot) {
    startAddr &= 0xFFFFFFu;
    loopStart &= 0xFFFFFFu;
    endAddr &= 0xFFFFFFu;

    const VirtualZoneInfo* parent = findZone(startAddr, loopStart, endAddr);
    const uint64_t key = (parent != nullptr)
        ? makeZoneKey(parent->startAddr, parent->endAddr)
        : makeZoneKey(startAddr, endAddr);

    int16_t slot = findCacheSlot(key);
    if (slot >= 0) {
        moveSlotToFront(slot);
        return &cacheSlots_[static_cast<size_t>(slot)].entry;
    }

    if (drainReadyQueue(false)) {
        slot = findCacheSlot(key);
        if (slot >= 0) {
            moveSlotToFront(slot);
            return &cacheSlots_[static_cast<size_t>(slot)].entry;
        }
    }

    if (!hasExternalRom() && sf2_.isLoaded() && parent != nullptr && parent->hasSf2Zone) {
        return insertCacheEntry(key, buildSf2Entry(*parent));
    }

    if (!allowSyncSynthesis_) {
        const uint32_t curDrop = dropEpoch_.load(std::memory_order_acquire);
        if (curDrop != lastDropEpoch_) {
            localPendingKeys_.clear();
            lastDropEpoch_ = curDrop;
        }
        if (localPendingKeys_.contains(key)) {
            return nullptr;
        }
    }

    SynthJob job = makeSynthJob(key, startAddr, loopStart, endAddr, isOneShot, parent);
    if (job.timbre == WaveTimbre::SilentNull || allowSyncSynthesis_) {
        localPendingKeys_.erase(key);
        return insertCacheEntry(key, executeSynthJob(job));
    }
    if (!workerThread_.joinable()) {
        return nullptr;
    }
    std::unique_lock<std::mutex> lock(queueMutex_, std::try_to_lock);
    if (!lock.owns_lock()) {
        return nullptr;
    }
    bool notifyWorker = false;
    flushRetireQueueLocked(notifyWorker);
    if (readyKeys_.contains(key) || inFlightKeys_.contains(key)) {
        localPendingKeys_.insert(key);
        lock.unlock();
        if (notifyWorker) queueCv_.notify_one();
        return nullptr;
    }
    if (pendingCount_ >= pendingRing_.size()) {
        lock.unlock();
        if (notifyWorker) queueCv_.notify_one();
        return nullptr;
    }
    job.epoch = workEpoch_.load(std::memory_order_acquire);
    pendingRing_[pendingTail_] = job;
    pendingTail_ = (pendingTail_ + 1u) % pendingRing_.size();
    ++pendingCount_;
    inFlightKeys_.insert(key);
    localPendingKeys_.insert(key);
    lock.unlock();
    queueCv_.notify_one();
    return nullptr;
}

float Qs61SoundRom::readSample(int sampleIndex, uint32_t startAddr, uint32_t loopStart,
                               uint32_t endAddr, bool isOneShot) {
    if (sampleIndex < 0) {
        return 0.0f;
    }
    const uint32_t idx = static_cast<uint32_t>(sampleIndex);
    if (hasExternalRom() || idx >= kInternalWordLimit || (startAddr & 0xFFFFFFu) >= kInternalWordLimit) {
        return readExternalSample(idx);
    }
    const SynthWaveCacheEntry* entry = resolveVirtualWave(startAddr, loopStart, endAddr, isOneShot);
    if (entry == nullptr) {
        return 0.0f;
    }
    return readFromEntry(*entry, idx);
}

WaveTimbre Qs61SoundRom::inferTimbreFromHint(uint32_t startAddr, bool isOneShot) const {
    if (isOneShot) return WaveTimbre::DrumKick;
    auto has = [&](const char* s) noexcept { return containsAsciiIcase(hintCategory, s); };
    if (has("piano") || has("stereo") || has("88")) return WaveTimbre::PianoGrandL;
    if (has("road") || has("tine")) return WaveTimbre::RhodesBrite;
    if (has("wurl")) return WaveTimbre::Wurly;
    if (has("clav")) return WaveTimbre::Clavinet;
    if (has("harpsi")) return WaveTimbre::Harpsichord;
    if (has("organ") || has("b3")) return WaveTimbre::OrganB3Full;
    if (has("bass")) return WaveTimbre::FingerBass;
    if (has("str") || has("orch") || has("phil")) return WaveTimbre::StringsEnsemble;
    if (has("brass") || has("horn") || has("trump")) return WaveTimbre::BrassSection;
    if (has("flute") || has("sax")) return WaveTimbre::Flute;
    if (has("choir") || has("vox")) return WaveTimbre::ChoirAah;
    if (has("guit")) return WaveTimbre::SteelGuitar;
    if (has("pad")) return WaveTimbre::WarmPad;
    return (startAddr & 0x200000u) ? WaveTimbre::PianoGrandR : WaveTimbre::SuperSaw;
}

ReshapedWave reshapeSf2Zone(const int16_t* samples, const Sf2Zone& zone, const Qs61WaveShape& shape) {
    const double rate = zone.sampleRate;
    const bool hasOwnLoop = isSf2Looping(zone, {});
    std::vector<double> buf(samples + zone.start, samples + zone.end);
    int loopStart = hasOwnLoop ? static_cast<int>(zone.loopStart - zone.start) : 0;
    int loopLen = hasOwnLoop ? static_cast<int>(zone.loopEnd - zone.loopStart) : 0;

    if (shape.toneHz > 0.0f) {
        const double pole = std::exp(-kTwoPi * shape.toneHz / rate);
        double state = 0.0;
        for (double& x : buf) {
            state = x + (state - x) * pole;
            x = state;
        }
    }

    const int available = static_cast<int>(buf.size());
    const int searchLen = static_cast<int>(kLoopSearchSeconds * rate);
    const int minLoopLen = std::min(static_cast<int>(shape.loopSeconds * rate), available / 4);
    const int earliestStart = static_cast<int>(shape.earliestLoopStart * rate);
    const int latestStart = std::min(static_cast<int>(shape.latestLoopStart * rate),
                                     available - minLoopLen - searchLen - kLoopMatchWindow);
    if (shape.loopSeconds > 0.0f && latestStart > 0) {
        // High keys decay faster, so they loop earlier, as in the embedded headers
        const int hop = searchLen / 2;
        double loudest = 0.0;
        loopStart = latestStart;
        for (int at = 0; at < latestStart; at += hop) {
            const double rms = computeWindowRms(buf, at, hop);
            loudest = std::max(loudest, rms);
            if (at >= earliestStart && rms < kLoopLevel * loudest) {
                loopStart = at;
                break;
            }
        }

        // The best match is a whole number of periods
        std::vector<double> match(static_cast<size_t>(searchLen));
        std::vector<double> energy(static_cast<size_t>(searchLen), 1e-9);
        for (int i = loopStart; i < loopStart + kLoopMatchWindow; ++i) {
            const double* later = &buf[static_cast<size_t>(i + minLoopLen)];
            for (size_t lag = 0; lag < match.size(); ++lag) {
                match[lag] += buf[static_cast<size_t>(i)] * later[lag];
                energy[lag] += later[lag] * later[lag];
            }
        }
        std::transform(match.begin(), match.end(), energy.begin(), match.begin(),
                       [](double cross, double e) { return cross / std::sqrt(e); });
        loopLen = minLoopLen + static_cast<int>(std::max_element(match.begin(), match.end()) - match.begin());

        // Cancel the decay inside the loop, then fade the end into the samples ahead of the loop
        const double ratio = std::clamp(computeWindowRms(buf, loopStart, kLoopMatchWindow)
            / std::max(computeWindowRms(buf, loopStart + loopLen, kLoopMatchWindow), 1e-9), 0.5, 4.0);
        const int fadeLen = std::min(loopLen / 2, loopStart);
        const double gainStep = std::pow(ratio, 1.0 / loopLen);
        std::vector<double> loop(static_cast<size_t>(loopLen));
        double gain = 1.0;
        for (int i = 0; i < loopLen; ++i, gain *= gainStep) {
            const double body = buf[static_cast<size_t>(loopStart + i)] * gain;
            const int lead = std::max(loopStart + i - loopLen, 0);
            const double ahead = buf[static_cast<size_t>(lead)] * gain / ratio;
            const double mix = std::max(0.0, static_cast<double>(i - loopLen + fadeLen) / fadeLen);
            loop[static_cast<size_t>(i)] = body + (ahead - body) * mix;
        }
        std::copy(loop.begin(), loop.end(), buf.begin() + loopStart);
    }

    if (loopLen > 0) {
        buf.resize(static_cast<size_t>(loopStart + loopLen));
    }
    if (loopLen > 0 && shape.isPureLoop) {
        buf.erase(buf.begin(), buf.begin() + loopStart);
        loopStart = 0;
        const auto zeroCrossing = std::adjacent_find(buf.begin(), buf.end(), [](double a, double b) { return a <= 0.0 && b > 0.0; });
        std::rotate(buf.begin(), zeroCrossing, buf.end());
    }

    return { toPcm16(buf, zone.peak), loopStart, loopLen };
}

SynthWaveCacheEntry Qs61SoundRom::executeSynthJob(const SynthJob& job) {
    const uint32_t baseAddr = job.baseAddr;
    const uint32_t effLoop = (job.loopStart < job.endAddr) ? job.loopStart : baseAddr;
    const int rawSpan = (job.endAddr > baseAddr) ? static_cast<int>(job.endAddr - baseAddr) : 48000;
    const int rawLoopLen = (!job.isOneShot && job.endAddr > effLoop && effLoop >= baseAddr)
        ? static_cast<int>(job.endAddr - effLoop) : 0;

    int length = std::clamp(rawSpan, 4, kMaxSynthLen);
    int loopStartOffset = 0;
    int loopLength = 0;

    if (!job.isOneShot) {
        const bool validRawLoop = (rawLoopLen >= 4 && rawLoopLen <= kMaxSynthLen);
        loopLength = validRawLoop ? rawLoopLen : std::min(length, 24000);
        loopStartOffset = validRawLoop
            ? std::clamp(static_cast<int>(effLoop - baseAddr), 0, std::max(0, kMaxSynthLen - loopLength))
            : std::max(0, length - loopLength);
        length = std::max(length, loopStartOffset + loopLength);
    }

    SynthWaveCacheEntry entry{};
    entry.baseAddr = baseAddr;
    entry.length = length;
    entry.loopStartOffset = loopStartOffset;
    entry.loopLength = loopLength;
    entry.isOneShot = job.isOneShot;

    if (job.timbre == WaveTimbre::SilentNull) {
        static constexpr int16_t kSilence[64]{};
        entry.externalPtr = kSilence;
        entry.length = std::min(length, 64);
        entry.loopStartOffset = 0;
        entry.loopLength = 0;
        entry.isOneShot = true;
        return entry;
    }

    if (job.sf2Samples != nullptr) {
        ReshapedWave wave = reshapeSf2Zone(job.sf2Samples, job.sf2Zone, job.shape);
        entry.samples = std::move(wave.samples);
        entry.loopStartOffset = wave.loopStart;
        entry.loopLength = wave.loopLen;
        entry.isOneShot = wave.loopLen == 0;
        entry.overridePitchScale = job.sf2PitchScale;
    }
    if (job.recipe != nullptr) {
        const RecipeLayout layout = layoutRecipe(*job.recipe, job.rootMidi);
        entry.samples = renderRecipe(*job.recipe, layout, kMaxHarmCeilingHz / std::exp2(job.maxUpSemitones / 12.0), job.seed);
        entry.loopStartOffset = layout.attackLen;
        entry.loopLength = layout.loopLen;
        entry.overridePitchScale = std::exp2((job.rootMidi - layout.soundingMidi) / 12.0);
    }
    if (job.sf2Samples != nullptr || job.recipe != nullptr) {
        entry.length = static_cast<int>(entry.samples.size());
        entry.hasPlaybackOverride = true;
        entry.overrideLen = static_cast<uint32_t>(entry.length);
        entry.overrideLoopStart = static_cast<uint32_t>(entry.loopStartOffset);
        entry.overrideLoopEnd = entry.overrideLen;
        entry.overrideIsOneShot = entry.loopLength == 0;
        entry.overrideLoopPitchUndo = std::exp2(-static_cast<double>(job.lpFine) / (256.0 * 12.0));
        entry.overrideGain = job.sf2GainScale;
        return entry;
    }

    // For fractional-period short EPROM loops (e.g. Flute:d05 0.5x, PwrH/MGtr2:d01 1.5x, TunePipeHi:d00 1.5x),
    // synthesize a longer integer-period playback override so pitch locks without +1200c/-700c snapping or clicks.
    const bool tonalShortLoop = !job.isOneShot && loopLength > 0 && loopLength < 2048
                             && job.timbre != WaveTimbre::HatBeatLoop
                             && job.timbre != WaveTimbre::NoiseWind
                             && job.timbre != WaveTimbre::SfxSweep;
    if (tonalShortLoop) {
        // Firmware adds signed lpFine/256 to 8.8 pitch once pos >= loopStart, so the loop's natural pitch is root - lpFine/256.
        const double loopMidi = job.rootMidi - static_cast<double>(job.lpFine) / 256.0;
        const double loopRawPeriod = kSampleRate / std::clamp(midiToHz(loopMidi), kMinSynthHz, kMaxSynthHz);
        const int cyc = std::max(1, static_cast<int>(std::lround(static_cast<double>(loopLength) / loopRawPeriod)));
        const double snappedPeriod = static_cast<double>(loopLength) / static_cast<double>(cyc);
        const double errCents = std::fabs(1200.0 * std::log2(snappedPeriod / loopRawPeriod));
        if (errCents > 1.0) {
            const double atkRawPeriod = kSampleRate / std::clamp(midiToHz(job.rootMidi), kMinSynthHz, kMaxSynthHz);
            const int targetCyc = std::max(1, static_cast<int>(std::ceil(2048.0 / atkRawPeriod)));
            const int ovLoopLen = std::clamp(
                static_cast<int>(std::lround(static_cast<double>(targetCyc) * atkRawPeriod)), 16, 4096);
            const int ovLen = loopStartOffset + ovLoopLen;
            entry.samples.resize(static_cast<size_t>(ovLen), 0);
            entry.length = ovLen;
            entry.loopLength = ovLoopLen;
            entry.hasPlaybackOverride = true;
            entry.overrideSamples = nullptr; // Points to self-owned entry.samples (move-safe)
            entry.overrideLen = static_cast<uint32_t>(ovLen);
            entry.overrideLoopStart = static_cast<uint32_t>(loopStartOffset);
            entry.overrideLoopEnd = static_cast<uint32_t>(ovLen);
            entry.overrideIsOneShot = false;
            entry.overridePitchScale = 1.0;
            entry.overrideLoopPitchUndo = std::pow(2.0, -static_cast<double>(job.lpFine) / (256.0 * 12.0));
            entry.overrideGain = 1.0f;
            synthesizeZone(entry.samples, job.timbre, job.rootMidi, job.midKey, 0, job.maxUpSemitones,
                           loopStartOffset, ovLoopLen, false, job.stereoRight,
                           job.isEpromOverride, job.softVelocity, job.epromGain, job.seed);
            return entry;
        }
    }

    entry.samples.resize(static_cast<size_t>(length), 0);
    synthesizeZone(entry.samples, job.timbre, job.rootMidi, job.midKey, job.lpFine, job.maxUpSemitones,
                   loopStartOffset, loopLength, job.isOneShot, job.stereoRight,
                   job.isEpromOverride, job.softVelocity, job.epromGain, job.seed);
    return entry;
}

void Qs61SoundRom::synthesizeZone(std::vector<int16_t>& out, WaveTimbre timbre, double rootMidi,
                                  double midKey, int8_t lpFine, double maxUpSemitones, int loopStartOff, int loopLen,
                                  bool isOneShot, bool stereoRight, bool isEpromOverride,
                                  bool softVelocity, uint8_t epromGain, uint32_t seed) {
    const int len = static_cast<int>(out.size());
    if (len <= 0 || timbre == WaveTimbre::SilentNull) {
        return;
    }

    const double atkF0 = std::clamp(midiToHz(rootMidi), kMinSynthHz, kMaxSynthHz);
    const double atkPeriod = kSampleRate / atkF0;
    // Firmware 0x002FA5..0x002FEA adds signed dw1[15:8] (lpFine) to pitch once pos >= loopStart,
    // so the hardware loop section is recorded at rootMidi - lpFine/256 to cancel the jump.
    const double loopMidi = rootMidi - static_cast<double>(lpFine) / 256.0;
    const double loopRawPeriod = kSampleRate / std::clamp(midiToHz(loopMidi), kMinSynthHz, kMaxSynthHz);

    const bool tonalShortLoop = !isOneShot && loopLen > 0 && loopLen < 2048
                             && timbre != WaveTimbre::HatBeatLoop
                             && timbre != WaveTimbre::NoiseWind
                             && timbre != WaveTimbre::SfxSweep;
    double loopPeriod = loopRawPeriod;
    if (tonalShortLoop) {
        const int cyc = std::max(1, static_cast<int>(std::lround(static_cast<double>(loopLen) / loopRawPeriod)));
        loopPeriod = static_cast<double>(loopLen) / static_cast<double>(cyc);
    }

    const bool isEpromPianoR = isEpromOverride && timbre == WaveTimbre::PianoGrandR;
    const double playRate = std::clamp(std::pow(2.0, (midKey - rootMidi) / 12.0), 0.25, 2.0);
    const double regMidi = isEpromPianoR ? midKey : rootMidi;
    const double pianoDecayRate = isEpromPianoR ? (1.0 / playRate) : 1.0;

    const double maxHarmFreq = std::max(atkF0 * 1.001, kMaxHarmCeilingHz / std::pow(2.0, std::clamp(maxUpSemitones, 0.0, 12.0) / 12.0));
    std::vector<double> buf(static_cast<size_t>(len), 0.0);

    const bool hasLongLoopFine = !isOneShot && lpFine != 0 && loopLen >= 2048
                              && loopStartOff > 0 && loopStartOff + loopLen <= len;
    if (hasLongLoopFine) {
        renderTimbreBuffer(buf, timbre, regMidi, pianoDecayRate, atkF0, maxHarmFreq,
                           loopLen, isOneShot, stereoRight, softVelocity, seed);
        applyDcBlocker(buf);

        const double loopF0 = std::clamp(midiToHz(loopMidi), kMinSynthHz, kMaxSynthHz);
        std::vector<double> loopBuf(static_cast<size_t>(len), 0.0);
        renderTimbreBuffer(loopBuf, timbre, regMidi, pianoDecayRate, loopF0, maxHarmFreq,
                           loopLen, isOneShot, stereoRight, softVelocity, seed);
        applyDcBlocker(loopBuf);
        applySeamlessLoopCrossfade(loopBuf, loopStartOff, loopLen);

        const int xfade = std::min(64, loopStartOff / 2);
        for (int j = 0; j < xfade; ++j) {
            const double u = static_cast<double>(j) / static_cast<double>(std::max(1, xfade));
            const size_t idx = static_cast<size_t>(loopStartOff - xfade + j);
            buf[idx] = buf[idx] * std::cos(0.5 * kPi * u) + loopBuf[idx] * std::sin(0.5 * kPi * u);
        }
        std::copy(loopBuf.begin() + loopStartOff, loopBuf.end(), buf.begin() + loopStartOff);
    }
    if (!hasLongLoopFine) {
        const double renderF0 = (tonalShortLoop && loopStartOff < 128) ? (kSampleRate / loopPeriod) : atkF0;
        renderTimbreBuffer(buf, timbre, regMidi, pianoDecayRate, renderF0, maxHarmFreq,
                           loopLen, isOneShot, stereoRight, softVelocity, seed);
        applyDcBlocker(buf);
        if (tonalShortLoop) {
            fillPeriodicShortLoop(buf, timbre, loopStartOff, loopLen, atkPeriod, loopPeriod, maxHarmFreq);
        }
        if (!tonalShortLoop && !isOneShot && loopLen >= 64 && loopStartOff > 0) {
            applySeamlessLoopCrossfade(buf, loopStartOff, loopLen);
        }
        if (!tonalShortLoop && !isOneShot && loopLen >= 64 && loopStartOff == 0 && timbre != WaveTimbre::HatBeatLoop) {
            applyZeroStartLoopTaper(buf, loopLen);
        }
    }

    double maxAbs = 0.0;
    for (double x : buf) {
        maxAbs = std::max(maxAbs, std::fabs(x));
    }

    double normScale = (maxAbs > 1e-5) ? (0.92 / maxAbs) : 0.0;
    if ((timbre == WaveTimbre::PianoGrandL || timbre == WaveTimbre::PianoGrandR) && maxAbs > 1e-5) {
        // Normalize RMS over the same wall-clock played window (~300 ms) so ~27.7 kHz EPROM GrndPianoR zones
        // match 48 kHz GrndPianoL across the keyboard, then compensate per-zone EPROM dw1[7:2] gain.
        const int rmsWin = std::clamp(static_cast<int>(std::lround(14400.0 * playRate)), std::min(len, 2048), len);
        const double rms = computeWindowRms(buf, 0, rmsWin);
        if (rms > 1e-5) {
            normScale = 0.16 / rms;
        }
        if (isEpromPianoR && epromGain > 0u) {
            normScale *= kRefHwGain / hwGainLinear(epromGain);
        }
        normScale = std::min(normScale, 0.96 / maxAbs);
    }

    for (int i = 0; i < len; ++i) {
        double v = buf[static_cast<size_t>(i)] * normScale;
        if (isOneShot && i > len - 96) {
            v *= static_cast<double>(len - i) / 96.0;
        }
        out[static_cast<size_t>(i)] = static_cast<int16_t>(std::lround(std::clamp(v, -0.98, 0.98) * 32767.0));
    }
}

} // namespace qs61
