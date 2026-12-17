#pragma once

// Everything the app runs, without its windows: the library, the scanner, the players, Link and the session, the
// audio device. The UI holds a reference to one of these.

#include <juce_audio_utils/juce_audio_utils.h>

#include "core/LibraryDatabase.h"
#include "core/LinkServer.h"
#include "core/PlaybackEngine.h"
#include "core/Scanner.h"
#include "core/Session.h"

namespace nuvocrate
{
class AppCore
{
public:
    struct Options
    {
        juce::File dataFolder;         // the database, settings and render cache
        bool openAudioDevice = true;
        bool listenForLink = true;
        bool loadSettings = true;
    };
    explicit AppCore(const Options& options);
    ~AppCore();

    LibraryDatabase db;
    PlaybackEngine engine;
    LinkServer link { engine };
    Session session { db, engine, link };
    Scanner scanner { db };
    juce::AudioDeviceManager devices;
    juce::AudioFormatManager formats;

    // ---- Players (message thread) ----
    // Decodes off the message thread, then plays. The preview is voice 0; layers A-D are voices 1-4.
    void preview(const SampleRow& row);
    void stopPreview();
    void togglePreview(const SampleRow& row);
    [[nodiscard]] juce::int64 previewId() const { return previewRow.id; }
    [[nodiscard]] const SampleRow& previewing() const { return previewRow; }
    void toLayer(int layer, const SampleRow& row); // layer 0..3
    void clearLayer(int layer);
    [[nodiscard]] const SampleRow& layer(int i) const { return layerRows[static_cast<std::size_t>(i)]; }
    void startLayers();
    void stopLayers();

    // ---- DRAG ----
    juce::File renderFolder();
    juce::File renderPreviewForDrag();             // the preview voice, processed, as a WAV
    juce::File renderLayersForDrag(bool stems, std::array<juce::File, 4>* stemFiles);
    void clearRenderCache();

    std::function<void()> onPlayersChanged; // a voice loaded or stopped

    // ---- Tag dictionary ----
    // The user's words, renames and removals (tag-dictionary.json in the data folder), laid over the built-in words.
    // Changing it re-tags the library from the names, in the background (no audio is read).
    [[nodiscard]] juce::File tagDictionaryFile() const { return options.dataFolder.getChildFile("tag-dictionary.json"); }
    // Reads the file (writing a starter one when there is none). Returns an error to show, or "" when it was read.
    juce::String reloadTagDictionary();
    // Across the library, and for what the names give from now on (the dictionary gets the rename).
    void renameTag(const juce::String& from, const juce::String& to);
    void deleteTag(const juce::String& tag);
    // Puts a tag in a group ("sound", "role", "feel", "genre", "other"), in the dictionary so it stays.
    void setTagGroup(const juce::String& tag, const juce::String& group);

private:
    void loadVoice(int voice, const SampleRow& row, bool start);
    void setTagRename(const juce::String& from, const juce::String& to); // "" removes the tag
    void saveTagOverrides();
    juce::var tagOverrides;
    void updateNowPlaying();

    Options options;
    SampleRow previewRow;
    std::array<SampleRow, 4> layerRows;
    std::array<int, PlaybackEngine::numVoices> requestIds {};
    juce::ThreadPool loader { juce::ThreadPoolOptions {}.withThreadName("NuvoCrate load").withNumberOfThreads(2) };
    std::shared_ptr<std::atomic<bool>> alive = std::make_shared<std::atomic<bool>>(true);
};
} // namespace nuvocrate
