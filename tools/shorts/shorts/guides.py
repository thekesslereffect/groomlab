# SPDX-License-Identifier: Apache-2.0
"""Helpers episodes use to write guide curves by hand (for add_guides' "points").

A guide rides the head's shell: it leaves the root, arcs over the head (toward `flow`) a bit off
the scalp, then falls toward gravity. Lengths are in the groom's scene units; episodes pass the
head's center and radius (comb_guides or scalp_landmarks answer them).
"""
from __future__ import annotations

import math


def _add(a, b):
    return [a[0] + b[0], a[1] + b[1], a[2] + b[2]]


def _sub(a, b):
    return [a[0] - b[0], a[1] - b[1], a[2] - b[2]]


def _mul(a, s):
    return [a[0] * s, a[1] * s, a[2] * s]


def _dot(a, b):
    return a[0] * b[0] + a[1] * b[1] + a[2] * b[2]


def _unit(a):
    n = math.sqrt(_dot(a, a)) or 1.0
    return [a[0] / n, a[1] / n, a[2] / n]


def shell_guide(center, root, flow, sweep_degrees=90.0, lift=2.0, fall=6.0, points=10, down=(0.0, -1.0, 0.0)):
    """Points root first: an arc of `sweep_degrees` round `center` toward `flow` that rises `lift`
    off the scalp, then `fall` units bending toward `down`."""
    d0 = _unit(_sub(root, center))
    r0 = math.sqrt(_dot(_sub(root, center), _sub(root, center)))
    t = _sub(flow, _mul(d0, _dot(flow, d0)))
    t = _unit(t)
    arc_n = max(2, int(points * 0.6))
    a_end = math.radians(sweep_degrees)
    out = []
    for i in range(arc_n + 1):
        s = i / arc_n
        a = a_end * s
        rise = 1.0 - (1.0 - min(1.0, s * 2.5)) ** 2  # lifts off the scalp fast, then rides
        r = r0 + lift * rise
        d = _add(_mul(d0, math.cos(a)), _mul(t, math.sin(a)))
        out.append(_add(center, _mul(d, r)))
    # The fall: continue along the arc's heading, turning toward gravity.
    heading = _unit(_sub(out[-1], out[-2]))
    fall_n = max(1, points - arc_n)
    step = fall / fall_n
    p = out[-1]
    for i in range(1, fall_n + 1):
        w = min(1.0, i / fall_n * 1.6)
        heading = _unit(_add(_mul(heading, 1.0 - w * 0.5), _mul(list(down), w * 0.5)))
        p = _add(p, _mul(heading, step))
        out.append(p)
    return [[round(v, 4) for v in q] for q in out]


def mirror_x(guide):
    return [[-p[0], p[1], p[2]] for p in guide]
