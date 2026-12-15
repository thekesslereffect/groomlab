// SPDX-License-Identifier: Apache-2.0
// The groom library (groom_library.h): assets saved, found, changed and brought in.

#include <gtest/gtest.h>

#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <string>

#include <nlohmann/json.hpp>

#include "groomlab/groom_library.h"
#include "groomlab/groom_package.h"
#include "groomlab/groom_transfer.h"
#include "groomlab/guide_hierarchy.h"
#include "groomlab/guide_set.h"
#include "test_helpers.h"

namespace groomlab {
namespace {

namespace fs = std::filesystem;
using json = nlohmann::json;

void setEnv(const char* name, const std::string& value) {
#ifdef _WIN32
    _putenv_s(name, value.c_str());
#else
    if (value.empty()) unsetenv(name);
    else setenv(name, value.c_str(), 1);
#endif
}

void put(const fs::path& path, const std::string& text) {
    fs::create_directories(path.parent_path());
    std::ofstream(path, std::ios::binary) << text;
}

std::string get(const fs::path& path) {
    std::ifstream in(path, std::ios::binary);
    return std::string(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>());
}

class GroomLibrary : public ::testing::Test {
protected:
    void SetUp() override {
        root = fs::temp_directory_path() / (std::string("groomlab_library_") + ::testing::UnitTest::GetInstance()->current_test_info()->name());
        fs::remove_all(root);
        fs::create_directories(root);
        setEnv("GROOMLAB_USER_GROOMS", (root / "user").generic_string());
        setEnv("GROOMLAB_LIBRARY_PATH", "");
    }
    void TearDown() override {
        setEnv("GROOMLAB_USER_GROOMS", "");
        setEnv("GROOMLAB_LIBRARY_PATH", "");
        std::error_code ec;
        fs::remove_all(root, ec);
    }

    // A groom on a one triangle scalp, its graph reading an image (none: a graph without nodes).
    GroomFile groom(const std::string& name, const std::string& image = {}, float size = 1.0f) const {
        GroomFile g;
        g.name = name;
        g.source = "C:/secret/scene.ma|hair";
        g.searchPaths = {(root / "project").generic_string()};
        g.data.scalp = std::make_shared<ScalpMesh>(std::vector<Vec3f>{{0, 0, 0}, {size, 0, 0}, {0, 0, size}}, std::vector<ScalpMesh::Triangle>{{0, 1, 2}});
        json graph = {{"nodes", json::array()}, {"links", json::array()}, {"output", ""}};
        if (!image.empty()) {
            graph["nodes"].push_back({{"name", "scatter"}, {"type", "Scatter"}, {"params", {{"densityMap", {{"texture", image}}}}}});
            graph["output"] = "scatter";
        }
        g.data.graphJson = graph.dump();
        return g;
    }
    GroomAsset save(const std::string& name, const std::vector<std::string>& tags = {}, const std::string& over = {}, const std::string& kind = "groom") {
        const std::string staged = beginGroomAssetSave(name, {}, over);
        writeGroomsToFile(staged, {groom("hair")});
        return finishGroomAssetSave(staged, {name, kind, tags}, over);
    }
    fs::path root;
};

TEST_F(GroomLibrary, SavesAnAssetInItsOwnFolder) {
    const std::string staged = beginGroomAssetSave("Long Curls!");
    EXPECT_TRUE(listGroomAssets(groomLibraryDirs()).empty());  // (not before it is finished)
    writeGroomsToFile(staged, {groom("hair"), groom("brows")});
    put(fs::u8path(groomAssetPicturePath(staged)), "picture");
    const GroomAsset a = finishGroomAssetSave(staged, {"Long Curls!", "groom", {"Curly", " long "}});
    EXPECT_EQ(a.path, (root / "user" / "Long_Curls_" / "Long_Curls_.groom").generic_string());
    EXPECT_EQ(a.name, "Long Curls!");
    EXPECT_EQ(a.tags, (std::vector<std::string>{"curly", "long"}));
    EXPECT_EQ(a.grooms, (std::vector<std::string>{"hair", "brows"}));
    EXPECT_TRUE(a.ownFolder);
    EXPECT_FALSE(a.previous);
    EXPECT_EQ(get(fs::u8path(a.picture)), "picture");
    EXPECT_EQ(readGroomFiles(a.path).size(), 2u);
    ASSERT_EQ(listGroomAssets(groomLibraryDirs()).size(), 1u);
    EXPECT_FALSE(fs::exists(fs::u8path(staged).parent_path()));
}

TEST_F(GroomLibrary, AnAssetStandsAlone) {
    // An image the graph reads, through the project's search path, and one that is not there.
    put(root / "project" / "maps" / "density.png", "density");
    const std::string staged = beginGroomAssetSave("a");
    GroomFile g = groom("hair", "maps/density.png");
    g.referencePhotos = R"([{"name": "me", "image": "C:/me.jpg"}])";
    g.scalpCache.file = "C:/shots/head.abc";
    writeGroomsToFile(staged, {g, groom("brows", (root / "gone.png").generic_string())});
    std::vector<std::string> warnings;
    const GroomAsset a = finishGroomAssetSave(staged, {"a"}, {}, &warnings);
    ASSERT_EQ(warnings.size(), 1u);
    EXPECT_NE(warnings[0].find("gone.png"), std::string::npos);
    fs::remove_all(root / "project");

    const std::string text = get(fs::u8path(a.path));
    for (const char* secret : {"secret", "searchPaths", "me.jpg", "head.abc"}) EXPECT_EQ(text.find(secret), std::string::npos) << secret;
    const json file = json::parse(text);
    const std::string stored = file["graph"]["nodes"][0]["params"]["densityMap"]["texture"];
    EXPECT_TRUE(fs::u8path(stored).is_relative()) << stored;
    EXPECT_EQ(get(fs::u8path(a.path).parent_path() / fs::u8path(stored)), "density");
}

TEST_F(GroomLibrary, SavingOverKeepsThePreviousVersion) {
    const GroomAsset first = save("Bob", {"short"});
    put(fs::u8path(groomAssetPicturePath(first.path)), "old picture");
    const std::string staged = beginGroomAssetSave({}, {}, first.path);
    writeGroomsToFile(staged, {groom("new")});
    const GroomAsset second = finishGroomAssetSave(staged, {}, first.path);
    EXPECT_EQ(second.path, first.path);
    EXPECT_EQ(second.name, "Bob");  // (its name, tags and picture where none are given)
    EXPECT_EQ(second.tags, first.tags);
    EXPECT_EQ(get(fs::u8path(second.picture)), "old picture");
    EXPECT_TRUE(second.previous);
    EXPECT_EQ(second.grooms, std::vector<std::string>{"new"});
    EXPECT_EQ(listGroomAssets(groomLibraryDirs()).size(), 1u);

    const GroomAsset back = restorePreviousGroomAsset(first.path);
    EXPECT_EQ(back.grooms, std::vector<std::string>{"hair"});
    EXPECT_TRUE(back.previous);
    EXPECT_EQ(restorePreviousGroomAsset(first.path).grooms, std::vector<std::string>{"new"});
}

TEST_F(GroomLibrary, AFailedSaveLeavesTheLibraryAsItWas) {
    const GroomAsset first = save("Bob");
    const std::string staged = beginGroomAssetSave({}, {}, first.path);
    put(fs::u8path(staged), "not a groom");
    EXPECT_THROW(finishGroomAssetSave(staged, {}, first.path), std::runtime_error);
    EXPECT_EQ(readGroomAsset(first.path).grooms, first.grooms);
    EXPECT_FALSE(readGroomAsset(first.path).previous);
    EXPECT_FALSE(fs::exists(fs::u8path(staged).parent_path()));
    cancelGroomAssetSave(first.path);  // (an asset is no save in progress)
    EXPECT_TRUE(fs::exists(fs::u8path(first.path)));
    EXPECT_THROW(beginGroomAssetSave("  "), std::runtime_error);
}

TEST_F(GroomLibrary, TwoAssetsOfOneNameKeepBoth) {
    const GroomAsset a = save("Bob"), b = save("Bob");
    EXPECT_NE(a.path, b.path);
    EXPECT_EQ(b.name, "Bob");
    EXPECT_EQ(listGroomAssets(groomLibraryDirs()).size(), 2u);
}

TEST_F(GroomLibrary, ListsFilesPutThereByHand) {
    put(root / "user" / "shared" / "fringe.groom", "{}");
    put(root / "user" / "groomlab" / "x" / "not_me.groom", "{}");
    const std::vector<GroomAsset> all = listGroomAssets(groomLibraryDirs());
    ASSERT_EQ(all.size(), 1u);
    EXPECT_EQ(all[0].name, "fringe");
    EXPECT_FALSE(all[0].ownFolder);
    EXPECT_THROW(beginGroomAssetSave({}, {}, all[0].path), std::runtime_error);
    EXPECT_EQ(editGroomAsset(all[0].path, "Fringe", {"bangs"}).tags, std::vector<std::string>{"bangs"});  // named and tagged all the same
    removeGroomAsset(all[0].path);
    EXPECT_TRUE(listGroomAssets(groomLibraryDirs()).empty());
    EXPECT_TRUE(fs::exists(root / "user" / "shared" / ".removed" / "fringe" / "fringe.groom"));
}

TEST_F(GroomLibrary, SearchesByWordsTagsAndKind) {
    const GroomAsset curls = save("Long Curls", {"female", "long"});
    save("Buzz Cut", {"male", "short"});
    save("Head", {"male"}, {}, "scalp");
    setGroomAssetFavorite(curls.path, true);
    const std::vector<GroomAsset> all = listGroomAssets(groomLibraryDirs());
    ASSERT_EQ(all.size(), 3u);
    EXPECT_EQ(all[0].name, "Buzz Cut");
    auto found = [&](const GroomAssetFilter& f) {
        std::string out;
        for (const GroomAsset& a : filterGroomAssets(all, f)) out += a.name + ";";
        return out;
    };
    GroomAssetFilter f;
    f.text = "CURL fem";
    EXPECT_EQ(found(f), "Long Curls;");
    f.text = "curl short";
    EXPECT_EQ(found(f), "");
    f = {};
    f.kind = "scalp";
    EXPECT_EQ(found(f), "Head;");
    f = {};
    f.tag = "male";
    EXPECT_EQ(found(f), "Buzz Cut;Head;");  // (a whole tag: not "female")
    f = {};
    f.favorites = true;
    EXPECT_EQ(found(f), "Long Curls;");
    EXPECT_EQ(groomAssetTags(all).front(), "male");
    EXPECT_EQ(parseGroomAssetTags("Short, curly hair; short,,"), (std::vector<std::string>{"curly hair", "short"}));
}

TEST_F(GroomLibrary, RemovedAssetsAreKeptAside) {
    const GroomAsset a = save("Bob");
    save("Bob", {}, a.path);
    setGroomAssetFavorite(a.path, true);
    const std::string at = removeGroomAsset(a.path);
    EXPECT_TRUE(fs::exists(fs::u8path(at) / "Bob.groom"));
    EXPECT_TRUE(listGroomAssets(groomLibraryDirs()).empty());
    const GroomAsset again = save("Bob");
    EXPECT_EQ(again.path, a.path);
    EXPECT_FALSE(again.favorite);
    EXPECT_FALSE(again.previous);  // (not the removed one's)
}

TEST_F(GroomLibrary, FoldersAreAddedAndListedOnce) {
    const std::string share = (root / "share").generic_string();
    setGroomLibraryFolders({share, share, ""});
    setEnv("GROOMLAB_LIBRARY_PATH", share);
    EXPECT_EQ(groomLibraryDirs(), (std::vector<std::string>{(root / "user").generic_string(), share}));
    const std::string staged = beginGroomAssetSave("Shared", share);
    writeGroomsToFile(staged, {groom("hair")});
    EXPECT_EQ(finishGroomAssetSave(staged, {"Shared"}).folder, share);
    EXPECT_EQ(listGroomAssets(groomLibraryDirs()).size(), 1u);
}

TEST_F(GroomLibrary, GroomsOfOneHeadShareItsScalp) {
    EXPECT_EQ(sharedGroomScalps({groom("hair"), groom("tail", {}, 2.0f), groom("brows")}), (std::vector<int>{0, 1, 0}));
}

TEST_F(GroomLibrary, GuidesFollowTheScalpTheyWereSavedOn) {
    // Guides given as curves and saved before anything evaluated them (Blender's set_guides).
    GroomFile g = groom("tuft");
    GuideHierarchy h;
    const GuideId id = h.addGuide(h.addGroup("guides"), {{0.2f, 0, 0.2f}, {0.2f, 1, 0.2f}});
    g.data.hierarchyJson = h.toJson();
    const std::string staged = beginGroomAssetSave("Tuft");
    writeGroomFile(staged, g);
    const GroomFile saved = readGroomFiles(finishGroomAssetSave(staged, {"Tuft", "groom", {}}).path).at(0);
    std::vector<Vec3f> moved = saved.data.scalp->points();
    for (Vec3f& p : moved) p = p + Vec3f{10, 0, 0};
    const ScalpMesh there = saved.data.scalp->withPoints(moved);
    GuideHierarchy after = GuideHierarchy::fromJson(saved.data.hierarchyJson);
    after.evaluate(&there);
    EXPECT_NEAR(after.guide(id)->points.front().x, 10.2f, 1e-3f);
    EXPECT_NEAR(after.guide(id)->points.back().y, 1.0f, 1e-3f);
}

TEST_F(GroomLibrary, AGroomBroughtInStandsWithoutTheLibrary) {
    put(root / "density.png", "density");
    const std::string staged = beginGroomAssetSave("a");
    GroomFile g = groom("hair", (root / "density.png").generic_string());
    g.data.maps["length"] = {"texture", (root / "density.png").generic_string(), 1};
    writeGroomFiles(staged, {g});
    const GroomAsset a = finishGroomAssetSave(staged, {"a"});
    const std::string maps = (root / "shot" / "masks").generic_string(), files = (root / "shot" / "files").generic_string();

    // A scene not saved yet keeps whole paths; a saved one paths from its folder.
    for (const std::string& base : {std::string(), root.generic_string()}) {
        GroomFile in = readGroomFiles(a.path).at(0);
        std::vector<std::string> warnings;
        takeGroomFiles(in, maps, files, base, &warnings);
        EXPECT_TRUE(warnings.empty());
        const std::string image = json::parse(in.data.graphJson)["nodes"][0]["params"]["densityMap"]["texture"];
        for (const std::string& stored : {image, in.data.maps.at("length").texture}) {
            EXPECT_EQ(fs::u8path(stored).is_relative(), !base.empty()) << stored;
            EXPECT_EQ(get(base.empty() ? fs::u8path(stored) : root / fs::u8path(stored)), "density") << stored;
            EXPECT_EQ(stored.find("user"), std::string::npos) << stored;  // (not the library's own file)
        }
        EXPECT_EQ(in.directory, base);
    }
    // A file that is gone is said, and the groom comes in all the same.
    GroomFile gone = groom("hair", "gone.png");
    std::vector<std::string> warnings;
    takeGroomFiles(gone, maps, files, {}, &warnings);
    EXPECT_EQ(warnings.size(), 1u);
    EXPECT_TRUE(gone.source.empty() && gone.searchPaths.empty());
}

TEST_F(GroomLibrary, AScalpMovesWithWhatLiesOnIt) {
    const GroomFile g = groom("tuft");
    auto posed = std::make_shared<ScalpMesh>(*g.data.scalp);
    posed->setRestPoints({{0, 0, 0}, {2, 0, 0}, {0, 0, 2}});
    GuideHierarchy h;
    const GuideId id = h.addGuide(h.addGroup("guides"), {{0.2f, 0, 0.2f}, {0.2f, 1, 0.2f}});
    auto flat = std::make_shared<GuideSet>();
    flat->guides().push_back({});
    flat->guides().back().points = {{0.1f, 0, 0.1f}, {0.1f, 1, 0.1f}};
    const MovedScalp out = movedScalp(*posed, h.toJson(), flat, [](const Vec3f& p) { return p * 2.0f + Vec3f{10, 0, 0}; });
    EXPECT_FALSE(out.scalp->hasRest());
    EXPECT_EQ(out.scalp->points()[1].x, 12.0f);
    GuideHierarchy after = GuideHierarchy::fromJson(out.hierarchyJson);
    after.evaluate(out.scalp.get());
    EXPECT_NEAR(after.guide(id)->points.front().x, 10.4f, 1e-3f);
    EXPECT_NEAR(out.guides->guides()[0].points[1].y, 2.0f, 1e-6f);
    EXPECT_NEAR(flat->guides()[0].points[1].y, 1.0f, 1e-6f);  // (the asset's own stay)
}

TEST(GroomAssetPlacement, AsksForMarkersWhereBoundsWouldMiss) {
    const Vec3f o{0, 0, 0}, head{18, 25, 22};
    EXPECT_EQ(groomAssetPlacement(true, o, head, o, {60, 180, 30}), "same");
    EXPECT_EQ(groomAssetPlacement(false, o, head, {5, 5, 5}, {45, 52, 50}), "bounds");  // a bigger head elsewhere
    EXPECT_EQ(groomAssetPlacement(false, o, head, o, {60, 180, 30}), "markers");         // a whole body
    EXPECT_EQ(groomAssetPlacement(false, o, {10, 0, 10}, o, {2, 0, 2}), "bounds");       // two flat squares
    EXPECT_EQ(groomAssetPlacement(false, o, head, o, o), "markers");
}

TEST(GroomAssetView, LooksAtTheHairFromItsSide) {
    const Vec3f lo{-10, -10, -10}, hi{10, 10, 10};
    const GroomAssetView whole = groomAssetView(lo, hi, lo, hi, "Y", 35.0f);
    EXPECT_GT(whole.eye.z, 10.0f);
    EXPECT_GT(whole.eye.y, 0.0f);
    EXPECT_LT(groomAssetView(lo, hi, lo, hi, "Z", 35.0f).eye.y, -10.0f);
    // A patch at the back: seen from behind, closer.
    const GroomAssetView patch = groomAssetView({-2, -2, -11}, {2, 2, -8}, lo, hi, "Y", 35.0f);
    EXPECT_LT(patch.eye.z, -11.0f);
    EXPECT_LT((patch.eye - patch.target).length(), (whole.eye - whole.target).length());
    // No hair: the scalp. Any size looks the same.
    const GroomAssetView bare = groomAssetView({1, 1, 1}, {-1, -1, -1}, lo, hi, "Y", 35.0f);
    EXPECT_FLOAT_EQ(bare.eye.z, whole.eye.z);
    const GroomAssetView small = groomAssetView(lo * 0.01f, hi * 0.01f, lo * 0.01f, hi * 0.01f, "Y", 35.0f);
    EXPECT_NEAR(small.eye.z * 100.0f, whole.eye.z, 1e-2f);
}

}  // namespace
}  // namespace groomlab
