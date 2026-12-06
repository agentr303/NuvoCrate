#pragma once

#include "../AppCore.h"
#include "BrowseView.h"
#include "EditView.h"
#include "TopBar.h"

namespace nuvocrate
{
class MainComponent : public juce::Component, public juce::DragAndDropContainer, public juce::FileDragAndDropTarget
{
public:
    explicit MainComponent(AppCore& core);
    ~MainComponent() override;

    void setView(int v);
    void paint(juce::Graphics& g) override;
    void resized() override;
    bool keyPressed(const juce::KeyPress& k) override;

    // Folders dropped from Explorer are added to the library.
    bool isInterestedInFileDrag(const juce::StringArray& files) override;
    void filesDropped(const juce::StringArray& files, int, int) override;

    BrowseView& browseView() { return browse; }
    EditView& editView() { return edit; }

private:
    AppCore& core;
    NuvoCrateLookAndFeel lookAndFeel;
    TopBar top;
    BrowseView browse;
    EditView edit;
    juce::TooltipWindow tooltips { this, 600 };
    int view = 0;
};
} // namespace nuvocrate
