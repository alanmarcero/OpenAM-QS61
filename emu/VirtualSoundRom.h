#pragma once

#include "Qs61WaveMap.h"
#include "SoundFontBank.h"
#include "WaveRecipes.h"
#include <algorithm>
#include <array>
#include <atomic>
#include <condition_variable>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <mutex>
#include <string>
#include <thread>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace qs61 {

enum class WaveTimbre {
    // Acoustic & Electric Pianos (Group 0)
    PianoGrandL,
    PianoGrandR,
    PianoDarkL,
    PianoDarkR,
    PianoBriteL,
    PianoBriteR,
    PianoNoHammer,
    PianoSoft,
    PianoTap,
    Spinet,
    ToyPiano,
    PianoStretch,
    RhodesBrite,
    RhodesDark,
    RhodesSoft,
    Wurly,
    FmPiano,
    FmTines,
    // Chromatic / Mallets / Bells (Group 1)
    Clavinet,
    Harpsichord,
    Marimba,
    Vibes,
    Xylophone,
    Celesta,
    TubularBell,
    Glockenspiel,
    // Organs (Group 2)
    OrganB3Full,
    OrganB3Perc,
    OrganRock,
    OrganJazz,
    OrganPipe,
    Accordion,
    // Guitars & Plucked (Group 3 & 12)
    NylonGuitar,
    SteelGuitar,
    CleanGuitar,
    MutedGuitar,
    OverdriveGuitar,
    DistGuitar,
    Harp,
    Sitar,
    Koto,
    // Basses (Group 4)
    UprightBass,
    FingerBass,
    PickBass,
    FretlessBass,
    SlapBass,
    SynthBass,
    // Strings (Group 5)
    StringsEnsemble,
    StringsSolo,
    Pizzicato,
    // Brass (Group 6)
    BrassSection,
    Trumpet,
    FrenchHorn,
    SynthBrass,
    // Woodwinds (Group 7)
    Flute,
    Clarinet,
    Saxophone,
    // Synths & Digital Waves (Groups 8 & 9)
    SuperSaw,
    AnalogSaw,
    PwmPulse,
    SyncLead,
    WarmPad,
    SoftChirp,
    SoftRez,
    DigitalBell,
    FormantWave,
    TriangleWave,
    SineWave,
    // Voice / Choir / Noise / FX (Groups 10, 11, 15)
    ChoirAah,
    ChoirOoh,
    NoiseWind,
    SfxSweep,
    // Drums & Percussion (Groups 13, 14, 24, 48..54, 61)
    DrumKick,
    DrumSnare,
    DrumTom,
    DrumHatClosed,
    DrumHatOpen,
    DrumCrash,
    DrumPerc,
    HatBeatLoop,
    SilentNull
};

struct VirtualZoneInfo {
    int groupId = 0;
    int waveIdx = 1; // 1-based Alesis Sound ROM index
    std::string name;
    WaveTimbre timbre = WaveTimbre::AnalogSaw;
    double rootMidi = 60.0; // Exact root note + fine/256 for zero-detune pitch lock
    float pitchOffset = 0.0f; // Semitones the wave sounds above rootMidi
    const WaveRecipe* recipe = nullptr;
    int8_t lpFine = 0;      // Signed dw1[15:8] loop fine-tune (1/256 st added by firmware once pos >= loopStart)
    uint8_t epromGain = 0;  // Raw dw1[7:2] (0..63) normalization gain for EPROM override zones
    uint8_t keyLo = 0;
    uint8_t keyHi = 127;
    double maxUpSemitones = 0.0; // Worst-case upward transposition inside this key split
    uint32_t startAddr = 0;
    uint32_t loopStart = 0;
    uint32_t endAddr = 0;
    bool isOneShot = false;
    bool stereoRight = false;
    bool isEpromOverride = false;
    bool softVelocity = false;
    int variation = 0;

    // Optional SoundFont 2 binding (Option A) for zero-copy O(1) lookup
    bool hasSf2Zone = false;
    bool sf2NeedsOverride = false;
    Sf2Zone sf2Zone{};
    double sf2EffectiveRoot = 60.0;
    float sf2GainScale = 1.0f;
    Qs61WaveShape shape;
};

struct ReshapedWave {
    std::vector<int16_t> samples;
    int loopStart = 0;
    int loopLen = 0; // 0 = one-shot
};

// Cuts a SoundFont zone to an attack and a static loop, as the Sound ROM holds it. The peak stays the same.
ReshapedWave reshapeSf2Zone(const int16_t* samples, const Sf2Zone& zone, const Qs61WaveShape& shape);

struct SynthWaveCacheEntry {
    std::vector<int16_t> samples;
    const int16_t* externalPtr = nullptr; // Zero-copy view into SoundFontBank::sampleData() when non-null
    uint32_t baseAddr = 0;
    int length = 0;
    int loopStartOffset = 0;
    int loopLength = 0;
    bool isOneShot = false;
    float gainScale = 1.0f;

    // Optional playback override (used only when !hasExternalRom() && addr < 0x800000,
    // for SF2-backed EPROM overrides, oversized >262k SF2 zones, and non-integer-period EPROM short loops).
    bool hasPlaybackOverride = false;
    const int16_t* overrideSamples = nullptr; // nullptr => use entry.samples.data()
    uint32_t overrideLen = 0;
    uint32_t overrideLoopStart = 0;
    uint32_t overrideLoopEnd = 0;
    bool overrideIsOneShot = false;
    double overridePitchScale = 1.0;    // Compensates (epromRootMidi -> sf2EffectiveRoot)
    double overrideLoopPitchUndo = 1.0; // 2^(-lpFine / (256*12)) applied once firmware adds lpFine
    float overrideGain = 1.0f;
};

/**
 * Alesis QS6.1 16 MB Sound ROM & QCard Slot A/B Subsystem
 *
 * Internal address space (0x000000..0x7FFFFF) priority order:
 *  1. External 16 MB hardware Sound ROM dump (raw 16-bit PCM & headers).
 *  2. WaveRecipes for the waves of simple oscillators, drawbars and noise.
 *  3. Loaded SoundFont 2 (.sf2) bank mapped via Qs61WaveMap: zero-copy PCM, or
 *     a copy that reshapeSf2Zone cuts to the attack and loop of the original.
 *  4. Built-in multi-zone synthesized Virtual Sound ROM fallback.
 * Computed and reshaped waves use a bounded LRU cache, with optional
 * off-audio-thread background synthesis.
 *
 * External PCMCIA QCard slots (strictly bounds-checked, never wrapped):
 *  - Slot 0 (Card A): 0x800000..0xBFFFFF (up to 4M 16-bit words = 8 MB).
 *  - Slot 1 (Card B): 0xC00000..0xFFFFFF (up to 4M 16-bit words = 8 MB).
 * Threading: callers must externally serialize all public methods and hintCategory
 * writes; only the internal async synthesis worker thread runs concurrently.
 */
class Qs61SoundRom {
public:
    static constexpr uint32_t kInternalWordLimit = 0x800000u;
    static constexpr uint32_t kCardAWordBase = 0x800000u;
    static constexpr uint32_t kCardBWordBase = 0xC00000u;
    static constexpr uint32_t kCardWordLimit = 0x400000u;
    static constexpr uint32_t kAddressWordLimit = 0x1000000u;
    static constexpr size_t kMaxCacheEntries = 512u;
    static constexpr size_t kMaxPendingJobs = 1024u;
    static constexpr size_t kCacheHashSize = 2048u; // Power of 2, >= 4x kMaxCacheEntries
    static constexpr size_t kKeySetSize = kMaxPendingJobs * 4u; // Power of 2, >= 2x (pending + ready)

    std::string hintCategory;
    int virtualWaveCount = 0;

    Qs61SoundRom();
    ~Qs61SoundRom();

    Qs61SoundRom(const Qs61SoundRom&) = delete;
    Qs61SoundRom& operator=(const Qs61SoundRom&) = delete;
    Qs61SoundRom(Qs61SoundRom&&) = delete;
    Qs61SoundRom& operator=(Qs61SoundRom&&) = delete;

    static constexpr uint64_t makeZoneKey(uint32_t startAddr, uint32_t endAddr) noexcept {
        return (static_cast<uint64_t>(startAddr & 0xFFFFFFu) << 32)
             | static_cast<uint64_t>(endAddr & 0xFFFFFFu);
    }

    void buildVirtualDirectoryFromEprom(const uint8_t* eprom, size_t epromSize);
    void prewarmCorePianoZones();
    void prewarmForProgram(const std::vector<uint64_t>& keys);
    bool isReady(uint64_t key) const;
    bool isReady(uint32_t startAddr, uint32_t endAddr) const;
    void setAllowSyncSynthesis(bool allow);
    bool allowSyncSynthesis() const noexcept { return allowSyncSynthesis_; }
    void waitForPendingSynthesis();

    void loadExternalRom(const uint8_t* bytes, size_t len, bool littleEndian = false);
    void unloadExternalRom();
    bool hasExternalRom() const noexcept { return internalExtRom_.sampleCount > 0u; }

    bool loadQCard(int slot, const uint8_t* bytes, size_t len, bool littleEndian = false);
    void unloadQCard(int slot);
    bool hasQCard(int slot) const noexcept;

    bool loadSoundFontFile(const std::string& path);
    bool loadSoundFontMemory(const uint8_t* data, size_t len);
    void swapSoundFont(SoundFontBank& bank);
    void unloadSoundFont();
    bool hasSoundFont() const noexcept { return sf2_.isLoaded(); }
    const std::string& soundFontName() const noexcept { return sf2_.bankName(); }

    uint32_t cacheGeneration() const noexcept { return cacheGeneration_.load(std::memory_order_acquire); }
    size_t cacheSize() const noexcept { return cacheCount_; }
    void clearCache();

    uint32_t readWord32(uint32_t addr24) const;
    float readExternalSample(uint32_t sampleIndex) const;
    const SynthWaveCacheEntry* resolveVirtualWave(uint32_t startAddr, uint32_t loopStart, uint32_t endAddr, bool isOneShot);
    float readSample(int sampleIndex, uint32_t startAddr, uint32_t loopStart, uint32_t endAddr, bool isOneShot);

    static inline float readFromEntry(const SynthWaveCacheEntry& entry, uint32_t sampleIndex) noexcept {
        if (sampleIndex < entry.baseAddr) return 0.0f;
        const uint32_t rel = sampleIndex - entry.baseAddr;
        const int16_t* data = (entry.externalPtr != nullptr) ? entry.externalPtr : entry.samples.data();
        if (data == nullptr || entry.length <= 0) return 0.0f;
        const uint32_t len = static_cast<uint32_t>(entry.length);
        uint32_t idx = rel;
        if (idx >= len) {
            if (entry.isOneShot || entry.loopLength <= 0 || entry.loopStartOffset < 0) return 0.0f;
            const uint32_t lpOff = static_cast<uint32_t>(entry.loopStartOffset);
            if (rel < lpOff) return 0.0f;
            idx = lpOff + ((rel - lpOff) % static_cast<uint32_t>(entry.loopLength));
            if (idx >= len) return 0.0f;
        }
        return static_cast<float>(data[idx]) * (entry.gainScale * (1.0f / 32768.0f));
    }

private:
    struct RomBank {
        std::vector<uint8_t> bytes;
        size_t sampleCount = 0;
        bool littleEndian = false;
    };

    struct ZoneRange {
        uint32_t lo = 0;
        uint32_t hi = 0;
        uint64_t key = 0;
    };

    struct CacheSlot {
        uint64_t key = 0;
        SynthWaveCacheEntry entry;
        int16_t prev = -1;
        int16_t next = -1;
    };

    // Fixed-capacity open-addressed set for 24:24 zone keys (bit 63 is always 0; UINT64_MAX = empty).
    struct FixedKeySet {
        static constexpr uint64_t kEmpty = (std::numeric_limits<uint64_t>::max)();
        std::vector<uint64_t> slots;

        explicit FixedKeySet(size_t capacity = kKeySetSize) : slots(capacity, kEmpty) {}
        void clear() noexcept { std::fill(slots.begin(), slots.end(), kEmpty); }
        bool contains(uint64_t key) const noexcept;
        void insert(uint64_t key) noexcept;
        void erase(uint64_t key) noexcept;
    };

    struct SynthJob {
        uint64_t key = 0;
        uint32_t epoch = 0;
        WaveTimbre timbre = WaveTimbre::AnalogSaw;
        const WaveRecipe* recipe = nullptr;
        double rootMidi = 60.0; // Sounding pitch at the zone's root key
        double midKey = 60.0;
        int8_t lpFine = 0;
        uint8_t epromGain = 0;
        double maxUpSemitones = 0.0;
        uint32_t baseAddr = 0;
        uint32_t loopStart = 0;
        uint32_t endAddr = 0;
        bool isOneShot = false;
        bool stereoRight = false;
        bool isEpromOverride = false;
        bool softVelocity = false;
        uint32_t seed = 0;
        const int16_t* sf2Samples = nullptr; // Set only for reshaped zones
        Sf2Zone sf2Zone{};
        Qs61WaveShape shape;
        double sf2PitchScale = 1.0;
        float sf2GainScale = 1.0f;
    };

    struct CompletedJob {
        uint64_t key = 0;
        uint32_t epoch = 0;
        SynthWaveCacheEntry entry;
    };

    void rebuildVirtualDirectory();
    void parseEpromEmbeddedHeaders(const uint8_t* eprom, size_t epromSize,
                                   std::unordered_set<uint16_t>& outOverrideWaveIds);
    void registerZone(VirtualZoneInfo info);
    const VirtualZoneInfo* findZone(uint32_t startAddr, uint32_t loopStart, uint32_t endAddr) const;
    SynthWaveCacheEntry buildSf2Entry(const VirtualZoneInfo& zone) const;
    SynthJob makeSynthJob(uint64_t key, uint32_t startAddr, uint32_t loopStart,
                          uint32_t endAddr, bool isOneShot, const VirtualZoneInfo* zone) const;
    const SynthWaveCacheEntry* insertCacheEntry(uint64_t key, SynthWaveCacheEntry&& entry) noexcept;
    int16_t findCacheSlot(uint64_t key) const noexcept;
    void insertCacheHash(uint64_t key, int16_t slotIdx) noexcept;
    void eraseCacheHash(uint64_t key) noexcept;
    void moveSlotToFront(int16_t slotIdx) noexcept;
    void initCachePool() noexcept;
    void retireEntry(SynthWaveCacheEntry&& entry) noexcept;
    void flushRetireQueueLocked(bool& shouldNotify) noexcept;
    bool drainReadyQueue(bool blocking) noexcept;
    void resetAsyncQueues();
    void ensureWorkerStarted();
    void workerLoop();
    void prewarmZoneInfo(const VirtualZoneInfo& zone);
    WaveTimbre inferTimbreFromHint(uint32_t startAddr, bool isOneShot) const;

    static SynthWaveCacheEntry executeSynthJob(const SynthJob& job);
    static void synthesizeZone(
        std::vector<int16_t>& out,
        WaveTimbre timbre,
        double rootMidi,
        double midKey,
        int8_t lpFine,
        double maxUpSemitones,
        int loopStartOff,
        int loopLen,
        bool isOneShot,
        bool stereoRight,
        bool isEpromOverride,
        bool softVelocity,
        uint8_t epromGain,
        uint32_t seed);

    static uint32_t readBankWord32(const RomBank& bank, uint32_t wordOffset, uint32_t maxWords) noexcept;
    static float readBankSample(const RomBank& bank, uint32_t wordOffset, uint32_t maxWords) noexcept;
    static void bumpGeneration(std::atomic<uint32_t>& gen) noexcept;

    RomBank internalExtRom_{};
    std::array<RomBank, 2> cardRom_{};
    std::vector<uint8_t> epromCopy_;
    SoundFontBank sf2_;

    std::vector<uint16_t> virtualHeaderWords_;
    std::unordered_map<uint64_t, VirtualZoneInfo> virtualZonesByKey_;
    std::unordered_map<uint64_t, uint64_t> loopEndToZoneKey_;
    std::vector<ZoneRange> zoneRanges_;

    // Pre-allocated fixed-capacity LRU pool & open-addressed hash (zero RT heap allocs/frees).
    std::vector<CacheSlot> cacheSlots_;
    std::vector<int16_t> cacheHash_;
    int16_t lruHead_ = -1;
    int16_t lruTail_ = -1;
    int16_t freeHead_ = -1;
    size_t cacheCount_ = 0u;
    FixedKeySet localPendingKeys_;
    std::vector<CompletedJob> localCompleted_;
    std::vector<SynthWaveCacheEntry> localRetire_;
    uint32_t lastDropEpoch_ = 0u;
    std::atomic<uint32_t> cacheGeneration_{ 1u };
    // Default true for headless callers, unit tests, and offline preview renders;
    // RT audio hosts call setAllowSyncSynthesis(false) to avoid stalling the audio thread.
    bool allowSyncSynthesis_ = true;

    mutable std::mutex queueMutex_;
    std::condition_variable queueCv_;
    std::condition_variable doneCv_;
    std::vector<SynthJob> pendingRing_;
    size_t pendingHead_ = 0u;
    size_t pendingTail_ = 0u;
    size_t pendingCount_ = 0u;
    std::vector<CompletedJob> readyQueue_;
    std::vector<SynthWaveCacheEntry> retireQueue_;
    FixedKeySet inFlightKeys_;
    FixedKeySet readyKeys_;
    std::atomic<uint32_t> readyCount_{ 0u };
    std::atomic<uint32_t> workEpoch_{ 1u };
    std::atomic<uint32_t> dropEpoch_{ 0u };
    int activeWorkerJobs_ = 0;
    bool stopWorker_ = false;
    std::thread workerThread_;
};

} // namespace qs61
