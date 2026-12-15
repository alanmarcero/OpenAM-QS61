#pragma once

#include <cstdint>
#include <string>
#include <unordered_map>
#include <vector>

namespace qs61 {

enum class WaveTimbre {
    Piano, EPiano, Chrmtc, Organ, Guitar, Bass, Strings, Brass, Wdwind,
    SynthSaw, SynthSquare, Noise, Choir, Ethnic, Pad, Sfx,
    DrumKick, DrumSnare, DrumTom, DrumHat, DrumPerc
};

struct VirtualWaveInfo {
    int groupId = 0;
    int waveIdx = 0;
    std::string name;
    WaveTimbre timbre = WaveTimbre::SynthSaw;
    uint32_t startAddr = 0;
    uint32_t loopStart = 0;
    uint32_t endAddr = 0;
    bool isOneShot = false;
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
 * Alesis QS6.1 16 MB Sound ROM Subsystem (External Hardware ROM + Virtual 16 MB Sound ROM)
 */
class Qs61SoundRom {
public:
    std::string hintCategory;
    int virtualWaveCount = 0;

    Qs61SoundRom();

    void buildVirtualDirectoryFromEprom(const uint8_t* eprom, size_t epromSize);
    void loadExternalRom(const uint8_t* bytes, size_t len, bool littleEndian = false);
    void unloadExternalRom();
    bool hasExternalRom() const { return !externalRom_.empty() && externalSampleCount_ > 0; }
    void clearCache() { synthCache_.clear(); }

    uint32_t readWord32(uint32_t addr24) const;
    float readSample(int sampleIndex, uint32_t startAddr, uint32_t loopStart, uint32_t endAddr, bool isOneShot);

private:
    const SynthWaveCacheEntry& getOrBuildVirtualWave(uint32_t startAddr, uint32_t loopStart, uint32_t endAddr, bool isOneShot);
    WaveTimbre inferTimbreFromHint(uint32_t startAddr, bool isOneShot) const;
    static void synthesizeTimbre(std::vector<int16_t>& out, WaveTimbre timbre, int loopLen, bool isOneShot, uint32_t seed);

    std::vector<uint8_t> externalRom_;
    bool externalLittleEndian_ = false;
    size_t externalSampleCount_ = 0;

    std::vector<uint16_t> virtualHeaderWords_;
    std::unordered_map<uint32_t, VirtualWaveInfo> virtualWavesByStart_;
    std::unordered_map<uint32_t, SynthWaveCacheEntry> synthCache_;
};

} // namespace qs61
