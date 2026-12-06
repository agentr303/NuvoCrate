#include "ListenKey.h"

#include <nuvo/analysis/rk/KeyTypes.h>

namespace nuvocrate
{
ListenKey::ListenKey() : juce::Thread("NuvoCrate Link listen") { startThread(juce::Thread::Priority::low); }

ListenKey::~ListenKey() { stopThread(3000); }

void ListenKey::prepare(double sampleRate)
{
    rate = sampleRate;
    resetRequested = true;
}

void ListenKey::push(const juce::AudioBuffer<float>& buffer, int numChannels, int numSamples)
{
    if (numChannels <= 0 || numSamples <= 0)
        return;
    const auto scope = fifo.write(numSamples);
    const float scale = 1.0f / static_cast<float>(numChannels);
    const auto copy = [&](int start, int size, int from) {
        for (int i = 0; i < size; ++i)
        {
            float v = 0.0f;
            for (int c = 0; c < numChannels; ++c)
                v += buffer.getReadPointer(c)[from + i];
            data[static_cast<std::size_t>(start + i)] = v * scale;
        }
    };
    copy(scope.startIndex1, scope.blockSize1, 0);
    copy(scope.startIndex2, scope.blockSize2, scope.blockSize1);
}

double ListenKey::confidenceOf(const rk::KeySummary& s)
{
    if (! s.valid)
        return 0.0;
    return std::clamp(0.6 * std::clamp((s.r - 0.3) / 0.5, 0.0, 1.0) + 0.4 * std::clamp((s.r - s.r2) / 0.05, 0.0, 1.0), 0.0, 1.0);
}

link::SessionKey ListenKey::key() const
{
    const juce::SpinLock::ScopedLockType sl(lock);
    return current;
}

void ListenKey::run()
{
    rk::KeyAnalyzer analyzer;
    double preparedRate = 0.0;
    std::vector<float> block(4096);
    double audibleSeconds = 0.0;
    auto lastSummary = juce::Time::getMillisecondCounter();
    while (! threadShouldExit())
    {
        const double r = rate.load();
        if (r <= 0.0)
        {
            wait(100);
            continue;
        }
        if (resetRequested.exchange(false) || r != preparedRate)
        {
            analyzer.prepare(r);
            preparedRate = r;
            audibleSeconds = 0.0;
            heard = 0.0f;
            const juce::SpinLock::ScopedLockType sl(lock);
            current = {};
        }
        const int ready = fifo.getNumReady();
        if (ready < static_cast<int>(block.size()))
        {
            wait(20);
            continue;
        }
        {
            const auto scope = fifo.read(static_cast<int>(block.size()));
            std::copy_n(data.begin() + scope.startIndex1, scope.blockSize1, block.begin());
            std::copy_n(data.begin() + scope.startIndex2, scope.blockSize2, block.begin() + scope.blockSize1);
        }
        double energy = 0.0;
        for (float v : block)
            energy += static_cast<double>(v) * v;
        // Silence (the DAW stopped) teaches nothing and would only age the key.
        if (energy / static_cast<double>(block.size()) < 1.0e-7)
            continue;
        rk::HostPosition none;
        analyzer.process(block.data(), static_cast<int>(block.size()), none, energy, 1, true);
        audibleSeconds += static_cast<double>(block.size()) / preparedRate;
        heard = static_cast<float>(std::min(1.0, audibleSeconds / 30.0));

        if (juce::Time::getMillisecondCounter() - lastSummary > 2000 && audibleSeconds > 6.0)
        {
            lastSummary = juce::Time::getMillisecondCounter();
            const auto s = analyzer.computeSummary();
            const double conf = confidenceOf(s);
            if (s.valid && s.majorMinorKey >= 0 && conf >= 0.25)
            {
                link::SessionKey k;
                k.tonic = rk::keyTonic(s.majorMinorKey);
                k.minor = rk::keyIsMinor(s.majorMinorKey);
                k.name = s.displayName();
                k.camelot = rk::camelotCode(s.displayCamelotKey());
                k.confidence = conf * std::min(1.0, audibleSeconds / 30.0);
                k.source = link::keySources::listen;
                const juce::SpinLock::ScopedLockType sl(lock);
                current = k;
            }
        }
    }
}
} // namespace nuvocrate
