#include "PluginProcessor.h"
#include "PluginEditor.h"
#include "Qs61PresetData.h"

#include <juce_audio_formats/juce_audio_formats.h>
#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstring>

#if defined(__x86_64__) || defined(_M_X64) || defined(__i386__) || defined(_M_IX86)
#include <immintrin.h>
#define OPENAM_CPU_PAUSE() _mm_pause()
#endif
#if (defined(__aarch64__) || defined(_M_ARM64)) && !defined(OPENAM_CPU_PAUSE)
#define OPENAM_CPU_PAUSE() __asm__ __volatile__("yield")
#endif
#if !defined(OPENAM_CPU_PAUSE)
#define OPENAM_CPU_PAUSE() std::atomic_signal_fence(std::memory_order_seq_cst)
#endif

namespace {

constexpr uint32_t kStateMagic = 0x51533631u; // 'QS61' (legacy v1 binary)
constexpr uint32_t kStateVersion = 1u;
constexpr double kPi = 3.14159265358979323846;
constexpr size_t kFirmwareMinBytes = 0x40000u;
constexpr size_t kFirmwareMaxBytes = 0x80000u; // 512 KB (matches Qs61Board::kRomSize)
constexpr size_t kSampleRomMinBytes = 0x100000u;
constexpr size_t kSampleRomMaxBytes = 0x4000000u;
constexpr uint64_t kSoundFontMinBytes = 12ull;
constexpr uint64_t kSoundFontMaxBytes = 0x40000000ull; // 1 GiB safety cap
constexpr int64_t kSampleRomArchiveThreshold = 0x100000; // 1 MB (matches kSampleRomMinBytes)
constexpr size_t kMaxInitialZipReserve = 0x100000u; // Cap upfront reserve against spoofed zip metadata
constexpr size_t kSramMagicOffset = 0x1862u;
constexpr size_t kSramUserBank = 0x10000u;
constexpr size_t kProgramStride = 349u;
constexpr std::array<size_t, 4> kRomBankOffsets = { 0x20000u, 0x30000u, 0x40000u, 0x50000u };

constexpr const char* kParamIds[] = {
    "master_vol", "ctrl_a", "ctrl_b", "ctrl_c", "ctrl_d",
    "pitch_wheel", "mod_wheel", "sustain", "fx_mix"
};

int paramIndexForId(const juce::String& id) noexcept {
    static_assert(std::size(kParamIds) == 9u, "kParamIds must match kNumParams");
    for (size_t i = 0; i < std::size(kParamIds); ++i) {
        if (id == kParamIds[i]) return static_cast<int>(i);
    }
    return -1;
}

uint8_t primaryMidiChannel0(const suite::RtSettings& rt) noexcept {
    const int ch1 = (rt.midiChannelFilter > 0) ? std::clamp(rt.midiChannelFilter, 1, 16) : 1;
    return static_cast<uint8_t>(ch1 - 1);
}

bool isPrimaryProgramChannel(int ch1to16, const suite::RtSettings& rt) noexcept {
    return ch1to16 == static_cast<int>(primaryMidiChannel0(rt)) + 1;
}

float masterDbToLinear(float db) noexcept {
    const float safe = std::isfinite(db) ? std::clamp(db, -60.0f, 12.0f) : 0.0f;
    return (safe <= -59.5f) ? 0.0f : std::pow(10.0f, safe * 0.05f);
}

float nextUniform01(uint32_t& state) noexcept {
    uint32_t x = state;
    x ^= x << 13;
    x ^= x >> 17;
    x ^= x << 5;
    state = (x != 0u) ? x : 0x9E3779B9u;
    return static_cast<float>(state >> 8) * (1.0f / 16777216.0f);
}

void applyAuthenticDac16(float* buf, int count, uint32_t& rng) noexcept {
    if (!buf || count <= 0) return;
    constexpr float kScale = 32768.0f;
    constexpr float kInvScale = 1.0f / 32768.0f;
    constexpr float kMaxPos = 32767.0f * kInvScale;
    for (int i = 0; i < count; ++i) {
        const float x = buf[i];
        if (!std::isfinite(x)) { buf[i] = 0.0f; continue; }
        if (std::fabs(x) <= 1e-9f) continue; // Preserve digital silence
        const float clamped = std::clamp(x, -1.0f, kMaxPos);
        const float tpdf = nextUniform01(rng) - nextUniform01(rng);
        const float q = std::floor(clamped * kScale + tpdf + 0.5f);
        buf[i] = std::clamp(q, -32768.0f, 32767.0f) * kInvScale;
    }
}

void applyStereoWidth(float* left, float* right, int count, float spread01) noexcept {
    if (!left || !right || left == right || count <= 0 || spread01 <= 0.001f) return;
    const float width = 1.0f + std::clamp(spread01, 0.0f, 1.0f);
    for (int i = 0; i < count; ++i) {
        const float mid = 0.5f * (left[i] + right[i]);
        const float side = 0.5f * (left[i] - right[i]) * width;
        left[i] = mid + side;
        right[i] = mid - side;
    }
}

bool hasRomExtension(const juce::String& name) {
    const auto lower = name.toLowerCase();
    return lower.endsWith(".bin") || lower.endsWith(".rom") || lower.endsWith(".img")
        || lower.endsWith(".eprom") || lower.endsWith(".srom");
}

bool isAsciiAlnum(uint8_t c) noexcept {
    return (c >= '0' && c <= '9') || (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z');
}

bool hasWarmBootSramMagic(const std::vector<uint8_t>& sram) noexcept {
    return sram.size() > kSramMagicOffset + 1u
        && sram[kSramMagicOffset] == 0x9Au
        && sram[kSramMagicOffset + 1u] == 0x37u;
}

uint16_t readWord16(const uint8_t* bytes, size_t byteOff, bool littleEndian) noexcept {
    if (littleEndian) {
        return static_cast<uint16_t>(bytes[byteOff] | (static_cast<uint16_t>(bytes[byteOff + 1u]) << 8));
    }
    return static_cast<uint16_t>((static_cast<uint16_t>(bytes[byteOff]) << 8) | bytes[byteOff + 1u]);
}

int scoreSampleRomEndianness(const uint8_t* eprom, size_t epromSize,
                             const uint8_t* srom, size_t sromSize,
                             bool littleEndian) noexcept {
    if (!eprom || !srom || epromSize < 0x10884u) return 0;
    int score = 0;
    for (int g = 0; g < 64; ++g) {
        const int count = eprom[0x10744u + static_cast<size_t>(g)];
        if (count <= 0) continue;
        const size_t off = 0x10784u + static_cast<size_t>(g) * 4u;
        const uint32_t addr = (static_cast<uint32_t>(eprom[off]) << 24)
                            | (static_cast<uint32_t>(eprom[off + 1u]) << 16)
                            | (static_cast<uint32_t>(eprom[off + 2u]) << 8)
                            | static_cast<uint32_t>(eprom[off + 3u]);
        if (addr < 0x00000Au || addr >= 0x01FF00u) continue;
        const size_t byteOff = static_cast<size_t>(addr) * 2u;
        if (byteOff + 12u > sromSize) continue;

        const uint16_t expectedId = static_cast<uint16_t>((static_cast<unsigned>(g) << 8) | 1u);
        if (readWord16(srom, byteOff, littleEndian) == expectedId) {
            score += 20;
        }
        for (size_t k = 0; k < 5u; ++k) {
            const uint16_t w = readWord16(srom, byteOff + 2u + k * 2u, littleEndian);
            const uint8_t chars[2] = { static_cast<uint8_t>(w >> 8), static_cast<uint8_t>(w & 0xFFu) };
            for (uint8_t c : chars) {
                if (isAsciiAlnum(c)) { score += 2; continue; }
                if (c >= 0x20u && c <= 0x7Eu) { score += 1; continue; }
                score -= 4;
            }
        }
        const uint8_t firstChar = static_cast<uint8_t>(readWord16(srom, byteOff + 2u, littleEndian) >> 8);
        if (firstChar > 0x20u && firstChar <= 0x7Eu) {
            score += 2;
        }
    }
    return score;
}

bool detectSampleRomLittleEndian(const uint8_t* eprom, size_t epromSize,
                                 const uint8_t* srom, size_t sromSize) noexcept {
    const int scoreBe = scoreSampleRomEndianness(eprom, epromSize, srom, sromSize, false);
    const int scoreLe = scoreSampleRomEndianness(eprom, epromSize, srom, sromSize, true);
    return scoreLe > scoreBe;
}

bool hasAlesisTagAt(const uint8_t* card, size_t off, bool littleEndian) noexcept {
    static constexpr uint8_t kTag[6] = { 'a', 'l', 'e', 's', 'i', 's' };
    for (size_t k = 0u; k < 3u; ++k) {
        const uint16_t w = readWord16(card, off + k * 2u, littleEndian);
        if (static_cast<uint8_t>((w >> 8) | 0x20u) != kTag[k * 2u]) return false;
        if (static_cast<uint8_t>((w & 0xFFu) | 0x20u) != kTag[k * 2u + 1u]) return false;
    }
    return true;
}

bool hasPlausibleWaveHeaderAt(const uint8_t* card, size_t off, bool littleEndian, bool& isCardGroup) noexcept {
    const uint16_t id = readWord16(card, off, littleEndian);
    const uint8_t grp = static_cast<uint8_t>(id >> 8);
    const uint8_t wave = static_cast<uint8_t>(id & 0xFFu);
    isCardGroup = (grp >= 16u && grp <= 23u);
    const bool isStdGroup = (grp < 16u && grp != 1u);
    const bool validCardWave = isCardGroup && wave >= 1u && wave <= 15u;
    const bool validStdWave = isStdGroup && wave == 1u;
    if (!validCardWave && !validStdWave) return false;

    const uint16_t counts = readWord16(card, off + 12u, littleEndian);
    const uint8_t nzMinus1 = static_cast<uint8_t>(counts >> 8);
    const uint8_t nvMinus1 = static_cast<uint8_t>(counts & 0xFFu);
    if (nzMinus1 >= 64u || nvMinus1 >= 4u) return false;

    const uint16_t velWord = readWord16(card, off + 14u, littleEndian);
    if (nvMinus1 == 0u && velWord != 0x8080u) return false;
    if (nvMinus1 == 1u && (velWord & 0x00FFu) != 0x0080u) return false;

    bool hasAlnum = false;
    for (size_t k = 0u; k < 5u; ++k) {
        const uint16_t w = readWord16(card, off + 2u + k * 2u, littleEndian);
        const uint8_t hi = static_cast<uint8_t>(w >> 8);
        const uint8_t lo = static_cast<uint8_t>(w & 0xFFu);
        if (hi < 0x20u || hi > 0x7Eu || lo < 0x20u || lo > 0x7Eu) return false;
        if (k == 0u && hi == 0x20u) return false;
        if (isAsciiAlnum(hi) || isAsciiAlnum(lo)) hasAlnum = true;
    }
    return hasAlnum;
}

int scoreQCardEndianness(const uint8_t* card, size_t cardSize, bool littleEndian) noexcept {
    if (!card || cardSize < 16u) return 0;
    const size_t scanLimit = std::min(cardSize, size_t{ 0x10000u });
    int score = 0;
    for (size_t off = 0u; off + 6u <= scanLimit; off += 2u) {
        if (hasAlesisTagAt(card, off, littleEndian)) score += 50;
        bool isCardGroup = false;
        if (off + 16u <= scanLimit && hasPlausibleWaveHeaderAt(card, off, littleEndian, isCardGroup)) {
            score += isCardGroup ? 20 : 10;
        }
    }
    return score;
}

bool detectQCardLittleEndian(const uint8_t* eprom, size_t epromSize,
                             const uint8_t* card, size_t cardSize) noexcept {
    const int scoreBe = scoreQCardEndianness(card, cardSize, false);
    const int scoreLe = scoreQCardEndianness(card, cardSize, true);
    if (scoreLe != scoreBe) return scoreLe > scoreBe;
    if (eprom != nullptr) {
        const int sromBe = scoreSampleRomEndianness(eprom, epromSize, card, cardSize, false);
        const int sromLe = scoreSampleRomEndianness(eprom, epromSize, card, cardSize, true);
        if (sromLe > sromBe && sromLe > 0) return true;
    }
    return false;
}

bool isValidSoundFontFile(const juce::File& file) {
    if (!file.existsAsFile()) return false;
    const int64_t fileSize = file.getSize();
    if (fileSize < 0) return false;
    const uint64_t uSize = static_cast<uint64_t>(fileSize);
    if (uSize < kSoundFontMinBytes || uSize > kSoundFontMaxBytes) return false;

    auto stream = file.createInputStream();
    if (!stream) return false;
    char hdr[12]{};
    if (stream->read(hdr, 12) != 12) return false;
    return std::memcmp(hdr, "RIFF", 4) == 0 && std::memcmp(hdr + 8, "sfbk", 4) == 0;
}

std::vector<juce::File> buildRomSearchDirs() {
    std::vector<juce::File> dirs;
    const auto exeDir = juce::File::getSpecialLocation(juce::File::currentExecutableFile).getParentDirectory();
    dirs.push_back(exeDir.getChildFile("roms"));
    dirs.push_back(exeDir);
    dirs.push_back(juce::File::getCurrentWorkingDirectory().getChildFile("roms"));
    dirs.push_back(juce::File::getSpecialLocation(juce::File::userDocumentsDirectory)
                       .getChildFile("OpenAM-QS61").getChildFile("roms"));
    dirs.push_back(juce::File::getSpecialLocation(juce::File::userHomeDirectory).getChildFile("Downloads"));
    return dirs;
}

// QS6.1 stores each 10-character program name at bit offset 0..69 (10 x 7-bit LSB-first, ASCII - 32).
std::string decodeQs61ProgramName(const uint8_t* data, size_t size, size_t offset) {
    if (!data || offset + 9u > size) return {};
    std::string out(10u, ' ');
    for (int i = 0; i < 10; ++i) {
        const size_t bitPos = static_cast<size_t>(i * 7);
        const size_t byteIdx = bitPos >> 3;
        const unsigned shift = static_cast<unsigned>(bitPos & 7u);
        const uint16_t pair = static_cast<uint16_t>(data[offset + byteIdx])
                            | static_cast<uint16_t>(static_cast<uint16_t>(data[offset + byteIdx + 1u]) << 8);
        const uint8_t code = static_cast<uint8_t>(((pair >> shift) & 0x7Fu) + 32u);
        out[static_cast<size_t>(i)] = (code >= 0x20u && code <= 0x7Eu) ? static_cast<char>(code) : ' ';
    }
    while (!out.empty() && out.back() == ' ') out.pop_back();
    const size_t firstNonSpace = out.find_first_not_of(' ');
    if (firstNonSpace == std::string::npos) return {};
    if (firstNonSpace > 0u) out.erase(0u, firstNonSpace);
    return out;
}

constexpr size_t kUserProgSysexFrameBytes = 408u;

bool unpackSingleQsUserProgramFrame(const uint8_t* frame, size_t len, std::vector<uint8_t>& sram) noexcept {
    if (!frame || len < kUserProgSysexFrameBytes || sram.size() < kSramUserBank + 128u * kProgramStride)
        return false;
    if (frame[0] != 0xF0u || frame[1] != 0x00u || frame[2] != 0x00u
        || frame[3] != 0x0Eu || frame[4] != 0x0Eu || frame[5] != 0x00u
        || frame[kUserProgSysexFrameBytes - 1u] != 0xF7u)
        return false;
    std::array<uint8_t, 350> raw350{};
    for (size_t blk = 0; blk < 50u; ++blk) {
        uint64_t bits = 0;
        for (size_t j = 0; j < 8u; ++j)
            bits |= static_cast<uint64_t>(frame[7u + blk * 8u + j] & 0x7Fu) << (j * 7u);
        for (size_t i = 0; i < 7u; ++i)
            raw350[blk * 7u + i] = static_cast<uint8_t>((bits >> (i * 8u)) & 0xFFu);
    }
    const size_t prog = static_cast<size_t>(frame[6] & 0x7Fu);
    std::memcpy(sram.data() + kSramUserBank + prog * kProgramStride, raw350.data() + 1u, kProgramStride);
    return true;
}

void seedBundledAlanMUserBankSram(std::vector<uint8_t>& sram) noexcept {
    const auto* raw = reinterpret_cast<const uint8_t*>(qs61presets::Alan_M_QS61_Bank_A_syx);
    const size_t rawLen = static_cast<size_t>(std::max(0, qs61presets::Alan_M_QS61_Bank_A_syxSize));
    if (!raw || rawLen < kUserProgSysexFrameBytes)
        return;
    for (size_t off = 0; off + kUserProgSysexFrameBytes <= rawLen; off += kUserProgSysexFrameBytes)
        (void)unpackSingleQsUserProgramFrame(raw + off, kUserProgSysexFrameBytes, sram);
}

void decodeAllBankNamesLocked(const qs61::Qs61Board& board,
                              std::array<std::array<std::string, 128>, 5>& outNames) {
    for (size_t b = 0; b < 5u; ++b) {
        for (size_t i = 0; i < 128u; ++i) outNames[b][i].clear();
    }
    if (board.sram.size() >= kSramUserBank + 128u * kProgramStride) {
        for (size_t i = 0; i < 128u; ++i)
            outNames[0][i] = decodeQs61ProgramName(board.sram.data(), board.sram.size(), kSramUserBank + i * kProgramStride);
    }
    if (!board.romLoaded) return;
    for (size_t i = 0; i < 128u; ++i) {
        for (size_t b = 0; b < 4u; ++b) {
            outNames[b + 1u][i] = decodeQs61ProgramName(board.rom.data(), board.rom.size(),
                                                       kRomBankOffsets[b] + i * kProgramStride);
        }
    }
}

juce::String inferQs61Category(int bankMsb, int slot, const juce::String& name) {
    const auto byName = suite::mapNativeCategoryToStandard({}, name);
    if (byName != "Init/Other") return byName;
    if (bankMsb == 4) {
        static constexpr const char* kGmFamilies[16] = {
            "Keys", "Pluck", "Keys", "Pluck", "Bass", "Strings", "Strings", "Brass",
            "Brass", "Brass", "Lead", "Pad", "FX", "Pluck", "Percussion/Drum", "FX"
        };
        return kGmFamilies[std::clamp(slot / 8, 0, 15)];
    }
    static constexpr const char* kQsGroups[13] = {
        "Keys", "Pluck", "Keys", "Pluck", "Bass", "Strings", "Brass",
        "Brass", "Pad", "Pad", "Lead", "Arp/Seq", "Percussion/Drum"
    };
    return kQsGroups[std::clamp(slot / 10, 0, 12)];
}

juce::PropertiesFile::Options makeSettingsOptions() {
    juce::PropertiesFile::Options opts;
    opts.applicationName = "OpenAM-QS61";
    opts.filenameSuffix = ".settings";
    opts.folderName = "OpenAM-QS61";
    opts.osxLibrarySubFolder = "Application Support";
    return opts;
}

template <size_t N>
void copyCStr(char (&dst)[N], const std::string& src) noexcept {
    const size_t n = std::min(N - 1, src.size());
    std::memcpy(dst, src.data(), n);
    dst[n] = '\0';
}

juce::String bytesToBase64(const uint8_t* data, size_t len) {
    return juce::Base64::toBase64(data, len);
}

bool base64ToBytes(const juce::String& b64, std::vector<uint8_t>& out) {
    if (b64.isEmpty()) return false;
    juce::MemoryOutputStream mos;
    if (!juce::Base64::convertFromBase64(mos, b64)) return false;
    const auto sz = mos.getDataSize();
    out.resize(sz);
    if (sz > 0) std::memcpy(out.data(), mos.getData(), sz);
    return true;
}

} // namespace

AlesisQs61Processor::PolyphaseResampler::PolyphaseResampler()
    : kernel(static_cast<size_t>(kPhases + 1) * static_cast<size_t>(kMaxTaps), 0.0f) {
    for (auto& slot : bank) {
        slot.data.assign(static_cast<size_t>(kPhases + 1) * static_cast<size_t>(kMaxTaps), 0.0f);
    }
    prepareBank(48000.0);
    buildKernel(48000.0, 48000.0, 48);
}

int AlesisQs61Processor::PolyphaseResampler::tapsForQuality(int quality) noexcept {
    if (quality <= 0) return 16;
    if (quality == 1) return 48;
    return 64;
}

double AlesisQs61Processor::PolyphaseResampler::besselI0(double x) noexcept {
    double sum = 1.0;
    double term = 1.0;
    const double halfX = 0.5 * x;
    for (int k = 1; k <= 64; ++k) {
        const double ratio = halfX / static_cast<double>(k);
        term *= ratio * ratio;
        sum += term;
        if (term < 1e-12 * sum) break;
    }
    return sum;
}

double AlesisQs61Processor::PolyphaseResampler::computeCutoff(double srcRate, double dstRate) noexcept {
    if (!std::isfinite(srcRate) || !std::isfinite(dstRate) || srcRate <= 0.0 || dstRate <= 0.0) {
        return 0.45;
    }
    const double scale = (dstRate < srcRate) ? 0.445 : 0.45;
    return std::clamp(std::min(0.45, scale * (dstRate / srcRate)), 0.01, 0.45);
}

void AlesisQs61Processor::PolyphaseResampler::fillKernel(std::vector<float>& dst, double srcRate,
                                                         double dstRate, int clampedTaps,
                                                         double beta, double& outCutoff) noexcept {
    const size_t required = static_cast<size_t>(kPhases + 1) * static_cast<size_t>(clampedTaps);
    if (dst.size() < required) return;

    const double fc = computeCutoff(srcRate, dstRate);
    outCutoff = fc;
    const double safeBeta = std::clamp(beta, 0.0, 14.0);
    const double invI0 = 1.0 / besselI0(safeBeta);
    const double half = 0.5 * static_cast<double>(clampedTaps);

    for (int p = 0; p <= kPhases; ++p) {
        const double frac = static_cast<double>(p) / static_cast<double>(kPhases);
        const double center = (half - 1.0) + frac;
        float* row = dst.data() + static_cast<size_t>(p) * static_cast<size_t>(clampedTaps);
        double sum = 0.0;
        for (int k = 0; k < clampedTaps; ++k) {
            const double x = static_cast<double>(k) - center;
            const double r = x / half;
            const double w = (std::fabs(r) < 1.0)
                           ? (besselI0(safeBeta * std::sqrt(std::max(0.0, 1.0 - r * r))) * invI0)
                           : 0.0;
            const double h = (std::fabs(x) < 1e-12)
                           ? (2.0 * fc)
                           : (std::sin(2.0 * kPi * fc * x) / (kPi * x));
            const double v = h * w;
            row[k] = static_cast<float>(v);
            sum += v;
        }
        const float invSum = (std::fabs(sum) > 1e-12) ? static_cast<float>(1.0 / sum) : 1.0f;
        for (int k = 0; k < clampedTaps; ++k) {
            row[k] *= invSum;
        }
    }
}

void AlesisQs61Processor::PolyphaseResampler::prepareBank(double dstRate) noexcept {
    static constexpr double kSrcRates[2] = { 48000.0, 44100.0 };
    preparedDstRate = (dstRate > 8000.0) ? dstRate : 48000.0;
    for (int ri = 0; ri < 2; ++ri) {
        for (int qi = 0; qi < 3; ++qi) {
            KernelSlot& slot = bank[static_cast<size_t>(ri * 3 + qi)];
            slot.taps = tapsForQuality(qi);
            fillKernel(slot.data, kSrcRates[ri], preparedDstRate, slot.taps, kDefaultBeta, slot.cutoff);
        }
    }
}

bool AlesisQs61Processor::PolyphaseResampler::selectPrebuiltKernel(double srcRate, int quality,
                                                                   bool zeroLatency) noexcept {
    if (zeroLatency) {
        const bool changed = (taps != 2);
        taps = 2;
        cutoff = 0.45;
        activeKernel = nullptr;
        return changed;
    }
    const int ri = (srcRate < 46050.0) ? 1 : 0;
    const int qi = std::clamp(quality, 0, 2);
    const KernelSlot& slot = bank[static_cast<size_t>(ri * 3 + qi)];
    const bool changed = (taps != slot.taps);
    taps = slot.taps;
    cutoff = slot.cutoff;
    activeKernel = slot.data.data();
    return changed;
}

void AlesisQs61Processor::PolyphaseResampler::buildKernel(double srcRate, double dstRate,
                                                          int numTaps, double beta) noexcept {
    const int clampedTaps = std::clamp(numTaps & ~1, 2, kMaxTaps);
    taps = clampedTaps;
    if (clampedTaps <= 2) {
        cutoff = 0.45;
        activeKernel = nullptr;
        return;
    }
    fillKernel(kernel, srcRate, dstRate, clampedTaps, beta, cutoff);
    activeKernel = kernel.data();
}

int AlesisQs61Processor::PolyphaseResampler::groupDelayHostSamples(double srcRate, double dstRate) const noexcept {
    if (taps <= 2 || !std::isfinite(srcRate) || !std::isfinite(dstRate) || srcRate <= 0.0 || dstRate <= 0.0) {
        return 0;
    }
    return static_cast<int>(std::max(0.0, std::round((0.5 * static_cast<double>(taps) - 1.0) * (dstRate / srcRate))));
}

void AlesisQs61Processor::PolyphaseResampler::resetState() noexcept {
    phase = 0.0;
    histL.fill(0.0f);
    histR.fill(0.0f);
    clearDryHistory();
    clearWetHistory();
    clearAuxHistory();
}

void AlesisQs61Processor::PolyphaseResampler::clearDryHistory() noexcept {
    dryHistL.fill(0.0f);
    dryHistR.fill(0.0f);
    dryHistValid = false;
}

void AlesisQs61Processor::PolyphaseResampler::clearWetHistory() noexcept {
    wetHistL.fill(0.0f);
    wetHistR.fill(0.0f);
    wetHistValid = false;
}

void AlesisQs61Processor::PolyphaseResampler::clearAuxHistory() noexcept {
    auxHistL.fill(0.0f);
    auxHistR.fill(0.0f);
    auxHistValid = false;
}

float AlesisQs61Processor::PolyphaseResampler::interpolate(const float* src, int idx, float frac) const noexcept {
    if (taps <= 2 || activeKernel == nullptr) {
        const float* s = src + idx;
        return s[0] + frac * (s[1] - s[0]);
    }
    const float pf = std::clamp(frac, 0.0f, 1.0f) * static_cast<float>(kPhases);
    const int p0 = std::min(static_cast<int>(pf), kPhases - 1);
    const float alpha = pf - static_cast<float>(p0);
    const float* k0 = activeKernel + static_cast<size_t>(p0) * static_cast<size_t>(taps);
    const float* k1 = k0 + static_cast<size_t>(taps);
    const float* s = src + idx;
    float acc0 = 0.0f;
    float acc1 = 0.0f;
    for (int i = 0; i < taps; ++i) {
        const float v = s[i];
        acc0 += v * k0[i];
        acc1 += v * k1[i];
    }
    return acc0 + alpha * (acc1 - acc0);
}

juce::AudioProcessorValueTreeState::ParameterLayout AlesisQs61Processor::createParameterLayout() {
    juce::AudioProcessorValueTreeState::ParameterLayout layout;

    auto pctFmt = [](float v, int) { return juce::String(juce::roundToInt(v * 100.0f)) + " %"; };
    auto pctParse = [](const juce::String& s) {
        const auto clean = s.trim();
        if (clean.endsWithChar('%'))
            return clean.dropLastCharacters(1).trim().getFloatValue() * 0.01f;
        const float raw = clean.getFloatValue();
        return (raw > 1.5f) ? (raw * 0.01f) : raw;
    };
    auto pitchParse = [](const juce::String& s) {
        const float pct = s.trim().trimCharactersAtEnd("%").trim().getFloatValue();
        return std::clamp(0.5f + pct / 200.0f, 0.0f, 1.0f);
    };

    auto perfGroup = std::make_unique<juce::AudioProcessorParameterGroup>("perf", "Performance", "|");
    perfGroup->addChild(std::make_unique<juce::AudioParameterFloat>(
        juce::ParameterID{ "master_vol", 1 }, "Master Volume",
        juce::NormalisableRange<float>(0.0f, 1.25f, 0.005f), 0.85f,
        juce::AudioParameterFloatAttributes()
            .withStringFromValueFunction(pctFmt)
            .withValueFromStringFunction(pctParse)));
    perfGroup->addChild(std::make_unique<juce::AudioParameterFloat>(
        juce::ParameterID{ "pitch_wheel", 1 }, "Pitch Wheel",
        juce::NormalisableRange<float>(0.0f, 1.0f, 0.002f), 0.5f,
        juce::AudioParameterFloatAttributes()
            .withStringFromValueFunction([](float v, int) { return juce::String((v - 0.5f) * 200.0f, 1) + " %"; })
            .withValueFromStringFunction(pitchParse)));
    perfGroup->addChild(std::make_unique<juce::AudioParameterFloat>(
        juce::ParameterID{ "mod_wheel", 1 }, "Mod Wheel",
        juce::NormalisableRange<float>(0.0f, 1.0f, 0.002f), 0.0f,
        juce::AudioParameterFloatAttributes().withStringFromValueFunction(pctFmt).withValueFromStringFunction(pctParse)));
    perfGroup->addChild(std::make_unique<juce::AudioParameterBool>(
        juce::ParameterID{ "sustain", 1 }, "Sustain Pedal", false));
    layout.add(std::move(perfGroup));

    auto ctrlGroup = std::make_unique<juce::AudioProcessorParameterGroup>("ctrl", "Controllers A-D", "|");
    ctrlGroup->addChild(std::make_unique<juce::AudioParameterFloat>(
        juce::ParameterID{ "ctrl_a", 1 }, "Controller A",
        juce::NormalisableRange<float>(0.0f, 1.0f, 0.002f), 0.0f,
        juce::AudioParameterFloatAttributes().withStringFromValueFunction(pctFmt).withValueFromStringFunction(pctParse)));
    ctrlGroup->addChild(std::make_unique<juce::AudioParameterFloat>(
        juce::ParameterID{ "ctrl_b", 1 }, "Controller B",
        juce::NormalisableRange<float>(0.0f, 1.0f, 0.002f), 0.0f,
        juce::AudioParameterFloatAttributes().withStringFromValueFunction(pctFmt).withValueFromStringFunction(pctParse)));
    ctrlGroup->addChild(std::make_unique<juce::AudioParameterFloat>(
        juce::ParameterID{ "ctrl_c", 1 }, "Controller C",
        juce::NormalisableRange<float>(0.0f, 1.0f, 0.002f), 0.0f,
        juce::AudioParameterFloatAttributes().withStringFromValueFunction(pctFmt).withValueFromStringFunction(pctParse)));
    ctrlGroup->addChild(std::make_unique<juce::AudioParameterFloat>(
        juce::ParameterID{ "ctrl_d", 1 }, "Controller D",
        juce::NormalisableRange<float>(0.0f, 1.0f, 0.002f), 0.5f,
        juce::AudioParameterFloatAttributes().withStringFromValueFunction(pctFmt).withValueFromStringFunction(pctParse)));
    layout.add(std::move(ctrlGroup));

    auto fxGroup = std::make_unique<juce::AudioProcessorParameterGroup>("fx", "Effects", "|");
    fxGroup->addChild(std::make_unique<juce::AudioParameterFloat>(
        juce::ParameterID{ "fx_mix", 1 }, "FX Wet Mix",
        juce::NormalisableRange<float>(0.0f, 1.5f, 0.01f), 1.0f,
        juce::AudioParameterFloatAttributes().withStringFromValueFunction(pctFmt).withValueFromStringFunction(pctParse)));
    layout.add(std::move(fxGroup));

    return layout;
}

AlesisQs61Processor::AlesisQs61Processor()
    : AudioProcessor(BusesProperties()
                         .withOutput("Main", juce::AudioChannelSet::stereo(), true)
                         .withOutput("Dry Voices", juce::AudioChannelSet::stereo(), false)
                         .withOutput("FX Return", juce::AudioChannelSet::stereo(), false)
                         .withOutput("Aux Out", juce::AudioChannelSet::stereo(), false)),
      midiOutByteFifo_(std::make_unique<suite::SpscRing<uint8_t, kMidiOutFifoCap>>()),
      midiOutFramer_(std::make_unique<suite::MidiOutFramer<kMidiOutFifoCap>>()),
      pendingMidiFifo_(std::make_unique<suite::SpscRing<uint8_t, kPendingMidiFifoCap>>()),
      pendingMidiInFramer_(std::make_unique<suite::MidiOutFramer<kPendingMidiFifoCap>>()),
      apvts_(*this, nullptr, "QS61Params", createParameterLayout()),
      midiCc_(apvts_),
      patchManager_("OpenAM-QS61"),
      userBanksRoot_(juce::File::getSpecialLocation(juce::File::userApplicationDataDirectory)
                         .getChildFile("OpenAM-QS61")
                         .getChildFile("UserBanks")),
      lastSession_(*this, "OpenAM-QS61") {

    // QS6.1 is crystal-locked digital hardware; default vintage drift to 0 so 48 kHz stays zero-copy bypassed.
    extSettings_.rt.vintageDrift = 0.0f;
    extSettings_.loadDefaults("OpenAM-QS61");
    if (wrapperType != wrapperType_Undefined)
        patchManager_.loadDatabase();
    rtSettingsBuf_.publish(extSettings_.rt);
    postFx_.prepare(48000.0);
    const auto initLimMode = suite::SafetyLimiter::effectiveMode(extSettings_.rt.limiterMode, extSettings_.rt.zeroLatencyMode);
    safetyLimiter_.setMasterVolumeDb(extSettings_.rt.masterVolumeDb);
    safetyLimiter_.setCeilingDb(extSettings_.rt.limiterCeilingDb);
    safetyLimiter_.setMode(initLimMode);
    safetyLimiter_.prepare(48000.0);
    setLatencySamples(computeTotalLatencySamples(extSettings_.rt));
    auxGainSmoothCoeff_ = static_cast<float>(std::exp(-1.0 / (48000.0 * 0.004)));
    auxMasterGainSmooth_ = masterDbToLinear(extSettings_.rt.masterVolumeDb);
    userBanksRoot_.createDirectory();
    userBanksRoot_.getChildFile("User").createDirectory();

    // Pre-allocate resampling & mono fallback buffers for zero RT allocation
    buf48L_.resize(4096, 0.0f);
    buf48R_.resize(4096, 0.0f);
    dry48L_.resize(4096, 0.0f);
    dry48R_.resize(4096, 0.0f);
    wet48L_.resize(4096, 0.0f);
    wet48R_.resize(4096, 0.0f);
    monoScratchR_.resize(4096, 0.0f);
    clearAllNotesLocked();

    for (size_t i = 0; i < kNumParams; ++i) {
        rawParams_[i] = apvts_.getRawParameterValue(kParamIds[i]);
        ccEntries_[i] = midiCc_.findEntry(rawParams_[i]);
        apvts_.addParameterListener(kParamIds[i], this);
    }

    board_.onMidiOut = [this](uint8_t byte) {
        midiOutByteFifo_->push(byte);
    };

    {
        std::lock_guard<std::mutex> lock(boardMutex_);
        // Never synthesize fallback VirtualSoundRom waves synchronously on the RT audio thread.
        board_.soundRom.setAllowSyncSynthesis(false);
        seedBundledAlanMUserBankSram(board_.sram);
        currentBank_.store(0, std::memory_order_relaxed);
        currentProgram_.store(0, std::memory_order_relaxed);
        syncPanelFromParametersLocked();
        publishUiSnapshotLocked();
    }
    autoDiscoverRoms();

    lastSavedBlock_ = capturePatchStateBlock();
    undo_.reset(lastSavedBlock_);
    abSlots_.captureCurrentIntoActive(lastSavedBlock_);
    rebuildPatchManagerBanks();
    lastSession_.initialize();
    if (juce::MessageManager::getInstanceWithoutCreating() != nullptr) {
        startTimerHz(5);
    }
}

AlesisQs61Processor::~AlesisQs61Processor() {
    {
        std::lock_guard<std::mutex> lock(alive_->mutex);
        alive_->alive = false;
    }
    stopTimer();
    lastSession_.shutdown();
    for (const char* id : kParamIds) {
        apvts_.removeParameterListener(id, this);
    }
    std::lock_guard<std::mutex> lock(boardMutex_);
    board_.onMidiOut = nullptr;
}

void AlesisQs61Processor::timerCallback() {
    uint64_t h = 14695981039346656037ULL;
    auto mix = [&](uint64_t v) {
        h ^= v;
        h *= 1099511628211ULL;
    };
    mix(static_cast<uint64_t>(currentBank_.load(std::memory_order_relaxed)));
    mix(static_cast<uint64_t>(currentProgram_.load(std::memory_order_relaxed)));
    for (size_t i = 0; i < kNumParams; ++i) {
        float fv = MidiCcMapping::valueForEntry(ccEntries_[i]);
        uint32_t bits = 0;
        std::memcpy(&bits, &fv, sizeof(bits));
        mix(bits);
    }
    mix(snapPodBuf_.read().lcdWriteCount);
    if (h == lastUndoHash_)
        return;
    const auto snap = capturePatchStateBlock(true);
    if (snap.getSize() > 0) {
        lastUndoHash_ = h;
        undo_.pushSnapshot(snap, "panel");
    }
}

bool AlesisQs61Processor::pushUiCmd(const UiCmd& cmd) {
    std::lock_guard<std::mutex> lock(uiCmdPushMutex_);
    return uiCmdFifo_.push(cmd);
}

void AlesisQs61Processor::setCurrentBankAndProgram(int bankMsb, int program) {
    const int p = std::clamp(program, 0, 127);
    const int b = (bankMsb >= 0) ? (bankMsb & 0x7F) : -1;
    if (b >= 0) {
        currentBank_.store(b, std::memory_order_relaxed);
    }
    currentProgram_.store(p, std::memory_order_relaxed);

    UiCmd cmd;
    cmd.type = CmdType::ProgramChange;
    cmd.arg1 = p;
    cmd.arg2 = b;
    if (pushUiCmd(cmd)) return;

    std::lock_guard<std::mutex> lock(boardMutex_);
    if (!board_.romLoaded) return;
    if (b >= 0) {
        const uint8_t bs[3] = { 0xB0u, 0x00u, static_cast<uint8_t>(b) };
        board_.sendMidi(bs, 3);
    }
    const uint8_t pc[2] = { 0xC0u, static_cast<uint8_t>(p) };
    board_.sendMidi(pc, 2);
}

void AlesisQs61Processor::setNeutralPanelControlsLocked() noexcept {
    board_.panel.sustainPedal = false;
    board_.panel.pitchWheel = 0.5f;
    board_.panel.modWheel = 0.0f;
    board_.panel.aftertouch = 0.0f;
    board_.panel.pedal1 = 0.0f;
}

void AlesisQs61Processor::applySingleParamLocked(size_t index, float value) noexcept {
    if (index >= kNumParams) return;
    lastRtParams_[index] = value;
    switch (index) {
        case 0: board_.panel.masterVolume = value; break;
        case 1: board_.panel.sliderA = value; break;
        case 2: board_.panel.sliderB = value; break;
        case 3: board_.panel.sliderC = value; break;
        case 4: board_.panel.sliderD = value; break;
        case 5: board_.panel.pitchWheel = value; break;
        case 6: board_.panel.modWheel = value; break;
        case 7: board_.panel.sustainPedal = (value >= 0.5f); break;
        case 8: board_.fxAsic.fxWetScale = value; break;
        default: break;
    }
}

void AlesisQs61Processor::syncPanelFromParametersLocked() {
    dirtyParamMask_.store(0u, std::memory_order_release);
    for (size_t i = 0; i < kNumParams; ++i) {
        applySingleParamLocked(i, MidiCcMapping::valueForEntry(ccEntries_[i]));
    }
}

void AlesisQs61Processor::syncChangedApvtsRtLocked() {
    const uint32_t actionable = dirtyParamMask_.exchange(0u, std::memory_order_acq_rel);
    for (size_t i = 0; i < kNumParams; ++i) {
        const uint32_t bit = 1u << static_cast<unsigned>(i);
        const float v = MidiCcMapping::valueForEntry(ccEntries_[i]);
        if ((actionable & bit) != 0u || std::fabs(v - lastRtParams_[i]) > 1e-6f) {
            applySingleParamLocked(i, v);
        }
    }
}

void AlesisQs61Processor::parameterChanged(const juce::String& parameterID, float newValue) {
    if (restoringState_.load(std::memory_order_relaxed)) return;
    patchDirty_.store(true, std::memory_order_relaxed);
    const int idx = paramIndexForId(parameterID);
    if (idx < 0) return;
    const size_t uidx = static_cast<size_t>(idx);
    // Clear any CC override before publishing dirty bit: APVTS's adapter listener runs before MidiCcMapping's.
    midiCc_.clearOverride(kParamIds[uidx]);
    const uint32_t bit = 1u << static_cast<unsigned>(idx);
    dirtyParamMask_.fetch_or(bit, std::memory_order_release);

    std::unique_lock<std::mutex> lock(boardMutex_, std::try_to_lock);
    if (!lock.owns_lock()) return;
    dirtyParamMask_.fetch_and(~bit, std::memory_order_acq_rel);
    const float latest = rawParams_[uidx] ? rawParams_[uidx]->load(std::memory_order_relaxed) : newValue;
    applySingleParamLocked(uidx, latest);
    publishUiSnapshotLocked();
}

void AlesisQs61Processor::clearChannelNotesLocked(uint8_t ch0) noexcept {
    if (ch0 >= 16u) return;
    heldMappedNote_[ch0].fill(-1);
    monoStackLen_[ch0] = 0u;
    size_t write = 0;
    for (size_t i = 0; i < activeNoteCount_; ++i) {
        if (activeNotes_[i].channel != ch0) {
            activeNotes_[write++] = activeNotes_[i];
        }
    }
    activeNoteCount_ = write;
    const uint16_t keepMask = static_cast<uint16_t>(~(1u << ch0));
    for (size_t k = 0; k < 61u; ++k) {
        midiKeyChanMask_[k] &= keepMask;
        midiKeys_[k] = (midiKeyChanMask_[k] != 0u);
    }
}

void AlesisQs61Processor::clearAllNotesLocked() noexcept {
    for (auto& ch : heldMappedNote_) ch.fill(-1);
    uiHeldMappedNote_.fill(-1);
    uiHeldChannel_.fill(-1);
    activeNoteCount_ = 0;
    monoStackLen_.fill(0u);
    midiKeyChanMask_.fill(0u);
    midiKeys_.fill(false);
    uiKeys_.fill(false);
    for (auto& tn : timedNoteOffs_) tn.active = false;
}

void AlesisQs61Processor::silenceVoicesLocked() noexcept {
    board_.sgAsic.gateMasks.fill(0u);
    for (auto& v : board_.sgAsic.voices) {
        v.active = false;
        v.ampTarget = 0u;
        v.ampCur = 0.0f;
        v.filterZ1 = 0.0f;
        v.lastSample = 0.0f;
    }
    board_.fxAsic.clearAudioState();
    postFx_.reset();
    safetyLimiter_.reset();
}

void AlesisQs61Processor::sendMidiIfLoadedLocked(const uint8_t* bytes, size_t len) {
    if (board_.romLoaded && bytes != nullptr && len > 0u) {
        board_.sendMidi(bytes, len);
    }
}

void AlesisQs61Processor::sendAllChannelsPanicLocked() {
    if (!board_.romLoaded) return;
    uint8_t panicBytes[16 * 6];
    size_t pos = 0;
    for (uint8_t ch = 0; ch < 16u; ++ch) {
        const uint8_t status = static_cast<uint8_t>(0xB0u | ch);
        panicBytes[pos++] = status; panicBytes[pos++] = 64u;  panicBytes[pos++] = 0u;
        panicBytes[pos++] = status; panicBytes[pos++] = 123u; panicBytes[pos++] = 0u;
    }
    board_.sendMidi(panicBytes, pos);
}

void AlesisQs61Processor::resetBoardRuntimeStateLocked(bool resetProgram) noexcept {
    for (auto& tb : timedButtons_) tb.active = false;
    clearAllNotesLocked();
    pendingBankMsb_ = -1;
    if (resetProgram) {
        currentBank_.store(0, std::memory_order_relaxed);
        currentProgram_.store(0, std::memory_order_relaxed);
    }
    resamp_.resetState();
    for (auto& ch : auxDelayRing_) ch.fill(0.0f);
    auxDelayIdx_ = 0;
    lastAuxAlignDelay_ = 0;
    lastAuxBusMask_ = 0u;
    postFx_.reset();
    safetyLimiter_.reset();
    clearPendingMidi_.store(true, std::memory_order_release);
}

bool AlesisQs61Processor::isSampleRomArchive(const juce::File& file) {
    if (!file.existsAsFile() || !file.hasFileExtension(".zip")) return false;
    juce::ZipFile zip(file);
    for (int i = 0; i < zip.getNumEntries(); ++i) {
        const auto* entry = zip.getEntry(i);
        if (!entry || entry->filename.endsWithChar('/') || entry->filename.endsWithChar('\\')) continue;
        if (entry->filename.startsWith("__MACOSX/")) continue;
        if (hasRomExtension(entry->filename) && entry->uncompressedSize >= kSampleRomArchiveThreshold) {
            return true;
        }
    }
    return false;
}

bool AlesisQs61Processor::extractRomBytes(const juce::File& file, std::vector<uint8_t>& out,
                                          size_t minSize, juce::String& outName, size_t maxSize) {
    if (!file.existsAsFile() || minSize > maxSize) return false;

    if (file.hasFileExtension(".zip")) {
        juce::ZipFile zip(file);
        constexpr size_t kHardReadCap = 0x8000000u; // 128 MB cap against spoofed zip headers
        const size_t readCap = std::min(maxSize, kHardReadCap);
        for (int i = 0; i < zip.getNumEntries(); ++i) {
            const auto* entry = zip.getEntry(i);
            if (!entry || entry->filename.endsWithChar('/') || entry->filename.endsWithChar('\\')) continue;
            if (entry->filename.startsWith("__MACOSX/")) continue;
            if (!hasRomExtension(entry->filename) || entry->uncompressedSize < 0) continue;
            const uint64_t declaredSize = static_cast<uint64_t>(entry->uncompressedSize);
            if (declaredSize < static_cast<uint64_t>(minSize) || declaredSize > static_cast<uint64_t>(maxSize)) {
                continue;
            }
            std::unique_ptr<juce::InputStream> stream(zip.createStreamForEntry(i));
            if (!stream) continue;
            std::vector<uint8_t> tmp;
            tmp.reserve(static_cast<size_t>(std::min<uint64_t>(
                declaredSize, std::min<uint64_t>(readCap, static_cast<uint64_t>(kMaxInitialZipReserve)))));
            std::array<uint8_t, 16384> chunk{};
            bool tooLarge = false;
            for (;;) {
                const int n = stream->read(chunk.data(), static_cast<int>(chunk.size()));
                if (n <= 0) break;
                if (tmp.size() + static_cast<size_t>(n) > readCap) {
                    tooLarge = true;
                    break;
                }
                tmp.insert(tmp.end(), chunk.begin(), chunk.begin() + n);
            }
            if (!tooLarge && tmp.size() >= minSize && tmp.size() <= maxSize) {
                out = std::move(tmp);
                outName = juce::File::createFileWithoutCheckingPath(entry->filename).getFileName();
                return true;
            }
        }
        return false;
    }

    const int64_t fileSize = file.getSize();
    if (fileSize < 0 || static_cast<uint64_t>(fileSize) < static_cast<uint64_t>(minSize)
        || static_cast<uint64_t>(fileSize) > static_cast<uint64_t>(maxSize)) {
        return false;
    }
    juce::MemoryBlock mb;
    if (!file.loadFileAsData(mb) || mb.getSize() < minSize || mb.getSize() > maxSize) return false;
    out.resize(mb.getSize());
    if (mb.getSize() > 0) std::memcpy(out.data(), mb.getData(), mb.getSize());
    outName = file.getFileName();
    return true;
}

void AlesisQs61Processor::warmRebootRomLocked(bool prewarmPiano) {
    if (!board_.romLoaded) return;
    resetBoardRuntimeStateLocked(false);
    setNeutralPanelControlsLocked();
    board_.resetForBoot(true, 600.0);
    if (prewarmPiano) {
        board_.soundRom.prewarmCorePianoZones();
    }
    syncPanelFromParametersLocked();
}

void AlesisQs61Processor::updateRomStatusTextLocked() {
    if (!board_.romLoaded) return;
    char prefix[48];
    std::snprintf(prefix, sizeof(prefix), "H8/510 OK | ROM %04X | ", static_cast<unsigned>(board_.romChecksum));
    if (board_.soundRom.hasExternalRom()) {
        statusText_ = std::string(prefix) + "16MB SROM";
        return;
    }
    if (board_.hasSoundFont()) {
        const std::string& label = !sf2FileName_.empty() ? sf2FileName_ : board_.soundFontName();
        statusText_ = std::string(prefix) + "SF2: " + label;
        return;
    }
    statusText_ = std::string(prefix) + "VIRTUAL SROM";
}

bool AlesisQs61Processor::unloadSoundFontLocked(qs61::SoundFontBank* retired) {
    if (!board_.hasSoundFont() && sf2FilePath_.empty()) return false;
    if (retired != nullptr) {
        board_.swapSoundFont(*retired);
    }
    if (retired == nullptr) {
        board_.unloadSoundFont();
    }
    sf2FilePath_.clear();
    sf2FileName_.clear();
    updateRomStatusTextLocked();
    return true;
}

void AlesisQs61Processor::saveRememberedPaths(bool clearSf2) {
    std::string fwPath, sromPath, qcardAPath, qcardBPath, sf2Path;
    {
        std::lock_guard<std::mutex> lock(boardMutex_);
        fwPath = romFilePath_;
        sromPath = sromFilePath_;
        qcardAPath = qcardFilePath_[0];
        qcardBPath = qcardFilePath_[1];
        sf2Path = sf2FilePath_;
    }
    juce::PropertiesFile props(makeSettingsOptions());
    if (!fwPath.empty()) props.setValue("firmwareRomPath", juce::String(fwPath));
    if (!sromPath.empty()) props.setValue("sampleRomPath", juce::String(sromPath));
    if (!qcardAPath.empty()) props.setValue("qcardRomPath", juce::String(qcardAPath));
    if (!qcardBPath.empty()) props.setValue("qcardBRomPath", juce::String(qcardBPath));
    if (!sf2Path.empty()) props.setValue("sf2Path", juce::String(sf2Path));
    if (clearSf2 && sf2Path.empty()) props.removeValue("sf2Path");
    props.saveIfNeeded();
}

void AlesisQs61Processor::loadRememberedPaths(juce::File& outFw, juce::File& outSrom,
                                              juce::File& outQcardA, juce::File& outQcardB,
                                              juce::File& outSf2) const {
    juce::PropertiesFile props(makeSettingsOptions());
    const auto fwStr = props.getValue("firmwareRomPath");
    const auto srStr = props.getValue("sampleRomPath");
    const auto qcAStr = props.getValue("qcardRomPath");
    const auto qcBStr = props.getValue("qcardBRomPath");
    const auto sf2Str = props.getValue("sf2Path");
    if (juce::File::isAbsolutePath(fwStr)) outFw = juce::File(fwStr);
    if (juce::File::isAbsolutePath(srStr)) outSrom = juce::File(srStr);
    if (juce::File::isAbsolutePath(qcAStr)) outQcardA = juce::File(qcAStr);
    if (juce::File::isAbsolutePath(qcBStr)) outQcardB = juce::File(qcBStr);
    if (juce::File::isAbsolutePath(sf2Str)) outSf2 = juce::File(sf2Str);
}

bool AlesisQs61Processor::loadFirmwareFile(const juce::File& file, bool preserveSram,
                                           const std::vector<uint8_t>* initialSram,
                                           bool persistRemembered,
                                           const std::string* expectedSramSha256,
                                           bool* outSramSkippedMismatch) {
    if (outSramSkippedMismatch != nullptr) *outSramSkippedMismatch = false;
    std::vector<uint8_t> bytes;
    juce::String innerName;
    if (!extractRomBytes(file, bytes, kFirmwareMinBytes, innerName, kFirmwareMaxBytes)) {
        return false;
    }

    const std::string sha256 = suite::sha256Hex(bytes.data(), bytes.size());
    const std::string crc32Hex = juce::String::formatted("0x%08X", suite::crc32(bytes.data(), bytes.size())).toStdString();
    const bool hasInitSram = (initialSram != nullptr && initialSram->size() == qs61::Qs61Board::kSramSize);
    const bool shaMismatch = (expectedSramSha256 != nullptr && !expectedSramSha256->empty()
                           && *expectedSramSha256 != sha256);
    if (shaMismatch && (preserveSram || hasInitSram) && outSramSkippedMismatch != nullptr) {
        *outSramSkippedMismatch = true;
    }
    diskReloadCount_.fetch_add(1, std::memory_order_relaxed);
    const bool keepSram = !shaMismatch && (preserveSram || hasInitSram);
    {
        std::lock_guard<std::mutex> lock(boardMutex_);
        if (keepSram && hasInitSram) {
            std::memcpy(board_.sram.data(), initialSram->data(), initialSram->size());
        }
        const auto info = board_.loadRom(bytes.data(), bytes.size(), keepSram);
        if (!info.ok) return false;

        if (cachedSromBytes_ && !cachedSromBytes_->empty() && !sromEndiannessVerified_) {
            const bool detectedLe = detectSampleRomLittleEndian(board_.rom.data(), board_.rom.size(),
                                                                cachedSromBytes_->data(), cachedSromBytes_->size());
            sromEndiannessVerified_ = true;
            if (detectedLe != cachedSromLittleEndian_) {
                cachedSromLittleEndian_ = detectedLe;
                board_.loadSampleRom(cachedSromBytes_->data(), cachedSromBytes_->size(), detectedLe);
            }
        }

        resetBoardRuntimeStateLocked(!keepSram);
        setNeutralPanelControlsLocked();
        board_.runBootWithNeutralPanel(1100.0);
        board_.soundRom.prewarmCorePianoZones();

        if (!keepSram) {
            seedBundledAlanMUserBankSram(board_.sram);
            board_.setButton(qs61::ButtonId::NUM_0, true);
            board_.runMs(70.0);
            board_.setButton(qs61::ButtonId::NUM_0, false);
            board_.runMs(120.0);
            board_.setButton(qs61::ButtonId::BANK_LEFT, true);
            board_.runMs(70.0);
            board_.setButton(qs61::ButtonId::BANK_LEFT, false);
            board_.runMs(120.0);
        }
        syncPanelFromParametersLocked();

        romFilePath_ = file.getFullPathName().toStdString();
        romFileName_ = innerName.toStdString();
        romSha256_ = sha256;
        romCrc32_ = crc32Hex;
        updateRomStatusTextLocked();
        cachedNativeRate_.store(board_.nativeSampleRateHz(), std::memory_order_release);
        publishUiSnapshotLocked();
    }
    if (persistRemembered) saveRememberedPaths();
    rebuildPatchManagerBanks();
    return true;
}

void AlesisQs61Processor::installExternalSampleRomLocked(std::shared_ptr<const std::vector<uint8_t>> sharedBytes,
                                                         bool rebootIfLoaded) {
    const bool verified = board_.romLoaded;
    const bool littleEndian = verified && detectSampleRomLittleEndian(
        board_.rom.data(), board_.rom.size(), sharedBytes->data(), sharedBytes->size());
    board_.loadSampleRom(sharedBytes->data(), sharedBytes->size(), littleEndian);
    cachedSromBytes_ = std::move(sharedBytes);
    cachedSromLittleEndian_ = littleEndian;
    sromEndiannessVerified_ = verified;
    if (rebootIfLoaded) warmRebootRomLocked(false);
}

bool AlesisQs61Processor::loadSampleRomFile(const juce::File& file, bool persistRemembered, bool rebootIfLoaded) {
    std::vector<uint8_t> bytes;
    juce::String innerName;
    if (!extractRomBytes(file, bytes, kSampleRomMinBytes, innerName, kSampleRomMaxBytes)) {
        return false;
    }

    auto sharedBytes = std::make_shared<std::vector<uint8_t>>(std::move(bytes));
    diskReloadCount_.fetch_add(1, std::memory_order_relaxed);
    {
        std::lock_guard<std::mutex> lock(boardMutex_);
        installExternalSampleRomLocked(std::move(sharedBytes), rebootIfLoaded);
        sromFilePath_ = file.getFullPathName().toStdString();
        sromFileName_ = innerName.toStdString();
        updateRomStatusTextLocked();
        publishUiSnapshotLocked();
    }
    if (persistRemembered) saveRememberedPaths();
    return true;
}

bool AlesisQs61Processor::loadQCardFile(const juce::File& file) {
    return loadQCardFile(0, file, true, true);
}

bool AlesisQs61Processor::loadQCardFile(int slot, const juce::File& file,
                                        bool persistRemembered, bool rebootIfLoaded) {
    if (slot < 0 || slot > 1 || !file.existsAsFile()) return false;
    if (file.hasFileExtension(".syx")) return importPatchFile(file);
    std::vector<uint8_t> bytes;
    juce::String innerName;
    if (!extractRomBytes(file, bytes, kSampleRomMinBytes, innerName, kSampleRomMaxBytes)) {
        return false;
    }

    diskReloadCount_.fetch_add(1, std::memory_order_relaxed);
    {
        std::lock_guard<std::mutex> lock(boardMutex_);
        const bool littleEndian = detectQCardLittleEndian(
            board_.romLoaded ? board_.rom.data() : nullptr,
            board_.romLoaded ? board_.rom.size() : 0u,
            bytes.data(), bytes.size());
        if (!board_.loadQCard(slot, bytes.data(), bytes.size(), littleEndian)) {
            return false;
        }
        qcardFilePath_[static_cast<size_t>(slot)] = file.getFullPathName().toStdString();
        qcardFileName_[static_cast<size_t>(slot)] = innerName.toStdString();
        if (rebootIfLoaded) warmRebootRomLocked(false);
        updateRomStatusTextLocked();
        publishUiSnapshotLocked();
    }
    if (persistRemembered) saveRememberedPaths();
    if (rebootIfLoaded) rebuildPatchManagerBanks();
    return true;
}

bool AlesisQs61Processor::loadSoundFontFile(const juce::File& file, bool persistRemembered, bool rebootIfLoaded) {
    if (!isValidSoundFontFile(file)) return false;

    // Stream and parse off-lock (avoiding a duplicate raw-file copy) so disk I/O never stalls processBlock,
    // then swap in under boardMutex_ so malformed/OOM loads preserve any mounted SoundFont and the previous bank frees off-lock.
    qs61::SoundFontBank pending;
    if (!pending.loadFromFile(file.getFullPathName().toStdString())) return false;

    diskReloadCount_.fetch_add(1, std::memory_order_relaxed);
    {
        std::lock_guard<std::mutex> lock(boardMutex_);
        board_.swapSoundFont(pending);
        sf2FilePath_ = file.getFullPathName().toStdString();
        sf2FileName_ = file.getFileName().toStdString();
        if (rebootIfLoaded && !board_.soundRom.hasExternalRom()) warmRebootRomLocked(true);
        updateRomStatusTextLocked();
        publishUiSnapshotLocked();
    }
    if (persistRemembered) saveRememberedPaths();
    return true;
}

void AlesisQs61Processor::unloadSoundFont() {
    qs61::SoundFontBank retired; // Freed after releasing boardMutex_
    bool changed = false;
    {
        std::lock_guard<std::mutex> lock(boardMutex_);
        changed = unloadSoundFontLocked(&retired);
        if (changed) {
            if (!board_.soundRom.hasExternalRom()) warmRebootRomLocked(true);
            publishUiSnapshotLocked();
        }
    }
    if (changed) saveRememberedPaths(true);
}

void AlesisQs61Processor::autoDiscoverRoms() {
    juce::File rememberedFw, rememberedSrom, rememberedQcardA, rememberedQcardB, rememberedSf2;
    loadRememberedPaths(rememberedFw, rememberedSrom, rememberedQcardA, rememberedQcardB, rememberedSf2);

    if (rememberedSrom.existsAsFile()) {
        loadSampleRomFile(rememberedSrom);
    }
    if (rememberedQcardA.existsAsFile()) {
        loadQCardFile(0, rememberedQcardA);
    }
    if (rememberedQcardB.existsAsFile()) {
        loadQCardFile(1, rememberedQcardB);
    }

    const auto searchDirs = buildRomSearchDirs();
    bool hasExtSrom = false;
    {
        std::lock_guard<std::mutex> lock(boardMutex_);
        hasExtSrom = board_.soundRom.hasExternalRom();
    }
    if (!hasExtSrom) {
        auto tryDiscoverSf2 = [&]() -> bool {
            if (rememberedSf2.existsAsFile() && loadSoundFontFile(rememberedSf2)) return true;
            for (const auto& dir : searchDirs) {
                if (!dir.isDirectory()) continue;
                const auto preferred = dir.getChildFile("FluidR3_GM.sf2");
                if (preferred.existsAsFile() && loadSoundFontFile(preferred)) return true;
            }
            for (const auto& dir : searchDirs) {
                if (!dir.isDirectory()) continue;
                auto files = dir.findChildFiles(juce::File::findFiles, false, "*.sf2");
                files.sort();
                for (const auto& f : files) {
                    if (loadSoundFontFile(f)) return true;
                }
            }
            return false;
        };
        tryDiscoverSf2();
    }

    if (rememberedFw.existsAsFile() && loadFirmwareFile(rememberedFw, false)) {
        return;
    }

    const juce::StringArray exactNames = {
        "qs61.bin",
        "qs61.rom"
    };

    for (const auto& dir : searchDirs) {
        if (!dir.isDirectory()) continue;
        for (const auto& n : exactNames) {
            auto f = dir.getChildFile(n);
            if (f.existsAsFile() && loadFirmwareFile(f, false)) {
                return;
            }
        }
    }

    for (const auto& dir : searchDirs) {
        if (!dir.isDirectory()) continue;
        for (const auto& f : dir.findChildFiles(juce::File::findFiles, false, "*QS6.1*")) {
            if ((f.hasFileExtension(".bin") || f.hasFileExtension(".rom") || f.hasFileExtension(".zip"))
                && loadFirmwareFile(f, false)) {
                return;
            }
        }
    }
}

suite::RtSettings AlesisQs61Processor::copyRtSettings() const {
    std::lock_guard<std::mutex> lock(extSettingsMutex_);
    return extSettings_.rt;
}

int AlesisQs61Processor::computeTotalLatencySamples(const suite::RtSettings& rt) const noexcept {
    if (rt.zeroLatencyMode) return 0;
    const auto limMode = suite::SafetyLimiter::effectiveMode(rt.limiterMode, false);
    const int limLat = suite::SafetyLimiter::latencyForMode(limMode);
    const double hostR = cachedHostRate_.load(std::memory_order_acquire);
    const double nativeR = cachedNativeRate_.load(std::memory_order_acquire);
    const double refA4 = std::isfinite(rt.masterTuneA4Hz) ? std::clamp(rt.masterTuneA4Hz, 415.0, 466.0) : 440.0;
    const double fineCents = std::isfinite(rt.masterTuneCents) ? std::clamp(rt.masterTuneCents, -100.0, 100.0) : 0.0;
    const bool driftActive = rt.vintageDrift > 0.001f;
    const double srcR = nativeR * (refA4 / 440.0) * std::pow(2.0, fineCents / 1200.0);
    if ((!driftActive && std::fabs(hostR - srcR) < 1.0) || srcR <= 0.0 || hostR <= 0.0) {
        return limLat;
    }
    const int q = isNonRealtime() ? rt.offlineQuality : rt.realtimeQuality;
    const int taps = PolyphaseResampler::tapsForQuality(q);
    return limLat + static_cast<int>(std::max(0.0, std::round((0.5 * static_cast<double>(taps) - 1.0) * (hostR / srcR))));
}

void AlesisQs61Processor::prepareToPlay(double sampleRate, int samplesPerBlock) {
    const auto rt = copyRtSettings();
    int latency = 0;
    {
        std::lock_guard<std::mutex> lock(boardMutex_);
        hostSampleRate_ = (sampleRate > 8000.0) ? sampleRate : 48000.0;
        const double srcRate = board_.nativeSampleRateHz();
        cachedHostRate_.store(hostSampleRate_, std::memory_order_release);
        cachedNativeRate_.store(srcRate, std::memory_order_release);
        board_.soundRom.setAllowSyncSynthesis(isNonRealtime());
        const int quality = isNonRealtime() ? rt.offlineQuality : rt.realtimeQuality;
        resamp_.prepareBank(hostSampleRate_);
        resamp_.selectPrebuiltKernel(srcRate, quality, rt.zeroLatencyMode);
        resamp_.resetState();
        wasResampBypassed_ = std::fabs(hostSampleRate_ - srcRate) < 1.0 && rt.vintageDrift <= 0.001f;
        const size_t max48k = static_cast<size_t>(std::ceil(static_cast<double>(std::max(samplesPerBlock, 1024))
                                                            * (56000.0 / hostSampleRate_)))
                            + static_cast<size_t>(PolyphaseResampler::kMaxTaps) + 64u;
        buf48L_.assign(max48k, 0.0f);
        buf48R_.assign(max48k, 0.0f);
        dry48L_.assign(max48k, 0.0f);
        dry48R_.assign(max48k, 0.0f);
        wet48L_.assign(max48k, 0.0f);
        wet48R_.assign(max48k, 0.0f);
        aux48L_.assign(max48k, 0.0f);
        aux48R_.assign(max48k, 0.0f);
        for (auto& ch : auxDelayRing_) ch.fill(0.0f);
        auxDelayIdx_ = 0;
        lastAuxAlignDelay_ = 0;
        monoScratchR_.assign(static_cast<size_t>(std::max(samplesPerBlock, 4096)), 0.0f);
        midiOutFramer_->reset();
        clearPendingMidi_.store(true, std::memory_order_release);
        postFx_.prepare(hostSampleRate_);
        wasPostFxEnabled_ = rt.postFx.enabled;
        const auto limMode = suite::SafetyLimiter::effectiveMode(rt.limiterMode, rt.zeroLatencyMode);
        safetyLimiter_.setMasterVolumeDb(rt.masterVolumeDb);
        safetyLimiter_.setCeilingDb(rt.limiterCeilingDb);
        safetyLimiter_.setMode(limMode);
        safetyLimiter_.prepare(hostSampleRate_);
        auxGainSmoothCoeff_ = static_cast<float>(std::exp(-1.0 / std::max(1.0, hostSampleRate_ * 0.004)));
        auxMasterGainSmooth_ = masterDbToLinear(rt.masterVolumeDb);
        latency = computeTotalLatencySamples(rt);
        activeResampLatency_.store(std::max(0, latency - suite::SafetyLimiter::latencyForMode(limMode)),
                                   std::memory_order_release);
    }
    setLatencySamples(latency);
    // Hosts send no MIDI while the plugin is inactive, so release notes held from before.
    allNotesOff();
}

void AlesisQs61Processor::updateLatencyOnMessageThread() {
    const auto rt = copyRtSettings();
    const auto limMode = suite::SafetyLimiter::effectiveMode(rt.limiterMode, rt.zeroLatencyMode);
    safetyLimiter_.setMasterVolumeDb(rt.masterVolumeDb);
    safetyLimiter_.setMode(limMode);
    safetyLimiter_.setCeilingDb(rt.limiterCeilingDb);
    const int lat = computeTotalLatencySamples(rt);
    auto* mm = juce::MessageManager::getInstanceWithoutCreating();
    if (mm != nullptr && !mm->isThisTheMessageThread()) {
        postLatencyUpdateFromAudioThread();
        return;
    }
    if (getLatencySamples() != lat) {
        setLatencySamples(lat);
    }
}

void AlesisQs61Processor::postLatencyUpdateFromAudioThread() noexcept {
    auto* mm = juce::MessageManager::getInstanceWithoutCreating();
    if (mm == nullptr) return;
    try {
        juce::MessageManager::callAsync([alive = alive_, this]() {
            std::lock_guard<std::mutex> lock(alive->mutex);
            if (!alive->alive) return;
            const int curLat = computeTotalLatencySamples(copyRtSettings());
            if (getLatencySamples() != curLat) {
                setLatencySamples(curLat);
            }
        });
    } catch (...) {}
}

void AlesisQs61Processor::releaseResources() {}

void AlesisQs61Processor::reset() {
    const auto rt = copyRtSettings();
    std::lock_guard<std::mutex> lock(boardMutex_);
    clearAllNotesLocked();
    pendingBankMsb_ = -1;
    clearPendingMidi_.store(true, std::memory_order_release);
    midiCc_.clearPerformance();
    resamp_.resetState();
    for (auto& ch : auxDelayRing_) ch.fill(0.0f);
    auxDelayIdx_ = 0;
    lastAuxAlignDelay_ = 0;
    lastAuxBusMask_ = 0u;
    board_.panel.sustainPedal = false;
    board_.keyscan.reset();
    silenceVoicesLocked();
    auxMasterGainSmooth_ = masterDbToLinear(rt.masterVolumeDb);
    sendAllChannelsPanicLocked();
}

bool AlesisQs61Processor::isBusesLayoutSupported(const BusesLayout& layouts) const {
    if (layouts.getMainOutputChannelSet() != juce::AudioChannelSet::stereo()) {
        return false;
    }
    for (int i = 1; i < layouts.outputBuses.size(); ++i) {
        const auto& set = layouts.outputBuses.getReference(i);
        if (!set.isDisabled() && set != juce::AudioChannelSet::stereo()) {
            return false;
        }
    }
    return true;
}

void AlesisQs61Processor::handleUiKeyStateLocked(int rawNote, int velocityOrNeg, const suite::RtSettings& rt) {
    if (rawNote < 0 || rawNote > 127) return;
    const size_t rawIdx = static_cast<size_t>(rawNote);
    if (velocityOrNeg < 0) {
        const int8_t tracked = uiHeldMappedNote_[rawIdx];
        const int8_t trackedCh = uiHeldChannel_[rawIdx];
        const int mapped = (tracked >= 0)
                         ? static_cast<int>(tracked)
                         : suite::applyScaleLock(rawNote, rt.scaleLockRoot,
                                                 static_cast<suite::ScaleLockType>(rt.scaleLockType));
        const bool useMidi = (tracked >= 0) ? (trackedCh >= 0) : (mapped < 36 || mapped > 96);
        const uint8_t ch0 = (tracked >= 0 && trackedCh >= 0)
                          ? static_cast<uint8_t>(trackedCh & 0x0F)
                          : primaryMidiChannel0(rt);
        const int8_t expectedCh = useMidi ? static_cast<int8_t>(ch0) : int8_t(-1);
        uiHeldMappedNote_[rawIdx] = -1;
        uiHeldChannel_[rawIdx] = -1;
        for (size_t i = 0; i < uiHeldMappedNote_.size(); ++i) {
            if (uiHeldMappedNote_[i] == static_cast<int8_t>(mapped) && uiHeldChannel_[i] == expectedCh) return;
        }
        if (useMidi) {
            const uint8_t nb[3] = { static_cast<uint8_t>(0x80u | ch0), static_cast<uint8_t>(mapped & 0x7F), 0u };
            sendMidiIfLoadedLocked(nb, 3);
            return;
        }
        const int k = mapped - 36;
        if (k >= 0 && k < 61) uiKeys_[static_cast<size_t>(k)] = false;
        board_.keyUp(mapped, 64);
        return;
    }

    const int shapedVel = suite::shapeVelocity127(std::clamp(velocityOrNeg, 1, 127), rt.velocityCurve);
    if (shapedVel <= 0) return;
    if (uiHeldMappedNote_[rawIdx] >= 0) {
        handleUiKeyStateLocked(rawNote, -1, rt);
    }
    const int mapped = suite::applyScaleLock(rawNote, rt.scaleLockRoot,
                                             static_cast<suite::ScaleLockType>(rt.scaleLockType));
    const bool outOfRange = (mapped < 36 || mapped > 96);
    const uint8_t ch0 = primaryMidiChannel0(rt);
    uiHeldMappedNote_[rawIdx] = static_cast<int8_t>(mapped);
    uiHeldChannel_[rawIdx] = outOfRange ? static_cast<int8_t>(ch0) : int8_t(-1);
    if (outOfRange) {
        const uint8_t nb[3] = {
            static_cast<uint8_t>(0x90u | ch0),
            static_cast<uint8_t>(mapped & 0x7F),
            static_cast<uint8_t>(shapedVel & 0x7F)
        };
        sendMidiIfLoadedLocked(nb, 3);
        return;
    }
    uiKeys_[static_cast<size_t>(mapped - 36)] = true;
    board_.keyDown(mapped, shapedVel);

    // This key completes a TRANSPOSE click. Release the button after the firmware reads both.
    if (board_.panel.isButtonPressed(qs61::ButtonId::TRANSPOSE)) {
        holdButtonLocked(qs61::ButtonId::TRANSPOSE, 4800, true);
    }
}

void AlesisQs61Processor::holdButtonLocked(qs61::ButtonId id, int samples48k, bool releaseWhenDone) {
    TimedButton* slot = nullptr;
    for (auto& tb : timedButtons_) {
        if (tb.active && tb.id == id) { slot = &tb; break; }
        if (slot == nullptr && !tb.active) slot = &tb;
    }
    if (slot != nullptr) *slot = { id, samples48k, true, releaseWhenDone };
}

void AlesisQs61Processor::drainUiCommandsLocked(const suite::RtSettings& rt) {
    UiCmd cmd;
    while (uiCmdFifo_.pop(cmd)) {
        switch (cmd.type) {
            case CmdType::ButtonState: {
                constexpr int kMinHold48k = 2400; // 50 ms so quick mouse clicks register on H8/510 scan
                const auto bid = static_cast<qs61::ButtonId>(cmd.arg1);
                if (cmd.arg2 != 0) {
                    board_.setButton(bid, true);
                    holdButtonLocked(bid, kMinHold48k, false);
                    break;
                }
                bool deferred = false;
                for (auto& tb : timedButtons_) {
                    if (tb.active && tb.id == bid && tb.remaining48k > 0) {
                        tb.releaseWhenDone = true;
                        deferred = true;
                        break;
                    }
                }
                if (!deferred) board_.setButton(bid, false);
                break;
            }
            case CmdType::ButtonTap: {
                const auto bid = static_cast<qs61::ButtonId>(cmd.arg1);
                board_.setButton(bid, true);
                holdButtonLocked(bid, cmd.arg2, true);
                break;
            }
            case CmdType::KeyState:
                handleUiKeyStateLocked(cmd.arg1, cmd.arg2, rt);
                break;
            case CmdType::AuditionChord: {
                // With TRANSPOSE down, the chord would set the transposition
                if (!board_.romLoaded || board_.panel.isButtonPressed(qs61::ButtonId::TRANSPOSE)) break;
                static constexpr int kNotes[6] = { 48, 55, 60, 64, 67, 71 };
                for (int n : kNotes) {
                    board_.keyDown(n, 108);
                    const int k = n - 36;
                    if (k >= 0 && k < 61) uiKeys_[static_cast<size_t>(k)] = true;
                    for (auto& tn : timedNoteOffs_) {
                        if (!tn.active) {
                            tn = { n, 64000, true };
                            break;
                        }
                    }
                }
                break;
            }
            case CmdType::MidiShort:
                if (board_.romLoaded && cmd.byteLen > 0) {
                    board_.sendMidi(cmd.bytes, cmd.byteLen);
                }
                break;
            case CmdType::ProgramChange: {
                const int p = std::clamp(cmd.arg1, 0, 127);
                const int b = (cmd.arg2 >= 0) ? (cmd.arg2 & 0x7F) : -1;
                if (b >= 0) {
                    currentBank_.store(b, std::memory_order_relaxed);
                }
                currentProgram_.store(p, std::memory_order_relaxed);
                lastLcdProg_ = -1;
                lastLcdBank_ = -1;
                pendingBankMsb_ = -1;
                midiCc_.clearPerformance();
                if (b >= 0) {
                    const uint8_t bs[3] = { 0xB0u, 0x00u, static_cast<uint8_t>(b) };
                    sendMidiIfLoadedLocked(bs, 3);
                }
                const uint8_t pc[2] = { 0xC0u, static_cast<uint8_t>(p) };
                sendMidiIfLoadedLocked(pc, 2);
                break;
            }
            case CmdType::Panic: {
                clearAllNotesLocked();
                pendingBankMsb_ = -1;
                clearPendingMidi_.store(true, std::memory_order_release);
                board_.panel.sustainPedal = false;
                board_.keyscan.reset();
                midiCc_.clearPerformance();
                silenceVoicesLocked();
                sendAllChannelsPanicLocked();
                break;
            }
        }
    }
}

void AlesisQs61Processor::queuePendingMidi(const juce::MidiBuffer& midiMessages) noexcept {
    constexpr size_t kReserveForShort = 256u;
    constexpr size_t kUsable = kPendingMidiFifoCap - 1u;
    for (const auto meta : midiMessages) {
        const uint8_t* raw = meta.data;
        const int sz = meta.numBytes;
        if (!raw || sz <= 0) continue;
        const size_t len = static_cast<size_t>(sz);
        const size_t used = pendingMidiFifo_->sizeApprox();
        if (used >= kUsable) {
            pendingMidiOverflow_.store(true, std::memory_order_release);
            return;
        }
        const size_t freeBytes = kUsable - used;
        const size_t needed = (len > 3u) ? (len + kReserveForShort) : len;
        if (needed > freeBytes) {
            pendingMidiOverflow_.store(true, std::memory_order_release);
            continue;
        }
        for (size_t i = 0; i < len; ++i) {
            pendingMidiFifo_->push(raw[i]);
        }
    }
}

void AlesisQs61Processor::drainPendingMidiLocked(const suite::RtSettings& rt) {
    if (clearPendingMidi_.exchange(false, std::memory_order_acq_rel)) {
        pendingMidiFifo_->clear();
        pendingMidiInFramer_->reset();
        return;
    }
    uint8_t byte = 0;
    while (pendingMidiFifo_->pop(byte)) {
        pendingMidiInFramer_->pushByte(byte, 0, [this, &rt](const uint8_t* raw, int len, int) noexcept {
            handleRawMidiEventLocked(raw, len, rt);
        });
    }
}

void AlesisQs61Processor::pumpScheduledEventsLocked(int numNativeFrames) {
    for (auto& tb : timedButtons_) {
        if (!tb.active) continue;
        tb.remaining48k -= numNativeFrames;
        if (tb.remaining48k <= 0) {
            if (tb.releaseWhenDone) board_.setButton(tb.id, false);
            tb.active = false;
        }
    }
    for (auto& tn : timedNoteOffs_) {
        if (!tn.active) continue;
        tn.remaining48k -= numNativeFrames;
        if (tn.remaining48k <= 0) {
            board_.keyUp(tn.midiNote, 64);
            const int k = tn.midiNote - 36;
            if (k >= 0 && k < 61) uiKeys_[static_cast<size_t>(k)] = false;
            tn.active = false;
        }
    }
}

size_t AlesisQs61Processor::pickVoiceStealVictimLocked(uint8_t ch0, suite::VoiceStealPriority mode) const noexcept {
    size_t victimIdx = activeNoteCount_;
    for (size_t i = 0; i < activeNoteCount_; ++i) {
        const auto& cand = activeNotes_[i];
        if (cand.channel != ch0) continue;
        if (victimIdx == activeNoteCount_) { victimIdx = i; continue; }
        const auto& best = activeNotes_[victimIdx];
        bool better = (cand.seq < best.seq);
        switch (mode) {
            case suite::VoiceStealPriority::Quietest:
                better = (cand.velocity < best.velocity) || (cand.velocity == best.velocity && cand.seq < best.seq);
                break;
            case suite::VoiceStealPriority::Lowest:
                better = (cand.mappedNote < best.mappedNote) || (cand.mappedNote == best.mappedNote && cand.seq < best.seq);
                break;
            case suite::VoiceStealPriority::Highest:
                better = (cand.mappedNote > best.mappedNote) || (cand.mappedNote == best.mappedNote && cand.seq < best.seq);
                break;
            default:
                break;
        }
        if (better) victimIdx = i;
    }
    return victimIdx;
}

void AlesisQs61Processor::handleNoteOnLocked(uint8_t ch0, int rawNote, int velocity, const suite::RtSettings& rt) {
    if (ch0 >= 16u || rawNote < 0 || rawNote > 127) return;
    const int mapped = suite::applyScaleLock(rawNote, rt.scaleLockRoot,
                                             static_cast<suite::ScaleLockType>(rt.scaleLockType));
    const int shapedVel = suite::shapeVelocity127(velocity, rt.velocityCurve);
    if (shapedVel <= 0) return;

    if (rt.polyphonyLimit == 1) {
        auto& stack = monoStack_[ch0];
        uint8_t& len = monoStackLen_[ch0];
        uint8_t w = 0u;
        for (uint8_t i = 0u; i < len; ++i) {
            if (stack[i].rawNote != static_cast<uint8_t>(rawNote)) stack[w++] = stack[i];
        }
        len = w;
        if (len >= kMaxMonoStack) {
            for (uint8_t i = 1u; i < len; ++i) stack[i - 1u] = stack[i];
            len = static_cast<uint8_t>(kMaxMonoStack - 1u);
        }
        const ActiveNote incoming{
            ch0, static_cast<uint8_t>(rawNote), static_cast<uint8_t>(mapped),
            static_cast<uint8_t>(shapedVel), ++noteSeq_
        };
        stack[len++] = incoming;
        const ActiveNote* winner = pickMonoWinnerLocked(ch0, rt.notePriority);
        if (winner == nullptr) return;
        for (size_t i = 0; i < activeNoteCount_; ++i) {
            if (activeNotes_[i].channel == ch0 && activeNotes_[i].rawNote == winner->rawNote
                && winner->rawNote != static_cast<uint8_t>(rawNote)) {
                return; // Higher-priority held note stays sounding
            }
        }
        for (size_t i = activeNoteCount_; i-- > 0;) {
            if (activeNotes_[i].channel == ch0) {
                emitNoteOffLocked(ch0, activeNotes_[i].rawNote, 0, rt);
            }
        }
        emitNoteOnLocked(*winner);
        return;
    }

    if (heldMappedNote_[ch0][static_cast<size_t>(rawNote)] >= 0) {
        emitNoteOffLocked(ch0, rawNote, 0, rt);
    }

    if (rt.polyphonyLimit > 1) {
        const size_t limit = static_cast<size_t>(rt.polyphonyLimit);
        size_t chanCount = 0;
        for (size_t i = 0; i < activeNoteCount_; ++i) {
            if (activeNotes_[i].channel == ch0) ++chanCount;
        }
        const auto stealMode = static_cast<suite::VoiceStealPriority>(std::clamp(rt.voiceStealPriority, 0, 3));
        while (chanCount >= limit) {
            const size_t victimIdx = pickVoiceStealVictimLocked(ch0, stealMode);
            if (victimIdx == activeNoteCount_) break;
            emitNoteOffLocked(ch0, activeNotes_[victimIdx].rawNote, 0, rt);
            --chanCount;
        }
    }

    emitNoteOnLocked(ActiveNote{
        ch0, static_cast<uint8_t>(rawNote), static_cast<uint8_t>(mapped),
        static_cast<uint8_t>(shapedVel), ++noteSeq_
    });
}

const AlesisQs61Processor::ActiveNote* AlesisQs61Processor::pickMonoWinnerLocked(
    uint8_t ch0, int notePriority) const noexcept {
    const uint8_t len = monoStackLen_[ch0];
    if (len == 0u) return nullptr;
    const auto& stack = monoStack_[ch0];
    const ActiveNote* best = &stack[len - 1u]; // Default: Last
    if (notePriority == static_cast<int>(suite::NotePriorityMode::Low)) {
        for (uint8_t i = 0u; i < len; ++i) {
            if (stack[i].mappedNote < best->mappedNote
                || (stack[i].mappedNote == best->mappedNote && stack[i].seq > best->seq)) {
                best = &stack[i];
            }
        }
        return best;
    }
    if (notePriority == static_cast<int>(suite::NotePriorityMode::High)) {
        for (uint8_t i = 0u; i < len; ++i) {
            if (stack[i].mappedNote > best->mappedNote
                || (stack[i].mappedNote == best->mappedNote && stack[i].seq > best->seq)) {
                best = &stack[i];
            }
        }
    }
    return best;
}

void AlesisQs61Processor::emitNoteOnLocked(const ActiveNote& note) {
    heldMappedNote_[note.channel][note.rawNote] = static_cast<int8_t>(note.mappedNote);
    if (activeNoteCount_ < kMaxTrackedNotes) {
        activeNotes_[activeNoteCount_++] = note;
    }
    const int k = static_cast<int>(note.mappedNote) - 36;
    if (k >= 0 && k < 61) {
        midiKeyChanMask_[static_cast<size_t>(k)] |= static_cast<uint16_t>(1u << note.channel);
        midiKeys_[static_cast<size_t>(k)] = true;
    }
    const uint8_t nb[3] = {
        static_cast<uint8_t>(0x90u | note.channel),
        static_cast<uint8_t>(note.mappedNote & 0x7Fu),
        static_cast<uint8_t>(note.velocity & 0x7Fu)
    };
    sendMidiIfLoadedLocked(nb, 3);
}

void AlesisQs61Processor::emitNoteOffLocked(uint8_t ch0, int rawNote, int relVel, const suite::RtSettings& rt) {
    const int8_t tracked = heldMappedNote_[ch0][static_cast<size_t>(rawNote)];
    const int mapped = (tracked >= 0)
                     ? static_cast<int>(tracked)
                     : suite::applyScaleLock(rawNote, rt.scaleLockRoot,
                                             static_cast<suite::ScaleLockType>(rt.scaleLockType));
    heldMappedNote_[ch0][static_cast<size_t>(rawNote)] = -1;

    size_t write = 0;
    bool stillHeld = false;
    for (size_t i = 0; i < activeNoteCount_; ++i) {
        const auto& n = activeNotes_[i];
        if (n.channel == ch0 && n.rawNote == static_cast<uint8_t>(rawNote)) continue;
        if (n.channel == ch0 && n.mappedNote == static_cast<uint8_t>(mapped)) stillHeld = true;
        activeNotes_[write++] = n;
    }
    activeNoteCount_ = write;

    // The firmware stacks note-ons for one note and needs a note-off for each, so stillHeld only gates the key display.
    const int k = mapped - 36;
    if (!stillHeld && k >= 0 && k < 61) {
        midiKeyChanMask_[static_cast<size_t>(k)] &= static_cast<uint16_t>(~(1u << ch0));
        midiKeys_[static_cast<size_t>(k)] = (midiKeyChanMask_[static_cast<size_t>(k)] != 0u);
    }
    const uint8_t nb[3] = {
        static_cast<uint8_t>(0x80u | ch0),
        static_cast<uint8_t>(mapped & 0x7F),
        static_cast<uint8_t>(relVel & 0x7F)
    };
    sendMidiIfLoadedLocked(nb, 3);
}

void AlesisQs61Processor::handleNoteOffLocked(uint8_t ch0, int rawNote, int relVel, const suite::RtSettings& rt) {
    if (ch0 >= 16u || rawNote < 0 || rawNote > 127) return;
    auto& stack = monoStack_[ch0];
    uint8_t& len = monoStackLen_[ch0];
    bool wasInMonoStack = false;
    uint8_t w = 0u;
    for (uint8_t i = 0u; i < len; ++i) {
        if (stack[i].rawNote == static_cast<uint8_t>(rawNote)) {
            wasInMonoStack = true;
            continue;
        }
        stack[w++] = stack[i];
    }
    len = w;

    const bool wasSounding = (heldMappedNote_[ch0][static_cast<size_t>(rawNote)] >= 0);
    if (!wasSounding && wasInMonoStack) return; // Suppressed mono note released; current note continues
    emitNoteOffLocked(ch0, rawNote, relVel, rt);

    if (rt.polyphonyLimit == 1 && len > 0u) {
        const bool anySounding = std::any_of(activeNotes_.begin(), activeNotes_.begin() + static_cast<ptrdiff_t>(activeNoteCount_),
                                             [ch0](const ActiveNote& n) { return n.channel == ch0; });
        if (!anySounding) {
            if (const ActiveNote* next = pickMonoWinnerLocked(ch0, rt.notePriority)) {
                emitNoteOnLocked(*next);
            }
        }
    }
}

void AlesisQs61Processor::handleRawMidiEventLocked(const uint8_t* raw, int sz, const suite::RtSettings& rt) {
    if (!raw || sz <= 0) return;
    const uint8_t status = raw[0];
    if (status < 0x80u) return;
    if (status >= 0xF0u) {
        sendMidiIfLoadedLocked(raw, static_cast<size_t>(sz));
        return;
    }

    const uint8_t type = status & 0xF0u;
    const uint8_t ch0 = status & 0x0Fu;
    const int ch1 = static_cast<int>(ch0) + 1;
    if (!rt.mpeEnabled && rt.midiChannelFilter > 0 && ch1 != rt.midiChannelFilter) {
        return;
    }

    const int minLen = (type == 0xC0u || type == 0xD0u) ? 2 : 3;
    if (sz < minLen) return;

    if (type == 0xC0u) {
        if (rt.ignoreProgramChange) return;
        if (isPrimaryProgramChannel(ch1, rt)) {
            if (pendingBankMsb_ >= 0) {
                currentBank_.store(pendingBankMsb_, std::memory_order_relaxed);
                pendingBankMsb_ = -1;
            }
            currentProgram_.store(raw[1] & 0x7F, std::memory_order_relaxed);
            midiCc_.clearPerformance();
        }
        sendMidiIfLoadedLocked(raw, 2);
        return;
    }

    if (type == 0xB0u) {
        const int cc = raw[1] & 0x7F;
        const int val = raw[2] & 0x7F;
        if (cc == 120 || cc == 123) {
            clearChannelNotesLocked(ch0);
            if (cc == 120) {
                const bool uiHeld = std::any_of(uiHeldMappedNote_.begin(), uiHeldMappedNote_.end(),
                                                [](int8_t n) { return n >= 0; });
                if (activeNoteCount_ == 0u && !uiHeld) {
                    silenceVoicesLocked();
                }
            }
            // Firmware 0x00178D ignores CC 120 and handles CC >= 123, so always forward CC 123.
            const uint8_t allOff[3] = { static_cast<uint8_t>(0xB0u | ch0), 123u, 0u };
            sendMidiIfLoadedLocked(allOff, 3);
            return;
        }
        if (cc == 121) {
            midiCc_.clearPerformance();
            const uint8_t rac[3] = { static_cast<uint8_t>(0xB0u | ch0), 121u, 0u };
            sendMidiIfLoadedLocked(rac, 3);
            return;
        }
        if (midiCc_.applyCc(cc, val)) {
            syncChangedApvtsRtLocked();
            return;
        }
        if (cc == 0 && isPrimaryProgramChannel(ch1, rt)) {
            pendingBankMsb_ = val;
        }
        if (cc == 1 && midiCc_.isLocked("mod_wheel")) return;
        if (cc == 12 && midiCc_.isLocked("ctrl_a")) return;
        if (cc == 13 && midiCc_.isLocked("ctrl_b")) return;
        if (cc == 91 && midiCc_.isLocked("ctrl_c")) return;
        if (cc == 93 && midiCc_.isLocked("ctrl_d")) return;
        if (cc == 64) {
            if (midiCc_.isLocked("sustain")) return;
            const bool down = rt.sustainInverted ? (val < 64) : (val >= 64);
            const uint8_t susBytes[3] = {
                static_cast<uint8_t>(0xB0u | ch0), 64u, static_cast<uint8_t>(down ? 127u : 0u)
            };
            sendMidiIfLoadedLocked(susBytes, 3);
            return;
        }
        sendMidiIfLoadedLocked(raw, 3);
        return;
    }

    if (type == 0x90u && (raw[2] & 0x7F) > 0) {
        handleNoteOnLocked(ch0, raw[1] & 0x7F, raw[2] & 0x7F, rt);
        return;
    }
    if (type == 0x80u || type == 0x90u) {
        const int relVel = (type == 0x80u) ? (raw[2] & 0x7F) : 0;
        handleNoteOffLocked(ch0, raw[1] & 0x7F, relVel, rt);
        return;
    }
    if (type == 0xE0u) {
        if (midiCc_.isLocked("pitch_wheel")) return;
        const int rawPb = (static_cast<int>(raw[2] & 0x7F) << 7) | static_cast<int>(raw[1] & 0x7F);
        int outPb = rawPb;
        if (rt.pitchBendRangeOverride > 0) {
            const double scaled = static_cast<double>(rawPb - 8192)
                                * (static_cast<double>(rt.pitchBendRangeOverride) / 2.0);
            outPb = std::clamp(static_cast<int>(std::lround(scaled)), -8192, 8191) + 8192;
        }
        const uint8_t pbBytes[3] = {
            static_cast<uint8_t>(0xE0u | ch0),
            static_cast<uint8_t>(outPb & 0x7F),
            static_cast<uint8_t>((outPb >> 7) & 0x7F)
        };
        sendMidiIfLoadedLocked(pbBytes, 3);
        return;
    }
    if (type == 0xD0u) {
        const int shapedAt = suite::shapeVelocity127(raw[1] & 0x7F, rt.aftertouchCurve);
        const uint8_t atBytes[2] = {
            static_cast<uint8_t>(0xD0u | ch0),
            static_cast<uint8_t>(shapedAt & 0x7F)
        };
        sendMidiIfLoadedLocked(atBytes, 2);
        return;
    }

    sendMidiIfLoadedLocked(raw, 3);
}

double AlesisQs61Processor::pumpHostClockStartStopLocked() {
    auto* ph = getPlayHead();
    if (ph == nullptr) return 0.0;
    const auto pos = ph->getPosition();
    if (!pos.hasValue()) return 0.0;
    if (const auto bpm = pos->getBpm(); bpm.hasValue() && *bpm >= 20.0 && *bpm <= 300.0) {
        hostBpm_ = *bpm;
    }
    const bool playing = pos->getIsPlaying();
    if (playing != hostWasPlaying_) {
        const uint8_t transport = playing ? 0xFAu : 0xFCu;
        sendMidiIfLoadedLocked(&transport, 1);
        if (playing) clockPhase_ = 0.0;
        hostWasPlaying_ = playing;
    }
    if (!playing || !board_.romLoaded) return 0.0;
    return (hostBpm_ / 60.0) * 24.0 / std::max(8000.0, hostSampleRate_);
}

void AlesisQs61Processor::renderWithHostClockLocked(float* mainL, float* mainR,
                                                    float* dryL, float* dryR,
                                                    float* wetL, float* wetR,
                                                    float* auxL, float* auxR,
                                                    int startSample, int numFrames,
                                                    const suite::RtSettings& rt,
                                                    double clocksPerSample) {
    if (numFrames <= 0) return;
    if (clocksPerSample <= 0.0) {
        renderSubBlockLocked(mainL, mainR, dryL, dryR, wetL, wetR, auxL, auxR, startSample, numFrames, rt);
        return;
    }
    int pos = startSample;
    int remaining = numFrames;
    while (remaining > 0) {
        if (clockPhase_ >= 1.0) {
            clockPhase_ -= std::floor(clockPhase_);
            const uint8_t f8 = 0xF8u;
            sendMidiIfLoadedLocked(&f8, 1);
        }
        const double untilClock = (1.0 - clockPhase_) / clocksPerSample;
        const int step = (untilClock >= static_cast<double>(remaining))
                       ? remaining
                       : std::max(1, static_cast<int>(std::ceil(untilClock)));
        renderSubBlockLocked(mainL, mainR, dryL, dryR, wetL, wetR, auxL, auxR, pos, step, rt);
        pos += step;
        remaining -= step;
        clockPhase_ += clocksPerSample * static_cast<double>(step);
    }
}

void AlesisQs61Processor::renderResampledChunkLocked(float* mL, float* mR,
                                                     float* dL, float* dR,
                                                     float* wL, float* wR,
                                                     float* aL, float* aR,
                                                     int numFrames, double step,
                                                     const suite::RtSettings& rt) {
    const int taps = resamp_.taps;
    const size_t tapsSz = static_cast<size_t>(taps);
    const int maxAdvance = static_cast<int>(buf48L_.size()) - taps;
    if (maxAdvance <= 0 || numFrames <= 0) return;

    const double startPhase = resamp_.phase;
    const int advance = std::clamp(static_cast<int>(std::floor(startPhase + step * static_cast<double>(numFrames))),
                                   0, maxAdvance);
    const bool useDry = (dL != nullptr || dR != nullptr);
    const bool useWet = (wL != nullptr || wR != nullptr);
    const bool useAux = (aL != nullptr || aR != nullptr);
    if (!useDry && resamp_.dryHistValid) resamp_.clearDryHistory();
    if (!useWet && resamp_.wetHistValid) resamp_.clearWetHistory();
    if (!useAux && resamp_.auxHistValid) resamp_.clearAuxHistory();

    std::memcpy(buf48L_.data(), resamp_.histL.data(), tapsSz * sizeof(float));
    std::memcpy(buf48R_.data(), resamp_.histR.data(), tapsSz * sizeof(float));
    if (useDry) {
        std::memcpy(dry48L_.data(), resamp_.dryHistL.data(), tapsSz * sizeof(float));
        std::memcpy(dry48R_.data(), resamp_.dryHistR.data(), tapsSz * sizeof(float));
    }
    if (useWet) {
        std::memcpy(wet48L_.data(), resamp_.wetHistL.data(), tapsSz * sizeof(float));
        std::memcpy(wet48R_.data(), resamp_.wetHistR.data(), tapsSz * sizeof(float));
    }
    if (useAux) {
        std::memcpy(aux48L_.data(), resamp_.auxHistL.data(), tapsSz * sizeof(float));
        std::memcpy(aux48R_.data(), resamp_.auxHistR.data(), tapsSz * sizeof(float));
    }

    if (advance > 0) {
        pumpScheduledEventsLocked(advance);
        board_.renderAudioMulti48k(
            buf48L_.data() + taps, buf48R_.data() + taps,
            dL ? (dry48L_.data() + taps) : nullptr, dR ? (dry48R_.data() + taps) : nullptr,
            wL ? (wet48L_.data() + taps) : nullptr, wR ? (wet48R_.data() + taps) : nullptr,
            advance,
            aL ? (aux48L_.data() + taps) : nullptr, aR ? (aux48R_.data() + taps) : nullptr);
        if (rt.authenticDac) {
            applyAuthenticDac16(buf48L_.data() + taps, advance, ditherRng_);
            applyAuthenticDac16(buf48R_.data() + taps, advance, ditherRng_);
        }
    }

    for (int n = 0; n < numFrames; ++n) {
        const double phaseAtN = startPhase + step * static_cast<double>(n);
        const int idx = std::clamp(static_cast<int>(phaseAtN), 0, advance);
        const float frac = static_cast<float>(std::clamp(phaseAtN - static_cast<double>(idx), 0.0, 1.0));
        if (mL) mL[n] = resamp_.interpolate(buf48L_.data(), idx, frac);
        if (mR) mR[n] = resamp_.interpolate(buf48R_.data(), idx, frac);
        if (dL) dL[n] = resamp_.interpolate(dry48L_.data(), idx, frac);
        if (dR) dR[n] = resamp_.interpolate(dry48R_.data(), idx, frac);
        if (wL) wL[n] = resamp_.interpolate(wet48L_.data(), idx, frac);
        if (wR) wR[n] = resamp_.interpolate(wet48R_.data(), idx, frac);
        if (aL) aL[n] = resamp_.interpolate(aux48L_.data(), idx, frac);
        if (aR) aR[n] = resamp_.interpolate(aux48R_.data(), idx, frac);
    }
    resamp_.phase = std::clamp(startPhase + step * static_cast<double>(numFrames) - static_cast<double>(advance),
                               0.0, 1.0);

    std::memcpy(resamp_.histL.data(), buf48L_.data() + advance, tapsSz * sizeof(float));
    std::memcpy(resamp_.histR.data(), buf48R_.data() + advance, tapsSz * sizeof(float));
    if (useDry) {
        std::memcpy(resamp_.dryHistL.data(), dry48L_.data() + advance, tapsSz * sizeof(float));
        std::memcpy(resamp_.dryHistR.data(), dry48R_.data() + advance, tapsSz * sizeof(float));
        resamp_.dryHistValid = true;
    }
    if (useWet) {
        std::memcpy(resamp_.wetHistL.data(), wet48L_.data() + advance, tapsSz * sizeof(float));
        std::memcpy(resamp_.wetHistR.data(), wet48R_.data() + advance, tapsSz * sizeof(float));
        resamp_.wetHistValid = true;
    }
    if (useAux) {
        std::memcpy(resamp_.auxHistL.data(), aux48L_.data() + advance, tapsSz * sizeof(float));
        std::memcpy(resamp_.auxHistR.data(), aux48R_.data() + advance, tapsSz * sizeof(float));
        resamp_.auxHistValid = true;
    }
}

void AlesisQs61Processor::renderSubBlockLocked(float* mainL, float* mainR,
                                               float* dryL, float* dryR,
                                               float* wetL, float* wetR,
                                               float* auxL, float* auxR,
                                               int startSample, int numFrames,
                                               const suite::RtSettings& rt) {
    if (numFrames <= 0) return;
    float* mL = mainL ? (mainL + startSample) : nullptr;
    float* mR = mainR ? (mainR + startSample) : nullptr;
    float* dL = dryL ? (dryL + startSample) : nullptr;
    float* dR = dryR ? (dryR + startSample) : nullptr;
    float* wL = wetL ? (wetL + startSample) : nullptr;
    float* wR = wetR ? (wetR + startSample) : nullptr;
    float* aL = auxL ? (auxL + startSample) : nullptr;
    float* aR = auxR ? (auxR + startSample) : nullptr;

    double refA4 = std::isfinite(rt.masterTuneA4Hz) ? std::clamp(rt.masterTuneA4Hz, 415.0, 466.0) : 440.0;
    if (mtsClient_.hasMaster()) {
        const double mtsA4 = mtsClient_.noteToHz(69, -1);
        if (std::isfinite(mtsA4) && mtsA4 >= 200.0 && mtsA4 <= 880.0) {
            refA4 = mtsA4;
        }
    }
    const double fineCents = std::isfinite(rt.masterTuneCents) ? std::clamp(rt.masterTuneCents, -100.0, 100.0) : 0.0;
    const bool driftActive = rt.vintageDrift > 0.001f;
    double driftCents = 0.0;
    if (driftActive) {
        driftPhase_ = std::fmod(driftPhase_ + (2.0 * kPi * 0.19)
                                    * (static_cast<double>(numFrames) / std::max(8000.0, hostSampleRate_)),
                                2.0 * kPi);
        driftCents = static_cast<double>(std::clamp(rt.vintageDrift, 0.0f, 1.0f)) * 4.0 * std::sin(driftPhase_);
    }
    const double nativeRate = board_.nativeSampleRateHz();
    cachedNativeRate_.store(nativeRate, std::memory_order_release);
    const double tuneRatio = (refA4 / 440.0) * std::pow(2.0, (fineCents + driftCents) / 1200.0);
    const double srcRate = nativeRate * tuneRatio;
    const bool nativeBypass = !driftActive && std::fabs(hostSampleRate_ - srcRate) < 1.0;

    if (nativeBypass != wasResampBypassed_) {
        resamp_.resetState();
        wasResampBypassed_ = nativeBypass;
    }

    if (nativeBypass) {
        if (activeResampLatency_.exchange(0, std::memory_order_acq_rel) != 0) {
            postLatencyUpdateFromAudioThread();
        }
        pumpScheduledEventsLocked(numFrames);
        board_.renderAudioMulti48k(mL, mR, dL, dR, wL, wR, numFrames, aL, aR);
        if (rt.authenticDac) {
            applyAuthenticDac16(mL, numFrames, ditherRng_);
            if (mR && mR != mL) applyAuthenticDac16(mR, numFrames, ditherRng_);
        }
        return;
    }

    const int quality = isNonRealtime() ? rt.offlineQuality : rt.realtimeQuality;
    if (resamp_.selectPrebuiltKernel(srcRate, quality, rt.zeroLatencyMode)) {
        resamp_.resetState();
    }
    const int curResampLat = resamp_.groupDelayHostSamples(srcRate, hostSampleRate_);
    if (activeResampLatency_.exchange(curResampLat, std::memory_order_acq_rel) != curResampLat) {
        postLatencyUpdateFromAudioThread();
    }

    const double step = srcRate / std::max(8000.0, hostSampleRate_);
    const int maxAdvance = static_cast<int>(buf48L_.size()) - resamp_.taps;
    if (maxAdvance <= 1 || step <= 0.0) return;
    const int maxChunkFrames = std::max(1, static_cast<int>(std::floor((static_cast<double>(maxAdvance) - 1.0) / step)));

    int offset = 0;
    while (offset < numFrames) {
        const int chunk = std::min(numFrames - offset, maxChunkFrames);
        renderResampledChunkLocked(
            mL ? (mL + offset) : nullptr, mR ? (mR + offset) : nullptr,
            dL ? (dL + offset) : nullptr, dR ? (dR + offset) : nullptr,
            wL ? (wL + offset) : nullptr, wR ? (wR + offset) : nullptr,
            aL ? (aL + offset) : nullptr, aR ? (aR + offset) : nullptr,
            chunk, step, rt);
        offset += chunk;
    }
}

void AlesisQs61Processor::applyAuxMasterGain(float* dryL, float* dryR, float* wetL, float* wetR,
                                             float* auxL, float* auxR,
                                             int numSamples, float masterVolumeDb,
                                             int alignDelaySamples) noexcept {
    const float targetGain = masterDbToLinear(masterVolumeDb);
    const int clampedDelay = std::clamp(alignDelaySamples, 0, suite::SafetyLimiter::kLookaheadSamples);
    if (clampedDelay != lastAuxAlignDelay_) {
        for (auto& ch : auxDelayRing_) ch.fill(0.0f);
        auxDelayIdx_ = 0;
        lastAuxAlignDelay_ = clampedDelay;
    }
    float* ptrs[6] = {
        (dryL && dryR) ? dryL : nullptr, (dryL && dryR) ? dryR : nullptr,
        (wetL && wetR) ? wetL : nullptr, (wetL && wetR) ? wetR : nullptr,
        (auxL && auxR) ? auxL : nullptr, (auxL && auxR) ? auxR : nullptr
    };
    const uint8_t busMask = static_cast<uint8_t>((ptrs[0] ? 1u : 0u) | (ptrs[2] ? 2u : 0u) | (ptrs[4] ? 4u : 0u));
    if (busMask == 0u) {
        auxMasterGainSmooth_ = targetGain;
        lastAuxBusMask_ = 0u;
        return;
    }
    for (size_t b = 0; b < 3u; ++b) {
        const uint8_t bit = static_cast<uint8_t>(1u << b);
        if ((busMask & bit) != 0u && (lastAuxBusMask_ & bit) == 0u) {
            auxDelayRing_[b * 2u].fill(0.0f);
            auxDelayRing_[b * 2u + 1u].fill(0.0f);
        }
    }
    lastAuxBusMask_ = busMask;
    const bool unitGain = (std::fabs(auxMasterGainSmooth_ - 1.0f) < 1e-6f && std::fabs(targetGain - 1.0f) < 1e-6f);
    if (unitGain && clampedDelay == 0) {
        return;
    }
    static_assert((suite::SafetyLimiter::kLookaheadSamples & (suite::SafetyLimiter::kLookaheadSamples - 1)) == 0,
                  "kLookaheadSamples must be a power of two");
    constexpr int kMask = suite::SafetyLimiter::kLookaheadSamples - 1;
    const bool useDelay = (clampedDelay > 0);
    for (int i = 0; i < numSamples; ++i) {
        auxMasterGainSmooth_ = targetGain + auxGainSmoothCoeff_ * (auxMasterGainSmooth_ - targetGain);
        const int rIdx = (auxDelayIdx_ - clampedDelay) & kMask;
        for (size_t c = 0; c < 6u; ++c) {
            if (ptrs[c] == nullptr) continue;
            float s = ptrs[c][i] * auxMasterGainSmooth_;
            if (useDelay) {
                const float delayed = auxDelayRing_[c][static_cast<size_t>(rIdx)];
                auxDelayRing_[c][static_cast<size_t>(auxDelayIdx_)] = s;
                s = delayed;
            }
            ptrs[c][i] = s;
        }
        if (useDelay) auxDelayIdx_ = (auxDelayIdx_ + 1) & kMask;
    }
}

void AlesisQs61Processor::emitOutgoingMidi(juce::MidiBuffer& midiMessages) {
    uint8_t byte = 0;
    while (midiOutByteFifo_->pop(byte)) {
        midiOutFramer_->pushByteToMidiBuffer(byte, 0, midiMessages);
    }
}

void AlesisQs61Processor::processBlockBypassed(juce::AudioBuffer<float>& buffer, juce::MidiBuffer&) {
    // Note-offs sent during a host bypass never reach the firmware, so queue one panic for resume.
    if (!bypassReleasedNotes_) {
        allNotesOff();
        bypassReleasedNotes_ = true;
    }
    buffer.clear();
}

void AlesisQs61Processor::processBlock(juce::AudioBuffer<float>& buffer, juce::MidiBuffer& midiMessages) {
    juce::ScopedNoDenormals noDenormals;
    bypassReleasedNotes_ = false;
    const auto t0 = std::chrono::steady_clock::now();
    const int numSamples = buffer.getNumSamples();
    if (numSamples <= 0) {
        // VST3 hosts can send events in a zero-sample call; play them at the start of the next block.
        queuePendingMidi(midiMessages);
        midiMessages.clear();
        return;
    }

    buffer.clear();
    const int totalBufCh = buffer.getNumChannels();
    if (totalBufCh <= 0) {
        midiMessages.clear();
        return;
    }

    if (clearPendingMidi_.exchange(false, std::memory_order_acq_rel)) {
        pendingMidiFifo_->clear();
        pendingMidiInFramer_->reset();
    }

    // Bounds-checked against buffer.getNumChannels() so 1-channel buffers never read OOB!
    const int bus0Ch = getChannelCountOfBus(false, 0);
    const int mainCh = std::min(totalBufCh, std::max(1, bus0Ch));
    float* outL = buffer.getWritePointer(0);
    float* outR = (mainCh > 1) ? buffer.getWritePointer(1) : outL;

    float* dryL = nullptr;
    float* dryR = nullptr;
    int chOff = bus0Ch;
    const int bus1Ch = (getBusCount(false) > 1) ? getChannelCountOfBus(false, 1) : 0;
    if (getBusCount(false) > 1 && getBus(false, 1)->isEnabled() && bus1Ch >= 2 && chOff + 2 <= totalBufCh) {
        dryL = buffer.getWritePointer(chOff);
        dryR = buffer.getWritePointer(chOff + 1);
    }
    chOff += bus1Ch;

    float* wetL = nullptr;
    float* wetR = nullptr;
    const int bus2Ch = (getBusCount(false) > 2) ? getChannelCountOfBus(false, 2) : 0;
    if (getBusCount(false) > 2 && getBus(false, 2)->isEnabled() && bus2Ch >= 2 && chOff + 2 <= totalBufCh) {
        wetL = buffer.getWritePointer(chOff);
        wetR = buffer.getWritePointer(chOff + 1);
    }
    chOff += bus2Ch;

    float* auxL = nullptr;
    float* auxR = nullptr;
    const int bus3Ch = (getBusCount(false) > 3) ? getChannelCountOfBus(false, 3) : 0;
    if (getBusCount(false) > 3 && getBus(false, 3)->isEnabled() && bus3Ch >= 2 && chOff + 2 <= totalBufCh) {
        auxL = buffer.getWritePointer(chOff);
        auxR = buffer.getWritePointer(chOff + 1);
    }

    const bool nonRt = isNonRealtime();
    std::unique_lock<std::mutex> lock(boardMutex_, std::defer_lock);
    if (nonRt) {
        lock.lock();
    }
    if (!nonRt) {
        (void)lock.try_lock();
        int spinTry = 0;
        while (!lock.owns_lock() && spinTry < 8) {
            int pauseStep = 0;
            while (pauseStep < 64) {
                OPENAM_CPU_PAUSE();
                ++pauseStep;
            }
            (void)lock.try_lock();
            ++spinTry;
        }
    }
    if (!lock.owns_lock()) {
        queuePendingMidi(midiMessages);
        midiMessages.clear();
        return;
    }

    const auto rt = rtSettingsBuf_.read();
    const auto limMode = suite::SafetyLimiter::effectiveMode(rt.limiterMode, rt.zeroLatencyMode);
    const int limLatency = suite::SafetyLimiter::latencyForMode(limMode);
    safetyLimiter_.setMasterVolumeDb(rt.masterVolumeDb);
    safetyLimiter_.setMode(limMode);
    safetyLimiter_.setCeilingDb(rt.limiterCeilingDb);

    if (board_.soundRom.allowSyncSynthesis() != nonRt) {
        board_.soundRom.setAllowSyncSynthesis(nonRt);
    }
    board_.setTurboMidi(rt.turboMidi);
    board_.setClockScale(static_cast<double>(rt.dspClockPercent));
    drainUiCommandsLocked(rt);
    syncChangedApvtsRtLocked();
    if (pendingMidiOverflow_.exchange(false, std::memory_order_acq_rel)) {
        allNotesOff();
    }
    drainPendingMidiLocked(rt);
    const double clocksPerSample = pumpHostClockStartStopLocked();

    if (wasPostFxEnabled_ && !rt.postFx.enabled) {
        postFx_.reset();
    }
    wasPostFxEnabled_ = rt.postFx.enabled;

    if (!board_.romLoaded) {
        for (const auto meta : midiMessages) {
            handleRawMidiEventLocked(meta.data, meta.numBytes, rt);
        }
        midiMessages.clear();
        emitOutgoingMidi(midiMessages);
        publishUiSnapshotLocked();
        return;
    }

    // Chunk to monoScratchR_.size() if a host ignores stereo bus layout and sends an oversized mono block.
    const int chunkCap = (mainCh == 1 && !monoScratchR_.empty())
                       ? static_cast<int>(monoScratchR_.size())
                       : numSamples;
    auto midiIt = midiMessages.begin();
    const auto midiEnd = midiMessages.end();
    auto& bridge = suite::StandaloneAudioBridge::instance();

    int blockStart = 0;
    while (blockStart < numSamples) {
        const int blockLen = std::min(numSamples - blockStart, chunkCap);
        const int blockEnd = blockStart + blockLen;
        const bool isLastChunk = (blockEnd == numSamples);
        float* blkL = outL + blockStart;
        float* blkR = (mainCh == 1) ? monoScratchR_.data() : (outR + blockStart);
        if (mainCh == 1) {
            std::fill_n(blkR, static_cast<size_t>(blockLen), 0.0f);
        }
        float* blkDryL = dryL ? (dryL + blockStart) : nullptr;
        float* blkDryR = dryR ? (dryR + blockStart) : nullptr;
        float* blkWetL = wetL ? (wetL + blockStart) : nullptr;
        float* blkWetR = wetR ? (wetR + blockStart) : nullptr;
        float* blkAuxL = auxL ? (auxL + blockStart) : nullptr;
        float* blkAuxR = auxR ? (auxR + blockStart) : nullptr;

        int localCursor = 0;
        while (midiIt != midiEnd) {
            const auto meta = *midiIt;
            if (!isLastChunk && meta.samplePosition >= blockEnd) break;
            const int localPos = std::clamp(meta.samplePosition - blockStart, localCursor, blockLen);
            if (localPos > localCursor) {
                renderWithHostClockLocked(blkL, blkR, blkDryL, blkDryR, blkWetL, blkWetR, blkAuxL, blkAuxR,
                                          localCursor, localPos - localCursor, rt, clocksPerSample);
                localCursor = localPos;
            }
            handleRawMidiEventLocked(meta.data, meta.numBytes, rt);
            ++midiIt;
        }
        if (localCursor < blockLen) {
            renderWithHostClockLocked(blkL, blkR, blkDryL, blkDryR, blkWetL, blkWetR, blkAuxL, blkAuxR,
                                      localCursor, blockLen - localCursor, rt, clocksPerSample);
        }

        if (blkL != nullptr && blkR != nullptr) {
            applyStereoWidth(blkL, blkR, blockLen, rt.voiceSpread);
            if (rt.postFx.enabled) {
                postFx_.process(blkL, blkR, blockLen, rt.postFx, hostBpm_);
            }
            safetyLimiter_.process(blkL, blkR, blockLen);
            bridge.mixMetronomeIfEnabled(blkL, blkR, blockLen, hostSampleRate_);
            const float* tapPtrs[2] = { blkL, blkR };
            bridge.tapAudioBlock(tapPtrs, 2, blockLen);
            if (mainCh == 1) {
                for (int i = 0; i < blockLen; ++i) {
                    blkL[i] = 0.5f * (blkL[i] + blkR[i]);
                }
            }
        }
        applyAuxMasterGain(blkDryL, blkDryR, blkWetL, blkWetR, blkAuxL, blkAuxR,
                           blockLen, rt.masterVolumeDb, limLatency);
        blockStart = blockEnd;
    }
    midiMessages.clear();

    float pkL = 0.0f, pkR = 0.0f;
    for (int i = 0; i < numSamples; ++i) {
        const float sL = outL ? outL[i] : 0.0f;
        const float sR = outR ? outR[i] : sL;
        pkL = std::max(pkL, std::fabs(sL));
        pkR = std::max(pkR, std::fabs(sR));
        if (++scopeDecim_ >= 4) {
            scopeDecim_ = 0;
            scopeL_[static_cast<size_t>(scopePos_)] = sL;
            scopeR_[static_cast<size_t>(scopePos_)] = sR;
            scopePos_ = (scopePos_ + 1) & 127;
        }
    }
    lastPeakL_ = std::max(lastPeakL_ * 0.85f, pkL);
    lastPeakR_ = std::max(lastPeakR_ * 0.85f, pkR);

    const auto elapsedUs = std::chrono::duration<double, std::micro>(std::chrono::steady_clock::now() - t0).count();
    const double budgetUs = (static_cast<double>(numSamples) / std::max(8000.0, hostSampleRate_)) * 1e6;
    lastCpuPct_ = static_cast<float>(std::clamp((elapsedUs / std::max(1.0, budgetUs)) * 100.0, 0.0, 100.0));

    emitOutgoingMidi(midiMessages);
    publishUiSnapshotLocked();
}

void AlesisQs61Processor::setCurrentProgram(int index) {
    setCurrentBankAndProgram(-1, index);
}

const juce::String AlesisQs61Processor::getProgramName(int index) {
    const int slot = std::clamp(index, 0, 127);
    const int bank = currentBank_.load(std::memory_order_relaxed);
    if (bank >= 0 && bank <= 4 && programNameCacheBuf_ != nullptr) {
        const auto cache = programNameCacheBuf_->read();
        if (cache.hasRom && cache.names[bank][slot][0] != '\0')
            return juce::String(cache.names[bank][slot]);
    }
    return "Program " + juce::String(slot).paddedLeft('0', 3);
}

void AlesisQs61Processor::restoreApvtsWithMasterLock(const juce::ValueTree& paramsTree, bool prevLock,
                                                     bool hasPrevMasterVol, float prevMasterVolNorm) {
    restoringState_.store(true, std::memory_order_relaxed);
    apvts_.replaceState(paramsTree);
    // replaceState keeps a raw host value, such as 0.6, in a bool parameter.
    for (auto* p : getParameters())
        if (auto* b = dynamic_cast<juce::AudioParameterBool*>(p)) p->setValue(b->get() ? 1.0f : 0.0f);
    if (prevLock && hasPrevMasterVol) {
        if (auto* p = apvts_.getParameter("master_vol")) {
            p->setValueNotifyingHost(prevMasterVolNorm);
        }
    }
    restoringState_.store(false, std::memory_order_relaxed);
}

void AlesisQs61Processor::getStateInformation(juce::MemoryBlock& destData) {
    juce::ValueTree root("OpenQS61State");
    root.setProperty("version", 2, nullptr);
    root.setProperty("bank", currentBank_.load(std::memory_order_relaxed), nullptr);
    root.setProperty("program", currentProgram_.load(std::memory_order_relaxed), nullptr);
    root.setProperty("editorW", savedEditorW_.load(std::memory_order_relaxed), nullptr);
    root.setProperty("editorH", savedEditorH_.load(std::memory_order_relaxed), nullptr);

    root.addChild(apvts_.copyState(), -1, nullptr);
    midiCc_.writeState(root);
    std::unique_ptr<juce::XmlElement> extXml;
    {
        std::lock_guard<std::mutex> lock(extSettingsMutex_);
        extXml = extSettings_.toXml();
    }
    if (extXml) {
        root.addChild(juce::ValueTree::fromXml(*extXml), -1, nullptr);
    }
    if (auto abXml = abSlots_.toXml()) {
        root.addChild(juce::ValueTree::fromXml(*abXml), -1, nullptr);
    }

    // Hold boardMutex_ only for raw metadata/SRAM copy; pre-allocate buffers and run Base64/XML outside the lock.
    std::string romPathCopy;
    std::string romShaCopy;
    std::string sromPathCopy;
    std::string qcardAPathCopy;
    std::string qcardBPathCopy;
    std::string sf2PathCopy;
    romPathCopy.reserve(256);
    romShaCopy.reserve(64);
    sromPathCopy.reserve(256);
    qcardAPathCopy.reserve(256);
    qcardBPathCopy.reserve(256);
    sf2PathCopy.reserve(256);
    std::vector<uint8_t> sramCopy(qs61::Qs61Board::kSramSize, 0u);
    {
        std::lock_guard<std::mutex> lock(boardMutex_);
        romPathCopy = romFilePath_;
        romShaCopy = romSha256_;
        sromPathCopy = sromFilePath_;
        qcardAPathCopy = qcardFilePath_[0];
        qcardBPathCopy = qcardFilePath_[1];
        sf2PathCopy = sf2FilePath_;
        const size_t copyBytes = std::min(sramCopy.size(), board_.sram.size());
        if (copyBytes > 0u)
            std::memcpy(sramCopy.data(), board_.sram.data(), copyBytes);
    }

    root.setProperty("romPath", juce::String(romPathCopy), nullptr);
    root.setProperty("romSha256", juce::String(romShaCopy), nullptr);
    root.setProperty("sromPath", juce::String(sromPathCopy), nullptr);
    root.setProperty("qcardPath", juce::String(qcardAPathCopy), nullptr);
    root.setProperty("qcardBPath", juce::String(qcardBPathCopy), nullptr);
    root.setProperty("sf2Path", juce::String(sf2PathCopy), nullptr);
    root.setProperty("sramB64", bytesToBase64(sramCopy.data(), sramCopy.size()), nullptr);

    if (auto xml = root.createXml()) {
        copyXmlToBinary(*xml, destData);
    }
}

void AlesisQs61Processor::setStateInformation(const void* data, int sizeInBytes) {
    if (!data || sizeInBytes < 8) return;
    if (lastSession_.shouldIgnoreIncomingState()) return;

    bool restoredOk = false;
    {
        auto suppress = lastSession_.suppressMarkingDirty();
        const auto prevRt = copyRtSettings();
        const bool prevLock = prevRt.lockMasterSection;
        const float prevDb = prevRt.masterVolumeDb;
        const int prevLim = prevRt.limiterMode;
        const float prevCeil = prevRt.limiterCeilingDb;
        float prevMasterVolNorm = 0.0f;
        bool hasPrevMasterVol = false;
        if (prevLock) {
            if (auto* p = apvts_.getParameter("master_vol")) {
                prevMasterVolNorm = p->getValue();
                hasPrevMasterVol = true;
            }
        }

        auto unloadExternalSrom = [this]() -> bool {
            std::lock_guard<std::mutex> lock(boardMutex_);
            const bool hadExt = board_.soundRom.hasExternalRom() || !sromFilePath_.empty();
            if (!hadExt) return false;
            board_.unloadSampleRom();
            sromFilePath_.clear();
            sromFileName_.clear();
            cachedSromBytes_.reset();
            cachedSromLittleEndian_ = false;
            sromEndiannessVerified_ = false;
            updateRomStatusTextLocked();
            return true;
        };

        auto unloadQCardSlot = [this](int slot) -> bool {
            std::lock_guard<std::mutex> lock(boardMutex_);
            const size_t s = static_cast<size_t>(slot);
            const bool hadQcard = board_.hasQCard(slot) || !qcardFilePath_[s].empty();
            if (!hadQcard) return false;
            board_.unloadQCard(slot);
            qcardFilePath_[s].clear();
            qcardFileName_[s].clear();
            return true;
        };

        auto syncOptionalAsset = [](const juce::String& saved, const std::string& current,
                                    auto&& unloadFn, auto&& loadFn) -> bool {
            if (saved.isEmpty()) return unloadFn();
            if (saved.toStdString() == current || !juce::File::isAbsolutePath(saved)) return false;
            juce::File assetFile(saved);
            if (!assetFile.existsAsFile()) return false;
            return loadFn(assetFile);
        };

        auto unloadSf2 = [this]() -> bool {
            qs61::SoundFontBank retired;
            std::lock_guard<std::mutex> lock(boardMutex_);
            return unloadSoundFontLocked(&retired);
        };

        // 1. Check v2 XML state first
        if (auto xml = getXmlFromBinary(data, sizeInBytes)) {
            if (xml->hasTagName("OpenQS61State")) {
                const auto root = juce::ValueTree::fromXml(*xml);
                if (!root.isValid()) return;

                const int savedBank = std::clamp<int>(root.getProperty("bank", 1), 0, 127);
                const int savedProg = std::clamp<int>(root.getProperty("program", 0), 0, 127);
                savedEditorW_.store(int(root.getProperty("editorW", 0)), std::memory_order_relaxed);
                savedEditorH_.store(int(root.getProperty("editorH", 0)), std::memory_order_relaxed);

                if (auto paramsTree = root.getChildWithName(apvts_.state.getType()); paramsTree.isValid()) {
                    restoreApvtsWithMasterLock(paramsTree.createCopy(), prevLock, hasPrevMasterVol, prevMasterVolNorm);
                }
                midiCc_.restoreState(root);
                if (auto extTree = root.getChildWithName("OpenAMExtendedSettings"); extTree.isValid()) {
                    if (auto extXml = extTree.createXml()) {
                        {
                            std::lock_guard<std::mutex> lock(extSettingsMutex_);
                            extSettings_.fromXml(extXml.get());
                            if (prevLock) {
                                extSettings_.rt.lockMasterSection = true;
                                extSettings_.rt.masterVolumeDb = prevDb;
                                extSettings_.rt.limiterMode = prevLim;
                                extSettings_.rt.limiterCeilingDb = prevCeil;
                            }
                            rtSettingsBuf_.publish(extSettings_.rt);
                        }
                        updateLatencyOnMessageThread();
                    }
                }
                if (auto abTree = root.getChildWithName("OpenAMAbCompare"); abTree.isValid()) {
                    if (auto abXml = abTree.createXml()) {
                        abSlots_.fromXml(abXml.get());
                    }
                }

                const juce::String savedFw = root.getProperty("romPath", "").toString();
                const juce::String savedRomSha = root.getProperty("romSha256", "").toString();
                const std::string savedRomShaStr = savedRomSha.toStdString();
                const juce::String savedSrom = root.getProperty("sromPath", "").toString();
                const juce::String savedQcardA = root.getProperty("qcardPath", "").toString();
                const juce::String savedQcardB = root.getProperty("qcardBPath", "").toString();
                const juce::String savedSf2 = root.getProperty("sf2Path", "").toString();

                std::vector<uint8_t> sramBuf;
                base64ToBytes(root.getProperty("sramB64", "").toString(), sramBuf);
                std::vector<uint8_t> liveEditBuf;
                base64ToBytes(root.getProperty("liveEditB64", "").toString(), liveEditBuf);

                std::string curFw, curSrom, curQcardA, curQcardB, curSf2;
                bool curRomLoaded = false;
                {
                    std::lock_guard<std::mutex> lock(boardMutex_);
                    curFw = romFilePath_;
                    curSrom = sromFilePath_;
                    curQcardA = qcardFilePath_[0];
                    curQcardB = qcardFilePath_[1];
                    curSf2 = sf2FilePath_;
                    curRomLoaded = board_.romLoaded;
                }

                // Defer reboots and avoid overwriting global remembered paths during DAW state recall.
                const bool sromChanged = syncOptionalAsset(savedSrom, curSrom, unloadExternalSrom,
                    [this](const juce::File& f) { return loadSampleRomFile(f, false, false); });
                const bool qcardAChanged = syncOptionalAsset(savedQcardA, curQcardA,
                    [&]() { return unloadQCardSlot(0); },
                    [this](const juce::File& f) { return loadQCardFile(0, f, false, false); });
                const bool qcardBChanged = syncOptionalAsset(savedQcardB, curQcardB,
                    [&]() { return unloadQCardSlot(1); },
                    [this](const juce::File& f) { return loadQCardFile(1, f, false, false); });
                const bool sf2Changed = syncOptionalAsset(savedSf2, curSf2, unloadSf2,
                    [this](const juce::File& f) { return loadSoundFontFile(f, false, false); });
                const bool qcardChanged = qcardAChanged || qcardBChanged;

                const bool hasSram = (sramBuf.size() == qs61::Qs61Board::kSramSize);
                bool reloadedFw = false;
                bool reloadedFwWithSram = false;
                bool sramMismatch = false;
                if (juce::File::isAbsolutePath(savedFw) && (!curRomLoaded || savedFw.toStdString() != curFw)) {
                    juce::File ff(savedFw);
                    if (ff.existsAsFile()) {
                        const std::string* expectedSha = savedRomShaStr.empty() ? nullptr : &savedRomShaStr;
                        reloadedFw = loadFirmwareFile(ff, hasSram, hasSram ? &sramBuf : nullptr,
                                                      false, expectedSha, &sramMismatch);
                        reloadedFwWithSram = reloadedFw && hasSram && !sramMismatch;
                    }
                }

                bool restoredLive = false;
                bool romLoadedAfter = false;
                {
                    std::lock_guard<std::mutex> lock(boardMutex_);
                    const bool sramCompatible = !sramMismatch
                        && (savedRomShaStr.empty() || romSha256_.empty() || romSha256_ == savedRomShaStr);
                    if (!sramCompatible && (hasSram || !liveEditBuf.empty())) {
                        sramMismatch = true;
                    }
                    if (!reloadedFwWithSram) {
                        if (sramCompatible && !liveEditBuf.empty()) {
                            setNeutralPanelControlsLocked();
                            restoredLive = board_.loadLiveEditState(liveEditBuf.data(), liveEditBuf.size());
                            if (restoredLive) resetBoardRuntimeStateLocked(false);
                        }
                        const bool needRomReboot = sromChanged || qcardChanged
                                                || (sf2Changed && !board_.soundRom.hasExternalRom());
                        const bool needPrewarm = !board_.soundRom.hasExternalRom() && (sromChanged || sf2Changed);
                        if (restoredLive && needPrewarm) {
                            board_.soundRom.prewarmCorePianoZones();
                        }
                        if (!restoredLive && sramCompatible && hasSram) {
                            std::memcpy(board_.sram.data(), sramBuf.data(), sramBuf.size());
                        }
                        if (!restoredLive && ((sramCompatible && hasSram) || (needRomReboot && !reloadedFw))) {
                            warmRebootRomLocked(needPrewarm);
                        }
                    }
                    if (sramMismatch && board_.romLoaded) {
                        updateRomStatusTextLocked();
                        statusText_ += " | SRAM skipped (ROM mismatch)";
                    }

                    if (restoredLive) {
                        // Preserve the 6 panel/FX floats restored by legacy liveEditB64; sync wheels/sustain and locked master.
                        for (size_t i = 0; i < kNumParams; ++i) {
                            lastRtParams_[i] = MidiCcMapping::valueForEntry(ccEntries_[i]);
                        }
                        dirtyParamMask_.store(0u, std::memory_order_release);
                        if (prevLock && hasPrevMasterVol) {
                            applySingleParamLocked(0u, lastRtParams_[0]);
                        }
                        applySingleParamLocked(5u, lastRtParams_[5]);
                        applySingleParamLocked(6u, lastRtParams_[6]);
                        applySingleParamLocked(7u, lastRtParams_[7]);
                    }
                    if (!restoredLive) {
                        syncPanelFromParametersLocked();
                    }

                    currentBank_.store(savedBank, std::memory_order_relaxed);
                    currentProgram_.store(savedProg, std::memory_order_relaxed);
                    pendingBankMsb_ = -1;
                    const bool sramWarmValid = (sramCompatible && hasSram && hasWarmBootSramMagic(sramBuf));
                    if (board_.romLoaded && !restoredLive && !sramWarmValid) {
                        const uint8_t bs[3] = { 0xB0u, 0x00u, static_cast<uint8_t>(savedBank & 0x7F) };
                        const uint8_t pc[2] = { 0xC0u, static_cast<uint8_t>(savedProg) };
                        board_.sendMidi(bs, 3);
                        board_.sendMidi(pc, 2);
                    }
                    romLoadedAfter = board_.romLoaded;
                    publishUiSnapshotLocked();
                }

                if (!reloadedFw && (restoredLive || (hasSram && !sramMismatch && romLoadedAfter) || qcardChanged)) {
                    rebuildPatchManagerBanks();
                }
                patchDirty_.store(false, std::memory_order_relaxed);
                lastSavedBlock_ = capturePatchStateBlock();
                restoredOk = true;
            }
        }

        if (!restoredOk) {
            // 2. Legacy v1 binary ('QS61') backward-compatible path
            juce::MemoryInputStream mis(data, static_cast<size_t>(sizeInBytes), false);
            const uint32_t magic = static_cast<uint32_t>(mis.readInt());
            const uint32_t ver = static_cast<uint32_t>(mis.readInt());
            if (magic != kStateMagic || ver != kStateVersion) return;

            const juce::String xmlStr = mis.readString();
            if (xmlStr.isNotEmpty()) {
                if (auto xml = juce::parseXML(xmlStr)) {
                    if (xml->hasTagName(apvts_.state.getType())) {
                        restoreApvtsWithMasterLock(juce::ValueTree::fromXml(*xml), prevLock,
                                                   hasPrevMasterVol, prevMasterVolNorm);
                    }
                }
            }

            const juce::String savedFw = mis.readString();
            const juce::String savedSrom = mis.readString();
            const int sramLen = mis.readInt();

            std::string curFw, curSrom;
            bool curRomLoaded = false;
            {
                std::lock_guard<std::mutex> lock(boardMutex_);
                curFw = romFilePath_;
                curSrom = sromFilePath_;
                curRomLoaded = board_.romLoaded;
            }

            const bool sromChanged = syncOptionalAsset(savedSrom, curSrom, unloadExternalSrom,
                [this](const juce::File& f) { return loadSampleRomFile(f, false, false); });
            const bool qcardAChanged = unloadQCardSlot(0);
            const bool qcardBChanged = unloadQCardSlot(1);
            const bool qcardChanged = qcardAChanged || qcardBChanged;
            const bool sf2Changed = unloadSf2();

            std::vector<uint8_t> sramBuf;
            if (sramLen == static_cast<int>(qs61::Qs61Board::kSramSize) && mis.getNumBytesRemaining() >= sramLen) {
                sramBuf.resize(static_cast<size_t>(sramLen));
                mis.read(sramBuf.data(), sramLen);
            }

            bool reloadedFw = false;
            bool reloadedFwWithSram = false;
            if (juce::File::isAbsolutePath(savedFw) && (!curRomLoaded || savedFw.toStdString() != curFw)) {
                juce::File ff(savedFw);
                if (ff.existsAsFile()) {
                    const bool hasSram = !sramBuf.empty();
                    reloadedFw = loadFirmwareFile(ff, hasSram, hasSram ? &sramBuf : nullptr, false);
                    reloadedFwWithSram = reloadedFw && hasSram;
                }
            }

            bool romLoadedAfter = false;
            {
                std::lock_guard<std::mutex> lock(boardMutex_);
                const bool needRomReboot = sromChanged || qcardChanged
                                        || (sf2Changed && !board_.soundRom.hasExternalRom());
                const bool needPrewarm = !board_.soundRom.hasExternalRom() && (sromChanged || sf2Changed);
                const bool needSramCopy = !reloadedFwWithSram && !sramBuf.empty();
                if (needSramCopy) {
                    std::memcpy(board_.sram.data(), sramBuf.data(), sramBuf.size());
                }
                if (needSramCopy || (!reloadedFw && needRomReboot)) {
                    warmRebootRomLocked(needPrewarm);
                }
                syncPanelFromParametersLocked();
                romLoadedAfter = board_.romLoaded;
                publishUiSnapshotLocked();
            }
            if (!reloadedFw && ((!sramBuf.empty() && romLoadedAfter) || qcardChanged)) {
                rebuildPatchManagerBanks();
            }
            restoredOk = true;
        }
    }
    if (restoredOk) {
        lastSession_.onExternalStateRestored();
    }
}

void AlesisQs61Processor::uiSetButton(qs61::ButtonId id, bool pressed) {
    UiCmd cmd;
    cmd.type = CmdType::ButtonState;
    cmd.arg1 = static_cast<int>(id);
    cmd.arg2 = pressed ? 1 : 0;
    if (!pushUiCmd(cmd)) {
        std::lock_guard<std::mutex> lock(boardMutex_);
        board_.setButton(id, pressed);
        publishUiSnapshotLocked();
    }
}

void AlesisQs61Processor::uiTapButton(qs61::ButtonId id, int holdMs) {
    UiCmd cmd;
    cmd.type = CmdType::ButtonTap;
    cmd.arg1 = static_cast<int>(id);
    cmd.arg2 = static_cast<int>((holdMs / 1000.0) * 48000.0);
    pushUiCmd(cmd);
}

void AlesisQs61Processor::uiSetKey(int midiNote, bool down, int velocity) {
    UiCmd cmd;
    cmd.type = CmdType::KeyState;
    cmd.arg1 = midiNote;
    cmd.arg2 = down ? std::clamp(velocity, 1, 127) : -1;
    pushUiCmd(cmd);
}

void AlesisQs61Processor::uiSetMasterVolume(float v) {
    if (auto* p = apvts_.getParameter("master_vol")) {
        p->setValueNotifyingHost(p->convertTo0to1(std::clamp(v, 0.0f, 1.25f)));
    }
}

void AlesisQs61Processor::uiSetSlider(int index0to3, float v) {
    static constexpr const char* kIds[4] = { "ctrl_a", "ctrl_b", "ctrl_c", "ctrl_d" };
    if (index0to3 < 0 || index0to3 > 3) return;
    if (auto* p = apvts_.getParameter(kIds[index0to3])) {
        p->setValueNotifyingHost(std::clamp(v, 0.0f, 1.0f));
    }
}

void AlesisQs61Processor::uiSetPitchWheel(float norm0to1) {
    if (auto* p = apvts_.getParameter("pitch_wheel")) {
        p->setValueNotifyingHost(std::clamp(norm0to1, 0.0f, 1.0f));
    }
}

void AlesisQs61Processor::uiSetModWheel(float norm0to1) {
    if (auto* p = apvts_.getParameter("mod_wheel")) {
        p->setValueNotifyingHost(std::clamp(norm0to1, 0.0f, 1.0f));
    }
}

void AlesisQs61Processor::uiSetSustain(bool down) {
    if (auto* p = apvts_.getParameter("sustain")) {
        p->setValueNotifyingHost(down ? 1.0f : 0.0f);
    }
}

void AlesisQs61Processor::uiSetFxMix(float v) {
    if (auto* p = apvts_.getParameter("fx_mix")) {
        p->setValueNotifyingHost(p->convertTo0to1(std::clamp(v, 0.0f, 1.5f)));
    }
}

void AlesisQs61Processor::uiAuditionChord() {
    UiCmd cmd;
    cmd.type = CmdType::AuditionChord;
    pushUiCmd(cmd);
}

void AlesisQs61Processor::uiReset(bool coldReset) {
    // Execute heavy 1.29s H8/510 boot sequence off the audio thread so processBlock() never stalls!
    std::lock_guard<std::mutex> lock(boardMutex_);
    resetBoardRuntimeStateLocked(coldReset);
    setNeutralPanelControlsLocked();
    board_.reset(!coldReset);
    if (board_.romLoaded) {
        board_.runBootWithNeutralPanel(1100.0);
        if (coldReset) {
            board_.setButton(qs61::ButtonId::NUM_0, true);
            board_.runMs(70.0);
            board_.setButton(qs61::ButtonId::NUM_0, false);
            board_.runMs(120.0);
        }
    }
    syncPanelFromParametersLocked();
    publishUiSnapshotLocked();
}

void AlesisQs61Processor::allNotesOff() {
    UiCmd cmd;
    cmd.type = CmdType::Panic;
    pushUiCmd(cmd);
}

void AlesisQs61Processor::runMsDirect(double ms) {
    std::lock_guard<std::mutex> lock(boardMutex_);
    drainUiCommandsLocked(rtSettingsBuf_.read());
    board_.runMs(ms);
    publishUiSnapshotLocked();
}

void AlesisQs61Processor::publishUiSnapshotLocked() {
    UiSnapshotPod pod;
    pod.romLoaded = board_.romLoaded;
    pod.romChecksum = board_.romChecksum;
    pod.hasExternalSampleRom = board_.soundRom.hasExternalRom();
    pod.virtualWaveCount = board_.soundRom.virtualWaveCount;
    pod.cpu = board_.cpu.snapshot();
    for (int i = 0; i < 16; ++i) {
        pod.lcdRawCodes[0][static_cast<size_t>(i)] = board_.lcd.ddram[(i + board_.lcd.shiftOffset) % 40];
        pod.lcdRawCodes[1][static_cast<size_t>(i)] = board_.lcd.ddram[0x40 + ((i + board_.lcd.shiftOffset) % 40)];
    }
    pod.lcdCgram = board_.lcd.cgram;
    pod.lcdDisplayOn = board_.lcd.displayOn;
    pod.lcdCursorOn = board_.lcd.cursorOn;
    pod.lcdCursorBlink = board_.lcd.cursorBlink;
    pod.lcdCursorRow = (!board_.lcd.inCgram && board_.lcd.addr >= 0x40) ? 1 : 0;
    const int rawCol = !board_.lcd.inCgram ? (board_.lcd.addr >= 0x40 ? board_.lcd.addr - 0x40 : board_.lcd.addr) : -1;
    const int col = rawCol >= 0 ? ((rawCol - board_.lcd.shiftOffset + 40) % 40) : -1;
    pod.lcdCursorCol = (col >= 0 && col < 16) ? col : -1;
    pod.lcdWriteCount = board_.lcd.writeCount;
    pod.sg = board_.sgAsic.snapshot();
    pod.fx = board_.fxAsic.snapshot();
    pod.sramModeByte = board_.sram[0x01D7];
    pod.midiInCount = board_.midiInCount;
    pod.midiOutCount = board_.midiOutCount;

    for (int i = 0; i < 128; ++i) {
        const size_t idx = static_cast<size_t>((scopePos_ + i) & 127);
        pod.scopeL[static_cast<size_t>(i)] = scopeL_[idx];
        pod.scopeR[static_cast<size_t>(i)] = scopeR_[idx];
    }
    for (size_t i = 0; i < 61; ++i) {
        pod.keysDown[i] = uiKeys_[i] || midiKeys_[i];
    }
    for (size_t i = 0; i < static_cast<size_t>(qs61::ButtonId::COUNT); ++i) {
        pod.buttonsDown[i] = board_.panel.isButtonPressed(static_cast<qs61::ButtonId>(i));
    }
    pod.masterVolume = board_.panel.masterVolume;
    pod.sliderA = board_.panel.sliderA;
    pod.sliderB = board_.panel.sliderB;
    pod.sliderC = board_.panel.sliderC;
    pod.sliderD = board_.panel.sliderD;
    pod.pitchWheel = board_.panel.pitchWheel;
    pod.modWheel = board_.panel.modWheel;
    pod.fxMix = board_.fxAsic.fxWetScale;
    pod.sustainPedal = board_.panel.sustainPedal;
    pod.peakL = lastPeakL_;
    pod.peakR = lastPeakR_;
    pod.limiterGrDb = safetyLimiter_.gainReductionDb();
    pod.clipped = safetyLimiter_.clipped();
    pod.cpuLoadPct = lastCpuPct_;
    pod.currentProgram = currentProgram_.load(std::memory_order_relaxed);
    if (board_.romLoaded) {
        const auto glass = qs61::decodeQs61LcdGlass(pod.lcdRawCodes[0], pod.lcdRawCodes[1], pod.lcdCgram);
        if (glass.hasCustomCols && !glass.isEdit && glass.sevenSegText.size() == 3 &&
            glass.sevenSegText[0] >= '0' && glass.sevenSegText[0] <= '1' &&
            glass.sevenSegText[1] >= '0' && glass.sevenSegText[1] <= '9' &&
            glass.sevenSegText[2] >= '0' && glass.sevenSegText[2] <= '9') {
            const int lcdProg = (glass.sevenSegText[0] - '0') * 100
                              + (glass.sevenSegText[1] - '0') * 10
                              + (glass.sevenSegText[2] - '0');
            if (lcdProg >= 0 && lcdProg <= 127) {
                char l1[17]{};
                int start = 0;
                for (int i = 0; i < 16; ++i) {
                    const uint8_t c = pod.lcdRawCodes[1][static_cast<size_t>(i)];
                    char ch = (c >= 0x20 && c <= 0x7D) ? static_cast<char>(c) : ' ';
                    if (ch >= 'a' && ch <= 'z') ch = static_cast<char>(ch - 'a' + 'A');
                    l1[i] = ch;
                }
                while (start < 16 && l1[start] == ' ') ++start;
                const char* row1 = l1 + start;
                auto startsWith = [row1](const char* prefix) noexcept {
                    return std::strncmp(row1, prefix, std::strlen(prefix)) == 0;
                };
                auto parseLcdBank = [&]() noexcept -> int {
                    if (startsWith("USER")) return 0;
                    if (startsWith("PR1") || startsWith("PRESET 1")) return 1;
                    if (startsWith("PR2") || startsWith("PRESET 2")) return 2;
                    if (startsWith("PR3") || startsWith("PRESET 3")) return 3;
                    if (startsWith("GEN") || startsWith("GM")) return 4;
                    if (startsWith("CRD") || startsWith("CARD")) return 5;
                    return -1;
                };
                const int lcdBank = parseLcdBank();

                if (lastLcdProg_ >= 0 && (lcdProg != lastLcdProg_ || (lcdBank >= 0 && lcdBank != lastLcdBank_))) {
                    currentProgram_.store(lcdProg, std::memory_order_relaxed);
                    pod.currentProgram = lcdProg;
                    if (lcdBank >= 0)
                        currentBank_.store(lcdBank, std::memory_order_relaxed);
                }
                lastLcdProg_ = lcdProg;
                if (lcdBank >= 0)
                    lastLcdBank_ = lcdBank;
            }
        }
    }
    copyCStr(pod.statusText, statusText_);
    copyCStr(pod.romFileName, romFileName_);
    copyCStr(pod.sromFileName, sromFileName_);
    pod.hasSoundFont = board_.hasSoundFont();
    copyCStr(pod.soundFontFileName, sf2FileName_);
    snapPodBuf_.publish(pod);
}

AlesisQs61Processor::UiSnapshot AlesisQs61Processor::getUiSnapshot(bool includeDisasm) const {
    const auto pod = snapPodBuf_.read();
    UiSnapshot s;
    s.hw.romLoaded = pod.romLoaded;
    s.hw.romChecksum = pod.romChecksum;
    s.hw.hasExternalSampleRom = pod.hasExternalSampleRom;
    s.hw.virtualWaveCount = pod.virtualWaveCount;
    s.hw.cpu = pod.cpu;
    s.hw.lcd.rawCodes = pod.lcdRawCodes;
    s.hw.lcd.cgram = pod.lcdCgram;
    s.hw.lcd.displayOn = pod.lcdDisplayOn;
    s.hw.lcd.cursorOn = pod.lcdCursorOn;
    s.hw.lcd.cursorBlink = pod.lcdCursorBlink;
    s.hw.lcd.cursorRow = pod.lcdCursorRow;
    s.hw.lcd.cursorCol = pod.lcdCursorCol;
    s.hw.lcd.writeCount = pod.lcdWriteCount;
    for (int row = 0; row < 2; ++row) {
        s.hw.lcd.lines[static_cast<size_t>(row)].reserve(16);
        for (int i = 0; i < 16; ++i) {
            const uint8_t code = pod.lcdRawCodes[static_cast<size_t>(row)][static_cast<size_t>(i)];
            const char ch = (code == 0x7E) ? '>' : ((code == 0x7F) ? '<' : ((code >= 0x20 && code <= 0x7D) ? static_cast<char>(code) : ' '));
            s.hw.lcd.lines[static_cast<size_t>(row)].push_back(ch);
        }
    }
    s.hw.glass = qs61::decodeQs61LcdGlass(pod.lcdRawCodes[0], pod.lcdRawCodes[1], pod.lcdCgram);
    s.hw.sg = pod.sg;
    s.hw.fx = pod.fx;
    s.hw.sramModeByte = pod.sramModeByte;
    s.hw.midiInCount = pod.midiInCount;
    s.hw.midiOutCount = pod.midiOutCount;
    s.scopeL = pod.scopeL;
    s.scopeR = pod.scopeR;
    s.keysDown = pod.keysDown;
    s.buttonsDown = pod.buttonsDown;
    s.masterVolume = pod.masterVolume;
    s.sliderA = pod.sliderA;
    s.sliderB = pod.sliderB;
    s.sliderC = pod.sliderC;
    s.sliderD = pod.sliderD;
    s.pitchWheel = pod.pitchWheel;
    s.modWheel = pod.modWheel;
    s.fxMix = pod.fxMix;
    s.sustainPedal = pod.sustainPedal;
    s.peakL = pod.peakL;
    s.peakR = pod.peakR;
    s.limiterGrDb = pod.limiterGrDb;
    s.clipped = pod.clipped;
    s.cpuLoadPct = pod.cpuLoadPct;
    s.currentProgram = pod.currentProgram;
    s.statusText = pod.statusText;
    s.romFileName = pod.romFileName;
    s.sromFileName = pod.sromFileName;
    s.hasSoundFont = pod.hasSoundFont;
    s.soundFontFileName = pod.soundFontFileName;

    if (includeDisasm && pod.romLoaded) {
        std::unique_lock<std::mutex> lock(boardMutex_, std::try_to_lock);
        if (lock.owns_lock()) {
            uint32_t addr = board_.cpu.pc24();
            s.hw.disasm.reserve(10);
            for (int i = 0; i < 10; ++i) {
                qs61::DisasmLine line = qs61::disassembleOne(const_cast<qs61::Qs61Board&>(board_), addr);
                addr = (addr & 0xFF0000u) | ((addr + static_cast<uint32_t>(line.length)) & 0xFFFFu);
                s.hw.disasm.push_back(std::move(line));
            }
        }
    }
    return s;
}

void AlesisQs61Processor::applyExtendedSettings(const suite::ExtendedSettings& next) {
    {
        std::lock_guard<std::mutex> lock(extSettingsMutex_);
        extSettings_ = next;
        rtSettingsBuf_.publish(extSettings_.rt);
    }
    updateLatencyOnMessageThread();
    lastSession_.markDirty();
}

suite::HardwareRomInfo AlesisQs61Processor::buildHardwareRomInfo() const {
    std::lock_guard<std::mutex> lock(boardMutex_);
    suite::HardwareRomInfo info;
    info.isHardwareEmulator = true;
    info.expectedFiles = "512 KB QS6.1 v1.01 firmware EPROM (.bin / .zip) + optional 16 MB Sound ROM / .sf2 SoundFont / QCard";
    info.loadedPath = juce::String(romFilePath_);
    info.sha256 = juce::String(romSha256_);
    info.crc32Hex = juce::String(romCrc32_);
    info.firmwareRevision = board_.romLoaded ? ("QS6.1 EPROM (" + juce::String(romFileName_) + ")") : "No Firmware Loaded";
    info.dspTelemetry = juce::String("H8/510 10 MHz + 64-voice SG ASIC + Quad-Bus FX | CPU ")
                        + juce::String(lastCpuPct_, 1) + "%";
    return info;
}

void AlesisQs61Processor::rebuildPatchManagerBanks() {
    bool hasRom = false;
    std::array<std::string, 2> qcardNameCopy;
    bool hasCardA = false;
    std::array<std::array<std::string, 128>, 5> decodedNames;
    {
        std::lock_guard<std::mutex> lock(boardMutex_);
        hasRom = board_.romLoaded;
        qcardNameCopy = qcardFileName_;
        hasCardA = board_.hasQCard(0) || !qcardFilePath_[0].empty();
        decodeAllBankNamesLocked(board_, decodedNames);
    }
    if (programNameCacheBuf_ != nullptr) {
        ProgramNameCache cache;
        cache.hasRom = hasRom;
        size_t bankIdx = 0;
        while (bankIdx < 5u) {
            size_t slotIdx = 0;
            while (slotIdx < 128u) {
                copyCStr(cache.names[bankIdx][slotIdx], decodedNames[bankIdx][slotIdx]);
                ++slotIdx;
            }
            ++bankIdx;
        }
        programNameCacheBuf_->publish(cache);
    }

    std::vector<suite::BankRecord> banks;
    auto addHwBank = [&](const juce::String& id, const juce::String& name, suite::BankKind kind,
                         int count, int origIdx, int bankMsb, bool ro, const std::array<std::string, 128>* hwNames) {
        suite::BankRecord b;
        b.id = id;
        b.name = name;
        b.kind = kind;
        b.readOnly = ro;
        b.originalIndex = origIdx;
        b.patches.reserve(static_cast<size_t>(count));
        for (int i = 0; i < count; ++i) {
            suite::PatchRecord r;
            r.uri = id + "::" + juce::String(i).paddedLeft('0', 3);
            r.bankId = id;
            r.bankIndex = origIdx;
            r.slotIndex = i;
            r.name = name + " " + juce::String(i).paddedLeft('0', 3);
            if (hwNames != nullptr && i < 128 && !(*hwNames)[static_cast<size_t>(i)].empty()) {
                r.name = juce::String((*hwNames)[static_cast<size_t>(i)]);
            }
            r.stdCategory = inferQs61Category(bankMsb, i, r.name);
            r.readOnly = ro;
            r.contentHash = suite::fnv1a64(r.uri.toRawUTF8(), r.uri.getNumBytesAsUTF8());
            b.patches.push_back(std::move(r));
        }
        banks.push_back(std::move(b));
    };

    addHwBank("user_sram", "Alan M Bank A (User SRAM)", suite::BankKind::Factory, 128, 0, 0, false, &decodedNames[0]);
    addHwBank("preset_1", "Preset 1 (ROM)", suite::BankKind::HardwareRom, 128, 1, 1, true, &decodedNames[1]);
    addHwBank("preset_2", "Preset 2 (ROM)", suite::BankKind::HardwareRom, 128, 2, 2, true, &decodedNames[2]);
    addHwBank("preset_3", "Preset 3 (ROM)", suite::BankKind::HardwareRom, 128, 3, 3, true, &decodedNames[3]);
    addHwBank("genmidi", "GenMIDI (ROM)", suite::BankKind::HardwareRom, 128, 4, 4, true, &decodedNames[4]);
    const juce::String qcardATitle = qcardNameCopy[0].empty()
        ? juce::String("QCard Slot A (Empty)")
        : juce::String("QCard A: ") + juce::String(qcardNameCopy[0]);
    addHwBank("qcard_slot", qcardATitle, suite::BankKind::Cartridge, 128, 5, 5, true, nullptr);
    const juce::String qcardBTitle = qcardNameCopy[1].empty()
        ? juce::String("QCard Slot B (Empty)")
        : juce::String("QCard B: ") + juce::String(qcardNameCopy[1]);
    addHwBank("qcard_slot_b", qcardBTitle, suite::BankKind::Cartridge, 128, 6, hasCardA ? 6 : 5, true, nullptr);

    auto scanUserFolder = [&](const juce::String& bankId, const juce::String& bankName, const juce::File& folder, int idx, bool readOnly = false) {
        suite::BankRecord b;
        b.id = bankId;
        b.name = bankName;
        b.kind = suite::BankKind::User;
        b.readOnly = readOnly;
        b.originalIndex = idx;
        b.folderPath = folder;
        const auto files = suite::PatchBankManager::collectPatchFiles(
            folder, ".qs61patch;.syx;.xml", patchManager_.zipCacheDirectory(), true);
        int slot = 0;
        for (const auto& f : files) {
            suite::PatchRecord rec;
            rec.uri = bankId + "::" + juce::String(slot) + "::" + f.getFileNameWithoutExtension();
            rec.bankId = bankId;
            rec.bankIndex = idx;
            rec.slotIndex = slot++;
            rec.name = f.getFileNameWithoutExtension();
            rec.stdCategory = "Keys";
            rec.readOnly = readOnly;
            rec.sourceFile = f;
            juce::MemoryBlock bytes;
            if (f.loadFileAsData(bytes) && bytes.getSize() > 0) {
                rec.contentHash = suite::fnv1a64(bytes.getData(), bytes.getSize());
            }
            b.patches.push_back(std::move(rec));
        }
        banks.push_back(std::move(b));
    };

    int nextIdx = 7;
    scanUserFolder("user_default", "User Patches", userBanksRoot_.getChildFile("User"), nextIdx++);
    if (userBanksRoot_.isDirectory()) {
        const auto rootFiles = suite::PatchBankManager::collectPatchFiles(
            userBanksRoot_, ".qs61patch;.syx;.xml", patchManager_.zipCacheDirectory(), false);
        if (!rootFiles.empty()) {
            suite::BankRecord rootBank;
            rootBank.id = "user_root";
            rootBank.name = "UserBanks Root";
            rootBank.kind = suite::BankKind::User;
            rootBank.readOnly = false;
            rootBank.originalIndex = nextIdx;
            rootBank.folderPath = userBanksRoot_;
            int slot = 0;
            for (const auto& f : rootFiles) {
                suite::PatchRecord rec;
                rec.uri = "user_root::" + juce::String(slot) + "::" + f.getFileNameWithoutExtension();
                rec.bankId = rootBank.id;
                rec.bankIndex = nextIdx;
                rec.slotIndex = slot++;
                rec.name = f.getFileNameWithoutExtension();
                rec.stdCategory = "Keys";
                rec.readOnly = false;
                rec.sourceFile = f;
                juce::MemoryBlock bytes;
                if (f.loadFileAsData(bytes) && bytes.getSize() > 0) {
                    rec.contentHash = suite::fnv1a64(bytes.getData(), bytes.getSize());
                }
                rootBank.patches.push_back(std::move(rec));
            }
            banks.push_back(std::move(rootBank));
            ++nextIdx;
        }
        for (const auto& sub : userBanksRoot_.findChildFiles(juce::File::findDirectories, false)) {
            if (sub.getFileName() == "User") continue;
            scanUserFolder("user_" + sub.getFileName(), sub.getFileName(), sub, nextIdx++);
        }
    }
    for (const auto& src : patchManager_.externalSources()) {
        if (!src.enabled) continue;
        const juce::File target(src.path);
        if (!target.exists()) continue;
        scanUserFolder("ext_" + src.id, target.getFileNameWithoutExtension(), target, nextIdx++, true);
    }
    patchManager_.setBanks(std::move(banks));
}

bool AlesisQs61Processor::loadPatchRecord(const suite::PatchRecord& rec) {
    if (rec.sourceFile.existsAsFile()) {
        if (rec.sourceFile.hasFileExtension(".syx")) {
            if (importPatchFile(rec.sourceFile)) {
                patchManager_.recordRecent(rec.uri);
                patchDirty_.store(false, std::memory_order_relaxed);
                return true;
            }
            return false;
        }
        juce::MemoryBlock mb;
        if (rec.sourceFile.loadFileAsData(mb) && mb.getSize() > 0) {
            applyPatchStateBlock(mb, true);
            patchManager_.recordRecent(rec.uri);
            patchDirty_.store(false, std::memory_order_relaxed);
            return true;
        }
    }
    if (rec.slotIndex >= 0 && rec.slotIndex < 128) {
        int bankMsb = -1;
        if (rec.bankId == "user_sram") bankMsb = 0;
        else if (rec.bankId == "preset_1") bankMsb = 1;
        else if (rec.bankId == "preset_2") bankMsb = 2;
        else if (rec.bankId == "preset_3") bankMsb = 3;
        else if (rec.bankId == "genmidi") bankMsb = 4;
        if (rec.bankId == "qcard_slot") bankMsb = 5;
        if (rec.bankId == "qcard_slot_b") {
            std::lock_guard<std::mutex> lock(boardMutex_);
            bankMsb = (board_.hasQCard(0) || !qcardFilePath_[0].empty()) ? 6 : 5;
        }
        setCurrentBankAndProgram(bankMsb, rec.slotIndex);
        patchManager_.recordRecent(rec.uri);
        patchDirty_.store(false, std::memory_order_relaxed);
        return true;
    }
    return false;
}

juce::MemoryBlock AlesisQs61Processor::capturePatchStateBlock(bool tryLock) {
    juce::MemoryBlock mb;
    auto root = std::make_unique<juce::XmlElement>("QS61Patch");
    const int bank = currentBank_.load(std::memory_order_relaxed);
    const int prog = currentProgram_.load(std::memory_order_relaxed);
    root->setAttribute("bank", bank);
    root->setAttribute("program", prog);
    if (auto px = apvts_.copyState().createXml()) root->addChildElement(px.release());

    if (bank == 0) {
        std::array<uint8_t, kProgramStride> userBytes{};
        bool hasUserBytes = false;
        {
            std::unique_lock<std::mutex> lock(boardMutex_, std::defer_lock);
            if (tryLock && !lock.try_lock()) return {};
            if (!tryLock) lock.lock();
            const size_t off = kSramUserBank + static_cast<size_t>(std::clamp(prog, 0, 127)) * kProgramStride;
            if (board_.romLoaded && off + kProgramStride <= board_.sram.size()) {
                std::memcpy(userBytes.data(), board_.sram.data() + off, kProgramStride);
                hasUserBytes = std::any_of(userBytes.begin(), userBytes.end(), [](uint8_t v) { return v != 0u; });
            }
        }
        if (hasUserBytes) {
            root->setAttribute("userProgB64", bytesToBase64(userBytes.data(), userBytes.size()));
        }
    }

    copyXmlToBinary(*root, mb);
    return mb;
}

void AlesisQs61Processor::applyPatchStateBlock(const juce::MemoryBlock& mb, bool preserveLocked) {
    if (mb.getSize() == 0) return;
    auto root = getXmlFromBinary(mb.getData(), static_cast<int>(mb.getSize()));
    if (!root) return;

    std::vector<std::pair<juce::String, float>> lockedVals;
    if (preserveLocked) {
        const bool lockMaster = copyRtSettings().lockMasterSection;
        for (auto* p : getParameters()) {
            if (auto* ranged = dynamic_cast<juce::RangedAudioParameter*>(p)) {
                const auto id = ranged->getParameterID();
                if (midiCc_.isLocked(id) || (lockMaster && id == "master_vol")) {
                    lockedVals.emplace_back(id, ranged->getValue());
                }
            }
        }
    }
    if (auto* px = root->getChildByName(apvts_.state.getType())) {
        restoringState_.store(true, std::memory_order_relaxed);
        apvts_.replaceState(juce::ValueTree::fromXml(*px));
        for (const auto& [id, normVal] : lockedVals) {
            if (auto* p = apvts_.getParameter(id)) {
                p->setValueNotifyingHost(normVal);
            }
        }
        restoringState_.store(false, std::memory_order_relaxed);
    }

    const int curBank = currentBank_.load(std::memory_order_relaxed);
    const int curProg = currentProgram_.load(std::memory_order_relaxed);
    const int bank = std::clamp(root->getIntAttribute("bank", curBank), 0, 127);
    const int prog = std::clamp(root->getIntAttribute("program", curProg), 0, 127);
    const bool bankOrProgChanged = (bank != curBank || prog != curProg);

    std::vector<uint8_t> userProgBuf;
    base64ToBytes(root->getStringAttribute("userProgB64"), userProgBuf);

    bool userProgChanged = false;
    {
        std::lock_guard<std::mutex> lock(boardMutex_);
        if (bank == 0 && userProgBuf.size() == kProgramStride) {
            const size_t off = kSramUserBank + static_cast<size_t>(prog) * kProgramStride;
            if (off + kProgramStride <= board_.sram.size()
                && std::memcmp(board_.sram.data() + off, userProgBuf.data(), kProgramStride) != 0) {
                std::memcpy(board_.sram.data() + off, userProgBuf.data(), kProgramStride);
                userProgChanged = true;
                if (board_.romLoaded && !bankOrProgChanged) {
                    std::vector<uint8_t> syx;
                    board_.buildProgramSysexDump(static_cast<uint8_t>(prog), syx);
                    board_.sendMidi(syx.data(), syx.size());
                }
            }
        }
        syncChangedApvtsRtLocked();
        publishUiSnapshotLocked();
    }

    if (bankOrProgChanged) {
        setCurrentBankAndProgram(bank, prog);
    }
    if (userProgChanged) {
        rebuildPatchManagerBanks();
    }
}

bool AlesisQs61Processor::saveCurrentPatchToUserBank(const juce::String& name, const juce::String& bankId, const juce::String& category) {
    juce::File folder = userBanksRoot_.getChildFile("User");
    juce::String actualBankId = "user_default";
    for (const auto& b : patchManager_.banks()) {
        if (b.id == bankId && b.kind == suite::BankKind::User && b.folderPath.getFullPathName().isNotEmpty()) {
            folder = b.folderPath;
            actualBankId = b.id;
            break;
        }
    }
    folder.createDirectory();
    const auto safe = juce::File::createLegalFileName(name.trim().isEmpty() ? ("QS61_Patch_" + juce::String(getCurrentProgram())) : name.trim());
    const juce::File dst = folder.getChildFile(safe + ".qs61patch");
    const auto mb = capturePatchStateBlock();
    if (!dst.replaceWithData(mb.getData(), mb.getSize())) return false;
    lastSavedBlock_ = mb;
    patchDirty_.store(false, std::memory_order_relaxed);
    rebuildPatchManagerBanks();
    if (category.isNotEmpty()) {
        const juce::String uri = actualBankId + "::" + safe;
        auto meta = patchManager_.metadataFor(uri);
        meta.customCategory = category;
        patchManager_.setMetadata(uri, meta);
    }
    lastSession_.markDirty();
    return true;
}

bool AlesisQs61Processor::revertToSavedPatch() {
    if (lastSavedBlock_.getSize() == 0) return false;
    applyPatchStateBlock(lastSavedBlock_);
    patchDirty_.store(false, std::memory_order_relaxed);
    return true;
}

void AlesisQs61Processor::initPatch() {
    if (!midiCc_.isLocked("ctrl_a")) uiSetSlider(0, 0.0f);
    if (!midiCc_.isLocked("ctrl_b")) uiSetSlider(1, 0.0f);
    if (!midiCc_.isLocked("ctrl_c")) uiSetSlider(2, 0.0f);
    if (!midiCc_.isLocked("ctrl_d")) uiSetSlider(3, 0.5f);
    if (!midiCc_.isLocked("fx_mix")) uiSetFxMix(1.0f);
    setCurrentProgram(0);
    pushUndoSnapshot("Init");
    lastSession_.markDirty();
}

void AlesisQs61Processor::mutateCurrentPatch(float amount01) {
    suite::PatchBankManager::mutateApvtsParameters(
        apvts_, amount01,
        [this](const juce::String& id) { return midiCc_.isLocked(id); },
        [](const juce::String& id) { return id == "master_vol" || id == "pitch_wheel" || id == "sustain"; },
        static_cast<uint32_t>(juce::Time::getMillisecondCounter()));
    pushUndoSnapshot("Mutate");
    lastSession_.markDirty();
}

void AlesisQs61Processor::copyPatchToClipboard() {
    clipboardBlock_ = capturePatchStateBlock();
}

bool AlesisQs61Processor::pastePatchFromClipboard() {
    if (clipboardBlock_.getSize() == 0) return false;
    applyPatchStateBlock(clipboardBlock_, true);
    pushUndoSnapshot("Paste");
    lastSession_.markDirty();
    return true;
}

bool AlesisQs61Processor::importPatchFile(const juce::File& file) {
    if (!file.existsAsFile()) return false;
    const auto ext = file.getFileExtension().toLowerCase();
    if (ext == ".syx") {
        juce::MemoryBlock mb;
        if (!file.loadFileAsData(mb) || mb.getSize() < 8) return false;
        bool ok = false;
        {
            std::lock_guard<std::mutex> lock(boardMutex_);
            const auto* raw = static_cast<const uint8_t*>(mb.getData());
            const size_t rawLen = mb.getSize();
            if (rawLen > kUserProgSysexFrameBytes && (rawLen % kUserProgSysexFrameBytes) == 0u) {
                size_t imported = 0;
                for (size_t off = 0; off + kUserProgSysexFrameBytes <= rawLen; off += kUserProgSysexFrameBytes) {
                    if (unpackSingleQsUserProgramFrame(raw + off, kUserProgSysexFrameBytes, board_.sram))
                        ++imported;
                }
                ok = (imported > 0u);
                if (ok && board_.romLoaded && currentBank_.load(std::memory_order_relaxed) == 0) {
                    const uint8_t pc[5] = {
                        0xB0u, 0x00u, 0x00u,
                        0xC0u, static_cast<uint8_t>(std::clamp(currentProgram_.load(std::memory_order_relaxed), 0, 127))
                    };
                    board_.sendMidi(pc, sizeof(pc));
                }
            }
            if (!ok)
                ok = board_.importSysexBytes(raw, rawLen);
            publishUiSnapshotLocked();
        }
        if (ok) rebuildPatchManagerBanks();
        return ok;
    }
    if (ext == ".sf2") {
        return loadSoundFontFile(file);
    }
    if (ext == ".qs61patch" || ext == ".xml") {
        juce::MemoryBlock mb;
        if (file.loadFileAsData(mb) && mb.getSize() > 0) {
            applyPatchStateBlock(mb, true);
            return true;
        }
        return false;
    }
    if (hasRomExtension(ext) || ext == ".zip") {
        const bool isLargeSrom = (ext == ".zip")
                               ? isSampleRomArchive(file)
                               : (ext == ".srom" || file.getSize() >= static_cast<int64_t>(kSampleRomMinBytes));
        if (isLargeSrom) return loadSampleRomFile(file);
        if (loadFirmwareFile(file, false)) return true;
        return loadSampleRomFile(file);
    }
    return false;
}

bool AlesisQs61Processor::exportProgramSysex(const juce::File& dst) const {
    std::vector<uint8_t> syx;
    {
        std::lock_guard<std::mutex> lock(boardMutex_);
        board_.buildProgramSysexDump(static_cast<uint8_t>(currentProgram_.load(std::memory_order_relaxed)), syx);
    }
    return dst.replaceWithData(syx.data(), syx.size());
}

bool AlesisQs61Processor::exportPatchPackZip(const juce::File& dst) const {
    std::vector<juce::File> files;
    if (userBanksRoot_.isDirectory()) {
        for (const auto& f : userBanksRoot_.findChildFiles(juce::File::findFiles, true, "*.qs61patch;*.syx")) {
            files.push_back(f);
        }
    }
    juce::File tmpSyx;
    if (files.empty()) {
        tmpSyx = juce::File::getSpecialLocation(juce::File::tempDirectory).getChildFile("qs61_program.syx");
        if (exportProgramSysex(tmpSyx)) files.push_back(tmpSyx);
    }
    const bool ok = suite::PatchBankManager::exportFilesToZip(dst, files);
    if (tmpSyx.existsAsFile()) tmpSyx.deleteFile();
    return ok;
}

bool AlesisQs61Processor::exportNvramBackup(const juce::File& dst) const {
    std::vector<uint8_t> sramCopy;
    {
        std::lock_guard<std::mutex> lock(boardMutex_);
        sramCopy = board_.sram;
    }
    return dst.replaceWithData(sramCopy.data(), sramCopy.size());
}

bool AlesisQs61Processor::importNvramBackup(const juce::File& src) {
    juce::MemoryBlock mb;
    if (!src.loadFileAsData(mb) || mb.getSize() != qs61::Qs61Board::kSramSize) return false;
    {
        std::lock_guard<std::mutex> lock(boardMutex_);
        std::memcpy(board_.sram.data(), mb.getData(), mb.getSize());
        warmRebootRomLocked(false);
        publishUiSnapshotLocked();
    }
    rebuildPatchManagerBanks();
    return true;
}

bool AlesisQs61Processor::createUserPatchBank(const juce::String& name) {
    const auto safe = juce::File::createLegalFileName(name.trim());
    if (safe.isEmpty()) return false;
    const bool ok = userBanksRoot_.getChildFile(safe).createDirectory().wasOk();
    rebuildPatchManagerBanks();
    return ok;
}

bool AlesisQs61Processor::renameUserPatchBank(const juce::String& bankId, const juce::String& newName) {
    const auto safe = juce::File::createLegalFileName(newName.trim());
    if (safe.isEmpty()) return false;
    for (const auto& b : patchManager_.banks()) {
        if (b.id == bankId && b.kind == suite::BankKind::User && b.folderPath.isDirectory()) {
            const bool ok = b.folderPath.moveFileTo(b.folderPath.getParentDirectory().getChildFile(safe));
            rebuildPatchManagerBanks();
            return ok;
        }
    }
    return false;
}

bool AlesisQs61Processor::duplicateUserPatchBank(const juce::String& bankId) {
    for (const auto& b : patchManager_.banks()) {
        if (b.id == bankId && b.kind == suite::BankKind::User && b.folderPath.isDirectory()) {
            const auto dst = b.folderPath.getParentDirectory().getChildFile(b.folderPath.getFileName() + " Copy");
            const bool ok = b.folderPath.copyDirectoryTo(dst);
            rebuildPatchManagerBanks();
            return ok;
        }
    }
    return false;
}

bool AlesisQs61Processor::deleteUserPatchBank(const juce::String& bankId) {
    if (bankId == "user_default") return false;
    for (const auto& b : patchManager_.banks()) {
        if (b.id == bankId && b.kind == suite::BankKind::User && b.folderPath.isDirectory()) {
            const bool ok = b.folderPath.deleteRecursively();
            rebuildPatchManagerBanks();
            return ok;
        }
    }
    return false;
}

bool AlesisQs61Processor::performUndo() {
    juce::MemoryBlock mb;
    if (!undo_.undo(mb)) return false;
    applyPatchStateBlock(mb);
    return true;
}

bool AlesisQs61Processor::performRedo() {
    juce::MemoryBlock mb;
    if (!undo_.redo(mb)) return false;
    applyPatchStateBlock(mb);
    return true;
}

bool AlesisQs61Processor::canUndo() const { return undo_.canUndo(); }
bool AlesisQs61Processor::canRedo() const { return undo_.canRedo(); }

void AlesisQs61Processor::selectAbSlot(int slot) {
    abSlots_.selectSlot(slot,
                        [this]() { return capturePatchStateBlock(); },
                        [this](const juce::MemoryBlock& mb) { applyPatchStateBlock(mb); });
}

void AlesisQs61Processor::copyActiveAbSlot() {
    abSlots_.copyActiveToOther([this]() { return capturePatchStateBlock(); });
}

juce::File AlesisQs61Processor::renderPreviewWav() {
    const auto dst = juce::File::getSpecialLocation(juce::File::tempDirectory)
                         .getChildFile("OpenAM-QS61-Preview.wav");

    bool romLoaded = false;
    std::vector<uint8_t> romCopy;
    std::vector<uint8_t> sramCopy;
    std::shared_ptr<const std::vector<uint8_t>> sromCopy;
    std::string sf2PathCopy;
    bool sromLe = false;
    float masterVol = 0.85f;
    float sliderA = 0.0f;
    float sliderB = 0.0f;
    float sliderC = 0.0f;
    float sliderD = 0.5f;
    float fxWet = 1.0f;
    {
        std::lock_guard<std::mutex> lock(boardMutex_);
        romLoaded = board_.romLoaded;
        if (romLoaded) {
            romCopy = board_.rom;
            sramCopy = board_.sram;
            sromCopy = cachedSromBytes_;
            sf2PathCopy = sf2FilePath_;
            sromLe = cachedSromLittleEndian_;
            masterVol = board_.panel.masterVolume;
            sliderA = board_.panel.sliderA;
            sliderB = board_.panel.sliderB;
            sliderC = board_.panel.sliderC;
            sliderD = board_.panel.sliderD;
            fxWet = board_.fxAsic.fxWetScale;
        }
    }

    int wavRate = 48000;
    juce::AudioBuffer<float> buf;
    if (romLoaded) {
        auto tmp = std::make_unique<qs61::Qs61Board>();
        tmp->soundRom.setAllowSyncSynthesis(true);
        if (sromCopy && !sromCopy->empty()) {
            tmp->loadSampleRom(sromCopy->data(), sromCopy->size(), sromLe);
        }
        if ((!sromCopy || sromCopy->empty()) && !sf2PathCopy.empty()) {
            const juce::File sf2File(sf2PathCopy);
            if (isValidSoundFontFile(sf2File)) {
                tmp->loadSoundFontFile(sf2File.getFullPathName().toStdString());
            }
        }
        const bool hasSram = (sramCopy.size() == qs61::Qs61Board::kSramSize);
        if (hasSram) {
            std::memcpy(tmp->sram.data(), sramCopy.data(), sramCopy.size());
        }
        tmp->loadRom(romCopy.data(), romCopy.size(), hasSram);
        tmp->setTurboMidi(true);
        tmp->runBootWithNeutralPanel(hasSram ? 600.0 : 1100.0);
        tmp->soundRom.prewarmCorePianoZones();
        tmp->panel.masterVolume = masterVol;
        tmp->panel.sliderA = sliderA;
        tmp->panel.sliderB = sliderB;
        tmp->panel.sliderC = sliderC;
        tmp->panel.sliderD = sliderD;
        tmp->fxAsic.fxWetScale = fxWet;
        tmp->fxAsic.clearAudioState();

        wavRate = std::max(8000, static_cast<int>(std::lround(tmp->nativeSampleRateHz())));
        const int total = wavRate * 2;
        buf.setSize(2, total, false, true, false);
        tmp->noteOnMidi(60, 110, 0);
        tmp->noteOnMidi(64, 105, 0);
        tmp->noteOnMidi(67, 100, 0);
        tmp->renderAudio48k(buf.getWritePointer(0), buf.getWritePointer(1), wavRate);
        tmp->noteOffMidi(60, 0);
        tmp->noteOffMidi(64, 0);
        tmp->noteOffMidi(67, 0);
        tmp->renderAudio48k(buf.getWritePointer(0) + wavRate, buf.getWritePointer(1) + wavRate, wavRate);

        float peak = 0.0f;
        for (int ch = 0; ch < 2; ++ch) {
            float* ptr = buf.getWritePointer(ch);
            for (int i = 0; i < total; ++i) {
                if (!std::isfinite(ptr[i])) ptr[i] = 0.0f;
                peak = std::max(peak, std::fabs(ptr[i]));
            }
        }
        if (peak > 1e-4f) {
            const float gain = std::min(4.0f, 0.89125f / peak); // Normalize to -1 dBFS (max +12 dB boost)
            for (int ch = 0; ch < 2; ++ch) {
                float* ptr = buf.getWritePointer(ch);
                for (int i = 0; i < total; ++i) {
                    ptr[i] = std::clamp(ptr[i] * gain, -0.99f, 0.99f);
                }
            }
        }
    } else {
        const int total = wavRate * 2;
        buf.setSize(2, total, false, true, false);
        static constexpr double kFreqs[4] = { 261.63, 329.63, 392.00, 493.88 };
        for (int i = 0; i < total; ++i) {
            const double t = static_cast<double>(i) / static_cast<double>(wavRate);
            const double env = std::exp(-t * 1.8) * (1.0 - std::exp(-t * 120.0));
            double s = 0.0;
            for (double f : kFreqs) s += 0.16 * std::sin(2.0 * kPi * f * t);
            buf.setSample(0, i, static_cast<float>(s * env));
            buf.setSample(1, i, static_cast<float>(s * env));
        }
    }

    if (dst.existsAsFile()) dst.deleteFile();
    juce::WavAudioFormat wav;
    std::unique_ptr<juce::OutputStream> os = dst.createOutputStream();
    if (!os) return {};
    auto opts = juce::AudioFormatWriterOptions().withSampleRate(wavRate).withNumChannels(2).withBitsPerSample(24);
    if (auto writer = wav.createWriterFor(os, opts)) {
        writer->writeFromAudioSampleBuffer(buf, 0, buf.getNumSamples());
        return dst;
    }
    return {};
}

juce::AudioProcessorEditor* AlesisQs61Processor::createEditor() {
    return new AlesisQs61Editor(*this);
}

juce::AudioProcessor* JUCE_CALLTYPE createPluginFilter() {
    return new AlesisQs61Processor();
}
