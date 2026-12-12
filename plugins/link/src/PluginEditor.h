#pragma once

#include <juce_audio_processors/juce_audio_processors.h>

#include "PluginProcessor.h"
#include "ui/Widgets.h"

namespace nuvocrate
{
class LinkEditor : public juce::AudioProcessorEditor, private juce::Timer
{
public:
    explicit LinkEditor(LinkProcessor& p);
    ~LinkEditor() override;
    void paint(juce::Graphics& g) override;
    void resized() override;

private:
    void timerCallback() override;
    void update(const std::function<void(LinkProcessor::Settings&)>& change);
    void pickManualKey();
    void setManualKey(int key);
    void typeManualKey();
    void setSync(double ms);
    void typeSync();
    void syncMenu();

    LinkProcessor& processor;
    NuvoCrateLookAndFeel lookAndFeel;
    juce::OwnedArray<juce::TextButton> keys;
    juce::TextButton *openApp = nullptr, *lock = nullptr, *aux = nullptr, *input = nullptr;
    Well status, tempo, position, keyWell;
    Well sync { true };
    Tray source { { "LISTEN", "TRACK NAME", "MANUAL" } };
    Tray role { { "SESSION", "OUTPUT ONLY" } };
    Tray output { { "MIX", "A", "B", "C", "D" } };
    juce::Rectangle<int> left, right, ringArea, meterArea, nowArea;
    LinkProcessor::Status st;
    juce::TooltipWindow tooltips { this, 600 };
};
} // namespace nuvocrate
