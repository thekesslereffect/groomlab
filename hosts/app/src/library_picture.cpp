// SPDX-License-Identifier: Apache-2.0
#include "library_picture.h"

#include <algorithm>
#include <cmath>

#include <QMatrix3x3>
#include <QQuaternion>

#include "groomlab/graph.h"
#include "groomlab/groom_library.h"
#include "groomlab/operators.h"
#include "offscreen.h"
#include "renderer.h"
#include "surface.h"

namespace groomlab::app {

namespace {

constexpr int kFrames = 48;  // each the strands' edges and the shadows sampled anew
constexpr std::size_t kLightsAtOnce = 3;
constexpr float kRoom = 1.0f;
constexpr float kPi = 3.14159265f;

struct Box {
    Vec3f lo{1.0f, 1.0f, 1.0f}, hi{-1.0f, -1.0f, -1.0f};  // (lo above hi: nothing in it)
    bool empty = true;
    void add(const std::vector<Vec3f>& points) {
        for (const Vec3f& p : points) {
            if (empty) lo = hi = p;
            empty = false;
            lo = {std::min(lo.x, p.x), std::min(lo.y, p.y), std::min(lo.z, p.z)};
            hi = {std::max(hi.x, p.x), std::max(hi.y, p.y), std::max(hi.z, p.z)};
        }
    }
};

QVector3D qv(const Vec3f& v) { return {v.x, v.y, v.z}; }

// Every groom's strands as one set (the graph's own Merge); the ones rooted on another scalp than
// the first have no root: a face number would be another's.
StrandsPtr joined(const std::vector<PictureGroom>& grooms) {
    const std::unique_ptr<Operator> merge = OperatorRegistry::instance().create("Merge");
    StrandsPtr out;
    for (const PictureGroom& g : grooms) {
        if (!g.strands || g.strands->empty()) continue;
        StrandsPtr one = g.strands;
        if (g.scalp != grooms.front().scalp) {
            auto loose = std::make_shared<StrandSet>(*one);
            for (StrandRoot& r : loose->mutableRoots()) r.face = -1;
            one = loose;
        }
        out = out ? valueAs<StrandsPtr>(merge->evaluate(EvalContext{}, {Value(out), Value(one)})) : one;
    }
    return out;
}

float linear(int c) {
    static const std::vector<float> table = [] {
        std::vector<float> t(256);
        for (int i = 0; i < 256; ++i) {
            const float v = static_cast<float>(i) / 255.0f;
            t[static_cast<std::size_t>(i)] = v <= 0.04045f ? v / 12.92f : std::pow((v + 0.055f) / 1.055f, 2.4f);
        }
        return t;
    }();
    return table[static_cast<std::size_t>(c)];
}

int encoded(float v) {
    v = std::clamp(v, 0.0f, 1.0f);
    v = v <= 0.0031308f ? v * 12.92f : 1.055f * std::pow(v, 1.0f / 2.4f) - 0.055f;
    return static_cast<int>(v * 255.0f + 0.5f);
}

// The picture on nothing, at half the size, from the same picture on black and on white: what the
// white adds is what shows through. `more`: what further lights add, on black (null: none).
QImage onNothing(const QImage& black, const QImage& white, const QImage& more) {
    const int size = black.width() / 2;
    QImage out(size, size, QImage::Format_RGBA8888);
    const QImage b = black.convertToFormat(QImage::Format_RGBA8888), w = white.convertToFormat(QImage::Format_RGBA8888);
    const QImage m = more.convertToFormat(QImage::Format_RGBA8888);
    for (int y = 0; y < size; ++y) {
        uchar* to = out.scanLine(y);
        for (int x = 0; x < size; ++x, to += 4) {
            float color[3] = {0.0f, 0.0f, 0.0f}, through = 0.0f;
            for (int k = 0; k < 4; ++k) {
                const uchar* onBlack = b.constScanLine(2 * y + k / 2) + 4 * (2 * x + k % 2);
                const uchar* onWhite = w.constScanLine(2 * y + k / 2) + 4 * (2 * x + k % 2);
                for (int c = 0; c < 3; ++c) {
                    color[c] += linear(onBlack[c]) / 4.0f;
                    if (!m.isNull()) color[c] += linear(m.constScanLine(2 * y + k / 2)[4 * (2 * x + k % 2) + c]) / 4.0f;
                    through += std::max(0.0f, linear(onWhite[c]) - linear(onBlack[c])) / 12.0f;
                }
            }
            const float alpha = std::clamp(1.0f - through, 0.0f, 1.0f);
            for (int c = 0; c < 3; ++c) to[c] = static_cast<uchar>(alpha > 1e-3f ? encoded(color[c] / alpha) : 0);
            to[3] = static_cast<uchar>(alpha * 255.0f + 0.5f);
        }
    }
    return out;
}

}  // namespace

QImage libraryPicture(const std::vector<PictureGroom>& grooms, const OrbitCamera* view) {
    if (grooms.empty() || !grooms.front().scalp) return {};
    const StrandsPtr hair = joined(grooms);
    Box hairBox, scalpBox;
    if (hair) hairBox.add(hair->positions());
    for (const PictureGroom& g : grooms) scalpBox.add(g.scalp->points());

    const int size = 2 * kGroomAssetPictureSize;
    OrbitCamera camera;
    if (view) {
        camera = *view;
    } else {
        const GroomAssetView look = groomAssetView(hairBox.lo, hairBox.hi, scalpBox.lo, scalpBox.hi, "Y", kGroomAssetPictureFov);
        const QVector3D back = qv(look.eye) - qv(look.target);
        const double focal = 0.5 * size / std::tan(0.5 * kGroomAssetPictureFov * kPi / 180.0);
        camera.setLookThrough(qv(look.eye), QQuaternion::fromDirection(back, qv(look.up)), focal, size, size, back.length(), true);
    }
    const QQuaternion turned = camera.lookingThrough() ? camera.lookThroughRotation()
                                                       : QQuaternion::fromRotationMatrix(camera.view().inverted().toGenericMatrix<3, 3>());

    SurfaceMaterial clay;
    clay.baseColor = {0.25f, 0.25f, 0.25f};
    clay.roughness = 1.0f;
    clay.specular = 0.0f;
    LightingSetup lighting;
    std::vector<DirectionalLight> lights;
    for (const GroomAssetLight& l : groomAssetLights()) {
        const QVector3D to = turned.rotatedVector(QQuaternion::fromAxisAndAngle(0, 1, 0, l.turnY).rotatedVector(
            QQuaternion::fromAxisAndAngle(1, 0, 0, l.turnX).rotatedVector({0, 0, 1})));
        DirectionalLight light;
        light.direction = {to.x(), to.y(), to.z()};
        light.intensity = kPi * l.intensity;  // (a white wall facing a light of pi is white)
        lights.push_back(light);
    }
    lighting.toneMap = ToneMap::None;  // (what shows through is told from two pictures: linear)
    lighting.background = Background::Solid;
    lighting.quality = Quality::Refine;
    lighting.refineFrames = kFrames;

    const HairLook look = grooms.front().look;
    HairMaterial material;
    applyGroomLook(material, look.specular, look.roughness, look.tilt);
    material.iridescenceColor = look.iridescenceColor;
    material.iridescenceShift = look.iridescenceShift;
    const bool byRgb = std::any_of(grooms.begin(), grooms.end(), [](const PictureGroom& g) { return g.look.colorsByRgb; });
    material.pigment = byRgb ? HairMaterial::Pigment::GroomColor : HairMaterial::Pigment::GroomMelanin;

    GroomRenderer renderer;
    renderer.setLookdev(true);
    renderer.setShowScalp(true);
    renderer.setScalp(grooms.front().scalp);
    renderer.setScalpMaterial(clay);
    std::vector<SurfacePtr> others;
    for (const PictureGroom& g : grooms) {
        const bool drawn = std::any_of(grooms.data(), &g, [&](const PictureGroom& o) {
            return o.scalp == g.scalp || (o.scalp->topologyFingerprint() == g.scalp->topologyFingerprint() && o.scalp->points() == g.scalp->points());
        });
        if (drawn) continue;
        auto surface = std::make_shared<Surface>();
        surface->mesh = g.scalp;
        surface->material = clay;
        others.push_back(surface);
    }
    if (!others.empty() && grooms.size() > 1) renderer.setProps(others);
    renderer.setHairLook(look);
    renderer.setMaterial(material);
    renderer.setHairStrands(hair, 1);

    const std::unique_ptr<QRhi> rhi = createOffscreenRhi();
    if (!rhi) return {};
    const auto taken = [&](std::size_t from, std::size_t to, float background) {
        // A soft room round it, so dark hair has light from every side (once: in the first lights' pictures).
        lighting.environment = from == 0 ? Environment::Studio : Environment::None;
        lighting.environmentIntensity = kRoom;
        lighting.lights.assign(lights.begin() + static_cast<std::ptrdiff_t>(from), lights.begin() + static_cast<std::ptrdiff_t>(to));
        lighting.backgroundColor = {background, background, background};
        renderer.setLighting(lighting);
        return renderOffscreen(renderer, camera, {size, size}, kFrames, rhi.get()).image;
    };
    // (The renderer takes three lights at a time: the rest are a picture of their own, added.)
    const std::size_t first = std::min(lights.size(), kLightsAtOnce);
    const QImage black = taken(0, first, 0.0f), white = taken(0, first, 1.0f);
    const QImage more = first < lights.size() ? taken(first, lights.size(), 0.0f) : QImage();
    renderer.releaseResources();
    return black.isNull() || white.isNull() ? QImage() : onNothing(black, white, more);
}

}  // namespace groomlab::app
