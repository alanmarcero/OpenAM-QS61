#include "VirtualSoundRom.h"
#include <algorithm>
#include <cctype>
#include <cmath>

namespace qs61 {

namespace {

constexpr double kPi = 3.14159265358979323846;

struct GroupTimbreSpec {
    int groupId;
    WaveTimbre timbre;
    bool oneShot;
    std::vector<const char*> names;
};

const GroupTimbreSpec* findGroupSpec(int id) {
    static const std::vector<GroupTimbreSpec> kSpecs = {
        { 0,  WaveTimbre::Piano,       false, { "GrndPianoL", "GrndPianoR", "BritePiano", "Warm Piano", "HonkyTonk ", "ConcertPno", "Dark Grand", "RhodesSoft", "RhodesHard", "Wurly EP  ", "FM Tines  ", "Clavinet  ", "Harpsichrd", "CP80 Grand" } },
        { 1,  WaveTimbre::Chrmtc,      false, { "Vibes     ", "Marimba   ", "Xylophone ", "Celesta   ", "Glockenspl", "TubulrBell", "Kalimba   ", "MusicBox  ", "SteelDrum ", "CrystalBel" } },
        { 2,  WaveTimbre::Organ,       false, { "B3 Full   ", "B3 Perc   ", "Jazz Organ", "Rock Organ", "Rotary B3 ", "Pipe Organ", "ChurchOrg ", "Reed Organ", "Accordion ", "Harmonica " } },
        { 3,  WaveTimbre::Guitar,      false, { "NylonGuitr", "SteelGuitr", "JazzGuitr ", "CleanStrat", "MutedGuitr", "OverdrvGtr", "DistGuitar", "12StrGuitr", "Harp      ", "Banjo     " } },
        { 4,  WaveTimbre::Bass,        false, { "UprightBs ", "FingerBass", "Pick Bass ", "FretlessBs", "Slap Bass ", "SynthBass1", "SynthBass2", "Moog Bass ", "Sub Bass  ", "Acid Bass " } },
        { 5,  WaveTimbre::Strings,     false, { "WarmStrngs", "SlowStrngs", "FastStrngs", "SoloViolin", "SoloViola ", "SoloCello ", "Contrabass", "Pizzicato ", "MarcatoStr", "SynthStrng" } },
        { 6,  WaveTimbre::Brass,       false, { "BrassSect ", "Trumpet   ", "Flugelhorn", "Trombone  ", "FrenchHorn", "Tuba      ", "SynthBrass", "WarmBrass ", "MutedTrmpt" } },
        { 7,  WaveTimbre::Wdwind,      false, { "ConcertFlt", "Pan Flute ", "Piccolo   ", "Clarinet  ", "Oboe      ", "Bassoon   ", "Alto Sax  ", "Tenor Sax ", "SopranoSax", "Bari Sax  " } },
        { 8,  WaveTimbre::SynthSaw,    false, { "AnalogSaw ", "SuperSaw  ", "Fat Square", "Pulse Lead", "Sync Lead ", "Warm Pad  ", "PolySynth ", "Sweep Pad ", "Glass Pad ", "FM Synth  " } },
        { 9,  WaveTimbre::SynthSquare, false, { "Saw Wave  ", "SquareWave", "Pulse 25% ", "Triangle  ", "Sine Wave ", "DigiWave1 ", "DigiWave2 ", "BellWave  ", "ResoWave  ", "FormantWv " } },
        { 10, WaveTimbre::Noise,       false, { "WhiteNoise", "Pink Noise", "BreathNois", "Wind FX   ", "Surf Noise", "VinylCrckl", "Tape Hiss ", "Static    " } },
        { 11, WaveTimbre::Choir,       false, { "Choir Aah ", "Choir Ooh ", "Vocal Pad ", "GospelChr ", "Boys Choir", "Voice Syn ", "Angels Pad", "Alto Voice", "Jazz Scat " } },
        { 12, WaveTimbre::Ethnic,      false, { "Sitar     ", "Koto      ", "Shamisen  ", "Shakuhachi", "Bagpipe   ", "SitarDrone", "Oud       ", "Santoor   ", "Didgeridoo", "Mbira     " } },
        { 13, WaveTimbre::DrumKick,    true,  { "StudioKick", "Room Kick ", "808 Kick  ", "909 Kick  ", "TightSnare", "RoomSnare ", "Rimshot   ", "Clap      ", "ClosedHat ", "Open Hat  ", "CrashCym  ", "Ride Cym  ", "Low Tom   ", "Mid Tom   ", "High Tom  " } },
        { 14, WaveTimbre::DrumPerc,    true,  { "Conga High", "Conga Low ", "Bongo Hi  ", "Bongo Lo  ", "Timbale   ", "Agogo     ", "Cabasa    ", "Shaker    ", "Tambourine", "Cowbell   ", "Woodblock ", "Triangle  " } },
        { 15, WaveTimbre::Sfx,         false, { "SpaceSweep", "Laser Zap ", "Sub Drop  ", "Metal Hit ", "ReverseFX ", "Riser     ", "Chime FX  ", "Atmo Drone", "SciFi Pad ", "NoiseSweep" } },
        { 24, WaveTimbre::DrumPerc,    false, { "RhythmLp1 ", "RhythmLp2 ", "PercLoop1 ", "HatLoop1  ", "Groove 1  ", "Groove 2  " } },
        { 48, WaveTimbre::DrumKick,    true,  { "DM5 Kick1 ", "DM5 Kick2 ", "AcousticBD", "Tight Kick", "808 BassDr", "909 Kick  ", "Power Kick", "Sub Kick  " } },
        { 49, WaveTimbre::DrumSnare,   true,  { "DM5 Snare1", "StudioSD  ", "PiccoloSD ", "Rimshot   ", "808 Snare ", "909 Snare ", "BrushSnare", "HandClap  " } },
        { 50, WaveTimbre::DrumTom,     true,  { "Floor Tom ", "Low Tom   ", "Mid Tom   ", "High Tom  ", "808 Tom   ", "909 Tom   ", "Power Tom ", "Jazz Tom  " } },
        { 51, WaveTimbre::DrumHat,     true,  { "ClosedHat ", "Pedal Hat ", "Open Hat  ", "Crash 16  ", "Crash 18  ", "Ride Bell ", "Ride Edge ", "SplashCym " } },
        { 52, WaveTimbre::DrumPerc,    true,  { "Conga Slap", "Conga Open", "Bongo Hi  ", "Bongo Lo  ", "Cowbell   ", "Claves    ", "Shaker    ", "Tambourine" } },
        { 53, WaveTimbre::Sfx,         true,  { "Orch Hit  ", "Scratch 1 ", "Laser Hit ", "Bell Hit  ", "MetalClng ", "Zap FX    " } },
        { 54, WaveTimbre::SynthSaw,    true,  { "DrumWave1 ", "DrumWave2 ", "Sub Sine  ", "Click Wave", "NoiseBurst", "FM Perc   " } },
        { 61, WaveTimbre::DrumPerc,    true,  { "BeatLoop1 ", "BeatLoop2 ", "HatBeat 1 ", "PercBeat1 " } }
    };
    for (const auto& s : kSpecs) {
        if (s.groupId == id) return &s;
    }
    return nullptr;
}

std::string padName10(std::string s) {
    while (!s.empty() && s.back() == ' ') s.pop_back();
    if (s.size() > 10) s.resize(10);
    while (s.size() < 10) s.push_back(' ');
    return s;
}

std::string trimCopy(std::string s) {
    while (!s.empty() && s.back() == ' ') s.pop_back();
    size_t i = 0;
    while (i < s.size() && s[i] == ' ') ++i;
    return s.substr(i);
}

} // namespace

Qs61SoundRom::Qs61SoundRom()
    : virtualHeaderWords_(0x20000, 0) {}

void Qs61SoundRom::buildVirtualDirectoryFromEprom(const uint8_t* eprom, size_t epromSize) {
    std::fill(virtualHeaderWords_.begin(), virtualHeaderWords_.end(), uint16_t(0));
    virtualWavesByStart_.clear();
    synthCache_.clear();
    virtualWaveCount = 0;

    if (!eprom || epromSize < 0x10900) return;

    struct GrpEntry { int id; int count; uint32_t addr; };
    std::vector<GrpEntry> groups;
    for (int g = 0; g < 64; ++g) {
        const int count = eprom[0x10744 + g];
        const size_t off = 0x10784 + static_cast<size_t>(g) * 4;
        const uint32_t addr = (static_cast<uint32_t>(eprom[off]) << 24)
                            | (static_cast<uint32_t>(eprom[off + 1]) << 16)
                            | (static_cast<uint32_t>(eprom[off + 2]) << 8)
                            | static_cast<uint32_t>(eprom[off + 3]);
        if (count > 0 && addr >= 0x00000Au && addr < 0x01FF00u) {
            groups.push_back({ g, count, addr });
        }
    }
    std::sort(groups.begin(), groups.end(), [](const GrpEntry& a, const GrpEntry& b) {
        return a.addr < b.addr;
    });

    uint32_t nextSampleAddr = 0x040000u;
    constexpr uint32_t kSampleStride = 0x1800u;

    for (size_t gi = 0; gi < groups.size(); ++gi) {
        const auto& grp = groups[gi];
        const uint32_t maxEndWord = (gi + 1 < groups.size()) ? groups[gi + 1].addr : 0x01FFF0u;
        const GroupTimbreSpec* spec = findGroupSpec(grp.id);

        uint32_t cursor = grp.addr;
        for (int w = 0; w < grp.count; ++w) {
            if (cursor + 15 > maxEndWord) break;

            std::string baseName = "SynthWave ";
            WaveTimbre timbre = WaveTimbre::SynthSaw;
            bool isOneShot = false;
            if (spec) {
                timbre = spec->timbre;
                isOneShot = spec->oneShot;
                baseName = spec->names[static_cast<size_t>(w) % spec->names.size()];
                if (static_cast<size_t>(w) >= spec->names.size()) {
                    baseName = trimCopy(baseName) + " " + std::to_string((w % 9) + 1);
                }
            }
            const std::string name10 = padName10(baseName);

            if (grp.id == 0) {
                if (w >= 28 && w < 42) timbre = WaveTimbre::EPiano;
                else if (w >= 42) timbre = WaveTimbre::Guitar;
            } else if (grp.id == 8) {
                if (w % 4 == 1) timbre = WaveTimbre::SynthSquare;
                else if (w % 4 == 2) timbre = WaveTimbre::Pad;
            } else if (grp.id == 13) {
                const int m = w % 4;
                timbre = (m == 0) ? WaveTimbre::DrumKick
                       : (m == 1) ? WaveTimbre::DrumSnare
                       : (m == 2) ? WaveTimbre::DrumHat
                                  : WaveTimbre::DrumTom;
            }

            const uint32_t startAddr = nextSampleAddr;
            const uint32_t sampleLen = isOneShot ? 4800u : 3520u;
            const uint32_t endAddr = startAddr + sampleLen;
            const uint32_t loopOffset = isOneShot ? (sampleLen - 4u) : 2048u;
            const uint32_t loopStart = startAddr + loopOffset;

            nextSampleAddr += kSampleStride;
            if (nextSampleAddr >= 0x7F0000u) nextSampleAddr = 0x040000u;

            const int idGroup = (grp.id == 25) ? 0x10 : grp.id;
            virtualHeaderWords_[cursor + 0] = static_cast<uint16_t>(((idGroup & 0xFF) << 8) | (w & 0xFF));
            for (int c = 0; c < 5; ++c) {
                const uint8_t c0 = static_cast<uint8_t>(name10[static_cast<size_t>(c * 2)]);
                const uint8_t c1 = static_cast<uint8_t>(name10[static_cast<size_t>(c * 2 + 1)]);
                virtualHeaderWords_[cursor + 1 + c] = static_cast<uint16_t>((static_cast<uint16_t>(c0) << 8) | c1);
            }
            virtualHeaderWords_[cursor + 6] = 0x0000;
            virtualHeaderWords_[cursor + 7] = 0x8080;
            virtualHeaderWords_[cursor + 8] = 0x7F80;
            virtualHeaderWords_[cursor + 9] = 0x3C00; // Root C4 (60), fine 0
            virtualHeaderWords_[cursor + 10] = static_cast<uint16_t>(0x00FCu | ((loopOffset >> 16) & 0x0003u));
            virtualHeaderWords_[cursor + 11] = static_cast<uint16_t>(loopOffset & 0xFFFFu);
            virtualHeaderWords_[cursor + 12] = static_cast<uint16_t>(endAddr & 0xFFFFu);
            virtualHeaderWords_[cursor + 13] = static_cast<uint16_t>((((endAddr >> 16) & 0x7Fu) << 8) | ((startAddr >> 16) & 0x7Fu));
            virtualHeaderWords_[cursor + 14] = static_cast<uint16_t>(startAddr & 0xFFFFu);

            VirtualWaveInfo info;
            info.groupId = grp.id;
            info.waveIdx = w;
            info.name = trimCopy(name10);
            info.timbre = timbre;
            info.startAddr = startAddr;
            info.loopStart = loopStart;
            info.endAddr = endAddr;
            info.isOneShot = isOneShot;
            info.variation = w;
            virtualWavesByStart_.emplace(startAddr, std::move(info));

            cursor += 15;
            ++virtualWaveCount;
        }
    }
}

void Qs61SoundRom::loadExternalRom(const uint8_t* bytes, size_t len, bool littleEndian) {
    externalRom_.assign(bytes, bytes + len);
    externalLittleEndian_ = littleEndian;
    externalSampleCount_ = len >> 1;
}

void Qs61SoundRom::unloadExternalRom() {
    externalRom_.clear();
    externalSampleCount_ = 0;
}

uint32_t Qs61SoundRom::readWord32(uint32_t addr24) const {
    addr24 &= 0xFFFFFFu;
    if (addr24 >= 0x800000u) {
        return 0xFFFFFFFFu;
    }

    if (!externalRom_.empty()) {
        const size_t byteOff = static_cast<size_t>(addr24) * 2;
        if (byteOff + 3 < externalRom_.size()) {
            if (externalLittleEndian_) {
                const uint32_t w0 = externalRom_[byteOff] | (static_cast<uint32_t>(externalRom_[byteOff + 1]) << 8);
                const uint32_t w1 = externalRom_[byteOff + 2] | (static_cast<uint32_t>(externalRom_[byteOff + 3]) << 8);
                return (w0 << 16) | w1;
            }
            return (static_cast<uint32_t>(externalRom_[byteOff]) << 24)
                 | (static_cast<uint32_t>(externalRom_[byteOff + 1]) << 16)
                 | (static_cast<uint32_t>(externalRom_[byteOff + 2]) << 8)
                 | static_cast<uint32_t>(externalRom_[byteOff + 3]);
        }
        return 0xFFFFFFFFu;
    }

    if (addr24 + 1 < virtualHeaderWords_.size()) {
        return (static_cast<uint32_t>(virtualHeaderWords_[addr24]) << 16)
             | static_cast<uint32_t>(virtualHeaderWords_[addr24 + 1]);
    }
    return 0;
}

float Qs61SoundRom::readSample(int sampleIndex, uint32_t startAddr, uint32_t loopStart, uint32_t endAddr, bool isOneShot) {
    if (!externalRom_.empty()) {
        const size_t idx = static_cast<size_t>(sampleIndex & 0x7FFFFF);
        if (idx >= externalSampleCount_) return 0.0f;
        const size_t b = idx << 1;
        const int16_t s16 = externalLittleEndian_
            ? static_cast<int16_t>(externalRom_[b] | (static_cast<uint16_t>(externalRom_[b + 1]) << 8))
            : static_cast<int16_t>((static_cast<uint16_t>(externalRom_[b]) << 8) | externalRom_[b + 1]);
        return static_cast<float>(s16) / 32768.0f;
    }

    const auto& entry = getOrBuildVirtualWave(startAddr, loopStart, endAddr, isOneShot);
    const int rel = sampleIndex - static_cast<int>(entry.baseAddr);
    if (rel < 0) return 0.0f;
    if (rel < entry.length) {
        return static_cast<float>(entry.samples[static_cast<size_t>(rel)]) / 32768.0f;
    }
    if (!entry.isOneShot && entry.loopLength > 0) {
        const int loopRel = ((rel - entry.loopStartOffset) % entry.loopLength + entry.loopLength) % entry.loopLength;
        return static_cast<float>(entry.samples[static_cast<size_t>(entry.loopStartOffset + loopRel)]) / 32768.0f;
    }
    return 0.0f;
}

const SynthWaveCacheEntry& Qs61SoundRom::getOrBuildVirtualWave(uint32_t startAddr, uint32_t loopStart, uint32_t endAddr, bool isOneShot) {
    const uint32_t key = startAddr & 0xFFFFFFu;
    auto it = synthCache_.find(key);
    if (it != synthCache_.end()) return it->second;

    if (synthCache_.size() > 512) {
        synthCache_.erase(synthCache_.begin());
    }

    auto metaIt = virtualWavesByStart_.find(key);
    const WaveTimbre timbre = (metaIt != virtualWavesByStart_.end())
        ? metaIt->second.timbre
        : inferTimbreFromHint(startAddr, isOneShot);
    const int variation = (metaIt != virtualWavesByStart_.end())
        ? metaIt->second.variation
        : static_cast<int>((startAddr >> 8) & 15u);
    const bool oneShot = (metaIt != virtualWavesByStart_.end())
        ? metaIt->second.isOneShot
        : isOneShot;

    const int rawSpan = (endAddr > startAddr) ? static_cast<int>(endAddr - startAddr) : 3520;
    const int rawLoopLen = (!oneShot && endAddr > loopStart && loopStart >= startAddr)
        ? static_cast<int>(endAddr - loopStart) : 0;

    constexpr int kMaxLen = 16384;
    int length = std::min(kMaxLen, std::max(256, rawSpan));
    int loopStartOffset = 0;
    int loopLength = 0;

    if (!oneShot) {
        if (rawLoopLen >= 32 && rawLoopLen <= kMaxLen) {
            loopLength = rawLoopLen;
            loopStartOffset = std::min(std::max(0, static_cast<int>(loopStart - startAddr)), kMaxLen - loopLength);
            length = std::max(length, loopStartOffset + loopLength);
        } else {
            loopLength = 1472;
            loopStartOffset = std::min(1024, std::max(0, length - loopLength));
            length = loopStartOffset + loopLength;
        }
    }

    SynthWaveCacheEntry entry;
    entry.samples.resize(static_cast<size_t>(length));
    entry.baseAddr = startAddr;
    entry.length = length;
    entry.loopStartOffset = loopStartOffset;
    entry.loopLength = loopLength;
    entry.isOneShot = oneShot;

    synthesizeTimbre(entry.samples, timbre, loopLength, oneShot, startAddr ^ static_cast<uint32_t>(variation * 997));
    auto res = synthCache_.emplace(key, std::move(entry));
    return res.first->second;
}

WaveTimbre Qs61SoundRom::inferTimbreFromHint(uint32_t startAddr, bool isOneShot) const {
    if (isOneShot) return WaveTimbre::DrumKick;
    std::string h = hintCategory;
    std::transform(h.begin(), h.end(), h.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    auto has = [&](const char* s) { return h.find(s) != std::string::npos; };
    if (has("piano") || has("stereo") || has("88")) return WaveTimbre::Piano;
    if (has("road") || has("tine") || has("wurl") || has("ep")) return WaveTimbre::EPiano;
    if (has("organ") || has("b3")) return WaveTimbre::Organ;
    if (has("bass")) return WaveTimbre::Bass;
    if (has("violin") || has("str") || has("orch")) return WaveTimbre::Strings;
    if (has("brass") || has("flug") || has("horn") || has("trump")) return WaveTimbre::Brass;
    if (has("flute") || has("sax") || has("clar")) return WaveTimbre::Wdwind;
    if (has("choir") || has("vox") || has("ooh")) return WaveTimbre::Choir;
    if (has("bell") || has("vibe") || has("marim")) return WaveTimbre::Chrmtc;
    if (has("guit") || has("clav") || has("harp")) return WaveTimbre::Guitar;
    if (has("pad") || has("air") || has("warm")) return WaveTimbre::Pad;
    return (startAddr & 0x200000u) ? WaveTimbre::Piano : WaveTimbre::SynthSaw;
}

void Qs61SoundRom::synthesizeTimbre(std::vector<int16_t>& out, WaveTimbre timbre, int loopLen, bool isOneShot, uint32_t seed) {
    const int len = static_cast<int>(out.size());
    constexpr double kTargetPeriod = 48000.0 / 261.625565;
    const int cyclesInLoop = (loopLen > 0) ? std::max(1, static_cast<int>(std::lround(loopLen / kTargetPeriod))) : 1;
    const double period = (loopLen > 0) ? (static_cast<double>(loopLen) / cyclesInLoop) : kTargetPeriod;
    const double w0 = (2.0 * kPi) / period;

    uint32_t rng = seed ^ 0x5A3C9E17u;
    auto nextNoise = [&]() -> double {
        rng = rng * 1664525u + 1013904223u;
        return (static_cast<double>(rng >> 16) / 32768.0) - 1.0;
    };

    const int variant = static_cast<int>((seed >> 3) & 7u);
    const double brightBias = 0.75 + variant * 0.06;

    for (int i = 0; i < len; ++i) {
        const double p = i * w0;
        const double t = i / 48000.0;
        double v = 0.0;

        switch (timbre) {
            case WaveTimbre::Piano: {
                const double decay = std::exp(-t * 2.4);
                const double hammer = (i < 320) ? nextNoise() * 0.10 * std::exp(-i / 55.0) : 0.0;
                v = 0.52 * std::sin(p)
                  + 0.26 * std::sin(2.0 * p + 0.15)
                  + 0.15 * std::sin(3.0 * p + 0.4) * (0.45 + 0.55 * decay)
                  + 0.095 * std::sin(4.0 * p + 0.8) * (0.35 + 0.65 * decay) * brightBias
                  + 0.06 * std::sin(5.0 * p + 1.0) * decay * brightBias
                  + 0.038 * std::sin(6.0 * p) * decay
                  + 0.022 * std::sin(7.0 * p) * decay
                  + hammer;
                break;
            }
            case WaveTimbre::EPiano: {
                const double tine = std::exp(-t * 4.2);
                v = 0.66 * std::sin(p)
                  + 0.18 * std::sin(2.0 * p)
                  + 0.13 * std::sin(3.0 * p) * (0.25 + 0.75 * tine)
                  + 0.11 * std::sin(7.0 * p) * tine
                  + 0.05 * std::sin(14.0 * p) * tine * tine;
                break;
            }
            case WaveTimbre::Chrmtc: {
                const double ring = std::exp(-t * 2.5);
                v = 0.56 * std::sin(p)
                  + 0.24 * std::sin(2.0 * p) * (0.3 + 0.7 * ring)
                  + 0.18 * std::sin(4.0 * p) * ring
                  + 0.11 * std::sin(6.0 * p) * ring * ring;
                break;
            }
            case WaveTimbre::Organ: {
                const double d = (variant & 1) ? 0.18 : 0.08;
                v = 0.38 * std::sin(p) + 0.28 * std::sin(2.0 * p) + 0.19 * std::sin(3.0 * p)
                  + 0.17 * std::sin(4.0 * p) + d * std::sin(6.0 * p) + 0.09 * std::sin(8.0 * p);
                break;
            }
            case WaveTimbre::Guitar:
            case WaveTimbre::Ethnic: {
                const double pluck = std::exp(-t * 3.2);
                v = 0.46 * std::sin(p)
                  + 0.27 * std::sin(2.0 * p + 0.2)
                  + 0.18 * std::sin(3.0 * p) * (0.35 + 0.65 * pluck)
                  + 0.13 * std::sin(4.0 * p) * pluck
                  + 0.09 * std::sin(5.0 * p) * pluck
                  + 0.06 * std::sin(6.0 * p) * pluck;
                break;
            }
            case WaveTimbre::Bass:
                v = 0.62 * std::sin(p) + 0.30 * std::sin(2.0 * p + 0.1) + 0.16 * std::sin(3.0 * p)
                  + 0.09 * std::sin(4.0 * p) + 0.05 * std::sin(5.0 * p);
                break;
            case WaveTimbre::Strings:
            case WaveTimbre::Pad: {
                const double slow = (loopLen > 0) ? std::sin((2.0 * kPi * i) / loopLen) : std::sin(t * 4.0);
                double s = 0.0;
                for (int h = 1; h <= 10; ++h) {
                    s += (1.0 / h) * std::sin(h * p + h * 0.3 + (h > 1 ? slow * 0.14 * h : 0.0));
                }
                v = s * 0.52;
                break;
            }
            case WaveTimbre::Brass: {
                static constexpr double kAmps[] = { 0.44, 0.36, 0.28, 0.22, 0.17, 0.13, 0.09, 0.06, 0.04 };
                for (int h = 0; h < 9; ++h) v += kAmps[h] * std::sin((h + 1) * p);
                v *= 0.65;
                break;
            }
            case WaveTimbre::Wdwind: {
                const double breath = (i < 600) ? nextNoise() * 0.05 * std::exp(-i / 250.0) : 0.0;
                v = 0.64 * std::sin(p) + 0.22 * std::sin(2.0 * p) + 0.09 * std::sin(3.0 * p) + 0.04 * std::sin(4.0 * p) + breath;
                break;
            }
            case WaveTimbre::SynthSaw: {
                double s = 0.0;
                for (int h = 1; h <= 14; ++h) s += ((h & 1) ? 1.0 : -1.0) * (1.0 / h) * std::sin(h * p);
                v = s * 0.56;
                break;
            }
            case WaveTimbre::SynthSquare: {
                double s = 0.0;
                for (int h = 1; h <= 13; h += 2) s += (1.0 / h) * std::sin(h * p);
                v = s * 0.70;
                break;
            }
            case WaveTimbre::Noise:
            case WaveTimbre::Sfx:
                v = nextNoise() * 0.45 + 0.35 * std::sin(p) + 0.2 * std::sin(2.5 * p);
                break;
            case WaveTimbre::Choir:
                v = 0.46 * std::sin(p) + 0.16 * std::sin(2.0 * p) + 0.30 * std::sin(3.0 * p)
                  + 0.24 * std::sin(4.0 * p) + 0.12 * std::sin(7.0 * p);
                break;
            case WaveTimbre::DrumKick: {
                const double env = std::exp(-t * 14.0);
                const double phase = 2.0 * kPi * (50.0 * t + (165.0 / 42.0) * (1.0 - std::exp(-t * 42.0)));
                const double click = (i < 140) ? nextNoise() * 0.22 * std::exp(-i / 35.0) : 0.0;
                v = (std::sin(phase) * 0.9 + click) * env;
                break;
            }
            case WaveTimbre::DrumSnare: {
                const double body = std::sin(2.0 * kPi * 195.0 * t) * std::exp(-t * 25.0) * 0.55;
                const double wires = nextNoise() * std::exp(-t * 15.0) * 0.65;
                v = body + wires;
                break;
            }
            case WaveTimbre::DrumHat: {
                const double metal = std::sin(2.0 * kPi * 3420.0 * t) * 0.2 + std::sin(2.0 * kPi * 5180.0 * t) * 0.2 + nextNoise() * 0.6;
                v = metal * std::exp(-t * 38.0);
                break;
            }
            case WaveTimbre::DrumTom: {
                const double env = std::exp(-t * 11.0);
                const double phase = 2.0 * kPi * (115.0 * t + (95.0 / 24.0) * (1.0 - std::exp(-t * 24.0)));
                v = std::sin(phase) * 0.85 * env;
                break;
            }
            case WaveTimbre::DrumPerc: {
                const double env = std::exp(-t * 18.0);
                v = (std::sin(2.0 * kPi * (260.0 + variant * 45.0) * t) * 0.65 + nextNoise() * 0.25) * env;
                break;
            }
        }

        if (isOneShot && i > len - 64) {
            v *= static_cast<double>(len - i) / 64.0;
        }
        out[static_cast<size_t>(i)] = static_cast<int16_t>(std::lround(std::clamp(v, -0.98, 0.98) * 32767.0));
    }
}

} // namespace qs61
