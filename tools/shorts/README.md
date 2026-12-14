# GroomLab shorts

15-30 second vertical tutorial videos (YouTube Shorts, TikTok, Reels), each one making one thing in
GroomLab. Every picture comes from the real GroomLab: the groom is built with the agent tools
(`groomlab-cli mcp`), the viewport and the panels are the app's own scripted screenshots. This
folder holds the framework (one look for the whole series) and one file per episode.

```powershell
python tools/shorts/make_short.py 01            # build/shorts/<slug>/<slug>.mp4 and cover.png
python tools/shorts/make_short.py 01 --sheet    # contact sheet, one frame a second (quick review)
python tools/shorts/make_short.py 01 --still 7.5
python tools/shorts/make_short.py 01 --music track.mp3   # your own track instead
python tools/shorts/make_short.py 01 --no-music
```

Needs the `ninja-app` build (`GroomLab.exe` and `groomlab-cli.exe`, found in this checkout or the
main one; else `--app`/`--cli` or `GROOMLAB_APP`/`GROOMLAB_CLI`), Python with Pillow, and ffmpeg on
PATH. States and renders are cached under `build/shorts/<slug>/`: changing a caption re-encodes
only, changing one shot re-renders only that shot.

## What's where

| File | What it does |
|---|---|
| `make_short.py` | The command: builds states, renders shots, composes and encodes. |
| `shorts/theme.py` | The one look: canvas, Playful colors, Inter, logo, layout and safe zones. |
| `shorts/render.py` | Runs an episode's states through `groomlab-cli mcp`, renders its shots with the app (in parallel, cached). |
| `shorts/compose.py` | The screen and its animations: header, hero card, app-window inset with cursor, caption, progress, end card. |
| `shorts/songs.py` | The songs, written out note by note, each arranging itself on the timeline. |
| `shorts/music.py` | The synthesized instruments (no samples), sound effects, the mixer. |
| `shorts/mcp.py` | A small stdio client for `groomlab-cli mcp`. |
| `shorts/guides.py` | Helpers to write guide curves by hand (`shell_guide`, `mirror_x`). |
| `episodes/epNN_*.py` | One short each: an `EPISODE` dict. |

## Writing an episode

Copy `episodes/ep01_manny_first_groom.py`. An episode has four parts:

- **states**: the groom step by step, as agent tool calls (`new_groom`, `paint_map`, `add_guides`,
  `add_node`, `set_params`, `apply_preset`...; `groomlab-cli mcp` lists them). States are
  cumulative; each is saved as `states/<name>.groom`. Added nodes lose their saved positions so the
  Graph Editor lays the chain out in order.
- **shots**: pictures of states. A viewport shot takes the episode's `camera` (`orbit` yaw/pitch,
  `look_at`, `distance`: keep them fixed so the head never jumps), `display` options
  (`guides`, `scalpMap`...), `set` (`node.param=value`) and `turntable` (`frames`, `yaw` range).
  A `ui` shot is the whole app window at 1920x1080 with the app's `--ui-*` options
  (`--ui-graph`, `--ui-node clump`, `--ui-paint-param scatter.density`, `--tool brush --brush mode=place`).
  `GroomLab --help` lists them all.
- **beats**: the timeline. `hook` (2 s, two lines, the second highlighted: on screen from frame 0,
  it is the feed's thumbnail), `step`s (3-4.5 s each: `title`, a short `note`, the menu path in
  `where`, the `shots` it shows with `wipe`/`fade`/`zoom`/`cut` and `at` seconds, and an optional `ui`
  inset), and an `outro` (turntable, "Done.", `chips`, the site, an `end_card`).
- **ui insets**: `crop`, `ring` and `clicks` are pixels of the 1920x1080 app window. Read them off
  `build/shorts/<slug>/shots/<ui shot>.png`. The cursor flies in, clicks each point (by default
  the ring's icon), then the ring pulses. Crop about 300-450 px wide so the text stays readable.

## Music

Every short gets an original soundtrack: a song written out note by note in `shorts/songs.py`,
played by instruments synthesized in `shorts/music.py`. No samples, no third-party audio: it is
ours to use on any platform with no license or Content ID claims. The instruments are ones
synthesis makes for real (pulse and triangle waves, FM mallets, a resonant synth bass, an 808-style
kit), not imitations of acoustic ones.

| Song | Feel |
|---|---|
| `chip` "Pixel Part" | 150 bpm, F major (F, A7, Dm7, Bb Bbm6): pulse-wave lead with echo, fast arpeggios, 4-bit triangle bass, noise drums, a coin blip on each step. |
| `mallet` "Lydian Loop" | 92 bpm, Eb Lydian: FM kalimba playing a 3-note cell over 16ths (3 against 4), music-box tune, soft 808 kick and sub, rim clicks. |
| `funk` "Squelch" | 104 bpm, E Dorian (Em9, A9, Cmaj7 B7#9): resonant synth bass, swung 808 kit, clav chops, brass stabs, a square-lead hook. |

Each song arranges itself on the timeline: the hook is its intro and pickup, the steps groove, the
end card lands on the home chord. Sound effects follow the picture (a soft whoosh on wipes, a tick
on cursor clicks, the song's own blip on each step). With `"music": {"song": "chip"}` beat lengths
snap to the song's beats and shot changes to half beats, so cuts land on the beat. Mixed to about
-15 LUFS, peaks under -1 dBFS.

`--song NAME` tries another song (writes `<slug>_<song>.mp4`); `--music file` lays your own track;
`--no-music` makes a silent video. A new song: a function that arranges it (see the three) and an
entry in `SONGS`.

## House rules

- 15-30 s, 3-5 steps; one idea per step; captions short enough to read in a second.
- Text stays out of the bottom 220 px and right of x 900 between y 900 and 1600 (platform buttons).
- Colors, type and layout change only in `theme.py`, so every episode matches.
- Show the real app: no mocked panels. Menu popups (`--ui-menu`) fail in a run with no visible
  desktop (the app answers 1): use the menu path in `where` instead and crop a panel.
- Groom the sample meshes (Manny, Nika, the wolf, Buddy: CC BY 4.0) or assets you may publish;
  never production or client files.
