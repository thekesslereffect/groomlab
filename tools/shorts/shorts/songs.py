# SPDX-License-Identifier: Apache-2.0
"""The shorts' songs, written out note by note; music.py's instruments play them.

Each song arranges itself on the episode's timeline (ctx: the hook before ctx.drop, the steps from
the drop, the end card from ctx.end_at), so cuts land on its beats. Notes are midi numbers; times
are steps of a bar (8: eighths, 16: sixteenths).

- chip:   "Pixel Part", 150 bpm, F major: pulse-wave lead, fast arpeggios, triangle bass, noise drums.
- mallet: "Lydian Loop", 92 bpm, Eb Lydian: FM kalimba playing 3 against 4, a music box, soft 808.
- funk:   "Squelch", 104 bpm, E Dorian: resonant synth bass, 808 kit, clav chops, a square-lead hook.
"""


# --- chip -----------------------------------------------------------------------------------------
CHIP_CHORDS = [  # [(eighth, bass root, arpeggio)]
    [(0, 41, (65, 69, 72, 77))],                                  # F
    [(0, 45, (69, 73, 76, 79))],                                  # A7
    [(0, 38, (62, 65, 69, 72))],                                  # Dm7
    [(0, 46, (70, 74, 77, 82)), (4, 46, (70, 73, 77, 79))],         # Bb | Bbm6
]
CHIP_TUNE = [  # (eighth, midi, eighths long), bars 1-4 then the answer, 5-8
    [(0, 72, 1), (1, 77, 1), (2, 81, 2), (4, 79, 1), (5, 77, 1), (6, 79, 2)],
    [(0, 73, 2), (2, 76, 1), (3, 79, 1), (4, 81, 3), (7, 79, 1)],
    [(0, 77, 2), (2, 74, 1), (3, 72, 1), (4, 69, 2), (6, 72, 1), (7, 74, 1)],
    [(0, 74, 2), (2, 77, 1), (3, 74, 1), (4, 73, 2), (6, 70, 1), (7, 72, 1)],
    [(0, 84, 2), (2, 81, 1), (3, 77, 1), (4, 81, 1), (5, 84, 1), (6, 86, 2)],
    [(0, 85, 3), (3, 81, 1), (4, 79, 1), (5, 76, 1), (6, 73, 2)],
    [(0, 74, 1), (1, 77, 1), (2, 81, 1), (3, 84, 1), (4, 86, 2), (6, 84, 1), (7, 81, 1)],
    [(0, 82, 2), (2, 81, 1), (3, 77, 1), (4, 77, 2), (6, 73, 1), (7, 72, 1)],
]


def _chip(band, ctx):
    e8 = ctx.beat / 2

    def lead(t, m, length, gain=0.11):
        band.pulse(t, m, length, duty=0.25, gain=gain, vib=0.25 if length > 0.3 else 0.0, pan=0.15)
        band.pulse(t + 3 * ctx.beat / 4, m, length, duty=0.25, gain=gain * 0.3, pan=-0.4)  # the echo

    def arp(t0, notes, length, gain=0.045):
        k = 0
        step = 0.05
        while k * step < length - 0.01:
            band.pulse(t0 + k * step, notes[k % len(notes)] + 12, step, duty=0.125, bus="keys", gain=gain, pan=-0.3,
                       env=None)
            k += 1

    # The hook: the F arpeggio rising in, a noise sweep, a chromatic pickup into bar 1.
    if ctx.drop > 0.3:
        arp(0.0, CHIP_CHORDS[0][0][2], ctx.drop, 0.03)
        for i in range(int(ctx.drop / e8)):
            band.chip_noise(i * e8, 0.03, 0.02 + 0.05 * i * e8 / ctx.drop)
    for k, m in enumerate((69, 70, 71)):
        lead(ctx.drop - (3 - k) * e8, m, e8 * 0.9)
    for b in range(ctx.nbars):
        changes = CHIP_CHORDS[b % 4]
        for i, (e, root, notes) in enumerate(changes):
            end = changes[i + 1][0] if i + 1 < len(changes) else 8
            t0 = ctx.at(b, e)
            arp(t0, notes, min((end - e) * e8, ctx.end_at - t0))
            for k in range(e, end):  # the bass bounces in octaves
                tk = ctx.at(b, k)
                if ctx.before_end(tk):
                    band.triangle(tk, root + (12 if k % 2 else 0), e8 * 0.85)
        for k in range(8):
            tk = ctx.at(b, k)
            if not ctx.before_end(tk):
                break
            if k in (0, 3, 4):
                band.chip_kick(tk)
            if k in (2, 6):
                band.chip_noise(tk, 0.13, 0.11, period=3)
            band.chip_noise(tk, 0.025, 0.035 if k % 2 else 0.05)
        for e, m, ln in CHIP_TUNE[b % len(CHIP_TUNE)]:
            te = ctx.at(b, e)
            if ctx.before_end(te, 0.05):
                lead(te, m, min(ln * e8 * 0.92, ctx.end_at - te))
    if ctx.end_at < ctx.duration:  # F, rolled up, the tune landing on F with vibrato
        for k, m in enumerate((53, 60, 65, 69, 72, 77, 81)):
            band.pulse(ctx.end_at + k * 0.045, m, 1.2, duty=0.125, bus="keys", gain=0.05, pan=-0.5 + k / 6)
        band.triangle(ctx.end_at, 41, 1.0)
        band.chip_kick(ctx.end_at)
        band.pulse(ctx.end_at, 77, 1.1, duty=0.25, gain=0.12, vib=0.35)
        _chip_coin(band, ctx, ctx.end_at + 0.6)


def _chip_coin(band, ctx, t):
    band.pulse(t, 83, 0.06, duty=0.5, bus="fx", gain=0.07)
    band.pulse(t + 0.06, 88, 0.22, duty=0.5, bus="fx", gain=0.07)


# --- mallet ---------------------------------------------------------------------------------------
MALLET_CHORDS = [  # (bass root, ostinato cell of 3, rolled chord)
    (39, (70, 74, 79), (63, 67, 70, 74, 77)),   # Ebmaj9
    (39, (69, 72, 77), (65, 69, 72, 75)),       # F/Eb (Lydian's raised fourth)
    (43, (70, 74, 77), (67, 70, 74, 77)),       # Gm7
    (44, (72, 75, 74), (68, 72, 75, 79)),       # Abmaj7#11
]
MALLET_TUNE = [  # (eighth, midi)
    [(0, 79), (3, 82), (4, 86), (6, 84)],
    [(0, 81), (3, 79), (4, 77), (6, 74)],
    [(0, 79), (2, 82), (3, 86), (4, 84), (7, 82)],
    [(0, 79), (2, 75), (4, 74), (6, 72)],
    [(0, 86), (2, 84), (3, 82), (4, 79), (7, 82)],
    [(0, 81), (2, 84), (4, 89), (7, 86)],
    [(0, 82), (3, 79), (4, 77), (6, 74)],
    [(0, 75), (4, 74), (6, 72)],
]


def _mallet(band, ctx):
    s16 = ctx.beat / 4

    def ostinato(t0, cell, steps, gain=0.11):
        for i in range(steps):  # a 3-note cell over 16ths: it comes round every 3, against the 4
            t = t0 + i * s16
            if ctx.before_end(t):
                band.kalimba(t, cell[i % 3], gain * (1.0 if i % 3 == 0 else 0.7), pan=(-0.45, 0.0, 0.45)[i % 3],
                             decay=0.9)

    if ctx.drop > 0.3:  # the hook: the ostinato alone, then a two-note pickup
        n = int(round(ctx.drop / s16))
        ostinato(ctx.drop - n * s16, MALLET_CHORDS[0][1], n, 0.08)
    band.music_box(ctx.at(0, -2), 70)
    band.music_box(ctx.at(0, -1), 74)
    for b in range(ctx.nbars):
        root, cell, chord = MALLET_CHORDS[b % 4]
        t0 = ctx.at(b, 0, 16)
        ostinato(t0, cell, 16)
        for k, m in enumerate(chord):  # the chord rolled low on the one
            band.kalimba(t0 + k * 0.025, m - 12, 0.07, pan=-0.2 + 0.1 * k, decay=1.6, bright=0.6)
        for st, off, ln in ((0, 0, 6), (7, 0, 3), (10, 7, 5)):
            ts = ctx.at(b, st, 16)
            if ctx.before_end(ts):
                band.sub(ts, root + off, ln * s16, glide_from=(root if off else None))
        for st in range(16):
            ts = ctx.at(b, st, 16)
            if not ctx.before_end(ts):
                break
            if st in (0, 7, 10):
                band.kick808(ts, 0.7, decay=0.32)
                band.sidechain(ts, 0.35)
            if st in (4, 12):
                band.rim(ts)
            if st == 12 and b % 2:
                band.rim(ts + s16, 0.5, pan=0.3)
            band.shaker(ts, 1.3 if st % 4 == 2 else 0.6)
        for e, m in MALLET_TUNE[b % len(MALLET_TUNE)]:
            te = ctx.at(b, 2 * e, 16)
            if ctx.before_end(te, 0.05):
                band.music_box(te, m)
    if ctx.end_at < ctx.duration:  # Ebmaj9 rolled up the kalimba, the music box on Eb and G
        for k, m in enumerate((51, 58, 63, 67, 70, 74, 77, 82)):
            band.kalimba(ctx.end_at + k * 0.05, m, 0.11, pan=-0.6 + k * 0.17, decay=2.0)
        band.sub(ctx.end_at, 39, 1.4)
        band.kick808(ctx.end_at, 0.7)
        band.music_box(ctx.end_at + 0.1, 87)
        band.music_box(ctx.end_at + 0.4, 91, 0.1)


def _mallet_pop(band, ctx, t):
    band.kalimba(t, 82, 0.09, pan=0.3, decay=0.6)
    band.kalimba(t + 0.07, 87, 0.09, pan=0.5, decay=0.8)


# --- funk -----------------------------------------------------------------------------------------
FUNK_CHORDS = [  # [(16th, bass root, voicing)]
    [(0, 40, (62, 66, 67, 71))],                                  # Em9
    [(0, 45, (61, 64, 67, 71))],                                  # A9 (C# E G B)
    [(0, 40, (62, 66, 67, 71))],                                  # Em9
    [(0, 48, (64, 67, 71, 74)), (8, 47, (63, 69, 74))],             # Cmaj7 | B7#9
]
FUNK_BASS = [  # (16th, midi, 16ths long, accent)
    [(0, 40, 2, 1), (3, 52, 1, 0), (5, 40, 1, 0), (6, 47, 2, 0), (8, 50, 1, 0), (10, 52, 1, 1), (11, 50, 1, 0),
     (12, 47, 2, 0), (14, 45, 1, 0), (15, 43, 1, 0)],
    [(0, 45, 2, 1), (3, 57, 1, 0), (5, 45, 1, 0), (6, 52, 2, 0), (8, 55, 1, 0), (10, 57, 1, 1), (11, 55, 1, 0),
     (12, 52, 1, 0), (13, 49, 1, 0), (14, 42, 1, 0), (15, 41, 1, 0)],
    None,  # as bar 1
    [(0, 48, 2, 1), (3, 60, 1, 0), (5, 48, 1, 0), (6, 55, 1, 0), (8, 47, 2, 1), (11, 59, 1, 0), (12, 47, 1, 0),
     (14, 51, 1, 0), (15, 47, 1, 0)],
]
FUNK_HOOK = [  # (16th, midi, 16ths long, slide from)
    [(0, 71, 2, None), (2, 74, 2, None), (4, 76, 3, 74), (8, 79, 1, None), (9, 76, 1, None), (10, 74, 2, None),
     (12, 71, 4, None)],
    [(0, 73, 2, None), (2, 76, 2, None), (4, 78, 2, None), (6, 76, 2, None), (8, 73, 2, None), (10, 71, 2, None),
     (12, 69, 3, None), (15, 71, 1, None)],
    [(0, 76, 3, 74), (4, 79, 2, None), (6, 81, 2, None), (8, 83, 4, 81), (12, 81, 2, None), (14, 79, 2, None)],
    [(0, 76, 2, None), (2, 79, 2, None), (4, 83, 3, None), (8, 78, 2, None), (10, 75, 2, None), (12, 74, 2, None),
     (14, 71, 2, None)],
]
FUNK_CLAV = (2, 5, 7, 10, 13, 15)


def _funk(band, ctx):
    s16 = ctx.beat / 4
    if ctx.drop > 0.3:  # the hook: hats and clav chops, a clap roll into the drop
        n = int(round(ctx.drop / s16))
        for i in range(n):
            t = ctx.drop - (n - i) * s16
            band.hat808(t, gain=0.8 if i % 2 else 1.1)
            if i % 4 in (2, 3) and i < n - 4:
                band.clav(t, FUNK_CHORDS[0][0][2], gain=0.08, pan=(0.3 if i % 2 else -0.3))
            if i >= n - 4:
                band.clap808(t, 0.4 + 0.15 * (i - n + 4))
        band.squelch_bass(ctx.drop - 2 * s16, 40, 2 * s16 * 0.9, slide_from=35)
    for b in range(ctx.nbars):
        changes = FUNK_CHORDS[b % 4]
        for st, m, ln, acc in FUNK_BASS[b % 4] or FUNK_BASS[0]:
            ts = ctx.at(b, st, 16)
            if ctx.before_end(ts):
                band.squelch_bass(ts, m, ln * s16 * 0.9, accent=bool(acc))
        for k, st in enumerate(FUNK_CLAV):
            ts = ctx.at(b, st, 16)
            voicing = [v for e, r, v in changes if e <= st][-1]
            if ctx.before_end(ts):
                band.clav(ts, voicing, pan=(0.3 if k % 2 else -0.3))
        if b % 4 == 1:  # brass answers on the A9
            for st in (0, 3):
                band.brass(ctx.at(b, st, 16), (64, 67, 71, 73), s16 * 2)
        if b % 4 == 3:
            band.brass(ctx.at(b, 8, 16), (63, 69, 74), s16 * 3)
        for st in range(16):
            ts = ctx.at(b, st, 16)
            if not ctx.before_end(ts):
                break
            if st in (0, 6, 10) or (st == 15 and b % 2):
                band.kick808(ts, 1.0 if st == 0 else 0.8, decay=0.3)
                band.sidechain(ts, 0.3)
            if st in (4, 12):
                band.clap808(ts)
            if st in (7, 15) and not (st == 15 and b % 2):
                band.clap808(ts, 0.18)  # ghost notes
            open_ = st == 14 and b % 2 == 1
            band.hat808(ts, open_=open_, gain=1.2 if st % 4 == 2 else 0.7)
        for st, m, ln, sl in FUNK_HOOK[b % 4]:
            ts = ctx.at(b, st, 16)
            if ctx.before_end(ts, 0.05) and b >= 0:
                band.square_lead(ts, m, min(ln * s16 * 0.9, ctx.end_at - ts), slide_from=sl)
    if ctx.end_at < ctx.duration:  # Em9 hit and held, the bass sliding down, the lead on E
        band.kick808(ctx.end_at, 1.0)
        band.clap808(ctx.end_at, 0.8)
        band.hat808(ctx.end_at, open_=True)
        band.brass(ctx.end_at, (62, 66, 67, 71, 74), 1.2, 0.11)
        band.squelch_bass(ctx.end_at, 40, 0.9, accent=True)
        band.square_lead(ctx.end_at, 76, 1.1, 0.1, slide_from=74)


def _funk_pop(band, ctx, t):
    band.square_lead(t, 83, 0.09, 0.06, slide_from=76)


SONGS = {
    "chip": {"title": "Pixel Part", "bpm": 150, "arrange": _chip, "pop": _chip_coin,
             "levels": {"drums": 1.0, "bass": 1.0, "keys": 0.9, "lead": 1.1}, "reverb": 0.08, "room": 0.6},
    "mallet": {"title": "Lydian Loop", "bpm": 92, "arrange": _mallet, "pop": _mallet_pop,
               "levels": {"drums": 1.1, "bass": 0.5, "keys": 1.6, "lead": 1.3}, "reverb": 0.25, "room": 1.3},
    "funk": {"title": "Squelch", "bpm": 104, "swing": 0.56, "arrange": _funk, "pop": _funk_pop,
             "levels": {"drums": 1.1, "bass": 1.0, "keys": 0.9, "lead": 1.0}, "reverb": 0.12, "room": 0.8},
}
