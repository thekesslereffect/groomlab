# SPDX-License-Identifier: Apache-2.0
"""Lays an episode out on the vertical canvas, frame by frame, and encodes it with ffmpeg.

The screen, top to bottom: the series row and the episode's title; the hero card (the app's
viewport renders, with Ken Burns drift and transitions between shots); a floating "app window"
card cropped from the app's UI with a cursor that clicks where the step happens; the step's
caption (badge, title, a short note, the menu path); the progress bar. Beats are the episode's
timeline: a hook, steps, an outro.
"""
from __future__ import annotations

import math
import subprocess
from dataclasses import dataclass, field
from pathlib import Path

from PIL import Image, ImageDraw, ImageFilter

from . import theme as T


# --- easing -----------------------------------------------------------------------------------

def clamp01(x):
    return 0.0 if x < 0 else 1.0 if x > 1 else x


def ease_out_cubic(x):
    x = clamp01(x)
    return 1 - (1 - x) ** 3


def ease_in_out_cubic(x):
    x = clamp01(x)
    return 4 * x * x * x if x < 0.5 else 1 - (-2 * x + 2) ** 3 / 2


def ease_out_back(x, s=1.70158):
    x = clamp01(x)
    return 1 + (s + 1) * (x - 1) ** 3 + s * (x - 1) ** 2


def lerp(a, b, t):
    return a + (b - a) * t


# --- drawing helpers --------------------------------------------------------------------------

def text_size(text, font):
    box = font.getbbox(text)
    return box[2] - box[0], box[3] - box[1], box


def text_layer(text, font, fill, pad=4):
    """The text on a transparent layer cropped to its ink (plus pad)."""
    w, h, box = text_size(text, font)
    im = Image.new("RGBA", (w + 2 * pad, h + 2 * pad), (0, 0, 0, 0))
    ImageDraw.Draw(im).text((pad - box[0], pad - box[1]), text, font=font, fill=fill)
    return im


def pill(text, font, fill, ink, pad_x=22, pad_y=12, radius=None, outline=None):
    w, h, box = text_size(text, font)
    asc = font.getmetrics()[0]
    ph = asc + 2 * pad_y
    im = Image.new("RGBA", (w + 2 * pad_x, ph), (0, 0, 0, 0))
    d = ImageDraw.Draw(im)
    d.rounded_rectangle((0, 0, im.width - 1, im.height - 1), radius=radius if radius is not None else ph // 2,
                        fill=fill, outline=outline, width=2 if outline else 0)
    d.text((pad_x - box[0], pad_y), text, font=font, fill=ink)
    return im


def with_alpha(im, k):
    if k >= 0.999:
        return im
    out = im.copy()
    a = out.getchannel("A").point(lambda v: int(v * k))
    out.putalpha(a)
    return out


def rounded_mask(size, radius):
    m = Image.new("L", size, 0)
    ImageDraw.Draw(m).rounded_rectangle((0, 0, size[0] - 1, size[1] - 1), radius=radius, fill=255)
    return m


def shadow(size, radius, blur=28, alpha=150, spread=8):
    w, h = size
    im = Image.new("RGBA", (w + 4 * blur, h + 4 * blur), (0, 0, 0, 0))
    ImageDraw.Draw(im).rounded_rectangle((2 * blur - spread, 2 * blur - spread + 12, 2 * blur + w + spread,
                                          2 * blur + h + spread + 12), radius=radius, fill=(0, 0, 0, alpha))
    return im.filter(ImageFilter.GaussianBlur(blur)), 2 * blur


def cursor_image(scale=1.0):
    """An arrow pointer, white with a dark outline."""
    pts = [(0, 0), (0, 34), (9, 26), (15, 40), (21, 37), (15, 24), (27, 24)]
    s = 1.6 * scale
    im = Image.new("RGBA", (int(34 * s) + 8, int(46 * s) + 8), (0, 0, 0, 0))
    d = ImageDraw.Draw(im)
    poly = [(4 + x * s, 4 + y * s) for x, y in pts]
    d.polygon(poly, fill=(20, 20, 24, 255))
    inner = [(4 + x * s * 0.86 + 2.2 * s, 4 + y * s * 0.86 + 3.4 * s) for x, y in pts]
    d.polygon(inner, fill=(250, 250, 252, 255))
    return im


# --- the timeline -----------------------------------------------------------------------------

@dataclass
class HeroEntry:
    start: float
    end: float
    shot: str
    transition: str
    trans_dur: float
    color: tuple
    zoom: tuple = (1.0, 1.05)


@dataclass
class Beat:
    kind: str
    start: float
    end: float
    spec: dict
    color: tuple
    step: int = 0           # 1-based for steps
    layers: list = field(default_factory=list)


class Short:
    def __init__(self, episode: dict, work: Path, states: dict):
        self.ep = episode
        self.work = work
        self.states = states
        self.focus = episode.get("focus", (0.5, 0.46))
        self.images = {}
        self.beats: list[Beat] = []
        self.hero: list[HeroEntry] = []
        self._build_timeline()
        self.duration = self.beats[-1].end
        self._build_static()

    # timeline
    def _snap(self, seconds, grid=1.0):
        """With music, times land on its beat (grid: a share of a beat), so cuts hit the drums."""
        cfg = self.ep.get("music")
        bpm = None
        if cfg:
            from .songs import SONGS
            bpm = cfg.get("bpm") or SONGS[cfg.get("song", "chip")]["bpm"]
        if not bpm:
            return seconds
        step = 60.0 / bpm * grid
        return max(step, round(seconds / step) * step)

    def _build_timeline(self):
        t = 0.0
        step = 0
        for spec in self.ep["beats"]:
            kind = spec["kind"]
            dur = self._snap(float(spec["dur"]))
            if kind == "step":
                step += 1
                color = T.STEP_COLORS[(step - 1) % len(T.STEP_COLORS)]
            elif kind == "outro":
                color = T.EMERALD
            else:
                color = T.YELLOW
            beat = Beat(kind, t, t + dur, spec, color, step if kind == "step" else 0)
            self.beats.append(beat)
            shots = spec.get("shots") or ([spec["shot"]] if "shot" in spec else [])
            entries = [s if isinstance(s, dict) else {"shot": s} for s in shots]
            n = len(entries)
            for i, e in enumerate(entries):
                at = self._snap(e["at"], 0.5) if "at" in e else self._snap(dur * i / n, 0.5) if i else 0.0
                default_tr = "cut" if not self.hero else ("wipe" if i == 0 else "fade")
                tr = e.get("transition", spec.get("transition", default_tr) if i == 0 else default_tr)
                self.hero.append(HeroEntry(t + at, 0.0, e["shot"], tr, e.get("trans_dur", 0.5 if tr == "wipe" else 0.4),
                                           color, tuple(e.get("zoom", (1.0, 1.05)))))
            t += dur
        for a, b in zip(self.hero, self.hero[1:]):
            a.end = b.start
        if self.hero:
            self.hero[-1].end = t

    # assets
    def image(self, name: str, index: int | None = None) -> Image.Image:
        key = (name, index)
        if key not in self.images:
            path = self.work / "shots" / (f"{name}/{index:03d}.png" if index is not None else f"{name}.png")
            im = Image.open(path).convert("RGB")
            if im.size != (T.HERO_RENDER, T.HERO_RENDER) and "ui" not in self.ep["shots"][name]:
                im = im.resize((T.HERO_RENDER, T.HERO_RENDER), Image.LANCZOS)
            self.images[key] = im
        return self.images[key]

    def _build_static(self):
        bg = Image.new("RGBA", (T.W, T.H), T.BG + (255,))
        d = ImageDraw.Draw(bg)
        for y in range(18, T.H, 36):
            for x in range(18, T.W, 36):
                d.ellipse((x - 1.6, y - 1.6, x + 1.6, y + 1.6), fill=T.BG_DOT)
        glow = Image.new("RGBA", (T.W, T.H), (0, 0, 0, 0))
        gx, gy = (T.HERO[0] + T.HERO[2]) // 2, (T.HERO[1] + T.HERO[3]) // 2
        ImageDraw.Draw(glow).ellipse((gx - 560, gy - 560, gx + 560, gy + 560), fill=T.ACCENT + (70,))
        bg.alpha_composite(glow.filter(ImageFilter.GaussianBlur(160)))
        hw, hh = T.HERO[2] - T.HERO[0], T.HERO[3] - T.HERO[1]
        sh, off = shadow((hw, hh), T.HERO_RADIUS, blur=30, alpha=170)
        bg.alpha_composite(sh, (T.HERO[0] - off, T.HERO[1] - off))
        # Header: the logo mark, the series name, the episode number; then the title.
        mark = Image.open(T.LOGO_MARK).convert("RGBA").resize((64, 64), Image.LANCZOS)
        bg.alpha_composite(mark, (T.MARGIN - 6, T.HEADER_Y - 10))
        name = text_layer("GroomLab", T.font(38, 760), T.TEXT)
        bg.alpha_composite(name, (T.MARGIN + 66, T.HEADER_Y + 2))
        series = pill(f"SHORTS  #{self.ep['id']}", T.font(26, 760), T.YELLOW, T.INK_ON[T.YELLOW], pad_x=20, pad_y=10)
        bg.alpha_composite(series, (T.W - T.MARGIN - series.width, T.HEADER_Y))
        title = text_layer(self.ep["title"], T.font(72, 820), T.TEXT)
        bg.alpha_composite(title, (T.MARGIN - 4, T.TITLE_Y))
        self.bg = bg
        self.hero_mask = rounded_mask((hw, hh), T.HERO_RADIUS)
        border = Image.new("RGBA", (hw, hh), (0, 0, 0, 0))
        ImageDraw.Draw(border).rounded_rectangle((0, 0, hw - 1, hh - 1), radius=T.HERO_RADIUS, outline=T.BORDER + (255,), width=3)
        self.hero_border = border
        self.cursor = cursor_image()
        for beat in self.beats:
            beat.layers = self._caption_layers(beat)
            if beat.spec.get("ui"):
                beat.inset = self._inset(beat)

    # caption layers: (image, x, y, appear_at (s from beat start), style)
    def _caption_layers(self, beat: Beat):
        spec = beat.spec
        x0, y = T.MARGIN, T.CAPTION_Y
        layers = []
        if beat.kind == "hook":
            lines = spec["lines"]
            f = T.font(84, 860)
            first = text_layer(lines[0], f, T.TEXT)
            layers.append((first, x0 - 4, y + 10, spec.get("first_at", -0.25), "rise"))  # in on frame 0: the feed's thumbnail
            if len(lines) > 1:
                hl = pill(lines[1], f, T.YELLOW, T.INK_ON[T.YELLOW], pad_x=22, pad_y=8, radius=18)
                layers.append((hl, x0 - 10, y + 10 + first.height + 18, 0.2, "pop"))
            return layers
        if beat.kind == "outro":
            done = text_layer(spec.get("title", "Done."), T.font(96, 880), T.TEXT)
            badge = self._badge("✓", T.EMERALD, 92)
            layers.append((badge, x0, y + 8, 0.05, "pop"))
            layers.append((done, x0 + 116, y + 6, 0.12, "rise"))
            cx = x0
            cy = y + 132
            for i, chip in enumerate(spec.get("chips", [])):
                c = pill(chip, T.font(32, 640), T.CARD, T.TEXT_DIM, outline=T.BORDER)
                layers.append((c, cx, cy, 0.3 + 0.1 * i, "rise"))
                cx += c.width + 14
            cta = pill(spec.get("cta", f"Free  ·  {T.SITE}"), T.font(36, 760), T.ACCENT, T.TEXT, pad_x=28, pad_y=14)
            layers.append((cta, x0, cy + 86, 0.6, "pop"))
            return layers
        # A step: the numbered badge, the title, a note, the menu path.
        badge = self._badge(str(beat.step), beat.color, 92)
        layers.append((badge, x0, y + 4, 0.0, "pop"))
        title = text_layer(spec["title"], T.font(66, 840), T.TEXT)
        layers.append((title, x0 + 118, y + 2, 0.08, "rise"))
        if spec.get("note"):
            note = text_layer(spec["note"], T.font(36, 500), T.TEXT_DIM)
            layers.append((note, x0 + 120, y + 4 + title.height + 14, 0.2, "rise"))
        where = spec.get("where") or []
        px = x0
        py = y + 150
        for i, part in enumerate(where):
            last = i == len(where) - 1
            p = pill(part, T.font(32, 700 if last else 600), beat.color if last else T.ACCENT_SOFT,
                     T.INK_ON.get(beat.color, T.TEXT) if last else T.ACCENT_INK, pad_x=20, pad_y=10, radius=14)
            layers.append((p, px, py, 0.3 + 0.12 * i, "rise"))
            px += p.width
            if not last:
                arrow = text_layer("›", T.font(40, 700), T.TEXT_MUTED)
                layers.append((arrow, px + 8, py + (p.height - arrow.height) // 2 - 2, 0.3 + 0.12 * i + 0.06, "fade"))
                px += arrow.width + 16
        return layers

    def _badge(self, label, color, size):
        im = Image.new("RGBA", (size, size), (0, 0, 0, 0))
        d = ImageDraw.Draw(im)
        d.rounded_rectangle((0, 0, size - 1, size - 1), radius=size * 0.3, fill=color)
        f = T.font(int(size * 0.56), 860)
        w, h, box = text_size(label, f)
        d.text(((size - w) / 2 - box[0], (size - h) / 2 - box[1]), label, font=f, fill=T.INK_ON.get(color, T.TEXT))
        return im

    def _inset(self, beat: Beat):
        """The app-window card: the UI crop under a small title bar, its target ring and cursor
        path in the card's own pixels."""
        ui = beat.spec["ui"]
        src = Image.open(self.work / "shots" / f"{ui['shot']}.png").convert("RGB")
        cx0, cy0, cx1, cy1 = ui["crop"]
        crop = src.crop((cx0, cy0, cx1, cy1))
        bar = 40
        mw, mh = T.INSET_MAX
        s = min(mw / crop.width, (mh - bar) / crop.height, ui.get("max_scale", 1.6))
        cw, ch = int(crop.width * s), int(crop.height * s)
        crop = crop.resize((cw, ch), Image.LANCZOS)
        card = Image.new("RGBA", (cw, ch + bar), T.PANEL + (255,))
        d = ImageDraw.Draw(card)
        for i, c in enumerate((T.RED, T.YELLOW, T.EMERALD)):
            d.ellipse((16 + i * 22, bar / 2 - 6, 28 + i * 22, bar / 2 + 6), fill=c)
        label = ui.get("label", "GroomLab")
        lf = T.font(22, 650)
        lw, lh, lbox = text_size(label, lf)
        d.text(((cw - lw) / 2 - lbox[0], (bar - lh) / 2 - lbox[1]), label, font=lf, fill=T.TEXT_MUTED)
        card.paste(crop, (0, bar))
        mask = rounded_mask(card.size, 18)
        card.putalpha(mask)
        edge = Image.new("RGBA", card.size, (0, 0, 0, 0))
        ImageDraw.Draw(edge).rounded_rectangle((0, 0, card.width - 1, card.height - 1), radius=18, outline=T.BORDER + (255,), width=2)
        card.alpha_composite(edge)

        def to_card(x, y):
            return ((x - cx0) * s, (y - cy0) * s + bar)

        ring = None
        if ui.get("ring"):
            rx0, ry0, rx1, ry1 = ui["ring"]
            a, b = to_card(rx0, ry0), to_card(rx1, ry1)
            ring = (a[0], a[1], b[0], b[1])
        clicks = [to_card(*p) for p in ui.get("clicks", [])]
        if not clicks and ring:
            clicks = [((ring[0] + ring[2]) / 2, ring[1] + (ring[3] - ring[1]) * 0.38)]  # the tip on the icon, the label left readable
        sh, off = shadow(card.size, 18, blur=18, alpha=190, spread=4)
        return {"card": card, "shadow": (sh, off), "ring": ring, "clicks": clicks}

    # --- one frame ------------------------------------------------------------------------
    def frame(self, t: float) -> Image.Image:
        im = self.bg.copy()
        self._draw_hero(im, t)
        beat = next((b for b in self.beats if b.start <= t < b.end), self.beats[-1])
        self._draw_hud(im, t)
        if getattr(beat, "inset", None):
            self._draw_inset(im, beat, t)
        self._draw_caption(im, beat, t)
        self._draw_progress(im, t)
        if beat.kind == "outro" and beat.spec.get("end_card"):
            self._draw_end_card(im, beat, t)
        return im

    def _hero_image(self, entry: HeroEntry, t: float) -> Image.Image:
        shot = self.ep["shots"][entry.shot]
        if "turntable" in shot:
            n = shot["turntable"]["frames"]
            p = clamp01((t - entry.start) / max(1e-6, entry.end - entry.start))
            src = self.image(entry.shot, min(n - 1, int(p * n)))
        else:
            src = self.image(entry.shot)
        p = clamp01((t - entry.start) / max(1e-6, entry.end - entry.start))
        z = lerp(entry.zoom[0], entry.zoom[1], ease_in_out_cubic(p))
        return self._ken_burns(src, z)

    def _ken_burns(self, src, z):
        hw = T.HERO[2] - T.HERO[0]
        size = T.HERO_RENDER / z
        fx, fy = self.focus[0] * T.HERO_RENDER, self.focus[1] * T.HERO_RENDER
        x0 = min(max(fx - size / 2, 0), T.HERO_RENDER - size)
        y0 = min(max(fy - size / 2, 0), T.HERO_RENDER - size)
        return src.resize((hw, hw), Image.BICUBIC, box=(x0, y0, x0 + size, y0 + size))

    def _draw_hero(self, im, t):
        i = max(0, max((k for k, e in enumerate(self.hero) if e.start <= t), default=0))
        cur = self.hero[i]
        frame = self._hero_image(cur, t)
        p = (t - cur.start) / cur.trans_dur if cur.trans_dur > 0 else 1.0
        if i > 0 and p < 1.0 and cur.transition != "cut":
            prev = self.hero[i - 1]
            before = self._hero_image(prev, t)
            hw = frame.width
            if cur.transition == "wipe":
                e = ease_in_out_cubic(p)
                edge = int(e * hw)
                mixed = before.copy()
                if edge > 0:
                    mixed.paste(frame.crop((0, 0, edge, hw)), (0, 0))
                frame = mixed.convert("RGBA")
                bar = Image.new("RGBA", (60, hw), (0, 0, 0, 0))
                bd = ImageDraw.Draw(bar)
                bd.rectangle((24, 0, 35, hw), fill=cur.color + (255,))
                bar = bar.filter(ImageFilter.GaussianBlur(10))
                ImageDraw.Draw(bar).rectangle((27, 0, 32, hw), fill=(255, 255, 255, 230))
                frame.alpha_composite(bar, (edge - 30, 0))
                frame = frame.convert("RGB")
            elif cur.transition == "zoom":
                e = ease_in_out_cubic(p)
                big = self._ken_burns(self.image(prev.shot) if "turntable" not in self.ep["shots"][prev.shot] else before, 1.0 + 0.25 * e)
                frame = Image.blend(big, frame, e)
            else:  # fade
                frame = Image.blend(before, frame, ease_in_out_cubic(p))
        hero = frame.convert("RGBA")
        hero.putalpha(self.hero_mask)
        im.alpha_composite(hero, (T.HERO[0], T.HERO[1]))
        im.alpha_composite(self.hero_border, (T.HERO[0], T.HERO[1]))

    def _draw_hud(self, im, t):
        """The app's strand count, in its own pill, top-left in the viewport: it counts up and down
        as the shots change."""
        i = max((k for k, e in enumerate(self.hero) if e.start <= t), default=0)
        cur = self.hero[i]

        def counts(entry):
            shot = self.ep["shots"][entry.shot]
            if shot.get("hud") is False:
                return None
            st = self.states[shot["state"]]
            strands = 0 if any(s.startswith("scatter.density=0") for s in shot.get("set", [])) else st["strands"]
            return strands, st["guides"]

        now = counts(cur)
        if now is None:
            return
        if i > 0 and counts(self.hero[i - 1]) is not None:
            before = counts(self.hero[i - 1])
            e = ease_out_cubic((t - cur.start) / 0.6)
            now = (lerp(before[0], now[0], e), lerp(before[1], now[1], e))
        text = f"{int(round(now[0])):,} strands"
        if round(now[1]) > 0:
            text += f"  ·  {int(round(now[1]))} guides"
        p = pill(text, T.font(28, 560), (28, 30, 35, 215), T.TEXT_DIM, pad_x=18, pad_y=9, outline=T.BORDER)
        im.alpha_composite(p, (T.HERO[0] + 26, T.HERO[1] + 26))

    def _anim(self, style, k):
        """(alpha, dy, scale) for an element k of the way through its entrance."""
        if style == "pop":
            return clamp01(k * 3), 0, max(0.01, ease_out_back(k))
        if style == "fade":
            return clamp01(k), 0, 1.0
        return clamp01(k * 1.6), (1 - ease_out_cubic(k)) * 34, 1.0  # rise

    def _beat_alpha(self, beat, t):
        if beat is self.beats[-1]:
            return 1.0
        return clamp01((beat.end - t) / 0.18)

    def _draw_caption(self, im, beat, t):
        local = t - beat.start
        out = self._beat_alpha(beat, t)
        for layer, x, y, at, style in beat.layers:
            k = (local - at) / 0.42
            if k <= 0:
                continue
            a, dy, s = self._anim(style, k)
            a *= out
            if a <= 0.01:
                continue
            el = layer
            if abs(s - 1.0) > 0.005:
                w, h = max(1, int(layer.width * s)), max(1, int(layer.height * s))
                el = layer.resize((w, h), Image.BICUBIC)
                x = x + (layer.width - w) / 2
                y = y + (layer.height - h) / 2
            im.alpha_composite(with_alpha(el, a), (int(x), int(y + dy)))

    def _cursor_times(self, beat):
        """When the cursor sets off, each move's and hold's length, and when it lands on each
        click (seconds from the beat's start)."""
        ui = beat.spec["ui"]
        move_start = ui.get("enter", 0.3) + 0.45
        seg = ui.get("move", 0.55)
        hold = 0.25
        n = len(beat.inset["clicks"])
        return move_start, seg, hold, [move_start + seg * (i + 1) + hold * i for i in range(n)]

    def events(self):
        """What the soundtrack follows: [(seconds, kind)] (whoosh, fade, click, pop, swish), and
        its sections [(start, end, intro | groove | end)]."""
        ev = []
        for prev, e in zip(self.hero, self.hero[1:]):
            if e.transition in ("wipe", "zoom"):
                ev.append((e.start, "whoosh"))
            elif e.transition == "fade":
                ev.append((e.start, "fade"))
        sections = []
        for b in self.beats:
            if b.kind == "step":
                ev.append((b.start + 0.02, "pop"))
            if getattr(b, "inset", None):
                ev.append((b.start + b.spec["ui"].get("enter", 0.3), "swish"))
                ev += [(b.start + a, "click") for a in self._cursor_times(b)[3]]
            if b.kind == "outro":
                ev.append((b.start + 0.07, "pop"))
            kind = "intro" if b.kind == "hook" else "groove"
            sections.append((b.start, b.end, kind))
            if b.kind == "outro" and b.spec.get("end_card"):
                cut = b.end - self._snap(b.spec["end_card"])
                sections[-1] = (b.start, cut, "groove")
                sections.append((cut, b.end, "end"))
        return sorted(ev), sections

    def _draw_inset(self, im, beat, t):
        ins = beat.inset
        ui = beat.spec["ui"]
        local = t - beat.start
        enter = ui.get("enter", 0.3)
        k = ease_out_cubic((local - enter) / 0.45)
        if k <= 0:
            return
        card = ins["card"]
        out = self._beat_alpha(beat, t)
        x = int(lerp(-card.width - 40, T.INSET_AT[0], k))
        y = T.INSET_AT[1] - card.height
        sh, off = ins["shadow"]
        im.alpha_composite(with_alpha(sh, out * k), (x - off, y - off))
        layer = card.copy()
        d = ImageDraw.Draw(layer)
        # The cursor's path: in from the card's right edge, to each click in turn.
        clicks = ins["clicks"]
        move_start, seg, hold, arrive = self._cursor_times(beat)
        start = (card.width + 30, card.height * 0.75)
        clicked_at = [(c, local - a) for c, a in zip(clicks, arrive) if local >= a]
        pos = clicks[-1] if clicks and local >= arrive[-1] else start
        for i, c in enumerate(clicks):
            if local < arrive[i]:
                frm = clicks[i - 1] if i else start
                leave = arrive[i - 1] + hold if i else move_start
                e = ease_in_out_cubic((local - leave) / seg)
                pos = (lerp(frm[0], c[0], e), lerp(frm[1], c[1], e) - math.sin(e * math.pi) * 24)
                break
        # The ring round the target once the last click lands, pulsing.
        last_done = bool(clicks) and len(clicked_at) == len(clicks)
        if ins["ring"] and last_done:
            since = clicked_at[-1][1]
            pulse = 0.5 + 0.5 * math.sin(since * 7.0)
            r = ins["ring"]
            grow = 3 + 3 * pulse
            d.rounded_rectangle((r[0] - grow, r[1] - grow, r[2] + grow, r[3] + grow), radius=12,
                                outline=beat.color + (255,), width=4)
        for c, since in clicked_at:
            if since > 0.5:
                continue
            rr = 10 + 70 * ease_out_cubic(since / 0.5)
            a = int(255 * (1 - since / 0.5))
            d.ellipse((c[0] - rr, c[1] - rr, c[0] + rr, c[1] + rr), outline=beat.color + (a,), width=5)
        im.alpha_composite(with_alpha(layer, out), (x, y))
        if local >= move_start - 0.3:
            press = any(since < 0.12 for _, since in clicked_at)
            cur = self.cursor if not press else self.cursor.resize((int(self.cursor.width * 0.88), int(self.cursor.height * 0.88)))
            im.alpha_composite(with_alpha(cur, out), (int(x + pos[0] - 4), int(y + pos[1] - 4)))

    def _draw_progress(self, im, t):
        steps = [b for b in self.beats if b.kind == "step"]
        if not steps:
            return
        d = ImageDraw.Draw(im)
        x0, x1 = T.MARGIN, T.W - T.MARGIN
        gap = 12
        w = (x1 - x0 - gap * (len(steps) - 1)) / len(steps)
        y = T.PROGRESS_Y
        for i, b in enumerate(steps):
            sx = x0 + i * (w + gap)
            d.rounded_rectangle((sx, y, sx + w, y + 12), radius=6, fill=T.PANEL)
            k = clamp01((t - b.start) / (b.end - b.start))
            if k > 0:
                d.rounded_rectangle((sx, y, sx + max(12, w * k), y + 12), radius=6, fill=b.color)
        label = text_layer(f"STEP {sum(1 for b in steps if b.start <= t) or 0} / {len(steps)}"
                           if any(b.start <= t for b in steps) else "LET'S GO", T.font(24, 700), T.TEXT_MUTED)
        im.alpha_composite(label, (x0 - 4, y + 26))

    def _draw_end_card(self, im, beat, t):
        dur = self._snap(beat.spec["end_card"])
        k = ease_out_cubic((t - (beat.end - dur)) / 0.5)
        if k <= 0:
            return
        scrim = Image.new("RGBA", (T.W, T.H), T.BG + (int(235 * k),))
        im.alpha_composite(scrim)
        if not hasattr(self, "_lockup"):
            lk = Image.open(T.LOGO_LOCKUP).convert("RGBA")
            w = 700
            self._lockup = lk.resize((w, int(lk.height * w / lk.width)), Image.LANCZOS)
            self._end_lines = [text_layer(beat.spec.get("end_line", "Free for everyone"), T.font(44, 650), T.TEXT_DIM),
                               pill(T.SITE, T.font(40, 760), T.ACCENT, T.TEXT, pad_x=30, pad_y=14)]
        lk = self._lockup
        y = T.H // 2 - 220 + int((1 - k) * 30)
        im.alpha_composite(with_alpha(lk, k), ((T.W - lk.width) // 2, y))
        y += lk.height + 40
        for el in self._end_lines:
            im.alpha_composite(with_alpha(el, k), ((T.W - el.width) // 2, y))
            y += el.height + 28


def encode(short: Short, out: Path, music: Path | None = None, log=print):
    n = int(round(short.duration * T.FPS))
    cmd = ["ffmpeg", "-y", "-loglevel", "error", "-f", "rawvideo", "-pix_fmt", "rgb24", "-s", f"{T.W}x{T.H}",
           "-r", str(T.FPS), "-i", "-"]
    if music:
        cmd += ["-i", str(music), "-shortest", "-c:a", "aac", "-b:a", "192k",
                "-af", f"afade=t=out:st={max(0, short.duration - 1.0):.2f}:d=1"]
    cmd += ["-c:v", "libx264", "-preset", "slow", "-crf", "17", "-pix_fmt", "yuv420p", "-movflags", "+faststart", str(out)]
    proc = subprocess.Popen(cmd, stdin=subprocess.PIPE)
    try:
        for i in range(n):
            proc.stdin.write(short.frame(i / T.FPS).convert("RGB").tobytes())
            if (i + 1) % (T.FPS * 5) == 0:
                log(f"  encoded {(i + 1) / T.FPS:.0f}s / {short.duration:.1f}s")
    finally:
        proc.stdin.close()
        proc.wait()
    if proc.returncode != 0:
        raise RuntimeError("ffmpeg failed")


def contact_sheet(short: Short, out: Path, every: float = 1.0, cols: int = 6, scale: float = 0.25):
    times = [i * every for i in range(int(short.duration / every) + 1)]
    w, h = int(T.W * scale), int(T.H * scale)
    rows = (len(times) + cols - 1) // cols
    sheet = Image.new("RGB", (cols * w, rows * h), (0, 0, 0))
    for i, t in enumerate(times):
        f = short.frame(min(t, short.duration - 1e-3)).convert("RGB").resize((w, h), Image.LANCZOS)
        ImageDraw.Draw(f).text((6, 4), f"{t:.1f}s", fill=(255, 255, 0))
        sheet.paste(f, ((i % cols) * w, (i // cols) * h))
    sheet.save(out)
