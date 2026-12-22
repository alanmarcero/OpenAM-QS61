#pragma once

#include <cmath>
#include <complex>
#include <cstdint>
#include <vector>

namespace qs61 {

inline constexpr double kPi = 3.14159265358979323846;
inline constexpr double kSampleRate = 48000.0;
// Footage of the nine drawbars, 16' to 1', as multiples of the 8' pitch
inline constexpr double kDrawRatios[9] = { 0.5, 1.5, 1.0, 2.0, 3.0, 4.0, 5.0, 6.0, 8.0 };

inline double midiToHz(double midiNote) noexcept {
    return 440.0 * std::pow(2.0, (midiNote - 69.0) / 12.0);
}

enum class RecipeSource : uint8_t {
    Sine, Saw, Pulse, Triangle, Octaves, Sync, Drawbars, Partials,
    Ring, Noise, PitchedNoise, Crickets
};

enum class RecipeFilter : uint8_t { Open, OnePole, Ladder, TwoPole, HighPass, BandPass, Notch };

// Rebuilds a Sound ROM wave of an oscillator, a drawbar organ or a noise source.
struct WaveRecipe {
    const char* name;
    RecipeSource source;
    float shape = 0.0f;        // pulse duty, sync or ring ratio, octave count, drawbar mask, partial set, noise width
    float detuneCents = 0.0f;  // spread of a second oscillator, 0 for a single one
    RecipeFilter filter = RecipeFilter::Open;
    float cutoff = 1.0f;       // harmonic of C4 where the filter settles
    float resonance = 0.0f;    // 1 is the edge of self-oscillation
    float sweepOctaves = 0.0f; // where the filter starts, relative to the settled cutoff
    float sweepSeconds = 0.0f; // length of that sweep, which the loop follows
};

// One sinusoid at `ratio` times the note frequency
struct RecipePartial {
    double ratio;
    std::complex<double> amplitude;
};

struct RecipeLayout {
    double soundingMidi; // exact pitch when played at 48 kHz
    int cycles;          // of the note inside the loop
    int beatCycles;      // extra cycles of the second oscillator
    int attackLen;
    int loopLen;
};

// Null for recordings of acoustic instruments.
const WaveRecipe* findWaveRecipe(const char* name) noexcept;

// Picks the pitch nearest to `midi` whose cycles fill the loop exactly.
RecipeLayout layoutRecipe(const WaveRecipe& recipe, double midi) noexcept;

std::vector<RecipePartial> recipePartials(const WaveRecipe& recipe, double maxRatio);

std::vector<int16_t> renderRecipe(const WaveRecipe& recipe, const RecipeLayout& layout,
                                  double maxPartialHz, uint32_t seed);

// Scales a wave so that its largest sample is `level`, where 1 is full scale.
std::vector<int16_t> toPcm16(const std::vector<double>& wave, double level);

} // namespace qs61
