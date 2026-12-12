#include "PlaybackEngine.h"

#include <array>

#include <cmath>

#include <juce_audio_formats/juce_audio_formats.h>

#include <nuvo/analysis/MusicalKey.h>
#include <nuvo/analysis/rk/KeyTypes.h>

namespace nuvocrate
{
using nuvo::analysis::PlaybackRequest;
using nuvo::analysis::Rendered;

namespace
{
// The players read the rendered audio between its samples (the host's beat rarely falls on one): a 16-tap
// Kaiser-windowed sinc, tabulated at 256 sub-sample positions. Linear interpolation dulled the top octave and, with a
// position that drifts, added audible error.
constexpr int interpTaps = 16, interpPhases = 256;
const std::array<std::array<float, interpTaps>, interpPhases + 1>& interpTable()
{
    static const auto table = [] {
        std::array<std::array<float, interpTaps>, interpPhases + 1> t {};
        const auto i0 = [](double x) {
            double sum = 1.0, term = 1.0;
            for (int k = 1; k < 40; ++k)
            {
                term *= (x / (2.0 * k)) * (x / (2.0 * k));
                sum += term;
            }
            return sum;
        };
        constexpr double beta = 8.0, cutoff = 0.46; // flat to ~20 kHz at 44.1 kHz
        for (int ph = 0; ph <= interpPhases; ++ph)
        {
            const double frac = static_cast<double>(ph) / interpPhases;
            double sum = 0.0;
            for (int k = 0; k < interpTaps; ++k)
            {
                const double d = (k - (interpTaps / 2 - 1)) - frac; // tap k sits at offset k-7 from the left sample
                const double x = 2.0 * cutoff * d;
                const double sinc = std::abs(x) < 1e-12 ? 1.0 : std::sin(juce::MathConstants<double>::pi * x) / (juce::MathConstants<double>::pi * x);
                const double r = d / (interpTaps / 2.0);
                const double w = std::abs(r) >= 1.0 ? 0.0 : i0(beta * std::sqrt(1.0 - r * r)) / i0(beta);
                t[static_cast<std::size_t>(ph)][static_cast<std::size_t>(k)] = static_cast<float>(2.0 * cutoff * sinc * w);
                sum += t[static_cast<std::size_t>(ph)][static_cast<std::size_t>(k)];
            }
            for (auto& v : t[static_cast<std::size_t>(ph)]) // unity gain at DC for every position
                v = static_cast<float>(v / sum);
        }
        return t;
    }();
    return table;
}

inline void readInterpolated(const float* l, const float* r, int len, double idx, bool circular, float& outL, float& outR)
{
    const auto& table = interpTable();
    const int i0 = static_cast<int>(std::floor(idx));
    const double pos = (idx - i0) * interpPhases;
    const int ph = static_cast<int>(pos);
    const float f = static_cast<float>(pos - ph);
    const auto& ka = table[static_cast<std::size_t>(ph)];
    const auto& kb = table[static_cast<std::size_t>(std::min(ph + 1, interpPhases))];
    float accL = 0.0f, accR = 0.0f;
    const int first = i0 - (interpTaps / 2 - 1);
    for (int k = 0; k < interpTaps; ++k)
    {
        int at = first + k;
        if (circular)
            at = ((at % len) + len) % len;
        else if (at < 0 || at >= len)
            continue;
        const float w = ka[static_cast<std::size_t>(k)] + f * (kb[static_cast<std::size_t>(k)] - ka[static_cast<std::size_t>(k)]);
        accL += w * l[at];
        accR += w * r[at];
    }
    outL = accL;
    outR = accR;
}

double positiveMod(double x, double m) { return m > 0.0 ? x - m * std::floor(x / m) : 0.0; }

} // namespace

PlaybackEngine::PlaybackEngine() = default;

PlaybackEngine::~PlaybackEngine()
{
    renderPool.removeAllJobs(true, 5000);
}

// ---- Key matching ----------------------------------------------------------------------------------------------------
int PlaybackEngine::keyShiftFor(const SourceAudio& s, int sessionKey)
{
    if (sessionKey < 0 || s.kind == 1) // no session key, or drums
        return 0;
    const auto session = rk::toMusicalKey(sessionKey);
    if (s.key >= 0)
    {
        // A keyed sample goes to the session's key or its relative (the same Camelot number), never to a neighbour on
        // the wheel, even when that is the larger shift: its own mode is kept, so a minor sample goes to the session's
        // minor (its relative minor when the session is major) and a major one to its major. The key read from the
        // Camelot code, so a mode (D Dorian, shown as 8B) moves as the major/minor with its notes.
        auto track = nevo::audio::MusicalKey::parse(s.camelot);
        if (! track.isValid())
            track = rk::toMusicalKey(s.key);
        if (track.camelotNumber() == session.camelotNumber())
            return 0;
        const int target = track.minor == session.minor ? session.tonic : session.minor ? session.tonic + 3 : session.tonic - 3;
        return nevo::audio::MusicalKey::nearest(target - track.tonic);
    }
    const int root = s.chord >= 0 ? rk::chordRoot(s.chord) : s.rootMidi >= 0.0 ? static_cast<int>(std::lround(s.rootMidi)) % 12 : -1;
    if (root < 0)
        return 0;
    const auto scale = rk::modeIntervals(session.minor ? rk::Mode::aeolian : rk::Mode::ionian);
    const auto inScale = [&](int pc) {
        for (int iv : scale)
            if ((session.tonic + iv) % 12 == ((pc % 12) + 12) % 12)
                return true;
        return false;
    };
    if (inScale(root))
        return 0;
    for (int shift : { -1, 1, -2, 2 })
        if (inScale(root + shift))
            return shift;
    return 0;
}

PlaybackRequest PlaybackEngine::requestFor(int voice) const
{
    const juce::SpinLock::ScopedLockType sl(lock);
    PlaybackRequest r;
    const auto& v = voices[static_cast<std::size_t>(voice)];
    if (v.source == nullptr)
        return r;
    const auto& s = *v.source;
    r.sourceRate = s.rate;
    r.targetRate = currentTarget.rate;
    r.reverse = v.settings.reverse;
    if (s.bpm > 0.0 && s.beats > 0.0)
    {
        r.sourceBpm = s.bpm;
        r.sourceBeats = s.beats;
        r.beatOneSeconds = 0.0; // a loop plays from its first sample, on the DAW's bar (libraries analysed before kept an offset)
        r.targetBpm = currentTarget.syncTempo ? currentTarget.bpm : s.bpm;
        r.stretchDrums = ! (v.settings.resampleDrums && s.kind == 1);
    }
    r.semitones = v.settings.transpose + (currentTarget.followKey ? keyShiftFor(s, currentTarget.sessionKey) : 0);
    return r;
}

// ---- Message thread --------------------------------------------------------------------------------------------------
void PlaybackEngine::load(int voice, std::shared_ptr<const SourceAudio> source, bool startNow)
{
    jassert(voice >= 0 && voice < numVoices);
    std::unique_ptr<Rendered> old;
    {
        const juce::SpinLock::ScopedLockType sl(lock);
        auto& v = voices[static_cast<std::size_t>(voice)];
        v.source = std::move(source);
        old = std::move(v.rendered);
        ++v.generation;
        v.active = false;
        v.startPending = false;
        v.started = v.finished = false;
    }
    state[static_cast<std::size_t>(voice)].playing = false;
    old.reset();
    requestRender(voice);
    if (startNow)
        start(voice);
}

void PlaybackEngine::start(int voice)
{
    const juce::SpinLock::ScopedLockType sl(lock);
    auto& v = voices[static_cast<std::size_t>(voice)];
    if (v.source == nullptr)
        return;
    v.active = true;
    v.startPending = true;
    v.started = v.finished = false;
}

void PlaybackEngine::stop(int voice)
{
    {
        const juce::SpinLock::ScopedLockType sl(lock);
        auto& v = voices[static_cast<std::size_t>(voice)];
        v.active = false;
        v.startPending = false;
    }
    state[static_cast<std::size_t>(voice)].playing = false;
}

void PlaybackEngine::stopAll()
{
    for (int i = 0; i < numVoices; ++i)
        stop(i);
}

std::shared_ptr<const SourceAudio> PlaybackEngine::source(int voice) const
{
    const juce::SpinLock::ScopedLockType sl(lock);
    return voices[static_cast<std::size_t>(voice)].source;
}

void PlaybackEngine::setSettings(int voice, const VoiceSettings& s)
{
    bool rerender = false;
    {
        const juce::SpinLock::ScopedLockType sl(lock);
        auto& v = voices[static_cast<std::size_t>(voice)];
        rerender = v.settings.transpose != s.transpose || v.settings.reverse != s.reverse || v.settings.resampleDrums != s.resampleDrums;
        v.settings = s;
        if (rerender)
            ++v.generation;
    }
    if (rerender)
        requestRender(voice);
}

PlaybackEngine::VoiceSettings PlaybackEngine::settings(int voice) const
{
    const juce::SpinLock::ScopedLockType sl(lock);
    return voices[static_cast<std::size_t>(voice)].settings;
}

void PlaybackEngine::setTarget(const Target& t)
{
    std::array<bool, numVoices> rerender {};
    {
        const juce::SpinLock::ScopedLockType sl(lock);
        const auto before = currentTarget;
        currentTarget = t;
        for (int i = 0; i < numVoices; ++i)
        {
            auto& v = voices[static_cast<std::size_t>(i)];
            if (v.source == nullptr)
                continue;
            const bool loop = v.source->bpm > 0.0;
            const bool tempoMoved = loop && t.syncTempo && std::abs(t.bpm - before.bpm) > 0.005;
            const bool keyMoved = t.followKey != before.followKey || t.sessionKey != before.sessionKey;
            const bool other = t.syncTempo != before.syncTempo || std::abs(t.rate - before.rate) > 0.5;
            if (tempoMoved || keyMoved || other)
            {
                ++v.generation;
                rerender[static_cast<std::size_t>(i)] = true;
            }
        }
    }
    for (int i = 0; i < numVoices; ++i)
        if (rerender[static_cast<std::size_t>(i)])
            requestRender(i);
}

PlaybackEngine::Target PlaybackEngine::target() const
{
    const juce::SpinLock::ScopedLockType sl(lock);
    return currentTarget;
}

void PlaybackEngine::requestRender(int voice)
{
    std::shared_ptr<const SourceAudio> src;
    int generation = 0;
    {
        const juce::SpinLock::ScopedLockType sl(lock);
        src = voices[static_cast<std::size_t>(voice)].source;
        generation = voices[static_cast<std::size_t>(voice)].generation;
    }
    if (src == nullptr)
        return;
    const auto request = requestFor(voice);
    ++jobsInFlight;
    renderPool.addJob([this, src, request, voice, generation] {
        auto result = nuvo::analysis::renderForPlayback(src->audio, request);
        {
            std::scoped_lock l(jobsMutex);
            finishedJobs.push_back({ voice, generation, std::move(result) });
        }
        --jobsInFlight;
    });
}

void PlaybackEngine::pumpRenders()
{
    std::vector<Job> jobs;
    {
        std::scoped_lock l(jobsMutex);
        jobs.swap(finishedJobs);
    }
    std::vector<std::unique_ptr<Rendered>> trash;
    for (auto& job : jobs)
    {
        const juce::SpinLock::ScopedLockType sl(lock);
        auto& v = voices[static_cast<std::size_t>(job.voice)];
        if (job.generation != v.generation)
            continue; // superseded (a newer tempo, key or sample)
        trash.push_back(std::move(v.rendered));
        v.rendered = std::move(job.result);
        v.renderedGeneration = job.generation;
    }
    trash.clear(); // freed here, outside the lock, on the message thread
}

bool PlaybackEngine::waitForRenders(int timeoutMs)
{
    const auto until = juce::Time::getMillisecondCounter() + static_cast<juce::uint32>(timeoutMs);
    while (juce::Time::getMillisecondCounter() < until)
    {
        pumpRenders();
        bool current = jobsInFlight.load() == 0;
        {
            const juce::SpinLock::ScopedLockType sl(lock);
            for (const auto& v : voices)
                if (v.source != nullptr && v.renderedGeneration != v.generation)
                    current = false;
        }
        if (current)
            return true;
        juce::Thread::sleep(5);
    }
    return false;
}

// ---- Free clock ------------------------------------------------------------------------------------------------------
double PlaybackEngine::freeBeatAt(double wallMs, double bpm)
{
    const juce::SpinLock::ScopedLockType sl(freeLock);
    if (freeAnchorWall < 0.0)
    {
        freeAnchorWall = wallMs;
        freeAnchorBeat = 0.0;
        freeBpm = bpm;
    }
    if (std::abs(bpm - freeBpm) > 1.0e-9 && wallMs >= freeAnchorWall)
    {
        // Re-anchor at the tempo change so the beat count is continuous.
        freeAnchorBeat += (wallMs - freeAnchorWall) * freeBpm / 60000.0;
        freeAnchorWall = wallMs;
        freeBpm = bpm;
    }
    return freeAnchorBeat + (wallMs - freeAnchorWall) * freeBpm / 60000.0;
}

// ---- Render ----------------------------------------------------------------------------------------------------------
void PlaybackEngine::resolveStart(Voice& v, const ClockSegment& seg)
{
    v.startPending = false;
    v.started = v.finished = false;
    v.hostDomain = seg.hostPlaying;
    double b = seg.beat;
    if (seg.hostPlaying)
    {
        const auto q = static_cast<Quantise>(quantise.load());
        const double lead = 1.0e-6;
        if (q == Quantise::beat)
            b = std::ceil(seg.beat - lead);
        else if (q == Quantise::bar)
            b = std::ceil((seg.beat - lead) / seg.numerator) * seg.numerator;
    }
    v.startBeat = b;
}

void PlaybackEngine::render(const ClockSegment& seg, float* const* out, int numFrames, bool drivesState, bool tryLockOnly)
{
    const juce::SpinLock::ScopedTryLockType tryLock(lock);
    std::optional<juce::SpinLock::ScopedLockType> fullLock;
    if (! tryLock.isLocked())
    {
        if (tryLockOnly)
            return;
        fullLock.emplace(lock);
    }

    if (drivesState)
    {
        // The DAW started or stopped: loops restart at the bar it started on, or carry on in free time.
        if (seg.hostPlaying != lastHostPlaying)
        {
            for (auto& v : voices)
            {
                if (! v.active || v.startPending)
                    continue;
                if (seg.hostPlaying)
                {
                    v.hostDomain = true;
                    v.started = false;
                    v.finished = false;
                    v.startBeat = std::floor(seg.beat / seg.numerator + 1.0e-6) * seg.numerator;
                }
                else
                {
                    const double phase = seg.beat; // the free clock's beat now
                    double played = 0.0;
                    if (v.rendered != nullptr && v.rendered->loop && v.rendered->beats > 0.0)
                        played = positiveMod(phase - v.startBeat, v.rendered->beats);
                    v.hostDomain = false;
                    v.startBeat = phase - played;
                }
            }
            lastHostPlaying = seg.hostPlaying;
        }
        for (auto& v : voices)
            if (v.active && v.startPending && v.rendered != nullptr && v.renderedGeneration == v.generation)
                resolveStart(v, seg);
    }

    bool anySolo = false;
    for (int i = 1; i < numVoices; ++i)
        anySolo = anySolo || (voices[static_cast<std::size_t>(i)].active && voices[static_cast<std::size_t>(i)].settings.solo);
    for (int i = 0; i < numVoices; ++i)
        renderVoice(voices[static_cast<std::size_t>(i)], i, seg, out, numFrames, anySolo);
}

void PlaybackEngine::renderVoice(Voice& v, int index, const ClockSegment& seg, float* const* out, int numFrames, bool anySolo)
{
    auto& st = state[static_cast<std::size_t>(index)];
    if (! v.active || v.startPending || v.rendered == nullptr || v.finished || v.hostDomain != seg.hostPlaying)
    {
        if (! v.active || v.finished)
            st.playing.store(false, std::memory_order_relaxed);
        return;
    }
    const auto& r = *v.rendered;
    const int len = r.audio.getNumSamples();
    if (len < 2)
        return;
    const float* srcL = r.audio.getReadPointer(0);
    const float* srcR = r.audio.getReadPointer(1);

    const bool isLayer = index > 0;
    const bool silenced = isLayer && (v.settings.muted || (anySolo && ! v.settings.solo));
    const float panL = std::cos((v.settings.pan + 1.0f) * juce::MathConstants<float>::pi * 0.25f) * juce::MathConstants<float>::sqrt2;
    const float panR = std::sin((v.settings.pan + 1.0f) * juce::MathConstants<float>::pi * 0.25f) * juce::MathConstants<float>::sqrt2;
    const float gain = silenced ? 0.0f : v.settings.gain * (levelMatch.load(std::memory_order_relaxed) ? v.source->levelGain : 1.0f);
    const float smooth = 1.0f - std::exp(-1.0f / (static_cast<float>(seg.outputRate) * juce::jmax(0.5f, v.settings.fadeMs) * 0.001f));

    const bool loop = r.loop && v.settings.loop;
    const double beats = r.beats;
    const double oneShotRate = r.rate * 60.0 / juce::jmax(1.0, seg.bpm); // samples per beat for a one-shot at this tempo
    float* mixL = out[0];
    float* mixR = out[1];
    float* auxL = isLayer ? out[2 * index] : nullptr;
    float* auxR = isLayer ? out[2 * index + 1] : nullptr;
    float lastPos = st.position.load(std::memory_order_relaxed);
    bool sounding = false;

    for (int i = 0; i < numFrames; ++i)
    {
        const double beat = seg.beat + i * seg.beatsPerFrame;
        double phase = beat - v.startBeat;
        if (phase < 0.0)
        {
            if (! (loop && v.started))
                continue;
        }
        double idx = 0.0;
        if (r.loop)
        {
            if (! loop && phase >= beats)
            {
                v.finished = true;
                break;
            }
            v.started = true;
            const double p = positiveMod(phase, beats);
            // The render holds exactly one cycle in `len` samples (rounded from beats x samples per beat), so the
            // position is mapped onto `len`: no jump at the wrap.
            idx = p / beats * len;
            lastPos = static_cast<float>(p / beats);
            // Layers: 16 slice steps over the loop.
            float sliceTarget = 1.0f;
            if (isLayer && v.settings.sliceMutes != 0)
            {
                const int step = juce::jlimit(0, 15, static_cast<int>(p / beats * 16.0));
                sliceTarget = (v.settings.sliceMutes >> step) & 1 ? 0.0f : 1.0f;
            }
            v.sliceGain += (sliceTarget - v.sliceGain) * smooth;
        }
        else
        {
            v.started = true;
            idx = phase * oneShotRate;
            if (idx >= len - 1)
            {
                v.finished = true;
                break;
            }
            const double head = v.source->headFraction;
            lastPos = static_cast<float>(head + (1.0 - head) * idx / len);
            v.sliceGain = 1.0f;
        }
        const float g = gain * v.sliceGain;
        float sl, sr;
        readInterpolated(srcL, srcR, len, idx, r.loop, sl, sr);
        const float l = sl * g * panL;
        const float rr = sr * g * panR;
        mixL[i] += l;
        mixR[i] += rr;
        if (auxL != nullptr)
        {
            auxL[i] += l;
            auxR[i] += rr;
        }
        sounding = true;
    }
    st.position.store(lastPos, std::memory_order_relaxed);
    st.playing.store(sounding || (v.started && ! v.finished), std::memory_order_relaxed);
}

// ---- Rendering to files (DRAG) ---------------------------------------------------------------------------------------
namespace
{
bool writeWav(const juce::File& file, const juce::AudioBuffer<float>& audio, double rate)
{
    file.getParentDirectory().createDirectory();
    file.deleteFile();
    std::unique_ptr<juce::OutputStream> stream(file.createOutputStream());
    if (stream == nullptr)
        return false;
    juce::WavAudioFormat wav;
    auto writer = wav.createWriterFor(stream, juce::AudioFormatWriterOptions {}.withSampleRate(rate).withNumChannels(2).withBitsPerSample(24));
    return writer != nullptr && writer->writeFromAudioSampleBuffer(audio, 0, audio.getNumSamples());
}
} // namespace

bool PlaybackEngine::renderVoiceToFile(int voice, const juce::File& file)
{
    const auto src = source(voice);
    if (src == nullptr)
        return false;
    const auto request = requestFor(voice);
    const auto rendered = nuvo::analysis::renderForPlayback(src->audio, request);
    auto audio = rendered->audio;
    const auto s = settings(voice);
    audio.applyGain(s.gain);
    return writeWav(file, audio, rendered->rate);
}

bool PlaybackEngine::renderLayersToFiles(double beats, const juce::File& mixFile, std::array<juce::File, 4>* stems)
{
    const auto t = target();
    const int length = static_cast<int>(std::lround(beats * 60.0 / t.bpm * t.rate));
    if (length <= 0)
        return false;
    juce::AudioBuffer<float> mix(2, length);
    mix.clear();
    bool anySolo = false;
    for (int i = 1; i < numVoices; ++i)
        anySolo = anySolo || (source(i) != nullptr && settings(i).solo);
    bool ok = true;
    for (int layer = 1; layer < numVoices; ++layer)
    {
        const auto src = source(layer);
        if (src == nullptr)
            continue;
        auto s = settings(layer);
        if (levelMatch.load())
            s.gain *= src->levelGain;
        const auto rendered = nuvo::analysis::renderForPlayback(src->audio, requestFor(layer));
        juce::AudioBuffer<float> lane(2, length);
        lane.clear();
        const int len = rendered->audio.getNumSamples();
        const bool silenced = s.muted || (anySolo && ! s.solo);
        const float panL = std::cos((s.pan + 1.0f) * juce::MathConstants<float>::pi * 0.25f) * juce::MathConstants<float>::sqrt2;
        const float panR = std::sin((s.pan + 1.0f) * juce::MathConstants<float>::pi * 0.25f) * juce::MathConstants<float>::sqrt2;
        for (int i = 0; i < length && len > 0; ++i)
        {
            int idx = i;
            if (rendered->loop)
            {
                idx = i % len;
                const int step = juce::jlimit(0, 15, static_cast<int>(16.0 * idx / len));
                if ((s.sliceMutes >> step) & 1)
                    continue;
            }
            else if (i >= len)
                break;
            lane.setSample(0, i, rendered->audio.getSample(0, idx) * s.gain * panL);
            lane.setSample(1, i, rendered->audio.getSample(1, idx) * s.gain * panR);
        }
        if (stems != nullptr)
            ok = writeWav((*stems)[static_cast<std::size_t>(layer - 1)], lane, t.rate) && ok;
        if (! silenced)
            for (int c = 0; c < 2; ++c)
                mix.addFrom(c, 0, lane, c, 0, length);
    }
    return writeWav(mixFile, mix, t.rate) && ok;
}
} // namespace nuvocrate
