// Keystone pitch engine.  No JUCE: tests/engine_test.cpp drives it directly.
//
//   input -> delay line -> pitch-synchronous read head -> (big shifts and THROAT only:
//            take the shifted formants off, put the wanted ones on) -> out
//
// Everything is causal.  In LIVE mode the read head rests one sample behind the input and only
// falls further back (up to one pitch period) while it is actually bending a held note.
#pragma once
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <vector>

namespace tune
{
constexpr double pi = 3.14159265358979323846;

//======================================================================== scales
enum Scale { chromatic, major, minor, harmonicMinor, melodicMinor, dorian, mixolydian,
             majorPent, minorPent, blues, custom, numScales };

inline unsigned scaleMask (int key, int scale)
{
    static constexpr unsigned degrees[numScales] = {
        0xfff,
        0b101010110101, 0b010110101101, 0b100110101101, 0b101010101101, 0b011010101101,
        0b011010110101, 0b001010010101, 0b010010101001, 0b010011101001, 0xfff };
    const unsigned d = degrees[std::clamp (scale, 0, numScales - 1)];
    const int k = ((key % 12) + 12) % 12;
    return ((d << k) | (d >> (12 - k))) & 0xfff;
}

inline bool inMask (int note, unsigned mask) { return (mask >> (((note % 12) + 12) % 12)) & 1u; }

/** Nearest allowed note to a fractional MIDI note, or -1000 if nothing is allowed. */
inline int nearestNote (float note, unsigned mask)
{
    int best = -1000;
    float bestDist = 1.0e9f;
    for (int n = (int) std::floor (note) - 12; n <= (int) std::floor (note) + 13; ++n)
        if (inMask (n, mask) && std::abs ((float) n - note) < bestDist)
        {
            bestDist = std::abs ((float) n - note);
            best = n;
        }
    return best;
}

/** `steps` scale degrees above (below if negative) `note`. */
inline int scaleStep (int note, int steps, unsigned mask)
{
    if ((mask & 0xfff) == 0) return note;
    const int dir = steps > 0 ? 1 : -1;
    for (int left = std::abs (steps); left > 0; --left)
        do note += dir; while (! inMask (note, mask));
    return note;
}

inline float harmonyShift (int note, int steps, unsigned mask)
{
    if (std::abs (steps) == 7) return steps > 0 ? 12.0f : -12.0f;
    return (float) (scaleStep (note, steps, mask) - note);
}

/** Retune knob (ms) to a one-pole time constant; 0 snaps. */
inline float retuneTauMs (float speedMs)
{
    const float n = std::max (0.0f, speedMs);
    return 0.88f * std::max (0.0f, 1.55f * n - 2.0f + 8.0f * std::exp (-n / 10.0f)) * n / (n + 1.0f);
}

//======================================================================== settings
struct Settings
{
    unsigned mask = 0xfff;
    unsigned harmonyMask = 0b101010110101;   // seven-note scale the harmony voices walk
    float retuneMs = 20.0f;
    float humanize = 0.0f;      // 0..1: keep the natural slides between notes, let long notes move
    float flex = 0.0f;          // 0..1: leave pitches far from a note alone
    float keepVibrato = 0.0f;   // 0..1
    float amount = 1.0f;
    float transpose = 0.0f;     // semitones
    float throat = 0.0f;        // formant shift, semitones
    float reference = 440.0f;
    bool formant = true;
    bool studio = false;
    bool midi = false;
    int range = 0;              // 0 auto, 1 low, 2 mid, 3 high
    int harmony[2] = { 0, 0 };  // scale steps, 0 = off, 7 = exactly an octave
    float harmonyLevel = 0.7f;
    float mix = 1.0f;
    float outputDb = 0.0f;
    uint64_t midiLow = 0, midiHigh = 0;   // held notes 0..63 / 64..127
};

/** What the meter shows. */
struct Reading
{
    bool voiced = false;
    float note = 0.0f;       // sung pitch, fractional MIDI
    int target = 0;
    float centsIn = 0.0f;    // sung pitch against the target
    float centsOut = 0.0f;   // after correction
    float hz = 0.0f;
};

//======================================================================== detector
/** YIN on a decimated copy, refined at full rate.  Uses only past samples. */
class Detector
{
public:
    struct Result { bool voiced = false; float period = 0.0f; float clarity = 1.0f; float age = 0.0f; };   // age: samples since the middle of the window

    void prepare (double sampleRate)
    {
        sr = sampleRate;
        dec = std::max (1, (int) std::lround (sr / 12000.0));
        const double w = 2.0 * pi * 1800.0 / sr, q = 0.7071, alpha = std::sin (w) / (2.0 * q), a0 = 1.0 + alpha;
        b0 = (float) ((1.0 - std::cos (w)) * 0.5 / a0);
        b1 = 2.0f * b0;
        a1 = (float) (-2.0 * std::cos (w) / a0);
        a2 = (float) ((1.0 - alpha) / a0);
        low.assign (size, 0.0f);
        full.assign (size, 0.0f);
        d.assign (2048, 0.0f);
        reset();
    }

    void reset()
    {
        std::fill (low.begin(), low.end(), 0.0f);
        std::fill (full.begin(), full.end(), 0.0f);
        z = {};
        lowPos = fullPos = phase = 0;
    }

    void push (float x)
    {
        for (int stage = 0; stage < 2; ++stage)
        {
            const float y = b0 * x + z[stage][0];
            z[stage][0] = b1 * x - a1 * y + z[stage][1];
            z[stage][1] = b0 * x - a2 * y;
            x = y;
        }
        full[(size_t) (fullPos++ & mask)] = x;
        if (++phase >= dec)
        {
            phase = 0;
            low[(size_t) (lowPos++ & mask)] = x;
        }
    }

    /** `hint` is the last period in samples (0 = searching). */
    Result analyse (float minHz, float maxHz, float hint, float searchClarity = 0.12f)
    {
        const double asr = sr / dec;
        const int tauMin = std::max (2, (int) (asr / maxHz));
        const int tauMax = std::min ((int) d.size() - 2, (int) (asr / minHz) + 1);

        Result r;
        if (hint > 0.0f)
        {
            const int window = std::clamp ((int) (2.4f * hint / (float) dec), (int) (0.008 * asr), 2 * tauMax);
            r = pass (window, tauMin, std::min (tauMax, std::max (window, (int) (1.6f * hint / (float) dec))), hint);
            if (r.voiced) return r;
        }
        // searching: short windows first, so a new note is caught as early as it can be
        for (int window : { (int) (0.010 * asr), (int) (0.020 * asr), 2 * tauMax })
        {
            r = pass (window, tauMin, std::min (tauMax, window), 0.0f);
            if (r.voiced && r.clarity < searchClarity) return r;
        }
        if (r.clarity >= searchClarity) r.voiced = false;
        return r;
    }

private:
    Result pass (int window, int tauMin, int tauMax, float hint)
    {
        Result r;
        if (tauMax <= tauMin + 2) return r;
        const int newest = lowPos - 1;
        auto at = [this] (int i) { return low[(size_t) (i & mask)]; };

        float energy = 0.0f;
        for (int j = 0; j < window; ++j) energy += at (newest - j) * at (newest - j);
        if (energy / (float) window < 0.0018f * 0.0018f) return r;

        float running = 0.0f;
        d[0] = 1.0f;
        for (int tau = 1; tau <= tauMax; ++tau)
        {
            float sum = 0.0f;
            for (int j = 0; j < window; ++j)
            {
                const float diff = at (newest - j) - at (newest - j - tau);
                sum += diff * diff;
            }
            running += sum;
            d[(size_t) tau] = running > 0.0f ? sum * (float) tau / running : 1.0f;
        }

        auto localMin = [&] (int t) { while (t + 1 <= tauMax && d[(size_t) t + 1] < d[(size_t) t]) ++t; return t; };

        int best = -1;
        for (int t = tauMin; t <= tauMax; ++t)
            if (d[(size_t) t] < 0.15f) { best = localMin (t); break; }
        if (best < 0)
        {
            best = tauMin;
            for (int t = tauMin + 1; t <= tauMax; ++t)
                if (d[(size_t) t] < d[(size_t) best]) best = t;
        }

        // stay with the pitch we were already following unless the new one is clearly better
        if (hint > 0.0f)
        {
            const int centre = (int) std::lround (hint / (float) dec);
            const int from = std::max (tauMin, centre - std::max (2, centre / 6));
            const int to = std::min (tauMax, centre + std::max (2, centre / 6));
            if (from < to)
            {
                int near = from;
                for (int t = from + 1; t <= to; ++t)
                    if (d[(size_t) t] < d[(size_t) near]) near = t;
                if (near > from && near < to && d[(size_t) near] < d[(size_t) best] + 0.1f)
                    best = near;
            }
        }
        if (best <= tauMin || best >= tauMax) return r;

        r.clarity = d[(size_t) best];
        r.voiced = r.clarity < 0.3f;
        if (! r.voiced) return r;

        const float a = d[(size_t) best - 1], b = d[(size_t) best], c = d[(size_t) best + 1];
        const float denom = a - 2.0f * b + c;
        const float frac = std::abs (denom) > 1.0e-9f ? 0.5f * (a - c) / denom : 0.0f;
        r.period = refine (((float) best + std::clamp (frac, -0.5f, 0.5f)) * (float) dec, window * dec);
        r.age = 0.5f * ((float) (window * dec) + r.period);
        return r;
    }

    float refine (float coarse, int window) const
    {
        const int centre = (int) std::lround (coarse), reach = dec + 1, newest = fullPos - 1;
        std::array<float, 72> e {};
        const int n = std::min (2 * reach + 1, (int) e.size());
        int best = 0;
        for (int i = 0; i < n; ++i)
        {
            const int tau = std::max (2, centre - reach + i);
            float sum = 0.0f, level = 1.0e-12f;
            for (int j = 0; j < window; ++j)
            {
                const float u = full[(size_t) ((newest - j) & mask)], v = full[(size_t) ((newest - j - tau) & mask)];
                sum += (u - v) * (u - v);
                level += u * u + v * v;
            }
            e[(size_t) i] = sum / level;
            if (e[(size_t) i] < e[(size_t) best]) best = i;
        }
        if (best == 0 || best == n - 1) return coarse;
        const float a = e[(size_t) best - 1], b = e[(size_t) best], c = e[(size_t) best + 1];
        const float denom = a - 2.0f * b + c;
        const float frac = std::abs (denom) > 1.0e-12f ? 0.5f * (a - c) / denom : 0.0f;
        return (float) (centre - reach + best) + std::clamp (frac, -0.5f, 0.5f);
    }

    static constexpr int size = 1 << 15, mask = size - 1;   // up to 384 kHz
    std::vector<float> low, full, d;
    std::array<std::array<float, 2>, 2> z {};
    float b0 = 0, b1 = 0, a1 = 0, a2 = 0;
    double sr = 48000.0;
    int dec = 4, lowPos = 0, fullPos = 0, phase = 0;
};

//======================================================================== envelope
constexpr int maxOrder = 144;

struct Envelope
{
    std::array<float, maxOrder> whiten {}, voice {};   // reflection coefficients
    float gain = 1.0f;
};

constexpr float preEmphasis = 0.9f;

/** Linear prediction of the vocal tract from 20 ms of voice. */
class Lpc
{
public:
    void prepare (double sampleRate)
    {
        sr = sampleRate;
        order = std::clamp ((int) (sr / 1000.0 * 0.75), 16, maxOrder);
        length = (int) (0.020 * sr);
        hist.assign (size, 0.0f);
        window.resize ((size_t) length);
        for (int i = 0; i < length; ++i)
            window[(size_t) i] = (float) (0.5 - 0.5 * std::cos (2.0 * pi * (i + 0.5) / length));
        fftSize = 1;
        while (fftSize < length + maxOrder) fftSize <<= 1;
        re.assign ((size_t) fftSize, 0.0f);
        im.assign ((size_t) fftSize, 0.0f);
        reset();
    }

    void reset() { std::fill (hist.begin(), hist.end(), 0.0f); pos = 0; }
    void push (float x) { hist[(size_t) (pos++ & mask)] = x; }
    int getOrder() const { return order; }

    int bins() const { return fftSize / 2 + 1; }

    /** Power spectrum of the last 20 ms (already pre-emphasised). */
    void spectrum (std::vector<float>& power)
    {
        std::fill (re.begin(), re.end(), 0.0f);
        std::fill (im.begin(), im.end(), 0.0f);
        for (int i = 0; i < length; ++i)
            re[(size_t) i] = hist[(size_t) ((pos - length + i) & mask)] * window[(size_t) i];
        fft (re, im, false);
        for (int k = 0; k < bins(); ++k)
            power[(size_t) k] = re[(size_t) k] * re[(size_t) k] + im[(size_t) k] * im[(size_t) k];
    }

    /** Filters that turn a voice whose spectrum was stretched by `have` into one stretched by `want`. */
    Envelope shape (const std::vector<float>& power, float have, float want, float f0)
    {
        Envelope env;
        std::array<double, maxOrder + 1> r {}, s {};
        const double errR = stretched (power, have, f0, r, env.whiten);
        const double errS = stretched (power, want, f0, s, env.voice);
        if (r[0] < 1.0e-9 || s[0] < 1.0e-9 || errR <= 0.0 || errS <= 0.0) return {};    // silence: flat
        env.gain = (float) std::clamp (std::sqrt (r[0] * errS / (errR * s[0])), 0.25, 4.0);
        return env;
    }

private:
    double stretched (const std::vector<float>& power, float warp, float f0, std::array<double, maxOrder + 1>& r, std::array<float, maxOrder>& k)
    {
        const int half = fftSize / 2;
        // the pre-emphasis is applied after the shift, so it must not be stretched along
        auto tilt = [this] (float bin) { return 1.0f + preEmphasis * preEmphasis - 2.0f * preEmphasis * (float) std::cos (2.0 * pi * bin / fftSize); };
        for (int i = 0; i <= half; ++i)
        {
            const float from = std::min ((float) half, (float) i / warp);
            const int a = (int) from, b = std::min (half, a + 1);
            const float v = power[(size_t) a] + (power[(size_t) b] - power[(size_t) a]) * (from - (float) a);
            re[(size_t) i] = v * tilt ((float) i) / tilt (from);
        }
        for (int i = 1; i < half; ++i) re[(size_t) (fftSize - i)] = re[(size_t) i];
        std::fill (im.begin(), im.end(), 0.0f);
        fft (re, im, true);
        for (int lag = 0; lag <= order; ++lag) r[(size_t) lag] = re[(size_t) lag];
        if (r[0] < 1.0e-9) return 0.0;
        blur = std::clamp (0.3f * f0 * warp, 40.0f, 500.0f);
        return levinson (r, k);
    }

    double levinson (std::array<double, maxOrder + 1>& r, std::array<float, maxOrder>& k) const
    {
        // a little bandwidth widening and a noise floor keep the filter tame
        for (int i = 1; i <= order; ++i)
        {
            const double w = 2.0 * pi * blur * i / sr;
            r[(size_t) i] *= std::exp (-0.5 * w * w);
        }
        r[0] *= 1.002;
        std::array<double, maxOrder + 1> a {}, prev {};
        double err = r[0];
        for (int i = 1; i <= order; ++i)
        {
            double acc = r[(size_t) i];
            for (int j = 1; j < i; ++j) acc += a[(size_t) j] * r[(size_t) (i - j)];
            const double ki = std::clamp (err > 0.0 ? -acc / err : 0.0, -0.998, 0.998);
            prev = a;
            a[(size_t) i] = ki;
            for (int j = 1; j < i; ++j) a[(size_t) j] = prev[(size_t) j] + ki * prev[(size_t) (i - j)];
            err *= 1.0 - ki * ki;
            k[(size_t) (i - 1)] = (float) ki;
        }
        return err;
    }

    void fft (std::vector<float>& r, std::vector<float>& i, bool inverse) const
    {
        const int n = fftSize;
        for (int a = 1, b = 0; a < n; ++a)
        {
            int bit = n >> 1;
            for (; b & bit; bit >>= 1) b ^= bit;
            b ^= bit;
            if (a < b) { std::swap (r[(size_t) a], r[(size_t) b]); std::swap (i[(size_t) a], i[(size_t) b]); }
        }
        for (int len = 2; len <= n; len <<= 1)
        {
            const double ang = 2.0 * pi / len * (inverse ? 1.0 : -1.0);
            const float wr = (float) std::cos (ang), wi = (float) std::sin (ang);
            for (int s = 0; s < n; s += len)
            {
                float cr = 1.0f, ci = 0.0f;
                for (int j = 0; j < len / 2; ++j)
                {
                    const size_t u = (size_t) (s + j), v = (size_t) (s + j + len / 2);
                    const float tr = r[v] * cr - i[v] * ci, ti = r[v] * ci + i[v] * cr;
                    r[v] = r[u] - tr; i[v] = i[u] - ti;
                    r[u] += tr; i[u] += ti;
                    const float nr = cr * wr - ci * wi;
                    ci = cr * wi + ci * wr;
                    cr = nr;
                }
            }
        }
        if (inverse)
            for (auto& v : r) v /= (float) n;
    }

    static constexpr int size = 1 << 13, mask = size - 1;   // 20 ms up to 384 kHz
    std::vector<float> hist, window, re, im;
    double sr = 48000.0, blur = 40.0;
    int order = 36, length = 960, pos = 0, fftSize = 1024;
};

//======================================================================== delay line + read head
struct Line
{
    static constexpr int size = 1 << 15, mask = size - 1;
    std::vector<float> data;
    int pos = 0;                          // index of the next write

    void prepare() { data.assign (size, 0.0f); pos = 0; }
    void clear() { std::fill (data.begin(), data.end(), 0.0f); pos = 0; }
    void push (float x) { data[(size_t) pos] = x; pos = (pos + 1) & mask; }

    float at (int delay) const { return data[(size_t) ((pos - 1 - delay) & mask)]; }   // 0 = newest

    float read (double delay) const       // Catmull-Rom; delay >= 1
    {
        const int i = (int) delay;
        const float f = (float) (delay - i);
        const float ym = at (i - 1), y0 = at (i), y1 = at (i + 1), y2 = at (i + 2);
        const float c1 = 0.5f * (y1 - ym), c2 = ym - 2.5f * y0 + 2.0f * y1 - 0.5f * y2;
        const float c3 = 0.5f * (y2 - ym) + 1.5f * (y0 - y1);
        return ((c3 * f + c2) * f + c1) * f + y0;
    }
};

/** One reader of the delay line.  Moves at (1 - ratio) and hops back by whole periods. */
struct Head
{
    double delay = 1.0, old = 1.0;
    float fade = 1.0f, fadeStep = 0.0f, match = 1.0f;

    void park (double at) { delay = old = at; fade = 1.0f; }

    bool fading() const { return fade < 1.0f; }

    /** Jump near `target`, to the spot whose recent past looks most like ours.
        The lag is found on whole samples, then refined between them: half a sample of slip is
        already audible as dullness in the top octave. */
    void splice (const Line& line, double target, float period, float length)
    {
        const int reach = std::clamp ((int) (period / 10.0f), 2, 40);
        const int m = std::clamp ((int) period, 48, 384);
        const int here = (int) delay, middle = (int) std::lround (target - delay);
        std::array<float, 83> score {};
        int best = -1;
        for (int i = 0; i <= 2 * reach; ++i)
        {
            const int lag = middle - reach + i, there = here + lag;
            score[(size_t) i] = -2.0f;
            if (there < 0 || delay + lag < 1.0) continue;
            float ab = 0.0f, aa = 1.0e-12f, bb = 1.0e-12f;
            for (int k = 0; k < m; ++k)
            {
                const float x = line.at (here + k), y = line.at (there + k);
                ab += x * y; aa += x * x; bb += y * y;
            }
            if (aa < 1.0e-9f || bb < 1.0e-9f) continue;            // silence: nothing to line up
            score[(size_t) i] = ab / std::sqrt (aa * bb);
            if (best < 0 || score[(size_t) i] > score[(size_t) best]) best = i;
        }
        double to = std::max (1.0, target);
        match = 0.0f;
        if (best >= 0)
        {
            double lag = middle - reach + best;
            if (best > 0 && best < 2 * reach && score[(size_t) best - 1] > -2.0f)
            {
                const float l = score[(size_t) best - 1], c = score[(size_t) best], r = score[(size_t) best + 1];
                const float denom = l - 2.0f * c + r;
                if (denom < -1.0e-9f) lag += std::clamp (0.5f * (l - r) / denom, -0.5f, 0.5f);
            }
            to = std::max (1.0, delay + lag);
            match = std::clamp (score[(size_t) best], 0.0f, 1.0f);
        }
        old = delay;
        delay = to;
        fade = 0.0f;
        fadeStep = 1.0f / std::max (16.0f, length);
    }

    /** Same job for sound without a pitch (consonants, breath, taps).  Hops are short and land
        wherever the waveform fits best.  `onset` is how far back the last attack lies: it must be
        heard exactly once, so never jump over it and never replay it. */
    void moveLoose (const Line& line, double rate, double low, double onset, int stride)
    {
        delay = std::max (1.0, delay + rate);
        if (fading())
        {
            old = std::max (1.0, old + rate);
            fade = std::min (1.0f, fade + fadeStep);
            return;
        }
        const double ms = 48.0 * stride, speed = std::abs (rate);
        double longest = 9.0 * ms, shortest = 3.0 * ms;
        const double fadeLength = 2.2 * ms / std::max (1.0, speed);
        if (rate < 0.0)
        {
            if (delay >= low + speed * fadeLength) return;
            if (onset > delay && onset - ms < delay + longest)
            {
                longest = std::max (0.7 * ms, onset - 0.7 * ms - delay);
                shortest = std::min (shortest, 0.7 * longest);
            }
            hop (line, shortest, longest, std::min (fadeLength, 0.75 * shortest / std::max (1.0, speed)), stride);
        }
        else if (rate > 0.0)
        {
            const double spare = delay - low - 2.0 - speed * fadeLength;
            if (spare < 6.0 * ms) return;
            if (onset < delay + ms && onset > delay - 9.0 * ms && spare < 20.0 * ms) return;    // attack still to come: wait
            hop (line, -std::min (longest, spare), -shortest, fadeLength, stride);
        }
    }

    void hop (const Line& line, double from, double to, double length, int stride)
    {
        const int here = (int) delay, a = (int) std::lround (from), b = std::max (a, (int) std::lround (to));
        float top = -2.0f;
        int lag = (a + b) / 2;
        for (int l = a; l <= b; l += stride)
        {
            if (here + l < 1) continue;
            float ab = 0.0f, aa = 1.0e-12f, bb = 1.0e-12f;
            for (int k = 0; k < 160 * stride; k += stride)
            {
                const float x = line.at (here + k), y = line.at (here + l + k);
                ab += x * y; aa += x * x; bb += y * y;
            }
            if (aa < 1.0e-9f || bb < 1.0e-9f) continue;
            const float score = ab / std::sqrt (aa * bb);
            if (score > top) { top = score; lag = l; }
        }
        old = delay;
        delay = std::max (1.0, delay + lag);
        match = std::clamp (top, 0.0f, 1.0f);
        fade = 0.0f;
        fadeStep = 1.0f / (float) std::max (16.0, length);
    }

    /** Advance one sample, keeping the delay between `low` and about `low + period`. */
    void move (const Line& line, double rate, double low, float period)
    {
        delay = std::max (1.0, delay + rate);
        if (fading())
        {
            old = std::max (1.0, old + rate);
            fade = std::min (1.0f, fade + fadeStep);
            return;
        }
        // short enough that the outgoing position never runs into "now", and that a big shift
        // still wins more ground with each hop than it spends on the fade
        const double speed = std::abs (rate);
        const float length = std::min (period * 0.75f, 480.0f) / std::max (1.0f, (float) speed);
        if (rate < 0.0 && delay < low + speed * length)
            splice (line, delay + period, period, length);
        else if (rate > 0.0 && delay > low + period + 2.0 + speed * length)
            splice (line, delay - period, period, length);
    }

    /** Weights of the outgoing and incoming positions (flat level whether they match or not). */
    void weights (float& out, float& in) const
    {
        if (! fading()) { out = 0.0f; in = 1.0f; return; }
        const float w = 0.5f - 0.5f * (float) std::cos (pi * fade);
        const float a = 1.0f - w, norm = std::sqrt (std::max (1.0e-3f, a * a + w * w + 2.0f * a * w * match));
        out = a / norm;
        in = w / norm;
    }

    /** Back to `home` without hopping. */
    void drift (double home)
    {
        const double step = std::clamp (home - delay, -0.002, 0.002);
        delay += step;
        if (fading())
        {
            old = std::max (1.0, old + step);
            fade = std::min (1.0f, fade + fadeStep);
        }
    }

    double effective() const { return fading() ? old + (delay - old) * fade : delay; }
};

//======================================================================== engine
class Engine
{
public:
    static constexpr int frames = 128;          // envelope history
    static constexpr int tracks = 512;          // pitch history

    /** Reported latency: nothing in LIVE, 25 ms of look-ahead in STUDIO. */
    static int latencySamples (double sampleRate, bool studio) { return studio ? (int) std::lround (0.025 * sampleRate) : 0; }

    void prepare (double sampleRate, int channels)
    {
        sr = sampleRate;
        numChannels = std::clamp (channels, 1, 2);
        const int fast = std::max (1, (int) std::lround (sr / 48000.0));
        hop = 64 * fast;                        // pitch analysis every 1.3 ms at any rate
        envHop = 128 * fast;
        detector.prepare (sr);
        lpc.prepare (sr);
        for (auto& l : input) l.prepare();
        guide.prepare();
        spectra.assign (frames, std::vector<float> ((size_t) lpc.bins(), 0.0f));
        track.assign (tracks, {});
        reset();
    }

    void reset()
    {
        detector.reset();
        lpc.reset();
        for (auto& l : input) l.clear();
        guide.clear();
        for (auto& sp : spectra) std::fill (sp.begin(), sp.end(), 0.0f);
        std::fill (track.begin(), track.end(), Track {});
        for (auto& v : voices) v = {};
        voices[0].gain = 1.0f;
        preMono = fastLevel = slowLevel = 0.0f;
        onsetAt = -1000000;
        wasAttack = false;
        time = 0;
        period = 240.0f;
        hint = 0.0f;
        corr = centre = move = wantCentre = wantMove = 0.0f;
        centreCoef = moveCoef = 0.0f;
        weight = wantWeight = 1.0f;
        weightCoef = (float) (1.0 - std::exp (-1.0 / (0.02 * sr)));
        target = noteTarget = -1000;
        noteAge = stableRun = lockAge = histCount = histPos = slopePos = slopeFill = 0;
        locked = false;
        turns = 0; heading = 0; extreme = lastExtreme = 0.0f;
        wet = 0.0f;
        dropout = leaps = 0;
        voicedNow = false;
        reading = {};
    }

    int leapHops = 4;
    float searchClarity = 0.12f;
    float prediction = 1.0f;                    // how much of the slope to trust

    const Reading& getReading() const { return reading; }
    /** How far behind the input the output currently is, in samples (for tests and meters). */
    double currentDelay() const { return (1.0f - wet) * base + wet * voices[0].head.effective(); }

    /** Correction applied right now, in semitones. */
    float currentShift() const { return corr; }

    /** In place.  `right` may be null for mono. */
    void process (float* left, float* right, int numSamples, const Settings& s)
    {
        if (spectra.empty()) return;
        const int chans = right != nullptr ? numChannels : 1;
        const int newBase = std::max (1, latencySamples (sr, s.studio));
        if (time == 0) { base = newBase; duck = 1.0f; for (auto& v : voices) v.head.park (base); }

        const float wetStep = (float) (1.0 / (0.003 * sr));
        const float gainSmooth = (float) (1.0 - std::exp (-1.0 / (0.01 * sr)));
        const float loudSmooth = (float) (1.0 - std::exp (-1.0 / (0.004 * sr)));
        const float outGain = std::pow (10.0f, s.outputDb / 20.0f);
        const bool moving = std::abs (s.throat) > 0.02f;
        const float throat = std::pow (2.0f, s.throat / 12.0f);

        const float fastCoef = (float) (1.0 - std::exp (-1.0 / (0.0005 * sr))), slowCoef = (float) (1.0 - std::exp (-1.0 / (0.015 * sr)));
        const float duckStep = (float) (1.0 / (0.005 * sr));
        if (time == 0) { mixNow = s.mix; gainNow = outGain; }

        for (int n = 0; n < numSamples; ++n)
        {
            // LIVE <-> STUDIO moves everything 25 ms: dip to silence for a moment instead of clicking
            duck = std::clamp (duck + (newBase != base ? -duckStep : duckStep), 0.0f, 1.0f);
            if (newBase != base && duck <= 0.0f)
            {
                base = newBase;
                for (auto& v : voices) v.head.park (base);
            }
            // anything this loud (or not a number) is a fault upstream, not a voice
            auto sane = [] (float v) { return std::abs (v) < 1.0e3f ? v : 0.0f; };
            float x[2] = { sane (left[n]), 0.0f };
            x[1] = chans > 1 ? sane (right[n]) : x[0];
            const float mono = 0.5f * (x[0] + x[1]);
            mixNow += (s.mix - mixNow) * gainSmooth;
            gainNow += (outGain - gainNow) * gainSmooth;

            detector.push (mono);
            lpc.push (mono - preEmphasis * preMono);
            preMono = mono;

            guide.push (mono);
            for (int c = 0; c < chans; ++c) input[c].push (x[c]);
            if (time % envHop == 0)
                lpc.spectrum (spectra[(size_t) ((time / envHop) % frames)]);

            if (time % hop == 0)
                analysePitch (s);

            // ---- correction glides toward its goal
            centre = wantCentre + (centre - wantCentre) * centreCoef;
            move = wantMove + (move - wantMove) * moveCoef;
            weight += (wantWeight - weight) * weightCoef;
            corr = std::clamp ((centre + move) * weight, -12.0f, 12.0f);

            // ---- read heads
            // TRANSPOSE and THROAT belong to the whole performance: consonants and breath move along,
            // otherwise every note edge is a jump between two different voices
            const bool use = voicedNow || moving || std::abs (s.transpose) > 0.02f;

            // attacks: the last half millisecond far louder than the 15 ms around it
            fastLevel += (mono * mono - fastLevel) * fastCoef;
            slowLevel += (mono * mono - slowLevel) * slowCoef;
            const bool attack = fastLevel > 6.0f * slowLevel + 1.0e-7f;
            if (attack && ! wasAttack) onsetAt = time;
            wasAttack = attack;
            if (wet <= 0.0f && ! use)
                for (auto& v : voices) v.head.park (base);
            wet = std::clamp (wet + (use ? wetStep : -wetStep), 0.0f, 1.0f);

            const float p = std::clamp (period, (float) (sr / 1500.0), (float) (sr / 50.0));
            const double low = s.studio ? std::max (1.0, base - 0.5 * p) : 1.0;

            std::array<float, 2> sum {};
            for (int i = 0; i < 3; ++i)
            {
                Voice& v = voices[(size_t) i];
                if (i > 0)
                {
                    v.gain += ((s.harmony[i - 1] != 0 && voicedNow ? s.harmonyLevel : 0.0f) - v.gain) * gainSmooth;
                    if (v.gain < 1.0e-4f) { v.head.park (voices[0].head.delay); v.blend = 0.0f; continue; }
                }
                const float total = corr + s.transpose + v.shift;
                const float ratio = std::pow (2.0f, total / 12.0f);
                if (use)
                {
                    if (std::abs (total) < 0.02f) v.head.drift (base);       // in tune: ease back to the live tap
                    else if (voicedNow) v.head.move (guide, 1.0 - ratio, low, p);
                    else v.head.moveLoose (guide, 1.0 - ratio, low, (double) (time - onsetAt), hop / 64);
                }

                // Ordinary tuning moves formants by a few percent at most: leave the voice alone and
                // only bring the filters in for big shifts, where it matters.
                const float wantBlend = moving ? 1.0f : s.formant ? std::clamp ((std::abs (total) - 1.5f) / 1.0f, 0.0f, 1.0f) : 0.0f;
                v.blend += (wantBlend - v.blend) * gainSmooth;
                const bool filtering = wantBlend > 0.0f || v.blend >= 1.0e-4f;
                if (! filtering) v.blend = 0.0f;

                std::array<float, maxOrder> white, tract;
                float g = 1.0f;
                if (filtering && wet > 0.0f)
                {
                    const int phase = (int) ((time + i * envHop / 4) % envHop);
                    if (phase == 0 || ! v.primed)
                    {
                        // the frame whose middle is closest to the audio being read
                        const long long at = std::min (time, time - (long long) v.head.effective() + (long long) (0.010 * sr));
                        const auto& power = spectra[(size_t) ((std::max<long long> (0, at) / envHop) % frames)];
                        const auto next = lpc.shape (power, ratio, s.formant ? throat : ratio * throat, (float) (sr / p));
                        v.from = v.primed ? v.to : next;
                        v.to = next;
                        if (! v.primed) { v.white = {}; v.tract = {}; v.pre = {}; v.post = {}; v.loudIn = {}; v.loudOut = {}; }
                        v.primed = true;
                    }
                    const float f = (float) phase / (float) envHop;
                    for (int j = 0; j < lpc.getOrder(); ++j)
                    {
                        const auto q = (size_t) j;
                        white[q] = v.from.whiten[q] + (v.to.whiten[q] - v.from.whiten[q]) * f;
                        tract[q] = v.from.voice[q] + (v.to.voice[q] - v.from.voice[q]) * f;
                    }
                    g = v.from.gain + (v.to.gain - v.from.gain) * f;
                }
                else
                    v.primed = false;

                for (size_t c = 0; c < (size_t) chans; ++c)
                {
                    float y = readHead (input[c], v.head);
                    if (v.primed)
                    {
                        const float bare = whitenStep (v.white[c], y - preEmphasis * v.pre[c], white);
                        v.pre[c] = y;
                        v.post[c] = tractStep (v.tract[c], bare * g, tract) + preEmphasis * v.post[c];
                        // on a consonant the filters may still describe the vowel before it: never let
                        // them come out more than 4 dB louder than what went in
                        v.loudIn[c] = std::max (v.loudIn[c] + (y * y - v.loudIn[c]) * loudSmooth, 0.1f * y * y);   // let attacks through
                        v.loudOut[c] = std::max (v.loudOut[c] + (v.post[c] * v.post[c] - v.loudOut[c]) * loudSmooth,
                                                 0.25f * v.post[c] * v.post[c]);
                        const float limit = 2.5f * v.loudIn[c] + 1.0e-9f;
                        const float hold = v.loudOut[c] > limit ? std::sqrt (limit / v.loudOut[c]) : 1.0f;
                        y += (v.post[c] * hold - y) * v.blend;
                    }
                    sum[c] += y * v.gain;
                }
            }

            for (int c = 0; c < chans; ++c)
            {
                const float dry = input[c].at (base);
                float y = dry + (sum[(size_t) c] - dry) * wet;
                y = (dry + (y - dry) * mixNow) * gainNow * duck;
                (c == 0 ? left : right)[n] = std::isfinite (y) ? y : 0.0f;
            }
            ++time;
        }
    }

private:
    struct Voice
    {
        Head head;
        float gain = 0.0f, shift = 0.0f, blend = 0.0f;
        Envelope from, to;
        std::array<std::array<float, maxOrder>, 2> white {}, tract {};      // filter memories
        std::array<float, 2> pre {}, post {}, loudIn {}, loudOut {};
        bool primed = false;
    };

    struct Track { bool voiced = false; float period = 240.0f, note = 0.0f, hz = 0.0f, age = 0.0f; int target = -1000; };
    static constexpr int slopeLength = 15, quick = 6;

    static float readHead (const Line& line, const Head& h)
    {
        float out, in;
        h.weights (out, in);
        return out != 0.0f ? out * line.read (h.old) + in * line.read (h.delay) : line.read (h.delay);
    }

    float whitenStep (std::array<float, maxOrder>& z, float x, const std::array<float, maxOrder>& k) const
    {
        const int order = lpc.getOrder();
        float f = x, b = x;
        for (int i = 0; i < order; ++i)
        {
            const float prev = z[(size_t) i];
            z[(size_t) i] = b;
            const float nf = f + k[(size_t) i] * prev;
            b = prev + k[(size_t) i] * f;
            f = nf;
        }
        return f;
    }

    float tractStep (std::array<float, maxOrder>& z, float e, const std::array<float, maxOrder>& k) const
    {
        const int order = lpc.getOrder();
        float f = e;
        for (int i = order - 1; i >= 0; --i)
        {
            f -= k[(size_t) i] * z[(size_t) i];
            if (i + 1 < order) z[(size_t) i + 1] = z[(size_t) i] + k[(size_t) i] * f;
        }
        z[0] = f;
        return f;
    }

    void analysePitch (const Settings& s)
    {
        static constexpr float ranges[4][2] = { { 65.0f, 1200.0f }, { 55.0f, 450.0f }, { 90.0f, 700.0f }, { 170.0f, 1300.0f } };
        const auto& range = ranges[std::clamp (s.range, 0, 3)];
        const float dt = (float) (hop / sr);

        auto found = detector.analyse (range[0], range[1], hint, searchClarity);
        // a sudden leap is far more often a mistake than a singer: make it prove itself for 5 ms
        if (found.voiced && hint > 0.0f && std::abs (std::log2 (found.period / hint)) > 0.3f)
        {
            if (++leaps < leapHops) found.voiced = false;
            else leaps = 0;
        }
        else
            leaps = 0;
        Track t = track[(size_t) ((time / hop + tracks - 1) % tracks)];
        if (found.voiced)
        {
            dropout = 0;
            hint = found.period;
            t.period = found.period;
            t.age = found.age;
            t.hz = (float) (sr / found.period);
            const float note = 69.0f + 12.0f * std::log2 (t.hz / s.reference);
            const bool fresh = ! t.voiced;
            t.note = note;
            t.voiced = true;

            int wanted = -1000;
            if (s.midi)
            {
                float bestDist = 1.0e9f;
                for (int i = 0; i < 128; ++i)
                {
                    const uint64_t bits = i < 64 ? s.midiLow : s.midiHigh;
                    if (((bits >> (i & 63)) & 1u) != 0 && std::abs ((float) i - note) < bestDist)
                    {
                        bestDist = std::abs ((float) i - note);
                        wanted = i;
                    }
                }
            }
            else
            {
                wanted = nearestNote (note, s.mask);
                // don't flap between two notes when the voice sits halfway; slower retune holds on longer
                const float stick = 0.15f + 0.2f * std::min (1.0f, s.retuneMs / 100.0f);
                if (! fresh && t.target > -1000 && inMask (t.target, s.mask)
                    && std::abs (note - (float) t.target) <= std::abs (note - (float) wanted) + stick)
                    wanted = t.target;
            }
            t.target = wanted;
        }
        else if (++dropout > (int) (0.008 * sr / hop))     // ride over very short gaps
        {
            t.voiced = false;
            t.target = -1000;
            hint = 0.0f;
        }
        track[(size_t) ((time / hop) % tracks)] = t;

        // STUDIO hears ahead: use the reading whose middle is closest to the audio about to be played
        int back = 0;
        if (s.studio)
        {
            float nearest = 1.0e9f;
            const float playing = (float) voices[0].head.effective();
            for (int k = 0; k * hop <= base; ++k)
            {
                const Track& past = track[(size_t) ((time / hop - k + tracks) % tracks)];
                const float off = std::abs ((float) (k * hop) + past.age + 0.5f * (float) hop - playing);
                if (off < nearest) { nearest = off; back = k; }
            }
        }
        const Track& use = track[(size_t) ((time / hop - back + tracks) % tracks)];
        correct (use, s, dt);
    }

    /** Where the correction is heading.
        Two parts: the CENTRE of the note is pulled in quickly as soon as the voice settles, and
        RETUNE SPEED only governs the movement around it (slides, wobble, vibrato).  Speed 0 makes
        both instant, which is the hard-tune sound.
        HUMANIZE keeps what the singer does between notes (slides, scoops) and loosens the hold on
        long ones; the note itself still lands in tune. */
    void correct (const Track& use, const Settings& s, float dt)
    {
        const bool was = voicedNow;
        voicedNow = use.voiced;
        const float tauR = retuneTauMs (s.retuneMs) * 0.001f;
        const float h = std::clamp (s.humanize, 0.0f, 1.0f);
        const float slideTau = 0.1f * h * h / (1.02f - h);      // 0, 12 ms at 30 %, 48 ms at half, "never" at full
        auto coefFor = [this] (float tau) { return tau > 0.0f ? (float) std::exp (-1.0 / (tau * sr)) : 0.0f; };

        if (! use.voiced)
        {
            target = -1000;
            wantCentre = centre; wantMove = move;          // hold while fading out
            slopeFill = 0;
            reading.voiced = false;
            return;
        }

        period = use.period;
        target = use.target;

        const int around = target > -1000 ? target : (int) std::lround (use.note);
        for (size_t v = 0; v < 2; ++v)
            voices[v + 1].shift = s.harmony[v] != 0 ? harmonyShift (around, s.harmony[v], s.harmonyMask) : 0.0f;

        if (target <= -1000)
        {
            // no note to go to (MIDI with no key down): let go of the pitch, keep everything else
            wantCentre = wantMove = 0.0f;
            centreCoef = moveCoef = coefFor (0.02f);
            wantWeight = 1.0f;
            noteTarget = -1000;
            locked = false;
            slopeFill = 0;
            if (! was) { centre = move = 0.0f; }
            show (use, around);
            return;
        }

        // The reading describes the voice a few ms ago.  Carry it forward along its own slope to the
        // moment being played, so a moving voice isn't corrected late.  (STUDIO already looks ahead.)
        float now = use.note;
        if (! s.studio && slopeFill >= quick && use.target == noteTarget)
        {
            const float before = slopeRing[(size_t) ((slopePos - quick + slopeLength) % slopeLength)];
            const float perSample = (use.note - before) / (float) (quick * hop);
            const float lag = std::max (0.0f, use.age + (float) hop * 0.5f - (float) voices[0].head.effective());
            now += std::clamp (perSample * lag * prediction, -0.8f, 0.8f);
        }
        const float raw = (float) use.target - now;

        if (! was)
        {
            centre = std::abs (raw) < 0.5f || tauR + slideTau <= 0.0f ? raw : 0.0f;
            move = 0.0f;
            noteTarget = -1000;
        }
        if (use.target != noteTarget)
        {
            noteTarget = use.target;
            noteAge = 0;
            stableRun = 0;
            turns = heading = 0;
            extreme = lastExtreme = use.note;
            locked = false;
            centre += move;                 // carry on from where the pitch is; "arriving" takes over
            move = 0.0f;
        }
        ++noteAge;

        // how fast is the voice moving? (over the last 20 ms)
        const float then = slopeFill >= slopeLength ? slopeRing[(size_t) slopePos] : use.note;
        const bool haveSlope = slopeFill >= slopeLength;
        slopeRing[(size_t) slopePos] = use.note;
        slopePos = (slopePos + 1) % slopeLength;
        slopeFill = std::min (slopeFill + 1, slopeLength);
        const bool stable = haveSlope && std::abs (use.note - then) / ((float) slopeLength * dt) < 7.0f;
        stableRun = stable ? stableRun + 1 : 0;

        // count the swings: two of them make it a vibrato, not a slide
        if (heading == 0)
        {
            if (std::abs (use.note - extreme) > 0.15f) { heading = use.note > extreme ? 1 : -1; extreme = use.note; }
        }
        else if ((use.note - extreme) * (float) heading > 0.0f) extreme = use.note;
        else if (std::abs (use.note - extreme) > 0.2f)
        {
            lastExtreme = extreme;
            extreme = use.note;
            heading = -heading;
            ++turns;
        }

        if (! locked && (stableRun >= 10 || turns >= 2))
        {
            locked = true;
            lockAge = 0;
            histCount = histPos = 0;
        }

        float median = use.note;
        if (locked)
        {
            ++lockAge;
            hist[(size_t) histPos] = use.note;
            histPos = (histPos + 1) % (int) hist.size();
            histCount = std::min (histCount + 1, std::min ((int) hist.size(), (int) (0.18f / dt)));
            for (int i = 0; i < histCount; ++i)
                scratch[(size_t) i] = hist[(size_t) ((histPos - 1 - i + (int) hist.size()) % (int) hist.size())];
            std::nth_element (scratch.begin(), scratch.begin() + histCount / 2, scratch.begin() + histCount);
            median = scratch[(size_t) (histCount / 2)];
            // not a whole swing heard yet: the middle of the swing says more than the median
            if (turns > 0 && lockAge * dt < 0.18f && std::abs (extreme - lastExtreme) < 2.5f)
                median = 0.5f * (extreme + lastExtreme);
            // still sliding when we thought it had landed: let go and wait for it
            if (turns == 0 && lockAge * dt < 0.1f && std::abs (use.note - median) > 0.6f)
            {
                locked = false;
                stableRun = 0;
                centre += move;
                move = 0.0f;
            }
        }

        float offset;
        if (locked)
        {
            offset = (float) use.target - median;
            const float tauC = std::max (std::min (tauR, lockAge * dt < 0.1f ? 0.022f : 0.15f), std::min (slideTau, 0.03f));
            const float tauM = tauR + 0.35f * h * h * std::clamp ((noteAge * dt - 0.12f) / 0.2f, 0.0f, 1.0f);
            // further out than any vibrato: the voice is leaving for another note, let it slide
            const float leaving = std::clamp ((std::abs (median - now) - 0.3f) / 0.4f, 0.0f, 1.0f);
            wantCentre = offset;
            wantMove = (median - now) * (1.0f - s.keepVibrato) * (1.0f - h * leaving);
            centreCoef = coefFor (tauC);
            moveCoef = coefFor (tauM);
        }
        else
        {
            // still arriving: head for the note, but never past it
            offset = raw;
            const float tauA = std::min (tauR, 0.025f) + slideTau;
            const bool wrongWay = centre * raw < 0.0f;
            const bool past = ! wrongWay && std::abs (centre) > std::abs (raw);
            wantCentre = raw;
            wantMove = 0.0f;
            move = 0.0f;
            centreCoef = coefFor (past ? std::min (tauA, 0.004f) : wrongWay ? std::min (tauA, 0.015f) : tauA);
            moveCoef = 0.0f;
        }

        float w = std::clamp (s.amount, 0.0f, 1.0f);
        if (s.flex > 0.0f)
        {
            const float window = 1.0f - 0.9f * s.flex;     // semitones
            w *= std::clamp ((window * 1.5f - std::abs (offset)) / (window * 0.5f), 0.0f, 1.0f);
        }
        wantWeight = w;
        if (! was) weight = w;

        show (use, target);
    }

    void show (const Track& use, int against)
    {
        reading.voiced = true;
        reading.note = use.note;
        reading.target = against;
        reading.hz = use.hz;
        reading.centsIn = 100.0f * (use.note - (float) against);
        reading.centsOut = 100.0f * (use.note + corr - (float) against);
    }

    Detector detector;
    Lpc lpc;
    std::array<Line, 2> input;
    Line guide;                                 // mono, what the splices line up on
    std::vector<std::vector<float>> spectra;
    std::array<Voice, 3> voices;                // the singer and two harmonies
    std::vector<Track> track;
    Reading reading;
    double sr = 48000.0;
    long long time = 0;
    std::array<float, slopeLength> slopeRing {};
    std::array<float, 192> hist {}, scratch {};
    float period = 240.0f, hint = 0.0f, corr = 0.0f, centre = 0.0f, move = 0.0f;
    float wantCentre = 0.0f, wantMove = 0.0f, centreCoef = 0.0f, moveCoef = 0.0f;
    float weight = 1.0f, wantWeight = 1.0f, weightCoef = 0.0f, wet = 0.0f, preMono = 0.0f;
    float mixNow = 1.0f, gainNow = 1.0f, duck = 1.0f;
    int target = -1000, noteTarget = -1000, base = 1, numChannels = 2, dropout = 0, leaps = 0;
    float fastLevel = 0.0f, slowLevel = 0.0f;
    long long onsetAt = -1000000;
    bool wasAttack = false;
    float extreme = 0.0f, lastExtreme = 0.0f;
    int turns = 0, heading = 0, hop = 64, envHop = 128;
    int noteAge = 0, stableRun = 0, lockAge = 0, histCount = 0, histPos = 0, slopePos = 0, slopeFill = 0;
    bool voicedNow = false, locked = false;
};
}
