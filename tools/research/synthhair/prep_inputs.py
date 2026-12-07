# SPDX-License-Identifier: Apache-2.0
"""SynthHair benchmark inputs (docs/research/synthhair.md): the test split's RGBA portraits over a mid
gray (as research_synthhair shows them to the Gabor filters), as RGB PNGs for SynthHair's own
inference_folder.py to read. Only samples whose image, growth direction and scalp matte were all
unpacked.

    python prep_inputs.py <dataset root> <out dir> [--limit N]
"""

import json
import os
import sys

from PIL import Image


def main():
    root, out = sys.argv[1], sys.argv[2]
    limit = int(sys.argv[sys.argv.index("--limit") + 1]) if "--limit" in sys.argv else 0
    test = set(json.load(open(os.path.join(root, "split_test.json"))))
    os.makedirs(out, exist_ok=True)
    made = 0
    for name in sorted(os.listdir(os.path.join(root, "hair_growing_direction"))):
        stem, ext = os.path.splitext(name)
        if ext != ".png" or int(stem) not in test:
            continue
        if not all(os.path.exists(os.path.join(root, d, name)) for d in ("image", "scalp_hair_matte")):
            continue
        try:
            rgba = Image.open(os.path.join(root, "image", name)).convert("RGBA")
        except OSError:  # (the last file of a partly unpacked part)
            continue
        gray = Image.new("RGBA", rgba.size, (128, 128, 128, 255))
        Image.alpha_composite(gray, rgba).convert("RGB").save(os.path.join(out, name))
        made += 1
        if limit and made >= limit:
            break
    print(made, "inputs in", out)


if __name__ == "__main__":
    main()
