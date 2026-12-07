#pragma once

// The players (NUVOCRATE_PLAN.md section 5, "Preview" and "Edit view"): voice 0 is the browser's preview, voices 1-4
// are layers A-D.
//
// Each voice plays a sample rendered once, offline, at the session's tempo, key and sample rate
// (nuvo::analysis::renderForPlayback). It reads it by *beat position*, so it stays phase-locked to whatever drives the
// beats (the DAW's ppq through Link, or a free-running clock when the DAW is stopped or absent), at any output sample
// rate, and a tempo change keeps it in time while the new render is made in the background.
//
// Threads:
//   message thread  load / stop / settings / target (tempo, key, rate) / pumpRenders (installs finished renders)
//   render threads  render(): Link's render thread (one call per ring chunk) and the audio device's callback. They
//                   share one spin lock with the message thread's short edits; the device only try-locks, and plays
//                   silence for a block in the rare case it can't get it.
// Nothing is allocated or freed on a render thread: buffers are swapped and freed on the message thread.

#include <array>
#include <atomic>
#include <memory>
#include <mutex>
#include <vector>

#include <juce_audio_basics/juce_audio_basics.h>
#include <juce_core/juce_core.h>

#include <nuvo/analysis/PlaybackRender.h>

namespace nuvocrate
{
// A decoded sample and what the players need to know about it.
struct SourceAudio
{
    juce::AudioBuffer<float> audio;
    double rate = 44100.0;
    double bpm = 0.0;      // 0: a one-shot
    double beats = 0.0;
    double beatOne = 0.0;  // seconds
    int type = 0, kind = 0;
    int key = -1;          // rk key index
    juce::String camelot;
    double rootMidi = -1.0;
    int chord = -1;
    juce::String name;
    juce::int64 sampleId = 0;
    float levelGain = 1.0f;     // brings it to the audition loudness (applied while LEVEL MATCH is on)
    double headFraction = 0.0;  // the share of the file cut from its start (a one-shot starting at its first sound),
                                // so the position maps back onto the library's waveform
};

// A run of output frames with one transport state (the caller splits its block where the state changes).
struct ClockSegment
{
    bool hostPlaying = false;
    double beat = 0.0;          // at the first frame: the host's ppq when playing, the free clock's beat when not
    double beatsPerFrame = 0.0;
    double bpm = 120.0;
    int numerator = 4;
    double outputRate = 48000.0;
};

enum class Quantise { off = 0, beat = 1, bar = 2 };

// The app's own beat clock for one output while the DAW is stopped (or no DAW is linked). The wall clock only places
// it once; from then on it counts samples, so blocks join up exactly however late each audio callback runs (placing
// every block by the wall clock jumped the position a little at every block: an audible crackle). It re-anchors to
// the wall clock when the frames stop following on (a stall, a new stream), the rate changes, or it is reset.
struct SampleClock
{
    double beatAt(std::int64_t frame, double rate, double bpm, double wallBeat)
    {
        if (valid && frame == nextFrame && rate == anchorRate)
        {
            const double b = anchorBeat + static_cast<double>(frame - anchorFrame) * anchorBpm / 60.0 / rate;
            if (bpm != anchorBpm) // a tempo change: carry on from here at the new tempo
            {
                anchorFrame = frame;
                anchorBeat = b;
                anchorBpm = bpm;
            }
            return b;
        }
        valid = true;
        anchorFrame = frame;
        anchorBeat = wallBeat;
        anchorBpm = bpm;
        anchorRate = rate;
        return wallBeat;
    }
    void advance(std::int64_t frame, int frames) { nextFrame = frame + frames; } // the block at `frame` was rendered
    void reset() { valid = false; }

private:
    bool valid = false;
    std::int64_t anchorFrame = 0, nextFrame = 0;
    double anchorBeat = 0.0, anchorBpm = 120.0, anchorRate = 0.0;
};

class PlaybackEngine
{
public:
    static constexpr int numVoices = 5; // 0 preview, 1..4 layers A..D

    struct VoiceSettings
    {
        float gain = 1.0f;     // linear
        float pan = 0.0f;      // -1..1
        int transpose = 0;     // semitones on top of the key match
        bool reverse = false;
        bool loop = true;      // loops: LOOP / ONCE
        bool muted = false, solo = false;
        juce::uint16 sliceMutes = 0; // layers: 16 steps over the loop, a set bit mutes one
        float fadeMs = 2.0f;
        bool resampleDrums = false;  // drums: pitch follows tempo instead of stretching
    };

    struct Target
    {
        double bpm = 120.0;
        int sessionKey = -1;
        bool syncTempo = true, followKey = true;
        double rate = 48000.0;
    };

    PlaybackEngine();
    ~PlaybackEngine();

    // ---- Message thread ----
    void load(int voice, std::shared_ptr<const SourceAudio> source, bool start = true);
    void start(int voice);
    void stop(int voice);
    void stopAll();
    [[nodiscard]] std::shared_ptr<const SourceAudio> source(int voice) const;
    void setSettings(int voice, const VoiceSettings& s);
    [[nodiscard]] VoiceSettings settings(int voice) const;
    void setTarget(const Target& t);
    [[nodiscard]] Target target() const;
    void setQuantise(Quantise q) { quantise.store(static_cast<int>(q)); }
    void setLayerLengthBeats(double beats) { layerBeats.store(beats); }
    // LEVEL MATCH: voices play at their source's levelGain. It applies to what you hear and to the layers' renders (the
    // mix you balanced by ear), not to the preview's DRAG, which keeps the file's own level.
    void setLevelMatch(bool on) { levelMatch.store(on); }
    [[nodiscard]] bool levelMatched() const { return levelMatch.load(); }
    void pumpRenders();               // installs finished renders (a message-thread timer calls it)
    bool waitForRenders(int timeoutMs); // tests: until every voice's render is current

    // The semitones a source is shifted by to fit `sessionKey` (0: already fits, or no key): what the preview shows.
    static int keyShiftFor(const SourceAudio& s, int sessionKey);
    // The tempo and transpose a voice is rendered at for the current target.
    [[nodiscard]] nuvo::analysis::PlaybackRequest requestFor(int voice) const;

    // Renders a voice's audio to a WAV (24-bit, at the target rate): one loop cycle, or the one-shot. For DRAG.
    bool renderVoiceToFile(int voice, const juce::File& file);
    // Renders the layers over `beats` at the target tempo: the mix, or one file per lane (stems).
    bool renderLayersToFiles(double beats, const juce::File& mixFile, std::array<juce::File, 4>* stems = nullptr);

    // UI: is the voice sounding, and where in its loop / sound (0..1).
    [[nodiscard]] bool isPlaying(int voice) const { return state[static_cast<std::size_t>(voice)].playing.load(); }
    [[nodiscard]] float position(int voice) const { return state[static_cast<std::size_t>(voice)].position.load(); }

    // ---- Render threads ----
    // Adds the voices into `out` (10 channels: mix L/R, then A..D L/R; already cleared by the caller). `drivesState`:
    // this call is the session clock (the session ring, or the device when no DAW is linked): it resolves pending
    // starts and follows the DAW's start / stop. Other outputs only read the voices' timing.
    void render(const ClockSegment& segment, float* const* out, int numFrames, bool drivesState, bool tryLockOnly);

    // The free-running beat clock (used while the DAW is stopped or absent): beat at a wall-clock time, so every
    // output (each Link ring, the device) agrees.
    double freeBeatAt(double wallMs, double bpm);

private:
    struct Voice
    {
        std::shared_ptr<const SourceAudio> source;
        std::unique_ptr<nuvo::analysis::Rendered> rendered;
        VoiceSettings settings;
        int generation = 0, renderedGeneration = -1;
        // render-thread state (under the lock)
        bool active = false, startPending = false, started = false, finished = false;
        bool hostDomain = false;
        double startBeat = 0.0;
        float sliceGain = 1.0f;
    };
    struct VoiceState
    {
        std::atomic<bool> playing { false };
        std::atomic<float> position { 0.0f };
    };
    struct Job
    {
        int voice, generation;
        std::unique_ptr<nuvo::analysis::Rendered> result;
    };

    void requestRender(int voice);
    void renderVoice(Voice& v, int index, const ClockSegment& seg, float* const* out, int numFrames, bool anySolo);
    void resolveStart(Voice& v, const ClockSegment& seg);

    mutable juce::SpinLock lock;
    std::array<Voice, numVoices> voices;
    std::array<VoiceState, numVoices> state;
    Target currentTarget;
    std::atomic<int> quantise { static_cast<int>(Quantise::bar) };
    std::atomic<double> layerBeats { 16.0 };
    std::atomic<bool> levelMatch { true };
    bool lastHostPlaying = false;

    juce::SpinLock freeLock;
    double freeAnchorWall = -1.0, freeAnchorBeat = 0.0, freeBpm = 120.0;

    juce::ThreadPool renderPool { juce::ThreadPoolOptions {}.withThreadName("NuvoCrate render").withNumberOfThreads(2) };
    std::mutex jobsMutex;
    std::vector<Job> finishedJobs;
    std::atomic<int> jobsInFlight { 0 };
};
} // namespace nuvocrate
