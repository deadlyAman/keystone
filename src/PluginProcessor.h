#pragma once

#include <juce_audio_processors/juce_audio_processors.h>
#include "Tuner.h"
#include "Link.h"
#include <bit>

class KeystoneProcessor : public juce::AudioProcessor, private juce::AsyncUpdater,
                          private LinkGroup::Member
{
public:
    static const juce::StringArray noteNames, keyNames, scaleNames, rangeNames, voiceNames;
    static const std::array<int, 7> voiceSteps;

    KeystoneProcessor();
    ~KeystoneProcessor() override { group->remove (*this); cancelPendingUpdate(); }

    void prepareToPlay (double sampleRate, int samplesPerBlock) override;
    void releaseResources() override {}
    void reset() override;
    bool isBusesLayoutSupported (const BusesLayout& layouts) const override;
    void processBlock (juce::AudioBuffer<float>&, juce::MidiBuffer&) override;
    void processBlockBypassed (juce::AudioBuffer<float>&, juce::MidiBuffer&) override;
    using juce::AudioProcessor::processBlock;
    using juce::AudioProcessor::processBlockBypassed;

    juce::AudioProcessorEditor* createEditor() override;
    bool hasEditor() const override { return true; }
    const juce::String getName() const override { return "Keystone"; }
    bool acceptsMidi() const override { return true; }
    bool producesMidi() const override { return false; }
    double getTailLengthSeconds() const override { return 0.0; }

    int getNumPrograms() override { return 1; }
    int getCurrentProgram() override { return 0; }
    void setCurrentProgram (int) override {}
    const juce::String getProgramName (int) override { return "Default"; }
    void changeProgramName (int, const juce::String&) override {}

    void getStateInformation (juce::MemoryBlock&) override;
    void setStateInformation (const void*, int) override;

    float value (const juce::String& id) const { return apvts.getRawParameterValue (id)->load(); }

    /** Notes the current scale allows, bit 0 = C. */
    unsigned noteMask() const;
    /** Allow or forbid one note; whatever scale was showing becomes the Custom scale. */
    void toggleNote (int pitchClass);

    /** The scale with exactly the same notes under another name, e.g. "= C min" for Eb major. */
    juce::String twinOf (int scale) const;

    /** What the meter shows, written by the audio thread. */
    struct Meter
    {
        std::atomic<bool> voiced { false };
        std::atomic<float> centsIn { 0 }, centsOut { 0 }, hz { 0 };
        std::atomic<int> target { 60 };
        std::atomic<unsigned> blocks { 0 };     // still counting = audio is running
    } meter;

    juce::AudioProcessorValueTreeState apvts;
    tune::Engine engine;
    juce::SharedResourcePointer<LinkGroup> group;      // one for all instances in the project

private:
    bool isLinked() const override { return p.link->load() > 0.5f; }
    LinkGroup::Shared readShared() const override;
    void writeShared (const LinkGroup::Shared&) override;
    void setIfChanged (const juce::String& id, float normalised);

    static juce::AudioProcessorValueTreeState::ParameterLayout createLayout();
    tune::Settings readSettings() const;
    void run (juce::AudioBuffer<float>&, juce::MidiBuffer&, tune::Settings);
    void handleAsyncUpdate() override;          // tells the DAW about a latency change

    using Raw = std::atomic<float>*;
    struct Cache
    {
        Raw key, scale, retune, humanize, flex, vibrato, amount, tune, range, transpose, throat,
            mix, output, harm1, harm2, harmlevel, live, formant, midi, link;
        std::array<Raw, 12> notes;
    } p;

    uint64_t held[2] = { 0, 0 };
    int wantedLatency = 0;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (KeystoneProcessor)
};
