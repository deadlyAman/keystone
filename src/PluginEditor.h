#pragma once

#include "Controls.h"
#include "Meter.h"
#include "PluginProcessor.h"

class KeystoneEditor : public juce::AudioProcessorEditor, private juce::Timer
{
public:
    explicit KeystoneEditor (KeystoneProcessor&);
    void resized() override;
    int getControlParameterIndex (juce::Component&) override;   // tells the DAW what is under the mouse
    void paint (juce::Graphics& g) override { g.fillAll (juce::Colours::black); }

    void setDrawerOpen (bool shouldBeOpen);
    void refresh();   // pull everything from the processor now

private:
    /** Fixed-size design surface; the editor scales it. */
    struct Canvas : public juce::Component
    {
        explicit Canvas (KeystoneProcessor& p) : proc (p) { setOpaque (true); }
        void paint (juce::Graphics&) override;
        void paintOverChildren (juce::Graphics&) override;
        KeystoneProcessor& proc;
        juce::String bubbleText;
        juce::Point<int> bubbleAt;
    };

    void timerCallback() override;
    void showBubble (ui::FilmKnob&, bool);
    int designWidth() const { return layout::width + (drawerOpen ? layout::drawerWidth : 0); }

    KeystoneProcessor& proc;
    Canvas canvas;
    ui::Meter meter;
    ui::Dropdown key, scale;
    juce::OwnedArray<ui::FilmKnob> knobs;
    juce::OwnedArray<ui::FilmButton> buttons;
    std::array<ui::FilmButton*, 12> notes {};
    ui::FilmButton* drawerButton = nullptr;
    ui::PickList list;
    bool drawerOpen = false;
    juce::String readouts;
    unsigned shownMask = 0xffff;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (KeystoneEditor)
};
