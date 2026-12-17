#pragma once

// Settings: watched folders, the audio device, analysis, renders, Link, the library file.

#include "../AppCore.h"
#include "Widgets.h"

namespace nuvocrate
{
class SettingsPanel : public juce::Component, private juce::ListBoxModel, private juce::Timer
{
public:
    explicit SettingsPanel(AppCore& core);
    void paint(juce::Graphics& g) override;
    void resized() override;

    static void show(AppCore& core, juce::Component* parent);

private:
    int getNumRows() override { return static_cast<int>(roots.size()); }
    void paintListBoxItem(int row, juce::Graphics&, int w, int h, bool selected) override;
    void refresh();
    void timerCallback() override;
    [[nodiscard]] juce::String scanSummary() const;
    juce::Rectangle<int> scanStatusArea;
    bool wasScanning = false;

    AppCore& core;
    std::vector<Root> roots;
    juce::ListBox folderList;
    juce::OwnedArray<juce::TextButton> keys;
    juce::TextButton *addFolder = nullptr, *removeFolder = nullptr, *rescan = nullptr, *chooseDrag = nullptr, *clearCache = nullptr,
                     *exportJson = nullptr, *monitor = nullptr,
                     *levelMatch = nullptr, *firstSound = nullptr, *editTags = nullptr, *reloadTags = nullptr;
    juce::String tagStatus;
    Tray range { { "70-140", "80-160", "88-176", "100-200" }, 2 };
    Tray lookTray { { "MONO", "STANDARD", "NEON" } };
    juce::AudioDeviceSelectorComponent audio;
    std::unique_ptr<juce::FileChooser> chooser;
    juce::Rectangle<int> foldersArea, audioArea, analysisArea, renderArea, linkArea, previewArea, lookArea, tagsArea;
};
} // namespace nuvocrate
