#include "nuvo/analysis/OneShotPitch.h"

#include "signalsmith-linear/fft.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <complex>
#include <numeric>
#include <vector>

namespace nuvo::analysis
{
namespace
{
using FFT = signalsmith::linear::Pow2RealFFT<double>;
using Complex = std::complex<double>;

std::size_t nextPow2(std::size_t n)
{
    std::size_t p = 1;
    while (p < n)
        p <<= 1;
    return p;
}

double toMidi(double hz) { return 69.0 + 12.0 * std::log2(hz / 440.0); }

// YIN's difference through the FFT, kept between frames (the plans are the costly part).
class Yin
{
public:
    Yin(int window, int maxLag) : w(window), lags(maxLag), size(nextPow2(static_cast<std::size_t>(window + maxLag + 1))), fft(size)
    {
        a.resize(size);
        b.resize(size);
        fa.resize(size / 2);
        fb.resize(size / 2);
        corr.resize(size);
        squares.resize(static_cast<std::size_t>(window + maxLag + 1));
    }

    // d'(tau) for tau in 0..maxLag of x[0 .. window + maxLag).
    void cmnd(const float* x, std::vector<double>& out)
    {
        const auto total = static_cast<std::size_t>(w + lags);
        double mean = 0.0;
        for (std::size_t i = 0; i < total; ++i)
            mean += x[i];
        mean /= static_cast<double>(total);
        std::fill(a.begin(), a.end(), 0.0);
        std::fill(b.begin(), b.end(), 0.0);
        for (std::size_t i = 0; i < total; ++i)
            a[i] = x[i] - mean;
        for (std::size_t i = 0; i < static_cast<std::size_t>(w); ++i)
            b[i] = a[i];
        fft.fft(a.data(), fa.data());
        fft.fft(b.data(), fb.data());
        // a (*) b: corr[tau] = sum_j b[j] a[j + tau]. Bin 0 packs DC (real) and Nyquist (imaginary).
        fa[0] = { fa[0].real() * fb[0].real(), fa[0].imag() * fb[0].imag() };
        for (std::size_t k = 1; k < fa.size(); ++k)
            fa[k] *= std::conj(fb[k]);
        fft.ifft(fa.data(), corr.data());
        const double scale = 1.0 / static_cast<double>(size);

        squares[0] = 0.0;
        for (std::size_t i = 0; i < total; ++i)
            squares[i + 1] = squares[i] + a[i] * a[i];
        const double e0 = squares[static_cast<std::size_t>(w)];
        out.assign(static_cast<std::size_t>(lags + 1), 1.0);
        double running = 0.0;
        for (int tau = 1; tau <= lags; ++tau)
        {
            const auto t = static_cast<std::size_t>(tau);
            const double et = squares[t + static_cast<std::size_t>(w)] - squares[t];
            const double d = std::max(0.0, e0 + et - 2.0 * corr[t] * scale);
            running += d;
            out[t] = running > 0.0 ? d * tau / running : 1.0;
        }
    }

    double energy() const { return squares[static_cast<std::size_t>(w)]; }

private:
    int w, lags;
    std::size_t size;
    FFT fft;
    std::vector<double> a, b, corr, squares;
    std::vector<Complex> fa, fb;
};

struct Frame
{
    double midi = -1.0, clarity = 0.0, level = 0.0; // level: RMS of the frame
};

// The period of one frame: YIN's first dip under the threshold (its local minimum), or the deepest dip if none is
// under it; parabolic interpolation between lags.
Frame readFrame(const std::vector<double>& d, int minLag, int maxLag, double sampleRate)
{
    constexpr double threshold = 0.15, unvoiced = 0.45;
    int tau = -1;
    for (int t = minLag; t <= maxLag; ++t)
        if (d[static_cast<std::size_t>(t)] < threshold)
        {
            while (t + 1 <= maxLag && d[static_cast<std::size_t>(t + 1)] < d[static_cast<std::size_t>(t)])
                ++t;
            tau = t;
            break;
        }
    if (tau < 0)
    {
        tau = minLag;
        for (int t = minLag; t <= maxLag; ++t)
            if (d[static_cast<std::size_t>(t)] < d[static_cast<std::size_t>(tau)])
                tau = t;
        if (d[static_cast<std::size_t>(tau)] >= unvoiced)
            return {};
    }
    // A dip at the end of the range is the range's edge, not a period.
    if (tau >= maxLag || tau <= minLag)
        return {};
    double shift = 0.0;
    const double y0 = d[static_cast<std::size_t>(tau - 1)], y1 = d[static_cast<std::size_t>(tau)], y2 = d[static_cast<std::size_t>(tau + 1)];
    const double denom = y0 - 2.0 * y1 + y2;
    if (denom > 1.0e-12)
        shift = std::clamp(0.5 * (y0 - y2) / denom, -0.5, 0.5);
    Frame f;
    f.midi = toMidi(sampleRate / (tau + shift));
    f.clarity = std::clamp(1.0 - y1, 0.0, 1.0);
    return f;
}

struct Vote
{
    double midi, weight;
};

double weightedMedian(std::vector<Vote> votes)
{
    std::sort(votes.begin(), votes.end(), [](const Vote& x, const Vote& y) { return x.midi < y.midi; });
    double total = 0.0;
    for (const auto& v : votes)
        total += v.weight;
    double acc = 0.0;
    for (const auto& v : votes)
    {
        acc += v.weight;
        if (acc >= 0.5 * total)
            return v.midi;
    }
    return votes.empty() ? -1.0 : votes.back().midi;
}

// How a pitch explains the spectrum of [from, to) of `mono`: the share of the energy (from half the pitch up to its
// 16th harmonic) within 25 cents of its harmonics, and the share of that harmonic energy in harmonics 1..3.
struct Explained
{
    double harmonicity = 0.0, lowShare = 0.0;
};

Explained explain(const std::vector<float>& mono, std::size_t from, std::size_t to, double sampleRate, double midi)
{
    Explained out;
    const std::size_t len = std::min(to - from, static_cast<std::size_t>(sampleRate * 1.0));
    if (len < 256)
        return out;
    const std::size_t size = std::max<std::size_t>(nextPow2(len) * 2, 8192); // zero-padded: bins well under a harmonic's spacing
    FFT fft(size);
    std::vector<double> x(size, 0.0);
    for (std::size_t i = 0; i < len; ++i)
        x[i] = mono[from + i] * (0.5 - 0.5 * std::cos(2.0 * juce::MathConstants<double>::pi * static_cast<double>(i) / static_cast<double>(len)));
    std::vector<Complex> spec(size / 2);
    fft.fft(x.data(), spec.data());
    const double binHz = sampleRate / static_cast<double>(size);
    const double f0 = 440.0 * std::pow(2.0, (midi - 69.0) / 12.0);
    constexpr int harmonics = 16;
    const double nyquist = 0.5 * sampleRate * 0.95;
    const double top = std::min(nyquist, (harmonics + 0.5) * f0);
    const auto bin = [&](double hz) { return std::clamp<std::size_t>(static_cast<std::size_t>(hz / binHz), 1, spec.size() - 1); };
    double total = 0.0;
    for (std::size_t k = bin(0.5 * f0); k <= bin(top); ++k)
        total += std::norm(spec[k]);
    if (total <= 0.0)
        return out;
    double onHarmonics = 0.0, low = 0.0;
    for (int h = 1; h <= harmonics && h * f0 < top; ++h)
    {
        const double centre = h * f0;
        const double half = std::max(1.5 * binHz, std::min(0.3 * f0, centre * (std::pow(2.0, 25.0 / 1200.0) - 1.0)));
        double e = 0.0;
        for (std::size_t k = bin(centre - half); k <= bin(centre + half); ++k)
            e += std::norm(spec[k]);
        onHarmonics += e;
        if (h <= 3)
            low += e;
    }
    out.harmonicity = std::clamp(onHarmonics / total, 0.0, 1.0);
    out.lowShare = onHarmonics > 0.0 ? low / onHarmonics : 0.0;
    return out;
}

double smoothstep(double e0, double e1, double v)
{
    const double t = std::clamp((v - e0) / (e1 - e0), 0.0, 1.0);
    return t * t * (3.0 - 2.0 * t);
}

// ---- Two notes at once ---------------------------------------------------------------------------------------------
struct Spectrum
{
    std::vector<double> power; // |X|^2 per bin
    double binHz = 0.0;

    std::size_t bin(double hz) const { return std::clamp<std::size_t>(static_cast<std::size_t>(std::max(0.0, hz / binHz)), 1, power.size() - 1); }

    // Energy within `cents` of `hz` (at least 1.5 bins either side).
    double near(double hz, double cents = 25.0) const
    {
        const double half = std::max(1.5 * binHz, hz * (std::pow(2.0, cents / 1200.0) - 1.0));
        double e = 0.0;
        for (std::size_t k = bin(hz - half); k <= bin(hz + half); ++k)
            e += power[k];
        return e;
    }

    double sum(double fromHz, double toHz) const
    {
        double e = 0.0;
        for (std::size_t k = bin(fromHz); k <= bin(toHz); ++k)
            e += power[k];
        return e;
    }

    // The strongest bin within `cents` of `hz`, between bins by a parabola on the log power.
    double peakHz(double hz, double cents) const
    {
        const double half = hz * (std::pow(2.0, cents / 1200.0) - 1.0);
        std::size_t best = bin(hz);
        for (std::size_t k = bin(hz - half); k <= bin(hz + half); ++k)
            if (power[k] > power[best])
                best = k;
        if (best < 1 || best + 1 >= power.size())
            return hz;
        const double l0 = std::log(power[best - 1] + 1.0e-30), l1 = std::log(power[best] + 1.0e-30), l2 = std::log(power[best + 1] + 1.0e-30);
        const double denom = l0 - 2.0 * l1 + l2;
        const double shift = denom < 0.0 ? std::clamp(0.5 * (l0 - l2) / denom, -0.5, 0.5) : 0.0;
        return (static_cast<double>(best) + shift) * binHz;
    }
};

// [from, to) of `mono` (up to 1 s), Hann-windowed, zero-padded to twice its length (at least 8192).
Spectrum powerSpectrum(const std::vector<float>& mono, std::size_t from, std::size_t to, double sampleRate)
{
    Spectrum s;
    const std::size_t len = std::min(to - from, static_cast<std::size_t>(sampleRate));
    const std::size_t size = std::max<std::size_t>(nextPow2(len) * 2, 8192);
    FFT fft(size);
    std::vector<double> x(size, 0.0);
    for (std::size_t i = 0; i < len; ++i)
        x[i] = mono[from + i] * (0.5 - 0.5 * std::cos(2.0 * juce::MathConstants<double>::pi * static_cast<double>(i) / static_cast<double>(len - 1)));
    std::vector<Complex> spec(size / 2);
    fft.fft(x.data(), spec.data());
    s.power.resize(spec.size());
    for (std::size_t k = 0; k < spec.size(); ++k)
        s.power[k] = std::norm(spec[k]);
    s.power[0] = 0.0; // packed DC and Nyquist
    s.binHz = sampleRate / static_cast<double>(size);
    return s;
}

// Are there notes at p g and q g (g the period they share), and nothing else? Their harmonics (multiples of p and of q)
// hold at least 80% of the energy from half the lower note up; each note has its own share; the harmonics of g that are
// neither's, and those under the lower note, are empty (a single note at g, or at the lower note, would sound on them).
bool twoSeries(const Spectrum& s, double sampleRate, double g, int p, int q)
{
    const double top = std::min(0.45 * sampleRate, 5000.0);
    const int harmonics = std::min(24, static_cast<int>(top / g));
    if (harmonics < 2 * q)
        return false;
    std::array<double, 25> a {};
    double total = 0.0;
    for (int h = 1; h <= harmonics; ++h)
        total += (a[static_cast<std::size_t>(h)] = s.near(h * g));
    if (total <= 0.0)
        return false;
    double ofP = 0.0, ofQ = 0.0, neither = 0.0, below = 0.0;
    int neitherCount = 0;
    for (int h = 1; h <= harmonics; ++h)
    {
        const double e = a[static_cast<std::size_t>(h)];
        if (h % p == 0)
            ofP += e;
        else if (h % q == 0)
            ofQ += e;
        else if (h < p)
            below += e;
        else
        {
            neither += e;
            ++neitherCount;
        }
    }
    const double band = s.sum(0.5 * p * g, (harmonics + 0.5) * g);
    return neitherCount >= 3 && a[static_cast<std::size_t>(p)] >= 0.02 * total && a[static_cast<std::size_t>(q)] >= 0.02 * total
           && ofP >= 0.08 * total && ofQ >= 0.08 * total && neither <= 0.02 * total && below <= 0.02 * total && ofP + ofQ >= 0.8 * band;
}

struct Dyad
{
    double lower = -1.0, upper = -1.0; // MIDI
};

// The lowest spectral peak within 10 dB of the strongest, 25 Hz to 1.2 kHz (MIDI); -1: none.
double lowestPeak(const Spectrum& s)
{
    const std::size_t a = s.bin(25.0), b = std::min(s.power.size() - 1, s.bin(1200.0));
    if (b <= a + 2)
        return -1.0;
    const double loudest = *std::max_element(s.power.begin() + static_cast<std::ptrdiff_t>(a), s.power.begin() + static_cast<std::ptrdiff_t>(b));
    if (loudest <= 0.0)
        return -1.0;
    for (std::size_t k = a + 1; k + 1 < b; ++k)
        if (s.power[k] > s.power[k - 1] && s.power[k] >= s.power[k + 1] && s.power[k] >= 0.1 * loudest)
            return toMidi(s.peakHz(static_cast<double>(k) * s.binHz, 30.0));
    return -1.0;
}

// The lowest of the spectrum's strongest peaks (25 Hz to 2.5 kHz) that is the lower note of two (twoSeries).
Dyad findDyad(const Spectrum& s, double sampleRate)
{
    struct Ratio
    {
        int p, q;
    };
    static constexpr Ratio ratios[] = { { 2, 3 }, { 3, 4 }, { 4, 5 }, { 5, 6 }, { 3, 5 }, { 5, 8 }, { 2, 5 } };
    const std::size_t a = s.bin(25.0), b = std::min(s.power.size() - 1, s.bin(2500.0));
    if (b <= a + 2)
        return {};
    const double loudest = *std::max_element(s.power.begin() + static_cast<std::ptrdiff_t>(a), s.power.begin() + static_cast<std::ptrdiff_t>(b));
    std::vector<std::size_t> peaks;
    for (std::size_t k = a + 1; k + 1 < b; ++k)
        if (s.power[k] > s.power[k - 1] && s.power[k] >= s.power[k + 1] && s.power[k] > loudest * 1.0e-3)
            peaks.push_back(k);
    std::sort(peaks.begin(), peaks.end(), [&](std::size_t x, std::size_t y) { return s.power[x] > s.power[y]; });
    if (peaks.size() > 8)
        peaks.resize(8);
    std::sort(peaks.begin(), peaks.end()); // lowest first: the lowest that works is the bass
    for (auto k : peaks)
    {
        const double fa = static_cast<double>(k) * s.binHz;
        for (const auto& r : ratios)
        {
            const double g = fa / r.p;
            if (twoSeries(s, sampleRate, g, r.p, r.q))
                return { toMidi(s.peakHz(fa, 30.0)), toMidi(s.peakHz(r.q * g, 50.0)) };
        }
    }
    return {};
}
} // namespace

bool dyadRootIsUpper(double lower, double upper)
{
    const int interval = static_cast<int>(std::lround(upper - lower)) % 12;
    return interval == 5 || interval == 8 || interval == 9;
}

std::vector<double> yinDifference(const float* x, int window, int maxLag)
{
    Yin yin(window, maxLag);
    std::vector<double> d;
    yin.cmnd(x, d);
    return d;
}

PitchReading trackOneShotPitch(const juce::AudioBuffer<float>& audio, double sampleRate, const PitchOptions& options)
{
    PitchReading out;
    if (sampleRate <= 0.0 || audio.getNumChannels() == 0)
        return out;
    const int n = std::min(audio.getNumSamples(), static_cast<int>(sampleRate * 4.0));
    if (n < 64)
        return out;
    std::vector<float> mono(static_cast<std::size_t>(n), 0.0f);
    for (int c = 0; c < audio.getNumChannels(); ++c)
    {
        const float* src = audio.getReadPointer(c);
        for (int i = 0; i < n; ++i)
            mono[static_cast<std::size_t>(i)] += std::isfinite(src[i]) ? src[i] / static_cast<float>(audio.getNumChannels()) : 0.0f;
    }

    // ---- The body: the envelope (10 ms RMS), from its loud part to its -45 dB tail ------------------------------------
    const int hop = std::max(1, static_cast<int>(sampleRate * 0.01));
    std::vector<double> env;
    for (int i = 0; i + hop <= n; i += hop)
    {
        double s = 0.0;
        for (int j = i; j < i + hop; ++j)
            s += static_cast<double>(mono[static_cast<std::size_t>(j)]) * mono[static_cast<std::size_t>(j)];
        env.push_back(std::sqrt(s / hop));
    }
    if (env.empty())
        return out;
    const double loudest = *std::max_element(env.begin(), env.end());
    if (loudest < 1.0e-5)
        return out;
    std::size_t loudAt = 0; // the first moment within 6 dB of the loudest: an attack's end, or a slow pad's swell
    while (env[loudAt] < loudest * 0.5)
        ++loudAt;
    std::size_t tailAt = env.size() - 1;
    while (tailAt > loudAt && env[tailAt] < loudest * 0.0056) // -45 dB
        --tailAt;
    auto start = static_cast<int>(loudAt) * hop + static_cast<int>(sampleRate * 0.025);
    const int end = std::min(n, std::min(static_cast<int>(tailAt + 1) * hop, start + static_cast<int>(sampleRate * 2.5)));

    // ---- Frames, 10 ms apart -------------------------------------------------------------------------------------------
    const int minLag = std::max(2, static_cast<int>(std::floor(sampleRate / options.maxHz)));
    const int bodyStart = static_cast<int>(loudAt) * hop + static_cast<int>(sampleRate * 0.025);
    const int attackEnd = static_cast<int>(loudAt) * hop + static_cast<int>(sampleRate * 0.005);

    // ---- Two notes at once (their shared period can be far below the lowest pitch YIN looks for) ------------------------
    if (n - bodyStart >= static_cast<int>(0.15 * sampleRate))
    {
        const auto spectrum = powerSpectrum(mono, static_cast<std::size_t>(bodyStart), static_cast<std::size_t>(n), sampleRate);
        out.lowest = lowestPeak(spectrum);
        const auto dyad = findDyad(spectrum, sampleRate);
        if (dyad.lower >= 0.0)
        {
            const bool upperRoot = dyadRootIsUpper(dyad.lower, dyad.upper);
            out.lower = dyad.lower;
            out.upper = dyad.upper;
            out.midi = out.candidate = upperRoot ? dyad.upper : dyad.lower;
            out.confidence = upperRoot ? 0.5 : 0.75;
            out.harmonicity = out.coverage = out.dominance = 1.0;
            return out;
        }
    }

    struct Pass
    {
        int window = 0, maxLag = 0;
        std::vector<Frame> frames;
        std::vector<int> positions;
    };
    // Frames of `window` samples with lags to `maxLag`, over [bodyStart, end); a short sound starts nearer the attack,
    // then gets a shorter window (and range).
    const auto runPass = [&](int window, int maxLag, bool record) {
        Pass pass;
        int from = bodyStart;
        if (end - from < window + maxLag)
        {
            from = std::max(attackEnd, std::min(from, end - (window + maxLag)));
            const int avail = std::max(0, std::min(n, std::max(end, from + window + maxLag)) - from);
            if (avail < window + maxLag)
            {
                maxLag = std::max(minLag + 4, static_cast<int>(avail / 3.5));
                window = avail - maxLag;
            }
        }
        if (window < 2 * minLag || from + window + maxLag > n || maxLag <= minLag + 1)
            return pass;
        pass.window = window;
        pass.maxLag = maxLag;
        const int last = std::max(from, std::min(end, n) - (window + maxLag));
        Yin yin(window, maxLag);
        std::vector<double> d;
        for (int p = from; p <= last; p += hop)
        {
            yin.cmnd(mono.data() + p, d);
            auto f = readFrame(d, minLag, maxLag, sampleRate);
            f.level = std::sqrt(yin.energy() / window);
            pass.frames.push_back(f);
            pass.positions.push_back(p);
            if (record && options.track != nullptr)
                options.track->push_back({ (p + window / 2) / sampleRate, f.midi, f.clarity, f.level });
        }
        return pass;
    };

    // ---- The settled pitch: runs that hold one pitch, gathered by pitch, the strongest group -----------------------------
    struct Settled
    {
        bool ok = false;
        double midi = -1.0, clarity = 0.0, coverage = 0.0, dominance = 0.0;
        std::size_t firstFrame = 0, lastFrame = 0;
    };
    const auto settle = [](const Pass& pass) {
        Settled out;
        const auto& frames = pass.frames;
        struct Run
        {
            std::vector<std::size_t> members;
            double score = 0.0, midi = 0.0;
        };
        std::vector<Run> runs;
        {
            Run current;
            double lastMidi = -1.0;
            int gap = 0;
            const auto close = [&] {
                if (! current.members.empty())
                    runs.push_back(std::move(current));
                current = {};
            };
            for (std::size_t i = 0; i < frames.size(); ++i)
            {
                const auto& f = frames[i];
                if (f.midi < 0.0 || f.clarity < 0.55)
                {
                    if (++gap > 3)
                        close();
                    continue;
                }
                if (current.members.empty() || std::abs(f.midi - lastMidi) > 0.35)
                    close();
                current.members.push_back(i);
                current.score += f.level * f.clarity;
                lastMidi = f.midi;
                gap = 0;
            }
            close();
        }
        double allEnergy = 0.0;
        for (const auto& f : frames)
            allEnergy += f.level;
        if (runs.empty() || allEnergy <= 0.0)
            return out;
        for (auto& r : runs)
        {
            std::vector<Vote> v;
            for (auto i : r.members)
                v.push_back({ frames[i].midi, frames[i].level * frames[i].clarity });
            r.midi = weightedMedian(v);
        }
        // Runs at one pitch (a note YIN lost for a moment, then found again) count together.
        std::vector<Run> groups;
        for (const auto& r : runs)
        {
            auto it = std::find_if(groups.begin(), groups.end(), [&](const Run& g) { return std::abs(g.midi - r.midi) <= 0.5; });
            if (it == groups.end())
                groups.push_back(r);
            else
            {
                it->members.insert(it->members.end(), r.members.begin(), r.members.end());
                it->score += r.score;
            }
        }
        const auto best = std::max_element(groups.begin(), groups.end(), [](const Run& x, const Run& y) { return x.score < y.score; });
        std::vector<Vote> votes;
        double clarity = 0.0, level = 0.0;
        out.firstFrame = out.lastFrame = best->members.front();
        for (auto i : best->members)
        {
            const auto& f = frames[i];
            votes.push_back({ f.midi, f.level * f.clarity });
            clarity += f.clarity * f.level;
            level += f.level;
            out.firstFrame = std::min(out.firstFrame, i);
            out.lastFrame = std::max(out.lastFrame, i);
        }
        out.midi = weightedMedian(votes);
        out.clarity = level > 0.0 ? clarity / level : 0.0;
        double total = 0.0;
        for (const auto& g : groups)
            total += g.score;
        out.coverage = level / allEnergy;                             // the note's share of the sound
        out.dominance = total > 0.0 ? best->score / total : 0.0; // against other pitches found in it
        out.ok = true;
        return out;
    };

    // Pass 1 finds the note with windows of 2.5 periods of the lowest pitch (some 100 ms); pass 2 reads it again with
    // windows sized to it (2.5 of its periods, at least 15 ms), so a short sound gets frames to its end and a glide is
    // followed to where it settles.
    const int fullLag = static_cast<int>(std::ceil(sampleRate / options.minHz)) + 2;
    const int fullWindow = static_cast<int>(2.5 * sampleRate / options.minHz);
    const auto first = runPass(fullWindow, fullLag, false);
    const auto rough = settle(first);
    if (! rough.ok)
        return out;
    const double period = sampleRate / (440.0 * std::pow(2.0, (rough.midi - 69.0) / 12.0));
    const int lag2 = std::min(fullLag, static_cast<int>(std::ceil(2.2 * period)) + 2);
    const int window2 = std::min(fullWindow, std::max(static_cast<int>(std::ceil(2.5 * period)), static_cast<int>(0.015 * sampleRate)));
    auto second = runPass(window2, lag2, true);
    auto fine = settle(second);
    const bool useSecond = fine.ok && std::abs(fine.midi - rough.midi) <= 2.0;
    const Pass& pass = useSecond ? second : first;
    const Settled& st = useSecond ? fine : rough;
    const double midi = st.midi, clarity = st.clarity, coverage = st.coverage, dominance = st.dominance;
    const int window = pass.window, maxLag = pass.maxLag;
    const auto& positions = pass.positions;
    const std::size_t firstFrame = st.firstFrame, lastFrame = st.lastFrame;

    // ---- The spectrum's check ------------------------------------------------------------------------------------------
    const auto from = static_cast<std::size_t>(positions[firstFrame]);
    const auto to = static_cast<std::size_t>(std::min(n, positions[lastFrame] + window + maxLag));
    const auto ex = explain(mono, from, to, sampleRate, midi);

    out.harmonicity = ex.harmonicity;
    out.coverage = coverage;
    out.clarity = clarity;
    out.dominance = dominance;
    out.lowShare = ex.lowShare;
    out.candidate = midi;
    // Its harmonics 1-3 hold next to nothing: the period of several notes together (a triad's root two octaves down),
    // not a note.
    if (ex.lowShare < 0.08 && ex.harmonicity > 0.0)
    {
        out.polyphonic = true;
        return out;
    }
    // A note tuned near the half-way point between two notes (a quarter tone off) has no sure name.
    const double cents = 100.0 * std::abs(midi - std::round(midi));
    const double confidence = clarity * smoothstep(0.1, 0.45, coverage) * smoothstep(0.35, 0.7, ex.harmonicity) * smoothstep(0.4, 0.75, dominance)
                              * (1.0 - 0.6 * smoothstep(35.0, 50.0, cents));
    if (ex.harmonicity < 0.45 && clarity >= 0.8)
        out.polyphonic = true; // periodic, yet its harmonics leave much unexplained: other notes sound with it
    if (confidence < 0.2)
        return out;
    out.midi = midi;
    out.confidence = std::clamp(confidence, 0.0, 1.0);
    return out;
}
} // namespace nuvo::analysis
