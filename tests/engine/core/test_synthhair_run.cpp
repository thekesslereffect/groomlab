// SPDX-License-Identifier: Apache-2.0
#include <gtest/gtest.h>

#include <algorithm>
#include <cstdlib>
#include <filesystem>
#include <fstream>

#include "groomlab/synthhair_run.h"

namespace fs = std::filesystem;
using namespace groomlab;

namespace {

void touch(const fs::path& p) {
    fs::create_directories(p.parent_path());
    std::ofstream(p, std::ios::binary) << "x";
}

void setEnv(const char* name, const std::string& value) {
#ifdef _WIN32
    _putenv_s(name, value.c_str());
#else
    if (value.empty()) unsetenv(name);
    else setenv(name, value.c_str(), 1);
#endif
}

// GroomLab's own SynthHair folder pointed at `dir` while it lives.
struct OwnFolder {
    explicit OwnFolder(const fs::path& dir) { setEnv("GROOMLAB_SYNTHHAIR_DIR", dir.generic_u8string()); }
    ~OwnFolder() { setEnv("GROOMLAB_SYNTHHAIR_DIR", ""); }
    OwnFolder(const OwnFolder&) = delete;
    OwnFolder& operator=(const OwnFolder&) = delete;
};

#ifdef _WIN32
const char* kVenvPython = "Scripts/python.exe";
#else
const char* kVenvPython = "bin/python";
#endif

bool has(const std::vector<std::string>& argv, const std::string& word) {
    return std::find(argv.begin(), argv.end(), word) != argv.end();
}

}  // namespace

// The artist's SynthHair clone is found with its environment's Python; what is missing is said.
TEST(SynthHairRun, FindsAnInstall) {
    const fs::path dir = fs::temp_directory_path() / "groomlab_synthhair_install";
    fs::remove_all(dir);
    const OwnFolder own(dir / "own");
    EXPECT_FALSE(synthHairInstall("").ok());  // (GroomLab's own: not installed)
    EXPECT_NE(synthHairInstall("").problem.find("Install SynthHair"), std::string::npos);
    EXPECT_FALSE(synthHairInstall(dir.generic_u8string()).ok());  // (no clone)
    touch(dir / "synth-hair" / "inference_folder.py");
    const std::string repo = (dir / "synth-hair").generic_u8string();
    SynthHairInstall i = synthHairInstall(repo);
    EXPECT_FALSE(i.ok());  // (no Python)
    EXPECT_NE(i.problem.find("Python"), std::string::npos);
    touch(dir / "venv" / "bin" / "python");  // (the folder beside the clone's)
    i = synthHairInstall(repo);
    ASSERT_TRUE(i.ok()) << i.problem;
    EXPECT_EQ(i.python, (dir / "venv" / "bin" / "python").generic_u8string());
    touch(dir / "synth-hair" / ".venv" / "Scripts" / "python.exe");  // (the clone's own comes first)
    EXPECT_EQ(synthHairInstall(repo).python, (dir / "synth-hair" / ".venv" / "Scripts" / "python.exe").generic_u8string());
    EXPECT_FALSE(synthHairInstall(repo, (dir / "nowhere.exe").generic_u8string()).ok());
    fs::remove_all(dir);
}

// A photo's run: the photo copied in alone (a dotted name too), the attributes then the matte model,
// and the images they write named; before they ran, those are missing.
TEST(SynthHairRun, PreparesAPhotosRun) {
    const fs::path dir = fs::temp_directory_path() / "groomlab_synthhair_run";
    fs::remove_all(dir);
    touch(dir / "repo" / "inference_folder.py");
    touch(dir / "repo" / "venv" / "bin" / "python");
    touch(dir / "photos" / "front.v2.jpg");
    const SynthHairInstall install = synthHairInstall((dir / "repo").generic_u8string());
    ASSERT_TRUE(install.ok());
    const std::string photo = (dir / "photos" / "front.v2.jpg").generic_u8string();
    const std::string work = synthHairWorkFolder(photo);
    EXPECT_EQ(work, (dir / "photos" / "synthhair" / "front.v2").generic_u8string());
    touch(fs::u8path(work) / "input" / "old.png");  // (a run before: cleared)
    const SynthHairRun run = prepareSynthHairRun(install, photo, work, "cpu");
    EXPECT_TRUE(fs::is_regular_file(fs::u8path(run.input) / "photo.jpg"));
    EXPECT_FALSE(fs::exists(fs::u8path(run.input) / "old.png"));
    ASSERT_EQ(run.commands.size(), 2u);
    EXPECT_EQ(run.commands[0][0], install.python);
    EXPECT_EQ(run.commands[0][7], "hf:attributes");
    EXPECT_EQ(run.commands[1][7], "hf:matte");
    EXPECT_EQ(run.commands[1].back(), "cpu");
    EXPECT_NE(synthHairRunProblem(run), "");
    touch(fs::u8path(run.orientation));
    EXPECT_NE(synthHairRunProblem(run).find("matte"), std::string::npos);
    touch(fs::u8path(run.matte));
    EXPECT_EQ(synthHairRunProblem(run), "");
    EXPECT_THROW(prepareSynthHairRun(install, (dir / "missing.jpg").generic_u8string(), work), std::runtime_error);
    SynthHairInstall broken;
    broken.problem = "none";
    EXPECT_THROW(prepareSynthHairRun(broken, photo, work), std::runtime_error);
    fs::remove_all(dir);
}

// The setup into GroomLab's own folder: uv and the code fetched and unpacked, the packages installed
// (PyTorch's GPU build too with an NVIDIA driver on Windows), the models fetched, every step with the
// folder's environment; an earlier setup's files cleared, its models kept.
TEST(SynthHairRun, PlansTheSetup) {
    const fs::path dir = fs::temp_directory_path() / "groomlab_synthhair_setup";
    fs::remove_all(dir);
    const OwnFolder own(dir);
    touch(dir / "synth-hair" / "old.py");
    touch(dir / "models" / "kept.bin");
    const SynthHairSetup cpu = prepareSynthHairSetup("", 0);
    EXPECT_EQ(cpu.folder, dir.generic_u8string());
    EXPECT_EQ(cpu.repo, (dir / "synth-hair").generic_u8string());
    EXPECT_FALSE(fs::exists(dir / "synth-hair" / "old.py"));
    EXPECT_TRUE(fs::exists(dir / "models" / "kept.bin"));
    EXPECT_TRUE(fs::is_directory(dir / "downloads"));
    ASSERT_GE(cpu.steps.size(), 6u);
    EXPECT_NE(cpu.steps[0].argv.back().find("astral-sh/uv"), std::string::npos);
    EXPECT_NE(cpu.steps[2].argv.back().find("mkarmann/synth-hair"), std::string::npos);
    EXPECT_TRUE(has(cpu.steps[4].argv, "sync"));
    EXPECT_EQ(cpu.steps[4].cwd, cpu.repo);
    EXPECT_NE(cpu.steps.back().argv.back().find("hf:matte"), std::string::npos);
    EXPECT_EQ(cpu.steps.back().argv[0], (dir / "synth-hair" / ".venv" / kVenvPython).generic_u8string());
    bool models = false;
    for (const auto& [name, value] : cpu.env) models = models || (name == "HF_HOME" && value == (dir / "models").generic_u8string());
    EXPECT_TRUE(models);
    for (const SynthHairSetupStep& step : cpu.steps) EXPECT_FALSE(step.label.empty());
    const SynthHairSetup gpu = prepareSynthHairSetup("", 1);
#if defined(__APPLE__) && defined(__aarch64__)
    EXPECT_EQ(gpu.device, "mps");
#else
    EXPECT_EQ(cpu.device, "cpu");
    EXPECT_EQ(gpu.device, "cuda:0");
#endif
#ifdef _WIN32
    ASSERT_EQ(gpu.steps.size(), cpu.steps.size() + 1);  // (PyTorch's CUDA build)
    EXPECT_TRUE(has(gpu.steps[5].argv, "torch"));
#endif
    EXPECT_NE(synthHairLicenceNotice().find("CC BY-NC"), std::string::npos);
    fs::remove_all(dir);
}

// After the steps: the install checked (nothing there: what is missing said, nothing marked), then
// marked with its device, found as GroomLab's own and run with its folder's environment.
TEST(SynthHairRun, FinishesTheSetup) {
    const fs::path dir = fs::temp_directory_path() / "groomlab_synthhair_finish";
    fs::remove_all(dir);
    const OwnFolder own(dir);
    const SynthHairSetup setup = prepareSynthHairSetup("", 0);
#if defined(__APPLE__) && defined(__aarch64__)
    const std::string device = "mps";  // (Apple silicon's GPU, NVIDIA or not)
#else
    const std::string device = "cpu";
#endif
    EXPECT_NE(finishSynthHairSetup(setup), "");
    EXPECT_FALSE(synthHairInstall("").ok());
    touch(dir / "synth-hair" / "inference_folder.py");
    touch(dir / "synth-hair" / ".venv" / kVenvPython);
    touch(dir / "cache" / "torch.whl");
    EXPECT_EQ(finishSynthHairSetup(setup), "");
    EXPECT_FALSE(fs::exists(dir / "downloads"));
    EXPECT_FALSE(fs::exists(dir / "cache"));  // (uv's: GBs, not needed to run)
    const SynthHairInstall install = synthHairInstall("");
    ASSERT_TRUE(install.ok()) << install.problem;
    EXPECT_EQ(install.device, device);
    EXPECT_EQ(install.python, (dir / "synth-hair" / ".venv" / kVenvPython).generic_u8string());
    EXPECT_FALSE(install.env.empty());
    touch(dir / "photo.png");
    const SynthHairRun run = prepareSynthHairRun(install, (dir / "photo.png").generic_u8string(), (dir / "work").generic_u8string());
    EXPECT_EQ(run.commands[0].back(), device);  // (the setup's device)
    EXPECT_EQ(run.env, install.env);
    fs::remove_all(dir);
}
