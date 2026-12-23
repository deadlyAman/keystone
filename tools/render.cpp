// keyrender in.f32 out.f32 [key=value ...]   (mono float32, 48 kHz)
#include "Tuner.h"
#include <cstdio>
#include <cstdlib>
#include <string>

int main (int argc, char** argv)
{
    if (argc < 3) return 2;
    tune::Settings s;
    float prediction = -1.0f, leap = -1.0f, clarity = -1.0f;
    for (int i = 3; i < argc; ++i)
    {
        const std::string a = argv[i];
        const auto eq = a.find ('=');
        const auto k = a.substr (0, eq);
        const float v = (float) std::atof (a.c_str() + eq + 1);
        if (k == "retune") s.retuneMs = v;
        else if (k == "key") s.mask = tune::scaleMask ((int) v, tune::major);
        else if (k == "mask") s.mask = (unsigned) v;
        else if (k == "studio") s.studio = v > 0.5f;
        else if (k == "formant") s.formant = v > 0.5f;
        else if (k == "transpose") s.transpose = v;
        else if (k == "throat") s.throat = v;
        else if (k == "vib") s.keepVibrato = v;
        else if (k == "range") s.range = (int) v;
        else if (k == "harm") s.harmony[0] = (int) v;
        else if (k == "flex") s.flex = v;
        else if (k == "human") s.humanize = v;
        else if (k == "predict") prediction = v;
        else if (k == "leap") leap = v;
        else if (k == "clarity") clarity = v;
    }
    FILE* f = std::fopen (argv[1], "rb");
    if (f == nullptr) return 2;
    std::vector<float> x;
    float buf[4096];
    for (size_t got; (got = std::fread (buf, 4, 4096, f)) > 0;) x.insert (x.end(), buf, buf + got);
    std::fclose (f);

    tune::Engine e;
    e.prepare (48000.0, 1);
    if (prediction >= 0.0f) e.prediction = prediction;
    if (leap >= 0.0f) e.leapHops = (int) leap;
    if (clarity >= 0.0f) e.searchClarity = clarity;
    double delay = 0.0;
    long long voiced = 0;
    for (size_t i = 0; i < x.size(); i += 32)
    {
        const int n = (int) std::min<size_t> (32, x.size() - i);
        e.process (x.data() + i, nullptr, n, s);
        if (e.getReading().voiced) { delay += e.currentDelay(); ++voiced; }
    }
    std::printf ("delay_voiced_ms=%.3f\n", voiced ? delay / (double) voiced / 48.0 : 0.0);

    f = std::fopen (argv[2], "wb");
    std::fwrite (x.data(), 4, x.size(), f);
    std::fclose (f);
    return 0;
}
