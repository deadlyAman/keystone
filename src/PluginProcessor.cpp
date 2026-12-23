#include "PluginProcessor.h"
#include "PluginEditor.h"

const juce::StringArray KeystoneProcessor::keyNames { "C", "C#/Db", "D", "D#/Eb", "E", "F", "F#/Gb", "G", "G#/Ab", "A", "A#/Bb", "B" };
const juce::StringArray KeystoneProcessor::noteNames { "C", "C#", "D", "D#", "E", "F", "F#", "G", "G#", "A", "A#", "B" };
const juce::StringArray KeystoneProcessor::scaleNames { "Chromatic", "Major", "Minor", "Harmonic Minor", "Melodic Minor",
                                                        "Dorian", "Mixolydian", "Major Pentatonic", "Minor Pentatonic",
                                                        "Blues", "Custom" };
const juce::StringArray KeystoneProcessor::rangeNames { "Auto", "Low", "Mid", "High" };
const juce::StringArray KeystoneProcessor::voiceNames { "Octave down", "5th down", "3rd down", "Off", "3rd up", "5th up", "Octave up" };
const std::array<int, 7> KeystoneProcessor::voiceSteps { -7, -4, -2, 0, 2, 4, 7 };

juce::AudioProcessorValueTreeState::ParameterLayout KeystoneProcessor::createLayout()
{
    using namespace juce;
    AudioProcessorValueTreeState::ParameterLayout layout;

    auto percent = [] (const String& id, const String& name, float def)
    {
        return std::make_unique<AudioParameterFloat> (
            ParameterID { id, 1 }, name, NormalisableRange<float> (0.0f, 1.0f), def,
            AudioParameterFloatAttributes()
                .withStringFromValueFunction ([] (float v, int) { return String (roundToInt (v * 100.0f)) + " %"; })
                .withValueFromStringFunction ([] (const String& s) { return s.getFloatValue() / 100.0f; }));
    };
    auto ranged = [] (const String& id, const String& name, NormalisableRange<float> range, float def,
                      const String& unit, int decimals, bool sign)
    {
        return std::make_unique<AudioParameterFloat> (
            ParameterID { id, 1 }, name, range, def,
            AudioParameterFloatAttributes()
                .withStringFromValueFunction ([unit, decimals, sign] (float v, int)
                {
                    const auto text = decimals > 0 ? String (v, decimals) : String (roundToInt (v));
                    return (sign && text.getFloatValue() > 0.0f ? "+" : "") + text + " " + unit;
                })
                .withValueFromStringFunction ([] (const String& s) { return s.getFloatValue(); }));
    };
    auto boolean = [] (const String& id, const String& name, bool def)
    { return std::make_unique<AudioParameterBool> (ParameterID { id, 1 }, name, def); };
    auto choice = [] (const String& id, const String& name, const StringArray& c, int def)
    { return std::make_unique<AudioParameterChoice> (ParameterID { id, 1 }, name, c, def); };

    NormalisableRange<float> speed (0.0f, 400.0f);
    speed.setSkewForCentre (60.0f);

    layout.add (choice ("key", "Key", keyNames, 0));
    layout.add (choice ("scale", "Scale", scaleNames, 0));
    layout.add (ranged ("retune", "Retune Speed", speed, 20.0f, "ms", 0, false));
    layout.add (percent ("humanize", "Humanize", 0.2f));
    layout.add (boolean ("live", "Live Mode", true));
    layout.add (boolean ("formant", "Formant Lock", true));
    layout.add (boolean ("midi", "MIDI Notes", false));
    layout.add (percent ("flex", "Flex", 0.0f));
    layout.add (percent ("vibrato", "Keep Vibrato", 0.0f));
    layout.add (percent ("amount", "Amount", 1.0f));
    layout.add (ranged ("tune", "Tuning A4", { 420.0f, 460.0f }, 440.0f, "Hz", 1, false));
    layout.add (choice ("range", "Voice Range", rangeNames, 0));
    layout.add (ranged ("transpose", "Transpose", { -12.0f, 12.0f, 1.0f }, 0.0f, "st", 0, true));
    layout.add (ranged ("throat", "Throat", { -6.0f, 6.0f }, 0.0f, "st", 1, true));
    layout.add (percent ("mix", "Mix", 1.0f));
    layout.add (choice ("harm1", "Harmony Voice 1", voiceNames, 3));
    layout.add (choice ("harm2", "Harmony Voice 2", voiceNames, 3));
    layout.add (percent ("harmlevel", "Harmony Level", 0.6f));
    layout.add (ranged ("output", "Output", { -18.0f, 18.0f }, 0.0f, "dB", 1, true));
    for (int i = 0; i < 12; ++i)
        layout.add (boolean ("n" + String (i), "Custom Note " + noteNames[i], true));
    layout.add (boolean ("link", "Link Key and Scale", false));      // last, so older projects keep their automation
    return layout;
}

KeystoneProcessor::KeystoneProcessor()
    : AudioProcessor (BusesProperties().withInput ("Input", juce::AudioChannelSet::stereo(), true)
                                       .withOutput ("Output", juce::AudioChannelSet::stereo(), true)),
      apvts (*this, nullptr, "KEYSTONE", createLayout())
{
    auto raw = [this] (const juce::String& id) { return apvts.getRawParameterValue (id); };
    p = { raw ("key"), raw ("scale"), raw ("retune"), raw ("humanize"), raw ("flex"), raw ("vibrato"), raw ("amount"),
          raw ("tune"), raw ("range"), raw ("transpose"), raw ("throat"), raw ("mix"), raw ("output"), raw ("harm1"),
          raw ("harm2"), raw ("harmlevel"), raw ("live"), raw ("formant"), raw ("midi"), raw ("link"), {} };
    for (int i = 0; i < 12; ++i)
        p.notes[(size_t) i] = raw ("n" + juce::String (i));
    group->add (*this);
}

unsigned KeystoneProcessor::noteMask() const
{
    const int scale = juce::roundToInt (p.scale->load());
    if (scale != tune::custom)
        return tune::scaleMask (juce::roundToInt (p.key->load()), scale);
    unsigned mask = 0;
    for (size_t i = 0; i < 12; ++i)
        if (p.notes[i]->load() > 0.5f) mask |= 1u << i;
    return mask;
}

void KeystoneProcessor::setIfChanged (const juce::String& id, float normalised)
{
    auto* param = apvts.getParameter (id);
    if (std::abs (param->getValue() - normalised) < 1.0e-6f) return;
    param->beginChangeGesture();
    param->setValueNotifyingHost (normalised);
    param->endChangeGesture();
}

LinkGroup::Shared KeystoneProcessor::readShared() const
{
    LinkGroup::Shared s {};
    s[0] = std::round (p.key->load());
    s[1] = std::round (p.scale->load());
    for (size_t i = 0; i < 12; ++i) s[i + 2] = std::round (p.notes[i]->load());
    return s;
}

void KeystoneProcessor::writeShared (const LinkGroup::Shared& s)
{
    for (int i = 0; i < 12; ++i) setIfChanged ("n" + juce::String (i), s[(size_t) i + 2]);
    setIfChanged ("key", apvts.getParameter ("key")->convertTo0to1 (s[0]));
    setIfChanged ("scale", apvts.getParameter ("scale")->convertTo0to1 (s[1]));
}

juce::String KeystoneProcessor::twinOf (int scale) const
{
    static const char* const names[] = { "C", "Db", "D", "Eb", "E", "F", "F#", "G", "Ab", "A", "Bb", "B" };
    const int key = juce::roundToInt (p.key->load());
    if (scale == tune::major || scale == tune::majorPent) return juce::String ("= ") + names[(key + 9) % 12] + " min";
    if (scale == tune::minor || scale == tune::minorPent) return juce::String ("= ") + names[(key + 3) % 12] + " maj";
    return {};
}

void KeystoneProcessor::toggleNote (int pitchClass)
{
    const unsigned mask = noteMask() ^ (1u << pitchClass);
    for (int i = 0; i < 12; ++i)
        setIfChanged ("n" + juce::String (i), (mask >> i) & 1u ? 1.0f : 0.0f);
    setIfChanged ("scale", apvts.getParameter ("scale")->convertTo0to1 ((float) tune::custom));
}

tune::Settings KeystoneProcessor::readSettings() const
{
    tune::Settings s;
    const int key = juce::roundToInt (p.key->load()), scale = juce::roundToInt (p.scale->load());
    s.mask = noteMask();
    // harmonies count steps of a seven-note scale, so the smaller and larger ones borrow their parent
    int parent = scale;
    if (scale == tune::chromatic || scale == tune::majorPent || scale == tune::custom) parent = tune::major;
    if (scale == tune::minorPent || scale == tune::blues) parent = tune::minor;
    s.harmonyMask = scale == tune::custom && std::popcount (s.mask) == 7 ? s.mask : tune::scaleMask (key, parent);
    s.retuneMs = p.retune->load();
    s.humanize = p.humanize->load();
    s.flex = p.flex->load();
    s.keepVibrato = p.vibrato->load();
    s.amount = p.amount->load();
    s.reference = p.tune->load();
    s.range = juce::roundToInt (p.range->load());
    s.transpose = p.transpose->load();
    s.throat = p.throat->load();
    s.mix = p.mix->load();
    s.outputDb = p.output->load();
    s.harmony[0] = voiceSteps[(size_t) juce::jlimit (0, 6, juce::roundToInt (p.harm1->load()))];
    s.harmony[1] = voiceSteps[(size_t) juce::jlimit (0, 6, juce::roundToInt (p.harm2->load()))];
    s.harmonyLevel = p.harmlevel->load();
    s.studio = p.live->load() < 0.5f;
    s.formant = p.formant->load() > 0.5f;
    s.midi = p.midi->load() > 0.5f;
    return s;
}

void KeystoneProcessor::prepareToPlay (double sampleRate, int)
{
    engine.prepare (sampleRate, 2);
    held[0] = held[1] = 0;
    wantedLatency = tune::Engine::latencySamples (sampleRate, p.live->load() < 0.5f);
    setLatencySamples (wantedLatency);
}

void KeystoneProcessor::reset()
{
    engine.reset();
    held[0] = held[1] = 0;
}

void KeystoneProcessor::handleAsyncUpdate()
{
    setLatencySamples (tune::Engine::latencySamples (getSampleRate(), p.live->load() < 0.5f));
}

bool KeystoneProcessor::isBusesLayoutSupported (const BusesLayout& layouts) const
{
    const auto in = layouts.getMainInputChannelSet(), out = layouts.getMainOutputChannelSet();
    const auto mono = juce::AudioChannelSet::mono(), stereo = juce::AudioChannelSet::stereo();
    return (in == mono && out == mono) || (out == stereo && (in == mono || in == stereo));
}

void KeystoneProcessor::processBlock (juce::AudioBuffer<float>& buffer, juce::MidiBuffer& midi)
{
    run (buffer, midi, readSettings());
}

void KeystoneProcessor::processBlockBypassed (juce::AudioBuffer<float>& buffer, juce::MidiBuffer& midi)
{
    // keep the same delay as when it is on, so nothing jumps in STUDIO
    auto s = readSettings();
    s.mix = 0.0f;
    s.outputDb = 0.0f;
    run (buffer, midi, s);
}

void KeystoneProcessor::run (juce::AudioBuffer<float>& buffer, juce::MidiBuffer& midi, tune::Settings s)
{
    juce::ScopedNoDenormals noDenormals;
    const int total = buffer.getNumSamples();

    const int latency = tune::Engine::latencySamples (getSampleRate(), s.studio);
    if (latency != wantedLatency)
    {
        wantedLatency = latency;
        triggerAsyncUpdate();
    }

    const bool wide = buffer.getNumChannels() > 1;
    if (wide && getTotalNumInputChannels() == 1)
        buffer.copyFrom (1, 0, buffer, 0, 0, total);

    int done = 0;
    auto play = [&] (int until)
    {
        until = juce::jlimit (done, total, until);
        if (until == done) return;
        s.midiLow = held[0];
        s.midiHigh = held[1];
        engine.process (buffer.getWritePointer (0, done), wide ? buffer.getWritePointer (1, done) : nullptr, until - done, s);
        done = until;
    };

    for (const auto item : midi)
    {
        const auto m = item.getMessage();
        if (! (m.isNoteOnOrOff() || m.isAllNotesOff() || m.isAllSoundOff())) continue;
        if (s.midi) play (item.samplePosition);
        const int note = m.getNoteNumber() & 127;
        if (m.isNoteOn())       held[note >> 6] |= uint64_t { 1 } << (note & 63);
        else if (m.isNoteOff()) held[note >> 6] &= ~(uint64_t { 1 } << (note & 63));
        else                    held[0] = held[1] = 0;
    }
    if (buffer.getNumChannels() > 0) play (total);

    const auto& r = engine.getReading();
    meter.voiced.store (r.voiced, std::memory_order_relaxed);
    if (r.voiced)
    {
        meter.centsIn.store (r.centsIn, std::memory_order_relaxed);
        meter.centsOut.store (r.centsOut, std::memory_order_relaxed);
        meter.hz.store (r.hz, std::memory_order_relaxed);
        meter.target.store (r.target, std::memory_order_relaxed);
    }
    meter.blocks.fetch_add (1, std::memory_order_relaxed);
}

void KeystoneProcessor::getStateInformation (juce::MemoryBlock& dest)
{
    if (auto xml = apvts.copyState().createXml())
        copyXmlToBinary (*xml, dest);
}

void KeystoneProcessor::setStateInformation (const void* data, int size)
{
    if (auto xml = getXmlFromBinary (data, size))
        if (xml->hasTagName (apvts.state.getType()))
            apvts.replaceState (juce::ValueTree::fromXml (*xml));
}

juce::AudioProcessorEditor* KeystoneProcessor::createEditor() { return new KeystoneEditor (*this); }
juce::AudioProcessor* JUCE_CALLTYPE createPluginFilter() { return new KeystoneProcessor(); }
