#include "SoundFontBank.h"

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <cstring>
#ifdef _WIN32
#include <filesystem>
#endif
#include <fstream>
#include <ios>
#include <limits>
#include <numeric>
#include <utility>

namespace qs61 {

namespace {

constexpr uint64_t kFourCcSize = 4u;
constexpr uint64_t kChunkHeaderSize = 8u;
constexpr uint64_t kRiffHeaderSize = 12u;
constexpr uint64_t kIoChunkBytes = 4u * 1024u * 1024u;
constexpr uint64_t kMaxInamBytes = 4096u;
constexpr uint64_t kInvalidOffset = (std::numeric_limits<uint64_t>::max)();

constexpr size_t kPhdrSize = 38u;
constexpr size_t kInstSize = 22u;
constexpr size_t kShdrSize = 46u;
constexpr size_t kBagSize = 4u;
constexpr size_t kGenSize = 4u;

constexpr size_t kPhdrPresetOffset = 20u;
constexpr size_t kPhdrBankOffset = 22u;
constexpr size_t kPhdrBagNdxOffset = 24u;
constexpr size_t kInstBagNdxOffset = 20u;
constexpr size_t kBagGenNdxOffset = 0u;

constexpr size_t kMaxTotalZones = 1048576u; // guards against multiplicative preset*inst zone bombs
constexpr size_t kMaxVisitedInstBags = 4194304u; // guards against rejected preset*inst bag bombs
constexpr size_t kMaxVisitedInstGens = 16777216u; // guards against preset*inst generator bombs
constexpr size_t kMaxPresetReserve = 2048u;

constexpr uint16_t kGenStartAddrsOffset = 0u;
constexpr uint16_t kGenEndAddrsOffset = 1u;
constexpr uint16_t kGenStartloopAddrsOffset = 2u;
constexpr uint16_t kGenEndloopAddrsOffset = 3u;
constexpr uint16_t kGenStartAddrsCoarseOffset = 4u;
constexpr uint16_t kGenEndAddrsCoarseOffset = 12u;
constexpr uint16_t kGenPan = 17u;
constexpr uint16_t kGenInstrument = 41u;
constexpr uint16_t kGenKeyRange = 43u;
constexpr uint16_t kGenVelRange = 44u;
constexpr uint16_t kGenStartloopAddrsCoarseOffset = 45u;
constexpr uint16_t kGenInitialAttenuation = 48u;
constexpr uint16_t kGenEndloopAddrsCoarseOffset = 50u;
constexpr uint16_t kGenCoarseTune = 51u;
constexpr uint16_t kGenFineTune = 52u;
constexpr uint16_t kGenSampleId = 53u;
constexpr uint16_t kGenSampleModes = 54u;
constexpr uint16_t kGenScaleTuning = 56u;
constexpr uint16_t kGenOverridingRootKey = 58u;

constexpr uint16_t kSampleTypeMono = 0x0001u;
constexpr uint16_t kSampleTypeRight = 0x0002u;
constexpr uint16_t kSampleTypeLeft = 0x0004u;
constexpr uint16_t kSampleTypeRomBit = 0x8000u;

constexpr int64_t kCoarseOffsetScale = 32768;
constexpr uint32_t kDefaultSampleRate = 44100u;
constexpr uint8_t kDefaultRootKey = 60u;
constexpr int16_t kDefaultScaleTuning = 100;
constexpr float kInvInt16Scale = 1.0f / 32768.0f;

using PresetMap = std::unordered_map<uint32_t, std::vector<Sf2Zone>>;

struct ChunkSlice {
    uint64_t offset = 0u;
    uint64_t size = 0u;
    bool present = false;
};

struct PdtaSlices {
    ChunkSlice phdr{};
    ChunkSlice pbag{};
    ChunkSlice pgen{};
    ChunkSlice inst{};
    ChunkSlice ibag{};
    ChunkSlice igen{};
    ChunkSlice shdr{};
};

struct RiffDirectory {
    ChunkSlice inam{};
    ChunkSlice smpl{};
    PdtaSlices pdta{};
};

struct PdtaBuffers {
    std::vector<uint8_t> phdr;
    std::vector<uint8_t> pbag;
    std::vector<uint8_t> pgen;
    std::vector<uint8_t> inst;
    std::vector<uint8_t> ibag;
    std::vector<uint8_t> igen;
    std::vector<uint8_t> shdr;
};

struct IndexRange {
    size_t begin = 0u;
    size_t end = 0u;
};

struct Range8 {
    uint8_t lo = 0u;
    uint8_t hi = 127u;
};

struct SharedGens {
    Range8 keyRange{};
    Range8 velRange{};
    int16_t coarseTune = 0;
    int16_t fineTune = 0;
    int16_t scaleTuning = 0; // relative offset at preset level; initialized to 100 at instrument level
    int16_t attenuationCb = 0;
    int16_t pan = 0;
};

struct PresetGenState {
    SharedGens common{};
    uint16_t instrument = 0u;
    bool hasInstrument = false;
};

struct InstGenState {
    SharedGens common{};
    int16_t startAddrsOffset = 0;
    int16_t endAddrsOffset = 0;
    int16_t startloopAddrsOffset = 0;
    int16_t endloopAddrsOffset = 0;
    int16_t startAddrsCoarseOffset = 0;
    int16_t endAddrsCoarseOffset = 0;
    int16_t startloopAddrsCoarseOffset = 0;
    int16_t endloopAddrsCoarseOffset = 0;
    int16_t overridingRootKey = -1;
    uint16_t sampleId = 0u;
    uint8_t sampleModes = 0u;
    bool hasSample = false;
};

struct SampleHeader {
    uint32_t start = 0u;
    uint32_t end = 0u;
    uint32_t loopStart = 0u;
    uint32_t loopEnd = 0u;
    uint32_t sampleRate = kDefaultSampleRate;
    uint8_t originalPitch = kDefaultRootKey;
    int8_t pitchCorrection = 0;
    uint16_t sampleType = 0u;
};

class ByteSource {
public:
    virtual ~ByteSource() = default;
    virtual uint64_t size() const noexcept = 0;
    virtual bool readAt(uint64_t offset, void* dst, uint64_t count) = 0;
};

class MemorySource final : public ByteSource {
public:
    MemorySource(const uint8_t* data, size_t len) noexcept
        : data_(data), size_(static_cast<uint64_t>(len)) {}

    uint64_t size() const noexcept override { return size_; }

    bool readAt(uint64_t offset, void* dst, uint64_t count) override {
        if (offset > size_ || count > size_ - offset) {
            return false;
        }
        if (count == 0u) {
            return true;
        }
        std::memcpy(dst, data_ + static_cast<size_t>(offset), static_cast<size_t>(count));
        return true;
    }

private:
    const uint8_t* data_;
    uint64_t size_;
};

class FileSource final : public ByteSource {
public:
    FileSource(std::ifstream& stream, uint64_t fileSize, uint64_t initialPos) noexcept
        : stream_(stream), size_(fileSize), pos_(initialPos) {}

    uint64_t size() const noexcept override { return size_; }

    bool readAt(uint64_t offset, void* dst, uint64_t count) override {
        if (offset > size_ || count > size_ - offset) {
            return false;
        }
        if (count == 0u) {
            return true;
        }
        if (!seekTo(offset)) {
            return false;
        }
        char* out = static_cast<char*>(dst);
        uint64_t remaining = count;
        while (remaining > 0u) {
            const uint64_t chunk = (std::min)(remaining, kIoChunkBytes);
            const std::streamsize toRead = static_cast<std::streamsize>(chunk);
            stream_.read(out, toRead);
            if (!stream_ || stream_.gcount() != toRead) {
                pos_ = kInvalidOffset;
                return false;
            }
            out += static_cast<size_t>(chunk);
            pos_ += chunk;
            remaining -= chunk;
        }
        return true;
    }

private:
    bool seekTo(uint64_t offset) {
        if (offset == pos_) {
            return true;
        }
        const uint64_t maxOff = static_cast<uint64_t>((std::numeric_limits<std::streamoff>::max)());
        if (offset > maxOff) {
            return false;
        }
        stream_.seekg(static_cast<std::streamoff>(offset), std::ios::beg);
        if (!stream_) {
            pos_ = kInvalidOffset;
            return false;
        }
        pos_ = offset;
        return true;
    }

    std::ifstream& stream_;
    uint64_t size_;
    uint64_t pos_;
};

constexpr uint32_t makePresetKey(uint16_t bank, uint16_t program) noexcept {
    return (static_cast<uint32_t>(bank) << 16) | static_cast<uint32_t>(program);
}

bool equalsFourCc(const uint8_t* id, const char (&tag)[5]) noexcept {
    return std::memcmp(id, tag, 4u) == 0;
}

uint16_t readU16Le(const uint8_t* p) noexcept {
    return static_cast<uint16_t>(static_cast<uint16_t>(p[0]) | (static_cast<uint16_t>(p[1]) << 8));
}

int16_t readS16Le(const uint8_t* p) noexcept {
    const uint16_t raw = readU16Le(p);
    int16_t value = 0;
    std::memcpy(&value, &raw, sizeof(value));
    return value;
}

int8_t readS8(uint8_t raw) noexcept {
    int8_t value = 0;
    std::memcpy(&value, &raw, sizeof(value));
    return value;
}

uint32_t readU32Le(const uint8_t* p) noexcept {
    return static_cast<uint32_t>(p[0])
         | (static_cast<uint32_t>(p[1]) << 8)
         | (static_cast<uint32_t>(p[2]) << 16)
         | (static_cast<uint32_t>(p[3]) << 24);
}

bool isLittleEndianHost() noexcept {
    const uint16_t probe = 0x0001u;
    uint8_t firstByte = 0u;
    std::memcpy(&firstByte, &probe, sizeof(firstByte));
    return firstByte == 1u;
}

void byteSwapSamples(std::vector<int16_t>& samples) noexcept {
    for (int16_t& sample : samples) {
        uint16_t raw = 0u;
        std::memcpy(&raw, &sample, sizeof(raw));
        raw = static_cast<uint16_t>((raw >> 8) | (raw << 8));
        std::memcpy(&sample, &raw, sizeof(sample));
    }
}

template <typename Callback>
bool forEachChunk(ByteSource& source, uint64_t start, uint64_t end, Callback&& onChunk) {
    uint64_t offset = start;
    while (offset < end) {
        if (end - offset < kChunkHeaderSize) {
            return false;
        }
        uint8_t header[kChunkHeaderSize]{};
        if (!source.readAt(offset, header, kChunkHeaderSize)) {
            return false;
        }
        const uint64_t payloadOffset = offset + kChunkHeaderSize;
        const uint64_t chunkSize = static_cast<uint64_t>(readU32Le(header + 4));
        if (chunkSize > end - payloadOffset) {
            return false;
        }
        if (!onChunk(header, ChunkSlice{ payloadOffset, chunkSize, true })) {
            return false;
        }
        const uint64_t payloadEnd = payloadOffset + chunkSize;
        const uint64_t pad = ((chunkSize & 1u) != 0u && payloadEnd < end) ? 1u : 0u;
        offset = payloadEnd + pad;
    }
    return true;
}

bool assignUniqueSlice(ChunkSlice& slot, const ChunkSlice& incoming) noexcept {
    if (slot.present) {
        return false;
    }
    slot = incoming;
    return true;
}

bool scanInfoList(ByteSource& source, uint64_t start, uint64_t end, ChunkSlice& inam) {
    return forEachChunk(source, start, end, [&inam](const uint8_t* id, const ChunkSlice& slice) {
        if (equalsFourCc(id, "INAM") && !inam.present) {
            inam = slice;
        }
        return true;
    });
}

bool scanSdtaList(ByteSource& source, uint64_t start, uint64_t end, ChunkSlice& smpl) {
    return forEachChunk(source, start, end, [&smpl](const uint8_t* id, const ChunkSlice& slice) {
        if (!equalsFourCc(id, "smpl")) {
            return true;
        }
        if ((slice.size & 1u) != 0u) {
            return false;
        }
        return assignUniqueSlice(smpl, slice);
    });
}

bool scanPdtaList(ByteSource& source, uint64_t start, uint64_t end, PdtaSlices& pdta) {
    return forEachChunk(source, start, end, [&pdta](const uint8_t* id, const ChunkSlice& slice) {
        if (equalsFourCc(id, "phdr")) return assignUniqueSlice(pdta.phdr, slice);
        if (equalsFourCc(id, "pbag")) return assignUniqueSlice(pdta.pbag, slice);
        if (equalsFourCc(id, "pgen")) return assignUniqueSlice(pdta.pgen, slice);
        if (equalsFourCc(id, "inst")) return assignUniqueSlice(pdta.inst, slice);
        if (equalsFourCc(id, "ibag")) return assignUniqueSlice(pdta.ibag, slice);
        if (equalsFourCc(id, "igen")) return assignUniqueSlice(pdta.igen, slice);
        if (equalsFourCc(id, "shdr")) return assignUniqueSlice(pdta.shdr, slice);
        return true;
    });
}

bool scanListChunk(ByteSource& source, const ChunkSlice& slice, RiffDirectory& dir) {
    if (slice.size < kFourCcSize) {
        return false;
    }
    uint8_t listType[kFourCcSize]{};
    if (!source.readAt(slice.offset, listType, kFourCcSize)) {
        return false;
    }
    const uint64_t bodyStart = slice.offset + kFourCcSize;
    const uint64_t bodyEnd = slice.offset + slice.size;
    if (equalsFourCc(listType, "INFO")) return scanInfoList(source, bodyStart, bodyEnd, dir.inam);
    if (equalsFourCc(listType, "sdta")) return scanSdtaList(source, bodyStart, bodyEnd, dir.smpl);
    if (equalsFourCc(listType, "pdta")) return scanPdtaList(source, bodyStart, bodyEnd, dir.pdta);
    return true;
}

bool isValidTableSlice(const ChunkSlice& slice, size_t recordSize) noexcept {
    const uint64_t stride = static_cast<uint64_t>(recordSize);
    return slice.present && slice.size >= stride && (slice.size % stride) == 0u;
}

bool validatePdtaSizes(const PdtaSlices& pdta) noexcept {
    return isValidTableSlice(pdta.phdr, kPhdrSize)
        && isValidTableSlice(pdta.pbag, kBagSize)
        && isValidTableSlice(pdta.pgen, kGenSize)
        && isValidTableSlice(pdta.inst, kInstSize)
        && isValidTableSlice(pdta.ibag, kBagSize)
        && isValidTableSlice(pdta.igen, kGenSize)
        && isValidTableSlice(pdta.shdr, kShdrSize);
}

bool scanRiff(ByteSource& source, RiffDirectory& dir) {
    const uint64_t totalSize = source.size();
    if (totalSize < kRiffHeaderSize) {
        return false;
    }
    uint8_t header[kRiffHeaderSize]{};
    if (!source.readAt(0u, header, kRiffHeaderSize)) {
        return false;
    }
    if (!equalsFourCc(header, "RIFF") || !equalsFourCc(header + 8, "sfbk")) {
        return false;
    }
    const uint64_t riffSize = static_cast<uint64_t>(readU32Le(header + 4));
    if (riffSize < kFourCcSize || riffSize > totalSize - kChunkHeaderSize) {
        return false;
    }
    const uint64_t riffEnd = kChunkHeaderSize + riffSize;
    const bool scanned = forEachChunk(source, kRiffHeaderSize, riffEnd,
        [&source, &dir](const uint8_t* id, const ChunkSlice& slice) {
            if (!equalsFourCc(id, "LIST")) {
                return true;
            }
            return scanListChunk(source, slice, dir);
        });
    return scanned && dir.smpl.present && validatePdtaSizes(dir.pdta);
}

bool readChunkBytes(ByteSource& source, const ChunkSlice& slice, std::vector<uint8_t>& out) {
    if (slice.size > static_cast<uint64_t>(out.max_size())) {
        return false;
    }
    out.resize(static_cast<size_t>(slice.size));
    if (slice.size == 0u) {
        return true;
    }
    return source.readAt(slice.offset, out.data(), slice.size);
}

bool readBankName(ByteSource& source, const ChunkSlice& inam, std::string& outName) {
    outName.clear();
    if (!inam.present || inam.size == 0u) {
        return true;
    }
    const size_t len = static_cast<size_t>((std::min)(inam.size, kMaxInamBytes));
    std::vector<char> raw(len);
    if (!source.readAt(inam.offset, raw.data(), static_cast<uint64_t>(len))) {
        return false;
    }
    const void* nul = std::memchr(raw.data(), '\0', len);
    const size_t strLen = (nul != nullptr)
        ? static_cast<size_t>(static_cast<const char*>(nul) - raw.data())
        : len;
    outName.assign(raw.data(), strLen);
    return true;
}

bool isMonotonicU16(const std::vector<uint8_t>& table, size_t stride, size_t fieldOffset) noexcept {
    const size_t count = table.size() / stride;
    uint16_t prev = 0u;
    for (size_t i = 0u; i < count; ++i) {
        const uint16_t cur = readU16Le(table.data() + i * stride + fieldOffset);
        if (cur < prev) {
            return false;
        }
        prev = cur;
    }
    return true;
}

bool validatePdtaMonotonicity(const PdtaBuffers& pdta) noexcept {
    return isMonotonicU16(pdta.phdr, kPhdrSize, kPhdrBagNdxOffset)
        && isMonotonicU16(pdta.inst, kInstSize, kInstBagNdxOffset)
        && isMonotonicU16(pdta.pbag, kBagSize, kBagGenNdxOffset)
        && isMonotonicU16(pdta.ibag, kBagSize, kBagGenNdxOffset);
}

IndexRange readClampedRange(const std::vector<uint8_t>& table,
                            size_t index,
                            size_t stride,
                            size_t fieldOffset,
                            size_t maxEnd) noexcept {
    const size_t rawBegin = static_cast<size_t>(readU16Le(table.data() + index * stride + fieldOffset));
    const size_t rawEnd = static_cast<size_t>(readU16Le(table.data() + (index + 1u) * stride + fieldOffset));
    return { (std::min)(rawBegin, maxEnd), (std::min)(rawEnd, maxEnd) };
}

void applySharedGen(uint16_t oper, const uint8_t* amount, SharedGens& out) noexcept {
    switch (oper) {
        case kGenPan:
            out.pan = readS16Le(amount);
            return;
        case kGenKeyRange:
            out.keyRange = { amount[0], amount[1] };
            return;
        case kGenVelRange:
            out.velRange = { amount[0], amount[1] };
            return;
        case kGenInitialAttenuation:
            out.attenuationCb = readS16Le(amount);
            return;
        case kGenCoarseTune:
            out.coarseTune = readS16Le(amount);
            return;
        case kGenFineTune:
            out.fineTune = readS16Le(amount);
            return;
        case kGenScaleTuning:
            out.scaleTuning = readS16Le(amount);
            return;
        default:
            return;
    }
}

bool applyPresetGen(const uint8_t* rec, PresetGenState& out) noexcept {
    const uint16_t oper = readU16Le(rec);
    const uint8_t* amount = rec + 2;
    if (oper == kGenInstrument) {
        out.instrument = readU16Le(amount);
        out.hasInstrument = true;
        return true;
    }
    applySharedGen(oper, amount, out.common);
    return false;
}

bool applyInstGen(const uint8_t* rec, InstGenState& out) noexcept {
    const uint16_t oper = readU16Le(rec);
    const uint8_t* amount = rec + 2;
    switch (oper) {
        case kGenSampleId:
            out.sampleId = readU16Le(amount);
            out.hasSample = true;
            return true;
        case kGenStartAddrsOffset:
            out.startAddrsOffset = readS16Le(amount);
            return false;
        case kGenEndAddrsOffset:
            out.endAddrsOffset = readS16Le(amount);
            return false;
        case kGenStartloopAddrsOffset:
            out.startloopAddrsOffset = readS16Le(amount);
            return false;
        case kGenEndloopAddrsOffset:
            out.endloopAddrsOffset = readS16Le(amount);
            return false;
        case kGenStartAddrsCoarseOffset:
            out.startAddrsCoarseOffset = readS16Le(amount);
            return false;
        case kGenEndAddrsCoarseOffset:
            out.endAddrsCoarseOffset = readS16Le(amount);
            return false;
        case kGenStartloopAddrsCoarseOffset:
            out.startloopAddrsCoarseOffset = readS16Le(amount);
            return false;
        case kGenEndloopAddrsCoarseOffset:
            out.endloopAddrsCoarseOffset = readS16Le(amount);
            return false;
        case kGenOverridingRootKey:
            out.overridingRootKey = readS16Le(amount);
            return false;
        case kGenSampleModes: {
            const uint8_t mode = static_cast<uint8_t>(readU16Le(amount) & 0x03u);
            out.sampleModes = (mode == 2u) ? 0u : mode;
            return false;
        }
        default:
            applySharedGen(oper, amount, out.common);
            return false;
    }
}

PresetGenState readPresetZone(const std::vector<uint8_t>& pgen,
                              IndexRange gens,
                              const PresetGenState& global) noexcept {
    PresetGenState state = global;
    state.hasInstrument = false;
    for (size_t i = gens.begin; i < gens.end; ++i) {
        if (applyPresetGen(pgen.data() + i * kGenSize, state)) {
            break;
        }
    }
    return state;
}

InstGenState defaultInstGenState() noexcept {
    InstGenState state{};
    state.common.scaleTuning = kDefaultScaleTuning;
    return state;
}

InstGenState readInstZone(const std::vector<uint8_t>& igen,
                          IndexRange gens,
                          const InstGenState& global) noexcept {
    InstGenState state = global;
    state.hasSample = false;
    for (size_t i = gens.begin; i < gens.end; ++i) {
        if (applyInstGen(igen.data() + i * kGenSize, state)) {
            break;
        }
    }
    return state;
}

SampleHeader readSampleHeader(const uint8_t* rec) noexcept {
    SampleHeader sample{};
    sample.start = readU32Le(rec + 20);
    sample.end = readU32Le(rec + 24);
    sample.loopStart = readU32Le(rec + 28);
    sample.loopEnd = readU32Le(rec + 32);
    sample.sampleRate = readU32Le(rec + 36);
    sample.originalPitch = rec[40];
    sample.pitchCorrection = readS8(rec[41]);
    sample.sampleType = readU16Le(rec + 44);
    return sample;
}

bool intersectRanges(Range8 a, Range8 b, Range8& out) noexcept {
    const uint8_t lo = (std::max)(a.lo, b.lo);
    const uint8_t hi = (std::min)((std::min)(a.hi, b.hi), static_cast<uint8_t>(127u));
    if (lo > hi) {
        return false;
    }
    out = { lo, hi };
    return true;
}

uint8_t resolveRootKey(int16_t overridingRootKey, uint8_t originalPitch) noexcept {
    if (overridingRootKey >= 0 && overridingRootKey <= 127) {
        return static_cast<uint8_t>(overridingRootKey);
    }
    if (originalPitch <= 127u) {
        return originalPitch;
    }
    return kDefaultRootKey;
}

int16_t clampToI16(int32_t value, int32_t lo, int32_t hi) noexcept {
    return static_cast<int16_t>(std::clamp(value, lo, hi));
}

int64_t combineSampleOffset(uint32_t base, int16_t fine, int16_t coarse) noexcept {
    return static_cast<int64_t>(base)
         + static_cast<int64_t>(fine)
         + static_cast<int64_t>(coarse) * kCoarseOffsetScale;
}

bool buildZone(const PresetGenState& preset,
               const InstGenState& inst,
               const SampleHeader& sample,
               uint32_t sampleCount,
               Sf2Zone& out) noexcept {
    if ((sample.sampleType & kSampleTypeRomBit) != 0u) {
        return false;
    }
    Range8 keyRange{};
    Range8 velRange{};
    if (!intersectRanges(preset.common.keyRange, inst.common.keyRange, keyRange)) {
        return false;
    }
    if (!intersectRanges(preset.common.velRange, inst.common.velRange, velRange)) {
        return false;
    }

    const int64_t start = combineSampleOffset(sample.start, inst.startAddrsOffset, inst.startAddrsCoarseOffset);
    const int64_t end = combineSampleOffset(sample.end, inst.endAddrsOffset, inst.endAddrsCoarseOffset);
    if (start < 0 || end <= start || end > static_cast<int64_t>(sampleCount)) {
        return false;
    }

    const int64_t rawLoopStart = combineSampleOffset(
        sample.loopStart, inst.startloopAddrsOffset, inst.startloopAddrsCoarseOffset);
    const int64_t rawLoopEnd = combineSampleOffset(
        sample.loopEnd, inst.endloopAddrsOffset, inst.endloopAddrsCoarseOffset);
    const bool loopValid = rawLoopStart >= start && rawLoopStart < rawLoopEnd && rawLoopEnd <= end;

    out.keyLo = keyRange.lo;
    out.keyHi = keyRange.hi;
    out.velLo = velRange.lo;
    out.velHi = velRange.hi;
    out.rootKey = resolveRootKey(inst.overridingRootKey, sample.originalPitch);
    out.coarseTune = clampToI16(
        static_cast<int32_t>(preset.common.coarseTune) + static_cast<int32_t>(inst.common.coarseTune),
        -120, 120);
    out.fineTuneCents = clampToI16(
        static_cast<int32_t>(preset.common.fineTune)
            + static_cast<int32_t>(inst.common.fineTune)
            + static_cast<int32_t>(sample.pitchCorrection),
        -1200, 1200);
    out.sampleRate = (sample.sampleRate == 0u) ? kDefaultSampleRate : sample.sampleRate;
    out.start = static_cast<uint32_t>(start);
    out.end = static_cast<uint32_t>(end);
    out.loopStart = loopValid ? static_cast<uint32_t>(rawLoopStart) : out.start;
    out.loopEnd = loopValid ? static_cast<uint32_t>(rawLoopEnd) : out.end;
    out.sampleModes = loopValid ? inst.sampleModes : 0u;
    out.sampleType = sample.sampleType;
    out.attenuationCb = clampToI16(
        static_cast<int32_t>(preset.common.attenuationCb) + static_cast<int32_t>(inst.common.attenuationCb),
        0, 1440);
    out.pan = clampToI16(
        static_cast<int32_t>(preset.common.pan) + static_cast<int32_t>(inst.common.pan),
        -500, 500);
    out.scaleTuning = clampToI16(
        static_cast<int32_t>(preset.common.scaleTuning) + static_cast<int32_t>(inst.common.scaleTuning),
        0, 1200);
    return true;
}

bool appendInstrumentZones(const PdtaBuffers& pdta,
                           const PresetGenState& preset,
                           uint32_t sampleCount,
                           size_t& totalZones,
                           size_t& visitedBags,
                           size_t& visitedGens,
                           std::vector<Sf2Zone>& outZones) {
    const size_t usableInsts = (pdta.inst.size() / kInstSize) - 1u; // exclude EOI sentinel
    const size_t instIdx = static_cast<size_t>(preset.instrument);
    if (instIdx >= usableInsts) {
        return true;
    }
    const size_t usableSamples = (pdta.shdr.size() / kShdrSize) - 1u; // exclude EOS sentinel
    const size_t maxInstBag = (pdta.ibag.size() / kBagSize) - 1u;
    const size_t igenCount = pdta.igen.size() / kGenSize;
    const IndexRange bags = readClampedRange(pdta.inst, instIdx, kInstSize, kInstBagNdxOffset, maxInstBag);

    InstGenState global = defaultInstGenState();
    for (size_t b = bags.begin; b < bags.end; ++b) {
        if (visitedBags >= kMaxVisitedInstBags) {
            return false;
        }
        ++visitedBags;
        const IndexRange gens = readClampedRange(pdta.ibag, b, kBagSize, kBagGenNdxOffset, igenCount);
        const size_t genSpan = gens.end - gens.begin;
        if (genSpan > kMaxVisitedInstGens - visitedGens) {
            return false;
        }
        visitedGens += genSpan;
        const InstGenState inst = readInstZone(pdta.igen, gens, global);
        if (!inst.hasSample) {
            if (b == bags.begin) {
                global = inst;
            }
            continue;
        }
        const size_t sampleIdx = static_cast<size_t>(inst.sampleId);
        if (sampleIdx >= usableSamples) {
            continue;
        }
        const SampleHeader sample = readSampleHeader(pdta.shdr.data() + sampleIdx * kShdrSize);
        Sf2Zone zone{};
        if (!buildZone(preset, inst, sample, sampleCount, zone)) {
            continue;
        }
        if (totalZones >= kMaxTotalZones) {
            return false;
        }
        outZones.push_back(zone);
        ++totalZones;
    }
    return true;
}

bool resolvePresets(const PdtaBuffers& pdta, uint32_t sampleCount, PresetMap& outPresets) {
    const size_t usablePresets = (pdta.phdr.size() / kPhdrSize) - 1u; // exclude EOP sentinel
    const size_t maxPresetBag = (pdta.pbag.size() / kBagSize) - 1u;
    const size_t pgenCount = pdta.pgen.size() / kGenSize;
    outPresets.reserve((std::min)(usablePresets, kMaxPresetReserve));

    size_t totalZones = 0u;
    size_t visitedBags = 0u;
    size_t visitedGens = 0u;
    for (size_t p = 0u; p < usablePresets; ++p) {
        const uint8_t* rec = pdta.phdr.data() + p * kPhdrSize;
        const uint16_t program = readU16Le(rec + kPhdrPresetOffset);
        const uint16_t bank = readU16Le(rec + kPhdrBankOffset);
        const uint32_t key = makePresetKey(bank, program);
        if (outPresets.find(key) != outPresets.end()) {
            continue;
        }

        const IndexRange bags = readClampedRange(pdta.phdr, p, kPhdrSize, kPhdrBagNdxOffset, maxPresetBag);
        PresetGenState global{};
        std::vector<Sf2Zone> zones;
        for (size_t b = bags.begin; b < bags.end; ++b) {
            const IndexRange gens = readClampedRange(pdta.pbag, b, kBagSize, kBagGenNdxOffset, pgenCount);
            const PresetGenState preset = readPresetZone(pdta.pgen, gens, global);
            if (!preset.hasInstrument) {
                if (b == bags.begin) {
                    global = preset;
                }
                continue;
            }
            if (!appendInstrumentZones(pdta, preset, sampleCount, totalZones, visitedBags, visitedGens, zones)) {
                return false;
            }
        }
        if (!zones.empty()) {
            outPresets.emplace(key, std::move(zones));
        }
    }
    return true;
}

bool readAndResolvePdta(ByteSource& source,
                        const PdtaSlices& slices,
                        uint32_t sampleCount,
                        PresetMap& outPresets) {
    PdtaBuffers pdta{};
    const bool loaded = readChunkBytes(source, slices.phdr, pdta.phdr)
                     && readChunkBytes(source, slices.pbag, pdta.pbag)
                     && readChunkBytes(source, slices.pgen, pdta.pgen)
                     && readChunkBytes(source, slices.inst, pdta.inst)
                     && readChunkBytes(source, slices.ibag, pdta.ibag)
                     && readChunkBytes(source, slices.igen, pdta.igen)
                     && readChunkBytes(source, slices.shdr, pdta.shdr);
    if (!loaded || !validatePdtaMonotonicity(pdta)) {
        return false;
    }
    return resolvePresets(pdta, sampleCount, outPresets);
}

bool loadSmpl(ByteSource& source, const ChunkSlice& smpl, std::vector<int16_t>& outSamples) {
    const uint64_t count64 = smpl.size / 2u;
    if (count64 == 0u) {
        return true;
    }
    if (count64 > static_cast<uint64_t>(outSamples.max_size())) {
        return false;
    }
    outSamples.resize(static_cast<size_t>(count64));
    if (!source.readAt(smpl.offset, outSamples.data(), smpl.size)) {
        return false;
    }
    if (!isLittleEndianHost()) {
        byteSwapSamples(outSamples);
    }
    return true;
}

bool loadBankFromSource(ByteSource& source,
                        std::string& outName,
                        std::vector<int16_t>& outSamples,
                        PresetMap& outPresets) {
    RiffDirectory dir{};
    if (!scanRiff(source, dir)) {
        return false;
    }
    if (!readBankName(source, dir.inam, outName)) {
        return false;
    }
    const uint32_t sampleCount = static_cast<uint32_t>(dir.smpl.size / 2u);
    // Resolve and discard raw pdta buffers before allocating the (potentially large) smpl array.
    if (!readAndResolvePdta(source, dir.pdta, sampleCount, outPresets)) {
        return false;
    }
    if (!loadSmpl(source, dir.smpl, outSamples)) {
        return false;
    }

    // FluidR3's guitar harmonics sound two octaves above the key
    const auto harmonics = outPresets.find(makePresetKey(0u, 31u));
    if (outName == "Fluid R3 GM" && harmonics != outPresets.end()) {
        for (Sf2Zone& z : harmonics->second) z.coarseTune = static_cast<int16_t>(z.coarseTune - 24);
    }

    // Sound ROM waves are level: each preset's loudest zone peaks at kNormalizedPeak, and the rest within 6 dB of it
    std::unordered_map<uint64_t, float> samplePeaks;
    for (auto& preset : outPresets) {
        float loudest = 0.0f;
        for (Sf2Zone& z : preset.second) {
            float& peak = samplePeaks[(static_cast<uint64_t>(z.start) << 32) | z.end];
            if (peak == 0.0f) {
                const int largest = std::accumulate(outSamples.begin() + z.start, outSamples.begin() + z.end, 0,
                                                    [](int a, int x) { return std::max(a, std::abs(x)); });
                peak = std::max(static_cast<float>(largest) * kInvInt16Scale, 0.01f);
            }
            z.peak = peak;
            // FluidSynth and EMU8k convention: 0.4 * 0.1 dB per centibel
            z.gain = std::pow(10.0f, static_cast<float>(z.attenuationCb) / -500.0f);
            loudest = std::max(loudest, z.gain * z.peak);
        }
        for (Sf2Zone& z : preset.second) {
            z.gain = std::max(z.gain / loudest, 0.5f / z.peak) * kNormalizedPeak;
        }
    }
    return true;
}

} // namespace

bool SoundFontBank::loadFromMemory(const uint8_t* data, size_t len) {
    unload();
    if (data == nullptr || len < static_cast<size_t>(kRiffHeaderSize)) {
        return false;
    }
    try {
        MemorySource source(data, len);
        if (!loadBankFromSource(source, bankName_, samples_, presets_)) {
            unload();
            return false;
        }
        loaded_ = true;
        return true;
    } catch (...) {
        unload();
        return false;
    }
}

bool SoundFontBank::loadFromFile(const std::string& path) {
    unload();
    try {
#ifdef _WIN32
        std::ifstream file(std::filesystem::u8path(path), std::ios::binary | std::ios::ate);
#else
        std::ifstream file(path, std::ios::binary | std::ios::ate);
#endif
        if (!file.is_open()) {
            return false;
        }
        const std::streampos endPos = file.tellg();
        if (!file || endPos == static_cast<std::streampos>(-1)) {
            return false;
        }
        const std::streamoff endOff = static_cast<std::streamoff>(endPos);
        if (endOff < static_cast<std::streamoff>(kRiffHeaderSize)) {
            return false;
        }
        const uint64_t fileSize = static_cast<uint64_t>(endOff);
        FileSource source(file, fileSize, fileSize);
        if (!loadBankFromSource(source, bankName_, samples_, presets_)) {
            unload();
            return false;
        }
        loaded_ = true;
        return true;
    } catch (...) {
        unload();
        return false;
    }
}

void SoundFontBank::unload() {
    loaded_ = false;
    std::string().swap(bankName_);
    std::vector<int16_t>().swap(samples_);
    presets_.clear();
}

bool SoundFontBank::isLoaded() const noexcept {
    return loaded_;
}

const std::string& SoundFontBank::bankName() const noexcept {
    return bankName_;
}

size_t SoundFontBank::sampleCount() const noexcept {
    return samples_.size();
}

size_t SoundFontBank::presetCount() const noexcept {
    return presets_.size();
}

const std::vector<Sf2Zone>* SoundFontBank::findPresetZones(uint16_t bank,
                                                           uint16_t program,
                                                           bool fallbackBank0) const {
    if (!loaded_) {
        return nullptr;
    }
    const auto it = presets_.find(makePresetKey(bank, program));
    if (it != presets_.end()) {
        return &it->second;
    }
    if (!fallbackBank0 || bank == 0u) {
        return nullptr;
    }
    const auto fallback = presets_.find(makePresetKey(0u, program));
    if (fallback != presets_.end()) {
        return &fallback->second;
    }
    return nullptr;
}

std::vector<Sf2Zone> SoundFontBank::selectZones(uint16_t bank,
                                                uint16_t program,
                                                bool stereoRight) const {
    const std::vector<Sf2Zone>* zones = findPresetZones(bank, program, true);
    if (zones == nullptr) {
        return {};
    }
    const uint16_t wantedMask = stereoRight
        ? static_cast<uint16_t>(kSampleTypeMono | kSampleTypeRight)
        : static_cast<uint16_t>(kSampleTypeMono | kSampleTypeLeft);
    std::vector<Sf2Zone> selected;
    selected.reserve(zones->size());
    for (const Sf2Zone& zone : *zones) {
        if ((zone.sampleType & wantedMask) != 0u) {
            selected.push_back(zone);
        }
    }
    return selected;
}

const int16_t* SoundFontBank::sampleData() const noexcept {
    return samples_.empty() ? nullptr : samples_.data();
}

float SoundFontBank::readSample(uint32_t idx) const noexcept {
    const size_t pos = static_cast<size_t>(idx);
    if (pos >= samples_.size()) {
        return 0.0f;
    }
    return static_cast<float>(samples_[pos]) * kInvInt16Scale;
}

} // namespace qs61
