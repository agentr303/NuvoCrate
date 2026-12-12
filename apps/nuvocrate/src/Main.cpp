// NuvoCrate: a library for your own samples, played in time and in key with your DAW through NuvoCrate Link.
//
//   NuvoCrate                     the app
//   NuvoCrate --snapshot out.png  [--edit | --tree] [--select <name start>]  renders the window, with a generated demo
//                                 library, to a PNG and quits
//                                 (--tree: a folder three levels down chosen, the sources tree open, wider side columns;
//                                 --select: the sample shown in the inspector, "Keys_Warm" unless given;
//                                 --look mono|standard|neon: the look, standard unless given)
//                                 (for checking the UI without a screen; uses a temporary data folder and no audio device)

#include <juce_audio_formats/juce_audio_formats.h>

#include <nuvocrate/LinkProtocol.h>

#include "AppCore.h"
#include "ui/MainComponent.h"

#if JUCE_WINDOWS
 #ifndef NOMINMAX
  #define NOMINMAX
 #endif
 #include <windows.h>
 #include <timeapi.h>
 #pragma comment(lib, "winmm.lib")
#endif

namespace nuvocrate
{
namespace
{
juce::File dataFolder() { return link::appDataFolder(); }

// A small library of generated sounds (snapshot mode only): drum loops, tonal loops and one-shots.
void writeDemoLibrary(const juce::File& root, bool deep = false)
{
    const double rate = 44100.0;
    const auto write = [&](const juce::String& rel, juce::AudioBuffer<float> audio) {
        const auto f = root.getChildFile(rel);
        f.getParentDirectory().createDirectory();
        std::unique_ptr<juce::OutputStream> stream(f.createOutputStream());
        juce::WavAudioFormat wav;
        if (auto w = wav.createWriterFor(stream, juce::AudioFormatWriterOptions {}.withSampleRate(rate).withNumChannels(2).withBitsPerSample(16)))
            w->writeFromAudioSampleBuffer(audio, 0, audio.getNumSamples());
    };
    juce::Random rnd(7);
    const auto drums = [&](double bpm, int bars, int seed) {
        const int spb = static_cast<int>(rate * 60.0 / bpm);
        juce::AudioBuffer<float> b(2, spb * 4 * bars);
        b.clear();
        juce::Random r(seed);
        for (int beat = 0; beat < 4 * bars; ++beat)
        {
            for (int i = 0; i < 6000 && beat * spb + i < b.getNumSamples(); ++i)
            {
                const float kick = std::sin(2.0f * 3.14159f * (55.0f + 90.0f * std::exp(-i / 600.0f)) * i / static_cast<float>(rate)) * std::exp(-i / 2500.0f);
                for (int c = 0; c < 2; ++c)
                    b.addSample(c, beat * spb + i, 0.8f * kick);
            }
            const int hat = beat * spb + spb / 2;
            for (int i = 0; i < 1500 && hat + i < b.getNumSamples(); ++i)
                for (int c = 0; c < 2; ++c)
                    b.addSample(c, hat + i, 0.25f * (r.nextFloat() * 2 - 1) * std::exp(-i / 300.0f));
            if (beat % 2 == 1)
                for (int i = 0; i < 5000 && beat * spb + i < b.getNumSamples(); ++i)
                    for (int c = 0; c < 2; ++c)
                        b.addSample(c, beat * spb + i, 0.45f * (r.nextFloat() * 2 - 1) * std::exp(-i / 1200.0f));
        }
        return b;
    };
    const auto chords = [&](int tonic, bool minor, double bpm, int bars) {
        const int spb = static_cast<int>(rate * 60.0 / bpm);
        juce::AudioBuffer<float> b(2, spb * 4 * bars);
        b.clear();
        const int third = minor ? 3 : 4;
        const int prog[][3] = { { 0, third, 7 }, { 5, minor ? 8 : 9, 12 }, { 7, 11, 14 }, { 0, third, 7 } };
        for (int bar = 0; bar < bars; ++bar)
            for (int n : prog[bar % 4])
            {
                const double hz = 440.0 * std::pow(2.0, (48 + tonic + n - 69) / 12.0);
                for (int i = 0; i < spb * 4; ++i)
                {
                    const int inBeat = i % spb;
                    const float v = 0.14f * static_cast<float>(std::sin(2.0 * 3.14159265 * hz * i / rate) + 0.3 * std::sin(4.0 * 3.14159265 * hz * i / rate))
                                    * std::min(1.0f, inBeat / 80.0f) * std::exp(-inBeat / static_cast<float>(spb * 0.35));
                    for (int c = 0; c < 2; ++c)
                        b.addSample(c, bar * spb * 4 + i, v);
                }
            }
        return b;
    };
    const auto shot = [&](double midi, double seconds) {
        juce::AudioBuffer<float> b(2, static_cast<int>(seconds * rate));
        const double hz = 440.0 * std::pow(2.0, (midi - 69.0) / 12.0);
        for (int i = 0; i < b.getNumSamples(); ++i)
        {
            const float v = 0.6f * static_cast<float>(std::sin(2.0 * 3.14159265 * hz * i / rate) + 0.25 * std::sin(6.0 * 3.14159265 * hz * i / rate))
                            * std::exp(-i / static_cast<float>(rate * seconds * 0.35));
            b.setSample(0, i, v);
            b.setSample(1, i, v);
        }
        return b;
    };
    write("Drums/Loops/Drums_Rolling_124bpm_2bars.wav", drums(124.0, 2, 1));
    write("Drums/Loops/Drums_Tight_128bpm.wav", drums(128.0, 1, 2));
    write("Drums/Loops/Breaks_Chopped_174bpm_4bars.wav", drums(174.0, 4, 3));
    write("Drums/Loops/Groove_Shuffle_122bpm_2bars.wav", drums(122.0, 2, 4));
    write("Keys/Keys_Warm_Am_120bpm_4bars.wav", chords(9, true, 120.0, 4));
    write("Keys/Pad_Lush_Fmaj_124bpm_4bars.wav", chords(5, false, 124.0, 4));
    write("Keys/Stabs_Dark_Dm_126bpm_2bars.wav", chords(2, true, 126.0, 2));
    write("Keys/Keys_Bright_Eb_128bpm_2bars.wav", chords(3, false, 128.0, 2));
    write("Bass/Bass_Sub_E1.wav", shot(28.0, 1.2));
    write("Bass/Bass_Reese_F1.wav", shot(29.0, 1.0));
    write("Bass/Bass_Pluck_A1.wav", shot(33.0, 0.5));
    write("Synth/Lead_Pluck_E3.wav", shot(52.0, 0.4));
    write("Synth/Lead_Glass_G4.wav", shot(67.0, 0.6));
    {
        auto power = shot(45.0, 0.8); // A2 + D3: a fourth, named for its upper note
        const auto upper = shot(50.0, 0.8);
        for (int c = 0; c < 2; ++c)
            power.addFrom(c, 0, upper, c, 0, power.getNumSamples());
        power.applyGain(0.5f);
        write("Synth/Stab_Power_D.wav", power);
    }
    {
        juce::AudioBuffer<float> kick(2, static_cast<int>(0.6 * rate)); // G1 40 cents flat, named F#: a semitone off
        double phase = 0.0;
        for (int i = 0; i < kick.getNumSamples(); ++i)
        {
            const double t = i / rate;
            phase += 2.0 * 3.14159265 * (440.0 * std::pow(2.0, (30.6 - 69.0) / 12.0) + 120.0 * std::exp(-t / 0.01)) / rate;
            const float v = 0.8f * static_cast<float>(std::sin(phase) * std::min(1.0, t / 0.001) * std::exp(-t * 3.0));
            kick.setSample(0, i, v);
            kick.setSample(1, i, v);
        }
        write("Drums/Kick_Deep_F#.wav", kick);
    }
    if (deep)
    {
        write("Drums/Loops/Live/Brushes/Brush_Groove_96bpm_2bars.wav", drums(96.0, 2, 31));
        write("Drums/Loops/Live/Brushes/Brush_Swing_104bpm_2bars.wav", drums(104.0, 2, 32));
        write("Drums/Loops/Live/Sticks/Sticks_Funk_100bpm_2bars.wav", drums(100.0, 2, 33));
        write("Drums/Loops/Electronic/Electro_Break_128bpm_2bars.wav", drums(128.0, 2, 34));
    }
}
} // namespace

class Application : public juce::JUCEApplication
{
public:
    const juce::String getApplicationName() override { return NC_PRODUCT_NAME; }
    const juce::String getApplicationVersion() override { return NC_VERSION_STRING; }
    bool moreThanOneInstanceAllowed() override { return false; }

    void initialise(const juce::String& commandLine) override
    {
        const auto args = juce::StringArray::fromTokens(commandLine, true);
        if (const int i = args.indexOf("--snapshot"); i >= 0 && i + 1 < args.size())
        {
            const int sel = args.indexOf("--select");
            const int lk = args.indexOf("--look");
            const auto lookName = lk >= 0 && lk + 1 < args.size() ? args[lk + 1].unquoted() : juce::String("standard");
            snapshot(juce::File::getCurrentWorkingDirectory().getChildFile(args[i + 1].unquoted()), args.contains("--edit"), args.contains("--tree"),
                     sel >= 0 && sel + 1 < args.size() ? args[sel + 1].unquoted() : juce::String("Keys_Warm"),
                     lookName == "mono" ? 0 : lookName == "neon" ? 2 : 1);
            quit();
            return;
        }
       #if JUCE_WINDOWS
        timeBeginPeriod(1); // Link's render thread wakes every millisecond
       #endif
        // OPEN APP in the plugin starts the app from here (on macOS, the .app bundle).
        link::appLocationFile().getParentDirectory().createDirectory();
       #if JUCE_MAC
        const auto self = juce::File::getSpecialLocation(juce::File::currentApplicationFile);
       #else
        const auto self = juce::File::getSpecialLocation(juce::File::currentExecutableFile);
       #endif
        link::appLocationFile().replaceWithText(self.getFullPathName());

        AppCore::Options o;
        o.dataFolder = dataFolder();
        core = std::make_unique<AppCore>(o);
        window = std::make_unique<Window>(*core);
    }

    void shutdown() override
    {
        window.reset();
        core.reset();
       #if JUCE_WINDOWS
        timeEndPeriod(1);
       #endif
    }

    void systemRequestedQuit() override { quit(); }
    void anotherInstanceStarted(const juce::String&) override
    {
        if (window != nullptr)
            window->toFront(true);
    }

private:
    class Window : public juce::DocumentWindow
    {
    public:
        explicit Window(AppCore& core) : DocumentWindow(NC_PRODUCT_NAME, theme::background, DocumentWindow::allButtons)
        {
            setUsingNativeTitleBar(true);
            setContentOwned(new MainComponent(core), true);
            setBackgroundColour(theme::background); // the saved look, applied as the content was made
            setResizable(true, false);
            setResizeLimits(1180, 720, 4000, 3000);
            centreWithSize(getWidth(), getHeight());
            setVisible(true);
        }
        void closeButtonPressed() override { JUCEApplication::getInstance()->systemRequestedQuit(); }
    };

    void snapshot(const juce::File& out, bool editView, bool tree, const juce::String& selected, int look)
    {
        juce::TemporaryFile temp("nuvocrate-snapshot");
        const auto folder = temp.getFile();
        const auto samples = folder.getChildFile("Samples");
        writeDemoLibrary(samples, tree);
        {
            AppCore::Options o;
            o.dataFolder = folder;
            o.openAudioDevice = false;
            o.listenForLink = false;
            o.loadSettings = false;
            AppCore c(o);
            c.scanner.addRoot(samples);
            c.scanner.waitUntilIdle(120000);
            c.session.settings().key = 9 + 12; // A minor
            c.session.settings().bpm = 124.0;
            c.session.settings().look = look;
            if (tree)
            {
                c.session.settings().sourcesWidth = 330;
                c.session.settings().inspectorWidth = 340;
            }
            c.session.settingsChanged();
            const auto coll = c.db.createCollection("Night set", theme::slotC.getARGB());
            Filter all;
            const auto rows = c.db.query(all);
            for (const auto& r : rows)
            {
                if (r.name.startsWith("Keys") || r.name.startsWith("Bass_Reese"))
                    c.db.addToCollection(coll, r.id);
                if (r.name.contains("Rolling"))
                {
                    c.db.setRating(r.id, 4);
                    c.db.setFavourite(r.id, true);
                    c.db.addTag(r.id, "Rolling");
                }
                if (r.name.contains("Warm"))
                    c.db.setRating(r.id, 5);
            }
            {
                MainComponent main(c);
                main.setSize(1440, 860);
                auto& b = main.browseView();
                b.filter = {};
                b.filter.limit = 1000;
                b.requery();
                for (const auto& r : c.db.rows(c.db.queryIds(b.filter)))
                {
                    if (r.name.startsWith(selected))
                    {
                        b.results.selectId(r.id);
                        b.selectionChanged(r, false);
                    }
                    if (r.name.startsWith("Drums_Rolling"))
                        c.toLayer(0, r);
                    if (r.name.startsWith("Keys_Warm"))
                        c.toLayer(1, r);
                    if (r.name.startsWith("Bass_Reese"))
                        c.toLayer(2, r);
                }
                if (tree)
                    if (const auto roots = c.db.roots(); ! roots.empty())
                    {
                        b.selectSource(Filter::Source::folder, roots[0].id, "Drums/Loops/Live");
                        b.sources.revealCurrent();
                        b.sources.refresh();
                    }
                c.session.update();
                main.setView(editView ? 1 : 0);
                // Let the loaders and timers run a little.
                for (int i = 0; i < 40; ++i)
                    juce::MessageManager::getInstance()->runDispatchLoopUntil(25);
                main.editView().refresh();
                const auto image = main.createComponentSnapshot(main.getLocalBounds(), true, 1.0f);
                out.deleteFile();
                juce::FileOutputStream stream(out);
                juce::PNGImageFormat png;
                png.writeImageToStream(image, stream);
            }
        }
        folder.deleteRecursively();
    }

    std::unique_ptr<AppCore> core;
    std::unique_ptr<Window> window;
};
} // namespace nuvocrate

START_JUCE_APPLICATION(nuvocrate::Application)
