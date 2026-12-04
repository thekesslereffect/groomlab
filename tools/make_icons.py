# SPDX-License-Identifier: Apache-2.0
"""Writes GroomLab's icons (hosts/maya/icons/groomLab_*.svg): python tools/make_icons.py

The 20 tool designs are authored SVGs in hosts/maya/icons, synced to the app.
The remaining icons are generated here. Colors are placeholders the theme replaces when an
icon loads (groomlab.ui.widgets.icon):
  #3D7EFF main   the tool group's color      #1F4FB3 shade   a darker main
  #A8C7FF tint   a lighter main              #F2F2F5 ink     hair and neutral parts
  #FFFFFF shine  highlights                  #FF4D50 #FFC53E #2F7BF7 #2ECC90: palette red, yellow, blue, emerald
"""
import os
import shutil

OUT = os.path.join(os.path.dirname(os.path.abspath(__file__)), os.pardir, "hosts", "maya", "icons")
M, S, T, K, W = "#3D7EFF", "#1F4FB3", "#A8C7FF", "#F2F2F5", "#FFFFFF"
RED, YEL, BLU, EME = "#FF4D50", "#FFC53E", "#2F7BF7", "#2ECC90"


def line(d, color=K, w=2.6, extra=""):
    return '<path d="%s" stroke="%s" stroke-width="%s"%s/>' % (d, color, w, extra)


def fill(d, color=M, extra=""):
    return '<path d="%s" fill="%s"%s/>' % (d, color, extra)


ICONS = {
    "paint": [
        fill("M24.5 2.5 L29.5 7.5 L18 19 L13 14 Z", M),
        fill("M13 14 L18 19 L15.8 21.2 L10.8 16.2 Z", T),
        fill("M10.8 16.2 L15.8 21.2 C14.5 26.5 9 28.5 3.5 28.5 C3.5 23 5.5 17.5 10.8 16.2 Z", S),
        fill("M25 19 C25 19 29 23.5 29 25.8 A4 4 0 0 1 21 25.8 C21 23.5 25 19 25 19 Z", M),
        '<circle cx="23.6" cy="25.2" r="1.1" fill="%s" opacity=".6"/>' % W,
    ],
    "clump": [
        line("M5 30 C7 21 13 16 16 6", K, 2.4),
        line("M16 30 V6", K, 2.4),
        line("M27 30 C25 21 19 16 16 6", K, 2.4),
        '<rect x="9.5" y="13" width="13" height="6" rx="3" fill="%s"/>' % M,
        '<rect x="11.5" y="14.3" width="5" height="1.6" rx=".8" fill="%s" opacity=".6"/>' % W,
    ],
    "graph": [
        line("M13 11 C17 11 16 8 19 8", K, 2.2),
        line("M13 11 C17 11 16 22 19 22", K, 2.2),
        '<rect x="2.5" y="7" width="11" height="8" rx="3.2" fill="%s"/>' % EME,
        '<rect x="18.5" y="4" width="11" height="8" rx="3.2" fill="%s"/>' % BLU,
        '<rect x="18.5" y="18" width="11" height="8" rx="3.2" fill="%s"/>' % YEL,
    ],
    "palette": [
        '<rect x="3" y="3" width="12" height="12" rx="4" fill="%s"/>' % BLU,
        '<rect x="17" y="3" width="12" height="12" rx="4" fill="%s"/>' % YEL,
        '<rect x="3" y="17" width="12" height="12" rx="4" fill="%s"/>' % EME,
        '<rect x="17" y="17" width="12" height="12" rx="4" fill="%s"/>' % RED,
        '<circle cx="6.5" cy="6.5" r="1.4" fill="%s" opacity=".6"/>' % W,
    ],
    "layers": [
        fill("M16 20 L29 13.5 L16 7 L3 13.5 Z", S),
        fill("M16 16 L29 9.5 L16 3 L3 9.5 Z", M),
        line("M3 18.5 L16 25 L29 18.5", T, 2.6),
        line("M3 23 L16 29.5 L29 23", T, 2.6, ' opacity=".6"'),
    ],
}

# The Graph Editor bar's node buttons (node_catalog.h quickNodeTypes): mono line glyphs as the app's
# ui_*.svg (24 x 24, white, tinted when drawn: each in its node's category color), written to
# hosts/app/icons/ui_node_<Type>.svg, which every host reads (Maya: the app's icons; Blender: their
# PNGs, tools/make_blender_icons.py). Absolute path commands only (make_blender_icons' subset).
NODE_HEAD = ('<svg xmlns="http://www.w3.org/2000/svg" width="24" height="24" viewBox="0 0 24 24" fill="none" '
             'stroke="#FFFFFF" stroke-width="2.2" stroke-linecap="round" stroke-linejoin="round">')


def dot(x, y, r=1.7):
    return '<circle cx="%s" cy="%s" r="%s" fill="#FFFFFF" stroke="none"/>' % (x, y, r)


NODE_GLYPHS = {
    # Roots spread over the scalp.
    "Scatter": ['<path d="M3 20.5 Q12 15 21 20.5"/>', dot(6, 14), dot(11.5, 10.5), dot(17, 13.5), dot(8, 6.5),
                dot(15, 5.5), dot(19.5, 8.5)],
    # Two guides (their tips dotted), strands grown between them.
    "Interpolate": ['<path d="M5 21 C5 15 6.5 10 5.5 5"/>', '<path d="M19 21 C19 15 17.5 10 18.5 5"/>',
                    dot(5.5, 3.6, 1.8), dot(18.5, 3.6, 1.8),
                    '<path d="M10 21 C10 16 11 12 10.5 7" stroke-width="1.5"/>',
                    '<path d="M14 21 C14 16 13 12 13.5 7" stroke-width="1.5"/>'],
    # Strands gathered to one tip.
    "Clump": ['<path d="M4.5 21 C5.5 14 10 9 12 3"/>', '<path d="M12 21 L12 3"/>', '<path d="M19.5 21 C18.5 14 14 9 12 3"/>'],
    # Strands jittered.
    "Noise": ['<path d="M8 21 L6 17 L9 13.5 L6 10 L9 6.5 L7 3"/>', '<path d="M16 21 L18 17 L15 13.5 L18 10 L15 6.5 L17 3"/>'],
    # A strand coiled.
    "Curl": ['<path d="M12 21.5 C12 19 7 19 7 16.5 C7 14 17 14 17 11.5 C17 9 7 9 7 6.5 C7 4 12 4 12 2.5"/>'],
    # A strand's length, arrows at its ends.
    "Length": ['<path d="M12 4 L12 20"/>', '<path d="M8.5 7.5 L12 4 L15.5 7.5"/>', '<path d="M8.5 16.5 L12 20 L15.5 16.5"/>'],
    # A strand's width, thick at the root, arrows across it.
    "Width": ['<path d="M9.5 21 C9.5 14 11 8 12 3 C13 8 14.5 14 14.5 21 Z"/>', '<path d="M2.5 14 L6 14"/>',
              '<path d="M4 12 L2 14 L4 16"/>', '<path d="M21.5 14 L18 14"/>', '<path d="M20 12 L22 14 L20 16"/>'],
    # A drop of pigment.
    "HairColor": ['<path d="M12 3 C12 3 5.5 10.5 5.5 14.5 A6.5 6.5 0 0 0 18.5 14.5 C18.5 10.5 12 3 12 3 Z"/>',
                  '<path d="M9 15 A3 3 0 0 0 11.5 18" stroke-width="1.6"/>'],
    # A painted map: a stroke on a square.
    "Map": ['<rect x="3.5" y="3.5" width="17" height="17" rx="3.5"/>', '<path d="M7.5 16 C9.5 10 13 15 16.5 8"/>'],
    # f(x): a per-strand expression.
    "Expression": ['<path d="M14 4 C11.5 4 11 5.5 10.5 8.5 L9 17 C8.5 19.5 8 20 5.5 20"/>', '<path d="M7 10 L13 10"/>',
                   '<path d="M14.5 12.5 L19.5 19 M19.5 12.5 L14.5 19"/>'],
}

HEAD = ('<svg xmlns="http://www.w3.org/2000/svg" width="32" height="32" viewBox="0 0 32 32" fill="none" '
        'stroke-linecap="round" stroke-linejoin="round">')
# These SVGs are authored directly in hosts/maya/icons. Keep their outlined artwork intact.
DESIGNED_ICONS = (
    "place", "draw", "part", "flow", "comb", "slide", "smooth", "lift", "twist", "attract",
    "shape", "cut", "length", "lengths", "erase", "select", "freeze", "invert", "unfreeze", "clone", "roots",
)


def main():
    for name, parts in ICONS.items():
        with open(os.path.join(OUT, "groomLab_%s.svg" % name), "w", newline="\n") as f:
            f.write(HEAD + "".join(parts) + "</svg>\n")
    app = os.path.join(OUT, "..", "..", "app", "icons")
    for name in DESIGNED_ICONS:
        file = "groomLab_%s.svg" % name
        shutil.copyfile(os.path.join(OUT, file), os.path.join(app, file))
    for name, parts in NODE_GLYPHS.items():
        with open(os.path.join(app, "ui_node_%s.svg" % name), "w", newline="\n") as f:
            f.write(NODE_HEAD + "".join(parts) + "</svg>\n")
    print(len(ICONS), "generated icons;", len(DESIGNED_ICONS), "authored icons synced to app;", len(NODE_GLYPHS), "node glyphs")


if __name__ == "__main__":
    main()
