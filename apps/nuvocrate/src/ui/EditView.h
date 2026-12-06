#pragma once

// EDIT (NUVOCRATE_PLAN.md section 5, "Edit view"): four lanes, A-D, in the slot colours. Each holds one sample at the
// session tempo and key, with 16 slice steps to mute, reverse, gain, pan and a semitone shift. DRAG ALL renders the
// mix; DRAG STEMS one WAV per lane. Through Link each lane also has its own output pair (A-D) for a second plugin
// instance set to that output.

#include "../AppCore.h"
#include "BrowseView.h"
#include "Widgets.h"

namespace nuvocrate
{
class LaneStrip : public juce::Component
{
public:
    LaneStrip(AppCore& core, int lane);
    void refresh();
    void tick();
    void paint(juce::Graphics& g) override;
    void resized() override;

private:
    void push();
    AppCore& core;
    const int lane;
    juce::int64 shownId = -1;
    WaveView wave;
    juce::OwnedArray<juce::TextButton> keys;
    juce::TextButton *mute = nullptr, *solo = nullptr, *rev = nullptr, *clear = nullptr;
    juce::Slider gain, pan;
    Well transpose { true };
    juce::uint16 sliceMutes = 0;
    int semis = 0;
};

class EditView : public juce::Component, private juce::Timer
{
public:
    explicit EditView(AppCore& core);
    void refresh();
    void paint(juce::Graphics& g) override;
    void resized() override;

private:
    void timerCallback() override;
    AppCore& core;
    Module header { "LAYERS" };
    juce::OwnedArray<juce::TextButton> keys;
    juce::TextButton *playAll = nullptr;
    Tray length { { "1", "2", "4", "8" }, 2 };
    DragHandle dragAll, dragStems;
    juce::OwnedArray<LaneStrip> lanes;
};
} // namespace nuvocrate
