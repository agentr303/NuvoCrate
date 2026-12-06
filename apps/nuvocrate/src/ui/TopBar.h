#pragma once

// The top bar (NUVOCRATE_PLAN.md section 5, item 1): the wordmark, BROWSE | EDIT, and the DAW strip - link state,
// tempo, transport, the session key with its source - with SYNC, KEY and QUANT.

#include "../AppCore.h"
#include "Widgets.h"

namespace nuvocrate
{
class TopBar : public juce::Component, private juce::Timer
{
public:
    explicit TopBar(AppCore& core);
    std::function<void(int)> onView;      // 0 browse, 1 edit
    std::function<void()> onSettings;
    void setView(int v) { views.setSelected(v); }

    void paint(juce::Graphics& g) override;
    void resized() override;

private:
    void timerCallback() override;
    void showKeyMenu();
    void typeKey();

    AppCore& core;
    Tray views { { "BROWSE", "EDIT" } };
    Well linkWell, tempoWell { true }, transportWell, keyWell;
    juce::OwnedArray<juce::TextButton> keys;
    juce::TextButton *sync = nullptr, *follow = nullptr, *settings = nullptr;
    Tray quant { { "OFF", "BEAT", "BAR" }, 2 };
    struct Cap
    {
        juce::Component* c;
        juce::String text;
    };
    std::vector<Cap> captions;
};

// The key picker (24 keys on the Camelot order) as a popup menu; returns the rk key index, -1 for none, -2 cancelled.
void showKeyPicker(juce::Component& target, int current, bool allowNone, const juce::String& noneText, std::function<void(int)> done);
} // namespace nuvocrate
