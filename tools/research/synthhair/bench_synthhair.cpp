// SPDX-License-Identifier: Apache-2.0
// SynthHair benchmark (docs/research/synthhair.md): the photo guides' strand directions against the
// ground truth of SynthHair's renders (Karmann et al. 2026: MetaHuman portraits with each pixel's
// hair matte and 3D growth direction). For each sample: the Gabor fields GroomLab reads from the
// photo (multiscale, variance) and, when given, a learned model's 2d_orientation output, each
// compared with the truth's lines inside the true scalp-hair matte (compareOrientation), and a
// predicted matte's IoU against the true one. Reads the dataset as its unpack.sh lays it out; nothing
// of it is shipped or copied (CC BY-NC).
//
//   research_synthhair --dataset <root> [--predictions <dir>] [--limit 50] [--size 768] [--pictures <dir>]
//                      [--split <root>/split_test.json]
//
//   research_synthhair --photos <dir> --predictions <dir> --pictures <dir> [--size 768]
//
// --photos: real photos (no truth): for each, a picture of the photo, the Gabor field (multiscale)
// and the learned field side by side, inside the predicted matte.
//
// --split: only those samples (a JSON array of sample numbers: 6 is 0000006.png); the released
// model was trained on the rest, so a learned field is fair only on the test split.
// <root>: image/, scalp_hair_matte/, hair_growing_direction/ (same file names). <dir>: the model's
// output (inference_folder.py): 2d_orientation/<name>.png and/or matte/<name>.png.

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <exception>
#include <filesystem>
#include <fstream>
#include <set>
#include <string>
#include <vector>

#include <nlohmann/json.hpp>

#include "groomlab/png.h"
#include "groomlab/reference_guides.h"

using namespace groomlab;
namespace fs = std::filesystem;

namespace {

RefImage fit(const RefImage& im, int size) {
    if (size <= 0 || std::max(im.width, im.height) <= size) return im;
    const double s = static_cast<double>(size) / std::max(im.width, im.height);
    return im.resized(std::max(1, static_cast<int>(std::lround(im.width * s))), std::max(1, static_cast<int>(std::lround(im.height * s))));
}

// The RGBA portrait over a mid gray (the Gabor bank reads brightness; a transparent backdrop is no strand).
RefImage overGray(const RefImage& rgba) {
    RefImage out;
    out.width = rgba.width;
    out.height = rgba.height;
    out.channels = 1;
    out.pixels.resize(static_cast<std::size_t>(rgba.width) * static_cast<std::size_t>(rgba.height));
    for (int y = 0; y < rgba.height; ++y)
        for (int x = 0; x < rgba.width; ++x) {
            const float a = rgba.channels >= 4 ? rgba.at(x, y, 3) : 1.0f;
            const float g = (rgba.at(x, y, 0) + rgba.at(x, y, 1) + rgba.at(x, y, 2)) / 3.0f;
            out.pixels[static_cast<std::size_t>(y * rgba.width + x)] = a * g + (1.0f - a) * 0.5f;
        }
    return out;
}

double iou(const RefImage& a, const RefImage& truth) {
    std::size_t both = 0, either = 0;
    for (int y = 0; y < truth.height; ++y)
        for (int x = 0; x < truth.width; ++x) {
            const bool t = truth.at(x, y) >= 0.5f;
            const bool p = a.sample((x + 0.5f) * a.width / truth.width, (y + 0.5f) * a.height / truth.height) >= 0.5f;
            both += t && p;
            either += t || p;
        }
    return either ? static_cast<double>(both) / static_cast<double>(either) : 0.0;
}

struct Sum {
    double mean = 0, median = 0, within = 0, coverage = 0;
    int n = 0;
    void add(const OrientationAgreement& a) {
        if (a.pixels == 0) return;
        mean += a.meanError;
        median += a.medianError;
        within += a.within20;
        coverage += a.coverage;
        ++n;
    }
    void print(const char* name) const {
        if (n == 0) return;
        std::printf("%-12s samples %3d  mean %6.2f deg  median %6.2f deg  within20 %5.1f%%  coverage %5.1f%%\n", name, n, mean / n,
                    median / n, 100.0 * within / n, 100.0 * coverage / n);
    }
};

}  // namespace

int main(int argc, char** argv) {
    fs::path dataset, predictions, pictures, split, photos;
    int limit = 50, size = 768;
    for (int i = 1; i + 1 < argc; i += 2) {
        const std::string k = argv[i];
        if (k == "--dataset") dataset = argv[i + 1];
        else if (k == "--predictions") predictions = argv[i + 1];
        else if (k == "--pictures") pictures = argv[i + 1];
        else if (k == "--split") split = argv[i + 1];
        else if (k == "--photos") photos = argv[i + 1];
        else if (k == "--limit") limit = std::atoi(argv[i + 1]);
        else if (k == "--size") size = std::atoi(argv[i + 1]);
    }
    if (!photos.empty()) {
        if (pictures.empty() || predictions.empty()) {
            std::fprintf(stderr, "--photos needs --predictions and --pictures\n");
            return 2;
        }
        fs::create_directories(pictures);
        for (const auto& e : fs::directory_iterator(photos)) {
            const fs::path name = e.path().filename();
            const fs::path po = predictions / "2d_orientation" / name, pm = predictions / "matte" / name;
            if (!fs::exists(po) || !fs::exists(pm)) continue;
            const RefImage rgb = fit(loadRefImage(e.path().string(), 3), size);
            const RefImage mask = fit(loadRefImage(pm.string(), 1), size);
            const OrientationField gabor = orientationField(rgb.gray(), mask, OrientationOptions{});
            const OrientationField learned =
                orientationFieldFromImage(fit(loadRefImage(po.string(), 3), size), mask, OrientationImageFormat::DoubledAngle, 1.5f);
            const int w = rgb.width, h = rgb.height;
            std::vector<std::uint8_t> sheet(static_cast<std::size_t>(3 * w) * static_cast<std::size_t>(h) * 3, 0);
            const std::vector<std::uint8_t> a = gabor.colors(), b = learned.colors();
            for (int y = 0; y < h; ++y)
                for (int x = 0; x < w; ++x)
                    for (int c = 0; c < 3; ++c) {
                        const std::size_t row = static_cast<std::size_t>(y) * static_cast<std::size_t>(3 * w);
                        const std::size_t i = static_cast<std::size_t>(y * w + x) * 3 + static_cast<std::size_t>(c);
                        sheet[(row + static_cast<std::size_t>(x)) * 3 + static_cast<std::size_t>(c)] =
                            static_cast<std::uint8_t>(std::lround(255.0f * std::clamp(rgb.at(x, y, c), 0.0f, 1.0f)));
                        sheet[(row + static_cast<std::size_t>(w + x)) * 3 + static_cast<std::size_t>(c)] = a[i];
                        sheet[(row + static_cast<std::size_t>(2 * w + x)) * 3 + static_cast<std::size_t>(c)] = b[i];
                    }
            writeCompressedPng((pictures / (name.stem().string() + "_gabor_learned.png")).string(), 3 * w, h, 3, sheet);
            std::printf("%s: gabor vs learned %.2f deg mean, %.1f%% within 20\n", name.string().c_str(),
                        compareOrientation(gabor, learned).meanError, 100.0 * compareOrientation(gabor, learned).within20);
        }
        return 0;
    }
    if (dataset.empty() || !fs::is_directory(dataset / "hair_growing_direction")) {
        std::fprintf(stderr, "usage: research_synthhair --dataset <root with image/, scalp_hair_matte/, hair_growing_direction/> "
                             "[--predictions <dir>] [--limit N] [--size px] [--pictures <dir>]\n");
        return 2;
    }
    if (!pictures.empty()) fs::create_directories(pictures);
    std::set<long> only;
    if (!split.empty()) {
        std::ifstream in(split);
        for (const auto& v : nlohmann::json::parse(in)) only.insert(v.get<long>());
    }
    std::vector<fs::path> names;
    for (const auto& e : fs::directory_iterator(dataset / "hair_growing_direction")) {
        if (e.path().extension() != ".png") continue;
        if (!only.empty() && !only.count(std::strtol(e.path().stem().string().c_str(), nullptr, 10))) continue;
        // (a sample needs all three files: the dataset's parts may be partly unpacked)
        if (!fs::exists(dataset / "image" / e.path().filename()) || !fs::exists(dataset / "scalp_hair_matte" / e.path().filename())) continue;
        names.push_back(e.path().filename());
    }
    std::sort(names.begin(), names.end());
    if (limit > 0 && static_cast<int>(names.size()) > limit) names.resize(static_cast<std::size_t>(limit));

    Sum multi, variance, learned;
    double maskIou = 0.0;
    int masks = 0;
    std::printf("name, pixels, multiscale_mean, variance_mean, learned_mean, learned_within20, matte_iou\n");
    for (const fs::path& name : names) {
        try {
            const RefImage truthMask = fit(loadRefImage((dataset / "scalp_hair_matte" / name).string(), 1), size);
            const RefImage growth = fit(loadRefImage((dataset / "hair_growing_direction" / name).string(), 4), size);
            const OrientationField truth = orientationFieldFromImage(growth, truthMask, OrientationImageFormat::Direction);
            const RefImage gray = fit(overGray(loadRefImage((dataset / "image" / name).string(), 4)), size);
            OrientationOptions o;
            const OrientationField fm = orientationField(gray, truthMask, o);
            o.method = OrientationMethod::Variance;
            const OrientationField fv = orientationField(gray, truthMask, o);
            const OrientationAgreement am = compareOrientation(fm, truth), av = compareOrientation(fv, truth);
            multi.add(am);
            variance.add(av);
            OrientationAgreement al;
            double mi = -1.0;
            if (!predictions.empty()) {
                const fs::path po = predictions / "2d_orientation" / name;
                if (fs::exists(po)) {
                    const OrientationField fl =
                        orientationFieldFromImage(fit(loadRefImage(po.string(), 3), size), truthMask, OrientationImageFormat::DoubledAngle, 1.5f);
                    al = compareOrientation(fl, truth);
                    learned.add(al);
                    if (!pictures.empty())
                        writeCompressedPng((pictures / (name.stem().string() + "_learned.png")).string(), fl.width, fl.height, 3, fl.colors());
                }
                const fs::path pm = predictions / "matte" / name;
                if (fs::exists(pm)) {
                    mi = iou(loadRefImage(pm.string(), 1), truthMask);
                    maskIou += mi;
                    ++masks;
                }
            }
            if (!pictures.empty()) {
                const std::string stem = (pictures / name.stem()).string();
                writeCompressedPng(stem + "_truth.png", truth.width, truth.height, 3, truth.colors());
                writeCompressedPng(stem + "_multiscale.png", fm.width, fm.height, 3, fm.colors());
                writeCompressedPng(stem + "_variance.png", fv.width, fv.height, 3, fv.colors());
            }
            std::printf("%s, %zu, %.2f, %.2f, %.2f, %.3f, %.3f\n", name.string().c_str(), am.pixels, am.meanError, av.meanError,
                        al.pixels ? al.meanError : -1.0, al.pixels ? al.within20 : -1.0, mi);
            std::fflush(stdout);
        } catch (const std::exception& e) {
            std::fprintf(stderr, "%s: %s\n", name.string().c_str(), e.what());
        }
    }
    std::printf("\n");
    multi.print("multiscale");
    variance.print("variance");
    learned.print("learned");
    if (masks) std::printf("matte IoU    samples %3d  %.3f\n", masks, maskIou / masks);
    return 0;
}
