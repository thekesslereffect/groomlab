// SPDX-License-Identifier: Apache-2.0
#include "groomlab/synthhair_run.h"

#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <stdexcept>
#include <system_error>

#include <nlohmann/json.hpp>

namespace groomlab {

namespace fs = std::filesystem;

namespace {

constexpr const char* kMarker = "groomlab_synthhair.json";  // a finished setup's (its device)
constexpr const char* kRepoUrl = "https://github.com/mkarmann/synth-hair/archive/refs/heads/main.tar.gz";
constexpr const char* kUvUrl = "https://github.com/astral-sh/uv/releases/latest/download/";
constexpr const char* kTorchIndex = "https://download.pytorch.org/whl/cu128";

std::string u8(const fs::path& p) { return p.generic_u8string(); }

bool isFile(const fs::path& p) {
    std::error_code ec;
    return fs::is_regular_file(p, ec);
}

std::string env(const char* name) {
    const char* v = std::getenv(name);  // NOLINT(concurrency-mt-unsafe): read on the host's thread
    return v ? std::string(v) : std::string();
}

fs::path venvPython(const fs::path& env) {
#ifdef _WIN32
    return env / "Scripts" / "python.exe";
#else
    return env / "bin" / "python";
#endif
}

// What GroomLab's own setup keeps beside the clone: the models' folders for every command (its
// checkpoints from Hugging Face; its DINOv2 backbone, code and weights, through torch.hub).
SynthHairEnv setupEnv(const fs::path& folder) {
    return {{"HF_HOME", u8(folder / "models")},
            {"TORCH_HOME", u8(folder / "models" / "torch")},
            {"HF_HUB_DISABLE_TELEMETRY", "1"},
            {"UV_PYTHON_INSTALL_DIR", u8(folder / "python")},
            {"UV_CACHE_DIR", u8(folder / "cache")},
            {"UV_PYTHON_PREFERENCE", "only-managed"}};
}

}  // namespace

std::string synthHairSetupFolder() {
    const std::string given = env("GROOMLAB_SYNTHHAIR_DIR");
    if (!given.empty()) return u8(fs::u8path(given));
#ifdef _WIN32
    const std::string base = env("LOCALAPPDATA");
    return u8(fs::u8path(base.empty() ? env("USERPROFILE") : base) / "GroomLab" / "synthhair");
#elif defined(__APPLE__)
    return u8(fs::u8path(env("HOME")) / "Library" / "Application Support" / "GroomLab" / "synthhair");
#else
    const std::string data = env("XDG_DATA_HOME");
    return u8((data.empty() ? fs::u8path(env("HOME")) / ".local" / "share" : fs::u8path(data)) / "GroomLab" / "synthhair");
#endif
}

bool synthHairHasNvidia() {
#ifdef _WIN32
    const std::string root = env("SystemRoot");
    return isFile(fs::u8path(root.empty() ? "C:/Windows" : root) / "System32" / "nvidia-smi.exe");
#elif defined(__APPLE__)
    return false;
#else
    return isFile("/usr/bin/nvidia-smi") || isFile("/usr/local/bin/nvidia-smi");
#endif
}

std::string synthHairDefaultDevice() {
#if defined(__APPLE__) && defined(__aarch64__)
    return "mps";
#else
    return synthHairHasNvidia() ? "cuda:0" : "cpu";
#endif
}

std::string synthHairLicenceNotice() {
    return "SynthHair (Karmann et al., github.com/mkarmann/synth-hair) reads which way the strands run in a photo, "
           "and where the hair is, better than GroomLab's own filters.\n\n"
           "Its code and model weights are licensed under CC BY-NC 4.0: for non-commercial, academic research "
           "use only, not for any commercial purpose (its DINOv2 backbone: Apache 2.0). GroomLab does not ship "
           "it: Install downloads it from its authors' GitHub and Hugging Face pages onto this computer, with "
           "uv (Astral) to set up its Python.\n\n"
           "About 3 GB to download and 5 GB on disk (most of it PyTorch), a few minutes. Install only if your use is non-commercial and "
           "you agree to its licence: creativecommons.org/licenses/by-nc/4.0";
}

SynthHairInstall synthHairInstall(const std::string& repo, const std::string& python) {
    SynthHairInstall install;
    const bool own = repo.empty();
    const fs::path ownFolder = fs::u8path(synthHairSetupFolder());
    const fs::path root = own ? ownFolder / "synth-hair" : fs::u8path(repo);
    install.repo = u8(root);
    // GroomLab's own (or a folder given that is it): its device and models' folder.
    const fs::path marker = root.parent_path() / kMarker;
    if (isFile(marker)) {
        std::ifstream in(marker, std::ios::binary);
        const nlohmann::json j = nlohmann::json::parse(in, nullptr, false);
        if (j.is_object()) install.device = j.value("device", std::string());
        install.env = setupEnv(root.parent_path());
    } else if (own) {
        install.problem = "SynthHair is not installed: Install SynthHair (in the photo's Directions menu) sets it up";
        return install;
    }
    if (!isFile(root / "inference_folder.py")) {
        install.problem = "no inference_folder.py in " + install.repo + ": not a SynthHair clone";
        return install;
    }
    if (!python.empty()) {
        install.python = python;
        if (!isFile(fs::u8path(python))) install.problem = "no Python at " + python;
        return install;
    }
    for (const fs::path& env : {root / ".venv", root / "venv", root.parent_path() / "venv"})
        for (const fs::path& exe : {env / "Scripts" / "python.exe", env / "bin" / "python"})
            if (isFile(exe)) {
                install.python = u8(exe);
                return install;
            }
    install.problem = "no Python environment in " + install.repo + " (.venv or venv): set up SynthHair as its README says";
    return install;
}

std::string synthHairWorkFolder(const std::string& photo) {
    const fs::path p = fs::u8path(photo);
    return u8(p.parent_path() / "synthhair" / p.stem());
}

SynthHairRun prepareSynthHairRun(const SynthHairInstall& install, const std::string& photo, const std::string& workFolder,
                                 const std::string& device) {
    if (!install.ok()) throw std::runtime_error(install.problem);
    const fs::path source = fs::u8path(photo);
    if (!isFile(source)) throw std::runtime_error("no photo at " + photo);
    const fs::path work = fs::u8path(workFolder);
    SynthHairRun run;
    run.input = u8(work / "input");
    run.output = u8(work / "output");
    run.env = install.env;
    std::error_code ec;
    fs::remove_all(work / "input", ec);
    fs::remove_all(work / "output", ec);
    fs::create_directories(work / "input", ec);
    if (ec) throw std::runtime_error("cannot make " + run.input + ": " + ec.message());
    // (copied in as "photo": inference_folder.py names what it writes by the file's name up to its first dot)
    fs::copy_file(source, work / "input" / ("photo" + source.extension().u8string()), fs::copy_options::overwrite_existing, ec);
    if (ec) throw std::runtime_error("cannot copy " + photo + ": " + ec.message());
    const std::string chosen = !device.empty() ? device : !install.device.empty() ? install.device : synthHairDefaultDevice();
    const std::string script = u8(fs::u8path(install.repo) / "inference_folder.py");
    for (const char* model : {"hf:attributes", "hf:matte"})
        run.commands.push_back(
            {install.python, script, "--input-path", run.input, "--output-path", run.output, "--ckpt-path", model, "--device", chosen});
    run.orientation = u8(work / "output" / "2d_orientation" / "photo.png");
    run.matte = u8(work / "output" / "matte" / "photo.png");
    return run;
}

std::string synthHairRunProblem(const SynthHairRun& run) {
    if (!isFile(fs::u8path(run.orientation))) return "SynthHair wrote no strand directions (" + run.orientation + ")";
    if (!isFile(fs::u8path(run.matte))) return "SynthHair wrote no hair matte (" + run.matte + ")";
    return std::string();
}

SynthHairSetup prepareSynthHairSetup(const std::string& folderGiven, int nvidia) {
    SynthHairSetup s;
    const fs::path folder = fs::u8path(folderGiven.empty() ? synthHairSetupFolder() : folderGiven);
    s.folder = u8(folder);
    s.repo = u8(folder / "synth-hair");
    s.env = setupEnv(folder);
    const bool gpu = nvidia < 0 ? synthHairHasNvidia() : nvidia > 0;
#if defined(__APPLE__) && defined(__aarch64__)
    s.device = "mps";
#else
    s.device = gpu ? "cuda:0" : "cpu";
#endif
    // The system's own curl and tar (Windows 10 and later, macOS, Linux); bsdtar reads uv's zip too.
#ifdef _WIN32
    const std::string root = env("SystemRoot");
    const fs::path system32 = fs::u8path(root.empty() ? "C:/Windows" : root) / "System32";
    const std::string curl = u8(system32 / "curl.exe"), tar = u8(system32 / "tar.exe");
    if (!isFile(fs::u8path(curl)) || !isFile(fs::u8path(tar))) throw std::runtime_error("this Windows has no curl.exe or tar.exe (Windows 10 1803 or later has both)");
#else
    const std::string curl = isFile("/usr/bin/curl") ? "/usr/bin/curl" : "curl";
    const std::string tar = isFile("/usr/bin/tar") ? "/usr/bin/tar" : "tar";
#endif
    // uv's own build for this system (its archive holds uv at the top on Windows, in a folder elsewhere).
#if defined(_WIN32)
    const std::string uvArchive = "uv-x86_64-pc-windows-msvc.zip";
    const std::vector<std::string> uvStrip = {};
    const fs::path uv = folder / "uv" / "uv.exe";
#elif defined(__APPLE__) && defined(__aarch64__)
    const std::string uvArchive = "uv-aarch64-apple-darwin.tar.gz";
    const std::vector<std::string> uvStrip = {"--strip-components=1"};
    const fs::path uv = folder / "uv" / "uv";
#elif defined(__APPLE__)
    const std::string uvArchive = "uv-x86_64-apple-darwin.tar.gz";
    const std::vector<std::string> uvStrip = {"--strip-components=1"};
    const fs::path uv = folder / "uv" / "uv";
#elif defined(__aarch64__)
    const std::string uvArchive = "uv-aarch64-unknown-linux-gnu.tar.gz";
    const std::vector<std::string> uvStrip = {"--strip-components=1"};
    const fs::path uv = folder / "uv" / "uv";
#else
    const std::string uvArchive = "uv-x86_64-unknown-linux-gnu.tar.gz";
    const std::vector<std::string> uvStrip = {"--strip-components=1"};
    const fs::path uv = folder / "uv" / "uv";
#endif
    // The folders: what a setup before left is cleared (the models kept: they are large and the same).
    std::error_code ec;
    for (const char* sub : {"downloads", "uv", "synth-hair"}) fs::remove_all(folder / sub, ec);
    fs::remove(folder / kMarker, ec);
    for (const char* sub : {"downloads", "uv", "synth-hair", "models"}) {
        fs::create_directories(folder / sub, ec);
        if (ec) throw std::runtime_error("cannot make " + u8(folder / sub) + ": " + ec.message());
    }
    const std::string downloads = u8(folder / "downloads");
    const std::string uvFile = u8(folder / "downloads" / uvArchive);
    const std::string repoFile = u8(folder / "downloads" / "synth-hair.tar.gz");
    std::vector<std::string> unpackUv = {tar, "-xf", uvFile, "-C", u8(folder / "uv")};
    unpackUv.insert(unpackUv.end(), uvStrip.begin(), uvStrip.end());
    s.steps.push_back({"Downloading uv (Python for SynthHair)", {curl, "-L", "--fail", "-sS", "-o", uvFile, std::string(kUvUrl) + uvArchive}, downloads});
    s.steps.push_back({"Unpacking uv", unpackUv, downloads});
    s.steps.push_back({"Downloading SynthHair", {curl, "-L", "--fail", "-sS", "-o", repoFile, kRepoUrl}, downloads});
    s.steps.push_back({"Unpacking SynthHair", {tar, "-xzf", repoFile, "-C", s.repo, "--strip-components=1"}, downloads});
    s.steps.push_back({"Installing Python and SynthHair's packages", {u8(uv), "sync", "--no-dev"}, s.repo});
    const std::string python = u8(venvPython(fs::u8path(s.repo) / ".venv"));
#ifdef _WIN32
    // (PyTorch's Windows build on PyPI runs on the processor only: its CUDA build from PyTorch's own
    // index, which uv looks in first; what that index lacks comes from PyPI)
    if (s.device == "cuda:0")
        s.steps.push_back({"Installing PyTorch for the GPU",
                           {u8(uv), "pip", "install", "--python", python, "--extra-index-url", kTorchIndex, "--reinstall-package",
                            "torch", "--reinstall-package", "torchvision", "torch", "torchvision"},
                           s.repo});
#endif
    s.steps.push_back({"Downloading SynthHair's models",
                       {python, "-c",
                        "import sys; sys.path.insert(0, 'src'); from model import load_hf_model; "
                        "load_hf_model('hf:attributes'); load_hf_model('hf:matte')"},
                       s.repo});
    return s;
}

std::string finishSynthHairSetup(const SynthHairSetup& setup) {
    const fs::path folder = fs::u8path(setup.folder);
    {
        std::ofstream out(folder / kMarker, std::ios::binary);
        out << nlohmann::json{{"device", setup.device}, {"repo", setup.repo}}.dump(2);
        if (!out) return "cannot write " + u8(folder / kMarker);
    }
    const SynthHairInstall install = synthHairInstall(setup.repo);
    if (!install.ok()) {
        std::error_code ec;
        fs::remove(folder / kMarker, ec);
        return install.problem;
    }
    // The archives (unpacked) and uv's package cache (GBs: PyTorch twice on Windows; the
    // environment's files are links or copies of it, kept).
    std::error_code ec;
    fs::remove_all(folder / "downloads", ec);
    fs::remove_all(folder / "cache", ec);
    return std::string();
}

}  // namespace groomlab
