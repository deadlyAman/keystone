// Knobs and buttons that show path-traced frames.
#pragma once

#include <juce_audio_processors/juce_audio_processors.h>
#include <BinaryData.h>
#include "Layout.h"

namespace ui
{
inline juce::Image asset (const juce::String& name)
{
    int size = 0;
    if (auto* data = BinaryData::getNamedResource ((name + "_jpg").toRawUTF8(), size))
        return juce::ImageCache::getFromMemory (data, size);
    jassertfalse;
    return {};
}

inline juce::Font font (float height, bool bold = false)
{
   #if JUCE_MAC
    // Bahnschrift comes with Windows; macOS has its own cut of the same DIN lettering (bold only)
    juce::ignoreUnused (bold);
    return juce::Font (juce::FontOptions ("DIN Alternate", height, juce::Font::bold));
   #else
    return juce::Font (juce::FontOptions ("Bahnschrift", height, bold ? juce::Font::bold : juce::Font::plain));
   #endif
}

inline const juce::Colour blue { 0xff2b9bff }, cyan { 0xff45e6ff }, green { 0xff3ddc84 },
                          red { 0xffff3b42 }, orange { 0xffff8c2a }, ink { 0xffb9c6da }, dim { 0xff5b667a };

/** Opens the DAW's own right-click menu for a parameter (in FL Studio: create
    automation, link to controller, and so on). False if the host offers none. */
inline bool showHostMenu (juce::Component& source, juce::RangedAudioParameter& param, juce::Point<float> at)
{
    if (auto* editor = source.findParentComponentOfClass<juce::AudioProcessorEditor>())
        if (auto* host = editor->getHostContext())
            if (auto menu = host->getContextMenuForParameter (&param))
            {
                menu->showNativeMenu (editor->getLocalPoint (&source, at).roundToInt());
                return true;
            }
    return false;
}

class FilmKnob : public juce::Component
{
public:
    std::function<void (FilmKnob&, bool)> onPopup;   // show / hide value bubble

    FilmKnob (const layout::Knob& k, juce::RangedAudioParameter& param)
        : spec (k), parameter (param),
          attachment (param, [this] (float v) { position = parameter.convertTo0to1 (v); repaint();
                                                 if (popupShown && onPopup) onPopup (*this, true); })
    {
        setBounds (k.cx - k.half, k.cy - k.half, 2 * k.half, 2 * k.half);
        setMouseCursor (juce::MouseCursor::UpDownResizeCursor);
        setName (param.getName (64));
        attachment.sendInitialUpdate();
    }

    juce::String valueText() const { return parameter.getCurrentValueAsText(); }
    const layout::Knob spec;
    int parameterIndex() const { return parameter.getParameterIndex(); }

    void paint (juce::Graphics& g) override
    {
        const int frame = juce::jlimit (0, spec.frames - 1, juce::roundToInt (position * (float) (spec.frames - 1)));
        const auto name = "k_" + juce::String (spec.name) + "_" + juce::String (frame).paddedLeft ('0', 3);
        g.setImageResamplingQuality (juce::Graphics::highResamplingQuality);
        g.drawImage (asset (name), getLocalBounds().toFloat());
    }

    bool hitTest (int x, int y) override
    {
        const auto d = juce::Point<int> (x - spec.half, y - spec.half);
        return d.x * d.x + d.y * d.y <= spec.hitRadius * spec.hitRadius;
    }

    void mouseDown (const juce::MouseEvent& e) override
    {
        if (e.mods.isPopupMenu())
        {
            popup (false);
            showHostMenu (*this, parameter, e.position);
            return;
        }
        dragValue = position;
        lastY = e.position.y;
        dragging = true;
        attachment.beginGesture();
        popup (true);
    }

    void mouseDrag (const juce::MouseEvent& e) override
    {
        if (! dragging) return;
        const float range = e.mods.isShiftDown() ? 1400.0f : 220.0f;
        dragValue = juce::jlimit (0.0f, 1.0f, dragValue + (lastY - e.position.y) / range);
        lastY = e.position.y;
        attachment.setValueAsPartOfGesture (parameter.convertFrom0to1 (dragValue));
    }

    void mouseUp (const juce::MouseEvent&) override
    {
        if (dragging) attachment.endGesture();
        dragging = false;
        popup (isMouseOver());
    }

    void mouseEnter (const juce::MouseEvent&) override { popup (true); }
    void mouseExit (const juce::MouseEvent&) override { if (! dragging) popup (false); }

    void mouseDoubleClick (const juce::MouseEvent& e) override
    {
        if (e.mods.isPopupMenu()) return;
        attachment.setValueAsCompleteGesture (parameter.convertFrom0to1 (parameter.getDefaultValue()));
    }

    void mouseWheelMove (const juce::MouseEvent&, const juce::MouseWheelDetails& w) override
    {
        const float dir = (w.deltaY > 0 ? 1.0f : -1.0f) * (w.isReversed ? -1.0f : 1.0f);
        const int steps = parameter.getNumSteps();
        const float step = (steps > 1 && steps <= 32) ? 1.0f / (float) (steps - 1) : 0.025f;
        const float next = juce::jlimit (0.0f, 1.0f, position + dir * step);
        attachment.setValueAsCompleteGesture (parameter.convertFrom0to1 (next));
    }

private:
    void popup (bool show)
    {
        popupShown = show;
        if (onPopup) onPopup (*this, show);
    }

    juce::RangedAudioParameter& parameter;
    float position = 0.0f, dragValue = 0.0f, lastY = 0.0f;
    bool dragging = false, popupShown = false;
    juce::ParameterAttachment attachment;
};

class FilmButton : public juce::Component
{
public:
    std::function<void()> onClick;

    explicit FilmButton (const layout::Button& b) : spec (b)
    {
        setBounds (b.x, b.y, b.w, b.h);
        setMouseCursor (juce::MouseCursor::PointingHandCursor);
        setName (b.name);
    }

    /** Cycle a bool or choice parameter on click. */
    void attach (juce::RangedAudioParameter& param)
    {
        parameter = &param;
        attachment = std::make_unique<juce::ParameterAttachment> (param, [this] (float v) { setState (juce::roundToInt (v)); });
        attachment->sendInitialUpdate();
    }

    /** Right-click menu for a parameter this button does not simply toggle. */
    void showMenuFor (juce::RangedAudioParameter& param) { parameter = &param; }

    void setState (int s)
    {
        state = s;
        repaint();
    }

    void paint (juce::Graphics& g) override
    {
        const auto img = asset ("b_" + juce::String (spec.name) + "_" + juce::String (juce::jlimit (0, spec.states - 1, state)));
        g.setImageResamplingQuality (juce::Graphics::highResamplingQuality);
        if (spec.drawer)        // note keys touch: never paint over the neighbour
            g.reduceClipRegion (getLocalBounds().reduced (10));
        g.drawImage (img, getLocalBounds().toFloat());
        if (isMouseOver())
        {
            g.setColour (juce::Colours::white.withAlpha (isMouseButtonDown() ? 0.09f : 0.045f));
            g.fillRoundedRectangle (getLocalBounds().reduced (layout::buttonPad + 2).toFloat(), 6.0f);
        }
    }

    bool hitTest (int x, int y) override
    {
        return getLocalBounds().reduced (layout::buttonPad - 3).contains (x, y);
    }

    void mouseEnter (const juce::MouseEvent&) override { repaint(); }
    void mouseExit (const juce::MouseEvent&) override { repaint(); }
    void mouseDown (const juce::MouseEvent&) override { repaint(); }

    void mouseUp (const juce::MouseEvent& e) override
    {
        repaint();
        if (! hitTest (e.x, e.y)) return;
        if (e.mods.isPopupMenu())
        {
            if (parameter != nullptr) showHostMenu (*this, *parameter, e.position);
            return;
        }
        if (attachment != nullptr)
            attachment->setValueAsCompleteGesture ((float) ((state + 1) % spec.states));
        if (onClick) onClick();
    }

    const layout::Button spec;
    int parameterIndex() const { return parameter != nullptr ? parameter->getParameterIndex() : -1; }

private:
    juce::RangedAudioParameter* parameter = nullptr;
    std::unique_ptr<juce::ParameterAttachment> attachment;
    int state = 0;
};

/** Light-up digits on a dark window. */
inline void drawLit (juce::Graphics& g, juce::Rectangle<int> area, const juce::String& text, float height,
                     juce::Justification side = juce::Justification::centred)
{
    g.setFont (font (height, true));
    g.setColour (blue.withAlpha (0.16f));
    for (auto d : { juce::Point<int> (-2, 0), { 2, 0 }, { 0, -2 }, { 0, 2 } })
        g.drawText (text, area + d, side);
    g.setColour (juce::Colour (0xffcfe8ff));
    g.drawText (text, area, side);
}

/** A window that opens a list.  The glass and the arrow are part of the rendered panel. */
class Dropdown : public juce::Component
{
public:
    std::function<void (Dropdown&)> onOpen;
    std::function<juce::String (int)> hint;      // small note beside a row, optional

    Dropdown (juce::Rectangle<int> area, juce::RangedAudioParameter& param, const juce::StringArray& names)
        : items (names), parameter (param),
          attachment (param, [this] (float v) { selected = juce::roundToInt (v); repaint(); })
    {
        setBounds (area);
        setName (param.getName (64));
        setMouseCursor (juce::MouseCursor::PointingHandCursor);
        attachment.sendInitialUpdate();
    }

    void choose (int index)
    {
        attachment.setValueAsCompleteGesture ((float) juce::jlimit (0, items.size() - 1, index));
    }

    void paint (juce::Graphics& g) override
    {
        if (isMouseOver())
        {
            g.setColour (blue.withAlpha (0.10f));
            g.fillRoundedRectangle (getLocalBounds().toFloat().reduced (1.0f), 6.0f);
        }
        drawLit (g, getLocalBounds().withTrimmedRight (26).withTrimmedLeft (8), items[selected], 18.0f);
    }

    void mouseEnter (const juce::MouseEvent&) override { repaint(); }
    void mouseExit (const juce::MouseEvent&) override { repaint(); }

    void mouseDown (const juce::MouseEvent& e) override
    {
        if (e.mods.isPopupMenu()) showHostMenu (*this, parameter, e.position);
        else if (onOpen) onOpen (*this);
    }

    void mouseWheelMove (const juce::MouseEvent&, const juce::MouseWheelDetails& w) override
    {
        if (w.deltaY != 0.0f) choose (selected + (w.deltaY > 0 ? -1 : 1) * (w.isReversed ? -1 : 1));
    }

    int parameterIndex() const { return parameter.getParameterIndex(); }
    int getSelected() const { return selected; }
    const juce::StringArray items;

private:
    juce::RangedAudioParameter& parameter;
    int selected = 0;
    juce::ParameterAttachment attachment;
};

/** The open list.  Lives inside the editor and covers it, so a click anywhere else closes it. */
class PickList : public juce::Component
{
public:
    static constexpr int rowHeight = 25;

    PickList() { setVisible (false); }

    void open (Dropdown& from)
    {
        if (isVisible()) { close(); return; }
        source = &from;
        hover = from.getSelected();
        const auto b = from.getBounds();
        panel = { b.getX(), b.getBottom() + 6, b.getWidth(), from.items.size() * rowHeight + 10 };
        setVisible (true);
        toFront (false);
    }

    void close() { setVisible (false); source = nullptr; }

    juce::Rectangle<int> row (int i) const { return { panel.getX() + 5, panel.getY() + 5 + i * rowHeight, panel.getWidth() - 10, rowHeight }; }

    void paint (juce::Graphics& g) override
    {
        if (source == nullptr) return;
        const auto r = panel.toFloat();
        for (int i = 9; i > 0; --i)       // light spilling from the edge
        {
            g.setColour (blue.withAlpha (0.018f));
            g.fillRoundedRectangle (r.expanded ((float) i * 1.6f), 7.0f + (float) i * 1.6f);
        }
        g.setGradientFill ({ juce::Colour (0xff0b0e15), r.getTopLeft(), juce::Colour (0xff040508), r.getBottomLeft(), false });
        g.fillRoundedRectangle (r, 7.0f);
        g.setColour (blue.withAlpha (0.85f));
        g.drawRoundedRectangle (r.reduced (0.6f), 7.0f, 1.2f);

        for (int i = 0; i < source->items.size(); ++i)
        {
            const auto line = row (i);
            const bool on = i == source->getSelected();
            if (i == hover)
            {
                g.setColour (blue.withAlpha (0.22f));
                g.fillRoundedRectangle (line.toFloat().reduced (0.0f, 1.0f), 5.0f);
            }
            if (on)
            {
                g.setColour (red.withAlpha (0.25f));
                g.fillRoundedRectangle ((float) line.getX() + 1.0f, (float) line.getY() + 4.0f, 7.0f, (float) rowHeight - 8.0f, 3.5f);
                g.setColour (red);
                g.fillRoundedRectangle ((float) line.getX() + 3.0f, (float) line.getY() + 6.0f, 3.0f, (float) rowHeight - 12.0f, 1.5f);
            }
            if (source->hint)
            {
                g.setFont (font (11.0f));
                g.setColour (dim.brighter (i == hover ? 0.9f : 0.35f));
                g.drawText (source->hint (i), line.withTrimmedRight (6), juce::Justification::centredRight);
            }
            // with notes on the right the names line up on the left
            const auto name = source->hint ? line.withTrimmedLeft (20) : line;
            const auto side = source->hint ? juce::Justification::centredLeft : juce::Justification::centred;
            if (on) drawLit (g, name, source->items[i], 15.5f, side);
            else
            {
                g.setFont (font (15.0f));
                g.setColour (i == hover ? juce::Colours::white : ink);
                g.drawText (source->items[i], name, side);
            }
        }
    }

    void mouseMove (const juce::MouseEvent& e) override { point (e.getPosition()); }
    void mouseDrag (const juce::MouseEvent& e) override { point (e.getPosition()); }
    void mouseDown (const juce::MouseEvent& e) override { if (! panel.contains (e.getPosition())) close(); }

    void mouseUp (const juce::MouseEvent& e) override
    {
        if (source == nullptr) return;
        for (int i = 0; i < source->items.size(); ++i)
            if (row (i).contains (e.getPosition()))
            {
                source->choose (i);
                close();
                return;
            }
    }

private:
    void point (juce::Point<int> at)
    {
        int now = -1;
        for (int i = 0; source != nullptr && i < source->items.size(); ++i)
            if (row (i).contains (at)) now = i;
        if (now != hover) { hover = now; repaint(); }
    }

    juce::Component::SafePointer<Dropdown> source;
    juce::Rectangle<int> panel;
    int hover = -1;
};
}
