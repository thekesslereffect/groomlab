# SPDX-License-Identifier: Apache-2.0
"""The shorts' soundtrack, synthesized here from oscillators and noise: original music (no samples,
no third-party audio), free to use anywhere, and timed to the video.

This file is the instrument rack and the mixer; songs.py holds the songs (each arranges itself on
the episode's timeline: the hook, the steps, the end card). The instruments are ones synthesis
makes for real (pulse and triangle waves, FM mallets and bells, a resonant synth bass, an 808-style
kit), not imitations of acoustic ones.
"""
from __future__ import annotations

import wave
from pathlib import Path

import numpy as np
from scipy import signal

SR = 44100


def hz(m):
    return 440.0 * 2.0 ** ((m - 69) / 12.0)


def tvec(n):
    return np.arange(n) / SR


def lp(x, cutoff, order=2):
    b, a = signal.butter(order, min(cutoff, SR * 0.45) / (SR / 2), "low")
    return signal.lfilter(b, a, x)


def hp(x, cutoff, order=2):
    b, a = signal.butter(order, cutoff / (SR / 2), "high")
    return signal.lfilter(b, a, x)


def bp(x, lo, hi, order=2):
    b, a = signal.butter(order, [lo / (SR / 2), min(hi, SR * 0.45) / (SR / 2)], "band")
    return signal.lfilter(b, a, x)


def resonant_lp(x, cutoffs, q=4.0, block=64):
    """A resonant low-pass whose cutoff moves (one value per sample): RBJ biquads a block at a time,
    the filter's state carried across."""
    out = np.zeros_like(x)
    zi = np.zeros(2)
    for i in range(0, len(x), block):
        fc = float(np.clip(cutoffs[min(i, len(cutoffs) - 1)], 30, SR * 0.45))
        w = 2 * np.pi * fc / SR
        alpha = np.sin(w) / (2 * q)
        c = np.cos(w)
        b = np.array([(1 - c) / 2, 1 - c, (1 - c) / 2])
        a = np.array([1 + alpha, -2 * c, 1 - alpha])
        out[i:i + block], zi = signal.lfilter(b / a[0], a / a[0], x[i:i + block], zi=zi)
    return out


def adsr(n, a=0.005, d=0.1, s=0.7, r=0.05):
    t = tvec(n)
    e = np.where(t < a, t / max(a, 1e-5), s + (1 - s) * np.exp(-(t - a) / max(d, 1e-5)))
    rn = min(n, int(r * SR))
    if rn > 0:
        e[-rn:] *= np.linspace(1, 0, rn)
    return e


def phase(f, n):
    """Phase (cycles) of a pitch that may move: f a number or one value per sample."""
    f = np.broadcast_to(np.asarray(f, dtype=float), (n,))
    return np.cumsum(f) / SR


class Band:
    BUSES = ("drums", "bass", "keys", "lead", "fx")

    def __init__(self, duration, seed=5):
        self.n = int((duration + 2.0) * SR)
        self.bus = {k: np.zeros((self.n, 2)) for k in self.BUSES}
        self.rng = np.random.default_rng(seed)
        self.duck = np.ones(self.n)  # sidechain gain, lowered under kicks when a song asks

    def add(self, bus, t, x, gain=1.0, pan=0.0):
        i = int(round(t * SR))
        if i >= self.n or i + len(x) <= 0:
            return
        j = min(self.n, i + len(x))
        seg = x[max(0, -i):j - i] * gain
        self.bus[bus][max(0, i):j, 0] += seg * np.sqrt(0.5 * (1 - pan))
        self.bus[bus][max(0, i):j, 1] += seg * np.sqrt(0.5 * (1 + pan))

    def noise(self, n):
        return self.rng.uniform(-1, 1, n)

    def sidechain(self, t, depth=0.5, release=0.18):
        i = int(t * SR)
        n = int(release * 2.5 * SR)
        j = min(self.n, i + n)
        if i < self.n:
            g = 1 - depth * np.exp(-tvec(j - i) / release)
            self.duck[i:j] = np.minimum(self.duck[i:j], g)

    # --- chip ---------------------------------------------------------------------------------
    def pulse(self, t, m, length, duty=0.25, bus="lead", gain=0.12, vib=0.0, slide_from=None, pan=0.0, env=None):
        n = int((length + 0.02) * SR)
        tt = tvec(n)
        f = np.full(n, hz(m))
        if slide_from is not None:
            f = hz(m) * 2 ** ((slide_from - m) * np.exp(-tt / 0.03) / 12)
        if vib:
            f = f * 2 ** (vib * np.clip((tt - 0.12) / 0.1, 0, 1) * np.sin(2 * np.pi * 6 * tt) / 12)
        x = np.where((phase(f, n) % 1.0) < duty, 1.0, -1.0)
        x = lp(x, 9000) * (env if env is not None else adsr(n, 0.003, 0.15, 0.75, 0.02))
        self.add(bus, t, x, gain, pan)

    def triangle(self, t, m, length, gain=0.32):
        n = int((length + 0.01) * SR)
        p = phase(hz(m), n) % 1.0
        x = 4 * np.abs(p - 0.5) - 1
        x = np.round(x * 8) / 8  # the 4-bit staircase of an old console
        self.add("bass", t, lp(x, 6000) * adsr(n, 0.002, 0.2, 0.9, 0.015), gain)

    def chip_kick(self, t, gain=1.0):
        n = int(0.16 * SR)
        tt = tvec(n)
        f = 55 + 300 * np.exp(-tt * 45)
        p = phase(f, n) % 1.0
        x = (4 * np.abs(p - 0.5) - 1) * np.exp(-tt * 18)
        self.add("drums", t, x, 0.5 * gain)

    def chip_noise(self, t, length, gain=0.1, period=1):
        """The console's noise channel: random steps held `period` samples (coarser = lower)."""
        n = int(length * SR)
        x = np.repeat(self.rng.choice([-1.0, 1.0], n // period + 1), period)[:n]
        self.add("drums", t, x * np.exp(-tvec(n) / (length * 0.35)), gain)

    # --- FM mallets ---------------------------------------------------------------------------
    def kalimba(self, t, m, gain=0.2, pan=0.0, decay=1.4, bright=1.0):
        n = int(min(decay * 1.6, 2.5) * SR)
        tt = tvec(n)
        f = hz(m)
        idx = bright * (2.2 * np.exp(-tt * 30) + 0.15)
        x = np.sin(2 * np.pi * f * tt + idx * np.sin(2 * np.pi * f * 2.0 * tt))
        x += 0.18 * np.sin(2 * np.pi * f * 5.9 * tt) * np.exp(-tt * 45)  # the tine's click
        x *= np.exp(-tt * (3.2 / decay)) * np.minimum(1, tt / 0.002)
        self.add("keys", t, x, gain, pan)

    def music_box(self, t, m, gain=0.14, pan=0.0):
        n = int(1.8 * SR)
        tt = tvec(n)
        f = hz(m)
        x = np.sin(2 * np.pi * f * tt + 0.9 * np.exp(-tt * 9) * np.sin(2 * np.pi * f * 3.5 * tt))
        x += 0.3 * np.sin(2 * np.pi * f * 4.0 * tt) * np.exp(-tt * 12)
        x *= np.exp(-tt * 2.2) * np.minimum(1, tt / 0.002)
        self.add("lead", t, x, gain, pan)

    def sub(self, t, m, length, gain=0.45, glide_from=None):
        n = int((length + 0.03) * SR)
        tt = tvec(n)
        f = np.full(n, hz(m))
        if glide_from is not None:
            f = hz(m) * 2 ** ((glide_from - m) * np.exp(-tt / 0.06) / 12)
        p = 2 * np.pi * phase(f, n)
        x = np.sin(p) + 0.12 * np.sin(2 * p)
        self.add("bass", t, x * adsr(n, 0.01, 0.4, 0.8, 0.05), gain)

    # --- analog-style synths ------------------------------------------------------------------
    def saw(self, f, n, detune=0.0, ph0=0.0):
        return 2 * ((phase(f * 2 ** (detune / 1200), n) + ph0) % 1.0) - 1

    def squelch_bass(self, t, m, length, accent=False, gain=0.34, slide_from=None):
        """A resonant synth bass: a saw through a low-pass that snaps open and closes (accent: more)."""
        n = int((length + 0.02) * SR)
        tt = tvec(n)
        f = np.full(n, hz(m))
        if slide_from is not None:
            f = hz(m) * 2 ** ((slide_from - m) * np.exp(-tt / 0.04) / 12)
        x = 0.7 * self.saw(f, n) + 0.3 * np.where((phase(f, n) % 1) < 0.5, 1.0, -1.0)
        cut = 180 + (2600 if accent else 1300) * np.exp(-tt / 0.09)
        x = resonant_lp(x, cut, q=5.5 if accent else 3.5)
        self.add("bass", t, np.tanh(1.8 * x) * adsr(n, 0.003, 0.25, 0.7, 0.02), gain)

    def clav(self, t, notes, length=0.09, gain=0.11, pan=0.25):
        n = int((length + 0.03) * SR)
        tt = tvec(n)
        x = np.zeros(n)
        for m in notes:
            x += np.where((phase(hz(m), n) % 1) < 0.3, 1.0, -1.0)
        x = resonant_lp(x / len(notes), 900 + 3500 * np.exp(-tt / 0.03), q=2.5)
        self.add("keys", t, x * adsr(n, 0.001, 0.05, 0.35, 0.015), gain, pan)

    def brass(self, t, notes, length, gain=0.09):
        n = int((length + 0.08) * SR)
        tt = tvec(n)
        x = np.zeros(n)
        for m in notes:
            for d in (-9, 0, 9):
                x += self.saw(hz(m), n, d, self.rng.random())
        cut = 700 + 2200 * np.minimum(1, tt / 0.06) * np.exp(-tt / 0.25)
        x = resonant_lp(x / (3 * len(notes)), cut, q=1.2) * adsr(n, 0.02, 0.2, 0.7, 0.06)
        self.add("keys", t, x, gain, -0.3)
        self.add("keys", t + 0.012, x, gain, 0.3)

    def square_lead(self, t, m, length, gain=0.1, slide_from=None):
        n = int((length + 0.04) * SR)
        tt = tvec(n)
        f = np.full(n, hz(m))
        if slide_from is not None:
            f = hz(m) * 2 ** ((slide_from - m) * np.exp(-tt / 0.05) / 12)
        f = f * 2 ** (0.18 * np.clip((tt - 0.15) / 0.1, 0, 1) * np.sin(2 * np.pi * 5.5 * tt) / 12)
        x = np.where((phase(f, n) % 1) < 0.5, 1.0, -1.0) * 0.6 + self.saw(f, n, 7) * 0.4
        x = resonant_lp(x, 1600 + 2400 * np.exp(-tt / 0.12), q=1.6)
        self.add("lead", t, x * adsr(n, 0.008, 0.3, 0.75, 0.04), gain, 0.05)

    # --- an 808-style kit (the 808 was synthesis to begin with) --------------------------------
    def kick808(self, t, gain=1.0, decay=0.45):
        n = int(decay * 1.4 * SR)
        tt = tvec(n)
        f = 47 + 95 * np.exp(-tt * 28)
        x = np.sin(2 * np.pi * phase(f, n)) * np.exp(-tt / decay * 2.2)
        x += 0.25 * hp(self.noise(n), 3000) * np.exp(-tt * 400)
        self.add("drums", t, np.tanh(1.3 * x), 0.6 * gain)

    def clap808(self, t, gain=1.0):
        n = int(0.3 * SR)
        tt = tvec(n)
        x = bp(self.noise(n), 900, 2800)
        e = sum(np.exp(-np.maximum(0, tt - d) * 90) * (tt >= d) for d in (0, 0.009, 0.018))
        e = e + 0.7 * np.exp(-np.maximum(0, tt - 0.026) * 16) * (tt >= 0.026)
        self.add("drums", t, x * e, 0.38 * gain, 0.05)

    def hat808(self, t, open_=False, gain=1.0):
        n = int((0.32 if open_ else 0.05) * SR)
        tt = tvec(n)
        x = sum(np.where((phase(f, n) % 1) < 0.5, 1.0, -1.0) for f in (205.3, 304.4, 369.6, 522.7, 540.0, 800.0))
        x = hp(bp(x, 6000, 14000), 7000) * np.exp(-tt * (9 if open_ else 75))
        self.add("drums", t, x, (0.05 if open_ else 0.04) * gain, 0.35)

    def rim(self, t, gain=1.0, pan=-0.3):
        n = int(0.05 * SR)
        tt = tvec(n)
        x = np.sin(2 * np.pi * 1700 * tt) * np.exp(-tt * 140) + 0.6 * bp(self.noise(n), 2500, 5000) * np.exp(-tt * 300)
        self.add("drums", t, x, 0.16 * gain, pan)

    def shaker(self, t, gain=1.0):
        n = int(0.06 * SR)
        tt = tvec(n)
        x = hp(self.noise(n), 7000) * np.minimum(1, tt / 0.01) * np.exp(-tt * 60)
        self.add("drums", t, x, 0.035 * gain, 0.4)

    # --- sound effects ------------------------------------------------------------------------
    def whoosh(self, t, length=0.4, gain=1.0):
        n = int(length * SR)
        tt = np.linspace(0, 1, n)
        cut = 400 + 5000 * tt ** 1.5
        x = resonant_lp(self.noise(n), cut, q=1.4) * np.sin(np.pi * tt) ** 2
        self.add("fx", t - length * 0.45, x, 0.12 * gain, 0.0)

    def tick(self, t, gain=1.0):
        n = int(0.03 * SR)
        tt = tvec(n)
        x = np.sin(2 * np.pi * 2100 * tt) * np.exp(-tt * 220)
        self.add("fx", t, x, 0.12 * gain, 0.15)

    # --- the mix ------------------------------------------------------------------------------
    def mix(self, levels=None, reverb=0.18, room=1.0):
        levels = levels or {}
        ir_n = int(room * 1.3 * SR)
        ir = lp(self.noise(ir_n), 7000) * np.exp(-tvec(ir_n) * (4.0 / room))
        ir /= np.sqrt(np.sum(ir ** 2))
        stems = {k: v * levels.get(k, 1.0) for k, v in self.bus.items()}
        for k in ("bass", "keys", "lead"):
            stems[k] = stems[k] * self.duck[:, None]
        send = stems["keys"] * 0.8 + stems["lead"] + stems["fx"] * 0.5 + stems["drums"] * 0.15
        wet = np.stack([signal.fftconvolve(send[:, c], ir)[: self.n] for c in (0, 1)], axis=1) * reverb
        out = sum(stems.values()) + wet
        for c in (0, 1):
            out[:, c] = lp(hp(out[:, c], 32), 15000)
        rms = np.sqrt(np.mean(out ** 2)) + 1e-9
        out *= 0.1 / rms  # about -15 LUFS: a bed under the picture
        out = np.tanh(out * 1.1) / np.tanh(1.1)
        out *= min(1.0, 0.89 / (np.max(np.abs(out)) + 1e-9))
        return out


class Context:
    """Where a song plays on the episode's timeline."""

    def __init__(self, timeline, bpm, swing=0.5):
        self.duration = timeline["duration"]
        self.beat = 60.0 / bpm
        self.bar = 4 * self.beat
        self.swing = swing
        sec = timeline["sections"]
        self.drop = next((a for a, b, k in sec if k == "groove"), 0.0)
        self.end_at = next((a for a, b, k in sec if k == "end"), self.duration)
        self.nbars = int(np.ceil((self.end_at - self.drop) / self.bar - 1e-6))
        self.events = timeline["events"]

    def at(self, bar, step, steps=8):
        """Seconds of step `step` (of `steps` a bar, swung in pairs) of bar `bar` from the drop."""
        per_beat = steps // 4
        beat_i, sub = divmod(step, per_beat)
        frac = sub / per_beat
        if per_beat == 2 and sub == 1:
            frac = self.swing
        elif per_beat == 4 and sub % 2 == 1:
            frac = (sub - 1) / 4 + (self.swing - 0.5) * 0.5 + 0.25
        return self.drop + bar * self.bar + (beat_i + frac) * self.beat

    def before_end(self, t, margin=0.02):
        return t < self.end_at - margin


def soundtrack(timeline: dict, out: Path, song="chip", seed=5):
    """Plays song `song` (songs.py) on the timeline ({"duration", "sections": [(start, end, intro |
    groove | end)], "events": [(t, whoosh | fade | click | pop | swish)]}), writes a 16-bit WAV."""
    from .songs import SONGS
    s = SONGS[song]
    band = Band(timeline["duration"], seed)
    ctx = Context(timeline, s["bpm"], s.get("swing", 0.5))
    s["arrange"](band, ctx)
    for t, kind in timeline["events"]:
        if kind in ("whoosh", "fade"):
            band.whoosh(t, 0.4 if kind == "whoosh" else 0.5, 1.0 if kind == "whoosh" else 0.6)
        elif kind == "click":
            band.tick(t)
        elif kind == "pop" and "pop" in s:
            s["pop"](band, ctx, t)
    audio = band.mix(s.get("levels"), s.get("reverb", 0.18), s.get("room", 1.0))[: int(timeline["duration"] * SR)]
    fade = int(0.5 * SR)
    audio[-fade:] *= np.linspace(1, 0, fade)[:, None]
    pcm = (np.clip(audio, -1, 1) * 32767).astype("<i2")
    with wave.open(str(out), "wb") as w:
        w.setnchannels(2)
        w.setsampwidth(2)
        w.setframerate(SR)
        w.writeframes(pcm.tobytes())
    return out
