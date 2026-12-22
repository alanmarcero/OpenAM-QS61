#pragma once

#include <cstddef>
#include <cstdint>
#include <string>
#include <unordered_map>
#include <vector>

namespace qs61 {

inline constexpr float kNormalizedPeak = 0.9f;

/**
 * Resolved SoundFont 2 (SF2.01) zone produced by intersecting a preset zone
 * with an instrument zone and binding the referenced 16-bit PCM sample header.
 */
struct Sf2Zone {
    uint8_t keyLo = 0;
    uint8_t keyHi = 127;
    uint8_t velLo = 0;
    uint8_t velHi = 127;
    uint8_t rootKey = 60;
    int16_t coarseTune = 0;      // semitones (-120..+120)
    int16_t fineTuneCents = 0;   // cents (incl. shdr.pitchCorrection)
    uint32_t sampleRate = 44100;
    uint32_t start = 0;          // sample index in smpl
    uint32_t end = 0;            // exclusive sample index
    uint32_t loopStart = 0;      // sample index in smpl (start <= loopStart < loopEnd <= end)
    uint32_t loopEnd = 0;        // exclusive sample index
    uint8_t sampleModes = 0;     // 0=oneshot, 1=loop, 3=loop+release
    uint16_t sampleType = 1;     // 1=mono, 2=right, 4=left, 8=linked (ROM samples excluded)
    int16_t attenuationCb = 0;   // centibels (0..1440); SF2.01 is 0.1 dB/cB (10^(-cb/200)),
                                 // EMU8k/FluidSynth uses 0.4 * 0.1 dB/cB (10^(-cb/500))
    int16_t pan = 0;             // -500..+500 (0.1% units)
    int16_t scaleTuning = 100;   // cents per MIDI key (0..1200)
    float peak = 1.0f;           // largest sample magnitude (0..1)
    float gain = 1.0f;           // attenuation, scaled so the preset's loudest zone peaks at kNormalizedPeak
};

/**
 * Zero-dependency, strictly bounds-checked SoundFont 2 (.sf2 RIFF sfbk) parser.
 *
 * loadFromFile validates the RIFF layout and resolves pdta metadata before
 * streaming the smpl chunk directly into a single std::vector<int16_t> without
 * keeping a duplicate copy of the raw file in memory.
 */
class SoundFontBank {
public:
    bool loadFromMemory(const uint8_t* data, size_t len);
    bool loadFromFile(const std::string& path);
    void unload();

    bool isLoaded() const noexcept;
    const std::string& bankName() const noexcept;
    size_t sampleCount() const noexcept;
    size_t presetCount() const noexcept;

    const std::vector<Sf2Zone>* findPresetZones(uint16_t bank, uint16_t program, bool fallbackBank0 = true) const;

    // Filter stereo/mono channel: stereoRight=false keeps mono+left, true keeps mono+right.
    std::vector<Sf2Zone> selectZones(uint16_t bank, uint16_t program, bool stereoRight) const;

    const int16_t* sampleData() const noexcept;
    float readSample(uint32_t idx) const noexcept;

private:
    bool loaded_ = false;
    std::string bankName_;
    std::vector<int16_t> samples_;
    std::unordered_map<uint32_t, std::vector<Sf2Zone>> presets_;
};

} // namespace qs61
