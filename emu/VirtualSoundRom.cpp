#include "VirtualSoundRom.h"
#include <algorithm>
#include <array>
#include <cctype>
#include <cmath>
#include <cstring>

namespace qs61 {

namespace {

constexpr double kPi = 3.14159265358979323846;
constexpr double kTwoPi = 6.28318530717958647692;
constexpr double kSampleRate = 48000.0;

struct WaveCatalogEntry {
    const char* name;
    WaveTimbre timbre;
    bool stereoRight;
};

// Official 1-based Alesis QS6.1 Group 0 (Piano) 50-wave catalog (verified against EPROM presets & Alesis manual!)
const std::array<WaveCatalogEntry, 50> kPianoCatalog = {{
    { "GrndPianoL", WaveTimbre::PianoGrandL,   false }, // 1
    { "GrndPianoR", WaveTimbre::PianoGrandR,   true  }, // 2 (also EPROM 0x010002 override)
    { "DarkPno1 L", WaveTimbre::PianoDarkL,    false }, // 3
    { "DarkPno1 R", WaveTimbre::PianoDarkR,    true  }, // 4
    { "DarkPno2 L", WaveTimbre::PianoDarkL,    false }, // 5
    { "DarkPno2 R", WaveTimbre::PianoDarkR,    true  }, // 6
    { "DarkPno3 L", WaveTimbre::PianoDarkL,    false }, // 7
    { "DarkPno3 R", WaveTimbre::PianoDarkR,    true  }, // 8
    { "BritePno1L", WaveTimbre::PianoBriteL,   false }, // 9
    { "BritePno1R", WaveTimbre::PianoBriteR,   true  }, // 10
    { "BritePno2L", WaveTimbre::PianoBriteL,   false }, // 11
    { "BritePno2R", WaveTimbre::PianoBriteR,   true  }, // 12
    { "BritePno3L", WaveTimbre::PianoBriteL,   false }, // 13
    { "BritePno3R", WaveTimbre::PianoBriteR,   true  }, // 14
    { "NoHammer L", WaveTimbre::PianoNoHammer, false }, // 15
    { "NoHammer R", WaveTimbre::PianoNoHammer, true  }, // 16
    { "SoftPianoL", WaveTimbre::PianoSoft,     false }, // 17
    { "SoftPianoR", WaveTimbre::PianoSoft,     true  }, // 18
    { "VeloPianoL", WaveTimbre::PianoGrandL,   false }, // 19
    { "VeloPianoR", WaveTimbre::PianoGrandR,   true  }, // 20
    { "TapPiano L", WaveTimbre::PianoTap,      false }, // 21
    { "TapPiano R", WaveTimbre::PianoTap,      true  }, // 22
    { "E Spinet 1", WaveTimbre::Spinet,        false }, // 23
    { "E Spinet 2", WaveTimbre::Spinet,        true  }, // 24 (Titanium88)
    { "Toy Pno L ", WaveTimbre::ToyPiano,      false }, // 25
    { "Toy Pno R ", WaveTimbre::ToyPiano,      true  }, // 26
    { "KeyTrack1 ", WaveTimbre::PianoGrandL,   false }, // 27
    { "KeyTrack2 ", WaveTimbre::PianoGrandR,   true  }, // 28
    { "Stretch L ", WaveTimbre::PianoStretch,  false }, // 29
    { "Stretch R ", WaveTimbre::PianoStretch,  true  }, // 30
    { "PianoWaveL", WaveTimbre::PianoGrandL,   false }, // 31
    { "PianoWaveR", WaveTimbre::PianoGrandR,   true  }, // 32
    { "BriteRoads", WaveTimbre::RhodesBrite,   false }, // 33
    { "Dark Roads", WaveTimbre::RhodesDark,    false }, // 34
    { "Soft Roads", WaveTimbre::RhodesSoft,    false }, // 35
    { "VeloRoads1", WaveTimbre::RhodesBrite,   false }, // 36 (Rayz Roadz)
    { "VeloRoads2", WaveTimbre::RhodesDark,    true  }, // 37
    { "VeloRoads3", WaveTimbre::RhodesSoft,    false }, // 38
    { "Wurly     ", WaveTimbre::Wurly,         false }, // 39 (ClascWurly)
    { "VeloWurly1", WaveTimbre::Wurly,         false }, // 40
    { "VeloWurly2", WaveTimbre::Wurly,         true  }, // 41
    { "FM Piano  ", WaveTimbre::FmPiano,       false }, // 42
    { "FM Tines  ", WaveTimbre::FmTines,       false }, // 43 (QS Tines)
    { "Soft Tines", WaveTimbre::FmTines,       true  }, // 44
    { "VelAtkTine", WaveTimbre::FmTines,       false }, // 45
    { "Vel FM Pno", WaveTimbre::FmPiano,       true  }, // 46
    { "BrtRdsWave", WaveTimbre::RhodesBrite,   false }, // 47
    { "DrkRdsWave", WaveTimbre::RhodesDark,    false }, // 48
    { "SftRdsWave", WaveTimbre::RhodesSoft,    false }, // 49
    { "Wurly Wave", WaveTimbre::Wurly,         false }, // 50
}};

// Group 1 (Chrmtc, 21 waves)
const std::array<WaveCatalogEntry, 21> kChrmtcCatalog = {{
    { "Clavinet  ", WaveTimbre::Clavinet,     false }, // 1 (Real Clav)
    { "VelAtkClav", WaveTimbre::Clavinet,     true  }, // 2
    { "ClavntWave", WaveTimbre::Clavinet,     false }, // 3
    { "Harpsicord", WaveTimbre::Harpsichord,  false }, // 4 (TrueHarpsi)
    { "VAtkHarpsi", WaveTimbre::Harpsichord,  true  }, // 5
    { "HarpsiWave", WaveTimbre::Harpsichord,  false }, // 6
    { "Marimba Hd", WaveTimbre::Marimba,      false }, // 7
    { "Marimba Sf", WaveTimbre::Marimba,      false }, // 8
    { "MarimbaVel", WaveTimbre::Marimba,      false }, // 9 (BriteMarim)
    { "Xylophone ", WaveTimbre::Xylophone,    false }, // 10
    { "Vibes     ", WaveTimbre::Vibes,        false }, // 11
    { "Vibes Soft", WaveTimbre::Vibes,        true  }, // 12
    { "VibesWave ", WaveTimbre::Vibes,        false }, // 13 (EPROM override)
    { "Celesta   ", WaveTimbre::Celesta,      false }, // 14
    { "Glockenspl", WaveTimbre::Glockenspiel, false }, // 15 (Basic Bell)
    { "TubulrBell", WaveTimbre::TubularBell,  false }, // 16 (ClockTower)
    { "TubulrWave", WaveTimbre::TubularBell,  true  }, // 17
    { "TubWv/Null", WaveTimbre::TubularBell,  false }, // 18
    { "FMTblrBell", WaveTimbre::TubularBell,  false }, // 19
    { "FMTblrSft ", WaveTimbre::Celesta,      true  }, // 20
    { "FMTub/Null", WaveTimbre::TubularBell,  false }, // 21 (EPROM override)
}};

// Group 2 (Organ, 25 waves)
const std::array<WaveCatalogEntry, 25> kOrganCatalog = {{
    { "FullDrwbr1", WaveTimbre::OrganB3Full, false }, // 1
    { "FullDrwbr2", WaveTimbre::OrganB3Full, true  }, // 2
    { "Rock Organ", WaveTimbre::OrganRock,   false }, // 3
    { "RockOrg 2 ", WaveTimbre::OrganRock,   true  }, // 4
    { "Jazz Organ", WaveTimbre::OrganJazz,   false }, // 5
    { "Gospel B3 ", WaveTimbre::OrganB3Full, false }, // 6
    { "Perc Organ", WaveTimbre::OrganB3Perc, false }, // 7
    { "3rdPercOrg", WaveTimbre::OrganB3Perc, true  }, // 8
    { "2ndPercOrg", WaveTimbre::OrganB3Perc, false }, // 9
    { "Rotary B3 ", WaveTimbre::OrganRock,   false }, // 10
    { "ClickOrgan", WaveTimbre::OrganB3Perc, false }, // 11
    { "B3 Lower  ", WaveTimbre::OrganJazz,   false }, // 12
    { "ComboOrg 1", WaveTimbre::OrganRock,   false }, // 13
    { "ComboOrg 2", WaveTimbre::OrganRock,   true  }, // 14
    { "Pipe Organ", WaveTimbre::OrganPipe,   false }, // 15
    { "ChurchOrg ", WaveTimbre::OrganPipe,   true  }, // 16
    { "Reed Organ", WaveTimbre::OrganPipe,   false }, // 17
    { "Accordion ", WaveTimbre::Accordion,   false }, // 18 (FrAccrdian)
    { "B3 Drawbar", WaveTimbre::OrganB3Full, false }, // 19
    { "Harmonica ", WaveTimbre::Accordion,   true  }, // 20
    { "Bandoneon ", WaveTimbre::Accordion,   false }, // 21
    { "Cathedral ", WaveTimbre::OrganPipe,   false }, // 22
    { "Soft Organ", WaveTimbre::OrganJazz,   false }, // 23
    { "Drive B3  ", WaveTimbre::OrganRock,   false }, // 24
    { "Organ Wave", WaveTimbre::OrganB3Full, false }, // 25
}};

WaveCatalogEntry lookupCatalog(int groupId, int waveIdx1Based) {
    const int idx = std::max(0, waveIdx1Based - 1);
    switch (groupId) {
        case 0:
            if (idx < static_cast<int>(kPianoCatalog.size())) return kPianoCatalog[static_cast<size_t>(idx)];
            return { "PianoWave ", WaveTimbre::PianoGrandL, (idx & 1) != 0 };
        case 1:
            if (idx < static_cast<int>(kChrmtcCatalog.size())) return kChrmtcCatalog[static_cast<size_t>(idx)];
            return { "Vibes     ", WaveTimbre::Vibes, false };
        case 2:
            if (idx < static_cast<int>(kOrganCatalog.size())) return kOrganCatalog[static_cast<size_t>(idx)];
            return { "B3 Organ  ", WaveTimbre::OrganB3Full, false };
        case 3: { // Guitar (28)
            static constexpr WaveCatalogEntry kG[] = {
                { "SteelGuitr", WaveTimbre::SteelGuitar, false },
                { "NylonGuitr", WaveTimbre::NylonGuitar, false },
                { "Nylon/Harm", WaveTimbre::NylonGuitar, true  },
                { "Nylon/Harp", WaveTimbre::Harp,        false },
                { "12StrGuitr", WaveTimbre::SteelGuitar, true  },
                { "DistGuitar", WaveTimbre::DistGuitar,  false },
                { "JazzGuitr ", WaveTimbre::CleanGuitar, false },
                { "CleanStrat", WaveTimbre::CleanGuitar, true  },
                { "MutedGuitr", WaveTimbre::MutedGuitar, false },
                { "OverdrvGtr", WaveTimbre::OverdriveGuitar, false },
            };
            if (idx >= 16 && idx <= 20) return { "PowerGuitr", WaveTimbre::DistGuitar, (idx & 1) != 0 };
            return kG[idx % 10];
        }
        case 4: { // Bass (34)
            static constexpr WaveCatalogEntry kB[] = {
                { "Slap Bass ", WaveTimbre::SlapBass,     false },
                { "Pop Bass  ", WaveTimbre::SlapBass,     true  },
                { "Pick Bass ", WaveTimbre::PickBass,     false },
                { "FingerBass", WaveTimbre::FingerBass,   false },
                { "FretlessBs", WaveTimbre::FretlessBass, false },
                { "Moog Bass ", WaveTimbre::SynthBass,    false },
                { "SynthBass1", WaveTimbre::SynthBass,    false },
                { "Acid Bass ", WaveTimbre::SynthBass,    true  },
                { "UprightBs ", WaveTimbre::UprightBass,  false },
                { "DeepSubBs ", WaveTimbre::SynthBass,    false },
            };
            if (idx >= 17 && idx <= 27) return { "UprightBs ", WaveTimbre::UprightBass, (idx & 1) != 0 };
            if (idx >= 6 && idx <= 12) return { "SynthBass ", WaveTimbre::SynthBass, (idx & 1) != 0 };
            return kB[idx % 10];
        }
        case 5: { // String (15)
            static constexpr WaveCatalogEntry kS[] = {
                { "WarmStrngs", WaveTimbre::StringsEnsemble, false },
                { "SlowStrngs", WaveTimbre::StringsEnsemble, true  },
                { "FastStrngs", WaveTimbre::StringsEnsemble, false },
                { "OrcStrings", WaveTimbre::StringsEnsemble, true  },
                { "SoloViolin", WaveTimbre::StringsSolo,     false },
                { "SoloCello ", WaveTimbre::StringsSolo,     true  },
                { "MarcatoStr", WaveTimbre::StringsEnsemble, false },
                { "Pizzicato ", WaveTimbre::Pizzicato,       false }, // W08 (Pizz Pluck!)
                { "Harp Pluck", WaveTimbre::Harp,            false },
                { "SynthStrng", WaveTimbre::WarmPad,         false },
            };
            return kS[idx % 10];
        }
        case 6: { // Brass (9)
            static constexpr WaveCatalogEntry kBr[] = {
                { "BrassSect ", WaveTimbre::BrassSection, false }, // W01 (Pop Brass)
                { "BrassFall ", WaveTimbre::BrassSection, true  },
                { "Trombone  ", WaveTimbre::FrenchHorn,   false },
                { "Trumpet   ", WaveTimbre::Trumpet,      false }, // W04 (ClsclTrmpt)
                { "Flugelhorn", WaveTimbre::Trumpet,      true  },
                { "FrenchHorn", WaveTimbre::FrenchHorn,   false },
                { "Tuba      ", WaveTimbre::FrenchHorn,   false },
                { "SynthBrass", WaveTimbre::SynthBrass,   false }, // W08 (Dual Horns)
                { "WarmBrass ", WaveTimbre::BrassSection, false },
            };
            return kBr[idx % 9];
        }
        case 7: { // Wdwind (19)
            static constexpr WaveCatalogEntry kW[] = {
                { "ConcertFlt", WaveTimbre::Flute,     false },
                { "Pan Flute ", WaveTimbre::Flute,     true  },
                { "Clarinet  ", WaveTimbre::Clarinet,  false },
                { "Oboe      ", WaveTimbre::Saxophone, false },
                { "Alto Sax  ", WaveTimbre::Saxophone, false },
                { "Tenor Sax ", WaveTimbre::Saxophone, true  },
            };
            return kW[idx % 6];
        }
        case 8: { // Synth (51)
            static constexpr WaveCatalogEntry kSy[] = {
                { "Warm Pad  ", WaveTimbre::WarmPad,     false },
                { "SuperSaw  ", WaveTimbre::SuperSaw,    false },
                { "PolySynth ", WaveTimbre::AnalogSaw,   false },
                { "Pulse Lead", WaveTimbre::PwmPulse,    false },
                { "Sync Lead ", WaveTimbre::SyncLead,    false },
                { "Soft Rez  ", WaveTimbre::SoftRez,     false },
                { "Soft Chirp", WaveTimbre::SoftChirp,   false },
                { "Glass Pad ", WaveTimbre::DigitalBell, false },
            };
            if (waveIdx1Based == 39) return { "Fat Mini  ", WaveTimbre::SuperSaw, false };
            if (waveIdx1Based == 50) return { "Soft Chirp", WaveTimbre::SoftChirp, false };
            if (waveIdx1Based == 51) return { "Soft Rez  ", WaveTimbre::SoftRez, false };
            return kSy[idx % 8];
        }
        case 9: { // Wave (69)
            static constexpr WaveCatalogEntry kWv[] = {
                { "DigitalBel", WaveTimbre::DigitalBell,  false },
                { "Saw Wave  ", WaveTimbre::AnalogSaw,    false },
                { "SquareWave", WaveTimbre::PwmPulse,     false },
                { "Triangle  ", WaveTimbre::TriangleWave, false },
                { "Sine Wave ", WaveTimbre::SineWave,     false },
                { "FormantWv ", WaveTimbre::FormantWave,  false },
                { "ResoWave  ", WaveTimbre::SoftRez,      false },
                { "Sync Wave ", WaveTimbre::SyncLead,     false },
            };
            return kWv[idx % 8];
        }
        case 10: return { "Noise FX  ", WaveTimbre::NoiseWind, false };
        case 11: return (idx & 1) ? WaveCatalogEntry{ "Choir Ooh ", WaveTimbre::ChoirOoh, true }
                                  : WaveCatalogEntry{ "Choir Aah ", WaveTimbre::ChoirAah, false };
        case 12: { // Ethnic (16)
            static constexpr WaveCatalogEntry kEt[] = {
                { "Sitar     ", WaveTimbre::Sitar, false },
                { "SitarDrone", WaveTimbre::Sitar, true  },
                { "Koto      ", WaveTimbre::Koto,  false },
                { "Shamisen  ", WaveTimbre::Koto,  true  },
                { "Shakuhachi", WaveTimbre::Flute, false },
            };
            return kEt[idx % 5];
        }
        case 13: { // Drums (82)
            const int m = idx % 6;
            if (m == 0) return { "StudioKick", WaveTimbre::DrumKick, false };
            if (m == 1) return { "TightSnare", WaveTimbre::DrumSnare, false };
            if (m == 2) return { "ClosedHat ", WaveTimbre::DrumHatClosed, false };
            if (m == 3) return { "Open Hat  ", WaveTimbre::DrumHatOpen, false };
            if (m == 4) return { "StudioTom ", WaveTimbre::DrumTom, false };
            return { "CrashCym  ", WaveTimbre::DrumCrash, false };
        }
        case 14: return { "PercHit   ", WaveTimbre::DrumPerc, false };
        case 15: return { "Snd FX    ", WaveTimbre::SfxSweep, false };
        case 24:
        case 61: return { "RhythmLoop", WaveTimbre::HatBeatLoop, false };
        case 48: return { "DM5 Kick  ", WaveTimbre::DrumKick, false };
        case 49: return { "DM5 Snare ", WaveTimbre::DrumSnare, false };
        case 50: return { "DM5 Tom   ", WaveTimbre::DrumTom, false };
        case 51: return (idx % 3 == 0) ? WaveCatalogEntry{ "ClosedHat ", WaveTimbre::DrumHatClosed, false }
                      : (idx % 3 == 1) ? WaveCatalogEntry{ "Open Hat  ", WaveTimbre::DrumHatOpen, false }
                                       : WaveCatalogEntry{ "Crash 16  ", WaveTimbre::DrumCrash, false };
        case 52: return { "PercHit   ", WaveTimbre::DrumPerc, false };
        case 53: return { "SFX Hit   ", WaveTimbre::SfxSweep, false };
        case 54: return { "DrumWave  ", WaveTimbre::TubularBell, false };
        default: return { "SynthWave ", WaveTimbre::AnalogSaw, false };
    }
}

bool isOneShotGroup(int groupId) {
    return groupId == 13 || groupId == 14 || groupId == 15
        || (groupId >= 48 && groupId <= 54);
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

double midiToHz(double midiNote) {
    return 440.0 * std::pow(2.0, (midiNote - 69.0) / 12.0);
}

// Compute the exact seamless loop period (in samples) locked to the zone's fundamental frequency
void computeSampleTiming(WaveTimbre timbre, double rootMidi, bool isOneShot, uint32_t& outLen, uint32_t& outLoopOff) {
    if (isOneShot || timbre == WaveTimbre::DrumKick || timbre == WaveTimbre::DrumSnare
        || timbre == WaveTimbre::DrumTom || timbre == WaveTimbre::DrumHatClosed
        || timbre == WaveTimbre::DrumHatOpen || timbre == WaveTimbre::DrumCrash
        || timbre == WaveTimbre::DrumPerc) {
        const uint32_t len = (timbre == WaveTimbre::DrumCrash || timbre == WaveTimbre::DrumHatOpen) ? 36000u : 18000u;
        outLen = len;
        outLoopOff = len - 4u; // <= 8 samples triggers firmware one-shot!
        return;
    }

    const double f0 = std::clamp(midiToHz(rootMidi), 27.5, 4200.0);
    const double period = kSampleRate / f0;

    // Decaying acoustic/plucked instruments get a full 1.8 - 2.2 second evolving sample before a warm crossfaded loop!
    bool longAcoustic = (timbre == WaveTimbre::PianoGrandL || timbre == WaveTimbre::PianoGrandR
                      || timbre == WaveTimbre::PianoDarkL || timbre == WaveTimbre::PianoDarkR
                      || timbre == WaveTimbre::PianoBriteL || timbre == WaveTimbre::PianoBriteR
                      || timbre == WaveTimbre::PianoNoHammer || timbre == WaveTimbre::PianoSoft
                      || timbre == WaveTimbre::PianoTap || timbre == WaveTimbre::Spinet
                      || timbre == WaveTimbre::ToyPiano || timbre == WaveTimbre::PianoStretch
                      || timbre == WaveTimbre::RhodesBrite || timbre == WaveTimbre::RhodesDark
                      || timbre == WaveTimbre::RhodesSoft || timbre == WaveTimbre::Wurly
                      || timbre == WaveTimbre::FmPiano || timbre == WaveTimbre::FmTines
                      || timbre == WaveTimbre::Clavinet || timbre == WaveTimbre::Harpsichord
                      || timbre == WaveTimbre::Marimba || timbre == WaveTimbre::Vibes
                      || timbre == WaveTimbre::Xylophone || timbre == WaveTimbre::Celesta
                      || timbre == WaveTimbre::TubularBell || timbre == WaveTimbre::Glockenspiel
                      || timbre == WaveTimbre::NylonGuitar || timbre == WaveTimbre::SteelGuitar
                      || timbre == WaveTimbre::CleanGuitar || timbre == WaveTimbre::MutedGuitar
                      || timbre == WaveTimbre::OverdriveGuitar || timbre == WaveTimbre::DistGuitar
                      || timbre == WaveTimbre::Harp || timbre == WaveTimbre::Sitar || timbre == WaveTimbre::Koto
                      || timbre == WaveTimbre::UprightBass || timbre == WaveTimbre::FingerBass
                      || timbre == WaveTimbre::PickBass || timbre == WaveTimbre::SlapBass
                      || timbre == WaveTimbre::Pizzicato);

    if (longAcoustic) {
        // 1.45 s natural acoustic attack & decay + ~0.45 s seamless crossfaded warm sustain loop
        const uint32_t targetAttack = 69600u;
        const int loopCycles = std::max(8, static_cast<int>(std::lround(21600.0 / period)));
        const uint32_t loopLen = static_cast<uint32_t>(std::clamp(static_cast<int>(std::lround(loopCycles * period)), 512, 32768));
        outLoopOff = targetAttack;
        outLen = targetAttack + loopLen;
    } else {
        // Sustained instruments (Strings, Brass, Organ, Woodwinds, Synths, Pads, Choir):
        // 0.35 s expressive attack + 0.75 s lush ensemble/chorused seamless loop
        const uint32_t targetAttack = 16800u;
        const int loopCycles = std::max(12, static_cast<int>(std::lround(36000.0 / period)));
        const uint32_t loopLen = static_cast<uint32_t>(std::clamp(static_cast<int>(std::lround(loopCycles * period)), 1024, 44000));
        outLoopOff = targetAttack;
        outLen = targetAttack + loopLen;
    }
}

// Karplus-Strong / Waveguide plucked string generator (Guitars, Harp, Harpsichord, Clavinet, Basses, Sitar)
void synthPluckedString(
    std::vector<double>& buf,
    double f0,
    double damp,
    double brightness,
    double pluckPos,
    double bodyResHz,
    double bodyMix,
    double fuzz,
    uint32_t& rng) {

    auto nextNoise = [&]() -> double {
        rng = rng * 1664525u + 1013904223u;
        return (static_cast<double>(rng >> 16) / 32768.0) - 1.0;
    };

    const double exactDelay = std::clamp(kSampleRate / f0 - 0.5, 4.0, 2200.0);
    const int dInt = static_cast<int>(std::floor(exactDelay));
    const double dFrac = exactDelay - static_cast<double>(dInt);
    const int ringSize = dInt + 4;
    std::vector<double> ring(static_cast<size_t>(ringSize), 0.0);

    // Excite string with lowpass-shaped noise burst + comb notch at pluckPos (0.1..0.45 of string length)
    const int combTap = std::max(1, static_cast<int>(std::lround(exactDelay * pluckPos)));
    double lp = 0.0;
    double mean = 0.0;
    for (int i = 0; i < dInt; ++i) {
        const double n = nextNoise();
        lp = lp * (1.0 - brightness) + n * brightness;
        ring[static_cast<size_t>(i)] = lp;
        mean += lp;
    }
    mean /= std::max(1, dInt);
    for (int i = 0; i < dInt; ++i) ring[static_cast<size_t>(i)] -= mean;
    // Apply pluck-position comb filtering for authentic guitar/clavinet woody hollowness
    std::vector<double> combed(static_cast<size_t>(dInt), 0.0);
    for (int i = 0; i < dInt; ++i) {
        combed[static_cast<size_t>(i)] = ring[static_cast<size_t>(i)] - 0.65 * ring[static_cast<size_t>((i + combTap) % dInt)];
    }
    for (int i = 0; i < dInt; ++i) ring[static_cast<size_t>(i)] = combed[static_cast<size_t>(i)];

    // Simple resonant body biquad (adds warm acoustic guitar / upright bass wood box resonance)
    const double bw = kTwoPi * bodyResHz / kSampleRate;
    const double r = 0.96;
    const double a1 = -2.0 * r * std::cos(bw);
    const double a2 = r * r;
    double by1 = 0.0, by2 = 0.0;

    int wIdx = 0;
    double prevFilt = 0.0;
    const double alpha = (1.0 - dFrac) / (1.0 + dFrac); // 1st-order allpass fractional delay
    double apState = 0.0;

    for (size_t i = 0; i < buf.size(); ++i) {
        const int rIdx = (wIdx - dInt + ringSize) % ringSize;
        const int rIdxPrev = (rIdx - 1 + ringSize) % ringSize;
        const double s0 = ring[static_cast<size_t>(rIdx)];
        const double s1 = ring[static_cast<size_t>(rIdxPrev)];
        // Fractional-delay allpass interpolation keeps tuning dead-on across all octaves!
        const double delayed = alpha * (s0 - apState) + s1;
        apState = delayed;

        // Lossy bridge reflection filter (2-point averaging + register-scaled damping)
        const double filt = (0.5 * (delayed + prevFilt)) * damp;
        prevFilt = delayed;
        ring[static_cast<size_t>(wIdx)] = filt;
        if (++wIdx >= ringSize) wIdx = 0;

        // Body resonance filter
        const double body = delayed * 0.08 - a1 * by1 - a2 * by2;
        by2 = by1;
        by1 = body;

        double y = delayed + body * bodyMix;
        if (fuzz > 0.0) {
            y = std::tanh(y * (1.0 + fuzz * 4.5)) / (1.0 + fuzz * 0.4);
        }
        buf[i] = y;
    }
}

// Smooth equal-power loop crossfade so multi-second acoustic samples loop with ZERO clicks!
void applySeamlessLoopCrossfade(std::vector<double>& buf, int loopStart, int loopLen) {
    if (loopLen < 64 || loopStart <= 0 || loopStart + loopLen > static_cast<int>(buf.size())) return;
    const int fadeLen = std::min({ loopLen / 4, loopStart / 2, 4096 });
    if (fadeLen < 16) return;
    for (int i = 0; i < fadeLen; ++i) {
        const double u = static_cast<double>(i) / static_cast<double>(fadeLen);
        const double wEnd = 0.5 * (1.0 + std::cos(kPi * u)); // 1 -> 0
        const double wPre = 1.0 - wEnd;                     // 0 -> 1
        const int dstIdx = loopStart + loopLen - fadeLen + i;
        const int srcIdx = loopStart - fadeLen + i;
        buf[static_cast<size_t>(dstIdx)] = buf[static_cast<size_t>(dstIdx)] * wEnd + buf[static_cast<size_t>(srcIdx)] * wPre;
    }
}

} // namespace

Qs61SoundRom::Qs61SoundRom()
    : virtualHeaderWords_(0x20000, 0) {}

void Qs61SoundRom::clearCache() {
    synthCache_.clear();
    ++cacheGeneration_;
}

void Qs61SoundRom::parseEpromEmbeddedHeaders(const uint8_t* eprom, size_t epromSize) {
    if (!eprom || epromSize < 0x10744) return;

    auto rd16 = [&](size_t off) -> uint16_t {
        return static_cast<uint16_t>((static_cast<uint16_t>(eprom[off]) << 8) | eprom[off + 1]);
    };

    size_t off = 0x10002;
    while (off + 20 < 0x10740) {
        bool asciiOk = true;
        for (size_t c = 0; c < 10; ++c) {
            const uint8_t ch = eprom[off + 2 + c];
            if (ch < 32 || ch >= 127) { asciiOk = false; break; }
        }
        if (!asciiOk) { off += 2; continue; }

        const uint16_t w0 = rd16(off);
        const int grpId = (w0 >> 8) & 0xFF;
        const int waveIdx = w0 & 0xFF;
        std::string name(reinterpret_cast<const char*>(eprom + off + 2), 10);
        const uint16_t w6 = rd16(off + 12);
        const int nz = ((w6 >> 8) & 0xFF) + 1;
        const int nv = (w6 & 0xFF) + 1;
        if (nz > 32 || nv > 4) { off += 2; continue; }

        // Descriptor block offset matches firmware 0x003D3E: 8 + ((nz + 1) >> 1) words
        const size_t descOff = off + static_cast<size_t>(8 + ((nz + 1) >> 1)) * 2;
        const int numDesc = nz * nv;
        if (descOff + static_cast<size_t>(numDesc) * 12 > 0x10744) break;

        // Classify exact timbre for each real EPROM-embedded override wave!
        WaveTimbre timbre = WaveTimbre::PianoGrandR;
        bool stereoR = false;
        bool oneShot = false;
        if (name.find("GrndPianoR") != std::string::npos) { timbre = WaveTimbre::PianoGrandR; stereoR = true; }
        else if (name.find("Vibes") != std::string::npos) { timbre = WaveTimbre::Vibes; }
        else if (name.find("FMTub") != std::string::npos) { timbre = WaveTimbre::TubularBell; }
        else if (name.find("Nylon/Harp") != std::string::npos) { timbre = WaveTimbre::Harp; }
        else if (name.find("Nylon") != std::string::npos) { timbre = WaveTimbre::NylonGuitar; }
        else if (name.find("Harp") != std::string::npos) { timbre = WaveTimbre::Harp; }
        else if (name.find("Flute") != std::string::npos) { timbre = WaveTimbre::Flute; }
        else if (name.find("Soft Chirp") != std::string::npos) { timbre = WaveTimbre::SoftChirp; }
        else if (name.find("Soft Rez") != std::string::npos) { timbre = WaveTimbre::SoftRez; }
        else if (name.find("Hat Beat") != std::string::npos) { timbre = WaveTimbre::HatBeatLoop; }
        else if (name.find("CanonTom") != std::string::npos) { timbre = WaveTimbre::DrumTom; oneShot = true; }
        else if (name.find("TunePipe") != std::string::npos) { timbre = WaveTimbre::TubularBell; }
        else { timbre = lookupCatalog(grpId, waveIdx).timbre; }

        for (int d = 0; d < numDesc; ++d) {
            const size_t p = descOff + static_cast<size_t>(d) * 12;
            const uint16_t dw0 = rd16(p + 0);
            const uint16_t dw1 = rd16(p + 2);
            const uint16_t dw2 = rd16(p + 4);
            const uint16_t dw3 = rd16(p + 6);
            const uint16_t dw4 = rd16(p + 8);
            const uint16_t dw5 = rd16(p + 10);

            const int root = (dw0 >> 8) & 0xFF;
            const int fine = dw0 & 0xFF;
            const uint32_t start = ((static_cast<uint32_t>(dw4) & 0x7Fu) << 16) | dw5;
            const uint32_t end = (((static_cast<uint32_t>(dw4) >> 8) & 0x7Fu) << 16) | dw3;
            const uint32_t loopOff = ((static_cast<uint32_t>(dw1) & 0x03u) << 16) | dw2;
            const uint32_t loopStart = start + loopOff;
            const uint32_t span = (end > start) ? (end - start) : 0u;
            const bool isNull = (span <= 8u);
            const bool descOneShot = oneShot || (end > loopStart && (end - loopStart) <= 12u);

            VirtualZoneInfo info;
            info.groupId = grpId;
            info.waveIdx = waveIdx;
            info.name = trimCopy(name);
            info.timbre = isNull ? WaveTimbre::SilentNull : timbre;
            info.rootMidi = static_cast<double>(root) + static_cast<double>(fine) / 256.0;
            info.startAddr = start;
            info.loopStart = (loopStart < end) ? loopStart : start;
            info.endAddr = end;
            info.isOneShot = descOneShot;
            info.stereoRight = stereoR;
            info.variation = d;

            // Only register first occurrence (don't overwrite if multiple zones share a null sample)
            virtualZonesByStart_.emplace(start, std::move(info));
        }

        off = descOff + static_cast<size_t>(numDesc) * 12;
    }
}

void Qs61SoundRom::buildVirtualDirectoryFromEprom(const uint8_t* eprom, size_t epromSize) {
    std::fill(virtualHeaderWords_.begin(), virtualHeaderWords_.end(), uint16_t(0));
    virtualZonesByStart_.clear();
    clearCache();
    virtualWaveCount = 0;

    if (!eprom || epromSize < 0x10900) return;

    // 1. Register ALL real EPROM-embedded override multisamples first (exact root + fine + length!)
    parseEpromEmbeddedHeaders(eprom, epromSize);

    // 2. Read the 64-group directory from EPROM (0x010744 counts, 0x010784 addresses)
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

    // Multi-zone split presets (all end with 0x80 terminator -> covers MIDI 0..127 with zero pitch clamping!)
    struct ZoneLayout {
        int numZones;
        std::array<uint8_t, 8> splits;
        std::array<uint8_t, 8> roots;
    };
    static constexpr ZoneLayout kZones8 = { 8, { 38, 46, 54, 62, 70, 78, 86, 0x80 }, { 33, 42, 50, 58, 66, 74, 82, 91 } };
    static constexpr ZoneLayout kZones6 = { 6, { 42, 52, 62, 72, 82, 0x80, 0, 0 },   { 36, 47, 57, 67, 77, 88, 0, 0 } };
    static constexpr ZoneLayout kZones5 = { 5, { 44, 56, 68, 80, 0x80, 0, 0, 0 },    { 36, 50, 62, 74, 86, 0, 0, 0 } };
    static constexpr ZoneLayout kZones4 = { 4, { 48, 62, 76, 0x80, 0, 0, 0, 0 },     { 40, 55, 69, 84, 0, 0, 0, 0 } };
    static constexpr ZoneLayout kZones1 = { 1, { 0x80, 0, 0, 0, 0, 0, 0, 0 },        { 60, 0, 0, 0, 0, 0, 0, 0 } };

    // Allocate unique Virtual Sound ROM start addresses in 0x040000..0x18FFFF
    // (100% disjoint from EPROM embedded addresses 0x1A188E..0x794E34!)
    uint32_t nextZoneAddr = 0x040000u;
    constexpr uint32_t kZoneAddrStride = 0x80u;

    for (size_t gi = 0; gi < groups.size(); ++gi) {
        const auto& grp = groups[gi];
        const uint32_t maxEndWord = (gi + 1 < groups.size()) ? groups[gi + 1].addr : 0x01FFF0u;
        const uint32_t wordsPerWave = (maxEndWord > grp.addr) ? ((maxEndWord - grp.addr) / static_cast<uint32_t>(grp.count)) : 15u;

        const bool oneShotGrp = isOneShotGroup(grp.id) || grp.id == 24 || grp.id == 61;
        const ZoneLayout* layout = &kZones1;
        if (!oneShotGrp) {
            if (wordsPerWave >= 60u) layout = &kZones8;
            else if (wordsPerWave >= 47u) layout = &kZones6;
            else if (wordsPerWave >= 41u) layout = &kZones5;
            else if (wordsPerWave >= 34u) layout = &kZones4;
        }

        const int nz = layout->numZones;
        const uint32_t keySplitWords = static_cast<uint32_t>((nz + 1) >> 1);
        const uint32_t headerWords = 8u + keySplitWords + static_cast<uint32_t>(nz) * 6u;

        uint32_t cursor = grp.addr;
        // 1-based Alesis Sound ROM wave indices (1 .. grp.count)!
        for (int w = 1; w <= grp.count; ++w) {
            if (cursor + headerWords > maxEndWord) break;

            const auto cat = lookupCatalog(grp.id, w);
            const std::string name10 = padName10(cat.name);

            const int idGroup = (grp.id == 25) ? 0x10 : grp.id;
            virtualHeaderWords_[cursor + 0] = static_cast<uint16_t>(((idGroup & 0xFF) << 8) | (w & 0xFF));
            for (int c = 0; c < 5; ++c) {
                const uint8_t c0 = static_cast<uint8_t>(name10[static_cast<size_t>(c * 2)]);
                const uint8_t c1 = static_cast<uint8_t>(name10[static_cast<size_t>(c * 2 + 1)]);
                virtualHeaderWords_[cursor + 1 + c] = static_cast<uint16_t>((static_cast<uint16_t>(c0) << 8) | c1);
            }
            virtualHeaderWords_[cursor + 6] = static_cast<uint16_t>(((nz - 1) & 0xFF) << 8); // nz zones, 1 vel layer
            virtualHeaderWords_[cursor + 7] = 0x8080;

            // Key-split table bytes packed big-endian into keySplitWords words
            for (uint32_t kw = 0; kw < keySplitWords; ++kw) {
                const int b0Idx = static_cast<int>(kw * 2);
                const int b1Idx = b0Idx + 1;
                const uint8_t b0 = (b0Idx < nz) ? layout->splits[static_cast<size_t>(b0Idx)] : 0x00u;
                const uint8_t b1 = (b1Idx < nz) ? layout->splits[static_cast<size_t>(b1Idx)] : 0x00u;
                virtualHeaderWords_[cursor + 8 + kw] = static_cast<uint16_t>((static_cast<uint16_t>(b0) << 8) | b1);
            }

            const uint32_t descBase = cursor + 8u + keySplitWords;
            for (int z = 0; z < nz; ++z) {
                const uint8_t rootNote = layout->roots[static_cast<size_t>(z)];
                const bool oneShot = isOneShotGroup(grp.id);

                uint32_t sampleLen = 0, loopOff = 0;
                computeSampleTiming(cat.timbre, static_cast<double>(rootNote), oneShot, sampleLen, loopOff);

                const uint32_t startAddr = nextZoneAddr;
                nextZoneAddr += kZoneAddrStride;
                if (nextZoneAddr >= 0x18F000u) nextZoneAddr = 0x040000u;

                const uint32_t endAddr = startAddr + sampleLen;
                const uint32_t loopStart = startAddr + loopOff;

                const uint32_t dOff = descBase + static_cast<uint32_t>(z) * 6u;
                // Balance GrndPianoL (w==1) gain to match EPROM GrndPianoR's ~0xCC..0xDC normalization for dead-even stereo!
                const uint16_t gainBits = (grp.id == 0 && w == 1) ? 0x00CCu : 0x00FCu;
                virtualHeaderWords_[dOff + 0] = static_cast<uint16_t>(static_cast<uint16_t>(rootNote) << 8);
                virtualHeaderWords_[dOff + 1] = static_cast<uint16_t>(gainBits | ((loopOff >> 16) & 0x0003u));
                virtualHeaderWords_[dOff + 2] = static_cast<uint16_t>(loopOff & 0xFFFFu);
                virtualHeaderWords_[dOff + 3] = static_cast<uint16_t>(endAddr & 0xFFFFu);
                virtualHeaderWords_[dOff + 4] = static_cast<uint16_t>((((endAddr >> 16) & 0x7Fu) << 8) | ((startAddr >> 16) & 0x7Fu));
                virtualHeaderWords_[dOff + 5] = static_cast<uint16_t>(startAddr & 0xFFFFu);

                VirtualZoneInfo info;
                info.groupId = grp.id;
                info.waveIdx = w;
                info.name = trimCopy(name10);
                info.timbre = cat.timbre;
                info.rootMidi = static_cast<double>(rootNote);
                info.startAddr = startAddr;
                info.loopStart = loopStart;
                info.endAddr = endAddr;
                info.isOneShot = oneShot;
                info.stereoRight = cat.stereoRight;
                info.variation = w * 13 + z;
                virtualZonesByStart_.emplace(startAddr, std::move(info));
            }

            cursor += headerWords;
            ++virtualWaveCount;
        }
    }
}

void Qs61SoundRom::prewarmCorePianoZones() {
    if (hasExternalRom()) return;
    for (const auto& kv : virtualZonesByStart_) {
        const auto& z = kv.second;
        if (z.groupId == 0 && (z.waveIdx == 1 || z.waveIdx == 2)) {
            resolveVirtualWave(z.startAddr, z.loopStart, z.endAddr, z.isOneShot);
        }
    }
}

void Qs61SoundRom::loadExternalRom(const uint8_t* bytes, size_t len, bool littleEndian) {
    externalRom_.assign(bytes, bytes + len);
    externalLittleEndian_ = littleEndian;
    externalSampleCount_ = len >> 1;
    ++cacheGeneration_;
}

void Qs61SoundRom::unloadExternalRom() {
    externalRom_.clear();
    externalSampleCount_ = 0;
    ++cacheGeneration_;
}

uint32_t Qs61SoundRom::readWord32(uint32_t addr24) const {
    addr24 &= 0xFFFFFFu;
    if (addr24 >= 0x800000u) return 0xFFFFFFFFu;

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

float Qs61SoundRom::readExternalSample(uint32_t sampleIndex) const {
    const size_t idx = static_cast<size_t>(sampleIndex & 0x7FFFFFu);
    if (idx >= externalSampleCount_) return 0.0f;
    const size_t b = idx << 1;
    const int16_t s16 = externalLittleEndian_
        ? static_cast<int16_t>(externalRom_[b] | (static_cast<uint16_t>(externalRom_[b + 1]) << 8))
        : static_cast<int16_t>((static_cast<uint16_t>(externalRom_[b]) << 8) | externalRom_[b + 1]);
    return static_cast<float>(s16) * (1.0f / 32768.0f);
}

const SynthWaveCacheEntry* Qs61SoundRom::resolveVirtualWave(uint32_t startAddr, uint32_t loopStart, uint32_t endAddr, bool isOneShot) {
    const uint32_t key = startAddr & 0xFFFFFFu;
    auto it = synthCache_.find(key);
    if (it != synthCache_.end()) return &it->second;

    if (synthCache_.size() >= 384) {
        synthCache_.clear();
        ++cacheGeneration_;
    }

    auto metaIt = virtualZonesByStart_.find(key);
    const WaveTimbre timbre = (metaIt != virtualZonesByStart_.end())
        ? metaIt->second.timbre
        : inferTimbreFromHint(startAddr, isOneShot);
    const double rootMidi = (metaIt != virtualZonesByStart_.end())
        ? metaIt->second.rootMidi
        : 60.0;
    const int variation = (metaIt != virtualZonesByStart_.end())
        ? metaIt->second.variation
        : static_cast<int>((startAddr >> 8) & 31u);
    const bool oneShot = (metaIt != virtualZonesByStart_.end())
        ? metaIt->second.isOneShot
        : isOneShot;
    const bool stereoRight = (metaIt != virtualZonesByStart_.end())
        ? metaIt->second.stereoRight
        : false;

    const int rawSpan = (endAddr > startAddr) ? static_cast<int>(endAddr - startAddr) : 48000;
    const int rawLoopLen = (!oneShot && endAddr > loopStart && loopStart >= startAddr)
        ? static_cast<int>(endAddr - loopStart) : 0;

    constexpr int kMaxLen = 131072; // Up to 2.73 full seconds @ 48 kHz!
    int length = std::clamp(rawSpan, 4, kMaxLen);
    int loopStartOffset = 0;
    int loopLength = 0;

    if (!oneShot) {
        if (rawLoopLen >= 4 && rawLoopLen <= kMaxLen) {
            loopLength = rawLoopLen;
            loopStartOffset = std::clamp(static_cast<int>(loopStart - startAddr), 0, std::max(0, kMaxLen - loopLength));
            length = std::max(length, loopStartOffset + loopLength);
        } else {
            loopLength = std::min(length, 24000);
            loopStartOffset = std::max(0, length - loopLength);
        }
    }

    SynthWaveCacheEntry entry;
    entry.samples.resize(static_cast<size_t>(length), 0);
    entry.baseAddr = startAddr;
    entry.length = length;
    entry.loopStartOffset = loopStartOffset;
    entry.loopLength = loopLength;
    entry.isOneShot = oneShot;

    if (timbre != WaveTimbre::SilentNull) {
        synthesizeZone(entry.samples, timbre, rootMidi, loopStartOffset, loopLength, oneShot, stereoRight,
                       startAddr ^ static_cast<uint32_t>(variation * 2654435761u));
    }

    auto res = synthCache_.emplace(key, std::move(entry));
    return &res.first->second;
}

float Qs61SoundRom::readSample(int sampleIndex, uint32_t startAddr, uint32_t loopStart, uint32_t endAddr, bool isOneShot) {
    if (!externalRom_.empty()) {
        return readExternalSample(static_cast<uint32_t>(sampleIndex));
    }
    const auto* entry = resolveVirtualWave(startAddr, loopStart, endAddr, isOneShot);
    if (!entry) return 0.0f;
    return readFromEntry(*entry, static_cast<uint32_t>(sampleIndex));
}

WaveTimbre Qs61SoundRom::inferTimbreFromHint(uint32_t startAddr, bool isOneShot) const {
    if (isOneShot) return WaveTimbre::DrumKick;
    std::string h = hintCategory;
    std::transform(h.begin(), h.end(), h.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    auto has = [&](const char* s) { return h.find(s) != std::string::npos; };
    if (has("piano") || has("stereo") || has("88")) return WaveTimbre::PianoGrandL;
    if (has("road") || has("tine")) return WaveTimbre::RhodesBrite;
    if (has("wurl")) return WaveTimbre::Wurly;
    if (has("clav")) return WaveTimbre::Clavinet;
    if (has("harpsi")) return WaveTimbre::Harpsichord;
    if (has("organ") || has("b3")) return WaveTimbre::OrganB3Full;
    if (has("bass")) return WaveTimbre::FingerBass;
    if (has("str") || has("orch") || has("phil")) return WaveTimbre::StringsEnsemble;
    if (has("brass") || has("horn") || has("trump")) return WaveTimbre::BrassSection;
    if (has("flute") || has("sax")) return WaveTimbre::Flute;
    if (has("choir") || has("vox")) return WaveTimbre::ChoirAah;
    if (has("guit")) return WaveTimbre::SteelGuitar;
    if (has("pad")) return WaveTimbre::WarmPad;
    return (startAddr & 0x200000u) ? WaveTimbre::PianoGrandR : WaveTimbre::SuperSaw;
}

void Qs61SoundRom::synthesizeZone(
    std::vector<int16_t>& out,
    WaveTimbre timbre,
    double rootMidi,
    int loopStartOff,
    int loopLen,
    bool isOneShot,
    bool stereoRight,
    uint32_t seed) {

    const int len = static_cast<int>(out.size());
    if (len <= 0) return;

    const double f0 = std::clamp(midiToHz(rootMidi), 27.5, 6000.0);
    // For very short single-cycle EPROM loops (like VibesWave zone 4 len=18!), lock period cleanly to loopLen
    const double rawPeriod = kSampleRate / f0;
    double period = rawPeriod;
    if (!isOneShot && loopLen > 0 && loopLen < 2048) {
        const int cyc = std::max(1, static_cast<int>(std::lround(static_cast<double>(loopLen) / rawPeriod)));
        period = static_cast<double>(loopLen) / static_cast<double>(cyc);
    }
    const double effF0 = kSampleRate / period;
    const double w0 = kTwoPi / period;
    const double maxHarmFreq = 19500.0; // Strictly band-limited below 24 kHz Nyquist!

    uint32_t rng = seed ^ 0x5A3C9E17u;
    auto nextNoise = [&]() -> double {
        rng = rng * 1664525u + 1013904223u;
        return (static_cast<double>(rng >> 16) / 32768.0) - 1.0;
    };

    std::vector<double> buf(static_cast<size_t>(len), 0.0);
    const double phaseBias = stereoRight ? 1.15 : 0.0; // Authentic L/R stereo mic phase decorrelation!

    // Helper: acoustic piano family (3 unison strings, stretched inharmonicity, register-accurate decay, felt hammer knock)
    auto synthAcousticPiano = [&](double bright, double hammerAmt, double stretchMult, double decayScale) {
        // Real concert grand stiffness B scales with string gauge/length across the keyboard
        const double reg = std::clamp((rootMidi - 21.0) / 87.0, 0.0, 1.0); // 0 = A0 bass, 1 = C8 treble
        const double B = (0.00008 + 0.0014 * reg * reg) * stretchMult;
        const int maxK = std::min(30, std::max(4, static_cast<int>(maxHarmFreq / effF0)));

        // Precompute partial parameters for 3 unison strings (center, +0.85c, -0.75c; wider on Stretch/Right mic)
        struct Partial {
            double w1, w2, w3;
            double amp;
            double decayRate;
            double ph1, ph2, ph3;
        };
        std::vector<Partial> parts;
        parts.reserve(static_cast<size_t>(maxK));

        const double detUp = stereoRight ? 1.00058 : 1.00046;   // ~ +0.8..+1.0 cents
        const double detDn = stereoRight ? 0.99945 : 0.99956;   // ~ -0.75..-0.95 cents
        const double baseDecay = (0.65 + 2.15 * reg) * decayScale; // Bass rings long, treble decays faster!

        for (int k = 1; k <= maxK; ++k) {
            const double fk = effF0 * k * std::sqrt(1.0 + B * k * k);
            if (fk >= maxHarmFreq) break;

            // Hammer strike position (~1/7th of string length gives realistic dip around 7th/14th harmonic!)
            const double strikePos = std::fabs(std::sin(kPi * k / 7.2));
            const double rolloff = std::pow(static_cast<double>(k), -(1.05 + (1.0 - bright) * 0.55 - (1.0 - reg) * 0.22));
            // Soundboard body boost around 250-900 Hz + treble sparkle
            const double formant = 1.0 + 0.28 * std::exp(-std::pow((fk - 420.0) / 300.0, 2.0))
                                       + (stereoRight ? 0.14 : -0.06) * std::exp(-std::pow((fk - 2400.0) / 1400.0, 2.0));
            const double amp = rolloff * (0.35 + 0.65 * strikePos) * formant;
            const double decay = baseDecay * (1.0 + 0.24 * std::pow(static_cast<double>(k - 1), 1.32));

            Partial pt;
            pt.w1 = kTwoPi * fk / kSampleRate;
            pt.w2 = pt.w1 * detUp;
            pt.w3 = pt.w1 * detDn;
            pt.amp = amp;
            pt.decayRate = decay;
            pt.ph1 = phaseBias * k * 0.37 + nextNoise() * 0.25;
            pt.ph2 = pt.ph1 + (stereoRight ? 0.9 : 0.4) + nextNoise() * 0.4;
            pt.ph3 = pt.ph1 - (stereoRight ? 0.7 : 0.35) + nextNoise() * 0.4;
            parts.push_back(pt);
        }

        // Fast incremental phase oscillators (3 unison strings for singing partials 1..8, 1 string for fast-decaying upper partials; skip decayed partials!)
        const size_t nParts = parts.size();
        const size_t nUnison = std::min<size_t>(nParts, 8);
        std::vector<double> c1(nParts), s1(nParts), dc1(nParts), ds1(nParts);
        std::vector<double> c2(nUnison), s2(nUnison), dc2(nUnison), ds2(nUnison);
        std::vector<double> c3(nUnison), s3(nUnison), dc3(nUnison), ds3(nUnison);
        std::vector<double> env(nParts), envMul(nParts);

        for (size_t j = 0; j < nParts; ++j) {
            c1[j] = std::cos(parts[j].ph1); s1[j] = std::sin(parts[j].ph1);
            dc1[j] = std::cos(parts[j].w1); ds1[j] = std::sin(parts[j].w1);
            if (j < nUnison) {
                c2[j] = std::cos(parts[j].ph2); s2[j] = std::sin(parts[j].ph2);
                dc2[j] = std::cos(parts[j].w2); ds2[j] = std::sin(parts[j].w2);
                c3[j] = std::cos(parts[j].ph3); s3[j] = std::sin(parts[j].ph3);
                dc3[j] = std::cos(parts[j].w3); ds3[j] = std::sin(parts[j].w3);
            }
            env[j] = parts[j].amp;
            envMul[j] = std::exp(-parts[j].decayRate / kSampleRate);
        }

        // Felt hammer knock bandpass filter state
        double hLp = 0.0, hHp = 0.0;
        const double hCut = std::clamp(0.12 + bright * 0.22 + reg * 0.16, 0.08, 0.55);
        const double woodW = kTwoPi * (145.0 + reg * 180.0) / kSampleRate;

        for (int i = 0; i < len; ++i) {
            const double t = static_cast<double>(i) / kSampleRate;
            const double onset = (i < 120) ? (1.0 - std::exp(-static_cast<double>(i) / 22.0)) : 1.0;

            double sum = 0.0;
            for (size_t j = 0; j < nUnison; ++j) {
                const double e = env[j];
                if (e < 1e-4) continue;
                sum += e * (0.50 * s1[j] + 0.26 * s2[j] + 0.24 * s3[j]);
                env[j] = e * envMul[j];

                const double nc1 = c1[j] * dc1[j] - s1[j] * ds1[j];
                s1[j] = s1[j] * dc1[j] + c1[j] * ds1[j]; c1[j] = nc1;
                const double nc2 = c2[j] * dc2[j] - s2[j] * ds2[j];
                s2[j] = s2[j] * dc2[j] + c2[j] * ds2[j]; c2[j] = nc2;
                const double nc3 = c3[j] * dc3[j] - s3[j] * ds3[j];
                s3[j] = s3[j] * dc3[j] + c3[j] * ds3[j]; c3[j] = nc3;
            }
            for (size_t j = nUnison; j < nParts; ++j) {
                const double e = env[j];
                if (e < 1.5e-4) continue;
                sum += e * s1[j];
                env[j] = e * envMul[j];

                const double nc1 = c1[j] * dc1[j] - s1[j] * ds1[j];
                s1[j] = s1[j] * dc1[j] + c1[j] * ds1[j]; c1[j] = nc1;
            }

            // Felt hammer impact + wooden keybed/soundboard knock (first 25 ms)
            double knock = 0.0;
            if (hammerAmt > 0.01 && i < 1400) {
                const double n = nextNoise();
                hLp += (n - hLp) * hCut;
                hHp += (hLp - hHp) * 0.04;
                const double felt = (hLp - hHp) * std::exp(-t * 165.0) * 0.55;
                const double wood = std::sin(i * woodW) * std::exp(-t * 95.0) * 0.14;
                knock = (felt + wood) * hammerAmt;
            }

            buf[static_cast<size_t>(i)] = sum * onset + knock;
        }
    };

    switch (timbre) {
        case WaveTimbre::PianoGrandL:
            synthAcousticPiano(0.84, 0.58, 1.0, 0.88);
            break;
        case WaveTimbre::PianoGrandR:
            synthAcousticPiano(0.90, 0.62, 1.03, 0.86);
            break;
        case WaveTimbre::PianoDarkL:
        case WaveTimbre::PianoDarkR:
            synthAcousticPiano(0.52, 0.36, 0.95, 0.82);
            break;
        case WaveTimbre::PianoBriteL:
        case WaveTimbre::PianoBriteR:
            synthAcousticPiano(1.00, 0.78, 1.08, 0.94);
            break;
        case WaveTimbre::PianoNoHammer:
            synthAcousticPiano(0.75, 0.0, 1.0, 0.82);
            break;
        case WaveTimbre::PianoSoft:
            synthAcousticPiano(0.45, 0.25, 0.92, 0.78);
            break;
        case WaveTimbre::PianoTap:
            synthAcousticPiano(0.92, 1.05, 1.05, 1.05);
            break;
        case WaveTimbre::PianoStretch:
            synthAcousticPiano(0.88, 0.65, 2.2, 0.90);
            break;
        case WaveTimbre::Spinet:
            synthAcousticPiano(0.98, 0.72, 1.8, 1.15);
            break;

        case WaveTimbre::ToyPiano: {
            // Struck metal rods: characteristic bright inharmonic modal ratios
            static constexpr double kRatios[] = { 1.0, 2.756, 5.404, 8.933, 13.34 };
            static constexpr double kAmps[]   = { 0.72, 0.42, 0.24, 0.14, 0.08 };
            static constexpr double kDecs[]   = { 2.6,  5.5,  11.0, 19.0, 28.0 };
            for (int i = 0; i < len; ++i) {
                const double t = static_cast<double>(i) / kSampleRate;
                const double onset = (i < 60) ? (static_cast<double>(i) / 60.0) : 1.0;
                double s = 0.0;
                for (int m = 0; m < 5; ++m) {
                    if (effF0 * kRatios[m] < maxHarmFreq) {
                        s += kAmps[m] * std::sin(kTwoPi * effF0 * kRatios[m] * t + phaseBias * m) * std::exp(-t * kDecs[m]);
                    }
                }
                const double clink = (i < 220) ? nextNoise() * 0.22 * std::exp(-t * 220.0) : 0.0;
                buf[static_cast<size_t>(i)] = (s + clink) * onset;
            }
            break;
        }

        case WaveTimbre::RhodesBrite:
        case WaveTimbre::RhodesDark:
        case WaveTimbre::RhodesSoft: {
            // Classic Fender Rhodes MkI: warm tuning-fork fundamental + asymmetric pickup bark + metallic tine bell!
            const double bark = (timbre == WaveTimbre::RhodesBrite) ? 1.55 : (timbre == WaveTimbre::RhodesDark ? 0.95 : 0.55);
            const double tineAmt = (timbre == WaveTimbre::RhodesBrite) ? 0.34 : (timbre == WaveTimbre::RhodesDark ? 0.18 : 0.14);
            for (int i = 0; i < len; ++i) {
                const double t = static_cast<double>(i) / kSampleRate;
                const double onset = (i < 96) ? (1.0 - std::exp(-static_cast<double>(i) / 18.0)) : 1.0;
                const double bodyEnv = std::exp(-t * 1.15);
                const double barkEnv = std::exp(-t * 4.8);
                const double tineEnv = std::exp(-t * 13.5);
                const double p = i * w0 + phaseBias * 0.3;

                double fork = 0.78 * std::sin(p) * bodyEnv
                            + 0.26 * bark * std::sin(2.0 * p + 0.1) * barkEnv
                            + 0.14 * bark * std::sin(3.0 * p) * std::exp(-t * 7.5);
                // Asymmetric magnetic pickup saturation gives real Rhodes growl/bark!
                fork = std::tanh(fork * (1.0 + 0.45 * bark * barkEnv) + 0.06 * barkEnv) - 0.06 * barkEnv;

                double tine = 0.0;
                if (effF0 * 6.27 < maxHarmFreq) tine += 0.65 * std::sin(p * 6.27) * tineEnv;
                if (effF0 * 14.5 < maxHarmFreq) tine += 0.35 * std::sin(p * 14.5) * std::exp(-t * 28.0);
                const double thump = (i < 480) ? nextNoise() * 0.09 * std::exp(-t * 140.0) : 0.0;

                buf[static_cast<size_t>(i)] = (fork + tine * tineAmt + thump) * onset;
            }
            break;
        }

        case WaveTimbre::Wurly: {
            // Classic Wurlitzer 200A: reedy odd-harmonic bark + nasal midrange formant + crisp hammer click!
            for (int i = 0; i < len; ++i) {
                const double t = static_cast<double>(i) / kSampleRate;
                const double onset = (i < 80) ? (1.0 - std::exp(-static_cast<double>(i) / 15.0)) : 1.0;
                const double e1 = std::exp(-t * 1.35);
                const double e2 = std::exp(-t * 4.5);
                const double e3 = std::exp(-t * 10.5);
                const double p = i * w0 + phaseBias * 0.2;

                double v = 0.68 * std::sin(p) * e1
                         + 0.34 * std::sin(2.0 * p + 0.2) * e2
                         + 0.26 * std::sin(3.0 * p) * e2
                         + 0.16 * std::sin(4.0 * p) * e3
                         + 0.14 * std::sin(5.0 * p) * e3
                         + 0.08 * std::sin(7.0 * p) * std::exp(-t * 18.0);
                v = std::tanh(v * 1.45);
                const double click = (i < 300) ? nextNoise() * 0.14 * std::exp(-t * 190.0) : 0.0;
                buf[static_cast<size_t>(i)] = (v + click) * onset;
            }
            break;
        }

        case WaveTimbre::FmPiano:
        case WaveTimbre::FmTines: {
            // True DX7 4-op style FM Electric Piano (Carrier 1 + Mod 1:14 crystal bell, Carrier 2 + Mod 1:1 warm body!)
            const bool moreTine = (timbre == WaveTimbre::FmTines);
            for (int i = 0; i < len; ++i) {
                const double t = static_cast<double>(i) / kSampleRate;
                const double onset = (i < 72) ? (1.0 - std::exp(-static_cast<double>(i) / 14.0)) : 1.0;
                const double p = i * w0;
                const double pDet = p * (stereoRight ? 1.0014 : 0.9988);

                // Warm body op pair (1:1)
                const double idxBody = (moreTine ? 1.6 : 2.3) * std::exp(-t * 3.8);
                const double body = std::sin(p + idxBody * std::sin(p)) * std::exp(-t * 1.05);

                // Crystal DX7 tine pair (1:14 or 1:7 clamped safely below Nyquist)
                const double ratio = (effF0 * 14.0 < 16000.0) ? 14.0 : ((effF0 * 7.0 < 16000.0) ? 7.0 : 3.0);
                const double idxTine = (moreTine ? 3.2 : 2.2) * std::exp(-t * 11.5);
                const double tine = std::sin(pDet + idxTine * std::sin(pDet * ratio)) * std::exp(-t * (moreTine ? 3.2 : 4.8));

                buf[static_cast<size_t>(i)] = (0.68 * body + (moreTine ? 0.42 : 0.30) * tine) * onset;
            }
            break;
        }

        case WaveTimbre::Clavinet:
            synthPluckedString(buf, effF0, 0.9968, 0.72, 0.13, 1050.0, 0.35, 0.22, rng);
            break;
        case WaveTimbre::Harpsichord:
            synthPluckedString(buf, effF0, 0.9972, 0.88, 0.11, 2200.0, 0.20, 0.0, rng);
            break;
        case WaveTimbre::NylonGuitar:
            synthPluckedString(buf, effF0, 0.9958, 0.32, 0.22, 195.0, 0.55, 0.0, rng);
            break;
        case WaveTimbre::SteelGuitar:
            synthPluckedString(buf, effF0, 0.9976, 0.76, 0.17, 230.0, 0.42, 0.0, rng);
            break;
        case WaveTimbre::CleanGuitar:
            synthPluckedString(buf, effF0, 0.9978, 0.62, 0.20, 620.0, 0.18, 0.08, rng);
            break;
        case WaveTimbre::MutedGuitar:
            synthPluckedString(buf, effF0, 0.978, 0.28, 0.25, 420.0, 0.25, 0.05, rng);
            break;
        case WaveTimbre::OverdriveGuitar:
            synthPluckedString(buf, effF0, 0.9985, 0.78, 0.16, 850.0, 0.25, 0.65, rng);
            break;
        case WaveTimbre::DistGuitar:
            synthPluckedString(buf, effF0, 0.9990, 0.88, 0.14, 1100.0, 0.28, 1.35, rng);
            break;
        case WaveTimbre::Harp:
            synthPluckedString(buf, effF0, 0.9982, 0.48, 0.32, 310.0, 0.30, 0.0, rng);
            break;
        case WaveTimbre::Sitar:
            synthPluckedString(buf, effF0, 0.9980, 0.92, 0.08, 1650.0, 0.55, 0.38, rng);
            break;
        case WaveTimbre::Koto:
            synthPluckedString(buf, effF0, 0.9950, 0.78, 0.14, 920.0, 0.35, 0.0, rng);
            break;

        case WaveTimbre::Marimba:
        case WaveTimbre::Vibes:
        case WaveTimbre::Xylophone:
        case WaveTimbre::Celesta:
        case WaveTimbre::TubularBell:
        case WaveTimbre::Glockenspiel: {
            const bool isBell = (timbre == WaveTimbre::TubularBell || timbre == WaveTimbre::Glockenspiel);
            const bool isWood = (timbre == WaveTimbre::Marimba || timbre == WaveTimbre::Xylophone);
            std::array<double, 5> mr = isBell ? std::array<double, 5>{ 1.0, 2.0, 2.40, 2.99, 4.03 }
                                     : isWood ? std::array<double, 5>{ 1.0, 3.98, 9.6, 2.0, 5.2 }
                                              : std::array<double, 5>{ 1.0, 4.0, 9.9, 2.0, 6.2 };
            std::array<double, 5> ma = isBell ? std::array<double, 5>{ 0.65, 0.45, 0.38, 0.28, 0.20 }
                                     : isWood ? std::array<double, 5>{ 0.85, 0.28, 0.10, 0.04, 0.02 }
                                              : std::array<double, 5>{ 0.82, 0.24, 0.12, 0.10, 0.06 };
            std::array<double, 5> md = isBell ? std::array<double, 5>{ 0.9, 1.6, 2.4, 3.8, 5.5 }
                                     : isWood ? std::array<double, 5>{ 4.5, 18.0, 38.0, 12.0, 30.0 }
                                              : std::array<double, 5>{ 1.3, 4.5, 11.0, 3.0, 8.0 };
            for (int i = 0; i < len; ++i) {
                const double t = static_cast<double>(i) / kSampleRate;
                const double onset = (i < 48) ? (static_cast<double>(i) / 48.0) : 1.0;
                // Short single-cycle EPROM VibesWave loops don't decay inside the 18..944 sample cycle
                const bool tinyLoop = (!isOneShot && len < 2048);
                double s = 0.0;
                for (int m = 0; m < 5; ++m) {
                    if (effF0 * mr[static_cast<size_t>(m)] < maxHarmFreq) {
                        const double e = tinyLoop ? 1.0 : std::exp(-t * md[static_cast<size_t>(m)]);
                        s += ma[static_cast<size_t>(m)] * std::sin(i * w0 * mr[static_cast<size_t>(m)]) * e;
                    }
                }
                const double mallet = (!tinyLoop && i < 260) ? nextNoise() * (isWood ? 0.24 : 0.12) * std::exp(-t * 210.0) : 0.0;
                buf[static_cast<size_t>(i)] = (s + mallet) * onset;
            }
            break;
        }

        case WaveTimbre::OrganB3Full:
        case WaveTimbre::OrganB3Perc:
        case WaveTimbre::OrganRock:
        case WaveTimbre::OrganJazz:
        case WaveTimbre::OrganPipe:
        case WaveTimbre::Accordion: {
            // Authentic Hammond B3 9-drawbar ratios: 0.5, 1.5, 1, 2, 3, 4, 5, 6, 8
            static constexpr double kDrawRatios[9] = { 0.5, 1.5, 1.0, 2.0, 3.0, 4.0, 5.0, 6.0, 8.0 };
            std::array<double, 9> bars{};
            if (timbre == WaveTimbre::OrganB3Full)      bars = { 0.75, 0.55, 0.85, 0.65, 0.45, 0.55, 0.30, 0.35, 0.50 };
            else if (timbre == WaveTimbre::OrganB3Perc) bars = { 0.60, 0.35, 0.90, 0.55, 0.20, 0.30, 0.10, 0.12, 0.15 };
            else if (timbre == WaveTimbre::OrganRock)   bars = { 0.85, 0.75, 0.95, 0.80, 0.65, 0.70, 0.45, 0.50, 0.65 };
            else if (timbre == WaveTimbre::OrganJazz)   bars = { 0.70, 0.00, 0.90, 0.40, 0.00, 0.15, 0.00, 0.00, 0.20 };
            else if (timbre == WaveTimbre::OrganPipe)   bars = { 0.60, 0.20, 0.85, 0.70, 0.45, 0.60, 0.35, 0.40, 0.45 };
            else                                        bars = { 0.20, 0.10, 0.80, 0.55, 0.45, 0.38, 0.30, 0.24, 0.18 };

            const double rotHz = (timbre == WaveTimbre::OrganRock) ? 5.2 : 1.4;
            for (int i = 0; i < len; ++i) {
                const double t = static_cast<double>(i) / kSampleRate;
                const double p = i * w0;
                const double rot = (timbre == WaveTimbre::Accordion)
                    ? 0.004 * std::sin(kTwoPi * 3.8 * t)
                    : 0.0018 * std::sin(kTwoPi * rotHz * t + phaseBias);
                double s = 0.0;
                for (int b = 0; b < 9; ++b) {
                    if (bars[static_cast<size_t>(b)] > 0.0 && effF0 * kDrawRatios[b] < maxHarmFreq) {
                        s += bars[static_cast<size_t>(b)] * std::sin(p * kDrawRatios[b] * (1.0 + rot) + b * 0.4);
                    }
                }
                if (timbre == WaveTimbre::OrganB3Perc) {
                    // Authentic Hammond 3rd harmonic percussion ping!
                    if (effF0 * 3.0 < maxHarmFreq) s += 0.65 * std::sin(p * 3.0) * std::exp(-t * 14.0);
                }
                if (timbre == WaveTimbre::OrganB3Full || timbre == WaveTimbre::OrganB3Perc || timbre == WaveTimbre::OrganRock) {
                    // Signature Hammond key click transient
                    if (i < 180) s += nextNoise() * 0.22 * std::exp(-t * 320.0);
                }
                if (timbre == WaveTimbre::OrganPipe && i < 1600) {
                    s += nextNoise() * 0.07 * std::exp(-t * 28.0); // Pipe chiff
                }
                if (timbre == WaveTimbre::OrganRock) {
                    s = std::tanh(s * 0.72); // Tube Leslie warmth
                }
                buf[static_cast<size_t>(i)] = s * 0.38;
            }
            break;
        }

        case WaveTimbre::UprightBass:
            synthPluckedString(buf, effF0, 0.9940, 0.22, 0.28, 115.0, 0.70, 0.0, rng);
            break;
        case WaveTimbre::FingerBass:
            synthPluckedString(buf, effF0, 0.9968, 0.42, 0.24, 150.0, 0.35, 0.05, rng);
            break;
        case WaveTimbre::PickBass:
            synthPluckedString(buf, effF0, 0.9970, 0.74, 0.14, 380.0, 0.25, 0.12, rng);
            break;
        case WaveTimbre::SlapBass:
            synthPluckedString(buf, effF0, 0.9965, 0.92, 0.09, 1400.0, 0.40, 0.28, rng);
            break;
        case WaveTimbre::FretlessBass: {
            for (int i = 0; i < len; ++i) {
                const double t = static_cast<double>(i) / kSampleRate;
                const double p = i * w0 + 0.02 * std::sin(kTwoPi * 4.5 * t) * (1.0 - std::exp(-t * 4.0));
                const double mwah = std::exp(-std::pow((t - 0.14) / 0.18, 2.0));
                double v = 0.72 * std::sin(p) * std::exp(-t * 0.9)
                         + (0.28 + 0.25 * mwah) * std::sin(2.0 * p) * std::exp(-t * 1.4)
                         + (0.14 + 0.18 * mwah) * std::sin(3.0 * p) * std::exp(-t * 2.2)
                         + 0.08 * std::sin(4.0 * p) * std::exp(-t * 3.5);
                buf[static_cast<size_t>(i)] = v;
            }
            break;
        }
        case WaveTimbre::SynthBass: {
            // Fat dual-detuned Minimoog saw + resonant filter decay!
            double lp1 = 0.0, lp2 = 0.0;
            for (int i = 0; i < len; ++i) {
                const double t = static_cast<double>(i) / kSampleRate;
                const double p1 = i * w0;
                const double p2 = i * w0 * 1.0045;
                double s = 0.0;
                const int maxH = std::min(16, static_cast<int>(maxHarmFreq / effF0));
                for (int h = 1; h <= maxH; ++h) {
                    const double a = ((h & 1) ? 1.0 : -1.0) / h;
                    s += a * (std::sin(h * p1) + 0.85 * std::sin(h * p2));
                }
                const double cut = std::clamp(0.06 + 0.42 * std::exp(-t * 7.5), 0.04, 0.65);
                lp1 += (s - lp1) * cut;
                lp2 += (lp1 - lp2) * cut;
                buf[static_cast<size_t>(i)] = std::tanh(lp2 * 0.95);
            }
            break;
        }

        case WaveTimbre::StringsEnsemble:
        case WaveTimbre::StringsSolo: {
            const int voices = (timbre == WaveTimbre::StringsEnsemble) ? 5 : 1;
            static constexpr double kDet[5] = { 1.0, 1.0038, 0.9964, 1.0072, 0.9931 };
            const double loopFreq = (loopLen > 0) ? (kSampleRate / static_cast<double>(loopLen)) : 1.5;
            const double vibRate = std::max(1.0, std::round(5.2 / loopFreq)) * loopFreq;
            const int maxH = std::min(14, std::max(3, static_cast<int>(maxHarmFreq / effF0)));

            for (int i = 0; i < len; ++i) {
                const double t = static_cast<double>(i) / kSampleRate;
                const double bowEnv = (i < 4800) ? (1.0 - std::exp(-t * 14.0)) : 1.0;
                double sum = 0.0;
                for (int v = 0; v < voices; ++v) {
                    const double vib = 0.0045 * std::sin(kTwoPi * vibRate * t + v * 1.3 + phaseBias);
                    const double p = i * w0 * kDet[v] + vib * (i * w0 / 40.0);
                    double vs = 0.0;
                    for (int h = 1; h <= maxH; ++h) {
                        const double fk = effF0 * h;
                        const double body = 1.0 + 0.35 * std::exp(-std::pow((fk - 500.0) / 280.0, 2.0))
                                                + 0.25 * std::exp(-std::pow((fk - 2200.0) / 900.0, 2.0));
                        vs += (1.0 / h) * body * std::sin(h * p + v * 0.7 * h);
                    }
                    sum += vs;
                }
                buf[static_cast<size_t>(i)] = (sum / static_cast<double>(voices)) * 0.55 * bowEnv;
            }
            break;
        }

        case WaveTimbre::Pizzicato:
            synthPluckedString(buf, effF0, 0.986, 0.36, 0.26, 260.0, 0.65, 0.0, rng);
            break;

        case WaveTimbre::BrassSection:
        case WaveTimbre::Trumpet:
        case WaveTimbre::FrenchHorn:
        case WaveTimbre::SynthBrass: {
            const int maxH = std::min(14, std::max(4, static_cast<int>(maxHarmFreq / effF0)));
            const double hornWarmth = (timbre == WaveTimbre::FrenchHorn) ? 0.55 : 1.0;
            const double bloomRate = (timbre == WaveTimbre::SynthBrass) ? 26.0 : 18.0;
            for (int i = 0; i < len; ++i) {
                const double t = static_cast<double>(i) / kSampleRate;
                const double bloom = 1.0 - std::exp(-t * bloomRate);
                const double blip = (i < 1200) ? std::exp(-t * 45.0) * 0.015 : 0.0; // Authentic brass lip-slur attack
                const double p = i * w0 * (1.0 - blip);
                const double p2 = p * 1.0032;
                double s = 0.0;
                for (int h = 1; h <= maxH; ++h) {
                    const double fk = effF0 * h;
                    const double formant = std::exp(-std::pow((fk - 1250.0 * hornWarmth) / 950.0, 2.0)) * 0.7 + 0.35;
                    const double hEnv = (h == 1) ? 1.0 : std::pow(bloom, 0.55 + h * 0.14);
                    const double a = (1.0 / std::pow(static_cast<double>(h), 0.75)) * formant * hEnv;
                    s += a * (std::sin(h * p) + (timbre == WaveTimbre::BrassSection || timbre == WaveTimbre::SynthBrass ? 0.65 * std::sin(h * p2 + 0.8) : 0.0));
                }
                buf[static_cast<size_t>(i)] = s * 0.36;
            }
            break;
        }

        case WaveTimbre::Flute: {
            double lp = 0.0;
            for (int i = 0; i < len; ++i) {
                const double t = static_cast<double>(i) / kSampleRate;
                const double vib = 0.008 * std::sin(kTwoPi * 5.0 * t) * (1.0 - std::exp(-t * 3.5));
                const double p = i * w0 + vib * 10.0;
                const double n = nextNoise();
                lp += (n - lp) * 0.32;
                const double chiff = (n - lp) * (0.04 + 0.16 * std::exp(-t * 24.0));
                const double tone = (0.76 * std::sin(p) + 0.22 * std::sin(2.0 * p) + 0.06 * std::sin(3.0 * p)) * (1.0 - std::exp(-t * 28.0));
                buf[static_cast<size_t>(i)] = tone + chiff;
            }
            break;
        }

        case WaveTimbre::Clarinet: {
            for (int i = 0; i < len; ++i) {
                const double t = static_cast<double>(i) / kSampleRate;
                const double p = i * w0;
                const double env = 1.0 - std::exp(-t * 35.0);
                // Cylindrical bore: dominant odd harmonics (1, 3, 5, 7, 9)
                double s = 0.72 * std::sin(p) + 0.36 * std::sin(3.0 * p) + 0.18 * std::sin(5.0 * p)
                         + 0.09 * std::sin(7.0 * p) + 0.05 * std::sin(2.0 * p);
                buf[static_cast<size_t>(i)] = s * 0.68 * env;
            }
            break;
        }

        case WaveTimbre::Saxophone: {
            const int maxH = std::min(12, std::max(4, static_cast<int>(maxHarmFreq / effF0)));
            for (int i = 0; i < len; ++i) {
                const double t = static_cast<double>(i) / kSampleRate;
                const double vib = 0.007 * std::sin(kTwoPi * 5.4 * t) * (1.0 - std::exp(-t * 3.0));
                const double p = i * w0 + vib * 12.0;
                double s = 0.0;
                for (int h = 1; h <= maxH; ++h) {
                    const double fk = effF0 * h;
                    const double form = 0.35 + 0.8 * std::exp(-std::pow((fk - 900.0) / 550.0, 2.0));
                    s += (1.0 / std::pow(static_cast<double>(h), 0.8)) * form * std::sin(h * p);
                }
                buf[static_cast<size_t>(i)] = s * 0.55 * (1.0 - std::exp(-t * 26.0));
            }
            break;
        }

        case WaveTimbre::SuperSaw:
        case WaveTimbre::AnalogSaw:
        case WaveTimbre::WarmPad: {
            const int nv = (timbre == WaveTimbre::AnalogSaw) ? 2 : 5;
            static constexpr double kDet[5] = { 1.0, 1.0052, 0.9949, 1.0104, 0.9897 };
            const int maxH = std::min(16, std::max(4, static_cast<int>(maxHarmFreq / effF0)));
            const double roll = (timbre == WaveTimbre::WarmPad) ? 1.45 : 1.0;
            for (int i = 0; i < len; ++i) {
                double s = 0.0;
                for (int v = 0; v < nv; ++v) {
                    const double p = i * w0 * kDet[v] + v * 1.1 + phaseBias;
                    for (int h = 1; h <= maxH; ++h) {
                        s += (((h & 1) ? 1.0 : -1.0) / std::pow(static_cast<double>(h), roll)) * std::sin(h * p);
                    }
                }
                buf[static_cast<size_t>(i)] = (s / static_cast<double>(nv)) * 0.62;
            }
            break;
        }

        case WaveTimbre::PwmPulse: {
            const int maxH = std::min(15, std::max(3, static_cast<int>(maxHarmFreq / effF0)));
            for (int i = 0; i < len; ++i) {
                const double t = static_cast<double>(i) / kSampleRate;
                const double pw = 0.5 + 0.32 * std::sin(kTwoPi * 0.85 * t + phaseBias);
                const double p = i * w0;
                double s = 0.0;
                for (int h = 1; h <= maxH; ++h) {
                    s += (std::sin(kPi * h * pw) / h) * std::sin(h * p);
                }
                buf[static_cast<size_t>(i)] = s * 0.65;
            }
            break;
        }

        case WaveTimbre::SyncLead:
        case WaveTimbre::SoftChirp:
        case WaveTimbre::SoftRez: {
            double lp1 = 0.0, lp2 = 0.0;
            const double res = (timbre == WaveTimbre::SoftRez) ? 2.4 : 1.8;
            for (int i = 0; i < len; ++i) {
                const double t = static_cast<double>(i) / kSampleRate;
                const double p = i * w0;
                double s = 0.0;
                const int maxH = std::min(16, std::max(4, static_cast<int>(maxHarmFreq / effF0)));
                for (int h = 1; h <= maxH; ++h) s += (1.0 / h) * std::sin(h * p);
                const double sweep = (timbre == WaveTimbre::SoftChirp)
                    ? (0.08 + 0.55 * std::exp(-t * 12.0))
                    : (0.12 + 0.38 * std::exp(-t * 3.5));
                const double fb = std::clamp(lp2 * res, -1.8, 1.8);
                lp1 += ((s - fb) - lp1) * sweep;
                lp2 += (lp1 - lp2) * sweep;
                buf[static_cast<size_t>(i)] = std::tanh(lp2 * 0.9);
            }
            break;
        }

        case WaveTimbre::DigitalBell: {
            for (int i = 0; i < len; ++i) {
                const double t = static_cast<double>(i) / kSampleRate;
                const double p = i * w0;
                const double idx = 2.6 * std::exp(-t * 5.0);
                buf[static_cast<size_t>(i)] = std::sin(p + idx * std::sin(p * 3.5)) * (0.4 + 0.6 * std::exp(-t * 2.5));
            }
            break;
        }

        case WaveTimbre::FormantWave:
        case WaveTimbre::ChoirAah:
        case WaveTimbre::ChoirOoh: {
            const double f1 = (timbre == WaveTimbre::ChoirOoh) ? 320.0 : 730.0;
            const double f2 = (timbre == WaveTimbre::ChoirOoh) ? 870.0 : 1120.0;
            const double f3 = 2480.0;
            const int maxH = std::min(22, std::max(4, static_cast<int>(maxHarmFreq / effF0)));
            for (int i = 0; i < len; ++i) {
                const double t = static_cast<double>(i) / kSampleRate;
                const double p1 = i * w0;
                const double p2 = i * w0 * 1.0042 + 1.2;
                const double p3 = i * w0 * 0.9961 + 2.4;
                double s = 0.0;
                for (int h = 1; h <= maxH; ++h) {
                    const double fk = effF0 * h;
                    const double g = std::exp(-std::pow((fk - f1) / 140.0, 2.0))
                                   + 0.75 * std::exp(-std::pow((fk - f2) / 220.0, 2.0))
                                   + 0.35 * std::exp(-std::pow((fk - f3) / 360.0, 2.0));
                    if (g > 0.02) {
                        s += g * (std::sin(h * p1) + 0.7 * std::sin(h * p2) + 0.7 * std::sin(h * p3));
                    }
                }
                const double breath = nextNoise() * 0.025;
                buf[static_cast<size_t>(i)] = (s * 0.26 + breath) * (1.0 - std::exp(-t * 14.0));
            }
            break;
        }

        case WaveTimbre::TriangleWave:
            for (int i = 0; i < len; ++i) {
                const double p = i * w0;
                buf[static_cast<size_t>(i)] = 0.81 * (std::sin(p) - std::sin(3.0 * p) / 9.0 + std::sin(5.0 * p) / 25.0);
            }
            break;

        case WaveTimbre::SineWave:
            for (int i = 0; i < len; ++i) buf[static_cast<size_t>(i)] = 0.92 * std::sin(i * w0);
            break;

        case WaveTimbre::NoiseWind:
        case WaveTimbre::SfxSweep: {
            double lp = 0.0;
            for (int i = 0; i < len; ++i) {
                const double t = static_cast<double>(i) / kSampleRate;
                lp += (nextNoise() - lp) * (0.08 + 0.35 * std::exp(-t * 3.0));
                buf[static_cast<size_t>(i)] = lp * 0.75 + 0.30 * std::sin(i * w0 * (1.0 + 0.6 * std::exp(-t * 6.0)));
            }
            break;
        }

        case WaveTimbre::DrumKick:
            for (int i = 0; i < len; ++i) {
                const double t = static_cast<double>(i) / kSampleRate;
                const double env = std::exp(-t * 11.5);
                const double ph = kTwoPi * (48.0 * t + (190.0 / 48.0) * (1.0 - std::exp(-t * 48.0)));
                const double beater = (i < 240) ? nextNoise() * 0.32 * std::exp(-t * 280.0) : 0.0;
                buf[static_cast<size_t>(i)] = std::tanh((std::sin(ph) * 1.05 + beater) * env);
            }
            break;

        case WaveTimbre::DrumSnare: {
            double hp = 0.0;
            for (int i = 0; i < len; ++i) {
                const double t = static_cast<double>(i) / kSampleRate;
                const double shell = (std::sin(kTwoPi * (185.0 * t + 0.35 * (1.0 - std::exp(-t * 60.0)))) * 0.65
                                    + std::sin(kTwoPi * 330.0 * t) * 0.25) * std::exp(-t * 22.0);
                const double n = nextNoise();
                hp += (n - hp) * 0.12;
                const double wires = (n - hp) * std::exp(-t * 13.5) * 0.85;
                buf[static_cast<size_t>(i)] = std::tanh(shell + wires);
            }
            break;
        }

        case WaveTimbre::DrumTom:
            for (int i = 0; i < len; ++i) {
                const double t = static_cast<double>(i) / kSampleRate;
                const double env = std::exp(-t * 9.5);
                const double fBase = std::clamp(effF0 * 0.45, 75.0, 260.0);
                const double ph = kTwoPi * (fBase * t + (fBase * 0.85 / 26.0) * (1.0 - std::exp(-t * 26.0)));
                const double stick = (i < 180) ? nextNoise() * 0.22 * std::exp(-t * 260.0) : 0.0;
                buf[static_cast<size_t>(i)] = (std::sin(ph) * 0.90 + 0.18 * std::sin(ph * 1.59) * std::exp(-t * 18.0) + stick) * env;
            }
            break;

        case WaveTimbre::DrumHatClosed:
        case WaveTimbre::DrumHatOpen:
        case WaveTimbre::DrumCrash: {
            // Classic 6-oscillator inharmonic metallic cymbal cluster + crisp highpass!
            static constexpr double kMetalHz[6] = { 296.0, 417.0, 563.0, 741.0, 987.0, 1324.0 };
            const double decay = (timbre == WaveTimbre::DrumHatClosed) ? 38.0
                               : (timbre == WaveTimbre::DrumHatOpen)   ? 7.5 : 3.2;
            double hp = 0.0;
            for (int i = 0; i < len; ++i) {
                const double t = static_cast<double>(i) / kSampleRate;
                double m = 0.0;
                for (double fh : kMetalHz) m += (std::sin(kTwoPi * fh * 6.0 * t) >= 0.0 ? 0.14 : -0.14);
                const double raw = m * 0.55 + nextNoise() * 0.65;
                hp += (raw - hp) * 0.35;
                buf[static_cast<size_t>(i)] = (raw - hp) * std::exp(-t * decay);
            }
            break;
        }

        case WaveTimbre::DrumPerc:
            for (int i = 0; i < len; ++i) {
                const double t = static_cast<double>(i) / kSampleRate;
                const double f = 220.0 + (seed % 7) * 58.0;
                buf[static_cast<size_t>(i)] = (std::sin(kTwoPi * f * t) * 0.72 + 0.32 * std::sin(kTwoPi * f * 1.48 * t) + nextNoise() * 0.20 * std::exp(-t * 80.0)) * std::exp(-t * 17.0);
            }
            break;

        case WaveTimbre::HatBeatLoop: {
            // Crisp rhythmic hi-hat / percussion groove loop
            const int stepLen = std::max(1, len / 4);
            double hp = 0.0;
            for (int i = 0; i < len; ++i) {
                const int sub = i % stepLen;
                const double st = static_cast<double>(sub) / kSampleRate;
                const double accent = ((i / stepLen) % 2 == 0) ? 1.0 : 0.55;
                const double raw = nextNoise() * 0.75 + std::sin(kTwoPi * 4850.0 * st) * 0.25;
                hp += (raw - hp) * 0.35;
                buf[static_cast<size_t>(i)] = (raw - hp) * std::exp(-st * 42.0) * accent;
            }
            break;
        }

        case WaveTimbre::SilentNull:
            break;
    }

    // Apply seamless loop crossfade for looping multi-second sounds
    if (!isOneShot && loopLen >= 128 && loopStartOff > 0) {
        applySeamlessLoopCrossfade(buf, loopStartOff, loopLen);
    }

    // Peak-normalize cleanly to ~0.92 full scale so every wave matches hardware 16-bit Sound ROM headroom!
    double maxAbs = 0.0;
    for (double x : buf) maxAbs = std::max(maxAbs, std::fabs(x));
    const double normScale = (maxAbs > 1e-5) ? (0.92 / maxAbs) : 0.0;

    for (int i = 0; i < len; ++i) {
        double v = buf[static_cast<size_t>(i)] * normScale;
        if (isOneShot && i > len - 96) {
            v *= static_cast<double>(len - i) / 96.0;
        }
        out[static_cast<size_t>(i)] = static_cast<int16_t>(std::lround(std::clamp(v, -0.98, 0.98) * 32767.0));
    }
}

} // namespace qs61
