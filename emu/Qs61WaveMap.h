#pragma once

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <iterator>
#include <vector>

namespace qs61 {

/**
 * Verified Alesis QS6.1 16 MB Sound ROM waveform catalog mapping 1-based
 * (groupId, waveIdx) pairs across all 25 non-empty groups (1,099 waves total;
 * keyboard groups 0..15, 24 and drum-mode groups 48..54, 61, where group 61
 * shares group 24's 90 Rhythm loops) to General MIDI SoundFont presets and
 * fallback WaveTimbre indices.
 *
 * Sources & verification:
 *  - Group directory counts (0x010744), addresses (0x010784), names (0x00947A),
 *    and 21 embedded override headers (0x010002..0x010743) from QS6.1 v1.01 EPROM.
 *  - Official Alesis QS6.1 Reference Manual wave tables (pp. 115-116, 149-150),
 *    cross-checked against all 512 factory presets (P1-P3, GM) and GM drum sets.
 *  - Drum kit entries (gmBank == 128) use standard GM2/GS kit programs
 *    {0, 8, 16, 24, 25, 32, 40, 48} and GM2 percussion notes 27..87, all present
 *    in FluidR3_GM.sf2. Callers targeting minimal GM1-only SoundFonts should
 *    query bank 128 with fallbackBank0 = false and fall back to (128, 0).
 *
 * timbreHint mirrors qs61::WaveTimbre in VirtualSoundRom.h (0..80, see detail::k* below).
 */
struct Qs61WaveSpec {
    const char* name;      // <= 10-char QS6.1 display name
    uint8_t gmBank;        // 0 = melodic, 128 = GM drum kit (bank 128)
    uint8_t gmProgram;     // 0..127 (0 = standard kit when gmBank == 128)
    int8_t drumNote;       // -1 = melodic/full-kit across keys, 0..127 = fixed single GM drum note
    bool isStereoRight;    // true for *R stereo pair waves (e.g. GrndPianoR)
    bool isOneShot;        // true for unlooped percussion/one-shots
    bool isMultiKeyKit;    // true for multi-key drum/percussion kits (g=13 kits)
    float pitchOffset;     // semitones above the root key, derived from how the presets transpose the wave
    uint8_t timbreHint;    // mirrors existing WaveTimbre enum index (see above)
};

namespace detail {

inline constexpr size_t kMaxNameLen = 10u;
inline constexpr uint8_t kBankMelodic = 0u;
inline constexpr uint8_t kBankDrum = 128u;
inline constexpr int8_t kNoDrumNote = -1;

// Standard GM2/GS drum kit programs (bank 128), verified present in FluidR3_GM.sf2.
inline constexpr uint8_t kKitStd = 0u;
inline constexpr uint8_t kKitRoom = 8u;
inline constexpr uint8_t kKitPower = 16u;
inline constexpr uint8_t kKitElec = 24u;
inline constexpr uint8_t kKit808 = 25u;
inline constexpr uint8_t kKitJazz = 32u;
inline constexpr uint8_t kKitBrush = 40u;
inline constexpr uint8_t kKitOrch = 48u;

// Mirrors qs61::WaveTimbre in VirtualSoundRom.h without coupling this header to it.
inline constexpr uint8_t kPianoGrandL = 0u;
inline constexpr uint8_t kPianoGrandR = 1u;
inline constexpr uint8_t kPianoDarkL = 2u;
inline constexpr uint8_t kPianoDarkR = 3u;
inline constexpr uint8_t kPianoBriteL = 4u;
inline constexpr uint8_t kPianoBriteR = 5u;
inline constexpr uint8_t kPianoNoHammer = 6u;
inline constexpr uint8_t kPianoSoft = 7u;
inline constexpr uint8_t kPianoTap = 8u;
inline constexpr uint8_t kSpinet = 9u;
inline constexpr uint8_t kToyPiano = 10u;
inline constexpr uint8_t kPianoStretch = 11u;
inline constexpr uint8_t kRhodesBrite = 12u;
inline constexpr uint8_t kRhodesDark = 13u;
inline constexpr uint8_t kRhodesSoft = 14u;
inline constexpr uint8_t kWurly = 15u;
inline constexpr uint8_t kFmPiano = 16u;
inline constexpr uint8_t kFmTines = 17u;
inline constexpr uint8_t kClavinet = 18u;
inline constexpr uint8_t kHarpsichord = 19u;
inline constexpr uint8_t kMarimba = 20u;
inline constexpr uint8_t kVibes = 21u;
inline constexpr uint8_t kXylophone = 22u;
inline constexpr uint8_t kCelesta = 23u;
inline constexpr uint8_t kTubularBell = 24u;
inline constexpr uint8_t kGlockenspiel = 25u;
inline constexpr uint8_t kOrganB3Full = 26u;
inline constexpr uint8_t kOrganB3Perc = 27u;
inline constexpr uint8_t kOrganRock = 28u;
inline constexpr uint8_t kOrganJazz = 29u;
inline constexpr uint8_t kOrganPipe = 30u;
inline constexpr uint8_t kAccordion = 31u;
inline constexpr uint8_t kNylonGuitar = 32u;
inline constexpr uint8_t kSteelGuitar = 33u;
inline constexpr uint8_t kCleanGuitar = 34u;
inline constexpr uint8_t kMutedGuitar = 35u;
inline constexpr uint8_t kOverdriveGuitar = 36u;
inline constexpr uint8_t kDistGuitar = 37u;
inline constexpr uint8_t kHarp = 38u;
inline constexpr uint8_t kSitar = 39u;
inline constexpr uint8_t kKoto = 40u;
inline constexpr uint8_t kUprightBass = 41u;
inline constexpr uint8_t kFingerBass = 42u;
inline constexpr uint8_t kPickBass = 43u;
inline constexpr uint8_t kFretlessBass = 44u;
inline constexpr uint8_t kSlapBass = 45u;
inline constexpr uint8_t kSynthBass = 46u;
inline constexpr uint8_t kStringsEnsemble = 47u;
inline constexpr uint8_t kStringsSolo = 48u;
inline constexpr uint8_t kPizzicato = 49u;
inline constexpr uint8_t kBrassSection = 50u;
inline constexpr uint8_t kTrumpet = 51u;
inline constexpr uint8_t kFrenchHorn = 52u;
inline constexpr uint8_t kSynthBrass = 53u;
inline constexpr uint8_t kFlute = 54u;
inline constexpr uint8_t kClarinet = 55u;
inline constexpr uint8_t kSaxophone = 56u;
inline constexpr uint8_t kSuperSaw = 57u;
inline constexpr uint8_t kAnalogSaw = 58u;
inline constexpr uint8_t kPwmPulse = 59u;
inline constexpr uint8_t kSyncLead = 60u;
inline constexpr uint8_t kWarmPad = 61u;
inline constexpr uint8_t kSoftChirp = 62u;
inline constexpr uint8_t kSoftRez = 63u;
inline constexpr uint8_t kDigitalBell = 64u;
inline constexpr uint8_t kFormantWave = 65u;
inline constexpr uint8_t kTriangleWave = 66u;
inline constexpr uint8_t kSineWave = 67u;
inline constexpr uint8_t kChoirAah = 68u;
inline constexpr uint8_t kChoirOoh = 69u;
inline constexpr uint8_t kNoiseWind = 70u;
inline constexpr uint8_t kSfxSweep = 71u;
inline constexpr uint8_t kDrumKick = 72u;
inline constexpr uint8_t kDrumSnare = 73u;
inline constexpr uint8_t kDrumTom = 74u;
inline constexpr uint8_t kDrumHatClosed = 75u;
inline constexpr uint8_t kDrumHatOpen = 76u;
inline constexpr uint8_t kDrumCrash = 77u;
inline constexpr uint8_t kDrumPerc = 78u;
inline constexpr uint8_t kHatBeatLoop = 79u;
inline constexpr uint8_t kSilentNull = 80u;

inline constexpr Qs61WaveSpec mel(const char* name,
                                  uint8_t program,
                                  uint8_t timbre,
                                  bool stereoRight = false,
                                  bool oneShot = false,
                                  float pitchOffset = 0.0f) noexcept {
    return { name, kBankMelodic, program, kNoDrumNote, stereoRight, oneShot, false, pitchOffset, timbre };
}

inline constexpr Qs61WaveSpec drm(const char* name,
                                  uint8_t kitProgram,
                                  int8_t drumNote,
                                  uint8_t timbre,
                                  bool oneShot = true) noexcept {
    return { name, kBankDrum, kitProgram, drumNote, false, oneShot, false, 0.0f, timbre };
}

inline constexpr Qs61WaveSpec kit(const char* name, uint8_t kitProgram) noexcept {
    return { name, kBankDrum, kitProgram, kNoDrumNote, false, true, true, 0.0f, kDrumKick };
}

template <typename T, size_t N>
inline constexpr size_t arraySize(const T (&)[N]) noexcept {
    return N;
}

inline constexpr Qs61WaveSpec kOffWave = mel("OFF", 0u, kSilentNull);
inline constexpr Qs61WaveSpec kFallbackWave = mel("SynthWave", 81u, kAnalogSaw);

// Group 0: Piano (50 waves)
inline constexpr Qs61WaveSpec kGroup00Piano[] = {
    mel("GrndPianoL", 0u,   kPianoGrandL), // 1
    mel("GrndPianoR", 0u,   kPianoGrandR, true), // 2: EPROM override
    mel("DarkPno1 L", 0u,   kPianoDarkL), // 3
    mel("DarkPno1 R", 0u,   kPianoDarkR, true), // 4
    mel("DarkPno2 L", 0u,   kPianoDarkL), // 5
    mel("DarkPno2 R", 0u,   kPianoDarkR, true), // 6
    mel("DarkPno3 L", 0u,   kPianoDarkL), // 7
    mel("DarkPno3 R", 0u,   kPianoDarkR, true), // 8
    mel("BritePno1L", 1u,   kPianoBriteL), // 9
    mel("BritePno1R", 1u,   kPianoBriteR, true), // 10
    mel("BritePno2L", 1u,   kPianoBriteL), // 11
    mel("BritePno2R", 1u,   kPianoBriteR, true), // 12
    mel("BritePno3L", 1u,   kPianoBriteL), // 13
    mel("BritePno3R", 1u,   kPianoBriteR, true), // 14
    mel("NoHammer L", 0u,   kPianoNoHammer), // 15: manual typo "4::VibesWave"; pairs with NoHammer R
    mel("NoHammer R", 0u,   kPianoNoHammer, true), // 16
    mel("SoftPianoL", 0u,   kPianoSoft), // 17
    mel("SoftPianoR", 0u,   kPianoSoft, true), // 18
    mel("VeloPianoL", 0u,   kPianoGrandL), // 19
    mel("VeloPianoR", 0u,   kPianoGrandR, true), // 20
    mel("TapPiano L", 1u,   kPianoTap), // 21
    mel("TapPiano R", 1u,   kPianoTap, true), // 22
    mel("E Spinet 1", 2u,   kSpinet), // 23
    mel("E Spinet 2", 2u,   kSpinet), // 24
    mel("Toy Pno L",  8u,   kToyPiano), // 25
    mel("Toy Pno R",  8u,   kToyPiano, true), // 26
    mel("KeyTrack1",  0u,   kPianoGrandL), // 27
    mel("KeyTrack2",  0u,   kPianoGrandL), // 28
    mel("Stretch L",  0u,   kPianoStretch), // 29
    mel("Stretch R",  0u,   kPianoStretch, true), // 30
    mel("PianoWaveL", 0u,   kPianoGrandL), // 31
    mel("PianoWaveR", 0u,   kPianoGrandR, true), // 32
    mel("BriteRoads", 4u,   kRhodesBrite), // 33
    mel("Dark Roads", 4u,   kRhodesDark), // 34
    mel("Soft Roads", 4u,   kRhodesSoft), // 35
    mel("VeloRoads1", 4u,   kRhodesBrite), // 36
    mel("VeloRoads2", 4u,   kRhodesDark), // 37
    mel("VeloRoads3", 4u,   kRhodesSoft), // 38
    mel("Wurly",      4u,   kWurly), // 39
    mel("VeloWurly1", 4u,   kWurly), // 40
    mel("VeloWurly2", 4u,   kWurly), // 41
    mel("FM Piano",   5u,   kFmPiano), // 42
    mel("FM Tines",   5u,   kFmTines), // 43
    mel("Soft Tines", 5u,   kFmTines), // 44
    mel("VelAtkTine", 5u,   kFmTines), // 45
    mel("Vel FM Pno", 5u,   kFmPiano), // 46
    mel("BrtRdsWave", 4u,   kRhodesBrite), // 47
    mel("DrkRdsWave", 4u,   kRhodesDark), // 48
    mel("SftRdsWave", 4u,   kRhodesSoft), // 49
    mel("Wurly Wave", 4u,   kWurly), // 50
};
static_assert(arraySize(kGroup00Piano) == 50u, "Group 0 count must match EPROM 0x010744");

// Group 1: Chrmtc (21 waves)
inline constexpr Qs61WaveSpec kGroup01Chrmtc[] = {
    mel("Clavinet",   7u,   kClavinet, false, false, -12.0f), // 1
    mel("VelAtkClav", 7u,   kClavinet, false, false, -12.0f), // 2
    mel("ClavntWave", 7u,   kClavinet, false, false, -12.0f), // 3
    mel("Harpsicord", 6u,   kHarpsichord), // 4
    mel("VAtkHarpsi", 6u,   kHarpsichord), // 5
    mel("HarpsiWave", 6u,   kHarpsichord), // 6
    mel("Glock",      9u,   kGlockenspiel, false, false, 12.0f), // 7
    mel("Xylophone",  13u,  kXylophone, false, false, 12.0f), // 8
    mel("Marimba Hd", 12u,  kMarimba), // 9
    mel("Marimba Sf", 12u,  kMarimba), // 10
    mel("MarimbaVel", 12u,  kMarimba), // 11
    mel("Vibraphone", 11u,  kVibes), // 12
    mel("VibesWave",  11u,  kVibes), // 13: EPROM override
    mel("Ice Block",  112u, kGlockenspiel, false, false, 10.5f), // 14
    mel("Brake Drum", 113u, kTubularBell), // 15
    mel("TubulrWave", 14u,  kTubularBell), // 16
    mel("TubWv/Null", 14u,  kTubularBell), // 17
    mel("FMTblrBell", 14u,  kTubularBell), // 18
    mel("FMTublrSft", 14u,  kTubularBell), // 19
    mel("FMTublrVel", 14u,  kTubularBell), // 20
    mel("FMTub/Null", 14u,  kTubularBell), // 21: EPROM override
};
static_assert(arraySize(kGroup01Chrmtc) == 21u, "Group 1 count must match EPROM 0x010744");

// Group 2: Organ (25 waves)
inline constexpr Qs61WaveSpec kGroup02Organ[] = {
    mel("Rock Organ", 18u,  kOrganRock), // 1
    mel("Perc Organ", 17u,  kOrganB3Perc), // 2
    mel("FullDrwbr1", 16u,  kOrganB3Full), // 3
    mel("FullDrwbr2", 16u,  kOrganB3Full), // 4
    mel("3 Drawbars", 16u,  kOrganJazz), // 5
    mel("4 Drawbars", 16u,  kOrganJazz), // 6
    mel("UpprDrwbrs", 16u,  kOrganB3Full), // 7
    mel("16'Drawbar", 16u,  kOrganJazz), // 8
    mel("5 1/3' bar", 16u,  kOrganJazz), // 9
    mel("8' Drawbar", 16u,  kOrganJazz), // 10
    mel("4' Drawbar", 16u,  kOrganB3Full), // 11
    mel("2 2/3' bar", 16u,  kOrganB3Full), // 12
    mel("2' Drawbar", 16u,  kOrganB3Full), // 13
    mel("1 3/5' bar", 16u,  kOrganB3Full), // 14
    mel("1 1/3' bar", 16u,  kOrganB3Full), // 15
    mel("1' Drawbar", 16u,  kOrganB3Full), // 16
    mel("Percus 2nd", 17u,  kOrganB3Perc), // 17
    mel("Percus 3rd", 17u,  kOrganB3Perc), // 18
    mel("Percus Wav", 17u,  kOrganB3Perc), // 19
    mel("HollowWave", 19u,  kOrganPipe), // 20
    mel("60's Combo", 18u,  kOrganRock), // 21
    mel("RotarySpkr", 18u,  kOrganRock), // 22
    mel("ChurchOrgn", 19u,  kOrganPipe), // 23
    mel("Principale", 19u,  kOrganPipe), // 24
    mel("Positive",   19u,  kOrganPipe), // 25
};
static_assert(arraySize(kGroup02Organ) == 25u, "Group 2 count must match EPROM 0x010744");

// Group 3: Guitar (28 waves)
inline constexpr Qs61WaveSpec kGroup03Guitar[] = {
    mel("SteelStrng", 25u,  kSteelGuitar), // 1
    mel("NylonGuitr", 24u,  kNylonGuitar), // 2: EPROM override
    mel("Nylon/Harm", 24u,  kNylonGuitar), // 3: EPROM override
    mel("Nylon/Harp", 24u,  kNylonGuitar), // 4: EPROM override
    mel("JazzGuitar", 26u,  kCleanGuitar), // 5
    mel("SingleCoil", 27u,  kCleanGuitar), // 6
    mel("Sngle/Mute", 27u,  kCleanGuitar), // 7
    mel("DoubleCoil", 27u,  kCleanGuitar), // 8
    mel("DCoil/Harm", 27u,  kCleanGuitar), // 9
    mel("DCoil/Jazz", 26u,  kCleanGuitar), // 10
    mel("D/S Coil",   27u,  kCleanGuitar), // 11
    mel("MicroGuitr", 29u,  kOverdriveGuitar), // 12
    mel("PwrH/MGtr1", 30u,  kDistGuitar), // 13
    mel("PwrH/MGtr2", 30u,  kDistGuitar), // 14: EPROM override
    mel("MuteGuitar", 28u,  kMutedGuitar), // 15
    mel("Mute Velo",  28u,  kMutedGuitar), // 16
    mel("Metal Mute", 28u,  kMutedGuitar), // 17
    mel("MGtr/MtlMt", 28u,  kMutedGuitar), // 18
    mel("MtlMut/Hrm", 28u,  kMutedGuitar), // 19
    mel("Fuzz Wave",  30u,  kDistGuitar), // 20
    mel("ClsHarmncs", 31u,  kNylonGuitar), // 21
    mel("ElecHarmnc", 31u,  kCleanGuitar), // 22
    mel("Pwr Harm 1", 31u,  kDistGuitar, false, false, 12.0f), // 23
    mel("Pwr Harm 2", 31u,  kDistGuitar, false, false, 12.0f), // 24
    mel("Pwr Harm 3", 31u,  kDistGuitar, false, false, 12.0f), // 25
    mel("PwrHrmVel1", 31u,  kDistGuitar, false, false, 12.0f), // 26
    mel("PwrHrmVel2", 31u,  kDistGuitar, false, false, 12.0f), // 27
    mel("PwrHrmVel3", 31u,  kDistGuitar, false, false, 12.0f), // 28
};
static_assert(arraySize(kGroup03Guitar) == 28u, "Group 3 count must match EPROM 0x010744");

// Group 4: Bass (34 waves)
inline constexpr Qs61WaveSpec kGroup04Bass[] = {
    mel("StudioBass", 33u,  kFingerBass, false, false, -12.0f), // 1
    mel("Studio&Hrm", 33u,  kFingerBass, false, false, -12.0f), // 2
    mel("Studio/Hrm", 33u,  kFingerBass, false, false, -12.0f), // 3
    mel("Slp/Studio", 36u,  kSlapBass, false, false, -12.0f), // 4
    mel("Slap Bass",  36u,  kSlapBass, false, false, -12.0f), // 5
    mel("Slap&Harm",  36u,  kSlapBass, false, false, -12.0f), // 6
    mel("Slap/Harm",  36u,  kSlapBass, false, false, -12.0f), // 7
    mel("Slap/Pop",   36u,  kSlapBass, false, false, -12.0f), // 8
    mel("Pop/Slap",   37u,  kSlapBass, false, false, -12.0f), // 9
    mel("Bass Pop",   37u,  kSlapBass, false, false, -12.0f), // 10
    mel("Pop/Harm",   37u,  kSlapBass, false, false, -12.0f), // 11
    mel("Harm/Pop",   37u,  kSlapBass), // 12
    mel("JazzFingrd", 33u,  kFingerBass, false, false, -12.0f), // 13
    mel("Fingr&Harm", 33u,  kFingerBass, false, false, -12.0f), // 14
    mel("JazzPicked", 34u,  kPickBass, false, false, -12.0f), // 15
    mel("Pickd&Harm", 34u,  kPickBass, false, false, -12.0f), // 16
    mel("Jazz Velo",  33u,  kFingerBass, false, false, -12.0f), // 17
    mel("Muted Bass", 34u,  kPickBass, false, false, -12.0f), // 18
    mel("Stik Bass",  33u,  kFingerBass, false, false, -12.0f), // 19
    mel("Stik&Harm",  33u,  kFingerBass, false, false, -12.0f), // 20
    mel("Stik/Harm",  33u,  kFingerBass, false, false, -12.0f), // 21
    mel("Harm/Stik",  33u,  kFingerBass, false, false, -12.0f), // 22
    mel("Fretless",   35u,  kFretlessBass, false, false, -12.0f), // 23
    mel("Frtls&Harm", 35u,  kFretlessBass, false, false, -12.0f), // 24
    mel("AcousBass1", 32u,  kUprightBass, false, false, -12.0f), // 25
    mel("AcoBs1&Hrm", 32u,  kUprightBass, false, false, -12.0f), // 26
    mel("AcousBass2", 32u,  kUprightBass, false, false, -12.0f), // 27
    mel("AcoBs2&Hrm", 32u,  kUprightBass, false, false, -12.0f), // 28
    mel("VelAcoBass", 32u,  kUprightBass, false, false, -12.0f), // 29
    mel("3-VelBass1", 33u,  kFingerBass, false, false, -12.0f), // 30
    mel("3-VelBass2", 33u,  kFingerBass, false, false, -12.0f), // 31
    mel("3-VelBass3", 33u,  kFingerBass, false, false, -12.0f), // 32
    mel("3-VelBass4", 33u,  kFingerBass, false, false, -12.0f), // 33
    mel("BassHarmnc", 35u,  kFretlessBass), // 34
};
static_assert(arraySize(kGroup04Bass) == 34u, "Group 4 count must match EPROM 0x010744");

// Group 5: String (15 waves)
inline constexpr Qs61WaveSpec kGroup05String[] = {
    mel("StringEnsm", 48u,  kStringsEnsemble), // 1
    mel("TapeStrngs", 49u,  kStringsEnsemble), // 2
    mel("SoloString", 40u,  kStringsSolo), // 3
    mel("SoloViolin", 40u,  kStringsSolo), // 4
    mel("Solo Viola", 41u,  kStringsSolo), // 5
    mel("Solo Cello", 42u,  kStringsSolo), // 6
    mel("Contrabass", 43u,  kStringsSolo), // 7
    mel("Pizz Sectn", 45u,  kPizzicato, false, false, -12.0f), // 8
    mel("Pizz Split", 45u,  kPizzicato, false, false, -12.0f), // 9
    mel("Pizz/Strng", 45u,  kPizzicato, false, false, -12.0f), // 10
    mel("Strng/Pizz", 48u,  kStringsEnsemble), // 11
    mel("StringAttk", 48u,  kStringsEnsemble), // 12
    mel("Harp",       46u,  kHarp), // 13: EPROM override
    mel("Hi Bow",     40u,  kStringsSolo, false, true), // 14
    mel("Low Bow",    42u,  kStringsSolo, false, true), // 15
};
static_assert(arraySize(kGroup05String) == 15u, "Group 5 count must match EPROM 0x010744");

// Group 6: Brass (9 waves)
inline constexpr Qs61WaveSpec kGroup06Brass[] = {
    mel("Pop Brass",  61u,  kBrassSection), // 1
    mel("ClasclBras", 61u,  kBrassSection), // 2
    mel("AttakBrass", 61u,  kBrassSection), // 3
    mel("Trumpet",    56u,  kTrumpet), // 4
    mel("HarmonMute", 59u,  kTrumpet), // 5
    mel("Trombone",   57u,  kFrenchHorn), // 6
    mel("FrenchHorn", 60u,  kFrenchHorn), // 7
    mel("Bari Horn",  60u,  kFrenchHorn), // 8
    mel("Tuba",       58u,  kFrenchHorn), // 9
};
static_assert(arraySize(kGroup06Brass) == 9u, "Group 6 count must match EPROM 0x010744");

// Group 7: Wdwind (19 waves)
inline constexpr Qs61WaveSpec kGroup07Wdwind[] = {
    mel("Bassoon",    70u,  kClarinet, false, false, -12.0f), // 1
    mel("Oboe",       68u,  kClarinet), // 2
    mel("EnglishHrn", 69u,  kClarinet), // 3
    mel("Clarinet",   71u,  kClarinet), // 4
    mel("Bari Sax",   67u,  kSaxophone, false, false, -12.0f), // 5
    mel("BrthyTenor", 66u,  kSaxophone), // 6
    mel("Alto Sax",   65u,  kSaxophone), // 7
    mel("SopranoSax", 64u,  kSaxophone), // 8
    mel("Velo Sax",   65u,  kSaxophone), // 9
    mel("Flute",      73u,  kFlute, false, false, 12.0f), // 10: EPROM override
    mel("Flute Wave", 73u,  kFlute, false, false, 12.0f), // 11
    mel("Shakuhachi", 77u,  kFlute, false, false, 12.0f), // 12
    mel("PanPipe Hd", 75u,  kFlute), // 13
    mel("PanPipe Md", 75u,  kFlute), // 14
    mel("PanPipe Sf", 75u,  kFlute), // 15
    mel("PanPipeVel", 75u,  kFlute), // 16
    mel("Pan Wave",   75u,  kFlute), // 17
    mel("BottleBlow", 76u,  kFlute), // 18
    mel("BottleWave", 76u,  kFlute), // 19
};
static_assert(arraySize(kGroup07Wdwind) == 19u, "Group 7 count must match EPROM 0x010744");

// Group 8: Synth (51 waves)
inline constexpr Qs61WaveSpec kGroup08Synth[] = {
    mel("J Pad",      50u,  kWarmPad), // 1
    mel("M Pad",      89u,  kWarmPad), // 2
    mel("X Pad",      89u,  kWarmPad), // 3
    mel("Velo Pad 1", 90u,  kWarmPad), // 4
    mel("Velo Pad 2", 90u,  kWarmPad), // 5
    mel("Velo Pad 3", 90u,  kWarmPad), // 6
    mel("AcidSweep1", 38u,  kSoftRez, false, false, -12.0f), // 7
    mel("AcidSweep2", 38u,  kSoftRez, false, false, -12.0f), // 8
    mel("AcidSweep3", 38u,  kSoftRez, false, false, -12.0f), // 9
    mel("AcidSweep4", 38u,  kSoftRez, false, false, -12.0f), // 10
    mel("AcidSweep5", 38u,  kSoftRez, false, false, -12.0f), // 11
    mel("VeloAcid 1", 38u,  kSoftRez, false, false, -12.0f), // 12
    mel("VeloAcid 2", 38u,  kSoftRez, false, false, -12.0f), // 13
    mel("VeloAcid 3", 38u,  kSoftRez, false, false, -12.0f), // 14
    mel("VeloAcid 4", 38u,  kSoftRez, false, false, -12.0f), // 15
    mel("Chirp Rez1", 90u,  kSoftChirp, false, false, -12.0f), // 16
    mel("Chirp Rez2", 90u,  kSoftChirp, false, false, -12.0f), // 17
    mel("Chirp RezV", 90u,  kSoftChirp, false, false, -12.0f), // 18
    mel("Quack Rez1", 87u,  kSoftRez, false, false, -12.0f), // 19
    mel("Quack Rez2", 87u,  kSoftRez, false, false, -12.0f), // 20
    mel("Quack Rez3", 87u,  kSoftRez, false, false, -12.0f), // 21
    mel("Quack Rez4", 87u,  kSoftRez, false, false, -12.0f), // 22
    mel("QuackRezV1", 87u,  kSoftRez, false, false, -12.0f), // 23
    mel("QuackRezV2", 87u,  kSoftRez, false, false, -12.0f), // 24
    mel("QuackRezV3", 87u,  kSoftRez, false, false, -12.0f), // 25
    mel("Uni Rez 1",  81u,  kSuperSaw, false, false, -12.0f), // 26
    mel("Uni Rez 2",  81u,  kSuperSaw, false, false, -12.0f), // 27
    mel("Uni Rez 3",  81u,  kSuperSaw, false, false, -12.0f), // 28
    mel("Uni Rez V",  81u,  kSuperSaw, false, false, -12.0f), // 29
    mel("AnalogSqr1", 80u,  kPwmPulse), // 30
    mel("AnalogSqr2", 80u,  kPwmPulse), // 31
    mel("AnalogSqrV", 80u,  kPwmPulse), // 32
    mel("SyncLead 1", 81u,  kSyncLead), // 33
    mel("SyncLead 2", 81u,  kSyncLead), // 34
    mel("SyncLead V", 81u,  kSyncLead), // 35
    mel("Seq Bass",   38u,  kSynthBass, false, false, -12.0f), // 36
    mel("Seq BassV1", 38u,  kSynthBass, false, false, -12.0f), // 37
    mel("Seq BassV2", 38u,  kSynthBass, false, false, -12.0f), // 38
    mel("FatSynBass", 38u,  kSynthBass, false, false, -12.0f), // 39
    mel("TranceBas1", 38u,  kSynthBass), // 40
    mel("TranceBas2", 38u,  kSynthBass), // 41
    mel("VeloTrance", 38u,  kSynthBass), // 42
    mel("FunkSynBs1", 38u,  kSynthBass, false, false, -12.0f), // 43
    mel("FunkSynBs2", 38u,  kSynthBass, false, false, -12.0f), // 44
    mel("FunkSynBs3", 38u,  kSynthBass, false, false, -12.0f), // 45
    mel("FunkSynBsV", 38u,  kSynthBass, false, false, -12.0f), // 46
    mel("FilterBass", 39u,  kSynthBass, false, false, -12.0f), // 47
    mel("FM Bass",    39u,  kSynthBass, false, false, -12.0f), // 48
    mel("FM/FiltVel", 39u,  kSynthBass, false, false, -12.0f), // 49
    mel("Soft Chirp", 89u,  kSoftChirp, false, false, -12.0f), // 50: EPROM override
    mel("Soft Rez",   89u,  kSoftRez, false, false, -12.0f), // 51: EPROM override
};
static_assert(arraySize(kGroup08Synth) == 51u, "Group 8 count must match EPROM 0x010744");

// Group 9: Wave (69 waves)
inline constexpr Qs61WaveSpec kGroup09Wave[] = {
    mel("Pure Sine",  79u,  kSineWave), // 1
    mel("10% Pulse",  80u,  kPwmPulse), // 2
    mel("20% Pulse",  80u,  kPwmPulse), // 3
    mel("50% Pulse",  80u,  kPwmPulse), // 4
    mel("Velo Pulse", 80u,  kPwmPulse), // 5
    mel("Mini Saw",   81u,  kAnalogSaw), // 6
    mel("Saw Fltr 1", 81u,  kAnalogSaw), // 7
    mel("Saw Fltr 2", 81u,  kAnalogSaw), // 8
    mel("Saw Fltr 3", 81u,  kAnalogSaw), // 9
    mel("Saw Fltr 4", 81u,  kAnalogSaw), // 10
    mel("Saw Fltr 5", 81u,  kAnalogSaw), // 11
    mel("Saw Fltr 6", 81u,  kAnalogSaw), // 12
    mel("Saw Fltr 7", 81u,  kAnalogSaw), // 13
    mel("RezSaw UK",  81u,  kSoftRez), // 14
    mel("RezSaw USA", 81u,  kSoftRez), // 15
    mel("Acid Saw",   81u,  kAnalogSaw), // 16
    mel("Velo Saw 1", 81u,  kAnalogSaw), // 17
    mel("Velo Saw 2", 81u,  kAnalogSaw), // 18
    mel("Velo Saw 3", 81u,  kAnalogSaw), // 19
    mel("Velo Saw 4", 81u,  kAnalogSaw), // 20
    mel("Velo Saw 5", 81u,  kAnalogSaw), // 21
    mel("Velo Saw 6", 81u,  kAnalogSaw), // 22
    mel("AcidRezSqr", 80u,  kSoftRez), // 23
    mel("VelAcidWav", 80u,  kSoftRez), // 24
    mel("MiniSquare", 80u,  kPwmPulse), // 25
    mel("Sqr Fltr 1", 80u,  kPwmPulse), // 26
    mel("Sqr Fltr 2", 80u,  kPwmPulse), // 27
    mel("VeloSquare", 80u,  kPwmPulse), // 28
    mel("Mini Tri",   79u,  kTriangleWave), // 29
    mel("Tri Filter", 79u,  kTriangleWave), // 30
    mel("Velo Tri",   79u,  kTriangleWave), // 31
    mel("Rectanglar", 80u,  kPwmPulse), // 32
    mel("Hard Sync",  81u,  kSyncLead), // 33
    mel("HSync/Rect", 81u,  kSyncLead), // 34
    mel("BrightSync", 81u,  kSyncLead), // 35
    mel("Rez Sync",   81u,  kSyncLead), // 36
    mel("Ring Mod",   93u,  kDigitalBell), // 37
    mel("RingMod V1", 93u,  kDigitalBell), // 38
    mel("RingMod V2", 93u,  kDigitalBell), // 39
    mel("OctaveLock", 86u,  kSyncLead), // 40
    mel("Diet Saw",   81u,  kAnalogSaw), // 41
    mel("Band Saw",   81u,  kAnalogSaw), // 42
    mel("Notch Saw",  81u,  kAnalogSaw), // 43
    mel("HiPassSaw1", 81u,  kAnalogSaw), // 44
    mel("HiPassSaw2", 81u,  kAnalogSaw), // 45
    mel("HiPassSaw3", 81u,  kAnalogSaw), // 46
    mel("HiPassSaw4", 81u,  kAnalogSaw), // 47
    mel("HiPassVel1", 81u,  kAnalogSaw), // 48
    mel("HiPassVel2", 81u,  kAnalogSaw), // 49
    mel("HiPassVel3", 81u,  kAnalogSaw), // 50
    mel("HiPassVel4", 81u,  kAnalogSaw), // 51
    mel("HiPassVel5", 81u,  kAnalogSaw), // 52
    mel("HiPassVel6", 81u,  kAnalogSaw), // 53
    mel("Cognitive",  99u,  kFormantWave), // 54
    mel("Additive 1", 88u,  kDigitalBell), // 55
    mel("Additive 2", 88u,  kDigitalBell), // 56
    mel("VeloAdditv", 88u,  kDigitalBell), // 57
    mel("Digital 1",  98u,  kDigitalBell), // 58
    mel("Digital 2",  98u,  kDigitalBell), // 59
    mel("Digital 3",  98u,  kDigitalBell), // 60
    mel("Digital 4",  98u,  kDigitalBell), // 61
    mel("Science 1",  98u,  kDigitalBell), // 62
    mel("Science 2",  98u,  kDigitalBell), // 63
    mel("Science 3",  98u,  kDigitalBell), // 64
    mel("Science 4",  98u,  kDigitalBell), // 65
    mel("VelScience", 98u,  kDigitalBell), // 66
    mel("Metal Wave", 93u,  kDigitalBell), // 67
    mel("Inharmonc1", 93u,  kDigitalBell), // 68
    mel("Inharmonc2", 93u,  kDigitalBell), // 69
};
static_assert(arraySize(kGroup09Wave) == 69u, "Group 9 count must match EPROM 0x010744");

// Group 10: Noise (14 waves)
inline constexpr Qs61WaveSpec kGroup10Noise[] = {
    mel("WhiteNoise", 122u, kNoiseWind), // 1
    mel("Spectral",   121u, kNoiseWind), // 2
    mel("Crickets",   123u, kNoiseWind), // 3
    mel("Rain Noise", 122u, kNoiseWind), // 4
    mel("FiltrNoise", 122u, kNoiseWind), // 5
    mel("ShapeNoise", 122u, kNoiseWind), // 6
    mel("VeloNoise1", 122u, kNoiseWind), // 7
    mel("VeloNoise2", 122u, kNoiseWind), // 8
    mel("VeloNoise3", 122u, kNoiseWind), // 9
    mel("NoiseLoop1", 122u, kNoiseWind), // 10
    mel("NoiseLoop2", 122u, kNoiseWind), // 11
    mel("NoiseLoop3", 122u, kNoiseWind), // 12
    mel("NoiseLoop4", 122u, kNoiseWind), // 13
    mel("NoiseLoop5", 122u, kNoiseWind), // 14
};
static_assert(arraySize(kGroup10Noise) == 14u, "Group 10 count must match EPROM 0x010744");

// Group 11: Voice (9 waves)
inline constexpr Qs61WaveSpec kGroup11Voice[] = {
    mel("VocalAhhs",  52u,  kChoirAah), // 1
    mel("Soft Ahhs",  52u,  kChoirAah), // 2
    mel("Ahhs Wave",  52u,  kChoirAah), // 3
    mel("VocalOohs",  53u,  kChoirOoh), // 4
    mel("Soft Oohs",  53u,  kChoirOoh), // 5
    mel("Oohs/Ahhs",  53u,  kChoirOoh), // 6
    mel("Ahhs/Oohs",  52u,  kChoirAah), // 7
    mel("Whistle",    78u,  kFlute, false, false, 24.0f), // 8
    mel("Phonic",     54u,  kFormantWave), // 9
};
static_assert(arraySize(kGroup11Voice) == 9u, "Group 11 count must match EPROM 0x010744");

// Group 12: Ethnic (16 waves)
inline constexpr Qs61WaveSpec kGroup12Ethnic[] = {
    mel("Sitar",      104u, kSitar, false, false, -12.0f), // 1
    mel("Sitar Wave", 104u, kSitar, false, false, -12.0f), // 2
    mel("Shamisen",   106u, kKoto), // 3
    mel("Koto",       107u, kKoto), // 4
    mel("DulcimerHd", 15u,  kHarp), // 5
    mel("DulcimerMd", 15u,  kHarp), // 6
    mel("DulcimerSf", 15u,  kHarp), // 7
    mel("DulcimrVel", 15u,  kHarp), // 8
    mel("DulcmrWave", 15u,  kHarp), // 9
    mel("MandlnTrem", 15u,  kSteelGuitar), // 10
    mel("Accordian",  21u,  kAccordion, false, false, -12.0f), // 11
    mel("Harmonica",  22u,  kAccordion), // 12
    mel("Banjo",      105u, kSteelGuitar, false, false, -12.0f), // 13
    mel("Kalimba",    108u, kMarimba), // 14
    mel("Steel Drum", 114u, kVibes), // 15
    mel("Tuned Pipe", 14u,  kTubularBell), // 16
};
static_assert(arraySize(kGroup12Ethnic) == 16u, "Group 12 count must match EPROM 0x010744");

// Group 13: Drums (82 waves)
inline constexpr Qs61WaveSpec kGroup13Drums[] = {
    kit("Stndrd Kit", kKitStd), // 1
    kit("Rock Kit 1", kKitPower), // 2
    kit("Rock Kit 2", kKitRoom), // 3
    kit("Dance Kit",  kKitElec), // 4
    kit("Brush Kit",  kKitBrush), // 5
    kit("ElctricKit", kKitElec), // 6
    kit("Tek Kit",    kKitElec), // 7
    kit("Rap Kit",    kKit808), // 8
    kit("Street Kit", kKit808), // 9
    kit("MetalliKit", kKitPower), // 10
    kit("HvyMtliKit", kKitPower), // 11
    kit("VeloMtlKit", kKitPower), // 12
    kit("Trip Kit 1", kKitElec), // 13
    kit("Trip Kit 2", kKit808), // 14
    kit("Trip Kit 3", kKitElec), // 15
    kit("Wild Kit",   kKitElec), // 16
    kit("Octave Kit", kKitStd), // 17
    kit("OrchstraKt", kKitOrch), // 18
    kit("Raga Kit",   kKitStd), // 19
    drm("FloppyKick", kKitJazz,  36, kDrumKick), // 20
    drm("PillowKick", kKitRoom,  35, kDrumKick), // 21
    drm("MasterKick", kKitStd,   36, kDrumKick), // 22
    drm("Metal Kick", kKitPower, 36, kDrumKick), // 23
    drm("Smoke Kick", kKitRoom,  36, kDrumKick), // 24
    drm("GrooveKik1", kKitElec,  36, kDrumKick), // 25
    drm("GrooveKik2", kKitElec,  35, kDrumKick), // 26
    drm("Sharp Kick", kKitStd,   36, kDrumKick), // 27
    drm("Tek Kick",   kKitElec,  36, kDrumKick), // 28
    drm("AnalogKick", kKit808,   36, kDrumKick), // 29
    drm("Rap Kick",   kKit808,   35, kDrumKick), // 30
    drm("FatWoodSnr", kKitRoom,  38, kDrumSnare), // 31
    drm("HR Snare",   kKitStd,   38, kDrumSnare), // 32
    drm("Master Snr", kKitRoom,  40, kDrumSnare), // 33
    drm("PiccoloSnr", kKitStd,   40, kDrumSnare), // 34
    drm("Electrnic1", kKitElec,  38, kDrumSnare), // 35
    drm("Electrnic2", kKitElec,  40, kDrumSnare), // 36
    drm("Rap Snare1", kKit808,   38, kDrumSnare), // 37
    drm("Rap Snare2", kKit808,   40, kDrumSnare), // 38
    drm("Tek Snare",  kKitElec,  40, kDrumSnare), // 39
    drm("Brush Snr",  kKitBrush, 38, kDrumSnare), // 40
    drm("Crosstick",  kKitStd,   37, kDrumSnare), // 41
    drm("Hi Tom",     kKitStd,   50, kDrumTom), // 42
    drm("Mid Tom",    kKitStd,   47, kDrumTom), // 43
    drm("Low Tom",    kKitStd,   45, kDrumTom), // 44
    mel("Cannon Tom", 117u, kDrumTom, false, true), // 45
    mel("Hex Tom",    118u, kDrumTom, false, true), // 46
    drm("Rap Tom",    kKit808,   45, kDrumTom), // 47
    drm("Closed Hat", kKitStd,   42, kDrumHatClosed), // 48
    drm("HalfOpnHat", kKitStd,   46, kDrumHatOpen), // 49
    drm("Open Hat",   kKitStd,   46, kDrumHatOpen), // 50
    drm("Foot Hat",   kKitStd,   44, kDrumHatClosed), // 51
    drm("TekHatClsd", kKitElec,  42, kDrumHatClosed), // 52
    drm("TekHatOpen", kKitElec,  46, kDrumHatOpen), // 53
    drm("RapHatClsd", kKit808,   42, kDrumHatClosed), // 54
    drm("RapHatOpen", kKit808,   46, kDrumHatOpen), // 55
    drm("CricketCHH", kKitElec,  42, kDrumHatClosed), // 56
    drm("CricketTIK", kKitStd,   42, kDrumHatClosed), // 57
    drm("CricktsOHH", kKitElec,  46, kDrumHatOpen), // 58
    drm("FltrNoisCH", kKitElec,  42, kDrumHatClosed), // 59
    drm("FltrNoisOH", kKitElec,  46, kDrumHatOpen), // 60
    drm("Ride Cym",   kKitStd,   51, kDrumCrash), // 61
    drm("Ride Bell",  kKitStd,   53, kDrumCrash), // 62
    drm("Crash Cym",  kKitStd,   49, kDrumCrash), // 63
    drm("Null/Crash", kKitStd,   57, kDrumCrash), // 64
    drm("Splash Cym", kKitStd,   55, kDrumCrash), // 65
    drm("China Cym",  kKitStd,   52, kDrumCrash), // 66
    drm("Rap Cymbal", kKit808,   49, kDrumCrash), // 67
    drm("RapCymWave", kKit808,   51, kDrumCrash, false), // 68
    kit("StndrdKtDM", kKitStd), // 69
    kit("RockKit1DM", kKitPower), // 70
    kit("RockKit2DM", kKitRoom), // 71
    kit("DanceKitDM", kKitElec), // 72
    kit("BrushKitDM", kKitBrush), // 73
    kit("ElctrcKtDM", kKitElec), // 74
    kit("Tek Kit DM", kKitElec), // 75
    kit("Rap Kit DM", kKit808), // 76
    kit("StreetKtDM", kKit808), // 77
    kit("TripKit1DM", kKitElec), // 78
    kit("TripKit2DM", kKit808), // 79
    kit("TripKit3DM", kKitElec), // 80
    kit("OctavKitDM", kKitStd), // 81
    kit("OrchstraDM", kKitOrch), // 82
};
static_assert(arraySize(kGroup13Drums) == 82u, "Group 13 count must match EPROM 0x010744");

// Group 14: Percus (61 waves)
inline constexpr Qs61WaveSpec kGroup14Percus[] = {
    mel("Agogo",      113u, kDrumPerc, false, true, 20.67f), // 1
    drm("Bongo",      kKitStd,   60, kDrumPerc), // 2
    drm("Cabasa",     kKitStd,   69, kDrumPerc), // 3
    drm("Castanet",   kKitStd,   85, kDrumPerc), // 4
    drm("Chimes 1",   kKitStd,   84, kDrumPerc), // 5
    drm("Chimes 2",   kKitStd,   84, kDrumPerc), // 6
    drm("Chimes 3",   kKitStd,   84, kDrumPerc), // 7
    drm("Clap Rap",   kKit808,   39, kDrumPerc), // 8
    drm("Clap Tek",   kKitElec,  39, kDrumPerc), // 9
    drm("Clave 1",    kKitStd,   75, kDrumPerc), // 10
    drm("Clave 2",    kKitStd,   75, kDrumPerc), // 11
    drm("Conga Hit1", kKitStd,   63, kDrumPerc), // 12
    drm("Conga Hit2", kKitStd,   64, kDrumPerc), // 13
    drm("CongaSlap1", kKitStd,   62, kDrumPerc), // 14
    drm("CongaSlap2", kKitStd,   62, kDrumPerc), // 15
    drm("Rap Conga",  kKit808,   63, kDrumPerc), // 16
    drm("Rap Rim",    kKit808,   37, kDrumPerc), // 17
    drm("Cowbell",    kKitStd,   56, kDrumPerc), // 18
    drm("RapCowbell", kKit808,   56, kDrumPerc), // 19
    drm("Cuica",      kKitStd,   78, kDrumPerc), // 20
    drm("Djembe Hi",  kKitStd,   63, kDrumPerc), // 21
    drm("Djembe Low", kKitStd,   64, kDrumPerc), // 22
    drm("Drumstix",   kKitStd,   31, kDrumPerc), // 23
    drm("FingerSnap", kKitStd,   28, kDrumPerc), // 24
    drm("GuiroLong1", kKitStd,   74, kDrumPerc), // 25
    drm("GuiroLong2", kKitStd,   74, kDrumPerc), // 26
    drm("GuiroShort", kKitStd,   73, kDrumPerc), // 27
    drm("Maracas",    kKitStd,   70, kDrumPerc), // 28
    drm("SmbaWhstl1", kKitStd,   72, kDrumPerc), // 29
    drm("SmbaWhstl2", kKitStd,   72, kDrumPerc), // 30
    drm("ShortWhstl", kKitStd,   71, kDrumPerc), // 31
    drm("Shaker Hi",  kKitStd,   82, kDrumPerc), // 32
    drm("Shaker Low", kKitStd,   82, kDrumPerc), // 33
    drm("Sleighbel1", kKitStd,   83, kDrumPerc), // 34
    drm("Sleighbel2", kKitStd,   83, kDrumPerc), // 35
    drm("Tabla Ga",   kKitStd,   64, kDrumPerc), // 36
    drm("Tabla Ka",   kKitStd,   62, kDrumPerc), // 37
    drm("Tabla Ka 2", kKitStd,   62, kDrumPerc), // 38
    drm("Tabla Na",   kKitStd,   60, kDrumPerc), // 39
    drm("Tabla Te",   kKitStd,   62, kDrumPerc), // 40
    drm("Tabla Te 2", kKitStd,   61, kDrumPerc), // 41
    drm("Tabla Tin",  kKitStd,   63, kDrumPerc), // 42
    mel("Taiko Drum", 116u, kDrumTom, false, true), // 43
    drm("Taiko Rim",  kKitStd,   37, kDrumPerc), // 44
    drm("Talk Down",  kKitStd,   61, kDrumPerc), // 45
    drm("Talk Up",    kKitStd,   60, kDrumPerc), // 46
    drm("Tambourine", kKitStd,   54, kDrumPerc), // 47
    drm("Timbale",    kKitStd,   65, kDrumPerc), // 48
    mel("Timpani",    47u,  kDrumTom, false, true, -24.0f), // 49
    mel("Null/Timp",  47u,  kDrumTom, false, true, -24.0f), // 50
    drm("Triangle 1", kKitStd,   81, kDrumPerc), // 51
    drm("Triangle 2", kKitStd,   81, kDrumPerc), // 52
    drm("TrianglSf1", kKitStd,   80, kDrumPerc), // 53
    drm("TrianglSf2", kKitStd,   80, kDrumPerc), // 54
    drm("Udu Hi",     kKitStd,   60, kDrumPerc), // 55
    drm("Udu Mid",    kKitStd,   61, kDrumPerc), // 56
    drm("Udu Low",    kKitStd,   64, kDrumPerc), // 57
    drm("Udu Slap",   kKitStd,   62, kDrumPerc), // 58
    drm("Vibrasmak1", kKitStd,   58, kDrumPerc), // 59
    drm("Vibrasmak2", kKitStd,   58, kDrumPerc), // 60
    mel("Wood Block", 115u, kDrumPerc, false, true), // 61
};
static_assert(arraySize(kGroup14Percus) == 61u, "Group 14 count must match EPROM 0x010744");

// Group 15: Snd FX (73 waves)
inline constexpr Qs61WaveSpec kGroup15SndFx[] = {
    mel("Rain 1",     122u, kNoiseWind), // 1
    mel("Rain 2",     122u, kNoiseWind), // 2
    mel("Bird Tweet", 123u, kSfxSweep, false, true), // 3
    mel("Bird Loop",  123u, kNoiseWind, false, false, -11.28f), // 4
    mel("Telephone",  124u, kSfxSweep, false, true, 10.51f), // 5
    mel("Jungle 1",   123u, kNoiseWind), // 6
    mel("Jungle 2",   123u, kNoiseWind), // 7
    mel("Jungle 3",   123u, kNoiseWind), // 8
    mel("Jungle 4",   123u, kNoiseWind), // 9
    drm("GoatsNails", kKitStd,   70, kDrumPerc), // 10
    drm("ScrtchPul1", kKitStd,   30, kSfxSweep), // 11
    drm("ScrtchPul2", kKitStd,   30, kSfxSweep), // 12
    drm("ScrtchPsh1", kKitStd,   29, kSfxSweep), // 13
    drm("ScrtchPsh2", kKitStd,   29, kSfxSweep), // 14
    drm("ScratchLp1", kKitStd,   30, kSfxSweep, false), // 15
    drm("ScratchLp2", kKitStd,   30, kSfxSweep, false), // 16
    drm("ScrtchPLp1", kKitStd,   30, kSfxSweep, false), // 17
    drm("ScrtchPLp2", kKitStd,   29, kSfxSweep, false), // 18
    drm("ScrtchPLp3", kKitStd,   30, kSfxSweep, false), // 19
    drm("ScrtchPLp4", kKitStd,   29, kSfxSweep, false), // 20
    mel("Orch Hit",   55u,  kBrassSection, false, true), // 21
    mel("Null/Orch",  55u,  kBrassSection, false, true), // 22
    mel("Dance Hit",  55u,  kSynthBrass, false, true), // 23
    mel("Null/Dance", 55u,  kSynthBrass, false, true), // 24
    drm("Rez Zip",    kKitStd,   27, kSfxSweep), // 25
    drm("RezAttack1", kKitStd,   27, kSfxSweep), // 26
    drm("RezAttack2", kKitStd,   27, kSfxSweep), // 27
    drm("RezAttkVel", kKitStd,   27, kSfxSweep), // 28
    drm("Zap Attk 1", kKitStd,   27, kSfxSweep), // 29
    drm("Zap Attk 2", kKitStd,   27, kSfxSweep), // 30
    drm("Zap Attk 3", kKitStd,   27, kSfxSweep), // 31
    mel("Fret Noise", 120u, kMutedGuitar, false, true, 7.0f), // 32
    mel("Sci Loop 1", 103u, kSfxSweep), // 33
    mel("Sci Loop 2", 103u, kSfxSweep), // 34
    mel("Sci Loop 3", 103u, kSfxSweep), // 35
    mel("Bit Field1", 102u, kSfxSweep), // 36
    mel("Bit Field2", 102u, kSfxSweep), // 37
    mel("Bit Field3", 102u, kSfxSweep), // 38
    mel("Bit Field4", 102u, kSfxSweep), // 39
    mel("Bit Field5", 102u, kSfxSweep), // 40
    mel("Bit Field6", 102u, kSfxSweep), // 41
    mel("WavLoop1.0", 98u,  kFormantWave), // 42
    mel("WavLoop1.1", 98u,  kFormantWave), // 43
    mel("WavLoop1.2", 98u,  kFormantWave), // 44
    mel("WavLoop1.3", 98u,  kFormantWave), // 45
    mel("WavLoop1.4", 98u,  kFormantWave), // 46
    mel("WavLoop1.5", 98u,  kFormantWave), // 47
    mel("WavLoop1.6", 98u,  kFormantWave), // 48
    mel("WavLoop1.7", 98u,  kFormantWave), // 49
    mel("WavLoop1.8", 98u,  kFormantWave), // 50
    mel("WavLoop2.0", 99u,  kFormantWave), // 51
    mel("WavLoop2.1", 99u,  kFormantWave), // 52
    mel("WavLoop2.2", 99u,  kFormantWave), // 53
    mel("WavLoop2.3", 99u,  kFormantWave), // 54
    mel("WavLoop2.4", 99u,  kFormantWave), // 55
    mel("WavLoop2.5", 99u,  kFormantWave), // 56
    mel("WavLoop2.6", 99u,  kFormantWave), // 57
    mel("WavLoop2.7", 99u,  kFormantWave), // 58
    mel("WavLoop2.8", 99u,  kFormantWave), // 59
    mel("WavLoop3.0", 102u, kSfxSweep), // 60
    mel("WavLoop3.1", 102u, kSfxSweep), // 61
    mel("WavLoop3.2", 102u, kSfxSweep), // 62
    mel("WavLoop3.3", 102u, kSfxSweep), // 63
    mel("WavLoop3.4", 102u, kSfxSweep), // 64
    mel("WavLoop3.5", 102u, kSfxSweep), // 65
    mel("WavLoop4.0", 103u, kSfxSweep), // 66
    mel("WavLoop4.1", 103u, kSfxSweep), // 67
    mel("WavLoop4.2", 103u, kSfxSweep), // 68
    mel("WavLoop4.3", 103u, kSfxSweep), // 69
    mel("WavLoop4.4", 103u, kSfxSweep), // 70
    mel("WavLoop4.5", 103u, kSfxSweep), // 71
    mel("D-Scrape",   93u,  kSfxSweep, false, true), // 72
    mel("D-ScrapeLp", 93u,  kSfxSweep), // 73
};
static_assert(arraySize(kGroup15SndFx) == 73u, "Group 15 count must match EPROM 0x010744");

// Group 24: Rhythm (shared by drum-mode group 61) (90 waves)
inline constexpr Qs61WaveSpec kGroup24Rhythm[] = {
    drm("Psi Beat 1", kKitElec,  36, kHatBeatLoop, false), // 1
    drm("Psi Beat 2", kKitElec,  36, kHatBeatLoop, false), // 2
    drm("Psi Beat 3", kKitElec,  36, kHatBeatLoop, false), // 3
    drm("Psi Beat 4", kKitElec,  36, kHatBeatLoop, false), // 4
    drm("Psi Beat 5", kKitElec,  36, kHatBeatLoop, false), // 5
    drm("Psi Beat 6", kKitElec,  36, kHatBeatLoop, false), // 6
    drm("Psi Beat 7", kKitElec,  36, kHatBeatLoop, false), // 7
    drm("Psi Beat 8", kKitElec,  36, kHatBeatLoop, false), // 8
    drm("Psi Beat 9", kKitElec,  36, kHatBeatLoop, false), // 9
    drm("Psi Beat10", kKitElec,  36, kHatBeatLoop, false), // 10
    drm("Psi Beat11", kKitElec,  36, kHatBeatLoop, false), // 11
    drm("Psi Beat12", kKitElec,  36, kHatBeatLoop, false), // 12
    drm("Kick Loop1", kKitStd,   36, kDrumKick, false), // 13
    drm("Kick Loop2", kKitStd,   36, kDrumKick, false), // 14
    drm("Kick Loop3", kKitStd,   36, kDrumKick, false), // 15
    drm("Kick Loop4", kKitStd,   36, kDrumKick, false), // 16
    drm("Kick Loop5", kKitStd,   36, kDrumKick, false), // 17
    drm("Kick Loop6", kKitStd,   36, kDrumKick, false), // 18
    drm("Kick Loop7", kKitElec,  36, kDrumKick, false), // 19
    drm("Kick Loop8", kKitElec,  36, kDrumKick, false), // 20
    drm("Kick Loop9", kKitElec,  36, kDrumKick, false), // 21
    drm("KickLoop10", kKitElec,  36, kDrumKick, false), // 22
    drm("KickLoop11", kKitElec,  36, kDrumKick, false), // 23
    drm("Snare Lp 1", kKitStd,   38, kDrumSnare, false), // 24
    drm("Snare Lp 2", kKitStd,   38, kDrumSnare, false), // 25
    drm("Snare Lp 3", kKitStd,   38, kDrumSnare, false), // 26
    drm("Snare Lp 4", kKitStd,   38, kDrumSnare, false), // 27
    drm("Snare Lp 5", kKitStd,   38, kDrumSnare, false), // 28
    drm("Snare Lp 6", kKitStd,   38, kDrumSnare, false), // 29
    drm("Snare Lp 7", kKitStd,   38, kDrumSnare, false), // 30
    drm("Snare Lp 8", kKitStd,   38, kDrumSnare, false), // 31
    drm("Snare Lp 9", kKitStd,   38, kDrumSnare, false), // 32
    drm("SnareBeat1", kKitElec,  38, kDrumSnare, false), // 33
    drm("SnareBeat2", kKitElec,  38, kDrumSnare, false), // 34
    drm("SnareBeat3", kKitElec,  38, kDrumSnare, false), // 35
    drm("SnareBeat4", kKitElec,  38, kDrumSnare, false), // 36
    drm("SnareBeat5", kKitElec,  38, kDrumSnare, false), // 37
    drm("Back Beat1", kKitStd,   38, kHatBeatLoop, false), // 38
    drm("Back Beat2", kKitStd,   38, kHatBeatLoop, false), // 39
    drm("Back Beat3", kKitStd,   38, kHatBeatLoop, false), // 40
    drm("Back Beat4", kKitStd,   38, kHatBeatLoop, false), // 41
    drm("Hat1 Clsd1", kKitStd,   42, kDrumHatClosed, false), // 42
    drm("Hat1 Clsd2", kKitStd,   42, kDrumHatClosed, false), // 43
    drm("Hat1 Foot",  kKitStd,   44, kDrumHatClosed, false), // 44
    drm("Hat1 Open1", kKitStd,   46, kDrumHatOpen, false), // 45
    drm("Hat1 Open2", kKitStd,   46, kDrumHatOpen, false), // 46
    drm("Hat2 Clsd1", kKitElec,  42, kDrumHatClosed, false), // 47
    drm("Hat2 Clsd2", kKitElec,  42, kDrumHatClosed, false), // 48
    drm("Hat2 Foot",  kKitElec,  44, kDrumHatClosed, false), // 49
    drm("Hat2 Open1", kKitElec,  46, kDrumHatOpen, false), // 50
    drm("Hat2 Open2", kKitElec,  46, kDrumHatOpen, false), // 51
    drm("Hat3 Clsd1", kKit808,   42, kDrumHatClosed, false), // 52
    drm("Hat3 Clsd2", kKit808,   42, kDrumHatClosed, false), // 53
    drm("Hat3 Open1", kKit808,   46, kDrumHatOpen, false), // 54
    drm("Hat3 Open2", kKit808,   46, kDrumHatOpen, false), // 55
    drm("Hat Beat 1", kKitStd,   42, kHatBeatLoop, false), // 56: EPROM override
    drm("Hat Beat 2", kKitStd,   42, kHatBeatLoop, false), // 57: EPROM override
    drm("Hat Beat 3", kKitStd,   42, kHatBeatLoop, false), // 58: EPROM override
    drm("Hat Beat 4", kKitStd,   42, kHatBeatLoop, false), // 59: EPROM override
    drm("Hat Beat 5", kKitStd,   42, kHatBeatLoop, false), // 60: EPROM override
    drm("Hat Beat 6", kKitStd,   42, kHatBeatLoop, false), // 61: EPROM override
    drm("Hat Beat 7", kKitStd,   42, kHatBeatLoop, false), // 62
    drm("Hat Beat 8", kKitStd,   42, kHatBeatLoop, false), // 63
    drm("Hat Beat 9", kKitStd,   42, kHatBeatLoop, false), // 64
    drm("Hat Beat10", kKitStd,   42, kHatBeatLoop, false), // 65
    drm("Agogo Loop", kKitStd,   67, kDrumPerc, false), // 66
    drm("Bongo Loop", kKitStd,   60, kDrumPerc, false), // 67
    drm("CabasaLoop", kKitStd,   69, kDrumPerc, false), // 68
    drm("CastanetLp", kKitStd,   85, kDrumPerc, false), // 69
    drm("CongaLoop1", kKitStd,   63, kDrumPerc, false), // 70
    drm("Shaker Lp1", kKitStd,   82, kDrumPerc, false), // 71
    drm("Shaker Lp2", kKitStd,   82, kDrumPerc, false), // 72
    drm("SleighLoop", kKitStd,   83, kDrumPerc, false), // 73
    drm("TablaGa Lp", kKitStd,   64, kDrumPerc, false), // 74: manual: "Tabla Ga Lp"
    drm("TablaKa Lp", kKitStd,   62, kDrumPerc, false), // 75: manual: "Tabla Ka Lp"
    drm("TablaNa Lp", kKitStd,   60, kDrumPerc, false), // 76: manual: "Tabla Na Lp"
    drm("TablaTe Lp", kKitStd,   62, kDrumPerc, false), // 77: manual: "Tabla Te Lp"
    drm("TablaTinLp", kKitStd,   63, kDrumPerc, false), // 78: manual: "TablaTin Lp"
    drm("Taiko Loop", kKitStd,   86, kDrumTom, false), // 79
    drm("PercBeat1",  kKitStd,   63, kHatBeatLoop, false), // 80
    drm("PercBeat2",  kKitStd,   63, kHatBeatLoop, false), // 81
    drm("PercBeat3",  kKitStd,   60, kHatBeatLoop, false), // 82
    drm("PercBeat4",  kKitStd,   64, kHatBeatLoop, false), // 83
    mel("VoiceLoop1", 54u,  kChoirAah), // 84
    mel("VoiceLoop2", 54u,  kChoirOoh), // 85
    mel("PhonicLoop", 54u,  kFormantWave), // 86
    drm("SpinalLoop", kKitElec,  38, kHatBeatLoop, false), // 87
    drm("Tri Loop 1", kKitStd,   81, kDrumPerc, false), // 88: manual: "Tr Loop 1" / "Tri Loop"
    drm("Tri Loop 2", kKitStd,   81, kDrumPerc, false), // 89
    mel("Orch Loop",  55u,  kBrassSection), // 90
};
static_assert(arraySize(kGroup24Rhythm) == 90u, "Group 24 count must match EPROM 0x010744");

// Group 48: Kick (drum mode) (21 waves)
inline constexpr Qs61WaveSpec kGroup48Kick[] = {
    drm("FloppyKik1", kKitJazz,  36, kDrumKick), // 1
    drm("FloppyKik2", kKitJazz,  35, kDrumKick), // 2
    drm("FloppyKikV", kKitJazz,  36, kDrumKick), // 3
    drm("MasterKik1", kKitStd,   36, kDrumKick), // 4
    drm("MasterKik2", kKitStd,   35, kDrumKick), // 5
    drm("MasterKikV", kKitStd,   36, kDrumKick), // 6
    drm("MetalKick1", kKitPower, 36, kDrumKick), // 7
    drm("MetalKick2", kKitPower, 35, kDrumKick), // 8
    drm("MetalKickV", kKitPower, 36, kDrumKick), // 9
    drm("GrooveKik1", kKitElec,  36, kDrumKick), // 10
    drm("GrooveKik2", kKitElec,  35, kDrumKick), // 11
    drm("GrooveKikV", kKitElec,  36, kDrumKick), // 12
    drm("Sharp Kick", kKitStd,   36, kDrumKick), // 13
    drm("Tek Kick 1", kKitElec,  36, kDrumKick), // 14
    drm("Tek Kick 2", kKitElec,  35, kDrumKick), // 15
    drm("Tek Kick V", kKitElec,  36, kDrumKick), // 16
    drm("AnalogKik1", kKit808,   36, kDrumKick), // 17
    drm("AnalogKik2", kKit808,   35, kDrumKick), // 18
    drm("AnalogKik3", kKit808,   35, kDrumKick), // 19
    drm("AnalogKikV", kKit808,   36, kDrumKick), // 20
    drm("Rap Kick",   kKit808,   35, kDrumKick), // 21
};
static_assert(arraySize(kGroup48Kick) == 21u, "Group 48 count must match EPROM 0x010744");

// Group 49: Snare (drum mode) (26 waves)
inline constexpr Qs61WaveSpec kGroup49Snare[] = {
    drm("Fat Wood 1", kKitRoom,  38, kDrumSnare), // 1
    drm("Fat Wood 2", kKitRoom,  40, kDrumSnare), // 2
    drm("Fat Wood V", kKitRoom,  38, kDrumSnare), // 3
    drm("HR Snare 1", kKitStd,   38, kDrumSnare), // 4
    drm("HR Snare 2", kKitStd,   40, kDrumSnare), // 5
    drm("HR Snare V", kKitStd,   38, kDrumSnare), // 6
    drm("MasterSnr1", kKitRoom,  40, kDrumSnare), // 7
    drm("MasterSnr2", kKitRoom,  38, kDrumSnare), // 8
    drm("MasterSnrV", kKitRoom,  40, kDrumSnare), // 9
    drm("Piccolo 1",  kKitStd,   40, kDrumSnare), // 10
    drm("Piccolo 2",  kKitStd,   40, kDrumSnare), // 11
    drm("Piccolo V",  kKitStd,   40, kDrumSnare), // 12
    drm("Electronc1", kKitElec,  38, kDrumSnare), // 13
    drm("Electronc2", kKitElec,  40, kDrumSnare), // 14
    drm("ElectroncV", kKitElec,  38, kDrumSnare), // 15
    drm("Rap Snare1", kKit808,   38, kDrumSnare), // 16
    drm("Rap Snare2", kKit808,   40, kDrumSnare), // 17
    drm("Tek Snare1", kKitElec,  38, kDrumSnare), // 18
    drm("Tek Snare2", kKitElec,  40, kDrumSnare), // 19
    drm("Tek SnareV", kKitElec,  38, kDrumSnare), // 20
    drm("Brush Hit1", kKitBrush, 38, kDrumSnare), // 21
    drm("Brush Hit2", kKitBrush, 39, kDrumSnare), // 22
    drm("Brush HitV", kKitBrush, 40, kDrumSnare), // 23
    drm("Crosstick1", kKitStd,   37, kDrumSnare), // 24
    drm("Crosstick2", kKitStd,   37, kDrumSnare), // 25
    drm("CrosstickV", kKitStd,   37, kDrumSnare), // 26
};
static_assert(arraySize(kGroup49Snare) == 26u, "Group 49 count must match EPROM 0x010744");

// Group 50: Toms (drum mode) (33 waves)
inline constexpr Qs61WaveSpec kGroup50Toms[] = {
    drm("HiRackTom1", kKitStd,   50, kDrumTom), // 1
    drm("HiRackTom2", kKitStd,   50, kDrumTom), // 2
    drm("HiRackTomV", kKitStd,   50, kDrumTom), // 3
    drm("MdRackTom1", kKitStd,   48, kDrumTom), // 4
    drm("MdRackTom2", kKitStd,   48, kDrumTom), // 5
    drm("MdRackTomV", kKitStd,   48, kDrumTom), // 6
    drm("LoRackTom1", kKitStd,   47, kDrumTom), // 7
    drm("LoRackTom2", kKitStd,   47, kDrumTom), // 8
    drm("LoRackTomV", kKitStd,   47, kDrumTom), // 9
    drm("HiFlrTom 1", kKitStd,   45, kDrumTom), // 10
    drm("HiFlrTom 2", kKitStd,   45, kDrumTom), // 11
    drm("HiFlrTom V", kKitStd,   45, kDrumTom), // 12
    drm("MidFlrTom1", kKitStd,   43, kDrumTom), // 13: manual: "MidFlrTom 1"
    drm("MidFlrTom2", kKitStd,   43, kDrumTom), // 14: manual: "MidFlrTom 2"
    drm("MidFlrTomV", kKitStd,   43, kDrumTom), // 15: manual: "MidFlrTom V"
    drm("LowFlrTom1", kKitStd,   41, kDrumTom), // 16
    drm("LowFlrTom2", kKitStd,   41, kDrumTom), // 17
    drm("LowFlrTomV", kKitStd,   41, kDrumTom), // 18
    drm("CanonTomH1", kKitPower, 48, kDrumTom), // 19
    drm("CanonTomH2", kKitPower, 48, kDrumTom), // 20
    drm("CanonTomHV", kKitPower, 48, kDrumTom), // 21
    drm("CanonTomM1", kKitPower, 45, kDrumTom), // 22
    drm("CanonTomM2", kKitPower, 45, kDrumTom), // 23
    drm("CanonTomMV", kKitPower, 45, kDrumTom), // 24
    drm("CanonTomL1", kKitPower, 41, kDrumTom), // 25
    drm("CanonTomL2", kKitPower, 41, kDrumTom), // 26: EPROM override
    drm("CanonTomLV", kKitPower, 41, kDrumTom), // 27
    drm("Hex Tom Hi", kKitElec,  48, kDrumTom), // 28
    drm("Hex Tom Md", kKitElec,  45, kDrumTom), // 29
    drm("Hex Tom Lo", kKitElec,  41, kDrumTom), // 30
    drm("RapTomHi",   kKit808,   48, kDrumTom), // 31
    drm("RapTomMid",  kKit808,   45, kDrumTom), // 32
    drm("RapTomLow",  kKit808,   41, kDrumTom), // 33
};
static_assert(arraySize(kGroup50Toms) == 33u, "Group 50 count must match EPROM 0x010744");

// Group 51: Cymbal (drum mode) (43 waves)
inline constexpr Qs61WaveSpec kGroup51Cymbal[] = {
    drm("ClosedHat1", kKitStd,   42, kDrumHatClosed), // 1
    drm("ClosedHat2", kKitStd,   42, kDrumHatClosed), // 2
    drm("ClosedHatV", kKitStd,   42, kDrumHatClosed), // 3
    drm("Tight Hat",  kKitStd,   42, kDrumHatClosed), // 4
    drm("Loose Hat",  kKitStd,   46, kDrumHatOpen), // 5
    drm("Slosh Hat",  kKitStd,   46, kDrumHatOpen), // 6
    drm("Foot Hat 1", kKitStd,   44, kDrumHatClosed), // 7
    drm("Foot Hat 2", kKitStd,   44, kDrumHatClosed), // 8
    drm("Velo Hat 1", kKitStd,   42, kDrumHatClosed), // 9
    drm("Velo Hat 2", kKitStd,   42, kDrumHatClosed), // 10
    drm("Velo Hat 3", kKitStd,   42, kDrumHatClosed), // 11
    drm("TekHatClsd", kKitElec,  42, kDrumHatClosed), // 12
    drm("TekHatOpen", kKitElec,  46, kDrumHatOpen), // 13
    drm("RapHatClsd", kKit808,   42, kDrumHatClosed), // 14
    drm("RapHatHalf", kKit808,   46, kDrumHatOpen), // 15
    drm("RapHatOpen", kKit808,   46, kDrumHatOpen), // 16
    drm("CricktHat1", kKitElec,  42, kDrumHatClosed), // 17
    drm("CricktHat2", kKitElec,  46, kDrumHatOpen), // 18
    drm("FilterHat1", kKitElec,  42, kDrumHatClosed), // 19
    drm("FilterHat2", kKitElec,  42, kDrumHatClosed), // 20
    drm("FilterHat3", kKitElec,  46, kDrumHatOpen), // 21
    drm("Ride Cym",   kKitStd,   51, kDrumCrash), // 22
    drm("Ride Cym 2", kKitStd,   59, kDrumCrash), // 23
    drm("RideCym V1", kKitStd,   51, kDrumCrash), // 24
    drm("RideCym V2", kKitStd,   59, kDrumCrash), // 25
    drm("RideBell 1", kKitStd,   53, kDrumCrash), // 26
    drm("RideBell 2", kKitStd,   53, kDrumCrash), // 27
    drm("RideBell V", kKitStd,   53, kDrumCrash), // 28
    drm("Crash Cym1", kKitStd,   49, kDrumCrash), // 29
    drm("Crash Cym2", kKitStd,   57, kDrumCrash), // 30
    drm("SplashCym1", kKitStd,   55, kDrumCrash), // 31
    drm("SplashCym2", kKitStd,   55, kDrumCrash), // 32
    drm("SplashCym3", kKitStd,   55, kDrumCrash), // 33
    drm("China Cym1", kKitStd,   52, kDrumCrash), // 34
    drm("China Cym2", kKitStd,   52, kDrumCrash), // 35
    drm("RapCymbal1", kKit808,   49, kDrumCrash), // 36
    drm("RapCymbal2", kKit808,   57, kDrumCrash), // 37
    drm("RapCymWave", kKit808,   51, kDrumCrash, false), // 38
    drm("Open Hat 1", kKitStd,   46, kDrumHatOpen), // 39
    drm("Open Hat 2", kKitStd,   46, kDrumHatOpen), // 40
    drm("Open Hat 3", kKitStd,   46, kDrumHatOpen), // 41
    drm("Open Hat V", kKitStd,   46, kDrumHatOpen), // 42
    drm("RideCym V3", kKitStd,   51, kDrumCrash), // 43
};
static_assert(arraySize(kGroup51Cymbal) == 43u, "Group 51 count must match EPROM 0x010744");

// Group 52: Percus (drum mode) (75 waves)
inline constexpr Qs61WaveSpec kGroup52Percus[] = {
    drm("Agogo Hi",   kKitStd,   67, kDrumPerc), // 1
    drm("Agogo Low",  kKitStd,   68, kDrumPerc), // 2
    drm("Bongo Hi",   kKitStd,   60, kDrumPerc), // 3
    drm("Bongo Low",  kKitStd,   61, kDrumPerc), // 4
    drm("Brake Drum", kKitStd,   67, kDrumPerc), // 5
    drm("Cabasa",     kKitStd,   69, kDrumPerc), // 6
    drm("Castanet",   kKitStd,   85, kDrumPerc), // 7
    drm("Chimes 1",   kKitStd,   84, kDrumPerc), // 8
    drm("Chimes 2",   kKitStd,   84, kDrumPerc), // 9
    drm("Clap Rap",   kKit808,   39, kDrumPerc), // 10
    drm("Clap Tek",   kKitElec,  39, kDrumPerc), // 11
    drm("Clave",      kKitStd,   75, kDrumPerc), // 12
    drm("Conga Hi",   kKitStd,   63, kDrumPerc), // 13
    drm("Conga Low",  kKitStd,   64, kDrumPerc), // 14
    drm("Conga Slap", kKitStd,   62, kDrumPerc), // 15
    drm("RapCongaHi", kKit808,   63, kDrumPerc), // 16
    drm("RapCongaMd", kKit808,   62, kDrumPerc), // 17
    drm("RapCongaLo", kKit808,   64, kDrumPerc), // 18
    drm("Rap Rim",    kKit808,   37, kDrumPerc), // 19
    drm("Rap Tone",   kKit808,   47, kDrumPerc), // 20
    drm("Cowbell",    kKitStd,   56, kDrumPerc), // 21
    drm("RapCowbell", kKit808,   56, kDrumPerc), // 22
    drm("Cuica",      kKitStd,   78, kDrumPerc), // 23
    drm("Djembe Hi",  kKitStd,   63, kDrumPerc), // 24
    drm("Djembe Low", kKitStd,   64, kDrumPerc), // 25
    drm("Drumstix",   kKitStd,   31, kDrumPerc), // 26
    drm("FingerSnap", kKitStd,   28, kDrumPerc), // 27
    drm("Guiro Long", kKitStd,   74, kDrumPerc), // 28
    drm("Guiro Med",  kKitStd,   74, kDrumPerc), // 29
    drm("GuiroShort", kKitStd,   73, kDrumPerc), // 30
    drm("Ice Block",  kKitStd,   76, kDrumPerc), // 31
    mel("Kalimba Hi", 108u, kMarimba, false, true), // 32
    mel("KalimbaLow", 108u, kMarimba, false, true), // 33
    drm("Maracas",    kKitStd,   70, kDrumPerc), // 34
    drm("SambaWhstl", kKitStd,   72, kDrumPerc), // 35
    drm("SambaShort", kKitStd,   71, kDrumPerc), // 36
    drm("Shaker1 Hi", kKitStd,   82, kDrumPerc), // 37
    drm("Shaker1Low", kKitStd,   82, kDrumPerc), // 38
    drm("Shaker2 Hi", kKitStd,   82, kDrumPerc), // 39
    drm("Shaker2Low", kKitStd,   82, kDrumPerc), // 40
    drm("Sleighbl 1", kKitStd,   83, kDrumPerc), // 41
    drm("Sleighbl 2", kKitStd,   83, kDrumPerc), // 42
    mel("SteelDrmHi", 114u, kVibes, false, true), // 43
    mel("SteelDrmLo", 114u, kVibes, false, true), // 44
    drm("TablaGa Hi", kKitStd,   63, kDrumPerc), // 45
    drm("TablaGaLow", kKitStd,   64, kDrumPerc), // 46
    drm("Tabla Ka",   kKitStd,   62, kDrumPerc), // 47
    drm("TablaNa Hi", kKitStd,   60, kDrumPerc), // 48
    drm("TablaNaLow", kKitStd,   61, kDrumPerc), // 49
    drm("Tabla Te",   kKitStd,   62, kDrumPerc), // 50
    drm("TablaTinHi", kKitStd,   60, kDrumPerc), // 51
    drm("TablaTinLo", kKitStd,   63, kDrumPerc), // 52
    drm("Taiko Hi",   kKitStd,   86, kDrumTom), // 53
    drm("Taiko Low",  kKitStd,   87, kDrumTom), // 54
    drm("Taiko Rim",  kKitStd,   37, kDrumPerc), // 55
    drm("Talk Up Hi", kKitStd,   60, kDrumPerc), // 56
    drm("Talk Up Lo", kKitStd,   61, kDrumPerc), // 57
    drm("TalkDownHi", kKitStd,   61, kDrumPerc), // 58
    drm("TalkDownLo", kKitStd,   64, kDrumPerc), // 59
    drm("Tambourin1", kKitStd,   54, kDrumPerc), // 60
    drm("Tambourin2", kKitStd,   54, kDrumPerc), // 61
    drm("Timbale Hi", kKitStd,   65, kDrumPerc), // 62
    drm("TimbaleLow", kKitStd,   66, kDrumPerc), // 63
    mel("Timpani Hi", 47u,  kDrumTom, false, true), // 64
    mel("TimpaniMid", 47u,  kDrumTom, false, true), // 65
    mel("TimpaniLow", 47u,  kDrumTom, false, true), // 66
    drm("Triangle",   kKitStd,   81, kDrumPerc), // 67
    drm("TriangleSf", kKitStd,   80, kDrumPerc), // 68
    drm("Udu Hi",     kKitStd,   60, kDrumPerc), // 69
    drm("Udu Mid",    kKitStd,   61, kDrumPerc), // 70
    drm("Udu Low",    kKitStd,   64, kDrumPerc), // 71
    drm("Udu Slap",   kKitStd,   62, kDrumPerc), // 72
    drm("Vibrasmack", kKitStd,   58, kDrumPerc), // 73
    drm("WoodBlokHi", kKitStd,   76, kDrumPerc), // 74
    drm("WoodBlokLo", kKitStd,   77, kDrumPerc), // 75
};
static_assert(arraySize(kGroup52Percus) == 75u, "Group 52 count must match EPROM 0x010744");

// Group 53: Snd FX (drum mode) (82 waves)
inline constexpr Qs61WaveSpec kGroup53SndFx[] = {
    mel("Bird Tweet", 123u, kSfxSweep, false, true), // 1
    mel("Bird Chirp", 123u, kSfxSweep, false, true), // 2
    mel("Bird Loop",  123u, kNoiseWind), // 3
    mel("Fret Noise", 120u, kMutedGuitar, false, true), // 4
    mel("Fret Wipe",  120u, kMutedGuitar, false, true), // 5
    mel("Orch Hit",   55u,  kBrassSection, false, true), // 6
    mel("Dance Hit",  55u,  kSynthBrass, false, true), // 7
    mel("Jungle 1",   123u, kNoiseWind), // 8
    mel("Jungle 2",   123u, kNoiseWind), // 9
    mel("Applause",   126u, kNoiseWind, false, true), // 10
    drm("GoatsNails", kKitStd,   70, kDrumPerc), // 11
    mel("Brook",      122u, kNoiseWind), // 12
    mel("Hi Bow",     40u,  kStringsSolo, false, true), // 13
    mel("Low Bow",    42u,  kStringsSolo, false, true), // 14
    mel("ShapeNzHi",  122u, kNoiseWind, false, true), // 15
    mel("ShapeNzMid", 122u, kNoiseWind, false, true), // 16
    mel("ShapeNzLow", 122u, kNoiseWind, false, true), // 17
    drm("ScrtchPull", kKitStd,   30, kSfxSweep), // 18
    drm("ScrtchPush", kKitStd,   29, kSfxSweep), // 19
    drm("ScrtchLoop", kKitStd,   30, kSfxSweep, false), // 20
    drm("ScrtchPlLp", kKitStd,   30, kSfxSweep, false), // 21
    drm("ScrtcPshLp", kKitStd,   29, kSfxSweep, false), // 22
    drm("RezAttkHi",  kKitStd,   27, kSfxSweep), // 23
    drm("RezAttkMid", kKitStd,   27, kSfxSweep), // 24
    drm("RezAttkLow", kKitStd,   27, kSfxSweep), // 25
    drm("RezZipHi",   kKitStd,   27, kSfxSweep), // 26
    drm("RezZipMid",  kKitStd,   27, kSfxSweep), // 27
    drm("RezZipLow",  kKitStd,   27, kSfxSweep), // 28
    drm("Zap 1 Hi",   kKitStd,   27, kSfxSweep), // 29
    drm("Zap 1 Mid",  kKitStd,   27, kSfxSweep), // 30
    drm("Zap 1 Low",  kKitStd,   27, kSfxSweep), // 31
    drm("Zap 2 Hi",   kKitStd,   27, kSfxSweep), // 32
    drm("Zap 2 Mid",  kKitStd,   27, kSfxSweep), // 33
    drm("Zap 2 Low",  kKitStd,   27, kSfxSweep), // 34
    drm("Zap 3 Hi",   kKitStd,   27, kSfxSweep), // 35
    drm("Zap 3 Mid",  kKitStd,   27, kSfxSweep), // 36
    drm("Zap 3 Low",  kKitStd,   27, kSfxSweep), // 37
    mel("FltrNzLoop", 122u, kNoiseWind), // 38
    mel("Romscrape",  93u,  kSfxSweep, false, true), // 39
    mel("Rain",       122u, kNoiseWind), // 40
    mel("Telephone",  124u, kSfxSweep, false, true), // 41
    mel("Sci Loop 1", 103u, kSfxSweep), // 42
    mel("Sci Loop 2", 103u, kSfxSweep), // 43
    mel("Sci Loop 3", 103u, kSfxSweep), // 44
    mel("Bit Field1", 102u, kSfxSweep), // 45
    mel("Bit Field2", 102u, kSfxSweep), // 46
    mel("Bit Field3", 102u, kSfxSweep), // 47
    mel("Bit Field4", 102u, kSfxSweep), // 48
    mel("Bit Field5", 102u, kSfxSweep), // 49
    mel("Bit Field6", 102u, kSfxSweep), // 50
    mel("WavLoop1.0", 98u,  kFormantWave), // 51
    mel("WavLoop1.1", 98u,  kFormantWave), // 52
    mel("WavLoop1.2", 98u,  kFormantWave), // 53
    mel("WavLoop1.3", 98u,  kFormantWave), // 54
    mel("WavLoop1.4", 98u,  kFormantWave), // 55
    mel("WavLoop1.5", 98u,  kFormantWave), // 56
    mel("WavLoop1.6", 98u,  kFormantWave), // 57
    mel("WavLoop1.7", 98u,  kFormantWave), // 58
    mel("WavLoop1.8", 98u,  kFormantWave), // 59
    mel("WavLoop2.0", 99u,  kFormantWave), // 60
    mel("WavLoop2.1", 99u,  kFormantWave), // 61
    mel("WavLoop2.2", 99u,  kFormantWave), // 62
    mel("WavLoop2.3", 99u,  kFormantWave), // 63
    mel("WavLoop2.4", 99u,  kFormantWave), // 64
    mel("WavLoop2.5", 99u,  kFormantWave), // 65
    mel("WavLoop2.6", 99u,  kFormantWave), // 66
    mel("WavLoop2.7", 99u,  kFormantWave), // 67
    mel("WavLoop2.8", 99u,  kFormantWave), // 68
    mel("WavLoop3.0", 102u, kSfxSweep), // 69
    mel("WavLoop3.1", 102u, kSfxSweep), // 70
    mel("WavLoop3.2", 102u, kSfxSweep), // 71
    mel("WavLoop3.3", 102u, kSfxSweep), // 72
    mel("WavLoop3.4", 102u, kSfxSweep), // 73
    mel("WavLoop3.5", 102u, kSfxSweep), // 74
    mel("WavLoop4.0", 103u, kSfxSweep), // 75
    mel("WavLoop4.1", 103u, kSfxSweep), // 76
    mel("WavLoop4.2", 103u, kSfxSweep), // 77
    mel("WavLoop4.3", 103u, kSfxSweep), // 78
    mel("WavLoop4.4", 103u, kSfxSweep), // 79
    mel("WavLoop4.5", 103u, kSfxSweep), // 80
    mel("D-Scrape",   93u,  kSfxSweep, false, true), // 81
    mel("D-ScrapeLp", 93u,  kSfxSweep), // 82
};
static_assert(arraySize(kGroup53SndFx) == 82u, "Group 53 count must match EPROM 0x010744");

// Group 54: Wave (drum mode) (63 waves)
inline constexpr Qs61WaveSpec kGroup54Wave[] = {
    mel("High Sine",  79u,  kSineWave, false, false, 12.0f), // 1
    mel("Mid Sine",   79u,  kSineWave), // 2
    mel("Low Sine",   79u,  kSineWave, false, false, -12.0f), // 3
    mel("HiWhitNoiz", 122u, kNoiseWind), // 4
    mel("MidWhtNoiz", 122u, kNoiseWind), // 5
    mel("LowWhtNoiz", 122u, kNoiseWind), // 6
    mel("HiSpectral", 121u, kNoiseWind, false, false, 12.0f), // 7
    mel("LoSpectral", 121u, kNoiseWind, false, false, -12.0f), // 8
    mel("HiCrickets", 123u, kNoiseWind, false, false, 12.0f), // 9
    mel("LoCrickets", 123u, kNoiseWind, false, false, -12.0f), // 10
    mel("Inharm 1",   93u,  kDigitalBell), // 11
    mel("Inharm 2",   93u,  kDigitalBell), // 12
    mel("High Saw",   81u,  kAnalogSaw, false, false, 12.0f), // 13
    mel("Low Saw",    81u,  kAnalogSaw, false, false, -12.0f), // 14
    mel("High Pulse", 80u,  kPwmPulse, false, false, 12.0f), // 15
    mel("Low Pulse",  80u,  kPwmPulse, false, false, -12.0f), // 16
    mel("Hi AcidRez", 38u,  kSoftRez), // 17
    mel("LowAcidRez", 38u,  kSoftRez), // 18
    mel("Metal Wave", 93u,  kDigitalBell), // 19
    mel("HiMetlMute", 28u,  kMutedGuitar, false, true), // 20
    mel("LoMetlMute", 28u,  kMutedGuitar, false, true), // 21
    mel("Hi DistGtr", 30u,  kDistGuitar), // 22
    mel("LowDistGtr", 30u,  kDistGuitar), // 23
    mel("Hi PwrHarm", 31u,  kDistGuitar), // 24
    mel("LowPwrHarm", 31u,  kDistGuitar), // 25
    mel("Hi FunkGtr", 27u,  kCleanGuitar, false, true), // 26
    mel("LowFunkGtr", 27u,  kCleanGuitar, false, true), // 27
    mel("Hi MuteGtr", 28u,  kMutedGuitar, false, true), // 28
    mel("LowMuteGtr", 28u,  kMutedGuitar, false, true), // 29
    mel("HiElecHarm", 31u,  kCleanGuitar, false, true), // 30
    mel("LoElecHarm", 31u,  kCleanGuitar, false, true), // 31
    mel("ClsclHarm",  31u,  kNylonGuitar, false, true), // 32
    mel("HiBassHarm", 35u,  kFretlessBass, false, true), // 33
    mel("MidBassHrm", 35u,  kFretlessBass, false, true), // 34
    mel("LowBassHrm", 35u,  kFretlessBass, false, true), // 35
    mel("HiSlpBass",  36u,  kSlapBass, false, true), // 36
    mel("LoSlpBass",  36u,  kSlapBass, false, true), // 37
    mel("Hi BassPop", 37u,  kSlapBass, false, true), // 38
    mel("LowBassPop", 37u,  kSlapBass, false, true), // 39
    mel("Muted Bass", 34u,  kPickBass, false, true), // 40
    mel("Stik Bass",  33u,  kFingerBass, false, true), // 41
    mel("StudioBass", 33u,  kFingerBass), // 42
    mel("JazzFingrd", 33u,  kFingerBass), // 43
    mel("JazzPic",    34u,  kPickBass), // 44
    mel("Fretless",   35u,  kFretlessBass), // 45
    mel("AcousBass",  32u,  kUprightBass), // 46
    mel("60's Combo", 18u,  kOrganRock), // 47
    mel("Hi Piano",   0u,   kPianoGrandL), // 48
    mel("Mid Piano",  0u,   kPianoGrandL), // 49
    mel("Low Piano",  0u,   kPianoGrandL), // 50
    mel("High Sync",  81u,  kSyncLead, false, false, 12.0f), // 51
    mel("Low Sync",   81u,  kSyncLead, false, false, -12.0f), // 52
    mel("Hi Synth",   81u,  kAnalogSaw), // 53
    mel("LowSynth",   81u,  kAnalogSaw), // 54
    mel("Ahhs High",  52u,  kChoirAah), // 55
    mel("Ahhs Mid",   52u,  kChoirAah), // 56
    mel("Ahhs Low",   52u,  kChoirAah), // 57
    mel("Oohs High",  53u,  kChoirOoh), // 58
    mel("Oohs Mid",   53u,  kChoirOoh), // 59
    mel("Oohs Low",   53u,  kChoirOoh), // 60
    mel("TunePipeHi", 14u,  kTubularBell), // 61: EPROM override
    mel("TunePipeMd", 14u,  kTubularBell), // 62: EPROM override
    mel("TunePipeLo", 14u,  kTubularBell), // 63: EPROM override
};
static_assert(arraySize(kGroup54Wave) == 63u, "Group 54 count must match EPROM 0x010744");

// All 21 EPROM-embedded override multisamples (0x010002..0x010743), pointing
// directly into the canonical group tables above (single source of truth).
inline constexpr const Qs61WaveSpec* kOverrideWaves[] = {
    &kGroup00Piano[1], // # 1: ( 0,  2) GrndPianoR
    &kGroup01Chrmtc[12], // # 2: ( 1, 13) VibesWave
    &kGroup01Chrmtc[20], // # 3: ( 1, 21) FMTub/Null
    &kGroup03Guitar[1], // # 4: ( 3,  2) NylonGuitr
    &kGroup03Guitar[2], // # 5: ( 3,  3) Nylon/Harm
    &kGroup03Guitar[3], // # 6: ( 3,  4) Nylon/Harp
    &kGroup03Guitar[13], // # 7: ( 3, 14) PwrH/MGtr2
    &kGroup05String[12], // # 8: ( 5, 13) Harp
    &kGroup07Wdwind[9], // # 9: ( 7, 10) Flute
    &kGroup08Synth[49], // #10: ( 8, 50) Soft Chirp
    &kGroup08Synth[50], // #11: ( 8, 51) Soft Rez
    &kGroup24Rhythm[55], // #12: (24, 56) Hat Beat 1
    &kGroup24Rhythm[56], // #13: (24, 57) Hat Beat 2
    &kGroup24Rhythm[57], // #14: (24, 58) Hat Beat 3
    &kGroup24Rhythm[58], // #15: (24, 59) Hat Beat 4
    &kGroup24Rhythm[59], // #16: (24, 60) Hat Beat 5
    &kGroup24Rhythm[60], // #17: (24, 61) Hat Beat 6
    &kGroup50Toms[25], // #18: (50, 26) CanonTomL2
    &kGroup54Wave[60], // #19: (54, 61) TunePipeHi
    &kGroup54Wave[61], // #20: (54, 62) TunePipeMd
    &kGroup54Wave[62], // #21: (54, 63) TunePipeLo
};
static_assert(arraySize(kOverrideWaves) == 21u, "QS6.1 EPROM has 21 override waves");

// Tone changes to the SoundFont sample that stands in for a wave.
// QS8 recordings set the values of StringEnsm, Positive and the choir waves. The darker variants are estimates.
struct ToneVariant { const char* nameTag; float cornerHz; float trebleGain = 0.0f; float breath = 0.0f; };
inline constexpr ToneVariant kToneVariants[] = {
    { "Dark", 1800.0f }, { "Drk", 1800.0f }, { "SoftPiano", 900.0f }, { "Soft Roads", 900.0f }, { "Sft", 900.0f }, { "Marimba Sf", 900.0f },
    { "DulcimerMd", 1800.0f }, { "DulcimerSf", 900.0f }, { "PanPipe Md", 1800.0f }, { "PanPipe Sf", 900.0f },
    { "StringEnsm", 9000.0f, 7.0f }, { "Positive", 1500.0f }, { "Soft Ahhs", 0.0f, 0.0f, 0.6f }, { "Ahhs Wave", 0.0f, 0.0f, 0.6f },
};

// Velocity-switched waves, softest layer first. In an "A/B" name, A is the loud layer.
// The order inside a numbered series is a guess.
struct WaveStack {
    const char* name;
    std::array<const char*, 3> layers;
};

inline constexpr WaveStack kWaveStacks[] = {
    { "VeloPianoL", { "SoftPianoL", "GrndPianoL" } },
    { "VeloPianoR", { "SoftPianoR", "GrndPianoR" } },
    { "VeloRoads1", { "Dark Roads", "BriteRoads" } },
    { "VeloRoads2", { "Soft Roads", "BriteRoads" } },
    { "VeloRoads3", { "Soft Roads", "Dark Roads" } },
    { "VelAtkTine", { "Soft Tines", "FM Tines" } },
    { "Vel FM Pno", { "Soft Tines", "FM Piano" } },
    { "VelAtkClav", { "ClavntWave", "Clavinet" } },
    { "VAtkHarpsi", { "HarpsiWave", "Harpsicord" } },
    { "MarimbaVel", { "Marimba Sf", "Marimba Hd" } },
    { "FMTublrVel", { "FMTublrSft", "FMTblrBell" } },
    { "Nylon/Harm", { "ClsHarmncs", "NylonGuitr" } },
    { "Nylon/Harp", { "Harp", "NylonGuitr" } },
    { "Sngle/Mute", { "MuteGuitar", "SingleCoil" } },
    { "DCoil/Harm", { "ElecHarmnc", "DoubleCoil" } },
    { "DCoil/Jazz", { "JazzGuitar", "DoubleCoil" } },
    { "D/S Coil",   { "SingleCoil", "DoubleCoil" } },
    { "PwrH/MGtr1", { "MicroGuitr", "Pwr Harm 1" } },
    { "PwrH/MGtr2", { "MicroGuitr", "Pwr Harm 2" } },
    { "Mute Velo",  { "MuteGuitar", "Metal Mute" } },
    { "MGtr/MtlMt", { "Metal Mute", "MicroGuitr" } },
    { "MtlMut/Hrm", { "Pwr Harm 1", "Metal Mute" } },
    { "PwrHrmVel1", { "Pwr Harm 1", "Pwr Harm 2" } },
    { "PwrHrmVel2", { "Pwr Harm 1", "Pwr Harm 3" } },
    { "PwrHrmVel3", { "Pwr Harm 2", "Pwr Harm 3" } },
    { "Studio/Hrm", { "BassHarmnc", "StudioBass" } },
    { "Slp/Studio", { "StudioBass", "Slap Bass" } },
    { "Slap/Harm",  { "BassHarmnc", "Slap Bass" } },
    { "Slap/Pop",   { "Bass Pop", "Slap Bass" } },
    { "Pop/Slap",   { "Slap Bass", "Bass Pop" } },
    { "Pop/Harm",   { "BassHarmnc", "Bass Pop" } },
    { "Harm/Pop",   { "Bass Pop", "BassHarmnc" } },
    { "Jazz Velo",  { "JazzFingrd", "JazzPicked" } },
    { "Stik/Harm",  { "BassHarmnc", "Stik Bass" } },
    { "Harm/Stik",  { "Stik Bass", "BassHarmnc" } },
    { "VelAcoBass", { "AcousBass1", "AcousBass2" } },
    { "3-VelBass1", { "StudioBass", "Slap Bass", "Bass Pop" } },
    { "3-VelBass2", { "JazzFingrd", "JazzPicked", "Slap Bass" } },
    { "3-VelBass3", { "Muted Bass", "JazzPicked", "Slap Bass" } },
    { "3-VelBass4", { "Muted Bass", "JazzFingrd", "JazzPicked" } },
    { "Pizz/Strng", { "StringEnsm", "Pizz Sectn" } },
    { "Strng/Pizz", { "Pizz Sectn", "StringEnsm" } },
    { "Velo Sax",   { "BrthyTenor", "Alto Sax" } },
    { "PanPipeVel", { "PanPipe Sf", "PanPipe Md", "PanPipe Hd" } },
    { "Velo Pad 1", { "M Pad", "J Pad" } },
    { "Velo Pad 2", { "X Pad", "J Pad" } },
    { "Velo Pad 3", { "X Pad", "M Pad" } },
    { "VeloAcid 1", { "AcidSweep2", "AcidSweep1" } },
    { "VeloAcid 2", { "AcidSweep3", "AcidSweep2" } },
    { "VeloAcid 3", { "AcidSweep3", "AcidSweep4" } },
    { "VeloAcid 4", { "AcidSweep5", "AcidSweep4" } },
    { "Chirp RezV", { "Chirp Rez1", "Chirp Rez2" } },
    { "QuackRezV1", { "Quack Rez1", "Quack Rez2" } },
    { "QuackRezV2", { "Quack Rez2", "Quack Rez3" } },
    { "QuackRezV3", { "Quack Rez3", "Quack Rez4" } },
    { "Uni Rez V",  { "Uni Rez 3", "Uni Rez 2", "Uni Rez 1" } },
    { "AnalogSqrV", { "AnalogSqr2", "AnalogSqr1" } },
    { "SyncLead V", { "SyncLead 1", "SyncLead 2" } },
    { "Seq BassV1", { "FilterBass", "Seq Bass" } },
    { "Seq BassV2", { "FM Bass", "Seq Bass" } },
    { "VeloTrance", { "TranceBas2", "TranceBas1" } },
    { "FunkSynBsV", { "FunkSynBs3", "FunkSynBs2", "FunkSynBs1" } },
    { "FM/FiltVel", { "FilterBass", "FM Bass" } },
    { "Velo Pulse", { "50% Pulse", "20% Pulse", "10% Pulse" } },
    { "Velo Saw 1", { "Saw Fltr 2", "Saw Fltr 1" } },
    { "Velo Saw 2", { "Saw Fltr 3", "Saw Fltr 2" } },
    { "Velo Saw 3", { "Saw Fltr 4", "Saw Fltr 3" } },
    { "Velo Saw 4", { "Saw Fltr 5", "Saw Fltr 4" } },
    { "Velo Saw 5", { "Saw Fltr 6", "Saw Fltr 5" } },
    { "Velo Saw 6", { "Saw Fltr 7", "Saw Fltr 6" } },
    { "VelAcidWav", { "Acid Saw", "AcidRezSqr" } },
    { "VeloSquare", { "Sqr Fltr 2", "Sqr Fltr 1", "MiniSquare" } },
    { "Velo Tri",   { "Tri Filter", "Mini Tri" } },
    { "HSync/Rect", { "Rectanglar", "Hard Sync" } },
    { "RingMod V1", { "Pure Sine", "Ring Mod" } },
    { "RingMod V2", { "Rectanglar", "Ring Mod" } },
    { "HiPassVel1", { "HiPassSaw1", "HiPassSaw2" } },
    { "HiPassVel2", { "HiPassSaw1", "HiPassSaw3" } },
    { "HiPassVel3", { "HiPassSaw1", "HiPassSaw4" } },
    { "HiPassVel4", { "HiPassSaw2", "HiPassSaw3" } },
    { "HiPassVel5", { "HiPassSaw2", "HiPassSaw4" } },
    { "HiPassVel6", { "HiPassSaw3", "HiPassSaw4" } },
    { "VeloAdditv", { "Additive 1", "Additive 2" } },
    { "VelScience", { "Science 1", "Science 2", "Science 3" } },
    { "VeloNoise1", { "FiltrNoise", "WhiteNoise" } },
    { "VeloNoise2", { "ShapeNoise", "WhiteNoise" } },
    { "VeloNoise3", { "FiltrNoise", "ShapeNoise" } },
    { "Oohs/Ahhs",  { "VocalAhhs", "VocalOohs" } },
    { "Ahhs/Oohs",  { "VocalOohs", "VocalAhhs" } },
    { "DulcimrVel", { "DulcimerSf", "DulcimerMd", "DulcimerHd" } },
};

struct GroupTable {
    const Qs61WaveSpec* data;
    size_t count;
};

inline constexpr GroupTable findGroupTable(int groupId) noexcept {
    switch (groupId) {
        case  0: return { kGroup00Piano,  arraySize(kGroup00Piano) };
        case  1: return { kGroup01Chrmtc, arraySize(kGroup01Chrmtc) };
        case  2: return { kGroup02Organ,  arraySize(kGroup02Organ) };
        case  3: return { kGroup03Guitar, arraySize(kGroup03Guitar) };
        case  4: return { kGroup04Bass,   arraySize(kGroup04Bass) };
        case  5: return { kGroup05String, arraySize(kGroup05String) };
        case  6: return { kGroup06Brass,  arraySize(kGroup06Brass) };
        case  7: return { kGroup07Wdwind, arraySize(kGroup07Wdwind) };
        case  8: return { kGroup08Synth,  arraySize(kGroup08Synth) };
        case  9: return { kGroup09Wave,   arraySize(kGroup09Wave) };
        case 10: return { kGroup10Noise,  arraySize(kGroup10Noise) };
        case 11: return { kGroup11Voice,  arraySize(kGroup11Voice) };
        case 12: return { kGroup12Ethnic, arraySize(kGroup12Ethnic) };
        case 13: return { kGroup13Drums,  arraySize(kGroup13Drums) };
        case 14: return { kGroup14Percus, arraySize(kGroup14Percus) };
        case 15: return { kGroup15SndFx,  arraySize(kGroup15SndFx) };
        case 24: return { kGroup24Rhythm, arraySize(kGroup24Rhythm) };
        case 48: return { kGroup48Kick,   arraySize(kGroup48Kick) };
        case 49: return { kGroup49Snare,  arraySize(kGroup49Snare) };
        case 50: return { kGroup50Toms,   arraySize(kGroup50Toms) };
        case 51: return { kGroup51Cymbal, arraySize(kGroup51Cymbal) };
        case 52: return { kGroup52Percus, arraySize(kGroup52Percus) };
        case 53: return { kGroup53SndFx,  arraySize(kGroup53SndFx) };
        case 54: return { kGroup54Wave,   arraySize(kGroup54Wave) };
        case 61: return { kGroup24Rhythm, arraySize(kGroup24Rhythm) }; // drum-mode mirror of group 24
        default: return { nullptr, 0u };
    }
}

inline constexpr size_t trimmedLength10(const char* text) noexcept {
    size_t len = 0u;
    while (len < kMaxNameLen && text[len] != '\0') {
        ++len;
    }
    while (len > 0u && text[len - 1u] == ' ') {
        --len;
    }
    return len;
}

inline constexpr bool matchesName10(const char* input10, const char* canonical) noexcept {
    const size_t inLen = trimmedLength10(input10);
    const size_t refLen = trimmedLength10(canonical);
    if (inLen != refLen) {
        return false;
    }
    for (size_t i = 0u; i < inLen; ++i) {
        if (input10[i] != canonical[i]) {
            return false;
        }
    }
    return true;
}

// Wave names are unique across the keyboard groups 0..15.
inline constexpr const Qs61WaveSpec* findWaveByName(const char* name) noexcept {
    for (int group = 0; group <= 15; ++group) {
        const GroupTable table = findGroupTable(group);
        for (size_t i = 0u; i < table.count; ++i) {
            if (matchesName10(name, table.data[i].name)) {
                return &table.data[i];
            }
        }
    }
    return nullptr;
}

inline constexpr size_t kTotalCatalogWaves =
    findGroupTable(0).count +
    findGroupTable(1).count +
    findGroupTable(2).count +
    findGroupTable(3).count +
    findGroupTable(4).count +
    findGroupTable(5).count +
    findGroupTable(6).count +
    findGroupTable(7).count +
    findGroupTable(8).count +
    findGroupTable(9).count +
    findGroupTable(10).count +
    findGroupTable(11).count +
    findGroupTable(12).count +
    findGroupTable(13).count +
    findGroupTable(14).count +
    findGroupTable(15).count +
    findGroupTable(24).count +
    findGroupTable(48).count +
    findGroupTable(49).count +
    findGroupTable(50).count +
    findGroupTable(51).count +
    findGroupTable(52).count +
    findGroupTable(53).count +
    findGroupTable(54).count +
    findGroupTable(61).count;
static_assert(kTotalCatalogWaves == 1099u, "QS6.1 ROM has 1,099 waves across 25 groups");
static_assert(kSilentNull == 80u, "WaveTimbre index table must match VirtualSoundRom.h");

} // namespace detail

/**
 * Look up a QS6.1 waveform spec by EPROM groupId and 1-based waveIdx.
 * waveIdx == 0 (QS6.1 OFF) returns a silent OFF spec; out-of-range indices
 * or empty/card groups return a safe SynthWave fallback.
 */
inline constexpr Qs61WaveSpec lookupQs61Wave(int groupId, int waveIdx) noexcept {
    if (waveIdx == 0) {
        return detail::kOffWave;
    }
    if (waveIdx < 0) {
        return detail::kFallbackWave;
    }
    const detail::GroupTable table = detail::findGroupTable(groupId);
    const size_t zeroBased = static_cast<size_t>(waveIdx - 1);
    if (table.data == nullptr || zeroBased >= table.count) {
        return detail::kFallbackWave;
    }
    return table.data[zeroBased];
}

/**
 * Look up one of the 21 EPROM-embedded override waves by its 10-char QS6.1
 * header name (reads at most 10 bytes or up to NUL, ignoring trailing spaces).
 * Returns nullptr when name10 is null or not one of the 21 EPROM overrides.
 */
inline constexpr const Qs61WaveSpec* lookupQs61OverrideWave(const char* name10) noexcept {
    if (name10 == nullptr) {
        return nullptr;
    }
    for (const Qs61WaveSpec* spec : detail::kOverrideWaves) {
        if (detail::matchesName10(name10, spec->name)) {
            return spec;
        }
    }
    return nullptr;
}

// The velocity layers of a wave, softest first, or the wave itself.
inline std::vector<Qs61WaveSpec> resolveQs61Layers(const Qs61WaveSpec& spec) {
    const auto* stack = std::find_if(
        std::begin(detail::kWaveStacks), std::end(detail::kWaveStacks),
        [&](const detail::WaveStack& s) { return detail::matchesName10(s.name, spec.name); });
    if (stack == std::end(detail::kWaveStacks)) {
        return { spec };
    }
    std::vector<Qs61WaveSpec> layers;
    for (const char* name : stack->layers) {
        if (name != nullptr) {
            layers.push_back(*detail::findWaveByName(name));
        }
    }
    return layers;
}

// How the Sound ROM's version of a wave differs from the SoundFont instrument that replaces it
struct Qs61WaveShape {
    float loopSeconds = 0.0f;       // Shortest static loop that replaces the recorded decay, 0 = none
    float earliestLoopStart = 0.0f; // Seconds
    float latestLoopStart = 0.0f;
    float toneHz = 0.0f;            // Corner of a one-pole filter, 0 = none
    float trebleGain = 0.0f;        // Gain above that corner, so 0 is a low-pass
    float breath = 0.0f;            // Added noise relative to the loudness of the wave
    bool isPureLoop = false;        // The wave has no attack
    bool isReshaped = false;
};

// Loop times come from the embedded EPROM headers: the piano mean, and the range of the other decaying waves
inline Qs61WaveShape lookupQs61WaveShape(const Qs61WaveSpec& spec) noexcept {
    Qs61WaveShape shape;
    if (spec.gmBank != detail::kBankMelodic || spec.isOneShot) {
        return shape;
    }
    const int program = spec.gmProgram;
    const bool isDecaying = program < 16 || (program >= 24 && program < 40) || program == 45 || program == 46
                         || (program >= 104 && program < 109) || program == 114;
    if (isDecaying) shape = { 0.03f, 0.01f, 0.3f };
    if (program < 4) shape = { 0.5f, 1.1f, 1.1f };
    shape.isPureLoop = std::strstr(spec.name, "Wave") != nullptr || std::strcmp(spec.name, "Percus Wav") == 0;
    const auto* variant = std::find_if(
        std::begin(detail::kToneVariants), std::end(detail::kToneVariants),
        [&](const detail::ToneVariant& v) { return std::strstr(spec.name, v.nameTag) != nullptr; });
    if (variant != std::end(detail::kToneVariants)) {
        shape.toneHz = variant->cornerHz;
        shape.trebleGain = variant->trebleGain;
        shape.breath = variant->breath;
    }
    shape.isReshaped = isDecaying || shape.isPureLoop || variant != std::end(detail::kToneVariants);
    return shape;
}

static_assert(lookupQs61Wave(0, 0).timbreHint == detail::kSilentNull, "waveIdx 0 is OFF");
static_assert(lookupQs61Wave(0, 2).isStereoRight, "GrndPianoR is stereo right");
static_assert(lookupQs61Wave(2, 18).gmProgram == 17u, "Percus 3rd is GM Percussive Organ");
static_assert(lookupQs61Wave(3, 14).gmProgram == 30u, "PwrH/MGtr2 is GM Distortion Guitar");
static_assert(lookupQs61Wave(9, 101).gmProgram == 81u, "Out-of-range wave falls back safely");
static_assert(lookupQs61OverrideWave("Flute     ") == &detail::kGroup07Wdwind[9], "Trailing spaces trimmed");
static_assert(lookupQs61OverrideWave("PwrH/MGtr2") == &detail::kGroup03Guitar[13], "Override points to table");
static_assert(lookupQs61OverrideWave(nullptr) == nullptr, "Null override returns nullptr");

} // namespace qs61
