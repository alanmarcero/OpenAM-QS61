#define _CRT_SECURE_NO_WARNINGS
#include "emu/Qs61Board.h"
#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <numeric>
#include <string>
#include <utility>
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

void selectBankProg(qs61::Qs61Board& qs, uint8_t bank, uint8_t prog, double ms = 250.0) {
    const uint8_t msg[5] = { 0xB0u, 0x00u, bank, 0xC0u, prog };
    qs.sendMidi(msg, sizeof(msg));
    qs.runMs(ms);
}

constexpr uint32_t kOpAddrMask = 0xFF00FFFFu;

// Verified against QS6.1 v1.01 EPROM (0x01655E dispatcher, 0x0176DE uploader).
// Byte 2 (0xFFB3) holds the live coefficient byte, so mask with 0xFF00FFFF.
// cfg 3 (0x018C1A): output writes at 0x77..0x7A, padded with NOP (0x10000000) to 0x7F.
// cfg 0/1/2/4: output writes at 0x7C..0x7F (00xx0200..08xx0300);
//   cfg 4 (0x0193B6) has EQ accum 10xxE800 at 0x7A;
//   cfg 2 (0x0185F8) has 10xx0100 at 0x7A and rotary header 80xx0400 at 0x00;
//   cfg 0 (0x01659D) has 10xx0100 at 0x7A and pitch block (0x6BBC) at 0x00;
//   cfg 1 (0x017D58) has fixed header D0xx0400 / 10xx0005 at 0x00..0x01.
int detectConfigMode(const std::array<uint32_t, 128>& mc) noexcept {
    if (mc[0x7F] == 0x10000000u && (mc[0x7A] & kOpAddrMask) == 0x08000300u
        && (mc[0x77] & kOpAddrMask) == 0x00000200u) {
        return 3;
    }
    if ((mc[0x7F] & kOpAddrMask) != 0x08000300u || (mc[0x7C] & kOpAddrMask) != 0x00000200u) {
        return -1;
    }
    if ((mc[0x7A] & kOpAddrMask) == 0x1000E800u) return 4;
    if ((mc[0x7A] & kOpAddrMask) == 0x10000100u) return ((mc[0x00] & kOpAddrMask) == 0x80000400u) ? 2 : 0;
    if ((mc[0x00] & kOpAddrMask) == 0xD0000400u
        && ((mc[0x01] & kOpAddrMask) == 0x10000005u || (mc[0x02] & kOpAddrMask) == 0x08000005u)) return 1;
    return -1;
}

} // namespace

int main() {
    auto rom = tryLoadLocalRom();
    if (rom.empty()) {
        std::printf("test_qs61_hw: SKIPPED (no local QS6.1 ROM found; set QS61_ROM_PATH to run)\n");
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
        EXPECT_TRUE(endPeak < peak * 0.35f);
    }

    // 5. Exact Concert Pitch Across 4 Octaves (C3..C6) & True Wide Stereo on TrueStereo (GrndPianoL + EPROM GrndPianoR!)
    {
        auto estimatePitchHz = [](const std::vector<float>& sig, int startOff, int winLen, double minHz, double maxHz) -> double {
            const int minLag = std::max(10, static_cast<int>(std::floor(48000.0 / maxHz)));
            const int maxLag = std::min(winLen / 2, static_cast<int>(std::ceil(48000.0 / minHz)));
            int bestLag = minLag;
            double bestCorr = -1e30;
            for (int lag = minLag; lag <= maxLag; ++lag) {
                double num = 0.0, d1 = 0.0, d2 = 0.0;
                for (int i = 0; i < winLen - maxLag; ++i) {
                    const double a = sig[static_cast<size_t>(startOff + i)];
                    const double b = sig[static_cast<size_t>(startOff + i + lag)];
                    num += a * b;
                    d1 += a * a;
                    d2 += b * b;
                }
                const double corr = num / (std::sqrt(d1 * d2) + 1e-12);
                if (corr > bestCorr) {
                    bestCorr = corr;
                    bestLag = lag;
                }
            }
            return 48000.0 / static_cast<double>(bestLag);
        };

        const int testNotes[4] = { 48, 60, 72, 84 }; // C3, C4, C5, C6
        const double expectedHz[4] = { 130.81, 261.63, 523.25, 1046.50 };

        for (int idx = 0; idx < 4; ++idx) {
            qs61::Qs61Board qs;
            qs.loadRom(rom.data(), rom.size());
            qs.runMs(1000.0);
            pressBtn(qs, qs61::ButtonId::NUM_0); // TrueStereo (GrndPianoL + EPROM GrndPianoR)
            qs.fxAsic.fxWetScale = 0.0f; // Pure dry SG ASIC measurement

            qs.keyDown(testNotes[idx], 115);
            constexpr int kN = 16000; // 333ms
            std::vector<float> L(kN), R(kN);
            qs.renderAudio48k(L.data(), R.data(), kN);

            const double hzL = estimatePitchHz(L, 2400, 8000, expectedHz[idx] * 0.72, expectedHz[idx] * 1.35);
            const double hzR = estimatePitchHz(R, 2400, 8000, expectedHz[idx] * 0.72, expectedHz[idx] * 1.35);
            const double errL = std::fabs(hzL - expectedHz[idx]) / expectedHz[idx];
            const double errR = std::fabs(hzR - expectedHz[idx]) / expectedHz[idx];

            double sumL = 0.0, sumR = 0.0, dot = 0.0;
            for (int i = 1000; i < kN; ++i) {
                sumL += double(L[i]) * L[i];
                sumR += double(R[i]) * R[i];
                dot += double(L[i]) * R[i];
            }
            const double rmsL = std::sqrt(sumL / (kN - 1000));
            const double rmsR = std::sqrt(sumR / (kN - 1000));
            const double corrLR = dot / (std::sqrt(sumL * sumR) + 1e-12);

            std::printf("[Pitch/Stereo] MIDI %d (target %.1f Hz): L=%.1f Hz (err %.2f%%) R=%.1f Hz (err %.2f%%) | rmsL=%.3f rmsR=%.3f corrLR=%.3f\n",
                testNotes[idx], expectedHz[idx], hzL, errL * 100.0, hzR, errR * 100.0, rmsL, rmsR, corrLR);

            EXPECT_TRUE(errL < 0.025);
            EXPECT_TRUE(errR < 0.025);
            // Peak-normalized pan (A7) and 0.22 voice gain (A8) add 7.76 dB hard-pan headroom vs legacy 0.38*sqrt(2).
            EXPECT_TRUE(rmsL > 0.012);
            EXPECT_TRUE(rmsR > 0.012);
            EXPECT_TRUE(std::fabs(corrLR) < 0.85); // True wide stereo L/R piano mics!
        }
    }

    // 5b. GM presets transpose the waves that the Sound ROM roots octaves off, so each one sounds at its key
    {
        auto periodicity = [](const std::vector<float>& sig, double lag) {
            const int whole = static_cast<int>(lag);
            const double frac = lag - whole;
            double cross = 0.0, now = 0.0, later = 0.0;
            for (int i = 9600; i < 14400; ++i) {
                const double a = sig[static_cast<size_t>(i)];
                const double b = sig[static_cast<size_t>(i + whole)] * (1.0 - frac) + sig[static_cast<size_t>(i + whole + 1)] * frac;
                cross += a * b;
                now += a * a;
                later += b * b;
            }
            return cross / (std::sqrt(now * later) + 1e-12);
        };

        struct GmPitchCheck { uint8_t program; int key; };
        const GmPitchCheck checks[] = {
            { 7, 60 },  // Clavinet, wave an octave low
            { 33, 48 }, // StudioBass, wave an octave low
            { 73, 72 }, // Flute, wave an octave high with an embedded EPROM header
            { 78, 72 }, // Whistle, wave two octaves high
        };
        for (const auto& c : checks) {
            qs61::Qs61Board qs;
            qs.loadRom(rom.data(), rom.size());
            qs.runMs(1000.0);
            selectBankProg(qs, 4, c.program);
            qs.fxAsic.fxWetScale = 0.0f;
            qs.keyDown(c.key, 100);
            std::vector<float> L(16384), R(16384);
            qs.renderAudio48k(L.data(), R.data(), 16384);

            const double period = 48000.0 / qs61::midiToHz(c.key);
            const double atKey = periodicity(L, period);
            const double octaveUp = periodicity(L, period * 0.5);
            std::printf("[Wave Octave] GM %d key %d: periodicity %.3f at the key, %.3f an octave up\n", c.program, c.key, atKey, octaveUp);
            EXPECT_TRUE(atKey > 0.9 && octaveUp < 0.95);
        }
    }

    // 6. Natural Acoustic Piano Decay (NOT a 42ms frozen wavetable loop!)
    {
        qs61::Qs61Board qs;
        qs.loadRom(rom.data(), rom.size());
        qs.soundRom.prewarmCorePianoZones();
        qs.runMs(1000.0);
        pressBtn(qs, qs61::ButtonId::NUM_0); // TrueStereo
        qs.keyDown(60, 118);

        constexpr int kLen = 48000; // 1.0 full second held note
        std::vector<float> L(kLen), R(kLen);
        auto t0 = std::chrono::steady_clock::now();
        qs.renderAudio48k(L.data(), R.data(), kLen);
        auto t1 = std::chrono::steady_clock::now();
        double renderMs = std::chrono::duration<double, std::milli>(t1 - t0).count();

        auto rmsWindow = [&](int a, int b) {
            double s = 0.0;
            for (int i = a; i < b; ++i) s += double(L[i]) * L[i] + double(R[i]) * R[i];
            return std::sqrt(s / (2.0 * (b - a)));
        };
        const double rmsAtk = rmsWindow(400, 6400);     // 8..133 ms
        const double rmsMid = rmsWindow(18000, 26000);  // 375..540 ms
        const double rmsLate = rmsWindow(38000, 47000); // 790..980 ms
        std::printf("[Piano Decay] 1.0s stereo rendered in %.1f ms (%.1fx RT, %.1f%% CPU) | atk=%.4f -> mid=%.4f -> late=%.4f\n",
            renderMs, 1000.0 / std::max(0.1, renderMs), (renderMs / 1000.0) * 100.0, rmsAtk, rmsMid, rmsLate);
        EXPECT_TRUE(rmsAtk > rmsMid * 1.15);
        EXPECT_TRUE(rmsMid > rmsLate * 1.10);
        EXPECT_TRUE(rmsLate > 0.0020);
    }

    // 7. Multi-Category Preset Audit (Piano, EP, Clav, Organ, Guitar, Bass, Strings, Brass, Drums)
    {
        qs61::Qs61Board qs;
        qs.loadRom(rom.data(), rom.size());
        qs.runMs(1000.0);

        struct PatchNameCheck { qs61::ButtonId grp; qs61::ButtonId num; const char* expected; };
        const PatchNameCheck matrixChecks[] = {
            { qs61::ButtonId::GRP_00,  qs61::ButtonId::NUM_0, "TrueStereo" },
            { qs61::ButtonId::GRP_10,  qs61::ButtonId::NUM_0, "Clavitube" },
            { qs61::ButtonId::GRP_20,  qs61::ButtonId::NUM_0, "Real Prc B" },
            { qs61::ButtonId::GRP_30,  qs61::ButtonId::NUM_0, "Steel Ride" },
            { qs61::ButtonId::GRP_40,  qs61::ButtonId::NUM_0, "BigUpright" },
            { qs61::ButtonId::GRP_40,  qs61::ButtonId::NUM_3, "Slap It!" },
            { qs61::ButtonId::GRP_50,  qs61::ButtonId::NUM_0, "Violinist" },
            { qs61::ButtonId::GRP_60,  qs61::ButtonId::NUM_0, "FlugelSolo" },
            { qs61::ButtonId::GRP_70,  qs61::ButtonId::NUM_0, "LyricFlute" },
            { qs61::ButtonId::GRP_80,  qs61::ButtonId::NUM_0, "Ooh Choir" },
            { qs61::ButtonId::GRP_90,  qs61::ButtonId::NUM_0, "Quadratix" },
            { qs61::ButtonId::GRP_100, qs61::ButtonId::NUM_0, "Porta Lead" },
            { qs61::ButtonId::GRP_110, qs61::ButtonId::NUM_0, "Synergy MW" },
            { qs61::ButtonId::GRP_120, qs61::ButtonId::NUM_0, "DM5 Drums" },
            { qs61::ButtonId::GRP_00,  qs61::ButtonId::NUM_1, "Titanium88" },
            { qs61::ButtonId::GRP_00,  qs61::ButtonId::NUM_2, "OctavPiano" },
            { qs61::ButtonId::GRP_00,  qs61::ButtonId::NUM_3, "PianoMorph" },
            { qs61::ButtonId::GRP_00,  qs61::ButtonId::NUM_4, "BellPianah" },
            { qs61::ButtonId::GRP_00,  qs61::ButtonId::NUM_5, "Rayz Roadz" },
            { qs61::ButtonId::GRP_00,  qs61::ButtonId::NUM_6, "QS Tines" },
            { qs61::ButtonId::GRP_00,  qs61::ButtonId::NUM_7, "ClascWurly" },
            { qs61::ButtonId::GRP_00,  qs61::ButtonId::NUM_8, "FM E Piano" },
            { qs61::ButtonId::GRP_00,  qs61::ButtonId::NUM_9, "Wave Piano" },
        };
        for (const auto& mc : matrixChecks) {
            pressBtn(qs, mc.grp);
            pressBtn(qs, mc.num);
            const std::string line0 = qs.lcd.getLines()[0];
            EXPECT_TRUE(line0.find(mc.expected) != std::string::npos);
        }

        struct PresetCheck { qs61::ButtonId grp; qs61::ButtonId num; int note; };
        const PresetCheck checks[] = {
            { qs61::ButtonId::GRP_00,  qs61::ButtonId::NUM_0, 60 }, // 000 TrueStereo (Grand Piano)
            { qs61::ButtonId::GRP_00,  qs61::ButtonId::NUM_1, 60 }, // 001 Titanium88
            { qs61::ButtonId::GRP_00,  qs61::ButtonId::NUM_6, 60 }, // 006 QS Tines
            { qs61::ButtonId::GRP_10,  qs61::ButtonId::NUM_0, 48 }, // 010 Clavitube
            { qs61::ButtonId::GRP_20,  qs61::ButtonId::NUM_0, 60 }, // 020 Real Prc B
            { qs61::ButtonId::GRP_30,  qs61::ButtonId::NUM_0, 60 }, // 030 Steel Ride
            { qs61::ButtonId::GRP_40,  qs61::ButtonId::NUM_0, 48 }, // 040 BigUpright
            { qs61::ButtonId::GRP_50,  qs61::ButtonId::NUM_0, 60 }, // 050 Violinist
            { qs61::ButtonId::GRP_120, qs61::ButtonId::NUM_0, 36 }, // 120 DM5 Drums
        };

        for (const auto& c : checks) {
            pressBtn(qs, c.grp);
            pressBtn(qs, c.num);
            std::string name = qs.lcd.getLines()[0].substr(0, 12);
            qs.keyDown(c.note, 115);
            std::vector<float> L(9600), R(9600); // 200ms
            qs.renderAudio48k(L.data(), R.data(), 9600);
            qs.keyUp(c.note);
            qs.runMs(350.0);

            double sum = 0.0;
            int zc = 0;
            for (int i = 1; i < 9600; ++i) {
                sum += double(L[i]) * L[i] + double(R[i]) * R[i];
                if ((L[i - 1] < 0.0f && L[i] >= 0.0f) || (L[i - 1] >= 0.0f && L[i] < 0.0f)) ++zc;
            }
            const double rms = std::sqrt(sum / 19200.0);
            std::printf("[Preset Audit] '%s' -> rms=%.4f zcr=%.0f Hz\n", name.c_str(), rms, zc * 2.5);
            EXPECT_TRUE(rms > 0.01);
        }
    }

    // 8. Regression checks: Qs61Board partial batch / null guards & SG ASIC loop wrap
    {
        qs61::Qs61Board empty;
        empty.renderAudio48k(nullptr, nullptr, 0);

        // Partial-batch (1-frame) vs 64-frame CPU cycle budget must match closely (not 16x over-step!)
        qs61::Qs61Board b1, b64;
        b1.loadRom(rom.data(), rom.size());
        b64.loadRom(rom.data(), rom.size());
        b1.runMs(200.0); b64.runMs(200.0);
        uint64_t c1Start = b1.cpu.totalCycles, c64Start = b64.cpu.totalCycles;
        float l1, r1, l64[64], r64[64];
        for (int i = 0; i < 64; ++i) b1.renderAudio48k(&l1, &r1, 1);
        b64.renderAudio48k(l64, r64, 64);
        int64_t d1 = int64_t(b1.cpu.totalCycles - c1Start);
        int64_t d64 = int64_t(b64.cpu.totalCycles - c64Start);
        std::printf("[Batch] 64x1f cyc=%lld vs 1x64f cyc=%lld\n", (long long)d1, (long long)d64);
        EXPECT_TRUE(std::llabs(d1 - d64) < d64 / 4);

        // Regression: interpolation past the last loop sample reads the loop start, not the word after the loop
        {
            qs61::Qs61SoundRom srom;
            std::vector<uint8_t> pcm(2048, 0);
            for (int i = 0; i < 16; ++i) { int16_t s = 28000; pcm[size_t(2 * i)] = uint8_t(s & 0xFF); pcm[size_t(2 * i + 1)] = uint8_t((s >> 8) & 0xFF); }
            for (int i = 0; i < 128; ++i) {
                int16_t s = static_cast<int16_t>(std::llround(20000.0 * std::cos(2.0 * 3.14159265358979323846 * i / 128.0)));
                pcm[size_t(2 * (16 + i))] = uint8_t(s & 0xFF);
                pcm[size_t(2 * (16 + i) + 1)] = uint8_t((s >> 8) & 0xFF);
            }
            srom.loadExternalRom(pcm.data(), pcm.size(), true);
            qs61::AlesisSgAsic sg(srom);
            qs61::AlesisFxAsic fx; fx.fxWetScale = 0.0f;
            auto wr24 = [&](uint8_t cmd, uint32_t v) {
                sg.write8(5, uint8_t((v >> 16) & 0xFF)); sg.write8(6, uint8_t((v >> 8) & 0xFF)); sg.write8(7, uint8_t(v & 0xFF)); sg.write8(2, cmd);
            };
            sg.write8(3, 0); wr24(0x08, 0); wr24(0x09, 16); wr24(0x0A, (0u - 144u) & 0xFFFFFFu);
            sg.write8(6, 0x38); sg.write8(7, 0x00); sg.write8(2, 0x0C);
            sg.write8(6, 0); sg.write8(7, 0); sg.write8(2, 0x22); sg.write8(5, 0); sg.write8(6, 0); sg.write8(2, 0x60);
            sg.write8(6, 0xFF); sg.write8(7, 0xFF); sg.write8(2, 0x23); sg.write8(5, 0xFF); sg.write8(6, 0xFF); sg.write8(2, 0x61);
            sg.write8(5, 0x32); sg.write8(2, 0x42); sg.write8(5, 0); sg.write8(2, 0x43);
            sg.write8(7, 0x01); sg.write8(2, 0x10);
            std::vector<double> out(2048);
            for (size_t i = 0; i < out.size(); ++i) { float l, r; sg.renderSample(fx, 1.0f, l, r); out[i] = l; }
            double maxStep = 0.0;
            for (size_t i = 512; i < 2000; ++i) maxStep = std::max(maxStep, std::abs(out[i + 1] - out[i]));
            const double peak = *std::max_element(out.begin() + 512, out.end());
            const double sineStep = peak * 0.875 * 2.0 * 3.14159265358979323846 / 128.0;
            std::printf("[LoopWrap] maxStep=%.5f vs sine %.5f\n", maxStep, sineStep);
            EXPECT_TRUE(peak > 0.1 && maxStep < sineStep * 1.05);
        }

        // Regression: SG ASIC cmd 0x08 (startAddr) updates isOneShot even when written after loopStart/endAddr
        {
            qs61::Qs61SoundRom srom;
            qs61::AlesisSgAsic sg(srom);
            auto writeLatch = [&](uint32_t v) {
                sg.write8(5, static_cast<uint8_t>((v >> 16) & 0xFFu));
                sg.write8(6, static_cast<uint8_t>((v >> 8) & 0xFFu));
                sg.write8(7, static_cast<uint8_t>(v & 0xFFu));
            };
            sg.write8(3, 0x00u); // voice 0
            writeLatch(0x002000u); sg.write8(2, 0x08u); // startAddr = 0x2000 (> actualEnd 0x1000)
            writeLatch(0x000FFEu); sg.write8(2, 0x09u); // loopStart = 0x0FFE (loopLen = 2 <= 8)
            writeLatch((0u - 0x001000u) & 0xFFFFFFu); sg.write8(2, 0x0Au); // actualEnd = 0x1000 (span = 0)
            EXPECT_TRUE(!sg.voices[0].isOneShot);
            writeLatch(0x000800u); sg.write8(2, 0x08u); // startAddr = 0x0800 -> span = 0x800, isOneShot must become true
            EXPECT_TRUE(sg.voices[0].isOneShot);
            writeLatch(0x002000u); sg.write8(2, 0x08u); // startAddr = 0x2000 -> span = 0, isOneShot must become false
            EXPECT_TRUE(!sg.voices[0].isOneShot);
        }
    }

    // 9. Real-ROM audit regressions (A1-A6, A8-A9, A12-A14, A16-A17)
    {
        auto windowRms = [](const std::vector<float>& buf, size_t a, size_t b) {
            double s = 0.0;
            for (size_t i = a; i < b; ++i) s += double(buf[i]) * buf[i];
            return std::sqrt(s / static_cast<double>(std::max<size_t>(1, b - a)));
        };

        // A1/A2/A12/A13/A16/A17 on a single clean-booted board
        {
            qs61::Qs61Board qs;
            qs.loadRom(rom.data(), rom.size());
            qs.setTurboMidi(true);
            qs.runMs(1200.0);

            // A1: rest AT==0 & vol==127; aftertouch sweep does not drop volume; pedal1 sweeps CC 7
            EXPECT_EQ(qs.sram[0x00A2], 0u);
            EXPECT_EQ(qs.sram[0x6F14], 127u);
            qs.panel.aftertouch = 1.0f; qs.runMs(250.0);
            EXPECT_TRUE(qs.sram[0x00A2] >= 124u);
            qs.panel.aftertouch = 0.5f; qs.runMs(250.0);
            qs.panel.aftertouch = 0.0f; qs.runMs(250.0);
            EXPECT_EQ(qs.sram[0x00A2], 0u);
            EXPECT_EQ(qs.sram[0x6F14], 127u);

            qs.panel.pedal1 = 1.0f; qs.runMs(300.0);
            EXPECT_TRUE(qs.sram[0x6F14] >= 125u);
            qs.panel.pedal1 = 0.5f; qs.runMs(300.0);
            EXPECT_TRUE(qs.sram[0x6F14] >= 50u && qs.sram[0x6F14] <= 78u);
            qs.panel.pedal1 = 0.0f; qs.runMs(300.0);
            EXPECT_TRUE(qs.sram[0x6F14] <= 2u);
            qs.panel.pedal1 = 1.0f; qs.runMs(200.0);

            // A2: pitch wheel & mod wheel ADC scaling
            auto readPw = [&](float v) {
                qs.panel.pitchWheel = v; qs.runMs(200.0);
                return static_cast<int16_t>((static_cast<uint16_t>(qs.sram[0x6EF8]) << 8) | qs.sram[0x6EF9]);
            };
            EXPECT_EQ(readPw(0.50f), 0);
            const int pw75 = readPw(0.75f);
            EXPECT_TRUE(pw75 >= 14000 && pw75 <= 18500);
            EXPECT_TRUE(readPw(1.00f) >= 31744);
            EXPECT_TRUE(readPw(0.00f) <= -31744);
            EXPECT_EQ(readPw(0.50f), 0);

            qs.panel.modWheel = 0.0f; qs.runMs(250.0); EXPECT_EQ(qs.sram[0x6EFC], 0u);
            qs.panel.modWheel = 0.5f; qs.runMs(250.0); EXPECT_TRUE(qs.sram[0x6EFC] >= 60u && qs.sram[0x6EFC] <= 68u);
            qs.panel.modWheel = 1.0f; qs.runMs(250.0); EXPECT_EQ(qs.sram[0x6EFC], 127u);
            qs.panel.modWheel = 0.0f; qs.runMs(250.0);

            // A12: keyscan velocity inverse LUT (13..127 within +/-3; 1 hits firmware LUT 0x090AC1 floor 13)
            std::vector<uint8_t> tx;
            qs.onMidiOut = [&](uint8_t b) { tx.push_back(b); };
            const int vels[] = { 1, 13, 32, 64, 96, 105, 110, 127 };
            for (int v : vels) {
                tx.clear();
                qs.keyDown(60, v); qs.runMs(30.0);
                qs.keyUp(60); qs.runMs(30.0);
                int outV = -1;
                for (size_t i = 0; i + 2 < tx.size(); ++i) {
                    if (tx[i] == 0x90u && tx[i + 1] == 60u && tx[i + 2] > 0u) { outV = tx[i + 2]; break; }
                }
                const int target = (v < 13) ? 13 : v;
                EXPECT_TRUE(outV > 0 && std::abs(outV - target) <= 3);
            }

            // A13: User Program SysEx dump matches firmware opcode 0x01 verbatim (349B @ sram[0x10000], leading 0x00)
            std::vector<uint8_t> pat(349);
            for (size_t i = 0; i < pat.size(); ++i) pat[i] = static_cast<uint8_t>((i * 37u + 11u) & 0xFFu);
            std::memcpy(qs.sram.data() + 0x10000u, pat.data(), pat.size());
            std::vector<uint8_t> boardDump;
            qs.buildProgramSysexDump(0, boardDump);
            tx.clear();
            const uint8_t req[8] = { 0xF0u, 0x00u, 0x00u, 0x0Eu, 0x0Eu, 0x01u, 0x00u, 0xF7u };
            qs.sendMidi(req, sizeof(req));
            qs.runMs(200.0);
            EXPECT_EQ(boardDump.size(), 408u);
            EXPECT_TRUE(boardDump == tx);

            qs61::Qs61Board offline;
            std::fill(offline.sram.begin(), offline.sram.begin() + 0x200, uint8_t(0xA5));
            std::vector<uint8_t> imp = boardDump;
            imp[6] = 1u;
            EXPECT_TRUE(offline.importSysexBytes(imp.data(), imp.size()));
            EXPECT_TRUE(std::memcmp(offline.sram.data() + 0x10000u + 349u, pat.data(), pat.size()) == 0);
            bool lowIntact = true;
            for (size_t i = 0; i < 0x200; ++i) if (offline.sram[i] != 0xA5u) lowIntact = false;
            EXPECT_TRUE(lowIntact);
            qs.onMidiOut = nullptr;

            // A4 & A16: distinct effects config across representative presets and no spurious clip flag across cfg=4
            selectBankProg(qs, 1, 0);   EXPECT_EQ(detectConfigMode(qs.fxAsic.microcode), 3); // TrueStereo
            selectBankProg(qs, 1, 24);  EXPECT_EQ(detectConfigMode(qs.fxAsic.microcode), 2); // WhitrShade
            selectBankProg(qs, 1, 116); EXPECT_EQ(detectConfigMode(qs.fxAsic.microcode), 0); // Clockwork
            selectBankProg(qs, 1, 10);  EXPECT_EQ(detectConfigMode(qs.fxAsic.microcode), 4); // Clavitube
            selectBankProg(qs, 1, 0);
            const auto clipSnap = qs.snapshot();
            EXPECT_EQ(qs.sram[0x019C], 0u);
            EXPECT_TRUE(!clipSnap.glass.isFxClip);

            // A17: 44.1 kHz mode reported after warm boot with sram[0x47CB] = 1
            EXPECT_TRUE(qs.nativeSampleRateHz() == 48000.0);
            qs.sram[0x47CB] = 1u;
            qs.resetForBoot(true, 800.0);
            EXPECT_TRUE(qs.nativeSampleRateHz() == 44100.0);
        }

        // A3/A5/A6/A8: Clavitube wet-only, Harpsichrd dry balance, TrueStereo clean stereo tail, linear triads
        {
            qs61::Qs61Board qs;
            qs.loadRom(rom.data(), rom.size());
            qs.setTurboMidi(true);
            qs.runMs(1200.0);
            const std::vector<uint8_t> cleanSram = qs.sram;
            auto resetTo = [&](uint8_t bank, uint8_t prog) {
                qs.sram = cleanSram;
                qs.reset(true);
                qs.runMs(700.0);
                selectBankProg(qs, bank, prog, 250.0);
                qs.fxAsic.clearAudioState();
                qs.fxAsic.fxWetScale = 1.0f;
                qs.panel.masterVolume = 1.0f;
            };

            resetTo(1, 10); // Clavitube (0xF* wet-only)
            qs.noteOnMidi(60, 115, 0); qs.noteOnMidi(64, 115, 0); qs.noteOnMidi(67, 115, 0);
            std::vector<float> mL(14400), mR(14400), dL(14400), dR(14400), wL(14400), wR(14400);
            qs.renderAudioMulti48k(mL.data(), mR.data(), dL.data(), dR.data(), wL.data(), wR.data(), 14400);
            EXPECT_TRUE(windowRms(dL, 0, 14400) == 0.0 && windowRms(dR, 0, 14400) == 0.0);
            EXPECT_TRUE(windowRms(wL, 0, 14400) > 0.01 && windowRms(wR, 0, 14400) > 0.01);

            resetTo(4, 6); // Harpsichrd + CC 93 = 100 (0xF6 clone must not skew dry R)
            const uint8_t cc93[3] = { 0xB0u, 93u, 100u };
            qs.sendMidi(cc93, sizeof(cc93)); qs.runMs(60.0);
            qs.fxAsic.fxWetScale = 0.0f;
            qs.fxAsic.clearAudioState(); // Start the wet ramp at 0 instead of ramping down from 1
            qs.noteOnMidi(60, 115, 0); qs.noteOnMidi(64, 115, 0); qs.noteOnMidi(67, 115, 0);
            qs.renderAudioMulti48k(mL.data(), mR.data(), dL.data(), dR.data(), wL.data(), wR.data(), 14400);
            const double hpL = windowRms(dL, 0, 14400);
            const double hpR = windowRms(dR, 0, 14400);
            EXPECT_TRUE(hpL > 0.005 && std::fabs(20.0 * std::log10(hpL / hpR)) < 1.0);
            EXPECT_TRUE(windowRms(wL, 0, 14400) == 0.0 && windowRms(wR, 0, 14400) == 0.0);

            // A4/A5/A6: TrueStereo has a balanced stereo post-release tail
            resetTo(1, 0);
            qs.noteOnMidi(60, 115, 0);
            qs.renderAudioMulti48k(nullptr, nullptr, nullptr, nullptr, wL.data(), wR.data(), 14400);
            qs.noteOffMidi(60, 0);
            std::vector<float> tailL(43200), tailR(43200);
            qs.renderAudioMulti48k(nullptr, nullptr, nullptr, nullptr, tailL.data(), tailR.data(), 43200);
            const double tL = windowRms(tailL, 9600, 38400);
            const double tR = windowRms(tailR, 9600, 38400);
            EXPECT_TRUE(tL > 1e-4 && tR > 1e-4 && std::fabs(20.0 * std::log10(tL / tR)) < 2.5);

            // A8: Triads pass linearly (main == dry + wet) with headroom
            const std::pair<uint8_t, uint8_t> triads[] = { {3, 20}, {2, 37}, {2, 7}, {1, 0} };
            for (const auto& tp : triads) {
                resetTo(tp.first, tp.second);
                qs.panel.masterVolume = 0.85f;
                qs.noteOnMidi(60, 115, 0); qs.noteOnMidi(64, 115, 0); qs.noteOnMidi(67, 115, 0);
                qs.renderAudioMulti48k(mL.data(), mR.data(), dL.data(), dR.data(), wL.data(), wR.data(), 14400);
                float pk = 0.0f, linErr = 0.0f;
                for (size_t i = 0; i < 14400; ++i) {
                    pk = std::max(pk, std::max(std::fabs(mL[i]), std::fabs(mR[i])));
                    linErr = std::max(linErr, std::fabs(mL[i] - (dL[i] + wL[i])));
                    linErr = std::max(linErr, std::fabs(mR[i] - (dR[i] + wR[i])));
                }
                EXPECT_TRUE(linErr < 1e-5f && pk < 1.0f);
            }

            // A9: 65-voice steal completes cleanly with bounded sample step (< 0.15)
            resetTo(1, 0);
            qs.fxAsic.fxWetScale = 0.0f;
            qs.panel.sustainPedal = true;
            const uint8_t sus[3] = { 0xB0u, 64u, 127u };
            qs.sendMidi(sus, sizeof(sus)); qs.runMs(20.0);
            std::vector<float> sL, sR;
            auto pump = [&](int frames) {
                const size_t old = sL.size();
                sL.resize(old + static_cast<size_t>(frames));
                sR.resize(old + static_cast<size_t>(frames));
                qs.renderAudio48k(sL.data() + old, sR.data() + old, frames);
            };
            for (int i = 0; i < 32; ++i) { qs.noteOnMidi(36 + i, 120, 0); pump(480); }
            const size_t stealStart = sL.size();
            for (int i = 0; i < 10; ++i) { qs.noteOnMidi(68 + i, 120, 0); pump(480); }
            float maxStep = 0.0f;
            for (size_t i = stealStart; i < sL.size(); ++i) {
                maxStep = std::max(maxStep, std::max(std::fabs(sL[i] - sL[i - 1]), std::fabs(sR[i] - sR[i - 1])));
            }
            EXPECT_TRUE(maxStep < 0.15f);
            qs.panel.sustainPedal = false;

            // A14: 20x loadLiveEditState mid-ISR (0x0011AB) never derails CPU
            resetTo(2, 5);
            qs.sram[0x10000] = 0x42u;
            std::vector<uint8_t> liveBlob;
            qs.saveLiveEditState(liveBlob);
            int isrHits = 0;
            for (int trial = 0; trial < 20; ++trial) {
                const uint8_t note[3] = { 0x90u, static_cast<uint8_t>(48 + trial), 100u };
                qs.sendMidi(note, sizeof(note));
                for (int s = 0; s < 50000; ++s) {
                    const int c = qs.cpu.step();
                    qs.periph.stepFast(c);
                    if (qs.cpu.pc24() == 0x0011ABu) { ++isrHits; break; }
                }
                EXPECT_TRUE(qs.loadLiveEditState(liveBlob.data(), liveBlob.size()));
                qs.runMs(80.0);
                EXPECT_TRUE(qs.cpu.pc24() < 0x100000u && qs.cpu.lastIllegalPc == -1);
                EXPECT_EQ(qs.sram[0x10000], 0x42u);
            }
            EXPECT_EQ(isrHits, 20);
        }
    }

    // 10. The firmware's effects microcode, measured at the FX ASIC pins
    {
        qs61::Qs61Board qs;
        qs.loadRom(rom.data(), rom.size());
        qs.setTurboMidi(true);
        qs.runMs(1100.0);
        auto runFx = [&](float dry, const std::array<float, 4>& sends) {
            float outL = 0.0f, outR = 0.0f, wetL = 0.0f, wetR = 0.0f;
            qs.fxAsic.processSampleSplit(dry, dry, sends, outL, outR, wetL, wetR);
            return double{ outL };
        };
        // Level in dB of one harmonic of a sine at the dry input (send = -1) or at an effect send
        auto harmonicDb = [&](int send, double freqHz, double level, int harmonic) {
            qs.fxAsic.clearAudioState();
            double re = 0.0, im = 0.0;
            for (int i = 0; i < 24000; ++i) {
                const double phase = 2.0 * qs61::kPi * freqHz * i / 48000.0;
                const float x = static_cast<float>(level * std::sin(phase));
                std::array<float, 4> sends{};
                if (send >= 0) sends[static_cast<size_t>(send)] = x;
                const double out = runFx(send < 0 ? x : 0.0f, sends);
                if (i < 12000) continue;
                re += out * std::cos(phase * harmonic);
                im += out * std::sin(phase * harmonic);
            }
            return 20.0 * std::log10(std::max(1e-9, std::hypot(re, im) / 6000.0 / level));
        };

        // EQ: the low gain (edit buffer byte 54) and high gain (byte 56) are in dB
        const std::pair<uint8_t, uint8_t> eqPrograms[] = { {1, 25}, {3, 112}, {1, 114} };
        for (const auto& eq : eqPrograms) {
            selectBankProg(qs, eq.first, eq.second, 300.0);
            const uint32_t edit = qs.read16(0x1000F8u);
            const double lowDb = harmonicDb(-1, 40.0, 0.1, 1);
            const double highDb = harmonicDb(-1, 12000.0, 0.1, 1);
            std::printf("[EQ] cfg %d: low %.2f of %d dB, high %.2f of %d dB\n", detectConfigMode(qs.fxAsic.microcode),
                lowDb, qs.sram[edit + 54], highDb, qs.sram[edit + 56]);
            EXPECT_TRUE(std::fabs(lowDb - qs.sram[edit + 54]) < 0.5);
            EXPECT_TRUE(std::fabs(highDb - qs.sram[edit + 56]) < 0.5);
        }

        // Soft overdrive clips one side first, so a loud input makes even harmonics
        selectBankProg(qs, 1, 5, 300.0);
        const double quietDb = harmonicDb(0, 200.0, 0.01, 2) - harmonicDb(0, 200.0, 0.01, 1);
        const double loudDb = harmonicDb(0, 200.0, 0.9, 2) - harmonicDb(0, 200.0, 0.9, 1);
        std::printf("[Overdrive] cfg %d: 2nd harmonic %.1f dB quiet, %.1f dB loud\n", detectConfigMode(qs.fxAsic.microcode), quietDb, loudDb);
        EXPECT_EQ(detectConfigMode(qs.fxAsic.microcode), 4);
        EXPECT_TRUE(quietDb < -40.0 && loudDb > -25.0);

        // The firmware mutes the DAC to load another effects config or reverb type. Program 2 keeps both.
        auto longestSilenceMs = [&](uint8_t prog) {
            selectBankProg(qs, 1, 0, 300.0);
            qs.fxAsic.clearAudioState();
            qs.noteOnMidi(60, 115, 0);
            std::vector<float> left(28800), right(28800);
            qs.renderAudio48k(left.data(), right.data(), 9600);
            const uint8_t pc[2] = { 0xC0u, prog };
            qs.sendMidi(pc, sizeof(pc));
            qs.renderAudio48k(left.data(), right.data(), 28800);
            qs.noteOffMidi(60, 0);
            int run = 0, longest = 0;
            for (const float x : left) {
                run = std::fabs(x) < 1e-3f ? run + 1 : 0;
                longest = std::max(longest, run);
            }
            return longest / 48.0;
        };
        const double sameConfigMs = longestSilenceMs(2);
        const double newConfigMs = longestSilenceMs(10);
        std::printf("[DAC mute] silence %.1f ms same config, %.1f ms new config\n", sameConfigMs, newConfigMs);
        EXPECT_TRUE(sameConfigMs < 5.0 && newConfigMs > 10.0);

        // Config 1 (2 REVRBS): 1190 ms delay on send 1, Gate on reverb A and Reverse on reverb B
        selectBankProg(qs, 1, 0, 300.0);
        auto waitFx = [&]() {
            uint64_t prev = 0;
            for (int i = 0; i < 30; ++i) {
                qs.runMs(40.0);
                if (i >= 4 && qs.fxAsic.microcodeUploads == prev && !qs.fxAsic.muted) break;
                prev = qs.fxAsic.microcodeUploads;
            }
        };
        pressBtn(qs, qs61::ButtonId::EDIT);
        pressBtn(qs, qs61::ButtonId::EDIT);
        for (int i = 0; i < 6 && detectConfigMode(qs.fxAsic.microcode) != 1; ++i) {
            pressBtn(qs, detectConfigMode(qs.fxAsic.microcode) == 0 ? qs61::ButtonId::VALUE_UP : qs61::ButtonId::VALUE_DOWN);
            waitFx();
        }
        EXPECT_EQ(detectConfigMode(qs.fxAsic.microcode), 1);
        const uint32_t fxPtr = qs.read16(0x1000F8u);
        qs.sram[fxPtr + 1] = 119; // 1190 ms -> 57,120 samples
        qs.sram[fxPtr + 2] = 0;
        qs.sram[fxPtr + 3] = 60;
        qs.sram[fxPtr + 5] = 80;
        qs.sram[fxPtr + 11] = 5;  // Gate
        qs.sram[fxPtr + 27] = 6;  // Reverse
        qs.sram[fxPtr + 34] = 85; // Reverb B decay
        qs.sram[fxPtr + 38] = 60; // Reverb B mix
        pressBtn(qs, qs61::ButtonId::VALUE_UP); waitFx();
        pressBtn(qs, qs61::ButtonId::VALUE_DOWN); waitFx();
        EXPECT_EQ(detectConfigMode(qs.fxAsic.microcode), 1);

        auto impulseResponse = [&](size_t send, int length) {
            qs.fxAsic.clearAudioState();
            std::vector<double> out;
            for (int i = 0; i < length; ++i) {
                std::array<float, 4> sends{};
                sends[send] = i == 0 ? 0.9f : 0.0f;
                out.push_back(std::fabs(runFx(0.0f, sends)));
            }
            return out;
        };
        const std::vector<double> reverbA = impulseResponse(0, 60000);
        const std::vector<double> reverbB = impulseResponse(2, 8000);
        const auto direct = std::max_element(reverbA.begin(), reverbA.begin() + 8000);
        const auto echo = std::max_element(reverbA.begin() + 30000, reverbA.end());
        EXPECT_EQ(echo - direct, 57120);
        EXPECT_TRUE(*direct > 0.01 && *echo > 0.001);
        EXPECT_TRUE(*std::max_element(reverbB.begin(), reverbB.end()) > 0.01);

        // Smooth H8/510 + SG ASIC release tail across 10 ms RMS windows on both TrueStereo (000) and fast-release Rayz Roadz (005)
        pressBtn(qs, qs61::ButtonId::PROG);
        const std::array<uint8_t, 2> releaseProgs{{ 0u, 5u }};
        std::for_each(releaseProgs.begin(), releaseProgs.end(), [&](uint8_t prog) {
            selectBankProg(qs, 1, prog, 200.0);
            qs.fxAsic.fxWetScale = 0.0f;
            qs.fxAsic.clearAudioState();
            constexpr int kWin = 480;
            std::vector<float> wL(kWin), wR(kWin);
            std::vector<float> holdL(kWin * 20), holdR(kWin * 20);
            qs.noteOnMidi(60, 112, 0);
            qs.renderAudio48k(holdL.data(), holdR.data(), kWin * 20);
            qs.noteOffMidi(60, 0);

            std::vector<double> relDb(85);
            std::generate(relDb.begin(), relDb.end(), [&] {
                qs.renderAudio48k(wL.data(), wR.data(), kWin);
                const double sumSq = std::inner_product(wL.begin(), wL.end(), wL.begin(), 0.0)
                                   + std::inner_product(wR.begin(), wR.end(), wR.begin(), 0.0);
                const double rms = std::sqrt(sumSq / static_cast<double>(2 * kWin));
                return 20.0 * std::log10(std::max(rms, 1.0e-9));
            });
            const auto cliffIt = std::adjacent_find(relDb.begin(), relDb.end(), [](double prev, double next) {
                return prev > -55.0 && (prev - next) > 15.0;
            });
            const auto tailCount = std::count_if(relDb.begin(), relDb.end(), [](double db) {
                return db < -60.0 && db > -90.0;
            });
            EXPECT_TRUE(relDb.front() > -45.0 && relDb.back() < -85.0);
            EXPECT_TRUE(cliffIt == relDb.end() && tailCount >= 2);
        });
    }

    if (gFailures == 0) {
        std::printf("test_qs61_hw: ALL 10 REAL-ROM HARDWARE & ACOUSTIC TESTS PASSED\n");
        return 0;
    }
    std::printf("test_qs61_hw: %d FAILURES\n", gFailures);
    return 1;
}
