# SynthHair: learned strand directions for guides from photos

Research note, 2026-12-07. Prototype: `tools/research/synthhair/bench_synthhair.cpp` (opt-in target
`research_synthhair`) and `tools/research/synthhair/prep_inputs.py`. Core:
`orientationFieldFromImage`, `compareOrientation` and `ReferenceView::orientationImage`
(`engine/core/include/groomlab/reference_guides.h`).

SynthHair (Karmann et al., NeurIPS 2026, <https://mkarmann.github.io/synth-hair-project-page/>) is
16,000 MetaHuman portraits rendered at 4096², each with a soft hair matte, hair categories (scalp,
brows, lashes, mustache, beard), each pixel's 3D growth direction (root to tip) and depth. It ships
two models (H2M2, a DINOv2 ViT-S/14 backbone): a hair matte, and "attributes" (categories, 2D
orientation, depth).

**Licence.** The dataset, code and weights are CC BY-NC 4.0 (the DINOv2 backbone Apache 2.0);
the renders are MetaHuman content (Epic's licence). Nothing of them ships with GroomLab or is
committed here. GroomLab only reads the images their tool writes: a user runs their
`inference_folder.py` on their own photos and gives GroomLab the output.

## Verdict

| Idea | Verdict | Measured |
| --- | --- | --- |
| The attributes model's 2D orientation instead of the Gabor filters | **Go, as an optional import** | 300 test portraits (512²), angle error against the truth inside the scalp hair: Gabor multiscale (default) 10.9° mean / 6.3° median / 86.5% within 20°; Gabor variance 8.0° / 4.5° / 91.1% (83.5% coverage); learned 5.3° / 3.4° / 96.7% (100% coverage). On real photos (a curly head, four views) it reads the locks' flow and the crown's whorl where the Gabor field is noise; the two differ by 16° there. |
| The matte model's hair matte as the guides' mask | **Go, as an optional import** | IoU 0.92 against the true scalp-hair matte on the same 300; a clean outline on the real photos. It goes in as an ordinary mask image. |
| Its orientation as the root-to-tip way | **No: the released model has no sign** | Its training target is the doubled angle (`RemapHairGrowingDirectionTo2DOrientation`): a line, not a way. The dataset's 3D growth label is signed and the code trains a signed model (`HairGrowthDirectionModel`), but those weights are not released. Training one: about 7.5 h at 512² on a 4090 (README). |
| Its depth for lifting strokes | Not tried | Relative depth (scale and shift free): needs fitting to the head mesh first. |

The synthetic test favours the model (it was trained on the same renders, other identities); the
real photos are the check that matters, and they agree.

## How it reads

- `OrientationImageFormat::DoubledAngle`: R, G = 0.5 + 0.5 c (cos 2a, sin 2a), a from the image's
  right toward its up (SynthHair's `2d_orientation`); our angle runs toward v down, so the sine
  flips. The vector's length is the confidence.
- `OrientationImageFormat::Direction`: RGB = 0.5 + 0.5 (toward the camera, right, up), alpha the hair
  (SynthHair's `hair_growing_direction` label): the truth the benchmark scores against. A strand
  pointing at the camera (under 0.3 of it in the picture) says nothing.
- `ReferenceView::orientationImage`: cropped and scaled with the photo, read at the working size
  inside the mask instead of the Gabor bank; it is the fine field too (the structure tensor of the
  photo is not used for it), the coarse lock flow and curls measured from it as before.
- Agents: `photo_edit` `set_orientation` (path, format), saved with the photo (`orientation`,
  `orientationFormat` keys, only when set). Python: a view's `orientation` / `orientation_format`.
  Maya: `from_reference.guides_from_reference` view dicts take the same keys.

## Running it

```
python -m venv venv; venv/Scripts/pip install torch torchvision (CUDA) + the repo's dependencies
python prep_inputs.py <dataset> <inputs> --limit 300
python inference_folder.py --input-path <inputs> --output-path <pred> --ckpt-path hf:attributes
python inference_folder.py --input-path <inputs> --output-path <pred> --ckpt-path hf:matte
research_synthhair --dataset <dataset> --split <dataset>/split_test.json --limit 300 --size 512 --predictions <pred>
research_synthhair --photos <dir> --predictions <pred> --pictures <out>    (real photos: side by side)
```

The 512² dataset's first archive parts (image, hair_growing_direction, scalp_hair_matte: 5.2 GB)
hold 884 of the 1,500 test portraits. Inference: about 6 images a second on an RTX 3090.

## End to end: DigiDouble

Six photos already lined up on the DigiDouble head (front, three-quarter front right, left, right,
three-quarter back left, back), 300 guides asked, no mirroring (the hair is parted to one side; the
first run used symmetry auto, which mirrored guides across the head and made a ring of guides round
the mouth and copied one side's sweep onto the other). Run three ways: Gabor directions with the
automatic mask, Gabor directions with the learned matte, and the learned directions with the
learned matte. Each guide set was then scored by PhotoScorer twice, once against the Gabor fields
and once against the learned ones (mean over guides seen in at least one photo).

| Guides | Kept | Scored on Gabor fields | Scored on learned fields |
| --- | --- | --- | --- |
| Gabor | 221 | 0.559, fine error 35.9° | 0.552, fine error 34.7° |
| Gabor + learned matte | 246 | 0.550, 36.1° | 0.591, 32.6° |
| Learned + learned matte | 255 | 0.547, 37.4° | **0.622, 29.6°** |

Mirrored, the same three scored 0.554 / 0.529 / 0.532 and 0.548 / 0.571 / 0.597: every set gains
without it, the learned one most.

Each set wins on its own fields, so the score alone does not settle it; the pictures do more:

- **Better:** the learned guides are long, smooth locks that follow the sweep back over the ears and
  the part on top; the Gabor guides are short and wiggly, tracing curl texture instead of lock flow.
- **Beard:** the learned matte counts the beard as hair, so the beard gets short guides falling the
  right way. Whether that is wanted depends on the groom; the scalp map or the model's hair category
  can keep them off the scalp groom.
- **Worse, loops:** on the back and three-quarter back views some learned guides turned into U-shaped
  loops round the whorls; the field there is smooth and the tracer, with no sign, followed it round.
- Both leave guides kinked at corners where views disagree; that is the lifting, not the field.

### Second pass: three fixes in the grower

1. **Guides that fell don't climb back.** A guide that has hung down (about 60° or steeper) and then
   rises more than 12% of the scalp's size above its lowest point ends at that lowest point. This is
   what stops the whorl loops. It is off when traced lock paths run (they hold their own way through
   wave crests). On the deep-waves test head the plain grower now falls 0.80 of the way through
   the crests at the right length, where it used to climb over them (under 0.65); the traced lock
   paths fall 0.74.
2. **Curls measured from the photo, not the learned flow.** The learned field is smooth past the curls,
   so measured against itself the photos never read as wavy or curly and the guides came out smooth
   16-point lines (the kinks seen in the first pass are those 16 points on long swept guides). Now
   the curls are measured from the photo's own Gabor field as without a learned field, and the
   scorer's and curl fitting's fine field is the photo's structure tensor again.
3. **Learned flow, the photo's waves.** Once the photos read as wavy, lock-path mode rebuilt the flow
   from the photo's fine field and threw the learned one away (the learned run came out identical to
   Gabor + learned matte). With a learned flow, lock paths are no longer switched on by themselves:
   the guides grow along the learned flow and the photo's waves are baked in after (waveLocks).
   Lock paths traced on the learned flow were tried first and agreed with the photos less.

| Guides | Kept | Scored on Gabor fields | Scored on learned flow + photo fine |
| --- | --- | --- | --- |
| Gabor | 221 | 0.559, fine error 35.9° | 0.543, fine error 36.1° |
| Gabor + learned matte | 246 | 0.550, 36.1° | 0.583, 34.0° |
| Learned + learned matte | 254 | 0.524, 38.3° | 0.565, 36.2° |

(The second column's scorer changed with fix 2, so it does not compare with the first table.) The
learned guides now carry the photos' waves along the learned sweep and no longer loop; they score a
little lower on the Gabor fields than smooth learned guides did (0.552 with fix 1 alone): a baked wave
that is off from the photo's strands costs more than a smooth line through them. The pictures read better: the
sweep back over the ear and the part are the learned flow's, the waves the photo's.

### Third pass: smooth guides

The guides were stairs: zigzags a few points long all along them. Four causes, four fixes:

1. **Waves baked on too few points.** A wave a few grower steps long was baked onto the grower's
   points, so each wave was a polygon of three or four corners, and resampling kept the corners. The
   paths now get three times the points before the waves (waveLocks) or curls (bakeLocks, after its
   own smoothing, whose passes count points) are baked in. This was most of the stairs.
2. **The grower's jogs.** Its only smoothing was three passes of a three-point blur, and the scalp,
   occluder and shell pushes leave a sideways jog every few steps. Grown paths are now faired
   (Taubin's smoothing: a step in, a slightly larger step out, so jogs a few points long go and the
   bends and length stay) and kept off the head again after.
3. **Volume lift directions.** `volumized` lifted each point along the way off its nearest scalp
   point, which jumps from face to face where the scalp curves in. The directions are now blended
   along the guide with the lift.
4. **The wave's sideways frame.** It came from the camera-projected tangent point by point and swung
   where a guide runs toward the camera; now blended along the guide. A small effect.

A last light fairing runs on every guide before the resample. Two tests moved: the deep-waves test
(see the second pass) and the curly-locks test, whose mean distance to the true lock axes went from
under 0.16 to 0.161: round curls sit on their radius where a polygon's corners cut inside it. Its bar
is 0.17 now.

On DigiDouble the scores barely move (Gabor 0.559 to 0.564, learned 0.524 to 0.526 on the Gabor
fields). A version without the denser baking scored 0.575 but kept the stairs: a smooth wave that is
off from the photo's strands costs a little more than a polygon cutting across them.

Verdict holds as an optional import, now usable on wavy hair; not the default.

### Fourth pass: guides are lock centrelines

The third pass smoothed the steps into waves; the guides still carried every curl and wobble the
grower swung with. A guide should be the lock's smooth middle in few points, with the curl on the
strands. So:

1. **Curls are no longer baked by default.** `ReferenceGuideOptions::bakeCurls` (off; Python
   `bake_curls`) gates `bakeLocks` and `waveLocks`. Off, the curls are still measured, and the
   agent's `apply_look` puts a Curl node on the strands for curly and for wavy hair. The agent's
   `locks` flag now means "bake" and defaults to false.
2. **Centrelines.** Every unbaked guide is resampled at four points a sigma and blurred over sigma:
   five grower steps, or half a curl's wavelength where the photos curl, whichever is longer. Then
   it is resampled to the guide's 16 points.
3. **Folds and hooks cut.** Where the guide's way over the next one, two or three sigmas turns back
   more than 120° from the way over the last, the rest is cut (the grower doubling back where views
   disagree). A tip turning more than 60° off its run in the last fifth is cut too.
4. **Corners eased at 16 points.** A point turning more than 20° is pulled halfway to its
   neighbours' midpoint, up to 24 rounds, then kept off the head and evened out again.

DigiDouble, 16 points a guide:

| Guides | Gabor-field score | Learned-field score | Turn a point, mean / p95 | Over 40° |
|---|---|---|---|---|
| Gabor flow | 0.597 | 0.598 | 10.0° / 22.4° | 0.9% |
| Matte | 0.578 | 0.619 | 10.0° / 22.4° | 1.7% |
| Learned flow | 0.554 | 0.612 | 10.8° / 23.1° | 1.6% |

On the Gabor fields that is 0.564 to 0.597 for Gabor flow, 0.526 to 0.554 for learned: smooth
middles score better than baked waves off the strands. The turn a point was about 12° mean, 30° p95
before the folds and corners went.

Tests: the curly-locks, deep-waves and 3D lock-merge tests set `bakeCurls` (they test the baking).
The known-groom test's floor a view is 0.69 IoU (one view reads 0.698; the mean bar of 0.74 holds).

## In GroomLab

GroomLab ships none of SynthHair. `synthhair_run.h` finds an install (GroomLab's own, or the
artist's clone and its Python), builds the two `inference_folder.py` commands and names the images;
each host runs them. Photos keep `orientation` / `orientationFormat` with the groom.

Install SynthHair (`prepareSynthHairSetup` / `finishSynthHairSetup`), after the artist agrees to
the CC BY-NC notice, puts it in `synthHairSetupFolder()` (`%LOCALAPPDATA%/GroomLab/synthhair`;
`GROOMLAB_SYNTHHAIR_DIR` overrides). Its steps are commands the host runs with the setup's
environment:

1. The system's curl fetches uv's release for this platform (astral-sh/uv, latest), and tar unpacks it.
2. curl fetches the repo's main tarball, and tar unpacks it into `synth-hair/`.
3. `uv sync --no-dev` builds `.venv`. uv also fetches Python 3.11 into `python/`
   (`UV_PYTHON_PREFERENCE=only-managed`) and keeps its cache in `cache/`.
4. Windows with an NVIDIA driver (`nvidia-smi.exe` in System32) only: PyTorch is reinstalled from
   download.pytorch.org cu128, because PyPI's Windows wheels are CPU-only.
5. The venv's Python runs `load_hf_model` for both checkpoints into `models/` (`HF_HOME`). Their
   DINOv2 backbone comes through torch.hub (code from GitHub, weights from dl.fbaipublicfiles.com)
   into `models/torch` (`TORCH_HOME`).

`groomlab_synthhair.json` beside the clone marks it as done. It holds the device (cuda:0, mps or
cpu), and runs get the setup's environment from it. Finishing deletes `downloads/` and uv's
`cache/` (5.3 GB after the two PyTorch installs; the venv's files are links or copies, kept).
Reinstalling clears everything except `models/`.

Real run, 2026-12-07 (Windows 11, RTX 3090, PyTorch 2.11.0+cu128): install about 2 minutes on a
first run (uv sync 32 s, CUDA PyTorch 43 s, models 24 s); 5 GB on disk (the venv 4.7 GB). A photo
takes about 16 s per model, mostly start-up.

- Maya and the app: the Reference window's **Directions** menu (Pick Image, Run SynthHair, Install
  SynthHair, SynthHair Folder) and **Curls in the guides** under Generate. Run SynthHair offers the
  install when none is found. Maya runs the steps blocking, keeping the window drawn; the app runs
  them in the background (QProcess). Maya keeps the clone in an optionVar, the app in its settings
  ("": GroomLab's own install).
- Blender: an **Install SynthHair** button in the add-on's preferences (a modal operator, Esc stops),
  plus `photos.install_synthhair`, `photos.run_synthhair`, `photos.set_photo_directions` and
  `guides_from_photos(bake_curls=)` (its Photos page has no Guides from Photos). Helper commands:
  `set_photo_directions`, `synthhair_install`, `prepare_synthhair_run`, `synthhair_run_problem`,
  `prepare_synthhair_setup`, `finish_synthhair_setup`, `synthhair_licence`.
- Tests run stand-in steps only. The real download has not been run by a test.
- No nodes are made from the photos by this: only guides.

## Next

1. A signed growth model (their code, our training run) to settle which way guides leave their roots
   without the rooting rules; same licence limits.
2. Why the baked waves score below smooth centrelines, though waveLocks fits each
   wave's period, size and phase to a view: check the fit against the learned flow's lock paths.
3. Our own data: GroomLab can render the same labels (matte, growth direction, depth) from its own
   grooms, under our licence: the route to a model that could ship.
