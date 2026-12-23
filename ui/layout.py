"""Single source of truth for the Keystone layout (logical px, y down)."""
W, H = 400, 684          # the upright faceplate
DRAWER_W = 360           # settings drawer, slides out on the right
SCALE = 2

# half-disc note meter: pivot x, pivot y, glass radius, glass below the pivot
METER = (200, 306, 172, 13)

BIG = dict(cap=52, ring=73, label=90, half=94)
SMALL = dict(cap=20, ring=31, half=40)
GEOM = dict(big=BIG, small=SMALL)

# name: (cx, cy, kind, notches, frames, panel)     drawer x is relative to the drawer
KNOBS = {
    "retune":    (104, 428, "big", 25, 49, "main"),
    "humanize":  (296, 428, "big", 25, 49, "main"),

    "flex":      (57, 266, "small", 21, 41, "drawer"),
    "vibrato":   (139, 266, "small", 21, 41, "drawer"),
    "amount":    (221, 266, "small", 21, 41, "drawer"),
    "tune":      (303, 266, "small", 21, 41, "drawer"),
    "range":     (57, 430, "small", 4, 4, "drawer"),
    "transpose": (139, 430, "small", 25, 25, "drawer"),
    "throat":    (221, 430, "small", 21, 41, "drawer"),
    "mix":       (303, 430, "small", 21, 41, "drawer"),
    "harm1":     (57, 594, "small", 7, 7, "drawer"),
    "harm2":     (139, 594, "small", 7, 7, "drawer"),
    "harmlevel": (221, 594, "small", 21, 41, "drawer"),
    "output":    (303, 594, "small", 21, 41, "drawer"),
}
KNOB_LABELS = {
    "retune": "RETUNE", "key": "KEY", "scale": "SCALE",
    "humanize": "HUMANIZE", "flex": "FLEX", "vibrato": "VIBRATO", "amount": "AMOUNT",
    "transpose": "TRANSPOSE", "throat": "THROAT", "range": "RANGE", "tune": "TUNE A4",
    "harm1": "VOICE 1", "harm2": "VOICE 2", "harmlevel": "LEVEL",
    "mix": "MIX", "output": "OUTPUT",
}
KEY_LABELS = ["C", "C#", "D", "D#", "E", "F", "F#", "G", "G#", "A", "A#", "B"]
END_LABELS = dict(retune=("FAST", "SLOW"), humanize=("TIGHT", "NATURAL"))

# name: (cx, cy, w, h, panel, label, colour, states)
BUTTON_PAD = 14
BUTTONS = {
    "live":     (76, 594, 104, 32, "main", "LIVE", "green", 2),
    "formant":  (200, 594, 104, 32, "main", "FORMANT", "blue", 2),
    "midi":     (324, 594, 104, 32, "main", "MIDI", "violet", 2),
    "drawer":   (138, 638, 228, 28, "main", "SETTINGS", "blue", 2),
    "link":     (324, 638, 104, 28, "main", "LINK", "orange", 2),
}
# one octave of note keys: click to allow or forbid a note
for _i, _n in enumerate(KEY_LABELS):
    _white = [0, None, 1, None, 2, 3, None, 4, None, 5, None, 6][_i]
    _x = 48 + 44 * _white if _white is not None else {1: 70, 3: 114, 6: 202, 8: 246, 10: 290}[_i]
    BUTTONS[f"n{_i}"] = (_x, 132 if _white is not None else 84, 36, 34, "drawer", _n, "blue", 2)

# pick-lists above the meter: (cx, cy, w, h)
DROPDOWNS = {"key": (80, 76, 108, 34), "scale": (264, 76, 220, 34)}

# small LCD windows under the two big knobs: (cx, cy, w, h)
READOUTS = {"retune": (104, 530, 96, 28), "humanize": (296, 530, 96, 28)}

# drawer module frames: (x0, x1, y0, y1, title)
MODULES = [(14, 346, 20, 166, "NOTES"), (14, 346, 180, 330, "TUNING"),
           (14, 262, 344, 494, "VOICE"), (270, 346, 344, 494, "BLEND"),
           (14, 262, 508, 658, "HARMONY"), (270, 346, 508, 658, "OUT")]
