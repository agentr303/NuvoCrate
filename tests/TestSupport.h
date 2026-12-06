#pragma once

// A small test harness (no framework dependency): TEST("name") { CHECK(...); }, run by runAllTests() in main.

#include <cmath>
#include <functional>
#include <iostream>
#include <random>
#include <vector>

#include <juce_audio_basics/juce_audio_basics.h>

namespace nctest
{
struct Registry
{
    struct Entry
    {
        const char* name;
        std::function<void()> fn;
    };
    static std::vector<Entry>& all()
    {
        static std::vector<Entry> e;
        return e;
    }
    static inline int failures = 0, checks = 0;
    static inline const char* current = "";
};

struct Registrar
{
    Registrar(const char* name, std::function<void()> fn) { Registry::all().push_back({ name, std::move(fn) }); }
};

inline void fail(const char* file, int line, const juce::String& what)
{
    ++Registry::failures;
    std::cout << "  FAIL [" << Registry::current << "] " << juce::File(file).getFileName() << ":" << line << "  " << what << "\n";
}

inline int runAllTests(const juce::String& filter = {})
{
    int ran = 0;
    for (auto& t : Registry::all())
    {
        if (filter.isNotEmpty() && ! juce::String(t.name).containsIgnoreCase(filter))
            continue;
        Registry::current = t.name;
        const int before = Registry::failures;
        t.fn();
        ++ran;
        std::cout << (Registry::failures == before ? "ok   " : "FAIL ") << t.name << "\n";
    }
    std::cout << "\n" << ran << " tests, " << Registry::checks << " checks, " << Registry::failures << " failures\n";
    return Registry::failures == 0 ? 0 : 1;
}

// ---- Synthesis ------------------------------------------------------------------------------------------------------
inline double midiToHz(double midi) { return 440.0 * std::pow(2.0, (midi - 69.0) / 12.0); }

// A drum loop: kick on every beat, snare on 2 and 4, closed hats on the eighths.
inline juce::AudioBuffer<float> drumLoop(double bpm, int bars, double rate, unsigned seed = 1)
{
    const double beat = 60.0 / bpm * rate;
    const int beats = bars * 4;
    const int len = static_cast<int>(std::lround(beats * beat));
    juce::AudioBuffer<float> b(2, len);
    b.clear();
    std::mt19937 rng(seed);
    std::uniform_real_distribution<float> noise(-1.0f, 1.0f);
    auto add = [&](int start, int dur, auto&& fn) {
        for (int i = 0; i < dur && start + i < len; ++i)
        {
            const float v = fn(i);
            b.addSample(0, start + i, v);
            b.addSample(1, start + i, v);
        }
    };
    for (int k = 0; k < beats; ++k)
    {
        const int at = static_cast<int>(std::lround(k * beat));
        // kick: a falling sine, 150 -> 50 Hz
        double phase = 0.0;
        add(at, static_cast<int>(0.25 * rate), [&](int i) {
            const double t = i / rate;
            phase += 2.0 * juce::MathConstants<double>::pi * (50.0 + 100.0 * std::exp(-t * 30.0)) / rate;
            return static_cast<float>(0.9 * std::sin(phase) * std::exp(-t * 9.0));
        });
        if (k % 4 == 1 || k % 4 == 3)
            add(at, static_cast<int>(0.15 * rate), [&](int i) { return 0.5f * noise(rng) * std::exp(-static_cast<float>(i / rate) * 25.0f); });
        for (int h = 0; h < 2; ++h)
            add(static_cast<int>(std::lround((k + 0.5 * h) * beat)), static_cast<int>(0.04 * rate),
                [&](int i) { return 0.18f * noise(rng) * std::exp(-static_cast<float>(i / rate) * 90.0f); });
    }
    return b;
}

// A harmonic tone (saw-like, 8 partials).
inline void addTone(juce::AudioBuffer<float>& b, double rate, double midi, int start, int dur, float gain, double decay = 1.5)
{
    const double f0 = midiToHz(midi);
    for (int i = 0; i < dur && start + i < b.getNumSamples(); ++i)
    {
        const double t = i / rate;
        double v = 0.0;
        for (int h = 1; h <= 8; ++h)
            if (f0 * h < rate * 0.45)
                v += std::sin(2.0 * juce::MathConstants<double>::pi * f0 * h * t) / h;
        const double env = std::min(1.0, t / 0.01) * std::exp(-t * decay) * std::min(1.0, (dur - i) / (0.01 * rate));
        for (int c = 0; c < b.getNumChannels(); ++c)
            b.addSample(c, start + i, static_cast<float>(gain * v * env));
    }
}

// A tonal loop: a I-IV-V-I (major) or i-iv-v-i (minor) progression with a bass line and a melody on the scale,
// one chord per bar.
inline juce::AudioBuffer<float> tonalLoop(int tonic, bool minor, double bpm, int bars, double rate)
{
    const double beat = 60.0 / bpm * rate;
    const int len = static_cast<int>(std::lround(bars * 4 * beat));
    juce::AudioBuffer<float> b(2, len);
    b.clear();
    const int third = minor ? 3 : 4;
    const int degrees[4] = { 0, 5, 7, 0 };
    const int scale[7] = { 0, 2, minor ? 3 : 4, 5, 7, minor ? 8 : 9, minor ? 10 : 11 };
    const int melody[8] = { 0, 2, 4, 2, 6, 4, 2, 0 };
    for (int bar = 0; bar < bars; ++bar)
    {
        const int root = tonic + degrees[bar % 4];
        const int at = static_cast<int>(std::lround(bar * 4 * beat));
        const int dur = static_cast<int>(std::lround(4 * beat));
        const bool dominant = degrees[bar % 4] == 7;
        const int chordThird = dominant ? 4 : third; // the V chord is major in both (harmonic minor)
        for (int iv : { 0, chordThird, 7 })
            addTone(b, rate, 60 + root % 12 + iv, at, dur, 0.12f, 0.4);
        addTone(b, rate, 36 + root % 12, at, dur, 0.25f, 0.3);
        for (int k = 0; k < 4; ++k)
        {
            const int deg = melody[(bar * 4 + k) % 8];
            addTone(b, rate, 72 + tonic + scale[deg], at + static_cast<int>(k * beat), static_cast<int>(beat), 0.08f, 3.0);
        }
    }
    return b;
}

// A sine (or a few partials) one-shot at a fixed pitch.
inline juce::AudioBuffer<float> pitchedHit(double midi, double seconds, double rate, double decay, int partials = 3)
{
    juce::AudioBuffer<float> b(1, static_cast<int>(seconds * rate));
    b.clear();
    const double f0 = midiToHz(midi);
    for (int i = 0; i < b.getNumSamples(); ++i)
    {
        const double t = i / rate;
        double v = 0.0;
        for (int h = 1; h <= partials; ++h)
            v += std::sin(2.0 * juce::MathConstants<double>::pi * f0 * h * t) / (h * h);
        b.setSample(0, i, static_cast<float>(0.8 * v * std::min(1.0, t / 0.003) * std::exp(-t * decay)));
    }
    return b;
}

inline juce::AudioBuffer<float> noiseHit(double seconds, double rate, unsigned seed = 3)
{
    juce::AudioBuffer<float> b(1, static_cast<int>(seconds * rate));
    std::mt19937 rng(seed);
    std::uniform_real_distribution<float> n(-1.0f, 1.0f);
    for (int i = 0; i < b.getNumSamples(); ++i)
        b.setSample(0, i, 0.7f * n(rng) * std::exp(-static_cast<float>(i / rate) * 20.0f));
    return b;
}

// Zero-crossing frequency of a channel over a range (for pure tones).
inline double measureHz(const juce::AudioBuffer<float>& b, double rate, int from, int to)
{
    const float* d = b.getReadPointer(0);
    int crossings = 0;
    double first = -1.0, last = -1.0;
    for (int i = std::max(1, from); i < std::min(to, b.getNumSamples()); ++i)
        if (d[i - 1] < 0.0f && d[i] >= 0.0f)
        {
            const double frac = d[i - 1] / (d[i - 1] - d[i]);
            const double at = i - 1 + frac;
            if (first < 0.0)
                first = at;
            last = at;
            ++crossings;
        }
    return crossings > 1 ? (crossings - 1) * rate / (last - first) : 0.0;
}
} // namespace nctest

#define NC_CONCAT2(a, b) a##b
#define NC_CONCAT(a, b) NC_CONCAT2(a, b)
#define TEST(name)                                                                                                      \
    static void NC_CONCAT(nc_test_, __LINE__)();                                                                        \
    static nctest::Registrar NC_CONCAT(nc_reg_, __LINE__)(name, &NC_CONCAT(nc_test_, __LINE__));                       \
    static void NC_CONCAT(nc_test_, __LINE__)()
#define CHECK(cond)                                                                                                     \
    do                                                                                                                  \
    {                                                                                                                   \
        ++nctest::Registry::checks;                                                                                     \
        if (! (cond))                                                                                                   \
            nctest::fail(__FILE__, __LINE__, #cond);                                                                    \
    } while (false)
#define CHECK_MSG(cond, msg)                                                                                            \
    do                                                                                                                  \
    {                                                                                                                   \
        ++nctest::Registry::checks;                                                                                     \
        if (! (cond))                                                                                                   \
            nctest::fail(__FILE__, __LINE__, juce::String(#cond) + "  " + (msg));                                       \
    } while (false)
#define CHECK_NEAR(a, b, tol)                                                                                           \
    do                                                                                                                  \
    {                                                                                                                   \
        ++nctest::Registry::checks;                                                                                     \
        const double nc_a = (a), nc_b = (b);                                                                            \
        if (! (std::abs(nc_a - nc_b) <= (tol)))                                                                         \
            nctest::fail(__FILE__, __LINE__, juce::String(#a) + " = " + juce::String(nc_a, 4) + ", expected " + juce::String(nc_b, 4)); \
    } while (false)
