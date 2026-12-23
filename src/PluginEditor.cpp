#include "PluginEditor.h"

namespace
{
const juce::Rectangle<int> retuneWindow { layout::retuneReadoutX, layout::retuneReadoutY, layout::retuneReadoutW, layout::retuneReadoutH };
const juce::Rectangle<int> humanizeWindow { layout::humanizeReadoutX, layout::humanizeReadoutY, layout::humanizeReadoutW, layout::humanizeReadoutH };
}

void KeystoneEditor::Canvas::paint (juce::Graphics& g)
{
    g.setImageResamplingQuality (juce::Graphics::highResamplingQuality);
    g.drawImage (ui::asset ("bg_main"), juce::Rectangle<float> (0, 0, (float) layout::width, (float) layout::height));
    if (getWidth() > layout::width)
        g.drawImage (ui::asset ("bg_drawer"), juce::Rectangle<float> ((float) layout::width, 0, (float) layout::drawerWidth, (float) layout::height));

    ui::drawLit (g, retuneWindow, proc.apvts.getParameter ("retune")->getCurrentValueAsText(), 18.0f);
    ui::drawLit (g, humanizeWindow, proc.apvts.getParameter ("humanize")->getCurrentValueAsText(), 18.0f);
}

void KeystoneEditor::Canvas::paintOverChildren (juce::Graphics& g)
{
    if (bubbleText.isEmpty()) return;
    const auto f = ui::font (13.0f, true);
    const float w = juce::GlyphArrangement::getStringWidth (f, bubbleText) + 20.0f;
    const float x = juce::jlimit ((float) layout::width + 6.0f, (float) getWidth() - w - 6.0f, (float) bubbleAt.x - w * 0.5f);
    const juce::Rectangle<float> r (x, (float) bubbleAt.y - 10.0f, w, 20.0f);
    g.setColour (juce::Colour (0xf0080b12));
    g.fillRoundedRectangle (r, 5.0f);
    g.setColour (ui::blue.withAlpha (0.8f));
    g.drawRoundedRectangle (r, 5.0f, 1.0f);
    g.setColour (juce::Colours::white);
    g.setFont (f);
    g.drawText (bubbleText, r, juce::Justification::centred);
}

KeystoneEditor::KeystoneEditor (KeystoneProcessor& p)
    : AudioProcessorEditor (p), proc (p), canvas (p), meter (p),
      key ({ layout::keyDropX, layout::keyDropY, layout::keyDropW, layout::keyDropH },
           *p.apvts.getParameter ("key"), KeystoneProcessor::keyNames),
      scale ({ layout::scaleDropX, layout::scaleDropY, layout::scaleDropW, layout::scaleDropH },
             *p.apvts.getParameter ("scale"), KeystoneProcessor::scaleNames)
{
    addAndMakeVisible (canvas);
    canvas.addAndMakeVisible (meter);
    for (auto* d : { &key, &scale })
    {
        d->onOpen = [this] (ui::Dropdown& from) { list.open (from); };
        canvas.addAndMakeVisible (d);
    }

    scale.hint = [this] (int i) { return proc.twinOf (i); };

    for (const auto& k : layout::knobs)
    {
        auto* knob = knobs.add (new ui::FilmKnob (k, *proc.apvts.getParameter (k.name)));
        if (k.drawer)
        {
            knob->setTopLeftPosition (knob->getX() + layout::width, knob->getY());
            knob->onPopup = [this] (ui::FilmKnob& source, bool show) { showBubble (source, show); };
        }
        canvas.addAndMakeVisible (knob);
    }

    for (const auto& b : layout::buttons)
    {
        const juce::String name (b.name);
        auto* button = buttons.add (new ui::FilmButton (b));
        button->setTopLeftPosition (b.x + (b.drawer ? layout::width : 0), b.y);
        if (name == "drawer")
        {
            drawerButton = button;
            button->onClick = [this] { setDrawerOpen (! drawerOpen); };
        }
        else if (b.drawer)
        {
            const int note = name.substring (1).getIntValue();
            notes[(size_t) note] = button;
            button->showMenuFor (*proc.apvts.getParameter (name));
            button->onClick = [this, note] { proc.toggleNote (note); timerCallback(); };
        }
        else
        {
            button->attach (*proc.apvts.getParameter (name));
        }
        canvas.addAndMakeVisible (button);
    }
    canvas.addChildComponent (list);

    drawerOpen = (bool) proc.apvts.state.getProperty ("drawerOpen", false);
    drawerButton->setState (drawerOpen ? 1 : 0);

    const double saved = juce::jlimit (0.6, 2.0, (double) proc.apvts.state.getProperty ("uiScale", 1.0));
    setResizable (true, true);
    getConstrainer()->setFixedAspectRatio ((double) designWidth() / layout::height);
    setResizeLimits (juce::roundToInt (0.6 * layout::width), juce::roundToInt (0.6 * layout::height),
                     2 * (layout::width + layout::drawerWidth), 2 * layout::height);
    setSize (juce::roundToInt (designWidth() * saved), juce::roundToInt (layout::height * saved));

    timerCallback();
    startTimerHz (20);
}

void KeystoneEditor::resized()
{
    const float s = (float) getHeight() / (float) layout::height;
    canvas.setBounds (0, 0, designWidth(), layout::height);
    canvas.setTransform (juce::AffineTransform::scale (s));
    list.setBounds (canvas.getLocalBounds());
    proc.apvts.state.setProperty ("uiScale", (double) s, nullptr);
}

void KeystoneEditor::setDrawerOpen (bool shouldBeOpen)
{
    list.close();
    const double s = (double) getHeight() / layout::height;
    drawerOpen = shouldBeOpen;
    proc.apvts.state.setProperty ("drawerOpen", drawerOpen, nullptr);
    drawerButton->setState (drawerOpen ? 1 : 0);
    getConstrainer()->setFixedAspectRatio ((double) designWidth() / layout::height);
    setSize (juce::roundToInt (designWidth() * s), getHeight());
    resized();
    canvas.repaint();
}

int KeystoneEditor::getControlParameterIndex (juce::Component& c)
{
    if (auto* k = dynamic_cast<ui::FilmKnob*> (&c)) return k->parameterIndex();
    if (auto* b = dynamic_cast<ui::FilmButton*> (&c)) return b->parameterIndex();
    if (auto* d = dynamic_cast<ui::Dropdown*> (&c)) return d->parameterIndex();
    return -1;
}

void KeystoneEditor::showBubble (ui::FilmKnob& knob, bool show)
{
    canvas.bubbleText = show ? knob.getName().toUpperCase() + "  " + knob.valueText() : juce::String();
    canvas.bubbleAt = { knob.getBounds().getCentreX(), knob.getBounds().getCentreY() - knob.spec.hitRadius - 6 };
    canvas.repaint();
}

void KeystoneEditor::timerCallback()
{
    // repaint the windows only when their text changes (host automation)
    const auto now = juce::String (proc.value ("retune"), 1) + "/" + juce::String (proc.value ("humanize"), 3);
    if (now != readouts)
    {
        readouts = now;
        canvas.repaint (retuneWindow);
        canvas.repaint (humanizeWindow);
    }
    const unsigned mask = proc.noteMask();
    if (mask != shownMask)
    {
        shownMask = mask;
        for (int i = 0; i < 12; ++i)
            notes[(size_t) i]->setState ((mask >> i) & 1u ? 1 : 0);
    }
}

void KeystoneEditor::refresh()
{
    timerCallback();
    meter.refresh();
    canvas.repaint();
}
