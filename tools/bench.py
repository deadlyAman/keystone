"""Measures Keystone (and optionally a reference engine) on synthetic voices.

    python tools/bench.py [path/to/reference.exe] [--wav real_vocal.wav]

Nothing here listens: every number is computed from the rendered samples.
"""
import os
import subprocess
import sys
import tempfile

import numpy as np

SR = 48000
ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
KEY = os.environ.get("KEYRENDER") or os.path.join(ROOT, "build", "Release", "keyrender.exe")
TMP = tempfile.mkdtemp()
rng = np.random.default_rng(3)

FORMANTS = ((700, 110), (1220, 120), (2600, 160), (3300, 250))     # an "ah"


def midi_hz(m):
    return 440.0 * 2.0 ** ((m - 69.0) / 12.0)


def envelope(f):
    g = 1.0 / (1.0 + f / 600.0)
    for fc, bw in FORMANTS:
        g = g * fc * fc / np.sqrt((fc * fc - f * f) ** 2 + (f * bw) ** 2)
    return g


def voice(f0, gate=None, breath=0.002, jitter=True):
    """Band-limited voice following the pitch curve f0 (Hz per sample)."""
    n = len(f0)
    if jitter:
        walk = np.convolve(rng.standard_normal(n), np.ones(480) / 480, "same")
        f0 = f0 * (1.0 + 0.012 * walk)
    phase = 2 * np.pi * np.cumsum(f0) / SR
    out = np.zeros(n)
    for k in range(1, int(8000 / max(60.0, f0.min())) + 1):
        f = k * f0
        out += np.where(f < 8000, envelope(f) / k ** 0.3, 0.0) * np.sin(k * phase + 0.1 * k)
    out *= 0.25 / (np.sqrt(np.mean(out ** 2)) * 3 + 1e-9)
    out += breath * rng.standard_normal(n)
    if gate is not None:
        out *= gate
    return out.astype(np.float32)


def run(engine, x, **kw):
    a, b = os.path.join(TMP, "in.f32"), os.path.join(TMP, "out.f32")
    x.astype(np.float32).tofile(a)
    r = subprocess.run([engine, a, b] + [f"{k}={v}" for k, v in kw.items()], capture_output=True, text=True, check=True)
    return np.fromfile(b, np.float32).astype(np.float64), r.stdout.strip()


def pitch(x, win=1920, hop=240, lo=60.0, hi=1400.0):
    """YIN track: (centre sample, fractional MIDI note or nan)."""
    tmin, tmax = int(SR / hi), int(SR / lo)
    times, notes = [], []
    size = 1 << int(np.ceil(np.log2(win + tmax + win)))
    for s in range(0, len(x) - win - tmax, hop):
        a = x[s:s + win]
        b = x[s:s + win + tmax]
        times.append(s + (win + tmax // 4) // 2)
        if np.sqrt(np.mean(a * a)) < 0.004:
            notes.append(np.nan)
            continue
        c = np.fft.irfft(np.conj(np.fft.rfft(a, size)) * np.fft.rfft(b, size))[:tmax + 1]
        e = np.cumsum(np.concatenate([[0.0], b * b]))
        d = e[win] + (e[win:win + tmax + 1] - e[:tmax + 1]) - 2 * c
        d[0] = 0
        dn = np.ones(tmax + 1)
        dn[1:] = d[1:] * np.arange(1, tmax + 1) / np.maximum(np.cumsum(d[1:]), 1e-12)
        below = np.nonzero(dn[tmin:tmax] < 0.15)[0]
        t = tmin + below[0] if len(below) else tmin + int(np.argmin(dn[tmin:tmax]))
        while t + 1 < tmax and dn[t + 1] < dn[t]:
            t += 1
        if dn[t] > 0.35 or t <= tmin or t >= tmax - 1:
            notes.append(np.nan)
            continue
        al, be, ga = dn[t - 1], dn[t], dn[t + 1]
        tau = t + 0.5 * (al - ga) / (al - 2 * be + ga + 1e-12)
        notes.append(69 + 12 * np.log2(SR / tau / 440.0))
    return np.array(times), np.array(notes)


def spectra(x, n=2048, hop=512):
    w = np.hanning(n)
    return np.array([np.abs(np.fft.rfft(x[s:s + n] * w)) for s in range(0, len(x) - n, hop)])


def lsd(a, b, lo=80, hi=7000):
    """Log-spectral distance in dB between output and the ideal rendering."""
    A, B = spectra(a), spectra(b)
    m = min(len(A), len(B))
    k = slice(int(lo * 2048 / SR), int(hi * 2048 / SR))
    A, B = A[:m, k], B[:m, k]
    A = A * (np.linalg.norm(B, axis=1, keepdims=True) / (np.linalg.norm(A, axis=1, keepdims=True) + 1e-12))
    floor = B.max(axis=1, keepdims=True) * 10 ** (-45 / 20) + 1e-9
    return float(np.mean(np.sqrt(np.mean((20 * np.log10((A + floor) / (B + floor))) ** 2, axis=1))))


def splatter(x, ideal):
    """Energy above 10 kHz against the clean rendering: clicks and bad splices live there."""
    def high(v):
        f = np.fft.rfft(v)
        f[:int(10000 * len(v) / SR)] = 0
        return np.sqrt(np.mean(np.fft.irfft(f, len(v)) ** 2))
    return float(20 * np.log10((high(x) + 1e-9) / (high(ideal) + 1e-9)))


def settle(times, err, start, tol=10.0, stay=0.1):
    """ms after `start` until the pitch error stays within tol cents for `stay` seconds."""
    hop = times[1] - times[0]
    need = int(stay * SR / hop)
    idx = np.nonzero(times >= start)[0]
    for i in idx:
        chunk = err[i:i + need]
        if len(chunk) == need and np.all(np.abs(chunk) <= tol):
            return (times[i] - start) * 1000 / SR
    return float("inf")


def secs(t):
    return int(t * SR)


def scenarios(engines, part):
    global rng
    rng = np.random.default_rng(3 + part)
    rows = []
    t = np.arange(secs(2.0)) / SR

    def gate(a, b):
        g = np.zeros(len(t))
        g[secs(a):secs(b)] = 1
        ramp = np.hanning(480)
        return np.convolve(g, ramp / ramp.sum(), "same")

    # 1: flat notes from silence, gentle retune
    notes = (("A2 male", 45), ("A3", 57), ("E5 high", 76))
    for name, midi in (notes[part:part + 1] if part < 3 else ()):
        f = np.full(len(t), midi_hz(midi - 0.4))
        x = voice(f, gate(0.2, 1.9))
        ideal = voice(np.full(len(t), midi_hz(midi)), gate(0.2, 1.9))
        for retune in (0, 20, 100):
            for label, engine, extra in engines:
                y, info = run(engine, x, **extra(retune))
                tm, nt = pitch(y)
                err = 100 * (nt - midi)
                body = (tm > secs(0.6)) & (tm < secs(1.8))
                rows.append((f"flat {name} retune {retune}", label,
                             f"settle {settle(tm, err, secs(0.2)):5.0f} ms  err {np.nanmedian(np.abs(err[body])):4.1f} ct  "
                             f"lsd {lsd(y[secs(.4):secs(1.8)], ideal[secs(.4):secs(1.8)]):4.1f} dB  "
                             f"hiss {splatter(y[secs(.4):secs(1.8)], ideal[secs(.4):secs(1.8)]):+5.1f} dB  {info}"))

    # 2: vibrato at a slow retune: is the centre pulled in while the vibrato survives?
    f = midi_hz(57 - 0.3 + 0.5 * np.sin(2 * np.pi * 5.5 * np.clip(t - 0.5, 0, None)))
    x = voice(f, gate(0.2, 1.9))
    for retune in ((0, 20, 100, 400) if part == 3 else ()):
        for label, engine, extra in engines:
            y, _ = run(engine, x, **{**extra(retune), **(dict(mask=0b101010110101) if engine == KEY else dict(scale=1))})
            tm, nt = pitch(y, win=1440)
            body = (tm > secs(0.9)) & (tm < secs(1.8))
            v = nt[body]
            v = v[~np.isnan(v)]
            centre = 100 * ((np.percentile(v, 95) + np.percentile(v, 5)) / 2 - 57)
            depth = 100 * (np.percentile(v, 95) - np.percentile(v, 5)) / 2 / 50
            rows.append((f"vibrato retune {retune}", label, f"centre off {centre:+5.1f} ct   vibrato kept {100*depth:4.0f} %"))

    # 3: legato A3 -> B3 in C major, the B sung 30 ct flat, with a 160 ms slide between them
    f = np.where(t < 1.0, midi_hz(57), midi_hz(59 - 0.3))
    f = np.convolve(np.pad(f, 3840, "edge"), np.ones(7680) / 7680, "same")[3840:-3840]
    x = voice(f, gate(0.2, 1.9))
    for retune in ((0, 20, 100) if part == 4 else ()):
        for label, engine, extra in engines:
            y, _ = run(engine, x, **{**extra(retune), **(dict(mask=0b101010110101) if engine == KEY else dict(scale=1))})
            tm, nt = pitch(y, win=1200)
            err = 100 * (nt - 59)
            after = (tm > secs(1.0)) & (tm < secs(1.8))
            slide = np.sum((err[(tm > secs(0.8)) & (tm < secs(1.4))] < -40) & (err[(tm > secs(0.8)) & (tm < secs(1.4))] > -180))
            rows.append((f"legato retune {retune}", label,
                         f"on the new note after {settle(tm, err, secs(1.0)):5.0f} ms   overshoot {max(0, np.nanmax(err[after])):4.0f} ct   "
                         f"slide lasts {1000 * 240 / SR * slide:3.0f} ms"))

    # 4: scoop from a semitone below
    f = midi_hz(57 - np.clip(1 - (t - 0.2) / 0.09, 0, 1))
    x = voice(f, gate(0.2, 1.5))
    for retune in ((20, 100) if part == 5 else ()):
        for label, engine, extra in engines:
            y, _ = run(engine, x, **extra(retune))
            tm, nt = pitch(y)
            err = 100 * (nt - 57)
            span = (tm > secs(0.2)) & (tm < secs(1.4))
            rows.append((f"scoop retune {retune}", label,
                         f"overshoot {max(0, np.nanmax(err[span])):4.0f} ct   in tune after {settle(tm, err, secs(0.2)):5.0f} ms"))

    # 5: wide range of pitches, hard tune
    for midi in {6: (38, 43, 50), 7: (62, 69, 81)}.get(part, ()):
        x = voice(np.full(len(t), midi_hz(midi + 0.35)), gate(0.2, 1.9))
        ideal = voice(np.full(len(t), midi_hz(midi)), gate(0.2, 1.9))
        for label, engine, extra in engines:
            y, _ = run(engine, x, **extra(0))
            tm, nt = pitch(y, lo=55)
            body = (tm > secs(0.6)) & (tm < secs(1.8))
            e = 100 * (nt[body] - midi)
            rows.append((f"range {midi_hz(midi):4.0f} Hz", label,
                         f"err {np.nanmedian(np.abs(e)):5.1f} ct  lost {100*np.mean(np.isnan(e)):3.0f} %  "
                         f"lsd {lsd(y[secs(.4):secs(1.8)], ideal[secs(.4):secs(1.8)]):4.1f} dB"))

    if part != 5:
        return rows

    # 6: latency of unpitched sound (a consonant)
    x = np.zeros(secs(0.6), np.float32)
    x[secs(0.3):secs(0.34)] = (0.2 * rng.standard_normal(secs(0.34) - secs(0.3))).astype(np.float32)
    for label, engine, extra in engines:
        y, _ = run(engine, x, **extra(0))
        seg = x[secs(0.3):secs(0.34)].astype(np.float64)
        lags = [np.dot(y[secs(0.3) + d:secs(0.34) + d], seg) for d in range(0, 2400)]
        d = int(np.argmax(lags))
        rows.append(("consonant latency", label, f"{d} samples = {1000*d/SR:.3f} ms"))
    return rows


def vocal(engines, path):
    import wave
    raw = open(path, "rb").read()
    i = raw.find(b"data")
    fmt = raw[raw.find(b"fmt ") + 8:][:16]
    code, ch, rate = int.from_bytes(fmt[:2], "little"), int.from_bytes(fmt[2:4], "little"), int.from_bytes(fmt[4:8], "little")
    data = raw[i + 8:i + 8 + int.from_bytes(raw[i + 4:i + 8], "little")]
    bits = int.from_bytes(fmt[14:16], "little")
    if bits == 24:
        b = np.frombuffer(data[:len(data) // 3 * 3], np.uint8).reshape(-1, 3).astype(np.int32)
        x = (((b[:, 0] << 8) | (b[:, 1] << 16) | (b[:, 2] << 24)) >> 8) / 8388608.0
    elif bits == 32:
        x = np.frombuffer(data, np.float32).astype(np.float64)
    else:
        x = np.frombuffer(data, np.int16) / 32768.0
    x = x[::ch]
    if rate != SR:
        x = np.interp(np.arange(int(len(x) * SR / rate)) * rate / SR, np.arange(len(x)), x)
    loud = np.nonzero(np.abs(x) > 0.02)[0]
    x = x[loud[0]:loud[0] + secs(20)] if len(loud) else x[:SR]
    _, dry = pitch(x, win=1200)
    rows = []
    for retune in (0, 20):
        for label, engine, extra in engines:
            y, _ = run(engine, x, **extra(retune))
            _, nt = pitch(y, win=1200)
            ok = ~np.isnan(nt)
            off = 100 * np.abs(nt[ok] - np.round(nt[ok]))
            jumps = np.sum(np.abs(np.diff(nt[ok])) > 10)
            rows.append((f"real vocals retune {retune}", label, (np.sum(off < 10), np.sum(off < 20), len(off), jumps,
                         np.sum(~ok & ~np.isnan(dry[:len(nt)])), np.sum(~np.isnan(dry)))))
    return rows


def engine_list(ref):
    engines = [("keystone", KEY, lambda r: dict(retune=r, mask=4095))]
    # TRY="leap=1 clarity=0.1,leap=4" adds variants to the comparison
    for p in os.environ.get("TRY", "").split():
        extra = dict(kv.split("=") for kv in p.split(","))
        engines.append((p, KEY, lambda r, extra=extra: dict(retune=r, mask=4095, **extra)))
    if ref:
        engines.append(("reference", ref, lambda r: dict(key=0, scale=0, speed=r, mode=1)))
    return engines


def job(what):
    ref, wav, part = what
    return vocal(engine_list(ref), wav) if wav else scenarios(engine_list(ref), part)


def main():
    from concurrent.futures import ProcessPoolExecutor
    args = sys.argv[1:]
    wavs = []
    if "--wav" in args:
        i = args.index("--wav")
        wavs = args[i + 1:]
        del args[i:]
    ref = args[0] if args else None
    jobs = [(ref, w, 0) for w in wavs] if wavs else [(ref, None, p) for p in range(8)]
    with ProcessPoolExecutor(max_workers=6) as pool:
        results = list(pool.map(job, jobs))
        if wavs:                                   # pool every take into one score
            total = {}
            for rows in results:
                for name, label, counts in rows:
                    total[name, label] = total.get((name, label), 0) + np.array(counts)
            results = [[(n, l, f"within 10 ct {100*c[0]/c[2]:4.1f} %   within 20 ct {100*c[1]/c[2]:4.1f} %   "
                               f"octave jumps {c[3]}   broken frames {100*c[4]/c[5]:4.1f} %   ({c[2]} frames, {len(wavs)} takes)")
                        for (n, l), c in sorted(total.items(), key=lambda kv: kv[0][0])]]
        for rows in results:
            last = None
            for name, label, text in rows:
                if name != last:
                    print(name)
                    last = name
                print(f"    {label:10s} {text}")


if __name__ == "__main__":
    main()
