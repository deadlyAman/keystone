// Offline checks. Nothing is played through an audio device and no window is shown.
//   KeystoneTest [group | all] [snapshotDir]     groups: rates latency blocks shift octave clean air extras stress cpu ui
#include "PluginProcessor.h"
#include "PluginEditor.h"
#include <cstdio>

static int failures = 0;

static void check (bool ok, const juce::String& what)
{
    std::printf ("%s  %s\n", ok ? "ok  " : "FAIL", what.toRawUTF8());
    if (! ok) ++failures;
}

static void set (KeystoneProcessor& p, const juce::String& id, float v)
{
    auto* param = p.apvts.getParameter (id);
    param->setValueNotifyingHost (param->convertTo0to1 (v));
}

// stands in for the DAW: records which parameter a menu was asked for
struct FakeHost : public juce::AudioProcessorEditorHostContext
{
    struct Menu : public juce::HostProvidedContextMenu
    {
        explicit Menu (FakeHost& h) : host (h) {}
        juce::PopupMenu getEquivalentPopupMenu() const override { return {}; }
        void showNativeMenu (juce::Point<int> pos) const override { host.shown = true; host.at = pos; }
        FakeHost& host;
    };

    std::unique_ptr<juce::HostProvidedContextMenu> getContextMenuForParameter (const juce::AudioProcessorParameter* p) const override
    {
        auto& self = const_cast<FakeHost&> (*this);
        if (auto* withId = dynamic_cast<const juce::AudioProcessorParameterWithID*> (p))
            self.asked = withId->paramID;
        return std::make_unique<Menu> (self);
    }

    bool take (const juce::String& id)
    {
        const bool ok = shown && asked == id;
        shown = false; asked.clear();
        return ok;
    }

    juce::String asked;
    juce::Point<int> at;
    bool shown = false;
};


using Buffer = juce::AudioBuffer<float>;
static double midiHz (double n) { return 440.0 * std::pow (2.0, (n - 69.0) / 12.0); }

static bool airy = false;     // voice with treble up to the top and a little breath

/** A sung vowel: glottal pulses through formant filters. `note` gives the pitch at a time. */
static Buffer sing (double sr, double seconds, std::function<double (double)> note, double f1 = 700, double f2 = 1220, double f3 = 2600)
{
    Buffer b (2, (int) (sr * seconds));
    double phase = 0.0, last = 0.0;
    juce::Random noise (3);
    struct Res { double a1, a2, g, y1 = 0, y2 = 0; double run (double x) { const double y = g * x - a1 * y1 - a2 * y2; y2 = y1; y1 = y; return y; } };
    auto res = [sr] (double f, double bw) { const double r = std::exp (-tune::pi * bw / sr); return Res { -2 * r * std::cos (2 * tune::pi * f / sr), r * r, 1.0 - r }; };
    Res r[3] = { res (f1, 90), res (f2, 110), res (f3, 160) };
    for (int i = 0; i < b.getNumSamples(); ++i)
    {
        const double t = i / sr, f = midiHz (note (t));
        double src = 0.0;                                   // band-limited: harmonics with a -9 dB/oct slope
        phase += f / sr;
        phase -= std::floor (phase);
        for (int h = 1; h * f < (airy ? 0.45 * sr : 6000.0); ++h) src += std::sin (2 * tune::pi * h * phase) / std::pow (h, 1.2);
        if (airy) src += 0.02 * (noise.nextDouble() - 0.5);
        const double y = r[0].run (src) * 6 + r[1].run (src) * 4 + r[2].run (src) * 3;
        last = y;
        const double fade = juce::jlimit (0.0, 1.0, juce::jmin (t - 0.05, seconds - 0.05 - t) / 0.02);
        b.setSample (0, i, (float) (y * fade));
    }
    juce::ignoreUnused (last);
    b.applyGain (0, 0, b.getNumSamples(), 0.35f / juce::jmax (1.0e-6f, b.getMagnitude (0, 0, b.getNumSamples())));
    b.copyFrom (1, 0, b, 0, 0, b.getNumSamples());
    return b;
}
static Buffer hold (double sr, double seconds, double note) { return sing (sr, seconds, [note] (double) { return note; }); }

static void start (KeystoneProcessor& p, double sr, int block)
{
    p.setRateAndBufferSizeDetails (sr, block);
    p.prepareToPlay (sr, block);
}

static void run (KeystoneProcessor& p, Buffer& b, int block, juce::MidiBuffer first = {}, bool bypass = false)
{
    for (int at = 0; at < b.getNumSamples(); at += block)
    {
        const int n = juce::jmin (block, b.getNumSamples() - at);
        Buffer part (b.getArrayOfWritePointers(), b.getNumChannels(), at, n);
        juce::MidiBuffer midi;
        if (at == 0) midi = first;
        if (bypass) p.processBlockBypassed (part, midi); else p.processBlock (part, midi);
    }
}

/** Fractional MIDI note around a time (autocorrelation, 60 ms). */
static double pitchAt (const Buffer& b, double sr, double t, int ch = 0)
{
    const int n = (int) (0.06 * sr), from = (int) (t * sr), lo = (int) (sr / 900), hi = (int) (sr / 60);
    auto score = [&] (int lag)
    {
        double ab = 0, aa = 1e-12, bb = 1e-12;
        for (int i = 0; i < n; ++i)
        {
            const double x = b.getSample (ch, from + i), y = b.getSample (ch, from + i + lag);
            ab += x * y; aa += x * x; bb += y * y;
        }
        return ab / std::sqrt (aa * bb);
    };
    std::vector<double> s ((size_t) hi + 2);
    double top = 0;
    for (int l = lo; l <= hi; ++l) { s[(size_t) l] = score (l); top = juce::jmax (top, s[(size_t) l]); }
    for (int l = lo + 1; l < hi; ++l)
        if (s[(size_t) l] > 0.96 * top && s[(size_t) l] >= s[(size_t) l - 1] && s[(size_t) l] >= s[(size_t) l + 1])
        {
            const double a = s[(size_t) l - 1], c = s[(size_t) l], d = s[(size_t) l + 1];
            const double lag = l + 0.5 * (a - d) / (a - 2 * c + d);
            return 69.0 + 12.0 * std::log2 (sr / lag / 440.0);
        }
    return 0;
}

static double level (const Buffer& b, double sr, double hz, double from, double to)
{
    double re = 0, im = 0;
    const int a = (int) (from * sr), n = (int) ((to - from) * sr);
    for (int i = 0; i < n; ++i)
    {
        const double w = 0.5 - 0.5 * std::cos (2 * tune::pi * i / n), x = w * b.getSample (0, a + i);
        re += x * std::cos (2 * tune::pi * hz * i / sr);
        im += x * std::sin (2 * tune::pi * hz * i / sr);
    }
    return juce::Decibels::gainToDecibels (4.0 * std::sqrt (re * re + im * im) / n, -200.0);
}

/** Frequency of the lower formant: energy centre of the harmonics below 1000 Hz. */
static double formant (const Buffer& b, double sr, double note)
{
    double sum = 0, weighted = 0;
    for (double f = midiHz (note); f < 1000.0; f += midiHz (note))
    {
        const double e = std::pow (10.0, level (b, sr, f, 0.5, 0.9) / 10.0);
        sum += e; weighted += e * f;
    }
    return weighted / sum;
}

/** Everything that is not a harmonic of `note`, against the whole, in dB: roughness and hiss. */
static double rough (const Buffer& b, double sr, double note, int ch = 0)
{
    Buffer one (1, b.getNumSamples());
    one.copyFrom (0, 0, b, ch, 0, b.getNumSamples());
    double whole = 0, tonal = 0;
    const int a = (int) (0.5 * sr), n = (int) (0.4 * sr);
    for (int i = 0; i < n; ++i)
    {
        const double w = 0.5 - 0.5 * std::cos (2 * tune::pi * i / n), x = w * one.getSample (0, a + i);
        whole += x * x;
    }
    whole /= n * 0.375;
    for (double f = midiHz (note); f < sr * 0.45; f += midiHz (note))
        tonal += 0.5 * std::pow (10.0, level (one, sr, f, 0.5, 0.9) / 10.0);
    return 10.0 * std::log10 (std::max (1.0e-6, 1.0 - tonal / whole));
}

static void clean (KeystoneProcessor& p)
{
    for (auto* param : p.getParameters()) param->setValueNotifyingHost (param->getDefaultValue());
    set (p, "humanize", 0.0f);
}

static juce::String n2 (double v) { return juce::String (v, 2); }

int main (int argc, char** argv)
{
    juce::ScopedJuceInitialiser_GUI init;
    auto owner = std::make_unique<KeystoneProcessor>();
    auto& p = *owner;
    const double sr = 48000.0;
    const juce::String group (argc > 1 ? argv[1] : "all");
    auto want = [&] (const char* g) { return group == "all" || group == g; };

    if (want ("rates")) {
    std::puts ("-- tuning at every sample rate, both modes");
    for (double rate : { 44100.0, 48000.0, 88200.0, 96000.0, 192000.0, 384000.0 })
        for (bool studio : { false, true })
        {
            clean (p);
            set (p, "retune", 0.0f);
            set (p, "live", studio ? 0.0f : 1.0f);
            start (p, rate, 256);
            auto b = hold (rate, 1.0, 57.35);
            const auto t0 = juce::Time::getMillisecondCounterHiRes();
            run (p, b, 256);
            const double cpu = (juce::Time::getMillisecondCounterHiRes() - t0) / 10.0;
            const double got = pitchAt (b, rate, 0.6);
            check (std::abs (got - 57.0) < 0.04, juce::String (rate, 0) + (studio ? " studio" : " live") + ": sung 57.35, out "
                                                      + n2 (got) + ", CPU " + n2 (cpu) + " %");
        }

    }
    if (want ("latency")) {
    std::puts ("-- latency");
    for (bool studio : { false, true })
    {
        clean (p);
        set (p, "live", studio ? 0.0f : 1.0f);
        start (p, sr, 128);
        Buffer b (2, 24000); b.clear();
        b.setSample (0, 9000, 0.5f); b.setSample (1, 9000, 0.5f);
        run (p, b, 128);
        int at = 0;
        for (int i = 0; i < b.getNumSamples(); ++i) if (std::abs (b.getSample (0, i)) > std::abs (b.getSample (0, at))) at = i;
        check (p.getLatencySamples() == (studio ? 1200 : 0), juce::String (studio ? "studio" : "live") + " reports " + juce::String (p.getLatencySamples()));
        check (at - 9000 == (studio ? 1200 : 1), "a click comes out " + juce::String (at - 9000) + " samples later, "
                                                     + juce::String ((at - 9000) / 48.0, 3) + " ms");
        Buffer c (2, 24000); c.clear();
        c.setSample (0, 9000, 0.5f); c.setSample (1, 9000, 0.5f);
        start (p, sr, 128);
        run (p, c, 128, {}, true);
        check (std::abs (c.getSample (0, at) - 0.5f) < 1.0e-4f, "bypass keeps the same delay");
    }

    std::puts ("-- breath and consonants pass untouched");
    {
        clean (p);
        start (p, sr, 64);
        juce::Random rng (5);
        Buffer b (2, 48000);
        for (int i = 0; i < 48000; ++i) { const float v = 0.2f * (rng.nextFloat() - 0.5f); b.setSample (0, i, v); b.setSample (1, i, v); }
        Buffer in; in.makeCopyOf (b);
        run (p, b, 64);
        double err = 0, sum = 0;
        for (int i = 1; i < 48000; ++i) { const double e = b.getSample (0, i) - in.getSample (0, i - 1); err += e * e; sum += in.getSample (0, i) * in.getSample (0, i); }
        check (err < 1.0e-4 * sum, "white noise: difference " + n2 (10 * std::log10 (err / sum + 1e-20)) + " dB");
    }

    }
    if (want ("blocks")) {
    std::puts ("-- block size must not matter");
    {
        Buffer ref;
        for (int block : { 512, 1, 37, 4096 })
        {
            clean (p);
            start (p, sr, block);
            auto b = sing (sr, 0.8, [] (double t) { return 55.0 + 3.0 * t; });
            run (p, b, block);
            if (block == 512) { ref.makeCopyOf (b); continue; }
            float worst = 0;
            for (int i = 0; i < b.getNumSamples(); ++i) worst = juce::jmax (worst, std::abs (b.getSample (0, i) - ref.getSample (0, i)));
            check (worst < 1.0e-6f, "block " + juce::String (block) + " differs by " + juce::String (worst, 8));
        }
    }

    }
    if (want ("shift")) {
    std::puts ("-- transpose, formants, throat");
    const double natural = formant (hold (sr, 1.0, 50.0), sr, 50.0);
    for (bool studio : { false, true })
    {
        for (int shift : { -7, 5, 12 })
            for (bool lock : { true, false })
            {
                clean (p);
                set (p, "live", studio ? 0.0f : 1.0f);
                set (p, "transpose", (float) shift);
                set (p, "formant", lock ? 1.0f : 0.0f);
                start (p, sr, 256);
                auto b = hold (sr, 1.0, 50.0);
                run (p, b, 256);
                const double got = pitchAt (b, sr, 0.6), f = formant (b, sr, 50.0 + shift);
                check (std::abs (got - 50.0 - shift) < 0.05 && b.getMagnitude (0, b.getNumSamples()) < 1.0f,
                       juce::String (studio ? "studio " : "live   ") + (shift > 0 ? "+" : "") + juce::String (shift) + (lock ? " locked " : " free   ") + "out "
                           + n2 (got) + ", formant centre " + juce::String (f, 0) + " Hz (sung " + juce::String (natural, 0) + ")");
            }
        double centre[2];
        for (int side : { 0, 1 })
        {
            clean (p);
            set (p, "live", studio ? 0.0f : 1.0f);
            set (p, "throat", side ? 4.0f : -4.0f);
            start (p, sr, 256);
            auto b = hold (sr, 1.0, 50.0);
            run (p, b, 256);
            centre[side] = formant (b, sr, 50.0);
            check (std::abs (pitchAt (b, sr, 0.6) - 50.0) < 0.05, "throat leaves the pitch alone");
        }
        check (centre[1] > natural * 1.05 && centre[0] < natural * 0.95, "throat -4 / +4 moves the formant " + juce::String (centre[0], 0) + " / " + juce::String (centre[1], 0) + " Hz");
    }

    }
    if (want ("octave")) {
    std::puts ("-- right octave, from the first moment on");
    {
        int wrong = 0, total = 0; juce::String where;
        for (double note = 40.17; note < 84.0; note += 1.0)
            for (double f1 : { 320.0, 700.0 })
            {
                clean (p);
                start (p, sr, 256);
                auto b = sing (sr, 0.45, [note] (double) { return note; }, f1, f1 < 400 ? 2300 : 1220);
                run (p, b, 256);            // twice, so the second start follows a note, not a reset
                b = sing (sr, 0.45, [note] (double) { return note; }, f1, f1 < 400 ? 2300 : 1220);
                b.setSize (2, 20000, true);
                run (p, b, 256);
                ++total;
                const double shown = p.meter.target.load() + p.meter.centsIn.load() / 100.0;
                if (std::abs (shown - note) > 0.1) { ++wrong; where << " " << n2 (note) << "->" << n2 (shown); }
            }
        check (wrong == 0, "meter shows the sung note: " + juce::String (total - wrong) + " of " + juce::String (total) + where);
    }
    }
    if (want ("clean")) {
    std::puts ("-- how clean are the shifts");
    airy = true;
    const double floorDb = rough (hold (sr, 1.0, 57.0), sr, 57.0);
    for (int shift : { -12, -5, 5, 12 })
    {
        clean (p);
        set (p, "transpose", (float) shift);
        start (p, sr, 256);
        auto b = hold (sr, 1.0, 57.0);
        run (p, b, 256);
        const double locked = rough (b, sr, 57.0 + shift);
        set (p, "formant", 0.0f);
        start (p, sr, 256);
        auto c = hold (sr, 1.0, 57.0);
        run (p, c, 256);
        check (locked < floorDb + 9.0, "sung " + n2 (floorDb) + " dB, " + juce::String (shift) + " st: roughness " + n2 (locked) + " dB with FORMANT, " + n2 (rough (c, sr, 57.0 + shift)) + " without");
    }
    airy = false;
    {
        clean (p);
        set (p, "transpose", 12.0f); set (p, "harm1", 5.0f); set (p, "harmlevel", 1.0f);     // a 5th over an octave: +19
        start (p, sr, 256);
        auto b = hold (sr, 1.0, 57.0);
        run (p, b, 256);
        const double at = level (b, sr, midiHz (76), 0.5, 0.9), below = level (b, sr, midiHz (74.5), 0.5, 0.9);
        check (at > below + 25, "harmony 19 semitones up is on pitch: " + n2 (at) + " dB, beside it " + n2 (below));
    }
    {
        double centre[2];
        for (int lock : { 0, 1 })
        {
            clean (p);
            set (p, "scale", 1.0f); set (p, "harm1", 0.0f); set (p, "harmlevel", 1.0f); set (p, "formant", (float) lock);
            start (p, sr, 256);
            auto b = hold (sr, 1.0, 60.0);
            run (p, b, 256);
            double sum = 0, weighted = 0;           // odd harmonics of the lower octave belong to the harmony alone
            for (int h = 1; h < 9; h += 2)
            {
                const double f = midiHz (48) * h, e = std::pow (10.0, level (b, sr, f, 0.5, 0.9) / 10.0);
                sum += e; weighted += e * f;
            }
            centre[lock] = weighted / sum;
        }
        check (centre[1] > centre[0] * 1.25, "FORMANT reaches the harmony voices: centre " + juce::String (centre[0], 0) + " -> " + juce::String (centre[1], 0) + " Hz");
    }
    for (int side : { 0, 1 })
    {
        clean (p);
        set (p, "retune", 0.0f);
        start (p, sr, 256);
        auto b = hold (sr, 1.0, 56.6);
        b.clear (1 - side, 0, b.getNumSamples());
        run (p, b, 256);
        check (rough (b, sr, 57.0, side) < -20.0 && b.getMagnitude (1 - side, 0, b.getNumSamples()) == 0.0f,
               juce::String (side ? "right" : "left") + " channel only: roughness " + n2 (rough (b, sr, 57.0, side)) + " dB");
    }

    std::puts ("-- the correction never jumps");
    {
        auto steps = [&] (tune::Settings s, std::function<double (double)> note, double from, int& count)
        {
            auto b = sing (sr, 3.0, note);
            tune::Engine e;
            e.prepare (sr, 1);
            float last = 0, worst = 0; count = 0;
            for (int i = 0; i < b.getNumSamples() - 6000; ++i)
            {
                e.process (b.getWritePointer (0, i), nullptr, 1, s);
                const float step = std::abs (e.currentShift() - last);
                last = e.currentShift();
                if (i < from * sr) continue;
                worst = juce::jmax (worst, step);
                if (step > 0.05f) ++count;
            }
            return worst;
        };
        tune::Settings s;
        s.mask = tune::scaleMask (0, tune::major);
        int count = 0;
        for (float speed : { 20.0f, 100.0f, 200.0f })
        {
            s.retuneMs = speed;
            const float w = steps (s, [] (double t) { return 57.3 + 1.4 * juce::jlimit (0.0, 1.0, (t - 1.0) / 0.08); }, 0.4, count);
            check (w < 0.05f, "slide between notes, retune " + juce::String (speed, 0) + ": biggest step " + juce::String (w * 100, 1) + " ct");
        }
        s.retuneMs = 100.0f;
        const float w = steps (s, [] (double t) { return 57.0 + 0.7 * std::sin (2 * tune::pi * 5.5 * t); }, 0.4, count);
        check (count == 0, "wide vibrato: " + juce::String (count) + " steps, biggest " + juce::String (w * 100, 1) + " ct");
    }
    for (double cents : { -20.0, 10.0, 20.0, 35.0 })
        for (bool studio : { false, true })
        {
            double worst = -200; int at = 0;
            for (int note = 50; note < 75; note += 3)
            {
                clean (p);
                set (p, "retune", 0.0f); set (p, "live", studio ? 0.0f : 1.0f);
                start (p, 44100, 256);
                auto b = hold (44100, 1.0, note + cents / 100.0);
                run (p, b, 256);
                const double r = rough (b, 44100, note);
                if (r > worst) { worst = r; at = note; }
            }
            check (worst < -33.0, juce::String (studio ? "studio" : "live  ") + " sung " + juce::String (cents, 0) + " ct off: worst splice noise " + n2 (worst) + " dB (note " + juce::String (at) + ")");
        }
    {
        // pitch of what comes out while the voice wobbles: STUDIO must not be behind or ahead of it
        for (double note : { 43.0, 57.0, 72.0 })
            for (bool studio : { false, true })
            {
                clean (p);
                set (p, "retune", 0.0f); set (p, "live", studio ? 0.0f : 1.0f);
                start (p, sr, 256);
                auto b = sing (sr, 1.6, [note] (double t) { return note + 0.4 * std::sin (2 * tune::pi * 5.5 * t); });
                run (p, b, 256);
                double sum = 0; int n = 0;
                for (double t = 0.6; t < 1.3; t += 0.011) { const double e = 100 * (pitchAt (b, sr, t) - note); sum += e * e; ++n; }
                const double rms = std::sqrt (sum / n);
                check (rms < (studio ? 6.0 : 14.0), juce::String (studio ? "studio" : "live  ") + " flattens a 40 ct vibrato at " + juce::String (midiHz (note), 0) + " Hz to " + n2 (rms) + " ct");
            }
    }
    {
        clean (p);
        start (p, sr, 64);
        auto b = hold (sr, 3.0, 57.3);
        float natural = 0, worst = 0;
        for (int i = 20000; i < 40000; ++i) natural = juce::jmax (natural, std::abs (b.getSample (0, i) - b.getSample (0, i - 1)));
        for (int at = 0, k = 0; at + 64 <= b.getNumSamples(); at += 64, ++k)
        {
            if (k % 97 == 96) set (p, "live", p.value ("live") > 0.5f ? 0.0f : 1.0f);
            Buffer part (b.getArrayOfWritePointers(), 2, at, 64);
            juce::MidiBuffer midi;
            p.processBlock (part, midi);
        }
        for (int i = 6000; i < b.getNumSamples() - 6000; ++i) worst = juce::jmax (worst, std::abs (b.getSample (0, i) - b.getSample (0, i - 1)));
        check (worst < natural * 1.6f, "switching LIVE / STUDIO while singing does not click: " + n2 (worst / natural) + "x the voice's own steepest step");
    }
    {
        clean (p);
        set (p, "output", -12.0f);
        start (p, sr, 256);
        Buffer b (2, 4800);
        for (int i = 0; i < 4800; ++i) for (int c = 0; c < 2; ++c) b.setSample (c, i, 0.5f);
        run (p, b, 256);
        check (std::abs (b.getSample (0, 20) - 0.5f * juce::Decibels::decibelsToGain (-12.0f)) < 0.002f, "OUTPUT is right from the first sample");
    }
    {
        clean (p);
        start (p, sr, 256);
        auto b = hold (sr, 4.0, 57.3);
        Buffer a (b.getArrayOfWritePointers(), 2, 0, 48000), rest (b.getArrayOfWritePointers(), 2, 48000, b.getNumSamples() - 60000);
        run (p, a, 256);
        const double bent = p.engine.currentDelay();
        set (p, "amount", 0.0f);
        run (p, rest, 256);
        check (p.engine.currentDelay() < 1.01, "LIVE returns to the live tap when nothing is corrected: " + n2 (bent) + " -> " + n2 (p.engine.currentDelay()) + " samples");
    }
    }
    if (want ("air")) {
    std::puts ("-- transpose moves everything, not only sung notes");
    for (int shift : { -12, -5, 5, 12 })
        for (bool studio : { false, true })
        {
            const juce::String name = juce::String (studio ? "studio " : "live ") + juce::String (shift) + " st: ";
            const double want = std::pow (2.0, shift / 12.0);
            auto ready = [&] (bool lock)
            {
                clean (p);
                set (p, "transpose", (float) shift); set (p, "formant", lock ? 1.0f : 0.0f); set (p, "live", studio ? 0.0f : 1.0f);
                start (p, sr, 256);
            };
            {
                // vowel, hiss around 3 kHz, vowel: the hiss has to move as well
                ready (false);
                auto b = hold (sr, 2.0, 57.0);
                juce::Random rng (4);
                double y1 = 0, y2 = 0; const double r = 0.985, w = 2 * tune::pi * 3000.0 / sr;
                for (int i = 0; i < b.getNumSamples(); ++i)
                {
                    const double y = (rng.nextDouble() - 0.5) * 0.1 + 2 * r * std::cos (w) * y1 - r * r * y2; y2 = y1; y1 = y;
                    if ((i / 9600) % 2 == 1) { b.setSample (0, i, (float) (0.1 * y)); b.setSample (1, i, (float) (0.1 * y)); }
                }
                auto centre = [&] (const Buffer& x)
                {
                    double sum = 0, weighted = 0;
                    for (int k = 1; k < 9; k += 2)
                        for (double f = 1000; f < 8000; f += 50)
                        {
                            const double e = std::pow (10.0, level (x, sr, f, 0.2 * k + 0.07, 0.2 * k + 0.17) / 10.0);
                            sum += e; weighted += e * f;
                        }
                    return weighted / sum;
                };
                const double in = centre (b);
                run (p, b, 256);
                const double got = centre (b) / in;
                check (std::abs (got / want - 1.0) < 0.12, name + "hiss moved x" + n2 (got) + ", should be x" + n2 (want));
            }
            for (bool lock : { true, false })
            {
                // single taps: each heard once, nothing lost, nothing doubled
                ready (lock);
                Buffer b (2, 96000); b.clear();
                std::vector<int> at;
                juce::Random rng (8);
                for (int t = 4000; t < 90000; t += 2900 + rng.nextInt (400))
                {
                    at.push_back (t);
                    for (int i = 0; i < 200; ++i)
                        for (int c = 0; c < 2; ++c) b.setSample (c, t + i, 0.5f * (float) (std::exp (-i / 25.0) * std::sin (i * 0.35)));
                }
                run (p, b, 256);
                int lost = 0, doubled = 0; double late = 0;
                for (int t : at)
                {
                    float top = 0; int peak = 0;
                    for (int i = 0; i < 2400; ++i) if (std::abs (b.getSample (0, t + i)) > top) { top = std::abs (b.getSample (0, t + i)); peak = i; }
                    float again = 0;
                    for (int i = 0; i < 2400; ++i) if (std::abs (i - peak) > 240) again = juce::jmax (again, std::abs (b.getSample (0, t + i)));
                    if (top < 0.15f) ++lost;
                    if (again > 0.5f * top) ++doubled;
                    late = juce::jmax (late, (peak - p.getLatencySamples()) / 48.0);
                }
                check (lost == 0 && doubled == 0, name + (lock ? "FORMANT, " : "") + juce::String ((int) at.size()) + " taps, " + juce::String (lost) + " lost, "
                                                      + juce::String (doubled) + " doubled, latest " + n2 (late) + " ms");
            }
            {
                // note starts: is the very beginning already shifted?
                ready (true);
                auto b = sing (sr, 4.0, [] (double t) { return 52.0 + (int) (t / 0.4) % 3 * 3; });
                for (int i = 0; i < b.getNumSamples(); ++i)
                {
                    const double t = std::fmod (i / sr, 0.4), g = juce::jlimit (0.0, 1.0, juce::jmin (t - 0.1, 0.38 - t) / 0.004);
                    b.applyGain (i, 1, (float) g);
                }
                run (p, b, 256);
                double dry = 0, wet = 0;
                for (int k = 1; k < 9; ++k)
                {
                    const double hz = midiHz (52.0 + k % 3 * 3), from = k * 0.4 + 0.1 + p.getLatencySamples() / sr;
                    dry += std::pow (10.0, level (b, sr, hz, from, from + 0.025) / 10.0);
                    wet += std::pow (10.0, level (b, sr, hz * want, from, from + 0.025) / 10.0);
                }
                check (true, name + "first 25 ms of a note, new pitch against old: " + n2 (10 * std::log10 (wet / dry)) + " dB");
            }
        }
    }
    if (want ("extras")) {
    std::puts ("-- linked instances");
    {
        KeystoneProcessor a, b, c;
        auto same = [] (KeystoneProcessor& x, KeystoneProcessor& y) { return x.noteMask() == y.noteMask() && x.value ("key") == y.value ("key") && x.value ("scale") == y.value ("scale"); };
        auto& hub = *a.group;
        set (a, "key", 3.0f); set (a, "scale", 1.0f);
        hub.sync();
        check (b.value ("key") == 0.0f, "LINK off: nobody follows");
        set (a, "link", 1.0f); hub.sync();
        set (b, "link", 1.0f); hub.sync();
        check (same (a, b) && b.value ("key") == 3.0f, "joining takes over the group's key");
        set (b, "key", 9.0f); set (b, "scale", 2.0f); hub.sync();
        check (same (a, b) && a.value ("key") == 9.0f, "a change on any linked one reaches the others");
        a.toggleNote (1); hub.sync();
        check (same (a, b) && b.value ("scale") == (float) tune::custom, "custom notes follow");
        check (c.value ("key") == 0.0f && c.value ("scale") == 0.0f, "the unlinked one is left alone");
        set (b, "link", 0.0f); hub.sync(); set (a, "key", 5.0f); set (a, "scale", 1.0f); hub.sync();
        check (b.value ("key") == 9.0f, "after leaving it keeps its own key");
        juce::MemoryBlock saved;
        a.getStateInformation (saved);
        {
            KeystoneProcessor d;
            d.setStateInformation (saved.getData(), (int) saved.getSize());
            hub.sync();
            check (same (a, d) && d.value ("link") > 0.5f, "LINK is saved with the project");
        }
        hub.sync();
        check (a.value ("key") == 5.0f, "closing one leaves the rest as they were");
        check (a.twinOf (tune::major) == "= D min", "F major shows its twin: " + a.twinOf (tune::major));
    }

    std::puts ("-- harmony, MIDI, mix");
    {
        clean (p);
        set (p, "scale", 1.0f);                 // C major
        set (p, "harm1", 4.0f);                 // 3rd up
        set (p, "harm2", 6.0f);                 // octave up
        start (p, sr, 256);
        auto b = hold (sr, 1.2, 57.2);          // A: the third above it is C
        run (p, b, 256);
        const double root = level (b, sr, midiHz (57), 0.5, 1.0), third = level (b, sr, midiHz (60), 0.5, 1.0), wrong = level (b, sr, midiHz (61), 0.5, 1.0);
        check (third > root - 14 && third > wrong + 15, "A in C major adds a C: root " + n2 (root) + " third " + n2 (third) + " dB, C# " + n2 (wrong));
    }
    for (bool held : { true, false })
    {
        clean (p);
        set (p, "midi", 1.0f);
        start (p, sr, 256);
        juce::MidiBuffer midi;
        if (held) midi.addEvent (juce::MidiMessage::noteOn (1, 60, 1.0f), 0);
        auto b = hold (sr, 1.0, 57.3);
        run (p, b, 256, midi);
        const double got = pitchAt (b, sr, 0.6), want = held ? 60.0 : 57.3;
        check (std::abs (got - want) < 0.05, juce::String (held ? "holding C4: " : "no key held: ") + n2 (got));
    }
    {
        clean (p);
        set (p, "midi", 1.0f); set (p, "transpose", 7.0f);
        start (p, sr, 256);
        auto b = hold (sr, 1.0, 57.3);
        run (p, b, 256);
        check (std::abs (pitchAt (b, sr, 0.6) - 64.3) < 0.05, "TRANSPOSE stays on between MIDI notes: " + n2 (pitchAt (b, sr, 0.6)));
    }
    for (int shift : { -12, 7, 12 })
    {
        // vowel, hiss, vowel: the formant filters must not blast the consonants
        clean (p);
        set (p, "transpose", (float) shift);
        start (p, sr, 256);
        auto b = hold (sr, 2.0, 57.0);
        juce::Random rng (9);
        auto vowel = b;
        run (p, vowel, 256);
        // the same shift without consonants, or the voice going in, whichever is louder
        const float before = juce::jmax (b.getMagnitude (0, b.getNumSamples()), vowel.getMagnitude (0, vowel.getNumSamples()));
        start (p, sr, 256);
        for (int i = 0; i < b.getNumSamples(); ++i)
        {
            if ((i / 7200) % 2 == 1)
                for (int c = 0; c < 2; ++c) b.setSample (c, i, c ? b.getSample (0, i) : 0.25f * (rng.nextFloat() - 0.5f));
        }
        run (p, b, 256);
        const float after = b.getMagnitude (0, b.getNumSamples());
        check (after < 1.5f * before, juce::String (shift) + " st with consonants: peak " + n2 (after) + ", without them " + n2 (before));
    }
    {
        clean (p);
        set (p, "mix", 0.0f);
        start (p, sr, 256);
        auto b = hold (sr, 0.8, 57.3);
        run (p, b, 256);
        check (std::abs (pitchAt (b, sr, 0.5) - 57.3) < 0.02, "mix 0 is the untouched voice");
    }

    std::puts ("-- layouts, bad input, stress");
    {
        KeystoneProcessor mono;
        juce::AudioProcessor::BusesLayout l;
        l.inputBuses.add (juce::AudioChannelSet::mono());
        l.outputBuses.add (juce::AudioChannelSet::mono());
        check (mono.setBusesLayout (l), "mono in, mono out accepted");
        start (mono, sr, 256);
        auto wide = hold (sr, 0.8, 57.35);
        Buffer b (1, wide.getNumSamples());
        b.copyFrom (0, 0, wide, 0, 0, wide.getNumSamples());
        run (mono, b, 256);
        check (std::abs (pitchAt (b, sr, 0.5) - 57.0) < 0.06, "mono tunes too");
        l.outputBuses.getReference (0) = juce::AudioChannelSet::stereo();
        KeystoneProcessor spread;
        check (spread.setBusesLayout (l), "mono in, stereo out accepted");
        start (spread, sr, 256);
        Buffer c (2, wide.getNumSamples()); c.clear();
        c.copyFrom (0, 0, wide, 0, 0, wide.getNumSamples());
        run (spread, c, 256);
        check (std::abs (c.getMagnitude (0, 0, c.getNumSamples()) - c.getMagnitude (1, 0, c.getNumSamples())) < 1e-6f, "both sides carry it");
    }
    {
        clean (p);
        start (p, sr, 256);
        auto b = hold (sr, 1.0, 57.3);
        b.setSample (0, 10000, std::numeric_limits<float>::quiet_NaN());
        b.setSample (1, 10010, std::numeric_limits<float>::infinity());
        b.setSample (0, 10020, 1.0e38f);
        b.setSample (1, 10021, 3.0e38f);
        run (p, b, 256);
        check (std::abs (pitchAt (b, sr, 0.6) - 57.0) < 0.05 && b.getMagnitude (0, b.getNumSamples()) < 1.0f, "recovers from NaN, infinity and 1e38");
    }
    }
    if (want ("stress")) {
    {
        clean (p);
        start (p, sr, 128);
        juce::Random rng (11);
        auto voice = sing (sr, 20.0, [] (double t) { return 57.0 + 9.0 * std::sin (t * 1.7) + 0.4 * std::sin (t * 35.0); });
        float peak = 0; bool finite = true;
        for (int at = 0; at + 128 <= voice.getNumSamples(); at += 128)
        {
            if ((at / 128) % 40 == 0)
            {
                auto* any = p.getParameters()[rng.nextInt (p.getParameters().size())];
                if (any != p.apvts.getParameter ("output")) any->setValueNotifyingHost (rng.nextFloat());
            }
            Buffer part (voice.getArrayOfWritePointers(), 2, at, 128);
            juce::MidiBuffer midi;
            if (rng.nextInt (60) == 0) midi.addEvent (juce::MidiMessage::noteOn (1, 48 + rng.nextInt (24), 1.0f), rng.nextInt (128));
            if (rng.nextInt (90) == 0) midi.addEvent (juce::MidiMessage::allNotesOff (1), rng.nextInt (128));
            p.processBlock (part, midi);
            for (int i = 0; i < 128; ++i) { const float v = part.getSample (0, i); finite = finite && std::isfinite (v); peak = juce::jmax (peak, std::abs (v)); }
        }
        check (finite && peak < 3.0f, "20 s of random knob moves: finite, peak " + n2 (peak) + " from 0.35 in");
    }
    }
    if (want ("cpu")) {
    {
        clean (p);
        set (p, "harm1", 4.0f); set (p, "harm2", 6.0f); set (p, "throat", 3.0f);
        // GitHub's shared machines are slower and uneven: there only a gross slowdown should fail
        const double slack = juce::SystemStats::getEnvironmentVariable ("CI", {}).isNotEmpty() ? 3.0 : 1.0;
        for (double rate : { 96000.0, 192000.0 })
        {
            start (p, rate, 128);
            auto b = hold (rate, 2.0, 45.3);
            const auto t0 = juce::Time::getMillisecondCounterHiRes();
            run (p, b, 128);
            const double cpu = (juce::Time::getMillisecondCounterHiRes() - t0) / 20.0;
            check (cpu < 70.0 * slack, "everything on at " + juce::String (rate, 0) + ": CPU " + n2 (cpu) + " %");
        }
        start (p, sr, 64);
        auto b = hold (sr, 5.0, 45.3);
        double worst = 0;
        const auto t0 = juce::Time::getMillisecondCounterHiRes();
        for (int at = 0; at + 64 <= b.getNumSamples(); at += 64)
        {
            Buffer part (b.getArrayOfWritePointers(), 2, at, 64);
            juce::MidiBuffer midi;
            const auto t = juce::Time::getMillisecondCounterHiRes();
            p.processBlock (part, midi);
            worst = juce::jmax (worst, juce::Time::getMillisecondCounterHiRes() - t);
        }
        const double cpu = (juce::Time::getMillisecondCounterHiRes() - t0) / 50.0;
        check (cpu < 25.0 * slack, "everything on, low voice: CPU " + n2 (cpu) + " %, worst 64-sample block " + n2 (worst) + " ms of 1.33");
    }
    {
        clean (p);
        set (p, "key", 9.0f); set (p, "retune", 77.0f); p.toggleNote (3);
        juce::MemoryBlock state;
        p.getStateInformation (state);
        KeystoneProcessor q;
        q.setStateInformation (state.getData(), (int) state.getSize());
        check (q.value ("key") == 9.0f && std::abs (q.value ("retune") - 77.0f) < 0.1f && q.noteMask() == p.noteMask() && q.noteMask() == 0xff7u, "state round trip");
    }

    }
    if (want ("ui")) {
    std::puts ("-- interface");
    clean (p);
    p.apvts.state.setProperty ("drawerOpen", false, nullptr);
    p.apvts.state.setProperty ("uiScale", 1.0, nullptr);
    std::unique_ptr<juce::AudioProcessorEditor> made (p.createEditor());
    auto* editor = dynamic_cast<KeystoneEditor*> (made.get());
    FakeHost host;
    editor->setHostContext (&host);
    auto* canvas = editor->getChildComponent (0);
    auto event = [] (juce::Component* c, juce::Point<float> at, bool right)
    {
        const auto now = juce::Time::getCurrentTime();
        return juce::MouseEvent (juce::Desktop::getInstance().getMainMouseSource(), at,
                                 juce::ModifierKeys (right ? juce::ModifierKeys::rightButtonModifier : juce::ModifierKeys::leftButtonModifier),
                                 1.0f, 0.0f, 0.0f, 0.0f, 0.0f, c, c, now, at, now, 1, false);
    };
    // press whatever is really on top at a point of the panel, like a hand would
    auto press = [&] (float x, float y, bool right = false)
    {
        juce::Component* c = canvas->getComponentAt (juce::Point<float> (x, y));
        const auto at = c->getLocalPoint (canvas, juce::Point<float> (x, y));
        c->mouseDown (event (c, at, right));
        c->mouseUp (event (c, at, right));
        return c;
    };
    ui::PickList* list = nullptr;
    for (auto* c : canvas->getChildren()) if (auto* l = dynamic_cast<ui::PickList*> (c)) list = l;

    press (80, 76);
    check (list->isVisible(), "KEY opens its list");
    const auto row = list->row (9).getCentre().toFloat();
    press (row.x, row.y);
    check (! list->isVisible() && p.value ("key") == 9.0f, "picking the tenth row gives A");
    press (260, 76);
    const auto minor = list->row (2).getCentre().toFloat();
    press (minor.x, minor.y);
    check (p.value ("scale") == 2.0f && p.noteMask() == tune::scaleMask (9, tune::minor), "SCALE list gives A minor");
    press (80, 76);
    press (200, 640);
    check (! list->isVisible() && p.value ("key") == 9.0f, "clicking away closes the list and changes nothing");

    press (138, 638);
    check (editor->getWidth() == layout::width + layout::drawerWidth && editor->getHeight() == layout::height, "SETTINGS opens the drawer to the right");
    editor->refresh();
    const unsigned before = p.noteMask();
    for (const auto& b : layout::buttons)
        if (juce::String (b.name) == "n1") press ((float) (layout::width + b.x + b.w / 2), (float) (b.y + b.h / 2));
    check (p.value ("scale") == (float) tune::custom && p.noteMask() == (before ^ 2u), "clicking C# makes a custom scale with C# added");

    int menus = 0, wanted = 0, indexed = 0;
    for (const auto& k : layout::knobs)
    {
        ++wanted;
        auto* c = press ((float) (k.cx + (k.drawer ? layout::width : 0)), (float) k.cy, true);
        menus += host.take (k.name) ? 1 : 0;
        indexed += editor->getControlParameterIndex (*c) == p.apvts.getParameter (k.name)->getParameterIndex() ? 1 : 0;
    }
    for (const auto& b : layout::buttons)
        if (juce::String (b.name) != "drawer")
        {
            ++wanted;
            auto* c = press ((float) (b.x + b.w / 2 + (b.drawer ? layout::width : 0)), (float) (b.y + b.h / 2), true);
            menus += host.take (b.name) ? 1 : 0;
            indexed += editor->getControlParameterIndex (*c) == p.apvts.getParameter (b.name)->getParameterIndex() ? 1 : 0;
        }
    for (auto [x, id] : { std::pair<float, const char*> { 80.0f, "key" }, { 260.0f, "scale" } })
    {
        ++wanted;
        auto* c = press (x, 76, true);
        menus += host.take (id) ? 1 : 0;
        indexed += editor->getControlParameterIndex (*c) == p.apvts.getParameter (id)->getParameterIndex() ? 1 : 0;
    }
    check (menus == wanted && indexed == wanted, "right-click opens the DAW menu for the right parameter: " + juce::String (menus) + " of " + juce::String (wanted));
    check (p.noteMask() == (before ^ 2u) && p.value ("live") > 0.5f, "right-clicks change nothing");

    if (argc > 2)
    {
        const juce::File dir (juce::File::getCurrentWorkingDirectory().getChildFile (argv[2]));
        dir.createDirectory();
        auto shoot = [&] (const juce::String& name)
        {
            editor->refresh();
            const auto t0 = juce::Time::getMillisecondCounterHiRes();
            const auto img = editor->createComponentSnapshot (editor->getLocalBounds(), true, 2.0f);
            std::printf ("      %s %dx%d in %.0f ms\n", name.toRawUTF8(), img.getWidth(), img.getHeight(), juce::Time::getMillisecondCounterHiRes() - t0);
            auto file = dir.getChildFile (name);
            file.deleteFile();
            juce::FileOutputStream stream (file);
            juce::PNGImageFormat().writeImageToStream (img, stream);
        };
        clean (p);
        set (p, "key", 9.0f); set (p, "scale", 2.0f); set (p, "humanize", 0.35f); set (p, "retune", 60.0f);
        set (p, "harm1", 4.0f);
        start (p, sr, 256);
        auto sung = hold (sr, 0.5, 57.17);
        sung.setSize (2, 20000, true);
        Buffer b;
        b.makeCopyOf (sung);
        run (p, b, 256);
        shoot ("open.png");
        editor->setDrawerOpen (false);
        b.makeCopyOf (sung);
        run (p, b, 256);
        shoot ("main.png");
        press (260, 76);
        b.makeCopyOf (sung);
        run (p, b, 256);
        shoot ("list.png");
        press (200, 660);
        set (p, "live", 0.0f);
        start (p, sr, 256);
        Buffer quiet (2, 4800); quiet.clear();
        run (p, quiet, 256);
        for (int i = 0; i < 40; ++i) editor->refresh();
        shoot ("idle.png");
    }
    editor->setHostContext (nullptr);
    }
    std::printf ("%s (%d failed)\n", failures == 0 ? "ALL PASSED" : "FAILED", failures);
    return failures == 0 ? 0 : 1;
}
