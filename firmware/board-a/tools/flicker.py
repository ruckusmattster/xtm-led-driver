#!/usr/bin/env python3
"""Flicker figures from a photodiode capture (a scope's CSV export: time, volts).

    python3 flicker.py capture.csv --dark 0.0012          # a steady level, DC-coupled
    python3 flicker.py ripple.csv --mean 2.013             # AC-coupled, DC level read separately
    python3 flicker.py fade.csv --fade --limit 0.3         # a fade: steps and dips instead

Steady level (the brief's limit: nothing over ~1% between 100 Hz and 20 kHz; anything
intentional at 25 kHz or above):
  - percent flicker, (max - min) / (max + min), after a 20 kHz low-pass;
  - the largest spectral line from 100 Hz to 20 kHz, as % of the mean;
  - the largest line at 25 kHz and above (the 400 kHz buck ripple lands here).
Fade: the mean is moving, so the script compares a 1 ms average with the fade's own smooth trend
in log space, where the fade is a straight line, over the middle of the fade (10-90 % of the way),
and reports the largest departure, the measure the handover simulation used (design/sim), plus
any 1 ms step against the fade. --limit sets the pass mark: 0.3 % at the 10 s full-range rate,
2 % at the 1 s rate.

Capture at least 100 ms at 1 MS/s or faster. `--dark` is the output with the light off (the
amplifier's offset plus stray light), subtracted first. Needs numpy.
"""
import argparse
import csv
import sys

import numpy as np


def load(path):
    t, v = [], []
    with open(path, newline="") as f:
        for row in csv.reader(f):
            try:
                t.append(float(row[0]))
                v.append(float(row[1]))
            except (ValueError, IndexError):
                continue  # header or metadata lines
    if len(t) < 1000:
        sys.exit(f"{path}: only {len(t)} samples; export at least 100 ms at 1 MS/s")
    t, v = np.asarray(t), np.asarray(v)
    dt = float(np.median(np.diff(t)))
    return v, 1.0 / dt


def lowpass(x, fs, fc):
    """Zero-phase low-pass in the frequency domain: flat to fc, raised-cosine roll-off to 1.5 fc."""
    X = np.fft.rfft(x)
    f = np.fft.rfftfreq(len(x), 1 / fs)
    g = np.ones_like(f)
    roll = (f > fc) & (f < 1.5 * fc)
    g[roll] = 0.5 * (1 + np.cos(np.pi * (f[roll] - fc) / (0.5 * fc)))
    g[f >= 1.5 * fc] = 0.0
    return np.fft.irfft(X * g, n=len(x))


def boxcar(x, n):
    n = max(1, int(n))
    c = np.cumsum(np.insert(x, 0, 0.0))
    y = (c[n:] - c[:-n]) / n
    pad = (len(x) - len(y)) // 2
    return np.pad(y, (pad, len(x) - len(y) - pad), mode="edge")


def steady(v, fs, mean=None):
    """mean=None: a DC-coupled capture. Otherwise an AC-coupled one (finer vertical scale), with
    the DC level measured separately and passed in."""
    if mean is None:
        mean = float(np.mean(v))
    ac = v - np.mean(v)
    if mean <= 0:
        sys.exit("mean is not positive: check --dark, --mean and the amplifier's polarity")
    lp = lowpass(ac, fs, 20e3)
    trim = int(0.005 * fs)  # skip the filter's edges
    lp = lp[trim:-trim]
    pf = (lp.max() - lp.min()) / (2 * mean) * 100  # = (max - min) / (max + min)
    w = np.hanning(len(ac))
    spec = np.abs(np.fft.rfft(ac * w)) * 2 / np.sum(w)  # amplitude of each line
    f = np.fft.rfftfreq(len(ac), 1 / fs)
    band = (f >= 100) & (f <= 20e3)
    high = f >= 25e3
    k = np.argmax(spec * band)
    print(f"mean                       {mean:.6g} V")
    print(f"percent flicker (<20 kHz)  {pf:.3f} %")
    print(f"largest line 100 Hz-20 kHz {spec[k] / mean * 100:.3f} % at {f[k]:.0f} Hz")
    if high.any():
        kh = np.argmax(spec * high)
        print(f"largest line >= 25 kHz     {spec[kh] / mean * 100:.3f} % at {f[kh] / 1e3:.1f} kHz")
    ok = pf <= 1.0 and spec[k] / mean * 100 <= 1.0
    print("PASS" if ok else "FAIL: over 1 % between 100 Hz and 20 kHz")
    return ok


def fade(v, fs, limit):
    """A fade between two levels, or to dark. The fade engine moves log(current) linearly in time,
    so in log space the middle of a fade is a straight line. The script finds the fade (where the
    1 ms average is between 10 % and 90 % of the way, in log, from the starting level to the
    final one), fits a smooth trend there (a quadratic in log space: exact for a straight line, and
    tolerant of the curve's gentle bends), and reports the largest departure of the 1 ms average
    from it. Judging only the middle keeps the fade's start and end corners, which any average
    rounds off, out of the figure. It also counts 1 ms steps that move against the fade by more
    than a tenth of the limit."""
    floor = 1e-6 * float(np.max(v))
    fast = np.log(np.maximum(boxcar(v, 1e-3 * fs), floor))
    edge = int(0.002 * fs)
    fast = fast[edge:-edge]
    lit = v[edge:-edge] > 0.02 * float(np.max(v))  # the dark end of a fade to black means little in ratio
    n = len(fast)
    a0 = float(np.median(fast[: max(1, n // 10)]))
    a1 = float(np.median(fast[-max(1, n // 10):]))
    if abs(a1 - a0) < 0.01:
        sys.exit("no fade found: the capture starts and ends at the same level")
    frac = (fast - a0) / (a1 - a0)
    inside = (frac > 0.1) & (frac < 0.9) & lit
    idx = np.flatnonzero(inside)
    if len(idx) < int(0.003 * fs):
        sys.exit("the fade is too short in this capture to judge (under 3 ms between 10 % and 90 %)")
    i0, i1 = int(idx[0]), int(idx[-1]) + 1
    t = np.arange(i0, i1) / fs
    seg = fast[i0:i1]
    coef = np.polyfit(t - t.mean(), seg, 2)
    trend = np.polyval(coef, t - t.mean())
    dev = np.expm1(seg - trend)
    k = int(np.argmax(np.abs(dev)))
    worst = float(abs(dev[k])) * 100
    print(f"fade {'up' if a1 > a0 else 'down'}, judged over {(i1 - i0) / fs * 1e3:.1f} ms "
          f"(10-90 % of the way, in log)")
    print(f"largest departure of the 1 ms average from the trend: {dev[k] * 100:+.3f} % "
          f"at {(i0 + k + edge) / fs * 1e3:.1f} ms")
    step = max(1, int(1e-3 * fs))
    ms = fast[i0:i1:step]
    d = np.diff(ms) * (1 if a1 > a0 else -1)
    reversals = int(np.sum(d < -np.log1p(limit / 1000)))
    print(f"1 ms steps against the fade (by more than {limit / 10:.3g} %): {reversals}")
    ok = worst <= limit and reversals == 0
    print("PASS" if ok else f"FAIL: limit {limit:g} %, no reversals")
    return ok


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("csv")
    ap.add_argument("--dark", type=float, default=0.0, help="output with the light off, volts")
    ap.add_argument("--invert", action="store_true", help="amplifier output goes negative with light")
    ap.add_argument("--fade", action="store_true", help="the capture is a fade, not a steady level")
    ap.add_argument("--mean", type=float, help="AC-coupled capture: the DC level, measured separately, volts")
    ap.add_argument("--limit", type=float, default=0.3,
                    help="fade: the largest departure allowed, percent (0.3 at the 10 s rate, 2 at the 1 s rate)")
    args = ap.parse_args()
    v, fs = load(args.csv)
    v = (-v if args.invert else v) - args.dark
    print(f"{len(v)} samples at {fs / 1e3:.0f} kS/s ({len(v) / fs * 1e3:.0f} ms)")
    if args.mean is not None:
        args.mean -= args.dark
    ok = fade(v, fs, args.limit) if args.fade else steady(v, fs, args.mean)
    sys.exit(0 if ok else 1)


if __name__ == "__main__":
    main()
