#pragma once

// The session: what tempo and key the app plays at, where they come from, and the settings that persist
// (NUVOCRATE_PLAN.md sections 2 and 5).
//
//   tempo  the DAW's (through the SESSION Link instance) when linked, else the app's own tempo box
//   key    the SESSION instance's key (LISTEN / TRACK NAME / MANUAL in the plugin) when linked and valid, else the
//          app's own key picker; a key pinned in the app overrides both
//
// The app's audio device plays the voices itself only when no DAW is linked, or when "monitor in app" is on;
// otherwise the sound goes through Link into the DAW. A message-thread timer moves the engine's target and installs
// finished renders.

#include <juce_audio_devices/juce_audio_devices.h>
#include <juce_audio_formats/juce_audio_formats.h>
#include <juce_events/juce_events.h>

#include "LibraryDatabase.h"
#include "LinkServer.h"
#include "PlaybackEngine.h"

namespace nuvocrate
{
struct Settings
{
    double bpm = 120.0;          // the app's own tempo (no DAW)
    int key = -1;                // the app's own key (no DAW), rk index
    int pinnedKey = -1;          // overrides the DAW's key while set
    bool syncTempo = true, followKey = true, monitorInApp = false;
    bool levelMatch = true;        // audition every sample at about the same loudness
    bool startAtFirstSound = true; // one-shots skip the silence before their first sound
    int quantise = static_cast<int>(Quantise::bar);
    double tempoRangeLow = 88.0;
    int layerBars = 4;
    int look = 1;                // the UI's look: 0 monochrome, 1 standard, 2 neon (theme::Look)
    int sourcesWidth = 236, inspectorWidth = 286; // BROWSE's side columns, as dragged
    juce::File dragFolder;       // where DRAG renders go (default: Documents/NuvoCrate/Renders)
    juce::String audioDeviceXml;
    juce::String lastFilter;     // JSON of the browser's Filter

    [[nodiscard]] juce::var toVar() const;
    static Settings fromVar(const juce::var& v);
};

// Decodes a library row into what the players need: measures its loudness (the level-match gain) and, with
// `startAtFirstSound`, cuts a one-shot's leading silence.
std::shared_ptr<const SourceAudio> loadSource(juce::AudioFormatManager& formats, const SampleRow& row, bool startAtFirstSound = true);

class Session : private juce::Timer, public juce::AudioIODeviceCallback
{
public:
    Session(LibraryDatabase& db, PlaybackEngine& engine, LinkServer& link);
    ~Session() override;

    static juce::File settingsFile();
    void loadSettings();
    void saveSettings() const;
    Settings& settings() { return current; }
    void settingsChanged(); // after editing settings(): pushes them to the engine and saves

    struct State
    {
        bool linked = false, playing = false;
        double bpm = 120.0;
        int key = -1;              // effective session key, rk index (-1: none)
        juce::String keyName, camelot, keySource; // "listen", "track", "manual", "app", "pinned"
        double keyConfidence = 0.0;
        juce::String host, track;
        double beat = 0.0;
        int numerator = 4;
        juce::int64 underruns = 0;
        bool nonRealtime = false;
    };
    [[nodiscard]] State state() const { return snapshot; }

    std::function<void()> onStateChanged; // message thread

    // ---- Audio device (the app's own output) ----
    void audioDeviceIOCallbackWithContext(const float* const* in, int numIn, float* const* out, int numOut, int numSamples,
                                          const juce::AudioIODeviceCallbackContext&) override;
    void audioDeviceAboutToStart(juce::AudioIODevice* device) override;
    void audioDeviceStopped() override {}

    void update(); // the timer's work; tests call it directly

private:
    void timerCallback() override { update(); }

    LibraryDatabase& db;
    PlaybackEngine& engine;
    LinkServer& link;
    Settings current;
    State snapshot;

    std::atomic<double> deviceRate { 48000.0 };
    std::atomic<bool> deviceDrives { true }, deviceAudible { true };
    std::atomic<double> appBpm { 120.0 };
    SampleClock deviceClock;          // audio thread only
    std::int64_t deviceFrames = 0;    // audio thread only
    std::vector<float> deviceScratch;
};
} // namespace nuvocrate
