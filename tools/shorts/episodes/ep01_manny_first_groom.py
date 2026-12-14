# SPDX-License-Identifier: Apache-2.0
"""Short #01: a first groom on Manny: start from the sample, mask the scalp, place guides, clump."""
import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
from shorts.guides import mirror_x, shell_guide  # noqa: E402

# Manny's head (scene units, cm): its middle and the shell guides ride over (comb_guides answers
# center [0, 4.1, -0.8], radius 8.8).
C = [0.0, 4.1, -0.8]
BACK, DOWN = [0, 0, -1], [0, -1, 0]
_middle = [
    shell_guide(C, [0, 9.56, 7.22], BACK, 105, 2.6, 5),       # front hairline, swept back
    shell_guide(C, [0, 12.8, 0.3], BACK, 70, 2.4, 6),         # top
    shell_guide(C, [0, 11.1, -6.6], [0, -0.5, -1], 35, 1.8, 6),  # crown
    shell_guide(C, [0, 1.0, -9.3], DOWN, 10, 1.2, 4, 6),       # back
]
_sides = [
    shell_guide(C, [3.6, 9.3, 6.4], [0.35, 0, -1], 100, 2.5, 6),
    shell_guide(C, [5.2, 7.7, 5.5], [0.4, -0.3, -1], 75, 2.2, 6),   # temple
    shell_guide(C, [7.9, 5.6, -0.8], [0.2, -1, -0.5], 35, 1.8, 5),  # over the ear
    shell_guide(C, [5.6, 2.5, -7.4], [0.2, -1, -0.6], 20, 1.4, 4, 7),
]
GUIDES = _middle + [g for s in _sides for g in (s, mirror_x(s))]

EPISODE = {
    "id": "01",
    "slug": "ep01-manny-first-groom",
    "title": "Your first groom",
    # The viewport camera every shot shares unless it says otherwise (fixed, so the head never
    # jumps between shots): the app's --orbit yaw pitch, --look-at, --distance.
    "camera": {"orbit": (22, 6), "look_at": (0, -2.0, -0.5), "distance": 60},
    "display": {"guides": 0},
    "focus": (0.5, 0.42),
    # The soundtrack: a song of shorts/songs.py, played by shorts/music.py; beat lengths snap to
    # its tempo so cuts land on the beat. False: silent.
    "music": {"song": "chip"},  # where Ken Burns zooms toward, in the render (0-1)

    # The groom, step by step, with the agent tools (groomlab-cli mcp); each state is saved.
    "states": [
        {"name": "fuzz", "calls": [("new_groom", {"name": "manny", "mesh": "manny"})]},
        {"name": "masked", "calls": [
            ("scalp_from_landmarks", {}),
            # A stroke along the forehead brings the hairline down a little.
            ("paint_map", {"for": "scatter.density", "from": "right_temple", "to": "left_temple", "radius": 2.0}),
        ]},
        {"name": "guided", "calls": [("add_guides", {"guides": [{"points": g} for g in GUIDES]})]},
        {"name": "clumped", "calls": [("add_node", {"type": "Clump", "after": "length",
                                                    "params": {"count": 140, "strength": 0.9}})]},
    ],

    # Pictures: viewport renders (hero) and app windows (ui) of the states.
    "shots": {
        "bald": {"state": "fuzz", "set": ["scatter.density=0"]},
        "fuzz": {"state": "fuzz"},
        "mask": {"state": "masked", "set": ["scatter.density=0"], "display": {"scalpMap": "scalpRegion"}, "hud": False},
        "masked": {"state": "masked"},
        "guides": {"state": "guided", "display": {"guides": 1}},
        "guided": {"state": "guided"},
        "guided_close": {"state": "guided", "orbit": (60, 10), "look_at": (0, 5, -2), "distance": 42},
        "clumped_close": {"state": "clumped", "orbit": (60, 10), "look_at": (0, 5, -2), "distance": 42},
        "turn": {"state": "clumped", "turntable": {"frames": 48, "yaw": (-25, 95)}},
        "ui_paint": {"state": "masked", "ui": {"args": ["--ui-paint-param", "scatter.density"]}},
        "ui_place": {"state": "guided", "ui": {"args": ["--tool", "brush", "--brush", "mode=place"]}},
        "ui_clump": {"state": "clumped", "ui": {"args": ["--ui-graph", "--ui-node", "clump"]}},
    },

    # The timeline. ui crops/rings/clicks are pixels of the 1920x1080 app window.
    "beats": [
        {"kind": "hook", "dur": 2.0, "shot": "bald", "lines": ["Give Manny hair", "in 4 steps"]},
        {"kind": "step", "dur": 3.2, "title": "Start from Manny", "note": "A whole head: hair everywhere. Bold.",
         "where": ["GroomLab", "Start From", "Manny"], "shots": [{"shot": "fuzz", "transition": "wipe"}]},
        {"kind": "step", "dur": 4.0, "title": "Mask the scalp", "note": "Paint Density: white grows, black is bald",
         "where": ["Paint", "New Map", "Density"],
         "shots": ["mask", {"shot": "masked", "at": 2.0, "transition": "wipe"}],
         "ui": {"shot": "ui_paint", "crop": (12, 516, 298, 748), "ring": (18, 520, 292, 550), "label": "Paint"}},
        {"kind": "step", "dur": 4.4, "title": "Place a few guides", "note": "Click the scalp, shape them. Hair follows.",
         "where": ["Tools", "Place"],
         "shots": ["guides", {"shot": "guided", "at": 2.6, "transition": "fade"}],
         "ui": {"shot": "ui_place", "crop": (10, 100, 310, 232), "ring": (15, 112, 71, 170), "label": "Groom Tools"}},
        {"kind": "step", "dur": 4.2, "title": "Add a Clump node", "note": "Strands team up into chunky locks.",
         "where": ["Graph", "Add Node", "Clump"],
         "shots": [{"shot": "guided_close", "transition": "zoom"}, {"shot": "clumped_close", "at": 1.5, "transition": "wipe"}],
         "ui": {"shot": "ui_clump", "crop": (316, 708, 760, 918), "ring": (336, 822, 522, 900),
                "clicks": [(378, 731), (429, 861)], "label": "Graph Editor"}},
        {"kind": "outro", "dur": 5.0, "shots": [{"shot": "turn", "transition": "fade"}], "title": "Done.",
         "chips": ["1 mask", "12 guides", "1 Clump"], "end_card": 1.4},
    ],
    "cover_at": 19.6,
}
