# SPDX-License-Identifier: Apache-2.0
"""The shorts' one look: canvas, colors, type and layout, shared by every episode.

Colors are the app's Playful theme (engine/assets/themes/playful.json), type is the app's Inter
(hosts/app/fonts), the logo is the press kit's (web/public/press). Change the look here, never in
an episode, so the series stays consistent.
"""
from __future__ import annotations

from functools import lru_cache
from pathlib import Path

from PIL import ImageFont

REPO = Path(__file__).resolve().parents[3]

# Canvas: vertical 9:16 at 30 fps (YouTube Shorts, TikTok, Reels).
W, H = 1080, 1920
FPS = 30

# Playful theme.
BG = (22, 23, 26)
BG_DOT = (40, 42, 48)
PANEL = (38, 40, 45)
CARD = (44, 46, 52)
BORDER = (58, 61, 69)
TEXT = (245, 245, 247)
TEXT_DIM = (190, 195, 203)
TEXT_MUTED = (155, 161, 171)
ACCENT = (47, 123, 246)
ACCENT_SOFT = (35, 58, 99)
ACCENT_INK = (158, 194, 255)
RED = (255, 77, 79)
YELLOW = (255, 197, 61)
BLUE = (47, 123, 246)
EMERALD = (46, 204, 143)
PURPLE = (163, 107, 255)
# Step badges cycle through these, in order (the logo's red, yellow, blue first).
STEP_COLORS = [RED, YELLOW, BLUE, EMERALD, PURPLE]
# What reads on top of each step color.
INK_ON = {RED: TEXT, YELLOW: (28, 29, 33), BLUE: TEXT, EMERALD: (16, 40, 30), PURPLE: TEXT}

SITE = "getgroomlab.com"
SERIES = "GROOMLAB SHORTS"

# Layout (pixels on the 1080x1920 canvas). Platform overlays cover roughly the bottom 220 px and a
# column of buttons on the right from y 900 to 1600: text stays left of x 900 there.
MARGIN = 60
HEADER_Y = 104                       # series row; the title sits under it
TITLE_Y = 182
HERO = (40, 318, 1040, 1318)          # the viewport card: x0, y0, x1, y1 (square)
HERO_RADIUS = 44
HERO_RENDER = 1200                    # renders are this square, a little over the card for Ken Burns
INSET_MAX = (520, 300)                # the UI card's largest size
INSET_AT = (64, 1290)                 # its bottom-left corner (it floats over the hero's lower left)
CAPTION_Y = 1362
PROGRESS_Y = 1664

FONT_UI = REPO / "hosts" / "app" / "fonts" / "Inter[opsz,wght].ttf"
FONT_MONO = REPO / "hosts" / "app" / "fonts" / "JetBrainsMono[wght].ttf"
LOGO_MARK = REPO / "web" / "public" / "press" / "groomlab-mark-color-512.png"
LOGO_LOCKUP = REPO / "web" / "public" / "press" / "groomlab-lockup-color-on-dark-2048.png"


@lru_cache(maxsize=64)
def font(size: int, weight: int = 400, mono: bool = False) -> ImageFont.FreeTypeFont:
    path = FONT_MONO if mono else FONT_UI
    f = ImageFont.truetype(str(path), size)
    try:
        axes = f.get_variation_axes()
        values = []
        for a in axes:
            name = a["name"].decode() if isinstance(a["name"], bytes) else a["name"]
            if name.lower().startswith("weight"):
                values.append(weight)
            elif name.lower().startswith("optical"):
                values.append(max(a["minimum"], min(a["maximum"], size)))
            else:
                values.append(a["default"])
        f.set_variation_by_axes(values)
    except (OSError, AttributeError):
        pass  # a static font: its own weight
    return f
