#define _CRT_SECURE_NO_WARNINGS
#include "emu/Qs61Board.h"
#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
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

    // 8. Regression checks: FxAsic bounds/cubic chorus/reverbDecay & Qs61Board partial batch / null guards
    {
        qs61::AlesisFxAsic fx;
        fx.delaySamplesL = 999999; // OOB must clamp safely
        fx.delaySamplesR = -50;
        fx.delayFeedback = 5.0f;   // runaway must clamp < 1.0
        fx.reverbDecay = 2.5f;     // runaway must clamp < 1.0
        bool fxOk = true;
        float prevL = 0.0f, maxJump = 0.0f;
        for (int i = 0; i < 4000; ++i) {
            float s = (i < 2000) ? 0.4f * std::sin(2.0f * 3.14159265f * 1000.0f * i / 48000.0f) : 0.0f;
            float oL = 0.0f, oR = 0.0f;
            fx.processSample(0.0f, 0.0f, s, s, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f, oL, oR);
            if (!std::isfinite(oL) || !std::isfinite(oR) || std::fabs(oL) > 1.01f) fxOk = false;
            if (i > 600 && i < 1900) maxJump = std::max(maxJump, std::fabs(oL - prevL));
            prevL = oL;
        }
        EXPECT_TRUE(fxOk);
        EXPECT_TRUE(maxJump < 0.04f); // smooth cubic chorus (no integer-sample ZOH clicks)

        // Verify reverbDecay parameter actually changes decay tail energy
        auto revTail = [](float decay) {
            qs61::AlesisFxAsic f;
            f.reverbDecay = decay;
            f.reverbMix = 1.0f;
            f.chorusMix = 0.0f;
            f.delayMix = 0.0f;
            double e = 0.0;
            for (int i = 0; i < 24000; ++i) {
                float imp = (i < 64) ? 0.5f : 0.0f;
                float oL = 0.0f, oR = 0.0f;
                f.processSample(0.0f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f, imp, imp, 0.0f, 0.0f, oL, oR);
                if (i >= 18000) e += double(oL) * oL + double(oR) * oR;
            }
            return e;
        };
        EXPECT_TRUE(revTail(0.92f) > revTail(0.40f) * 100.0);

        qs61::Qs61Board empty;
        empty.renderAudio48k(nullptr, nullptr, 0);
        empty.renderAudioInterleaved48k(nullptr, 0);
        empty.renderAudioInterleaved48k(nullptr, 16);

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

        // Regression: Catmull-Rom idxM1 wraps to loop end (not pre-loop attack sample) after first loop wrap
        {
            qs61::Qs61SoundRom srom;
            std::vector<uint8_t> pcm(2048, 0);
            for (int i = 0; i < 16; ++i) { int16_t s = 28000; pcm[size_t(2 * i)] = uint8_t(s & 0xFF); pcm[size_t(2 * i + 1)] = uint8_t((s >> 8) & 0xFF); }
            for (int i = 0; i < 128; ++i) {
                int16_t s = static_cast<int16_t>(std::llround(20000.0 * std::sin(2.0 * 3.14159265358979323846 * i / 128.0)));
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
            double maxD2 = 0.0;
            std::vector<double> d2s;
            for (size_t i = 512; i < 2000; ++i) {
                double d2 = std::abs(out[i + 1] - 2.0 * out[i] + out[i - 1]);
                d2s.push_back(d2); if (d2 > maxD2) maxD2 = d2;
            }
            std::sort(d2s.begin(), d2s.end());
            double ratio = maxD2 / std::max(1e-9, d2s[d2s.size() / 2]);
            std::printf("[LoopWrap] maxD2=%.5f ratio=%.2fx\n", maxD2, ratio);
            EXPECT_TRUE(ratio < 5.0);
        }

        // FxAsic::clearAudioState clears delay/reverb/chorus tails while preserving registers and mix settings
        {
            qs61::AlesisFxAsic fx;
            fx.reverbMix = 0.72f;
            fx.write8(0x0C, 0x40u); // unmuted
            fx.regs[0x03] = 0x5Au;
            float oL = 0.0f, oR = 0.0f;
            for (int i = 0; i < 4000; ++i) {
                const float imp = (i < 64) ? 0.8f : 0.0f;
                fx.processSample(0.0f, 0.0f, imp, imp, imp, imp, imp, imp, 0.0f, 0.0f, oL, oR);
            }
            fx.clearAudioState();
            float maxAfter = 0.0f;
            for (int i = 0; i < 4000; ++i) {
                fx.processSample(0.0f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f, oL, oR);
                maxAfter = std::max(maxAfter, std::max(std::fabs(oL), std::fabs(oR)));
            }
            EXPECT_TRUE(maxAfter == 0.0f);
            EXPECT_TRUE(!fx.muted && fx.regs[0x03] == 0x5Au && std::fabs(fx.reverbMix - 0.72f) < 1e-6f);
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
        auto selectBankProg = [](qs61::Qs61Board& qs, uint8_t bank, uint8_t prog, double ms = 250.0) {
            const uint8_t msg[5] = { 0xB0u, 0x00u, bank, 0xC0u, prog };
            qs.sendMidi(msg, sizeof(msg));
            qs.runMs(ms);
        };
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

            // A4 & A16: distinct configMode across representative presets and no spurious clip flag across cfg=4
            selectBankProg(qs, 1, 0);   EXPECT_EQ(qs.fxAsic.configMode, 3u); // TrueStereo
            selectBankProg(qs, 1, 24);  EXPECT_EQ(qs.fxAsic.configMode, 2u); // WhitrShade
            selectBankProg(qs, 1, 116); EXPECT_EQ(qs.fxAsic.configMode, 0u); // Clockwork
            selectBankProg(qs, 1, 10);  EXPECT_EQ(qs.fxAsic.configMode, 4u); // Clavitube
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
            qs.noteOnMidi(60, 115, 0); qs.noteOnMidi(64, 115, 0); qs.noteOnMidi(67, 115, 0);
            qs.renderAudioMulti48k(mL.data(), mR.data(), dL.data(), dR.data(), wL.data(), wR.data(), 14400);
            const double hpL = windowRms(dL, 0, 14400);
            const double hpR = windowRms(dR, 0, 14400);
            EXPECT_TRUE(hpL > 0.005 && std::fabs(20.0 * std::log10(hpL / hpR)) < 1.0);
            EXPECT_TRUE(windowRms(wL, 0, 14400) == 0.0 && windowRms(wR, 0, 14400) == 0.0);

            // A4/A5/A6: TrueStereo bus 0 has zero forced chorus wobble and balanced stereo post-release tail
            resetTo(1, 0);
            qs.noteOnMidi(60, 115, 0);
            std::vector<float> tsWetL(14400), tsWetR(14400);
            qs.renderAudioMulti48k(nullptr, nullptr, nullptr, nullptr, tsWetL.data(), tsWetR.data(), 14400);
            qs.noteOffMidi(60, 0);
            std::vector<float> tailL(43200), tailR(43200);
            qs.renderAudioMulti48k(nullptr, nullptr, nullptr, nullptr, tailL.data(), tailR.data(), 43200);
            const double tL = windowRms(tailL, 9600, 38400);
            const double tR = windowRms(tailR, 9600, 38400);
            EXPECT_TRUE(tL > 1e-4 && tR > 1e-4 && std::fabs(20.0 * std::log10(tL / tR)) < 2.5);

            resetTo(1, 0);
            qs.fxAsic.chorusMix = 0.0f;
            qs.noteOnMidi(60, 115, 0);
            std::vector<float> tsNoChL(14400), tsNoChR(14400);
            qs.renderAudioMulti48k(nullptr, nullptr, nullptr, nullptr, tsNoChL.data(), tsNoChR.data(), 14400);
            float maxChDiff = 0.0f;
            for (size_t i = 0; i < 14400; ++i) {
                maxChDiff = std::max(maxChDiff, std::max(std::fabs(tsWetL[i] - tsNoChL[i]), std::fabs(tsWetR[i] - tsNoChR[i])));
            }
            EXPECT_TRUE(maxChDiff < 1e-6f);

            // A8: Triads pass linearly (main == dry + wet, no FxAsic master tanh) with headroom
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

    // 10. Pass 1 FX ASIC regressions (QS61-P1-01 EQ, QS61-P1-02 Delay modes/1199 ms, QS61-P1-03 real-ROM cfg1)
    {
        auto writeMc = [](qs61::AlesisFxAsic& fx, uint8_t slot, uint32_t word) {
            fx.write8(0x00, static_cast<uint8_t>((word >> 8) & 0xFFu));
            fx.write8(0x01, static_cast<uint8_t>(word & 0xFFu));
            fx.write8(0x02, static_cast<uint8_t>((word >> 24) & 0xFFu));
            fx.write8(0x03, static_cast<uint8_t>((word >> 16) & 0xFFu));
            fx.write8(0x04, slot);
        };
        auto encodeTap = [](uint8_t op, uint8_t coeff, uint32_t addr) -> uint32_t {
            const uint8_t b3 = static_cast<uint8_t>((op & 0xF0u) | ((addr >> 16) & 0x0Fu));
            const uint8_t b1 = static_cast<uint8_t>(addr & 0xFFu);
            const uint8_t b0 = static_cast<uint8_t>((addr >> 8) & 0xFFu);
            return (static_cast<uint32_t>(b3) << 24) | (static_cast<uint32_t>(coeff) << 16)
                 | (static_cast<uint32_t>(b1) << 8) | static_cast<uint32_t>(b0);
        };
        auto measureEqDb = [](qs61::AlesisFxAsic& fx, bool nyquist) {
            fx.clearAudioState();
            fx.reverbMix = 0.0f;
            fx.chorusMix = 0.0f;
            fx.delayMix = 0.0f;
            float lastW = 0.0f;
            for (int i = 0; i < 4000; ++i) {
                const float x = nyquist ? ((i & 1) == 0 ? 2.0f : -2.0f) : 2.0f; // directS3=0.5 -> unity 1.0
                float oL = 0.0f, oR = 0.0f, wL = 0.0f, wR = 0.0f;
                fx.processSampleSplit(0.0f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f, x, x, oL, oR, wL, wR);
                lastW = wL;
            }
            return 20.0 * std::log10(std::max(1e-9, static_cast<double>(std::fabs(lastW))));
        };

        // QS61-P1-01: boost-only Lo/Hi EQ across cfg3 and cfg4 + Lo EQ -3 dB pole corners (30..181 Hz)
        {
            static constexpr uint8_t kByteTbl[13] = {
                0x00, 0x1F, 0x42, 0x6A, 0x96, 0xC7, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF
            };
            static constexpr uint16_t kWordTbl[13] = {
                0x0100, 0x0100, 0x0100, 0x0100, 0x0100, 0x0100, 0x0100,
                0x013E, 0x0185, 0x01D3, 0x022C, 0x028F, 0x02FE
            };
            const int loKs[] = { 0, 3, 6, 9, 12 };
            const int hiKs[] = { 0, 3, 6, 7, 8, 9 };

            for (int loIdx = 0; loIdx <= 5; ++loIdx) {
                for (int k : loKs) {
                    qs61::AlesisFxAsic fx;
                    writeMc(fx, 0x77u, 0x00000200u);
                    writeMc(fx, 0x7Au, 0x08000300u);
                    const uint8_t loFreq = static_cast<uint8_t>(~loIdx & 0xFFu);
                    const uint8_t cBoost = static_cast<uint8_t>(((kWordTbl[k] * (loIdx + 1)) + 128) >> 8);
                    writeMc(fx, 0x5Eu, (0x08u << 24) | (static_cast<uint32_t>(cBoost) << 16));
                    writeMc(fx, 0x5Fu, (0x10u << 24) | (static_cast<uint32_t>(loFreq) << 16));
                    writeMc(fx, 0x62u, (0x10u << 24) | (0xD6u << 16));
                    writeMc(fx, 0x64u, (0x08u << 24));
                    writeMc(fx, 0x65u, (0x10u << 24) | (static_cast<uint32_t>(kByteTbl[k]) << 16));
                    writeMc(fx, 0x7Fu, 0x10000000u);

                    const double expectedGain = (kByteTbl[k] < 0xFFu)
                        ? (1.0 + static_cast<double>(kByteTbl[k]) / 256.0)
                        : std::clamp(1.0 + static_cast<double>(cBoost) / static_cast<double>(loIdx + 1), 2.0, 4.0);
                    const double expectedDb = 20.0 * std::log10(expectedGain);
                    const double dcDb = measureEqDb(fx, false);
                    EXPECT_TRUE(std::fabs(dcDb - expectedDb) < 0.1);
                    if (k == 0) {
                        const double nyqDb = measureEqDb(fx, true);
                        EXPECT_TRUE(std::fabs(dcDb) < 0.05 && std::fabs(nyqDb) < 0.05);
                    }
                }
            }

            // Hi EQ cfg3 sweep (k=0,3,6,7,8,9)
            double prevHiDb = -100.0;
            for (int k : hiKs) {
                qs61::AlesisFxAsic fx;
                writeMc(fx, 0x77u, 0x00000200u);
                writeMc(fx, 0x7Au, 0x08000300u);
                writeMc(fx, 0x5Fu, (0x10u << 24) | (0xFFu << 16));
                writeMc(fx, 0x65u, (0x10u << 24));
                writeMc(fx, 0x62u, (0x10u << 24) | (0xD6u << 16));
                const uint8_t op = (k > 6) ? 0x18u : 0x08u;
                const uint8_t cHi = (k > 6) ? kByteTbl[(k - 6) * 2] : kByteTbl[k];
                writeMc(fx, 0x64u, (static_cast<uint32_t>(op) << 24) | (static_cast<uint32_t>(cHi) << 16));
                writeMc(fx, 0x7Fu, 0x10000000u);
                const double gHi = ((op == 0x18u) ? 2.0 : 1.0) + static_cast<double>(cHi) / 256.0;
                const double pHi = static_cast<double>(0xD6) / 256.0;
                const double expectedNyqDb = 20.0 * std::log10(1.0 + (2.0 * pHi / (1.0 + pHi)) * (gHi - 1.0));
                const double nyqDb = measureEqDb(fx, true);
                EXPECT_TRUE(std::fabs(nyqDb - expectedNyqDb) < 0.1);
                EXPECT_TRUE(nyqDb > prevHiDb);
                prevHiDb = nyqDb;
            }

            // cfg4 flat k=0 vs boost k=6/k=9 via small-signal linear overdrive path
            {
                auto measureCfg4Db = [&](uint8_t loCut, uint8_t loBoost, uint8_t hiOp, uint8_t hiCoeff, bool nyquist) {
                    qs61::AlesisFxAsic fx;
                    writeMc(fx, 0x7Au, 0x1000E800u);
                    writeMc(fx, 0x7Cu, 0x00000200u);
                    writeMc(fx, 0x5Eu, 0x10FF2800u); // overdriveMix = 1.0 (linear at x = 0.002)
                    writeMc(fx, 0x61u, 0x10002800u); // leslieMix = 0
                    writeMc(fx, 0x1Bu, 0x00000000u); // reverbMix = 0
                    writeMc(fx, 0x63u, (0x08u << 24) | (static_cast<uint32_t>(loBoost) << 16));
                    writeMc(fx, 0x64u, (0x10u << 24) | (0xFAu << 16)); // loIdx = 5 (~181 Hz, unity = 6)
                    writeMc(fx, 0x67u, (0x10u << 24) | (0xD6u << 16));
                    writeMc(fx, 0x69u, (static_cast<uint32_t>(hiOp) << 24) | (static_cast<uint32_t>(hiCoeff) << 16));
                    writeMc(fx, 0x6Au, (0x10u << 24) | (static_cast<uint32_t>(loCut) << 16));
                    writeMc(fx, 0x7Fu, 0x08000300u);
                    EXPECT_EQ(fx.configMode, 4u);
                    float lastW = 0.0f;
                    for (int i = 0; i < 4000; ++i) {
                        const float x = nyquist ? ((i & 1) == 0 ? 0.002f : -0.002f) : 0.002f;
                        float oL = 0, oR = 0, wL = 0, wR = 0;
                        fx.processSampleSplit(0, 0, x, x, 0, 0, 0, 0, 0, 0, oL, oR, wL, wR);
                        lastW = wL;
                    }
                    return 20.0 * std::log10(std::max(1e-9, static_cast<double>(std::fabs(lastW))));
                };
                const double refDc = measureCfg4Db(0x00u, 0x06u, 0x08u, 0x00u, false);
                const double boost6Dc = measureCfg4Db(0xFFu, 0x06u, 0x08u, 0x00u, false);
                const double boost12Dc = measureCfg4Db(0xFFu, 0x12u, 0x08u, 0x00u, false);
                EXPECT_TRUE(std::fabs((boost6Dc - refDc) - 6.0206) < 0.1);
                EXPECT_TRUE(std::fabs((boost12Dc - refDc) - 12.0412) < 0.1);
                const double refNyq = measureCfg4Db(0x00u, 0x06u, 0x08u, 0x00u, true);
                const double boost9Nyq = measureCfg4Db(0x00u, 0x06u, 0x18u, 0xFFu, true);
                const double pHi = static_cast<double>(0xD6) / 256.0;
                const double exp9NyqDb = 20.0 * std::log10(1.0 + (2.0 * pHi / (1.0 + pHi)) * (2.0 + 255.0 / 256.0 - 1.0));
                EXPECT_TRUE(std::fabs((boost9Nyq - refNyq) - exp9NyqDb) < 0.1);
                // Check Lo EQ corner via cfg3 sine sweep at loIdx=0 (~30 Hz) and loIdx=5 (~181 Hz)
                auto measureLpExcess = [&](int loIdx, double freqHz) {
                    qs61::AlesisFxAsic f;
                    writeMc(f, 0x77u, 0x00000200u);
                    writeMc(f, 0x7Au, 0x08000300u);
                    writeMc(f, 0x5Eu, (0x08u << 24) | (static_cast<uint32_t>(loIdx + 1) << 16));
                    writeMc(f, 0x5Fu, (0x10u << 24) | (static_cast<uint32_t>(~loIdx & 0xFFu) << 16));
                    writeMc(f, 0x62u, (0x10u << 24) | (0xD6u << 16));
                    writeMc(f, 0x64u, (0x08u << 24));
                    writeMc(f, 0x65u, (0x10u << 24) | (0xFFu << 16)); // loGain = 2.0 (+1.0 excess LP)
                    writeMc(f, 0x7Fu, 0x10000000u);
                    f.reverbMix = 0.0f; f.chorusMix = 0.0f; f.delayMix = 0.0f;
                    double num = 0.0, den = 0.0;
                    for (int i = 0; i < 24000; ++i) {
                        const double s = std::sin(2.0 * 3.14159265358979323846 * freqHz * i / 48000.0);
                        float oL = 0, oR = 0, wL = 0, wR = 0;
                        f.processSampleSplit(0, 0, 0, 0, 0, 0, 0, 0, static_cast<float>(2.0 * s), static_cast<float>(2.0 * s), oL, oR, wL, wR);
                        if (i >= 12000) {
                            const double ex = static_cast<double>(wL) - s;
                            num += ex * ex;
                            den += s * s;
                        }
                    }
                    return std::sqrt(num / std::max(1e-12, den));
                };
                const double ex0 = measureLpExcess(0, 29.9);
                const double ex5 = measureLpExcess(5, 181.2);
                EXPECT_TRUE(std::fabs(ex0 - 0.7071) < 0.04);
                EXPECT_TRUE(std::fabs(ex5 - 0.7071) < 0.04);
            }
        }

        // QS61-P1-02: 1199 ms delay (57,552 samples), mono equality (no 2/3x R), stereo independence, ping-pong crossfeed
        {
            qs61::AlesisFxAsic fx1199;
            writeMc(fx1199, 0x00u, 0xD0000400u);
            writeMc(fx1199, 0x01u, encodeTap(0x10u, 0x80u, 0x000500u + 57552u));
            writeMc(fx1199, 0x02u, 0x08000005u);
            writeMc(fx1199, 0x03u, encodeTap(0x40u, 0xFFu, 0x000500u + 57552u));
            writeMc(fx1199, 0x0Du + 0x04u, 0x95002D22u);
            writeMc(fx1199, 0x0Du + 0x06u, 0xD9006E21u);
            writeMc(fx1199, 0x38u + 0x04u, 0x96003D99u);
            writeMc(fx1199, 0x38u + 0x06u, 0xDA007E98u);
            writeMc(fx1199, 0x5Fu, encodeTap(0x10u, 0xFFu, 0x000500u + 57552u));
            writeMc(fx1199, 0x7Cu, 0x00FF0200u);
            writeMc(fx1199, 0x7Fu, 0x08000300u);
            EXPECT_EQ(fx1199.configMode, 1u);
            EXPECT_EQ(fx1199.delaySamplesL, 57552);
            EXPECT_EQ(fx1199.delaySamplesR, 57552);
            int peakIdx = -1;
            float peakVal = 0.0f;
            for (int i = 0; i < 60000; ++i) {
                const float imp = (i == 0) ? 1.0f : 0.0f;
                float oL = 0, oR = 0, wL = 0, wR = 0;
                fx1199.processSampleSplit(0, 0, imp, imp, 0, 0, 0, 0, 0, 0, oL, oR, wL, wR);
                if (i >= 1000 && std::fabs(wL) > peakVal) { peakVal = std::fabs(wL); peakIdx = i; }
            }
            EXPECT_EQ(peakIdx, 57552);

            auto makeCfg0Delay = [&](uint32_t w0C, uint32_t w0E) {
                qs61::AlesisFxAsic f;
                writeMc(f, 0x6Au, 0x10002000u);
                writeMc(f, 0x6Bu, 0x10FF2000u);
                writeMc(f, 0x0Cu, w0C);
                writeMc(f, 0x0Eu, w0E);
                writeMc(f, 0x7Au, 0x10000100u);
                writeMc(f, 0x7Cu, 0x00000200u);
                writeMc(f, 0x7Fu, 0x08000300u);
                f.reverbMix = 0.0f;
                f.chorusMix = 0.0f;
                return f;
            };
            // Mono d=600: equal L/R at 600, zero at 400 (no fabricated 2/3x right tap)
            {
                auto fm = makeCfg0Delay(encodeTap(0x10u, 0x80u, 0x000D00u + 600u), 0x10000000u);
                EXPECT_EQ(fm.delaySamplesL, 600);
                EXPECT_EQ(fm.delaySamplesR, 600);
                float rAt400 = 0.0f, lAt600 = 0.0f, rAt600 = 0.0f;
                for (int i = 0; i < 700; ++i) {
                    const float imp = (i == 0) ? 1.0f : 0.0f;
                    float oL = 0, oR = 0, wL = 0, wR = 0;
                    fm.processSampleSplit(0, 0, imp, imp, 0, 0, 0, 0, 0, 0, oL, oR, wL, wR);
                    if (i == 400) rAt400 = wR;
                    if (i == 600) { lAt600 = wL; rAt600 = wR; }
                }
                EXPECT_TRUE(std::fabs(rAt400) < 1e-6f && std::fabs(lAt600 - 1.0f) < 1e-5f && std::fabs(rAt600 - 1.0f) < 1e-5f);
            }
            // Stereo dL=500, dR=800: independent L->L and R->R
            {
                auto fs = makeCfg0Delay(encodeTap(0x90u, 0x80u, 0x000D00u + 500u),
                                        encodeTap(0x40u, 0x80u, 0x000D00u + 0x5460u + 800u));
                EXPECT_EQ(fs.delaySamplesL, 500);
                EXPECT_EQ(fs.delaySamplesR, 800);
                float maxR = 0.0f, l500 = 0.0f, l1000 = 0.0f;
                for (int i = 0; i < 1200; ++i) {
                    const float impL = (i == 0) ? 1.0f : 0.0f;
                    float oL = 0, oR = 0, wL = 0, wR = 0;
                    fs.processSampleSplit(0, 0, impL, 0.0f, 0, 0, 0, 0, 0, 0, oL, oR, wL, wR);
                    maxR = std::max(maxR, std::fabs(wR));
                    if (i == 500) l500 = wL;
                    if (i == 1000) l1000 = wL;
                }
                EXPECT_TRUE(maxR < 1e-6f && l500 > 0.9f && l1000 > 0.4f);
            }
            // Ping-pong d0=1000, dBounce=500: L at 500, R at 1000, L at 1500
            {
                auto fp = makeCfg0Delay(encodeTap(0x90u, 0x80u, 0x000D00u + 1000u),
                                        encodeTap(0x30u, 0xFFu, 0x000D00u + 500u));
                EXPECT_EQ(fp.delaySamplesL, 500);
                EXPECT_EQ(fp.delaySamplesR, 500);
                float l500 = 0.0f, r500 = 0.0f, l1000 = 0.0f, r1000 = 0.0f, l1500 = 0.0f;
                for (int i = 0; i < 1600; ++i) {
                    const float impL = (i == 0) ? 1.0f : 0.0f;
                    float oL = 0, oR = 0, wL = 0, wR = 0;
                    fp.processSampleSplit(0, 0, impL, 0.0f, 0, 0, 0, 0, 0, 0, oL, oR, wL, wR);
                    if (i == 500) { l500 = wL; r500 = wR; }
                    if (i == 1000) { l1000 = wL; r1000 = wR; }
                    if (i == 1500) l1500 = wL;
                }
                EXPECT_TRUE(l500 > 0.9f && std::fabs(r500) < 1e-6f
                            && std::fabs(l1000) < 1e-6f && r1000 > 0.4f && l1500 > 0.15f);
            }
        }

        // QS61-P1-03: real-ROM cfg1 (2 REVRBS) including 47-slot Gate/Reverse and >1000 ms delay
        {
            qs61::Qs61Board qs;
            qs.loadRom(rom.data(), rom.size());
            qs.setTurboMidi(true);
            qs.runMs(1100.0);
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
            for (int i = 0; i < 6 && qs.fxAsic.configMode != 1u; ++i) {
                pressBtn(qs, qs.fxAsic.configMode == 0u ? qs61::ButtonId::VALUE_UP : qs61::ButtonId::VALUE_DOWN);
                waitFx();
            }
            EXPECT_EQ(qs.fxAsic.configMode, 1u);
            const uint16_t fxPtr = static_cast<uint16_t>((static_cast<uint16_t>(qs.sram[0x00F8]) << 8) | qs.sram[0x00F9]);
            qs.sram[fxPtr + 1] = 119; // 1190 ms -> 57,120 samples (> 48,000)
            qs.sram[fxPtr + 2] = 0;
            qs.sram[fxPtr + 3] = 60;
            qs.sram[fxPtr + 5] = 80;
            qs.sram[fxPtr + 11] = 5;  // Gate (47 slots)
            qs.sram[fxPtr + 27] = 6;  // Reverse (47 slots)
            qs.sram[fxPtr + 34] = 85; // Reverb B decay
            qs.sram[fxPtr + 38] = 60; // Reverb B mix
            pressBtn(qs, qs61::ButtonId::VALUE_UP); waitFx();
            pressBtn(qs, qs61::ButtonId::VALUE_DOWN); waitFx();
            EXPECT_EQ(qs.fxAsic.configMode, 1u);
            EXPECT_EQ(qs.fxAsic.delaySamplesL, 57120);
            EXPECT_EQ(qs.fxAsic.delaySamplesR, 57120);
            // Distinct A vs B mix/tails when exciting bus 0 (RevA) vs bus 2 (RevB)
            qs.fxAsic.clearAudioState();
            double eA = 0.0, eB = 0.0;
            for (int i = 0; i < 8000; ++i) {
                const float imp = (i == 0) ? 1.0f : 0.0f;
                float oL = 0, oR = 0, wL = 0, wR = 0;
                qs.fxAsic.processSampleSplit(0, 0, imp, imp, 0, 0, 0, 0, 0, 0, oL, oR, wL, wR);
                eA += static_cast<double>(wL) * wL + static_cast<double>(wR) * wR;
            }
            qs.fxAsic.clearAudioState();
            for (int i = 0; i < 8000; ++i) {
                const float imp = (i == 0) ? 1.0f : 0.0f;
                float oL = 0, oR = 0, wL = 0, wR = 0;
                qs.fxAsic.processSampleSplit(0, 0, 0, 0, 0, 0, imp, imp, 0, 0, oL, oR, wL, wR);
                eB += static_cast<double>(wL) * wL + static_cast<double>(wR) * wR;
            }
            EXPECT_TRUE(eB > 0.01 && eB > eA * 2.0);
        }
    }

    if (gFailures == 0) {
        std::printf("test_qs61_hw: ALL 10 REAL-ROM HARDWARE & ACOUSTIC TESTS PASSED\n");
        return 0;
    }
    std::printf("test_qs61_hw: %d FAILURES\n", gFailures);
    return 1;
}
