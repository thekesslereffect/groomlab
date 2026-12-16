// SPDX-License-Identifier: Apache-2.0
// Linked grooms (groom_link.h): what a link keeps, when its asset is newer, and where an update puts
// the groom again.

#include <cstdlib>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <string>

#include <gtest/gtest.h>
#include <nlohmann/json.hpp>

#include "groomlab/groom_link.h"
#include "groomlab/groom_package.h"
#include "groomlab/groom_transfer.h"
#include "groomlab/guide_hierarchy.h"
#include "groomlab/patch_placement.h"
#include "test_helpers.h"

namespace groomlab {
namespace {

namespace fs = std::filesystem;

void setEnv(const char* name, const std::string& value) {
#ifdef _WIN32
    _putenv_s(name, value.c_str());
#else
    if (value.empty()) unsetenv(name);
    else setenv(name, value.c_str(), 1);
#endif
}

const MeshPtr& ball() {
    static const MeshPtr mesh = test::makeSphere(32, 64, 10.0f);
    return mesh;
}
// Another head: a ball of other faces, `size` as big, in another place.
MeshPtr otherBall(float size = 2.0f) {
    const MeshPtr b = test::makeSphere(24, 48, 10.0f * size);
    std::vector<Vec3f> points = b->points();
    for (Vec3f& p : points) p = p + Vec3f{5, 1, 0};
    return std::make_shared<ScalpMesh>(b->withPoints(points));
}

GroomFile brow(const std::string& name, float longer = 1.0f) {
    GroomFile file;
    file.name = name;
    file.data.scalp = ball();
    file.data.graphJson = "{}";
    GuideHierarchy h;
    const GroupId group = h.addGroup("brow");
    for (int i = 0; i < 4; ++i) {
        const Vec3f base = Vec3f{2.0f + static_cast<float>(i), 3.0f, 8.0f}.normalized() * 10.0f;
        h.addGuide(group, {base, base + base.normalized() * longer, base + base.normalized() * (2.0f * longer)});
    }
    h.evaluate(ball().get());
    file.data.hierarchyJson = h.toJson();
    return file;
}

class GroomLinks : public ::testing::Test {
protected:
    void SetUp() override {
        root = fs::temp_directory_path() / (std::string("groomlab_links_") + ::testing::UnitTest::GetInstance()->current_test_info()->name());
        fs::remove_all(root);
        fs::create_directories(root);
        setEnv("GROOMLAB_USER_GROOMS", (root / "user").generic_string());
        setEnv("GROOMLAB_LIBRARY_PATH", "");
    }
    void TearDown() override {
        setEnv("GROOMLAB_USER_GROOMS", "");
        std::error_code ec;
        fs::remove_all(root, ec);
    }
    static GroomAsset save(const std::vector<GroomFile>& grooms, const std::string& over = {}) {
        const std::string staged = beginGroomAssetSave("Brow", {}, over);
        writeGroomsToFile(staged, grooms);
        return finishGroomAssetSave(staged, {"Brow", "groom", {}}, over);
    }
    // A linked groom as its scene has it, and updated.
    static GroomFile inScene(const GroomLink& link, const MeshPtr& mesh) {
        GroomFile file;
        file.link = groomLinkToJson(link);
        file.data.scalp = mesh;
        return file;
    }
    GroomFile update(const GroomFile& now, const GroomAsset& asset) const {
        return updatedLinkedGroom(now, asset, (root / "masks").generic_string(), (root / "files").generic_string(), {});
    }
    static std::optional<GroomAsset> found(const GroomLink& link) { return findLinkedAsset(link, groomLibraryDirs()); }
    static GroomLinkState state(const GroomLink& link) { return groomLinkState(link, found(link)); }
    static void expectNear(const Vec3f& a, const Vec3f& b, float tolerance = 1e-3f) { EXPECT_NEAR((a - b).length(), 0.0f, tolerance); }
    fs::path root;
};

TEST_F(GroomLinks, KnowsWhenItsAssetWasSavedSince) {
    save({brow("hair"), brow("lashes")});
    const GroomAsset asset = listGroomAssets(groomLibraryDirs()).at(0);
    EXPECT_FALSE(asset.version.empty());
    const GroomLink link = groomLinkFromJson(groomLinkToJson(groomLinkTo(asset, readGroomFiles(asset.path), 1, "same")));
    EXPECT_TRUE(link.linked());
    EXPECT_EQ(link.asset, "Brow/Brow.groom");  // (from its library: the scene opens on another computer)
    EXPECT_EQ(link.groom, "lashes");
    EXPECT_EQ(state(link), GroomLinkState::Current);

    editGroomAsset(asset.path, "Thick Brow", {"new"});  // its name is no new version of its hair
    EXPECT_EQ(state(link), GroomLinkState::Current);
    EXPECT_EQ(found(link)->name, "Thick Brow");

    save({brow("hair"), brow("lashes")}, asset.path);  // (the same hair saved again counts: it was saved)
    EXPECT_EQ(state(link), GroomLinkState::Update);
    restorePreviousGroomAsset(asset.path);  // back to the version it has
    EXPECT_EQ(state(link), GroomLinkState::Current);

    GroomLink editing = link;
    editing.editing = true;
    EXPECT_FALSE(groomLinkFromJson(groomLinkToJson(editing)).linked());
    EXPECT_EQ(state(editing), GroomLinkState::Editing);

    removeGroomAsset(asset.path);
    EXPECT_EQ(state(link), GroomLinkState::Missing);
    EXPECT_EQ(state(GroomLink()), GroomLinkState::None);
    EXPECT_EQ(groomLinkToJson(GroomLink()), "");
    EXPECT_TRUE(groomLinkFromJson(" \n").asset.empty());
    EXPECT_THROW(groomLinkFromJson("{}"), std::invalid_argument);
    EXPECT_THROW(groomLinkFromJson("hair"), std::invalid_argument);
}

TEST_F(GroomLinks, AFilePutThereByHandIsFollowedToo) {
    // A groom file put in the library by hand: nothing beside it says its version.
    const std::string file = (root / "user" / "found.groom").generic_string();
    fs::create_directories(root / "user");
    writeGroomsToFile(file, {brow("hair")});
    const GroomLink link = groomLinkTo(readGroomAsset(file), readGroomFiles(file), 0, "own");
    EXPECT_EQ(state(link), GroomLinkState::Current);
    writeGroomsToFile(file, {brow("hair", 1.5f)});
    EXPECT_EQ(state(link), GroomLinkState::Update);
}

TEST_F(GroomLinks, ALinkIsNotSavedInAnAsset) {
    GroomFile g = brow("hair");
    const GroomAsset asset = save({g});
    g.link = groomLinkToJson(groomLinkTo(asset, {g}, 0, "own"));
    writeGroomsToFile((root / "scene.groom").string(), {g});
    EXPECT_EQ(readGroomFiles((root / "scene.groom").string()).at(0).link, g.link);  // (a document keeps it)
    EXPECT_EQ(readGroomFiles(save({g}, asset.path).path).at(0).link, "");
}

TEST_F(GroomLinks, PutOnTheSameMeshAgain) {
    const std::vector<GroomFile> grooms = {brow("hair"), brow("lashes")};
    const GroomAsset asset = save(grooms);
    LinkedPlacement p = placeLinkedGroom(groomLinkTo(asset, grooms, 1, "same"), grooms, ball(), "Y");
    EXPECT_EQ(p.index, 1);
    EXPECT_EQ(p.way, "same");
    // Fitted to another head: fitted again.
    const GroomLink fitted = groomLinkFromJson(groomLinkToJson(groomLinkTo(asset, grooms, 0, "bounds")));
    p = placeLinkedGroom(fitted, grooms, otherBall(), "Y");
    EXPECT_EQ(p.way, "transfer");
    EXPECT_EQ(p.options.method, TransferMethod::Bounds);
    EXPECT_TRUE(p.options.fitSize);
    // Its place in the file may change; its name may not, unless it is alone there.
    EXPECT_EQ(placeLinkedGroom(fitted, {grooms[1], grooms[0]}, otherBall(), "Y").index, 1);
    EXPECT_THROW(placeLinkedGroom(fitted, {brow("a"), brow("b")}, otherBall(), "Y"), std::runtime_error);
    EXPECT_EQ(placeLinkedGroom(fitted, {brow("renamed")}, otherBall(), "Y").index, 0);
    EXPECT_THROW(placeLinkedGroom(fitted, grooms, nullptr, "Y"), std::runtime_error);
}

TEST_F(GroomLinks, SetDownByHandItStaysWhereItWasPutOnAMovedMesh) {
    const std::vector<GroomFile> grooms = {brow("hair")};
    const GroomAsset asset = save(grooms);
    const MeshPtr head = otherBall();
    GroomPlacing placing(grooms, head, "Y");
    placing.put(Vec3f{5, 1, 0} + Vec3f{0.3f, 0.2f, 0.9f}.normalized() * 20.0f);
    placing.placer().setTurn(35.0f);
    placing.placer().setSize(1.4f);
    placing.setMirror(true);
    const std::vector<GroomPlacing::Spot> spots = placing.spots();
    ASSERT_EQ(spots.size(), 2u);
    for (std::size_t side = 0; side < 2; ++side) {
        const GroomLink link = groomLinkFromJson(groomLinkToJson(groomLinkTo(asset, grooms, 0, spots[side], *head, side == 1, "Y")));
        const LinkedPlacement p = placeLinkedGroom(link, grooms, head, "Y");
        ASSERT_TRUE(p.pose);
        EXPECT_EQ(p.mirrored, side == 1);
        EXPECT_NEAR(p.pose->scale, 1.4f, 1e-5f);
        EXPECT_NEAR(p.options.reach, spots[side].radius, 1e-3f);
        expectNear(p.options.along, spots[side].normal);
        for (const Vec3f& v : {Vec3f{0, 0, 0}, Vec3f{3, 3, 9}, Vec3f{-4, 2, 1}}) expectNear(p.pose->apply(v), spots[side].pose.apply(v));

        // The head turned a quarter about z and moved: the brow with it.
        const auto turned = [](const Vec3f& v) { return Vec3f{-v.y, v.x, v.z}; };
        std::vector<Vec3f> points = head->points();
        for (Vec3f& q : points) q = turned(q) + Vec3f{0, 7, 0};
        const LinkedPlacement moved = placeLinkedGroom(link, grooms, std::make_shared<ScalpMesh>(head->withPoints(points)), "Y");
        for (const Vec3f& v : {Vec3f{0, 0, 0}, Vec3f{3, 3, 9}}) expectNear(moved.pose->apply(v), turned(spots[side].pose.apply(v)) + Vec3f{0, 7, 0});
        expectNear(moved.options.along, turned(spots[side].normal));
        // Longer brows in the asset: at the same place still.
        const LinkedPlacement longer = placeLinkedGroom(link, {brow("hair", 1.5f)}, head, "Y");
        expectNear(longer.pose->apply({3, 3, 9}), spots[side].pose.apply({3, 3, 9}));
        // Other faces: there is no place to find it by.
        EXPECT_THROW(placeLinkedGroom(link, grooms, ball(), "Y"), std::runtime_error);
    }
}

TEST_F(GroomLinks, SetDownInAZUpSceneAndUpdatedInAYUpOne) {
    const std::vector<GroomFile> grooms = {brow("hair")};
    const GroomAsset asset = save(grooms);
    const MeshPtr head = otherBall();
    const auto toZ = [](const Vec3f& v) { return Vec3f{v.x, -v.z, v.y}; };
    std::vector<Vec3f> points = head->points();
    for (Vec3f& p : points) p = toZ(p);
    const auto headZ = std::make_shared<ScalpMesh>(head->withPoints(points));
    GroomPlacing placing(grooms, headZ, "Z");
    placing.put(toZ(Vec3f{5, 1, 0} + Vec3f{0.3f, 0.2f, 0.9f}.normalized() * 20.0f));
    placing.placer().setTurn(20.0f);
    const GroomPlacing::Spot spot = placing.spots()[0];
    const GroomLink link = groomLinkTo(asset, grooms, 0, spot, *headZ, false, "Z");
    const LinkedPlacement z = placeLinkedGroom(link, grooms, headZ, "Z"), y = placeLinkedGroom(link, grooms, head, "Y");
    const Vec3f v{3, 3, 9};
    expectNear(z.pose->apply(toZ(v)), spot.pose.apply(toZ(v)));
    expectNear(toZ(y.pose->apply(v)), spot.pose.apply(toZ(v)));
    expectNear(toZ(y.options.along), spot.normal);
}

TEST_F(GroomLinks, ATransferIsDoneAgain) {
    const std::vector<GroomFile> grooms = {brow("hair")};
    const GroomAsset asset = save(grooms);
    const GroomLink own = groomLinkTo(asset, grooms, 0, "own");
    TransferOptions options;
    options.method = TransferMethod::MarkersAlign;
    for (const Vec3f& v : {Vec3f{0, 10, 0}, Vec3f{10, 0, 0}, Vec3f{0, 0, 10}}) {
        TransferMarker m;
        m.oldPoint = v;
        m.newPoint = v * 2.0f + Vec3f{5, 1, 0};
        options.markers.push_back(m);
    }
    options.markers = snapTransferMarkers(options.markers, *ball(), *otherBall());
    const GroomLink link = groomLinkFromJson(groomLinkToJson(movedGroomLink(own, options, *ball(), grooms, "Y")));
    LinkedPlacement p = placeLinkedGroom(link, grooms, otherBall(), "Y");
    EXPECT_EQ(p.options.method, TransferMethod::MarkersAlign);
    ASSERT_EQ(p.options.markers.size(), 3u);
    EXPECT_GE(p.options.markers[0].oldRoot.face, 0);
    // A scalp of other faces in the asset: the markers where they were, not on faces of the same number.
    GroomFile other = brow("hair");
    other.data.scalp = test::makeSphere(20, 40, 10.0f);
    p = placeLinkedGroom(link, {other}, otherBall(), "Y");
    EXPECT_LT(p.options.markers[0].oldRoot.face, 0);
    // On another mesh already: not twice.
    EXPECT_THROW(movedGroomLink(link, options, *otherBall(), grooms, "Y"), std::invalid_argument);
    // By the closest point, only from where the library has it.
    options = {};
    EXPECT_NO_THROW(movedGroomLink(own, options, *ball(), grooms, "Y"));
    std::vector<Vec3f> points = ball()->points();
    for (Vec3f& q : points) q.x += 3.0f;
    EXPECT_THROW(movedGroomLink(own, options, ball()->withPoints(points), grooms, "Y"), std::invalid_argument);
}

TEST_F(GroomLinks, AFittedGroomIsUpdatedOnAMeshTurnedSince) {
    const std::vector<GroomFile> grooms = {brow("hair")};
    const GroomAsset asset = save(grooms);
    const MeshPtr head = otherBall();
    const GroomLink link = groomLinkTo(asset, grooms, 0, "bounds", head.get(), "Y");
    EXPECT_GE(link.lay.size(), 6u);
    const GroomAsset saved = save(grooms, asset.path);
    const auto guides = [](const GroomFile& f) {
        GuideHierarchy h = GuideHierarchy::fromJson(f.data.hierarchyJson);
        h.setScale(static_cast<float>(groomFileScale(f.data)));
        h.evaluate(f.data.scalp.get());
        return h.flatten();
    };
    const GuideSet before = guides(update(inScene(link, head), saved));
    // Lying down, half as big again, elsewhere: by its box alone the groom would stand up on it.
    const auto moved = [](const Vec3f& v) { return Vec3f{v.x, -v.z, v.y} * 1.5f + Vec3f{-20, 3, 4}; };
    std::vector<Vec3f> points = head->points();
    for (Vec3f& p : points) p = moved(p);
    const auto lying = std::make_shared<ScalpMesh>(head->withPoints(points));
    const GroomFile updated = update(inScene(link, lying), saved);
    const GuideSet after = guides(updated);
    ASSERT_EQ(after.guides().size(), before.guides().size());
    for (std::size_t i = 0; i < after.guides().size(); ++i) {
        expectNear(after.guides()[i].points.front(), moved(before.guides()[i].points.front()), 0.02f);
        expectNear(after.guides()[i].points.back(), moved(before.guides()[i].points.back()), 0.05f);
    }
    for (std::size_t i = 0; i < points.size(); ++i) expectNear(updated.data.scalp->points()[i], points[i], 0.0f);
}

TEST_F(GroomLinks, AControlSetInTheSceneIsKept) {
    GroomFile g = brow("hair");
    g.data.controls = {{"length", 1.0f}, {"curl", 0.2f}, {"frizz", 0.5f}};
    const GroomAsset asset = save({g});
    const GroomLink link = groomLinkFromJson(groomLinkToJson(groomLinkTo(asset, {g}, 0, "own")));
    g.data.controls = {{"length", 2.0f}, {"curl", 0.4f}, {"shine", 0.1f}};
    const GroomAsset saved = save({g}, asset.path);
    GroomFile now = inScene(link, ball());
    now.name = "herHair";
    now.data.controls = {{"length", 1.0f}, {"curl", 0.9f}, {"frizz", 0.7f}};
    const GroomFile updated = update(now, saved);
    EXPECT_EQ(updated.name, "herHair");
    EXPECT_EQ(updated.data.controls, (std::map<std::string, float>{{"length", 2.0f}, {"curl", 0.9f}, {"shine", 0.1f}}));
    EXPECT_EQ(groomLinkFromJson(updated.link).controls, g.data.controls);
}

TEST_F(GroomLinks, AnUpdateIsTheAssetsGroomOnTheMeshItIsOn) {
    const std::vector<GroomFile> grooms = {brow("hair")};
    const GroomAsset asset = save(grooms);
    const MeshPtr head = otherBall();
    GroomPlacing placing(grooms, head, "Y");
    placing.put(Vec3f{5, 1, 0} + Vec3f{0.3f, 0.2f, 0.9f}.normalized() * 20.0f);
    placing.placer().setSize(1.5f);
    const GroomLink link = groomLinkTo(asset, grooms, 0, placing.spots()[0], *head, false, "Y");
    GroomFile newer = brow("hair", 2.0f);
    newer.data.scalp = std::make_shared<ScalpMesh>(*ball());
    const GroomAsset saved = save({newer}, asset.path);
    ASSERT_EQ(state(link), GroomLinkState::Update);

    const GroomFile updated = update(inScene(link, head), saved);
    const GroomLink now = groomLinkFromJson(updated.link);
    EXPECT_EQ(state(now), GroomLinkState::Current);
    EXPECT_EQ(now.at.face, link.at.face);
    EXPECT_EQ(updated.data.scalp->topologyFingerprint(), head->topologyFingerprint());
    GuideHierarchy h = GuideHierarchy::fromJson(updated.data.hierarchyJson);
    h.setScale(static_cast<float>(groomFileScale(updated.data)));
    h.evaluate(updated.data.scalp.get());
    ASSERT_EQ(h.guides().size(), 4u);
    const GuideSet shown = h.flatten();
    for (const Guide& g : shown.guides()) {  // twice the hair, on the brow's place
        EXPECT_NEAR((g.points.back() - g.points.front()).length(), 2.0f * 2.0f * 1.5f, 0.1f);
        EXPECT_LT((g.points.front() - placing.spots()[0].point).length(), placing.spots()[0].radius * 1.2f);
    }
    // On its own mesh: as it is in the asset.
    const GroomFile same = update(inScene(groomLinkTo(saved, {newer}, 0, "own"), ball()), saved);
    EXPECT_EQ(same.data.hierarchyJson, readGroomFiles(saved.path).at(0).data.hierarchyJson);
}

}  // namespace
}  // namespace groomlab
