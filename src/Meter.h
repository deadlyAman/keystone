// The note meter: a VU face drawn live, composited with bloom over the path-traced glass.
#pragma once

#include "Controls.h"
#include "PluginProcessor.h"

namespace ui
{
class Meter : public juce::Component, private juce::Timer
{
public:
    explicit Meter (KeystoneProcessor& p) : proc (p)
    {
        setBounds (layout::meterX - layout::meterR, layout::meterY - layout::meterR,
                   2 * layout::meterR, layout::meterR + layout::meterBase);
        setInterceptsMouseClicks (false, false);
        const auto bg = asset ("bg_main");
        scale = juce::jmax (1, bg.getWidth() / layout::width);
        glass = bg.getClippedImage (getBounds() * scale).convertedToFormat (juce::Image::ARGB).createCopy();
        layer = juce::Image (juce::Image::ARGB, glass.getWidth(), glass.getHeight(), true, juce::SoftwareImageType());
        frame = juce::Image (juce::Image::ARGB, glass.getWidth(), glass.getHeight(), true, juce::SoftwareImageType());
        render();
        startTimerHz (40);
    }

    /** Jump straight to the current reading (tests, first paint). */
    void refresh()
    {
        read();
        needle = goal; ghost = ghostGoal; lit = active ? 1.0f : 0.0f;
        render();
        repaint();
    }

    void paint (juce::Graphics& g) override
    {
        g.setImageResamplingQuality (juce::Graphics::highResamplingQuality);
        g.drawImage (frame, getLocalBounds().toFloat());
    }

private:
    static constexpr float degreesPerCent = 1.3f, rest = -56.0f;    // at rest the needle lies on the left stop

    void read()
    {
        const auto blocks = proc.meter.blocks.load();
        quiet = blocks == lastBlocks ? quiet + 1 : 0;       // transport stopped: let it fall
        lastBlocks = blocks;
        if (proc.meter.voiced.load() && quiet < 12)
        {
            hold = 14;                                      // a third of a second, over breaths
            target = proc.meter.target.load();
            hz = proc.meter.hz.load();
            cents = proc.meter.centsIn.load();
            goal = juce::jlimit (-53.0f, 53.0f, cents);
            ghostGoal = juce::jlimit (-53.0f, 53.0f, proc.meter.centsOut.load());
        }
        else if (hold > 0) --hold;
        active = hold > 0;
        if (! active) goal = rest;
    }

    void timerCallback() override
    {
        read();
        needle += (goal - needle) * (active ? 0.45f : 0.12f);
        ghost += (ghostGoal - ghost) * 0.5f;
        lit += ((active ? 1.0f : 0.0f) - lit) * 0.25f;
        const auto now = juce::String (needle, 1) + "/" + juce::String (ghost, 1) + "/" + juce::String (lit, 2) + "/"
                       + juce::String (target) + "/" + juce::String (juce::roundToInt (cents)) + "/" + juce::String (hz, 1) + "/"
                       + juce::String ((int) (proc.value ("live") > 0.5f));
        if (now != shown)
        {
            shown = now;
            render();
            repaint();
        }
    }

    static juce::Point<float> polar (float r, float c)
    {
        const float a = juce::degreesToRadians (c * degreesPerCent);
        return { (float) layout::meterR + r * std::sin (a), (float) layout::meterR - r * std::cos (a) };
    }

    static juce::Colour zone (float c)
    {
        const float a = std::abs (c);
        return a <= 10.0f ? green : a <= 35.0f ? blue : red;
    }

    void render()
    {
        layer.clear (layer.getBounds());
        {
            juce::Graphics g (layer);
            g.addTransform (juce::AffineTransform::scale ((float) scale));
            drawFace (g);
        }
        composite();
    }

    void drawFace (juce::Graphics& g)
    {
        const float near = active ? needle : 1000.0f;
        for (int c = -50; c <= 50; c += 5)
        {
            const bool big = c % 25 == 0;
            // the marks closest to the needle light up as it sweeps past
            const float hot = juce::jlimit (0.0f, 1.0f, 1.0f - std::abs ((float) c - near) / 9.0f);
            g.setColour (zone ((float) c).withAlpha (juce::jmin (1.0f, (big ? 0.72f : 0.42f) + 0.6f * hot)));
            g.drawLine ({ polar (big ? 142.0f : 147.0f, (float) c), polar (157.0f, (float) c) }, big ? 2.4f : 1.5f);
        }
        g.setFont (font (11.0f));
        g.setColour (ink.withAlpha (0.72f));
        for (int c : { -50, -25, 0, 25, 50 })
            g.drawText (c > 0 ? "+" + juce::String (c) : juce::String (c),
                        juce::Rectangle<float> (34.0f, 14.0f).withCentre (polar (128.0f, (float) c)), juce::Justification::centred);

        const float x = (float) layout::meterR, y = (float) layout::meterR;

        // where the tuned voice ends up: a small blue bead riding the scale
        if (lit > 0.02f)
        {
            g.setColour (cyan.withAlpha (0.95f * lit));
            g.fillEllipse (juce::Rectangle<float> (6.5f, 6.5f).withCentre (polar (163.0f, ghost)));
        }

        // needle, thinner toward the tip; it passes behind the note
        const auto tip = polar (141.0f, needle), tail = polar (15.0f, needle);
        const auto side = polar (100.0f, needle + 90.0f / degreesPerCent) - juce::Point<float> (x, y);
        juce::Path arm;
        arm.startNewSubPath (tail + side * 0.017f);
        arm.lineTo (tip + side * 0.006f);
        arm.lineTo (tip - side * 0.006f);
        arm.lineTo (tail - side * 0.017f);
        arm.closeSubPath();
        g.setColour (red.withAlpha (0.45f + 0.55f * lit));
        g.fillPath (arm);

        const juce::String name = KeystoneProcessor::noteNames[((target % 12) + 12) % 12];
        const auto letter = font (60.0f, true);
        const juce::Rectangle<float> box (x - 50.0f, y - 116.0f, 100.0f, 62.0f);
        if (lit > 0.02f)
        {
            juce::GlyphArrangement glyphs;
            glyphs.addFittedText (letter, name.substring (0, 1), box.getX(), box.getY(), box.getWidth(), box.getHeight(), juce::Justification::centred, 1);
            juce::Path shape;
            glyphs.createPath (shape);
            g.setColour (juce::Colours::black.withAlpha (lit));     // keeps the needle off the letter
            g.strokePath (shape, juce::PathStrokeType (9.0f, juce::PathStrokeType::curved));
            g.setColour (juce::Colour (0xffeaf4ff).withAlpha (lit));
            g.fillPath (shape);
            const float right = shape.getBounds().getRight() + 4.0f;
            g.setFont (font (24.0f, true));
            if (name.length() > 1)
                g.drawText ("#", juce::Rectangle<float> (right, y - 112.0f, 20.0f, 24.0f), juce::Justification::centredLeft);
            g.setFont (font (16.0f));
            g.setColour (ink.withAlpha (0.9f * lit));
            g.drawText (juce::String (target / 12 - 1), juce::Rectangle<float> (right, y - 78.0f, 24.0f, 18.0f), juce::Justification::centredLeft);

            const int off = juce::roundToInt (cents);
            g.setFont (font (15.0f, true));
            g.setColour (zone (cents).withAlpha (lit));
            g.drawText ((off > 0 ? "+" : "") + juce::String (off) + " ct", juce::Rectangle<float> (x - 122.0f, y - 42.0f, 84.0f, 18.0f), juce::Justification::centredRight);
            g.setColour (ink.withAlpha (0.8f * lit));
            g.setFont (font (15.0f));
            g.drawText (juce::String (hz, 1) + " Hz", juce::Rectangle<float> (x + 38.0f, y - 42.0f, 84.0f, 18.0f), juce::Justification::centredLeft);
        }

        const bool live = proc.value ("live") > 0.5f;
        g.setFont (font (10.0f, true));
        g.setColour ((live ? green : orange).withAlpha (0.85f));
        g.drawText (live ? "LIVE  0 ms" : "STUDIO  25 ms", juce::Rectangle<float> (x - 154.0f, y - 7.0f, 90.0f, 14.0f), juce::Justification::centredLeft);
    }

    struct Glow
    {
        int w = 0, h = 0;
        std::vector<float> px, tmp;

        void blur (int radius)
        {
            tmp.resize (px.size());
            for (int pass = 0; pass < 2; ++pass)
            {
                sweep (px, tmp, w, h, 3, w * 3, radius);
                sweep (tmp, px, h, w, w * 3, 3, radius);
            }
        }

        static void sweep (const std::vector<float>& src, std::vector<float>& dst,
                           int length, int lines, int step, int lineStep, int r)
        {
            const float norm = 1.0f / (float) (2 * r + 1);
            for (int l = 0; l < lines; ++l)
                for (int c = 0; c < 3; ++c)
                {
                    const float* s = src.data() + l * lineStep + c;
                    float* d = dst.data() + l * lineStep + c;
                    float sum = 0.0f;
                    for (int i = -r; i <= r; ++i) sum += s[juce::jlimit (0, length - 1, i) * step];
                    for (int i = 0; i < length; ++i)
                    {
                        d[i * step] = sum * norm;
                        sum += s[juce::jmin (length - 1, i + r + 1) * step] - s[juce::jmax (0, i - r) * step];
                    }
                }
        }
    };

    void composite()
    {
        const int w = layer.getWidth(), h = layer.getHeight();
        constexpr int down = 4;
        tight.w = w / down; tight.h = h / down;
        tight.px.assign ((size_t) (tight.w * tight.h * 3), 0.0f);

        const juce::Image::BitmapData src (layer, juce::Image::BitmapData::readOnly);
        const juce::Image::BitmapData bg (glass, juce::Image::BitmapData::readOnly);
        juce::Image::BitmapData dst (frame, juce::Image::BitmapData::writeOnly);

        for (int y = 0; y < tight.h * down; ++y)
        {
            const auto* row = src.getLinePointer (y);
            for (int x = 0; x < tight.w * down; ++x)
            {
                const auto* p = row + x * src.pixelStride;
                float* acc = &tight.px[(size_t) (((y / down) * tight.w + x / down) * 3)];
                for (int c = 0; c < 3; ++c) acc[c] += (float) p[c] * (1.0f / (down * down));
            }
        }
        wide = tight;
        tight.blur (2);
        wide.blur (7);

        for (int y = 0; y < h; ++y)
        {
            const float gy = juce::jlimit (0.0f, (float) tight.h - 1.001f, ((float) y + 0.5f) / down - 0.5f);
            const int y0 = (int) gy;
            const float fy = gy - (float) y0;
            const auto* s = src.getLinePointer (y);
            const auto* b = bg.getLinePointer (y);
            auto* d = dst.getLinePointer (y);
            for (int x = 0; x < w; ++x)
            {
                const float gx = juce::jlimit (0.0f, (float) tight.w - 1.001f, ((float) x + 0.5f) / down - 0.5f);
                const int x0 = (int) gx;
                const float fx = gx - (float) x0;
                const size_t i = (size_t) ((y0 * tight.w + x0) * 3), j = i + (size_t) (tight.w * 3);
                const float w00 = (1 - fx) * (1 - fy), w10 = fx * (1 - fy), w01 = (1 - fx) * fy, w11 = fx * fy;
                const auto* sp = s + x * src.pixelStride;
                const auto* bp = b + x * bg.pixelStride;
                auto* dp = d + x * dst.pixelStride;
                for (int c = 0; c < 3; ++c)
                {
                    const size_t ic = i + (size_t) c, jc = j + (size_t) c;
                    const float g1 = tight.px[ic] * w00 + tight.px[ic + 3] * w10 + tight.px[jc] * w01 + tight.px[jc + 3] * w11;
                    const float g2 = wide.px[ic] * w00 + wide.px[ic + 3] * w10 + wide.px[jc] * w01 + wide.px[jc + 3] * w11;
                    const float light = juce::jmin (255.0f, (float) sp[c] + g1 * 0.75f + g2 * 0.7f);
                    // screen blend keeps the rendered glass reflections on top
                    dp[c] = (juce::uint8) (255.0f - (255.0f - (float) bp[c]) * (255.0f - light) / 255.0f);
                }
                dp[3] = 255;
            }
        }
    }

    KeystoneProcessor& proc;
    juce::Image glass, layer, frame;
    Glow tight, wide;
    juce::String shown;
    float needle = rest, goal = rest, ghost = 0.0f, ghostGoal = 0.0f, lit = 0.0f, cents = 0.0f, hz = 0.0f;
    unsigned lastBlocks = 0;
    int target = 60, hold = 0, quiet = 0, scale = 2;
    bool active = false;
};
}
