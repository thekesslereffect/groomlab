// SPDX-License-Identifier: Apache-2.0
#pragma once

// Running SynthHair (Karmann et al. 2026, github.com/mkarmann/synth-hair) on a reference photo with
// the artist's own install, for a photo's strand directions and hair matte (reference_guides.h:
// ReferenceView::orientationImage, mask). GroomLab does not ship SynthHair: its code and weights
// are for non-commercial research only. It only finds an install the artist made, builds the
// commands a host runs (inference_folder.py with the released "attributes" and "matte" models) and
// names the images they write. Every host runs them the same way, from these.
//
// It can also install SynthHair for the artist in one go (prepareSynthHairSetup): into GroomLab's
// own folder for it, from the authors' own GitHub and Hugging Face pages, once the artist has agreed
// to its licence. The steps are commands the host runs: curl and tar (the system's) fetch uv (Astral's
// Python manager, which installs Python 3.11 too) and the code, uv installs its packages (PyTorch
// for the GPU on Windows with an NVIDIA driver), and its Python fetches the two models.

#include <string>
#include <utility>
#include <vector>

namespace groomlab {

using SynthHairEnv = std::vector<std::pair<std::string, std::string>>;  // variables set for its commands

// A SynthHair install: the clone (it holds inference_folder.py) and its environment's Python.
struct SynthHairInstall {
    std::string repo;
    std::string python;  // "" none found
    std::string device;  // what the setup chose ("" a clone of the artist's own: synthHairDefaultDevice)
    SynthHairEnv env;    // GroomLab's own install: where its models are kept
    std::string problem;  // why it cannot run ("" it can)
    bool ok() const { return problem.empty(); }
};

// The install at `repo` ("": GroomLab's own, in synthHairSetupFolder()): its Python is `python` when
// given, else the first found of the clone's .venv, venv and the folder beside it's venv
// (Scripts/python.exe on Windows, bin/python elsewhere). `problem` says what is missing (no folder,
// no inference_folder.py, no Python; GroomLab's own not installed yet).
SynthHairInstall synthHairInstall(const std::string& repo, const std::string& python = "");

// One photo's run: its folder (the photo copied in alone, as inference_folder.py reads a folder),
// the commands (argv each, to run in the clone's folder with `env` set, in order: the attributes
// model, then the matte model) and the images they write.
struct SynthHairRun {
    std::string input, output;
    std::vector<std::vector<std::string>> commands;
    SynthHairEnv env;
    std::string orientation;  // the 2d_orientation image (OrientationImageFormat::DoubledAngle)
    std::string matte;        // the soft hair matte (white hair), for the photo's mask
};

// Where a photo's run works by default: a "synthhair" folder beside the photo, one folder a photo.
std::string synthHairWorkFolder(const std::string& photo);

// A run of `install` for `photo` in `workFolder` on `device` ("cuda:0", "mps", "cpu"; "": the
// install's, else synthHairDefaultDevice()): the folders made and the photo copied in (a run there
// before is cleared). Throws std::runtime_error when the install cannot run or the photo cannot be
// read or copied.
SynthHairRun prepareSynthHairRun(const SynthHairInstall& install, const std::string& photo, const std::string& workFolder,
                                 const std::string& device = "");

// ---- Installing it ----------------------------------------------------------------------------

// GroomLab's own SynthHair folder: GROOMLAB_SYNTHHAIR_DIR when set, else GroomLab/synthhair in the
// user's local app data (Windows), Application Support (macOS) or ~/.local/share (Linux).
std::string synthHairSetupFolder();
// An NVIDIA driver on this machine (its nvidia-smi), and where SynthHair runs best here: "cuda:0"
// with one, "mps" on Apple silicon, else "cpu".
bool synthHairHasNvidia();
std::string synthHairDefaultDevice();
// What the artist agrees to before the setup downloads anything (plain text, a few lines).
std::string synthHairLicenceNotice();

struct SynthHairSetupStep {
    std::string label;  // what it does, for a progress line ("Downloading SynthHair")
    std::vector<std::string> argv;
    std::string cwd;
};
struct SynthHairSetup {
    std::string folder, repo, device;
    SynthHairEnv env;  // set for every step (uv's Python and cache, the models, in the folder)
    std::vector<SynthHairSetupStep> steps;
};

// The setup into `folder` ("": synthHairSetupFolder()), its folders made (an earlier setup there
// cleared, its downloaded models kept): `nvidia` -1 looks for a driver.
// Throws std::runtime_error when the folder cannot be made or this system lacks curl or tar.
SynthHairSetup prepareSynthHairSetup(const std::string& folder = "", int nvidia = -1);
// After the steps ran: the install checked and marked done (its device kept with it). "" when it can
// run, else what is wrong.
std::string finishSynthHairSetup(const SynthHairSetup& setup);

// After the commands ran: "" when both images are there, else what is missing.
std::string synthHairRunProblem(const SynthHairRun& run);

}  // namespace groomlab
