#include "WaveRecipes.h"
#include "SoundFontBank.h"

#include <algorithm>
#include <cstring>
#include <iterator>
#include <random>

namespace qs61 {

namespace {

using Complex = std::complex<double>;

constexpr int kStaticLoopLen = 8192;
constexpr int kMovingLoopLen = 65536; // long enough for slow beating, inharmonic partials and noise
constexpr int kSweepBlock = 64;
constexpr double kSilentPower = 1e-14;
constexpr double kCutoffKeyTrack = 2.0 / 3.0;
constexpr double kSubDrawbarLevel = 0.5; // 16' against the other drawbars, from QS8 recordings

using S = RecipeSource;
using F = RecipeFilter;

struct FixedPartial { float ratio; float level; };

// No public record of the digital waves exists, so sets 0 to 13 are estimates from their names and presets.
// Sets 14 to 16 follow the partial levels in QS8 recordings.
constexpr FixedPartial kPartialSets[][10] = {
    { {1, .6f}, {2, .9f}, {3, 1.f}, {4, .7f}, {5, .3f}, {6, .2f}, {9, .35f}, {10, .5f}, {11, .35f}, {12, .15f} },           // 0 Cognitive
    { {1, 1.f}, {4, .55f}, {7, .3f}, {10, .2f}, {13, .12f}, {16, .08f} },                                                  // 1 Additive 1
    { {1, 1.f}, {2, .25f}, {5, .45f}, {8, .28f}, {11, .16f}, {14, .1f} },                                                  // 2 Additive 2
    { {1, 1.f}, {2, .5f}, {3, .1f}, {5, .6f}, {6, .4f}, {7, .1f}, {9, .35f}, {10, .25f}, {13, .2f}, {14, .15f} },           // 3 Digital 1
    { {1, 1.f}, {3, .7f}, {4, .4f}, {7, .5f}, {8, .3f}, {11, .35f}, {12, .2f}, {15, .25f}, {16, .15f} },                    // 4 Digital 2
    { {1, 1.f}, {2, .8f}, {3, .5f}, {4, .65f}, {6, .5f}, {8, .45f}, {12, .3f}, {16, .25f}, {20, .15f}, {24, .12f} },        // 5 Digital 3
    { {1, .7f}, {3, .12f}, {6, .5f}, {7, .15f}, {12, .3f}, {13, .1f}, {18, .18f}, {24, .1f} },                             // 6 Digital 4
    { {1, 1.f}, {8, .5f}, {9, .35f}, {10, .2f} },                                                                          // 7 Science 1
    { {1, 1.f}, {2, .15f}, {9, .25f}, {10, .45f}, {11, .25f}, {20, .12f} },                                                // 8 Science 2
    { {1, 1.f}, {2, .6f}, {4, .5f}, {8, .4f}, {16, .3f}, {32, .12f} },                                                     // 9 Science 3
    { {1, 1.f}, {3, .5f}, {5, .35f}, {6, .5f}, {7, .35f}, {9, .2f} },                                                      // 10 Science 4
    { {1, 1.f}, {1.51f, .6f}, {2.43f, .7f}, {3.17f, .5f}, {4.26f, .55f}, {5.11f, .4f}, {6.73f, .35f}, {8.21f, .25f}, {10.6f, .15f} }, // 11 Metal Wave
    { {1, 1.f}, {2.76f, .6f}, {5.4f, .4f}, {8.93f, .25f}, {13.34f, .12f} },                                                // 12 Inharmonc1
    { {.5f, .35f}, {1, 1.f}, {1.19f, .6f}, {1.5f, .4f}, {2, .7f}, {2.51f, .3f}, {2.67f, .25f}, {3.01f, .3f}, {4.17f, .25f}, {5.43f, .15f} }, // 13 Inharmonc2
    { {1, 1.f}, {3, .1f}, {4, .22f} },                                                                                     // 14 HollowWave
    { {1, 1.f}, {2, .7f}, {4, .7f}, {8, .7f}, {16, .65f}, {32, .6f}, {64, .5f} },                                          // 15 60's Combo
    { {1, 1.f}, {2, .5f}, {3, .3f}, {4, .35f}, {5, .25f}, {6, .13f}, {8, .2f}, {13, .35f}, {15, .4f}, {26, .15f} },        // 16 FM Piano
};

// QS8 recordings set the filters of J Pad, M Pad, X Pad, AcidSweep1 to 4, TranceBas2, HiPassSaw1 and HiPassSaw2.
// The other filter settings are estimates.
constexpr WaveRecipe kRecipes[] = {
    // Organ, with bit 0 of the mask for the 16' drawbar
    { "FullDrwbr1", S::Drawbars, 0x1FF },
    { "FullDrwbr2", S::Drawbars, 0x1FF, 6.0f },
    { "3 Drawbars", S::Drawbars, 0x007 },
    { "4 Drawbars", S::Drawbars, 0x00F },
    { "UpprDrwbrs", S::Drawbars, 0x1F0 },
    { "16'Drawbar", S::Drawbars, 0x001 },
    { "5 1/3' bar", S::Drawbars, 0x002 },
    { "8' Drawbar", S::Drawbars, 0x004 },
    { "4' Drawbar", S::Drawbars, 0x008 },
    { "2 2/3' bar", S::Drawbars, 0x010 },
    { "2' Drawbar", S::Drawbars, 0x020 },
    { "1 3/5' bar", S::Drawbars, 0x040 },
    { "1 1/3' bar", S::Drawbars, 0x080 },
    { "1' Drawbar", S::Drawbars, 0x100 },
    { "HollowWave", S::Partials, 14.0f },
    { "60's Combo", S::Partials, 15.0f },

    // FM electric piano
    { "FM Piano", S::Partials, 16.0f },
    { "FM Tines", S::Partials, 16.0f },
    { "Soft Tines", S::Partials, 16.0f, 0.0f, F::OnePole, 4.0f },

    // Synth
    { "J Pad", S::Saw, 0.0f, 14.0f, F::OnePole, 16.0f },
    { "M Pad", S::Saw, 0.0f, 10.0f, F::TwoPole, 48.0f, 0.3f },
    { "X Pad", S::Pulse, 0.4f, 12.0f, F::OnePole, 20.0f },
    { "AcidSweep1", S::Saw, 0.0f, 0.0f, F::Ladder, 3.2f, 0.4f, 5.6f, 0.27f },
    { "AcidSweep2", S::Saw, 0.0f, 0.0f, F::Ladder, 3.2f, 0.4f, 5.6f, 0.27f },
    { "AcidSweep3", S::Saw, 0.0f, 0.0f, F::Ladder, 2.6f, 0.55f, 3.8f, 0.9f },
    { "AcidSweep4", S::Saw, 0.0f, 0.0f, F::Ladder, 2.4f, 0.6f, 6.3f, 0.6f },
    { "AcidSweep5", S::Saw, 0.0f, 0.0f, F::Ladder, 3.0f, 0.45f, 4.0f, 0.5f },
    { "Chirp Rez1", S::Saw, 0.0f, 0.0f, F::Ladder, 4.0f, 0.8f, 4.0f, 0.12f },
    { "Chirp Rez2", S::Saw, 0.0f, 0.0f, F::Ladder, 7.0f, 0.85f, 3.5f, 0.1f },
    { "Quack Rez1", S::Saw, 0.0f, 0.0f, F::Ladder, 8.0f, 0.8f, -2.5f, 0.12f },
    { "Quack Rez2", S::Pulse, 0.5f, 0.0f, F::Ladder, 6.0f, 0.8f, -2.5f, 0.12f },
    { "Quack Rez3", S::Saw, 0.0f, 0.0f, F::Ladder, 12.0f, 0.8f, -3.0f, 0.1f },
    { "Quack Rez4", S::Saw, 0.0f, 0.0f, F::TwoPole, 9.0f, 0.85f, -2.5f, 0.15f },
    { "Uni Rez 1", S::Saw, 0.0f, 24.0f, F::Ladder, 5.0f, 0.6f, 3.9f, 0.5f },
    { "Uni Rez 2", S::Saw, 0.0f, 24.0f, F::Ladder, 3.0f, 0.6f, 3.9f, 0.5f },
    { "Uni Rez 3", S::Saw, 0.0f, 24.0f, F::Ladder, 1.75f, 0.6f, 3.9f, 0.5f },
    { "AnalogSqr1", S::Pulse, 0.5f, 9.0f, F::Ladder, 16.0f, 0.1f },
    { "AnalogSqr2", S::Pulse, 0.5f, 9.0f, F::Ladder, 7.0f, 0.1f },
    { "SyncLead 1", S::Sync, 2.6f, 0.0f, F::Ladder, 24.0f, 0.1f },
    { "SyncLead 2", S::Sync, 3.7f, 0.0f, F::Ladder, 24.0f, 0.1f },
    { "Seq Bass", S::Saw, 0.0f, 0.0f, F::Ladder, 2.0f, 0.6f, 4.9f, 0.2f },
    { "FatSynBass", S::Saw, 0.0f, 12.0f, F::Ladder, 2.5f, 0.35f, 4.4f, 0.43f },
    { "TranceBas1", S::Saw, 0.0f, 0.0f, F::Ladder, 2.0f, 0.6f, 4.5f, 0.4f },
    { "TranceBas2", S::Saw, 0.0f, 0.0f, F::Ladder, 1.2f, 0.6f, 5.1f, 0.53f },
    { "FunkSynBs1", S::Pulse, 0.35f, 0.0f, F::Ladder, 2.0f, 0.6f, 5.4f, 0.26f },
    { "FunkSynBs2", S::Saw, 0.0f, 0.0f, F::Ladder, 1.75f, 0.6f, 5.4f, 0.2f },
    { "FunkSynBs3", S::Pulse, 0.5f, 0.0f, F::Ladder, 2.5f, 0.5f, 4.4f, 0.17f },
    { "FilterBass", S::Saw, 0.0f, 0.0f, F::Ladder, 1.75f, 0.55f, 5.4f, 0.5f },
    { "FM Bass", S::Saw, 0.0f, 0.0f, F::TwoPole, 3.0f, 0.0f, 3.0f, 0.2f },
    { "Soft Chirp", S::Saw, 0.0f, 0.0f, F::Ladder, 2.0f, 0.5f, 5.4f, 0.15f },
    { "Soft Rez", S::Saw, 0.0f, 0.0f, F::Ladder, 2.5f, 0.6f, 3.9f, 0.2f },

    // Wave
    { "Pure Sine", S::Sine },
    { "10% Pulse", S::Pulse, 0.1f },
    { "20% Pulse", S::Pulse, 0.2f },
    { "50% Pulse", S::Pulse, 0.5f },
    { "Mini Saw", S::Saw },
    { "Saw Fltr 1", S::Saw, 0.0f, 0.0f, F::Ladder, 32.0f, 0.1f },
    { "Saw Fltr 2", S::Saw, 0.0f, 0.0f, F::Ladder, 20.0f, 0.1f },
    { "Saw Fltr 3", S::Saw, 0.0f, 0.0f, F::Ladder, 13.0f, 0.1f },
    { "Saw Fltr 4", S::Saw, 0.0f, 0.0f, F::Ladder, 8.0f, 0.1f },
    { "Saw Fltr 5", S::Saw, 0.0f, 0.0f, F::Ladder, 5.0f, 0.1f },
    { "Saw Fltr 6", S::Saw, 0.0f, 0.0f, F::Ladder, 3.0f, 0.1f },
    { "Saw Fltr 7", S::Saw, 0.0f, 0.0f, F::Ladder, 2.0f, 0.1f },
    { "RezSaw UK", S::Saw, 0.0f, 0.0f, F::TwoPole, 6.0f, 0.9f },
    { "RezSaw USA", S::Saw, 0.0f, 0.0f, F::Ladder, 6.0f, 0.8f },
    { "Acid Saw", S::Saw, 0.0f, 0.0f, F::Ladder, 8.0f, 0.9f },
    { "AcidRezSqr", S::Pulse, 0.5f, 0.0f, F::Ladder, 8.0f, 0.9f },
    { "MiniSquare", S::Pulse, 0.48f },
    { "Sqr Fltr 1", S::Pulse, 0.48f, 0.0f, F::Ladder, 10.0f, 0.1f },
    { "Sqr Fltr 2", S::Pulse, 0.48f, 0.0f, F::Ladder, 4.0f, 0.1f },
    { "Mini Tri", S::Triangle },
    { "Tri Filter", S::Triangle, 0.0f, 0.0f, F::Ladder, 2.5f, 0.1f },
    { "Rectanglar", S::Pulse, 0.3f },
    { "Hard Sync", S::Sync, 2.6f },
    { "BrightSync", S::Sync, 4.3f },
    { "Rez Sync", S::Sync, 3.2f, 0.0f, F::Ladder, 10.0f, 0.75f },
    { "Ring Mod", S::Ring, 2.76f },
    { "OctaveLock", S::Octaves, 2.0f },
    { "Diet Saw", S::Saw, 0.0f, 0.0f, F::HighPass, 1.5f },
    { "Band Saw", S::Saw, 0.0f, 0.0f, F::BandPass, 5.0f, 0.4f },
    { "Notch Saw", S::Saw, 0.0f, 0.0f, F::Notch, 5.0f },
    { "HiPassSaw1", S::Saw, 0.0f, 0.0f, F::HighPass, 2.75f, 0.9f },
    { "HiPassSaw2", S::Saw, 0.0f, 0.0f, F::HighPass, 8.0f, 0.87f },
    { "HiPassSaw3", S::Saw, 0.0f, 0.0f, F::HighPass, 14.0f, 0.87f },
    { "HiPassSaw4", S::Saw, 0.0f, 0.0f, F::HighPass, 24.0f, 0.87f },
    { "Cognitive", S::Partials, 0.0f },
    { "Additive 1", S::Partials, 1.0f },
    { "Additive 2", S::Partials, 2.0f },
    { "Digital 1", S::Partials, 3.0f },
    { "Digital 2", S::Partials, 4.0f },
    { "Digital 3", S::Partials, 5.0f },
    { "Digital 4", S::Partials, 6.0f },
    { "Science 1", S::Partials, 7.0f },
    { "Science 2", S::Partials, 8.0f },
    { "Science 3", S::Partials, 9.0f },
    { "Science 4", S::Partials, 10.0f },
    { "Metal Wave", S::Partials, 11.0f },
    { "Inharmonc1", S::Partials, 12.0f },
    { "Inharmonc2", S::Partials, 13.0f },

    // Noise
    { "WhiteNoise", S::Noise },
    { "Spectral", S::PitchedNoise, 0.05f },
    { "Crickets", S::Crickets },
    { "Rain Noise", S::Noise, 0.0f, 0.0f, F::HighPass, 8.0f },
    { "FiltrNoise", S::Noise, 0.0f, 0.0f, F::Ladder, 6.0f, 0.4f },
    { "ShapeNoise", S::Noise, 0.0f, 0.0f, F::BandPass, 6.0f, 0.5f },
    { "NoiseLoop1", S::Noise, 0.0f, 0.0f, F::BandPass, 2.0f, 0.7f },
    { "NoiseLoop2", S::Noise, 0.0f, 0.0f, F::BandPass, 4.0f, 0.7f },
    { "NoiseLoop3", S::Noise, 0.0f, 0.0f, F::BandPass, 8.0f, 0.7f },
    { "NoiseLoop4", S::Noise, 0.0f, 0.0f, F::BandPass, 16.0f, 0.7f },
    { "NoiseLoop5", S::Noise, 0.0f, 0.0f, F::BandPass, 30.0f, 0.7f },

    // Drum mode
    { "High Sine", S::Sine },
    { "Mid Sine", S::Sine },
    { "Low Sine", S::Sine },
    { "HiWhitNoiz", S::Noise },
    { "MidWhtNoiz", S::Noise, 0.0f, 0.0f, F::Ladder, 40.0f },
    { "LowWhtNoiz", S::Noise, 0.0f, 0.0f, F::Ladder, 20.0f },
    { "HiSpectral", S::PitchedNoise, 0.05f },
    { "LoSpectral", S::PitchedNoise, 0.05f },
    { "HiCrickets", S::Crickets },
    { "LoCrickets", S::Crickets },
    { "Inharm 1", S::Partials, 12.0f },
    { "Inharm 2", S::Partials, 13.0f },
    { "High Saw", S::Saw },
    { "Low Saw", S::Saw },
    { "High Pulse", S::Pulse, 0.2f },
    { "Low Pulse", S::Pulse, 0.2f },
    { "High Sync", S::Sync, 2.6f },
    { "Low Sync", S::Sync, 2.6f },
};

// Transfer function at `x` times the cutoff
Complex filterResponse(const WaveRecipe& recipe, double x) noexcept {
    const Complex jx(0.0, x);
    const Complex onePole = 1.0 + jx;
    const double damping = 2.0 * (1.0 - recipe.resonance);
    const Complex twoPole = 1.0 - x * x + jx * damping;
    switch (recipe.filter) {
        case F::Open:     return 1.0;
        case F::OnePole:  return 1.0 / onePole;
        case F::Ladder:   return 1.0 / (onePole * onePole * onePole * onePole + 4.0 * recipe.resonance);
        case F::TwoPole:  return 1.0 / twoPole;
        case F::HighPass: return -x * x / twoPole;
        case F::BandPass: return jx * damping / twoPole;
        case F::Notch:    return (1.0 - x * x) / twoPole;
    }
    return 1.0;
}

} // namespace

const WaveRecipe* findWaveRecipe(const char* name) noexcept {
    const auto* found = std::find_if(std::begin(kRecipes), std::end(kRecipes), [&](const WaveRecipe& r) {
        return std::strcmp(r.name, name) == 0;
    });
    return found == std::end(kRecipes) ? nullptr : found;
}

RecipeLayout layoutRecipe(const WaveRecipe& recipe, double midi) noexcept {
    const bool isStatic = recipe.detuneCents == 0.0f && recipe.source < S::Partials;
    RecipeLayout layout{};
    layout.loopLen = isStatic ? kStaticLoopLen : kMovingLoopLen;

    // The 16' drawbar runs at half the note frequency, so an even count keeps it periodic
    const double wanted = midiToHz(midi) * layout.loopLen / kSampleRate;
    layout.cycles = std::max(2, 2 * static_cast<int>(std::lround(0.5 * wanted)));

    // A sweep of whole cycles lets layered waves start in phase
    const double period = static_cast<double>(layout.loopLen) / layout.cycles;
    layout.attackLen = static_cast<int>(std::lround(std::round(recipe.sweepSeconds * kSampleRate / period) * period));

    if (recipe.detuneCents > 0.0f) {
        const double spread = std::pow(2.0, recipe.detuneCents / 1200.0) - 1.0;
        layout.beatCycles = std::max(1, static_cast<int>(std::lround(layout.cycles * spread)));
    }
    const double hz = (layout.cycles + 0.5 * layout.beatCycles) * kSampleRate / layout.loopLen;
    layout.soundingMidi = 69.0 + 12.0 * std::log2(hz / 440.0);
    return layout;
}

std::vector<RecipePartial> recipePartials(const WaveRecipe& recipe, double maxRatio) {
    const Complex sine(0.0, -1.0);
    const double shape = recipe.shape;
    std::vector<RecipePartial> partials;
    if (recipe.source == S::Sine) {
        partials.push_back({ 1.0, sine });
    }
    if (recipe.source == S::Drawbars) {
        for (size_t bar = 0; bar < std::size(kDrawRatios); ++bar) {
            const double level = bar == 0 ? kSubDrawbarLevel : 1.0;
            if ((static_cast<int>(shape) >> bar) & 1) partials.push_back({ kDrawRatios[bar], sine * level });
        }
    }
    if (recipe.source == S::Partials) {
        for (const FixedPartial& p : kPartialSets[static_cast<size_t>(shape)]) {
            if (p.level > 0.0f) partials.push_back({ p.ratio, sine * static_cast<double>(p.level) });
        }
    }

    for (int k = 1; k <= static_cast<int>(maxRatio); ++k) {
        if (recipe.source == S::Saw) {
            partials.push_back({ double(k), sine / double(k) });
        }
        if (recipe.source == S::Pulse) {
            partials.push_back({ double(k), std::sin(kPi * k * shape) / k });
        }
        if (recipe.source == S::Triangle && (k & 1)) {
            partials.push_back({ double(k), 1.0 / (double(k) * k) });
        }
        if (recipe.source == S::Ring) {
            partials.push_back({ k + shape, 1.0 / k });
            partials.push_back({ std::fabs(k - shape), 1.0 / k });
        }
        if (recipe.source == S::Octaves) {
            double level = 0.0;
            for (int octave = 1; octave < (1 << static_cast<int>(shape)); octave *= 2) {
                if (k % octave == 0) level += double(octave) / k;
            }
            partials.push_back({ double(k), sine * level });
        }
        if (recipe.source == S::Sync) {
            // One jump per completed slave cycle, and a partial one where the master resets it
            Complex jumps = shape - std::floor(shape);
            for (int j = 1; j < shape; ++j) jumps += std::polar(1.0, -2.0 * kPi * k * j / shape);
            partials.push_back({ double(k), Complex(0.0, 1.0) * jumps / double(k) });
        }
    }
    partials.erase(std::remove_if(partials.begin(), partials.end(), [&](const RecipePartial& p) {
        return p.ratio > std::max(1.0, maxRatio) || std::norm(p.amplitude) < 1e-12;
    }), partials.end());
    return partials;
}

std::vector<int16_t> renderRecipe(const WaveRecipe& recipe, const RecipeLayout& layout,
                                  double maxPartialHz, uint32_t seed) {
    const size_t loopLen = static_cast<size_t>(layout.loopLen);
    const size_t half = loopLen / 2;
    const double noteHz = layout.cycles * kSampleRate / layout.loopLen;
    const double keyTrack = std::pow(2.0, (60.0 - layout.soundingMidi) / 12.0 * (1.0 - kCutoffKeyTrack));
    const double cutoff = recipe.cutoff * keyTrack;
    const std::vector<RecipePartial> partials = recipePartials(recipe, maxPartialHz / noteHz);

    std::vector<Complex> bins(loopLen);
    const size_t oscillators = layout.beatCycles > 0 ? 2u : 1u;
    for (size_t osc = 0; osc < oscillators; ++osc) {
        for (const RecipePartial& p : partials) {
            const size_t bin = static_cast<size_t>(std::lround(p.ratio * (layout.cycles + static_cast<int>(osc) * layout.beatCycles)));
            if (bin < half) bins[bin] += p.amplitude * filterResponse(recipe, p.ratio / cutoff);
        }
    }

    // Random phases make the noise repeat without a seam
    const bool isNoise = recipe.source == S::Noise || recipe.source == S::PitchedNoise;
    std::linear_congruential_engine<uint32_t, 1664525u, 1013904223u, 0u> rng(seed | 1u);
    for (size_t bin = 1; isNoise && bin < half; ++bin) {
        const double ratio = static_cast<double>(bin) / layout.cycles;
        const double harmonic = std::max(1.0, std::round(ratio));
        const double offset = (ratio - harmonic) / recipe.shape;
        const double level = recipe.source == S::Noise ? 1.0 : 0.02 + std::exp(-0.5 * offset * offset) / harmonic;
        bins[bin] = std::polar(level, 2.0 * kPi * rng() / 4294967296.0) * filterResponse(recipe, ratio / cutoff);
    }

    // Inverse FFT, radix 2 in place
    for (size_t i = 1, j = 0; i < loopLen; ++i) {
        size_t bit = half;
        for (; j & bit; bit >>= 1) j ^= bit;
        j ^= bit;
        if (i < j) std::swap(bins[i], bins[j]);
    }
    std::vector<Complex> twiddle(half);
    for (size_t i = 0; i < half; ++i) twiddle[i] = std::polar(1.0, 2.0 * kPi * i / loopLen);
    for (size_t span = 1; span < loopLen; span *= 2) {
        for (size_t i = 0; i < half; ++i) {
            const size_t low = i & (span - 1);
            const size_t a = ((i - low) << 1) | low;
            const Complex odd = bins[a + span] * twiddle[low * (half / span)];
            bins[a + span] = bins[a] - odd;
            bins[a] += odd;
        }
    }

    const size_t attackLen = static_cast<size_t>(layout.attackLen);
    std::vector<double> wave(attackLen + loopLen);
    for (size_t i = 0; i < loopLen; ++i) wave[attackLen + i] = bins[i].real();

    if (recipe.source == S::Crickets) {
        const double chirpHz = 16.0 * noteHz;
        for (size_t i = 0; i < loopLen; ++i) {
            const double pulse = (i % half) / kSampleRate / 0.03;
            const double envelope = pulse < 3.0 ? std::pow(std::sin(kPi * pulse), 2.0) : 0.0;
            wave[i] = envelope * std::sin(2.0 * kPi * chirpHz * i / kSampleRate);
        }
    }

    // The sweep runs into the loop, so its phases count back from the loop start
    for (size_t voice = 0; attackLen > 0 && voice < partials.size() * oscillators; ++voice) {
        const RecipePartial& p = partials[voice % partials.size()];
        const int cycles = layout.cycles + static_cast<int>(voice / partials.size()) * layout.beatCycles;
        const double step = 2.0 * kPi * std::round(p.ratio * cycles) / layout.loopLen;
        const Complex turn = std::polar(1.0, step);
        const auto sweptGain = [&](double t) {
            const double octaves = recipe.sweepOctaves * (std::exp(-4.0 * t) - std::exp(-4.0)) / (1.0 - std::exp(-4.0));
            return p.amplitude * filterResponse(recipe, p.ratio / (cutoff * std::exp2(octaves)));
        };
        Complex phasor = std::polar(1.0, -step * attackLen);
        Complex gain = sweptGain(0.0);
        Complex slope = 0.0;
        for (size_t i = 0; i < attackLen; ++i) {
            // A closing filter never brings a silent partial back
            if (recipe.sweepOctaves > 0.0f && std::norm(gain) < kSilentPower) break;
            if (i % kSweepBlock == 0) {
                const double blockEnd = std::min(1.0, static_cast<double>(i + kSweepBlock) / attackLen);
                slope = (sweptGain(blockEnd) - gain) / static_cast<double>(kSweepBlock);
            }
            // Clang's complex operator* is slower: it also handles NaN
            wave[i] += gain.real() * phasor.real() - gain.imag() * phasor.imag();
            phasor = { phasor.real() * turn.real() - phasor.imag() * turn.imag(),
                       phasor.real() * turn.imag() + phasor.imag() * turn.real() };
            gain += slope;
        }
    }
    return toPcm16(wave, kNormalizedPeak);
}

std::vector<int16_t> toPcm16(const std::vector<double>& wave, double level) {
    double peak = 1e-9;
    for (double x : wave) peak = std::max(peak, std::fabs(x));
    const double scale = level * 32767.0 / peak;
    std::vector<int16_t> samples(wave.size());
    std::transform(wave.begin(), wave.end(), samples.begin(), [&](double x) {
        return static_cast<int16_t>(std::lround(x * scale));
    });
    return samples;
}

} // namespace qs61
