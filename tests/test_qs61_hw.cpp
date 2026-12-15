#define _CRT_SECURE_NO_WARNINGS
#include "emu/Qs61Board.h"
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

namespace {

int gFailures = 0;

#define EXPECT_EQ(actual, expected) do { \
    auto _a = (actual); \
    auto _e = (expected); \
    if (_a != _e) { \
        std::printf("FAIL %s:%d: %s == 0x%llX (expected 0x%llX)\n", \
            __FILE__, __LINE__, #actual, \
            static_cast<unsigned long long>(_a), static_cast<unsigned long long>(_e)); \
        ++gFailures; \
    } \
} while (0)

#define EXPECT_TRUE(cond) do { \
    if (!(cond)) { \
        std::printf("FAIL %s:%d: expected true: %s\n", __FILE__, __LINE__, #cond); \
        ++gFailures; \
    } \
} while (0)

std::vector<uint8_t> readFileBytes(const std::filesystem::path& p) {
    std::ifstream ifs(p, std::ios::binary);
    if (!ifs) return {};
    ifs.seekg(0, std::ios::end);
    const auto sz = ifs.tellg();
    if (sz <= 0) return {};
    ifs.seekg(0, std::ios::beg);
    std::vector<uint8_t> buf(static_cast<size_t>(sz));
    ifs.read(reinterpret_cast<char*>(buf.data()), sz);
    return buf;
}

std::vector<uint8_t> readZipFirstBinViaTar(const std::filesystem::path& zipPath) {
    // Use standard OS tar (built into Windows 10/11, macOS, Linux) to extract .bin from zip to stdout
#ifdef _WIN32
    std::string cmd = "tar -xOf \"" + zipPath.string() + "\" Alesis_QS6.1_v1.01_1C56.bin";
    FILE* pipe = _popen(cmd.c_str(), "rb");
#else
    std::string cmd = "unzip -p \"" + zipPath.string() + "\" Alesis_QS6.1_v1.01_1C56.bin";
    FILE* pipe = popen(cmd.c_str(), "r");
#endif
    if (!pipe) return {};
    std::vector<uint8_t> out;
    uint8_t chunk[8192];
    size_t n = 0;
    while ((n = std::fread(chunk, 1, sizeof(chunk), pipe)) > 0) {
        out.insert(out.end(), chunk, chunk + n);
    }
#ifdef _WIN32
    _pclose(pipe);
#else
    pclose(pipe);
#endif
    return out;
}

std::vector<uint8_t> tryLoadLocalRom() {
    namespace fs = std::filesystem;
    std::vector<fs::path> candidates;
    if (const char* env = std::getenv("QS61_ROM_PATH"); env && *env) {
        candidates.emplace_back(env);
    }
    const char* home = std::getenv("USERPROFILE");
    if (!home) home = std::getenv("HOME");
    if (home) {
        fs::path dl = fs::path(home) / "Downloads";
        candidates.push_back(dl / "Alesis_QS6.1_v1.01_1C56.bin");
        candidates.push_back(dl / "Alesis_QS6.1_v1.01_1C56.zip");
    }

    for (const auto& p : candidates) {
        if (!fs::exists(p)) continue;
        std::string ext = p.extension().string();
        for (char& c : ext) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
        if (ext == ".zip") {
            auto bytes = readZipFirstBinViaTar(p);
            if (bytes.size() >= 0x40000) return bytes;
        } else {
            auto bytes = readFileBytes(p);
            if (bytes.size() >= 0x40000) return bytes;
        }
    }
    return {};
}

void pressBtn(qs61::Qs61Board& qs, qs61::ButtonId id) {
    qs.setButton(id, true);
    qs.runMs(70.0);
    qs.setButton(id, false);
    qs.runMs(120.0);
}

} // namespace

int main() {
    auto rom = tryLoadLocalRom();
    if (rom.empty()) {
        std::printf("test_qs61_hw: SKIPPED (no local Alesis QS6.1 ROM found; set QS61_ROM_PATH to run)\n");
        return 0;
    }

    // 1. Clean Boot & Speed Benchmark
    {
        qs61::Qs61Board qs;
        auto info = qs.loadRom(rom.data(), rom.size());
        EXPECT_TRUE(info.ok);
        EXPECT_EQ(info.checksum, 0x1C56u);
        EXPECT_TRUE(info.wasByteSwapped);
        EXPECT_TRUE(qs.soundRom.virtualWaveCount > 500);

        auto t0 = std::chrono::steady_clock::now();
        qs.runMs(1200.0);
        auto t1 = std::chrono::steady_clock::now();
        double elapsedMs = std::chrono::duration<double, std::milli>(t1 - t0).count();
        std::printf("[Bench] Simulated 1200 ms H8/510 firmware boot in %.1f ms (%.1fx real-time!)\n",
            elapsedMs, 1200.0 / std::max(0.1, elapsedMs));

        EXPECT_EQ(qs.cpu.lastIllegalPc, -1);
        EXPECT_EQ(qs.unknownIoReads.size(), 0u);
        EXPECT_EQ(qs.unknownIoWrites.size(), 0u);
        const uint16_t sramMagic = static_cast<uint16_t>((static_cast<uint16_t>(qs.sram[0x1862]) << 8) | qs.sram[0x1863]);
        EXPECT_EQ(sramMagic, 0x9A37u);
        EXPECT_TRUE(qs.fxAsic.microcodeUploads > 200);
        EXPECT_TRUE(qs.lcd.displayOn);
        EXPECT_TRUE(qs.lcd.getLines()[1].find("PRESET1") != std::string::npos);
    }

    // 2. 6x6 Matrix Navigation (Program, Bank, Edit, FX, Global, Store)
    {
        qs61::Qs61Board qs;
        qs.loadRom(rom.data(), rom.size());
        qs.runMs(1000.0);

        pressBtn(qs, qs61::ButtonId::NUM_0);
        EXPECT_TRUE(qs.lcd.getLines()[0].find("TrueStereo") != std::string::npos);
        auto snap = qs.snapshot();
        EXPECT_TRUE(snap.glass.isProg);
        EXPECT_TRUE(snap.glass.sevenSegText == "000");

        pressBtn(qs, qs61::ButtonId::VALUE_UP);
        EXPECT_TRUE(qs.lcd.getLines()[0].find("Titanium88") != std::string::npos);
        snap = qs.snapshot();
        EXPECT_TRUE(snap.glass.sevenSegText == "001");

        pressBtn(qs, qs61::ButtonId::BANK_RIGHT);
        EXPECT_TRUE(qs.lcd.getLines()[1].find("PRESET2") != std::string::npos);

        pressBtn(qs, qs61::ButtonId::BANK_LEFT);
        pressBtn(qs, qs61::ButtonId::GRP_120);
        pressBtn(qs, qs61::ButtonId::NUM_0);
        EXPECT_TRUE(qs.lcd.getLines()[0].find("DM5 Drums") != std::string::npos);
        snap = qs.snapshot();
        EXPECT_TRUE(snap.glass.sevenSegText == "120");

        pressBtn(qs, qs61::ButtonId::NUM_0);
        pressBtn(qs, qs61::ButtonId::GRP_00);
        pressBtn(qs, qs61::ButtonId::EDIT);
        EXPECT_TRUE(qs.lcd.getLines()[0].find("SND1:VOICE") != std::string::npos);
        pressBtn(qs, qs61::ButtonId::PAGE_RIGHT);
        pressBtn(qs, qs61::ButtonId::PAGE_RIGHT);
        pressBtn(qs, qs61::ButtonId::PAGE_RIGHT);
        EXPECT_TRUE(qs.lcd.getLines()[1].find("Empty") == std::string::npos);

        pressBtn(qs, qs61::ButtonId::EDIT);
        EXPECT_TRUE(qs.lcd.getLines()[0].find("PrgFX") != std::string::npos);

        pressBtn(qs, qs61::ButtonId::BANK_RIGHT);
        EXPECT_TRUE(qs.lcd.getLines()[0].find("GLOBAL Edit") != std::string::npos);

        pressBtn(qs, qs61::ButtonId::PROG);
        pressBtn(qs, qs61::ButtonId::STORE);
        EXPECT_TRUE(qs.lcd.getLines()[0].find("Save Program") != std::string::npos);
    }

    // 3. Real-time Controller A-D Bar Graphs via 4-way Muxed ADC
    {
        qs61::Qs61Board qs;
        qs.loadRom(rom.data(), rom.size());
        qs.runMs(1000.0);
        pressBtn(qs, qs61::ButtonId::GRP_120);
        pressBtn(qs, qs61::ButtonId::NUM_1);
        EXPECT_TRUE(qs.lcd.getLines()[0].find("Straight 8") != std::string::npos);

        qs.panel.sliderA = 1.0f;
        qs.panel.sliderB = 0.7f;
        qs.panel.sliderC = 0.4f;
        qs.panel.sliderD = 0.15f;
        qs.runMs(250.0);

        auto snap = qs.snapshot();
        EXPECT_TRUE(snap.glass.controllerBars[0] >= 7);
        EXPECT_TRUE(snap.glass.controllerBars[1] >= 4);
        EXPECT_TRUE(snap.glass.controllerBars[2] >= 2);
        EXPECT_TRUE(snap.glass.controllerBars[3] >= 1);
    }

    // 4. Keyscan ASIC + MIDI -> SG ASIC 64-Voice 48kHz Audio Rendering
    {
        qs61::Qs61Board qs;
        qs.loadRom(rom.data(), rom.size());
        qs.runMs(1000.0);
        pressBtn(qs, qs61::ButtonId::NUM_0); // TrueStereo

        qs.keyDown(60, 115);
        qs.noteOnMidi(64, 110, 0);
        qs.noteOnMidi(67, 105, 0);

        constexpr int kFrames = 12000; // 250ms @ 48 kHz
        std::vector<float> bufL(kFrames), bufR(kFrames);
        auto t0 = std::chrono::steady_clock::now();
        qs.renderAudio48k(bufL.data(), bufR.data(), kFrames);
        auto t1 = std::chrono::steady_clock::now();
        double renderMs = std::chrono::duration<double, std::milli>(t1 - t0).count();

        double sumSq = 0.0;
        float peak = 0.0f;
        bool hasBad = false;
        for (int i = 0; i < kFrames; ++i) {
            if (!std::isfinite(bufL[i]) || !std::isfinite(bufR[i])) hasBad = true;
            sumSq += static_cast<double>(bufL[i]) * bufL[i] + static_cast<double>(bufR[i]) * bufR[i];
            peak = std::max(peak, std::max(std::fabs(bufL[i]), std::fabs(bufR[i])));
        }
        const double rms = std::sqrt(sumSq / (2.0 * kFrames));
        int activeCount = 0;
        for (const auto& v : qs.sgAsic.voices) {
            if (v.active && (v.ampCur > 10.0f || v.ampTarget > 10)) ++activeCount;
        }
        std::printf("[Audio] Rendered 250 ms 48kHz stereo in %.1f ms (%.1fx RT, %.1f%% CPU) | active=%d rms=%.4f peak=%.4f\n",
            renderMs, 250.0 / std::max(0.1, renderMs), (renderMs / 250.0) * 100.0, activeCount, rms, peak);

        EXPECT_TRUE(!hasBad);
        EXPECT_TRUE(activeCount >= 4);
        EXPECT_TRUE(rms > 0.02);
        EXPECT_TRUE(peak > 0.08f && peak <= 1.0f);
        EXPECT_TRUE(qs.midiOutCount > 0);

        qs.keyUp(60);
        qs.noteOffMidi(64, 0);
        qs.noteOffMidi(67, 0);
        std::vector<float> tailL(48000), tailR(48000);
        qs.renderAudio48k(tailL.data(), tailR.data(), 48000);
        float endPeak = 0.0f;
        for (int i = 46000; i < 48000; ++i) {
            endPeak = std::max(endPeak, std::max(std::fabs(tailL[i]), std::fabs(tailR[i])));
        }
        EXPECT_TRUE(endPeak < peak * 0.25f);
    }

    if (gFailures == 0) {
        std::printf("test_qs61_hw: ALL 4 REAL-ROM HARDWARE TESTS PASSED\n");
        return 0;
    }
    std::printf("test_qs61_hw: %d FAILURES\n", gFailures);
    return 1;
}
