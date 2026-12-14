# SPDX-License-Identifier: Apache-2.0
"""Builds an episode's groom states and renders its shots with the real GroomLab.

States: the episode's agent-tool calls run in order through `groomlab-cli mcp`; after each state
the groom is saved as states/<name>.groom (cumulative: a state starts where the last one ended).
Shots: the app's own scripted screenshots (`GroomLab file.groom --screenshot` for the viewport,
`--ui-screenshot` for the whole window with its panels). Everything is cached by its inputs, so
tweaking the layout or one shot re-renders only what changed.
"""
from __future__ import annotations

import concurrent.futures as futures
import hashlib
import json
import os
import subprocess
from pathlib import Path

from . import theme
from .mcp import GroomlabMcp


def _repo_roots():
    """This checkout, then the main checkout when this is a git worktree."""
    roots = [theme.REPO]
    try:
        common = subprocess.run(["git", "rev-parse", "--git-common-dir"], cwd=theme.REPO, capture_output=True,
                                text=True, check=True).stdout.strip()
        main = (theme.REPO / common).resolve().parent
        if main != theme.REPO:
            roots.append(main)
    except (OSError, subprocess.CalledProcessError):
        pass
    return roots


def find_tool(env: str, rel: str, given: str | None) -> Path:
    if given:
        return Path(given)
    if os.environ.get(env):
        return Path(os.environ[env])
    for root in _repo_roots():
        p = root / rel
        if p.exists():
            return p
    raise SystemExit(f"Cannot find {rel}: build the ninja-app preset, or pass the path (or set {env}).")


def find_app(given=None) -> Path:
    return find_tool("GROOMLAB_APP", "build/ninja-app/hosts/app/RelWithDebInfo/GroomLab.exe", given)


def find_cli(given=None) -> Path:
    return find_tool("GROOMLAB_CLI", "build/ninja-app/engine/cli/RelWithDebInfo/groomlab-cli.exe", given)


def _digest(obj) -> str:
    return hashlib.sha1(json.dumps(obj, sort_keys=True, default=str).encode()).hexdigest()[:16]


def _file_digest(path: Path) -> str:
    return hashlib.sha1(path.read_bytes()).hexdigest()[:16]


def _strip_node_positions(path: Path):
    """The Graph Editor lays out a graph whose nodes carry no positions in chain order: the
    episode's added nodes then sit in line instead of where add_node dropped them."""
    data = json.loads(path.read_text(encoding="utf-8"))
    for n in data.get("graph", {}).get("nodes", []):
        n.pop("ui", None)
    path.write_text(json.dumps(data), encoding="utf-8")


def build_states(episode: dict, work: Path, cli: Path, log=print) -> dict:
    """Runs the states' calls; answers {state: {"groom": path, "strands": n, "guides": n}}."""
    states_dir = work / "states"
    states_dir.mkdir(parents=True, exist_ok=True)
    stamp = states_dir / "states.json"
    key = _digest({"states": episode["states"], "cli": str(cli), "cli_time": cli.stat().st_mtime})
    if stamp.exists():
        cached = json.loads(stamp.read_text())
        if cached.get("key") == key and all(Path(s["groom"]).exists() for s in cached["states"].values()):
            log("states: cached")
            return cached["states"]
    out = {}
    with GroomlabMcp(cli, states_dir) as mcp:
        for state in episode["states"]:
            for tool, args in state["calls"]:
                mcp.call(tool, **args)
            path = states_dir / f"{state['name']}.groom"
            mcp.call("save_groom", path=path.name)
            if state.get("auto_layout", True):
                _strip_node_positions(path)
            summary = mcp.call_json("evaluate")
            s = summary.get("summary", summary) if isinstance(summary, dict) else {}
            out[state["name"]] = {"groom": str(path), "strands": s.get("strands", 0), "guides": s.get("guides", 0)}
            log(f"state {state['name']}: {out[state['name']]['strands']} strands, {out[state['name']]['guides']} guides")
    stamp.write_text(json.dumps({"key": key, "states": out}, indent=1))
    return out


def shot_jobs(episode: dict, states: dict, work: Path, app: Path) -> list[tuple[Path, list[str], str]]:
    """Every image to render: (output png, the app's command line, its screenshot flag)."""
    cam = episode.get("camera", {})
    display_defaults = episode.get("display", {})
    jobs = []
    for name, shot in episode["shots"].items():
        groom = states[shot["state"]]["groom"]
        if "ui" in shot:
            ui = shot["ui"]
            args = [str(app), groom, "--size", ui.get("size", "1920x1080")] + list(ui.get("args", []))
            for s in shot.get("set", []):
                args += ["--set", s]
            jobs.append((work / "shots" / f"{name}.png", args, "--ui-screenshot"))
            continue
        size = shot.get("size", theme.HERO_RENDER)
        base = [str(app), groom, "--size", f"{size}x{size}"]
        display = dict(display_defaults, **shot.get("display", {}))
        for k, v in display.items():
            base += ["--display", f"{k}={v}"]
        for s in shot.get("set", []):
            base += ["--set", s]
        look_at = shot.get("look_at", cam.get("look_at"))
        distance = shot.get("distance", cam.get("distance"))
        if look_at is not None:
            base += ["--look-at", ",".join(str(v) for v in look_at)]
        if distance is not None:
            base += ["--distance", str(distance)]
        base += list(shot.get("args", episode.get("render_args", [])))
        orbit = shot.get("orbit", cam.get("orbit", (0, 0)))
        if "turntable" in shot:
            tt = shot["turntable"]
            n = tt["frames"]
            y0, y1 = tt.get("yaw", (orbit[0], orbit[0] + 360))
            for i in range(n):
                yaw = y0 + (y1 - y0) * i / max(1, n - (0 if tt.get("open", True) else 1))
                jobs.append((work / "shots" / name / f"{i:03d}.png",
                             base + ["--orbit", f"{yaw:.3f}", str(orbit[1])], "--screenshot"))
        else:
            jobs.append((work / "shots" / f"{name}.png", base + ["--orbit", str(orbit[0]), str(orbit[1])], "--screenshot"))
    return jobs


def render_shots(episode: dict, states: dict, work: Path, app: Path, workers: int = 4, log=print):
    jobs = shot_jobs(episode, states, work, app)
    todo = []
    for out, args, flag in jobs:
        groom = Path(args[1])
        key = _digest({"args": args[2:], "flag": flag, "groom": _file_digest(groom), "app": app.stat().st_mtime})
        stamp = out.with_suffix(".key")
        if out.exists() and stamp.exists() and stamp.read_text() == key:
            continue
        todo.append((out, args, flag, key, stamp))
    log(f"shots: {len(jobs) - len(todo)} cached, {len(todo)} to render")

    def run(job):
        out, args, flag, key, stamp = job
        out.parent.mkdir(parents=True, exist_ok=True)
        cmd = args[:2] + [flag, str(out)] + args[2:]
        r = subprocess.run(cmd, capture_output=True, text=True, timeout=300)
        if r.returncode != 0 or not out.exists():
            raise RuntimeError(f"render failed ({r.returncode}): {' '.join(cmd)}\n{r.stdout}\n{r.stderr}")
        stamp.write_text(key)
        return out

    with futures.ThreadPoolExecutor(max_workers=workers) as pool:
        for i, out in enumerate(pool.map(run, todo), 1):
            if i % 8 == 0 or i == len(todo):
                log(f"  rendered {i}/{len(todo)}")
