# Keystone

Real-time pitch correction VST3 for vocals. Path-traced UI (Blender Cycles).

![Keystone](docs/screenshot.jpg)

## Latency

LIVE reports 0 samples to the DAW. Real delay, measured at 48 kHz:

| Sound | Delay |
|---|---|
| Consonants, breath, anything not being bent | 1 sample (0.02 ms) |
| Sung note being tuned, 110 Hz | about 5 ms on average |
| Sung note being tuned, 220 Hz | about 2.4 ms on average |
| Sung note being tuned, 520 Hz and up | under 1 ms on average |
| Consonants with TRANSPOSE | up to 5 ms (up), 8.5 ms (-5), 14 ms (-12) |

STUDIO (LIVE off) reports 25 ms and uses it to follow moving pitch more closely.

## Windows

64-bit, VST3. Built and checked by GitHub Actions: open the latest **Windows** run under Actions and
download `Keystone-Windows`. Run `Keystone-x.y.z-Setup.exe`, or unzip `Keystone.vst3` into
`C:\Program Files\Common Files\VST3`. The installer is not code-signed, so SmartScreen may warn:
**More info**, then **Run anyway**. Then rescan plugins in your DAW.

## macOS

Universal build (Apple Silicon and Intel), macOS 11 or newer, AU and VST3. Built and checked by
GitHub Actions: open the latest **macOS** run under Actions and download `Keystone-macOS`.

Run the `.pkg`. The build is not signed with an Apple developer account, so macOS blocks it the first
time: open System Settings, Privacy & Security, and press **Open Anyway**. Then rescan plugins.

The AU loads as a normal audio effect, so the MIDI button does nothing in Logic. Use the VST3 in
other hosts if you want to pick notes from a keyboard.

These builds pass automated checks, but have not been tried in a DAW on a real Mac.

## Controls
- KEY, SCALE: click to pick, wheel to step. Relative keys are shown beside major and minor.
- Meter: the note being sung, how many cents off it is (needle), where the tuned voice lands (blue dot).
- RETUNE: fast is the hard-tuned sound; slow keeps movement while the note's centre still lands quickly.
- HUMANIZE: low snaps to notes, high keeps slides and lets long notes move.
- LIVE, FORMANT (keeps the voice's character on big shifts), MIDI (held keys choose the note).
- LINK: every linked instance in the project shares KEY, SCALE and custom notes.
- SETTINGS: note keys (custom scale), flex, keep vibrato, amount, A4, voice range, transpose, throat,
  mix, two harmony voices, output.
- Knobs: drag up/down, Shift = fine, double-click = default. Drag the window corner to resize.
- Right-click any control: the DAW's own menu.

## Build
    python ui/gen_layout.py
    blender -b -P ui/render.py -- <abs path>/ui/raw
    python ui/post.py ui/raw assets
    cmake -S . -B build -G "Visual Studio 18 2026" -A x64
    cmake --build build --config Release --target Keystone_VST3 KeystoneTest
    bash tools/check.sh

Copy `build/Keystone_artefacts/Release/VST3/Keystone.vst3` to `C:\Program Files\Common Files\VST3`.

Rendered art is committed in `assets/`, so Blender is only needed to change the look. Point CMake at
your JUCE 9 checkout with `-DJUCE_DIR=<path>` (default `../MetaTune/third_party/JUCE`). The pitch
engine is `src/Tuner.h` and does not use JUCE.

## License

Copyright (C) 2026 deadlyAman. Licensed under the [GNU AGPL v3](LICENSE): use, change and share it
freely, but anything you distribute that is based on it must come with its source under the same
license. No warranty.

JUCE is not included. It is a separate project, dual-licensed (AGPLv3 or commercial).
