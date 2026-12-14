# SPDX-License-Identifier: Apache-2.0
"""Makes a GroomLab short (a 15-30 s vertical tutorial video) from an episode file.

    python tools/shorts/make_short.py 01            # episodes/ep01_*.py -> build/shorts/<slug>/<slug>.mp4
    python tools/shorts/make_short.py 01 --sheet    # a contact sheet (one frame a second) instead
    python tools/shorts/make_short.py 01 --still 7.5

The soundtrack is synthesized (shorts/music.py: original, free to use) and timed to the cuts.
Needs the app and groomlab-cli (the ninja-app preset's build; found in this checkout or the main
one, else --app/--cli or GROOMLAB_APP/GROOMLAB_CLI) and ffmpeg on PATH. See README.md.
"""
from __future__ import annotations

import argparse
import importlib.util
import sys
import time
from pathlib import Path

HERE = Path(__file__).resolve().parent
sys.path.insert(0, str(HERE))

from shorts import compose, music, render, theme  # noqa: E402


def load_episode(name: str) -> dict:
    p = Path(name)
    if not p.exists():
        matches = sorted((HERE / "episodes").glob(f"ep{name}*.py")) or sorted((HERE / "episodes").glob(f"*{name}*.py"))
        if not matches:
            raise SystemExit(f"No episode matches {name!r} in {HERE / 'episodes'}")
        p = matches[0]
    spec = importlib.util.spec_from_file_location(p.stem, p)
    mod = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(mod)
    return mod.EPISODE


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("episode", help="an episode number (01), name or .py file")
    ap.add_argument("--app", help="GroomLab.exe (default: the ninja-app build)")
    ap.add_argument("--cli", help="groomlab-cli.exe (default: the ninja-app build)")
    ap.add_argument("--jobs", type=int, default=4, help="renders at once (default 4)")
    ap.add_argument("--out", help="the video (default build/shorts/<slug>/<slug>.mp4)")
    ap.add_argument("--music", help="an audio file instead of the generated soundtrack (cut to length, faded out)")
    ap.add_argument("--no-music", action="store_true", help="a silent video")
    ap.add_argument("--song", help="a song of shorts/songs.py instead of the episode's (the file is named after it)")
    ap.add_argument("--sheet", action="store_true", help="write a contact sheet instead of the video")
    ap.add_argument("--still", type=float, help="write the frame at this time (s) instead of the video")
    args = ap.parse_args()

    ep = load_episode(args.episode)
    if args.song:
        ep["music"] = dict(ep.get("music") or {}, song=args.song)
    work = theme.REPO / "build" / "shorts" / ep["slug"]
    work.mkdir(parents=True, exist_ok=True)
    t0 = time.time()
    states = render.build_states(ep, work, render.find_cli(args.cli))
    render.render_shots(ep, states, work, render.find_app(args.app), workers=args.jobs)
    short = compose.Short(ep, work, states)
    print(f"timeline: {short.duration:.1f}s, {len(short.beats)} beats")
    if args.sheet:
        out = work / "sheet.png"
        compose.contact_sheet(short, out)
    elif args.still is not None:
        out = work / f"still_{args.still:.2f}.png"
        short.frame(args.still).convert("RGB").save(out)
    else:
        tag = f"_{args.song}" if args.song else ""
        out = Path(args.out) if args.out else work / f"{ep['slug']}{tag}.mp4"
        audio = None
        if args.music:
            audio = Path(args.music)
        elif not args.no_music and ep.get("music") is not False:
            events, sections = short.events()
            cfg = ep.get("music") or {}
            audio = music.soundtrack({"duration": short.duration, "sections": sections, "events": events},
                                     work / f"soundtrack{tag}.wav", song=cfg.get("song", "chip"), seed=cfg.get("seed", 5))
            print(f"soundtrack: {audio}")
        compose.encode(short, out, audio)
        cover_t = ep.get("cover_at", short.duration - 2.0)
        short.frame(cover_t).convert("RGB").save(work / "cover.png")
    print(f"wrote {out} ({time.time() - t0:.0f}s)")


if __name__ == "__main__":
    main()
