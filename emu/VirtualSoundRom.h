#pragma once

#include <cstddef>
#include <cstdint>
#include <string>
#include <unordered_map>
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
    uint32_t startAddr = 0;
    uint32_t loopStart = 0;
    uint32_t endAddr = 0;
    bool isOneShot = false;
    bool stereoRight = false;
    int variation = 0;
};

struct SynthWaveCacheEntry {
    std::vector<int16_t> samples;
    uint32_t baseAddr = 0;
    int length = 0;
    int loopStartOffset = 0;
    int loopLength = 0;
    bool isOneShot = false;
};

/**
 * Alesis QS6.1 16 MB Sound ROM Subsystem
 *
 * Supports:
 *  1. External 16 MB hardware Sound ROM dump (raw 16-bit PCM & headers).
 *  2. Built-in Multi-Zone Virtual 16 MB Sound ROM:
 *     - Parses real EPROM-embedded override multisample headers (0x010002..0x010743, including
 *       the 20-zone GrndPianoR, VibesWave, NylonGuitr, Harp, Flute, Soft Chirp, Soft Rez, etc.)
 *       so every embedded zone synthesizes at its exact hardware root note + fine tune.
 *     - Builds a spec-compliant 1-based multi-zone Alesis Sound ROM directory from EPROM
 *       0x010744/0x010784 with up to 8 keyzones per wave and 2+ second physically-modeled,
 *       modal, Karplus-Strong, FM, and analog 48 kHz PCM waveforms.
 */
class Qs61SoundRom {
public:
    std::string hintCategory;
    int virtualWaveCount = 0;

    Qs61SoundRom();

    void buildVirtualDirectoryFromEprom(const uint8_t* eprom, size_t epromSize);
    void prewarmCorePianoZones();
    void loadExternalRom(const uint8_t* bytes, size_t len, bool littleEndian = false);
    void unloadExternalRom();
    bool hasExternalRom() const { return !externalRom_.empty() && externalSampleCount_ > 0; }
    uint32_t cacheGeneration() const { return cacheGeneration_; }
    void clearCache();

    uint32_t readWord32(uint32_t addr24) const;
    float readExternalSample(uint32_t sampleIndex) const;
    const SynthWaveCacheEntry* resolveVirtualWave(uint32_t startAddr, uint32_t loopStart, uint32_t endAddr, bool isOneShot);
    float readSample(int sampleIndex, uint32_t startAddr, uint32_t loopStart, uint32_t endAddr, bool isOneShot);

    static inline float readFromEntry(const SynthWaveCacheEntry& entry, uint32_t sampleIndex) {
        const int rel = static_cast<int>(sampleIndex) - static_cast<int>(entry.baseAddr);
        if (rel < 0) return 0.0f;
        if (rel < entry.length) {
            return static_cast<float>(entry.samples[static_cast<size_t>(rel)]) * (1.0f / 32768.0f);
        }
        if (!entry.isOneShot && entry.loopLength > 0) {
            const int loopRel = ((rel - entry.loopStartOffset) % entry.loopLength + entry.loopLength) % entry.loopLength;
            return static_cast<float>(entry.samples[static_cast<size_t>(entry.loopStartOffset + loopRel)]) * (1.0f / 32768.0f);
        }
        return 0.0f;
    }

private:
    void parseEpromEmbeddedHeaders(const uint8_t* eprom, size_t epromSize);
    WaveTimbre inferTimbreFromHint(uint32_t startAddr, bool isOneShot) const;
    static void synthesizeZone(
        std::vector<int16_t>& out,
        WaveTimbre timbre,
        double rootMidi,
        int loopStartOff,
        int loopLen,
        bool isOneShot,
        bool stereoRight,
        uint32_t seed);

    std::vector<uint8_t> externalRom_;
    bool externalLittleEndian_ = false;
    size_t externalSampleCount_ = 0;

    std::vector<uint16_t> virtualHeaderWords_;
    std::unordered_map<uint32_t, VirtualZoneInfo> virtualZonesByStart_;
    std::unordered_map<uint32_t, SynthWaveCacheEntry> synthCache_;
    uint32_t cacheGeneration_ = 1;
};

} // namespace qs61
