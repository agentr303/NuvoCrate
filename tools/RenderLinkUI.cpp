// Renders NuvoCrate Link's editor to PNGs, without a DAW (as Mode Match's tools/RenderUI.cpp does for its plugin):
//   nc_render_link_ui <folder>
// writes link-off.png (no app running) and link-session.png (linked to an in-process Link server, a manual key, a
// voice playing).

#include <juce_audio_processors/juce_audio_processors.h>

#include "PluginEditor.h"
#include "PluginProcessor.h"
#include "core/LinkServer.h"
#include "core/PlaybackEngine.h"

using namespace nuvocrate;

namespace
{
struct Head : juce::AudioPlayHead
{
    double ppq = 33.0;
    juce::Optional<PositionInfo> getPosition() const override
    {
        PositionInfo p;
        p.setIsPlaying(true);
        p.setBpm(124.0);
        p.setPpqPosition(ppq);
        p.setTimeSignature(TimeSignature { 4, 4 });
        return p;
    }
};

void pump(int ms) { juce::MessageManager::getInstance()->runDispatchLoopUntil(ms); }

void save(juce::Component& c, const juce::File& f)
{
    const auto image = c.createComponentSnapshot(c.getLocalBounds(), true, 2.0f);
    f.deleteFile();
    juce::FileOutputStream out(f);
    juce::PNGImageFormat().writeImageToStream(image, out);
}

void run(LinkProcessor& p, Head& head, int blocks)
{
    juce::AudioBuffer<float> b(10, 512);
    juce::MidiBuffer m;
    for (int i = 0; i < blocks; ++i)
    {
        b.clear();
        head.ppq += 512.0 / (48000.0 * 60.0 / 124.0);
        p.processBlock(b, m);
        pump(10);
    }
}
} // namespace

int main(int argc, char* argv[])
{
    juce::ScopedJuceInitialiser_GUI gui;
    const auto folder = juce::File::getCurrentWorkingDirectory().getChildFile(argc > 1 ? juce::String(argv[1]) : juce::String("."));
    folder.createDirectory();
    Head head;
    {
        LinkProcessor p;
        p.setPlayHead(&head);
        p.prepareToPlay(48000.0, 512);
        run(p, head, 4);
        std::unique_ptr<juce::AudioProcessorEditor> e(p.createEditor());
        pump(200);
        save(*e, folder.getChildFile("link-off.png"));
    }
    {
        PlaybackEngine engine;
        LinkServer server(engine);
        server.start();
        LinkProcessor p;
        p.setPlayHead(&head);
        p.prepareToPlay(48000.0, 512);
        auto s = p.settings();
        s.keySource = link::keySources::manual;
        s.manualKey = 9 + 12; // A minor
        p.setSettings(s);
        for (int i = 0; i < 100 && server.instances().empty(); ++i)
            pump(20);
        server.setNowPlaying({ "Bass_Rolling_124_Am", {}, {}, {}, {} });
        run(p, head, 30);
        std::unique_ptr<juce::AudioProcessorEditor> e(p.createEditor());
        pump(400);
        save(*e, folder.getChildFile("link-session.png"));
        // The KEY well open for typing (as after a click), with "F#m" typed.
        for (auto* child : e->getChildren())
            if (auto* w = dynamic_cast<Well*>(child); w != nullptr && w->getTooltip().startsWith("The session key") && w->onClick)
            {
                w->onClick();
                pump(50);
                for (auto* ed : w->getChildren())
                    if (auto* te = dynamic_cast<juce::TextEditor*>(ed))
                        te->setText("F#m", false);
                pump(100);
                save(*e, folder.getChildFile("link-typing.png"));
            }
        e.reset();
        // LOCK on: the key held.
        s = p.settings();
        s.locked = true;
        p.setSettings(s);
        run(p, head, 10);
        e.reset(p.createEditor());
        pump(200);
        save(*e, folder.getChildFile("link-locked.png"));
        e.reset();
        server.stop();
    }
    return 0;
}
