// SPDX-License-Identifier: Apache-2.0
// GroomLab > Groom Library... in the app (library_window.h, main_window_library.cpp): a groom and a
// scalp saved with their pictures, found, and added to other documents: on their own scalp, on the
// mesh they were made on, on another head; an eyebrow set down by hand and mirrored. The library is
// a folder of the test's own. Maya's test_library.py and Blender's test_addon_library.py are the
// same there.

#include <algorithm>
#include <cstdlib>
#include <filesystem>

#include <QCheckBox>
#include <QComboBox>
#include <QCoreApplication>
#include <QImage>
#include <QLabel>
#include <QLineEdit>
#include <QKeyEvent>
#include <QListWidget>
#include <QMenu>
#include <QMouseEvent>
#include <QPushButton>
#include <QToolButton>

#include <gtest/gtest.h>

#include "app_actions.h"
#include "glass.h"
#include "groom_document.h"
#include "groomlab/groom_library.h"
#include "groomlab/guide_hierarchy.h"
#include "library_placing.h"
#include "library_window.h"
#include "main_window.h"
#include "offscreen.h"
#include "renderer.h"
#include "transfer_window.h"
#include "viewport.h"

namespace groomlab::app {
namespace {

namespace fs = std::filesystem;

QString qs(const std::string& s) { return QString::fromStdString(s); }

class AppLibrary : public ::testing::Test {
protected:
    void SetUp() override {
        const std::string test = ::testing::UnitTest::GetInstance()->current_test_info()->name();
        folder_ = fs::temp_directory_path() / ("groomlab_app_library_" + test);
        fs::remove_all(folder_);
        fs::create_directories(folder_);
        qputenv("GROOMLAB_USER_GROOMS", qs((folder_ / "grooms").u8string()).toUtf8());
        qputenv("GROOMLAB_LIBRARY_PATH", QByteArray());
        if (MainWindow::sampleMeshFile(QStringLiteral("nika")).isEmpty()) GTEST_SKIP() << "no sample meshes";
    }
    void TearDown() override {
        qunsetenv("GROOMLAB_USER_GROOMS");
        qunsetenv("GROOMLAB_LIBRARY_PATH");
        std::error_code ec;
        fs::remove_all(folder_, ec);
    }

    template <class T>
    static T* part(QWidget* window, const char* name) {
        T* found = window->findChild<T*>(QLatin1String(name));
        EXPECT_TRUE(found) << name;
        return found;
    }
    static void press(QWidget* window, const char* name) { part<QPushButton>(window, name)->click(); }
    // Add to Document on the mesh it goes on: in its place from the start, left there.
    static void addInPlace(MainWindow& window, LibraryWindow* library) {
        library->run("library.add");
        ASSERT_TRUE(window.libraryPlacing()) << library->status().toStdString();
        EXPECT_NE(window.libraryPlacing()->placing().way(), "hand");
        press(library, "libraryPlaceDone");
        EXPECT_FALSE(window.libraryPlacing());
    }

    static void grab(QWidget* window, const char* name) {
        const char* to = std::getenv("GROOMLAB_APP_GRAB");
        if (!to) return;
        window->show();
        QCoreApplication::processEvents();
        window->grab().save(QString::fromUtf8(to) + QLatin1Char('/') + QLatin1String(name) + QStringLiteral(".png"));
    }

    // The library window's Save Groom..., its card filled in and saved.
    static void save(LibraryWindow* library, const char* name, const char* tags = "", bool others = false) {
        library->run("library.saveGroom");
        ASSERT_TRUE(part<QFrame>(library, "libraryCard")->isVisibleTo(library)) << library->status().toStdString();
        part<QLineEdit>(library, "libraryName")->setText(QLatin1String(name));
        part<QLineEdit>(library, "libraryTags")->setText(QLatin1String(tags));
        if (others) part<QCheckBox>(library, "libraryOthers")->setChecked(true);
        press(library, "librarySave");
        ASSERT_FALSE(part<QFrame>(library, "libraryCard")->isVisibleTo(library)) << library->status().toStdString();
    }

    // Its picture: square, of something, on nothing, its edges soft.
    static void expectPicture(const GroomAsset& asset, bool closeUp = false) {
        const QImage image(qs(asset.picture));
        ASSERT_EQ(image.size(), QSize(kGroomAssetPictureSize, kGroomAssetPictureSize)) << asset.name;
        if (const char* to = std::getenv("GROOMLAB_APP_GRAB")) image.save(QString::fromUtf8(to) + QStringLiteral("/picture_%1.png").arg(qs(asset.name)));
        std::size_t there = 0, soft = 0;
        double light = 0.0;
        for (int y = 0; y < image.height(); ++y) {
            for (int x = 0; x < image.width(); ++x) {
                const QColor c = image.pixelColor(x, y);
                there += c.alpha() > 127;
                soft += c.alpha() > 25 && c.alpha() < 230;
                light += c.alpha() > 127 ? c.lightnessF() : 0.0;
            }
        }
        const double all = static_cast<double>(image.width()) * image.height();
        EXPECT_GT(static_cast<double>(there) / all, 0.1) << asset.name;
        EXPECT_GT(light / static_cast<double>(there), 0.05) << asset.name;  // (lit)
        if (closeUp) return;  // (the scalp round a patch fills the picture)
        EXPECT_LT(static_cast<double>(there) / all, 0.95) << asset.name;
        EXPECT_GT(soft, 200u) << asset.name;
        EXPECT_EQ(image.pixelColor(0, 0).alpha(), 0) << asset.name;
    }

    static std::vector<Vec3f> roots(GroomDocument& groom) {
        const StrandsPtr hair = groom.fullDensityStrands();
        std::vector<Vec3f> out;
        for (std::size_t i = 0; hair && i < hair->strandCount(); ++i) out.push_back(hair->positions()[hair->offsets()[i]]);
        return out;
    }
    static Vec3f middle(const std::vector<Vec3f>& points) {
        Vec3f sum{0, 0, 0};
        for (const Vec3f& p : points) sum = sum + p;
        return points.empty() ? sum : sum * (1.0f / static_cast<float>(points.size()));
    }
    static float reach(const std::vector<Vec3f>& points) {
        const Vec3f m = middle(points);
        float r = 0.0f;
        for (const Vec3f& p : points) r = std::max(r, (p - m).length());
        return r;
    }
    static float size(const ScalpMesh& mesh) { return reach(mesh.points()); }

    // A document of a few guides close together on the front of a head, hair round them alone.
    static void brow(MainWindow& window, Vec3f* at) {
        ASSERT_TRUE(window.addSampleMesh(QStringLiteral("nika")));
        GroomDocument* doc = window.document();
        const std::vector<Vec3f> points = doc->file().data.scalp->points();
        const Vec3f m = middle(points);
        const float unit = size(*doc->file().data.scalp) / 100.0f;
        *at = points.front();
        float best = 1e30f;
        for (const Vec3f& p : points) {
            if (p.z < m.z) continue;
            const float dx = p.x - (m.x + 25.0f * unit), dy = p.y - (m.y + 20.0f * unit);
            if (dx * dx + dy * dy < best) best = dx * dx + dy * dy, *at = p;
        }
        const Vec3f spot = *at;
        ASSERT_EQ(doc->editGuides("brow", [&](GuideHierarchy& h) {
            const GroupId group = h.groups().empty() ? h.addGroup("brow") : h.groups().front().id;
            for (int i = 0; i < 5; ++i) {
                for (int j = 0; j < 2; ++j) {
                    std::vector<Vec3f> guide;
                    for (int k = 0; k < 4; ++k) {
                        guide.push_back(spot + Vec3f{2.0f * static_cast<float>(i), 1.5f * static_cast<float>(j), 0.0f} * unit +
                                        Vec3f{1.0f, 0.4f, 0.8f} * (static_cast<float>(k) * unit));
                    }
                    h.addGuide(group, guide);
                }
            }
        }), "");
        ASSERT_TRUE(window.applyPreset(QStringLiteral("hair_basics"))) << window.lastReport().toStdString();
        ASSERT_EQ(doc->editGraph("brow", [](nlohmann::json& graph) {
            for (nlohmann::json& n : graph["nodes"]) {
                if (n["type"] == "Scatter") {
                    n["params"]["guideRadius"] = 2.0;
                    bool fed = false;
                    for (const nlohmann::json& c : graph["connections"]) fed = fed || (c["to"] == n["name"] && c["input"] == "guides");
                    if (!fed) graph["connections"].push_back({{"from", "guides"}, {"to", n["name"]}, {"input", "guides"}});
                }
            }
        }), "");
        ASSERT_GT(roots(*doc).size(), 20u);
        ASSERT_LT(reach(roots(*doc)), 30.0f * unit);
    }

    fs::path folder_;
};

TEST_F(AppLibrary, GroomsAndScalpsSavedFoundAndAdded) {
    std::size_t hairs = 0;
    {
        MainWindow window;
        LibraryWindow* library = window.openLibrary();
        EXPECT_TRUE(library->shownNames().isEmpty());
        EXPECT_FALSE(part<QPushButton>(library, "librarySaveGroom")->isEnabled());  // no document: nothing to save
        EXPECT_FALSE(part<QPushButton>(library, "libraryAdd")->isEnabled());
        grab(library, "library_empty");
        ASSERT_TRUE(window.addSampleMesh(QStringLiteral("nika")));
        ASSERT_TRUE(window.applyPreset(QStringLiteral("hair_basics")));
        hairs = roots(*window.document()).size();
        ASSERT_GT(hairs, 100u);
        library->run("library.saveGroom");
        grab(library, "library_save");
        save(library, "Long Curls", "Curly, soft");
        EXPECT_EQ(library->shownNames(), QStringList{QStringLiteral("Long Curls")});
        ASSERT_TRUE(library->current());
        EXPECT_EQ(library->current()->tags, (std::vector<std::string>{"curly", "soft"}));
        expectPicture(*library->current());
        EXPECT_EQ(window.groomCount(), 1);
        EXPECT_TRUE(window.document()->path().empty());  // the document itself stays unsaved

        library->run("library.saveScalp");
        part<QLineEdit>(library, "libraryName")->setText(QStringLiteral("Base Head"));
        press(library, "librarySave");
        ASSERT_TRUE(library->current()) << library->status().toStdString();
        EXPECT_EQ(library->current()->kind, "scalp");
        expectPicture(*library->current());

        // Found by name, tag and kind.
        EXPECT_EQ(library->shownNames(), (QStringList{QStringLiteral("Base Head"), QStringLiteral("Long Curls")}));
        part<QLineEdit>(library, "librarySearch")->setText(QStringLiteral("curl"));
        EXPECT_EQ(library->shownNames(), QStringList{QStringLiteral("Long Curls")});
        part<QLineEdit>(library, "librarySearch")->clear();
        library->setKind(QStringLiteral("scalp"));
        EXPECT_EQ(library->shownNames(), QStringList{QStringLiteral("Base Head")});
        library->setKind({});
        part<QToolButton>(library, "libraryTag_soft")->click();
        EXPECT_EQ(library->shownNames(), QStringList{QStringLiteral("Long Curls")});
        part<QToolButton>(library, "libraryTag_soft")->click();
        EXPECT_EQ(library->shownNames().size(), 2);
        ASSERT_TRUE(library->pick(QStringLiteral("Long Curls")));
        library->run("library.favorite");
        library->setKind(QStringLiteral("favorites"));
        EXPECT_EQ(library->shownNames(), QStringList{QStringLiteral("Long Curls")});
        library->setKind({});
        grab(library, "library_assets");

        // Saved over: the version before is kept, its name, tags and star stay.
        library->run("library.saveOver");
        ASSERT_TRUE(library->current()) << library->status().toStdString();
        EXPECT_TRUE(library->current()->previous);
        EXPECT_TRUE(library->current()->favorite);
        EXPECT_EQ(library->current()->name, "Long Curls");
        QMenu* menu = library->assetMenu();
        QStringList labels;
        for (const QAction* a : menu->actions()) labels << a->text();
        EXPECT_TRUE(labels.contains(QStringLiteral("Save Open Groom Over It"))) << labels.join('|').toStdString();
        delete menu;

        // A studio's folder looked into beside the user's own, and let go.
        const std::string share = (folder_ / "share").u8string();
        fs::create_directories(folder_ / "share");
        setGroomLibraryFolders({share});
        EXPECT_EQ(groomLibraryDirs().size(), 2u);
        library->run("library.dropFolder", false, groomLibraryFolders().front());
        EXPECT_EQ(groomLibraryDirs().size(), 1u);

        // The same mesh: exactly where it was, a second groom of the document on it.
        EXPECT_EQ(library->target().index, 0);
        addInPlace(window, library);
        ASSERT_EQ(window.groomCount(), 2) << library->status().toStdString();
        EXPECT_EQ(window.activeGroom(), 1);
        EXPECT_EQ(window.document()->name(), "Long_Curls");
        EXPECT_NEAR(static_cast<double>(roots(*window.document()).size()), static_cast<double>(hairs), 0.02 * static_cast<double>(hairs));
        EXPECT_LT((middle(roots(*window.groomAt(0))) - middle(roots(*window.groomAt(1)))).length(), 0.01f * size(*window.document()->file().data.scalp));

        // Both grooms as one asset.
        save(library, "Both", "", true);
        ASSERT_TRUE(library->current());
        EXPECT_EQ(library->current()->grooms.size(), 2u);
    }
    // In an empty document: the groom on its own scalp.
    MainWindow window;
    LibraryWindow* library = window.openLibrary();
    ASSERT_TRUE(library->pick(QStringLiteral("Long Curls")));
    EXPECT_FALSE(part<QLabel>(library, "libraryWhere")->text().isEmpty());
    library->run("library.add");
    ASSERT_EQ(window.groomCount(), 1) << library->status().toStdString();
    EXPECT_NEAR(static_cast<double>(roots(*window.document()).size()), static_cast<double>(hairs), 0.02 * static_cast<double>(hairs));
    EXPECT_TRUE(window.document()->path().empty());
    // A scalp: a new groom on it, which the groom goes on exactly.
    ASSERT_TRUE(library->pick(QStringLiteral("Base Head")));
    library->run("library.add");
    ASSERT_EQ(window.groomCount(), 2);
    EXPECT_EQ(window.document()->name(), "Base_Head");
    EXPECT_TRUE(window.document()->session().authoredHierarchy() == nullptr || window.document()->session().authoredHierarchy()->guides().empty());
    // The assets of several grooms, each a groom of the document.
    ASSERT_TRUE(library->pick(QStringLiteral("Both")));
    addInPlace(window, library);
    EXPECT_EQ(window.groomCount(), 4) << library->status().toStdString();
    // Removed: out of the library, its files kept.
    ASSERT_TRUE(library->pick(QStringLiteral("Both")));
    library->run("library.remove");
    EXPECT_FALSE(library->shownNames().contains(QStringLiteral("Both")));
    // The document saved and opened again: the grooms with it.
    const fs::path saved = folder_ / "doc" / "doc.groom";
    fs::create_directories(saved.parent_path());
    ASSERT_TRUE(window.saveTo(qs(saved.u8string()))) << window.lastReport().toStdString();
    MainWindow again;
    ASSERT_TRUE(again.openGroom(qs(saved.u8string())));
    EXPECT_EQ(again.groomCount(), 4);
}

TEST_F(AppLibrary, FittedToAnotherHead) {
    {
        MainWindow window;
        ASSERT_TRUE(window.addSampleMesh(QStringLiteral("nika")));
        ASSERT_TRUE(window.applyPreset(QStringLiteral("hair_basics")));
        save(window.openLibrary(), "Hair");
    }
    MainWindow window;
    ASSERT_TRUE(window.addSampleMesh(QStringLiteral("manny")));
    const MeshPtr head = window.document()->file().data.scalp;
    LibraryWindow* library = window.openLibrary();
    ASSERT_TRUE(library->pick(QStringLiteral("Hair")));
    library->run("library.add");
    if (window.libraryPlacing()) press(library, "libraryPlaceDone");  // (a head alike: fitted from the start)
    ASSERT_EQ(window.groomCount(), 2) << library->status().toStdString();
    if (library->status().contains(QStringLiteral("Remove it in the Outliner"))) {
        EXPECT_EQ(window.document()->file().data.scalp->topologyFingerprint(), head->topologyFingerprint());
        const std::vector<Vec3f> on = roots(*window.document());
        ASSERT_GT(on.size(), 100u);
        EXPECT_LT((middle(on) - middle(head->points())).length(), size(*head));
        EXPECT_FALSE(window.transferWindow() && window.transferWindow()->isVisible());
    } else {  // a head of another shape: the points to match, the mesh there already
        ASSERT_TRUE(window.transferWindow());
        EXPECT_TRUE(window.transferWindow()->isVisible());
    }
    grab(library, "library_fitted");
}

// A head of hair on the mesh it was made on: turned there by hand, all of it still there.
TEST_F(AppLibrary, TurnedOnItsOwnHead) {
    std::size_t hairs = 0;
    {
        MainWindow window;
        ASSERT_TRUE(window.addSampleMesh(QStringLiteral("nika")));
        ASSERT_TRUE(window.applyPreset(QStringLiteral("hair_basics")));
        hairs = roots(*window.document()).size();
        save(window.openLibrary(), "Hair");
    }
    MainWindow window;
    ASSERT_TRUE(window.addSampleMesh(QStringLiteral("nika")));
    LibraryWindow* library = window.openLibrary();
    ASSERT_TRUE(library->pick(QStringLiteral("Hair")));
    library->run("library.add");
    ASSERT_TRUE(window.libraryPlacing()) << library->status().toStdString();
    EXPECT_EQ(window.libraryPlacing()->placing().way(), "same");
    emit part<ValueSlider>(library, "libraryPlaceTurn")->valueChanged(20.0);
    EXPECT_EQ(window.libraryPlacing()->placing().way(), "hand");
    grab(library, "library_turned");
    press(library, "libraryPlaceDone");
    ASSERT_EQ(window.groomCount(), 2) << library->status().toStdString();
    EXPECT_NEAR(static_cast<double>(roots(*window.document()).size()), static_cast<double>(hairs), 0.02 * static_cast<double>(hairs));
}

// A linked groom: its hair is the library's; its original changed as a document of its own and saved
// back, the groom updated, that undone, the link cut.
TEST_F(AppLibrary, LinkedGroomFollowsItsOriginal) {
    const auto strength = [](GroomDocument& g) {
        for (const nlohmann::json& n : g.graph()["nodes"]) {
            if (n["type"] == "Clump") return n["params"]["strength"].get<double>();
        }
        return -1.0;
    };
    const auto clump = [](GroomDocument& g) {
        for (const nlohmann::json& n : g.graph()["nodes"]) {
            if (n["type"] == "Clump") return n["name"].get<std::string>();
        }
        return std::string();
    };
    {
        MainWindow window;
        ASSERT_TRUE(window.addSampleMesh(QStringLiteral("nika")));
        ASSERT_TRUE(window.applyPreset(QStringLiteral("hair_basics")));
        save(window.openLibrary(), "Long Curls", "curly");
    }
    const QString scene = qs((folder_ / "shot" / "shot.groom").u8string());
    fs::create_directories(folder_ / "shot");
    MainWindow window;
    ASSERT_TRUE(window.addSampleMesh(QStringLiteral("nika")));
    ASSERT_TRUE(window.saveTo(scene));
    LibraryWindow* library = window.openLibrary();
    ASSERT_TRUE(library->pick(QStringLiteral("Long Curls")));
    EXPECT_FALSE(part<QFrame>(library, "libraryLinkCard")->isVisibleTo(library));
    part<QCheckBox>(library, "libraryLinked")->setChecked(true);
    addInPlace(window, library);
    ASSERT_EQ(window.groomCount(), 2) << library->status().toStdString();
    EXPECT_TRUE(library->status().contains(QStringLiteral("linked"))) << library->status().toStdString();
    ASSERT_EQ(window.libraryLinks().size(), 1u);
    EXPECT_EQ(window.libraryLinks()[0].state, GroomLinkState::Current);
    EXPECT_TRUE(part<QFrame>(library, "libraryLinkCard")->isVisibleTo(library));
    EXPECT_FALSE(part<QPushButton>(library, "library_update")->isEnabled());

    // Its hair is not edited here: not by a param, the graph, a brush or a map.
    GroomDocument* linked = window.document();
    const double was = strength(*linked);
    const std::string node = clump(*linked);
    EXPECT_NE(linked->setParam(node, "strength", 0.5), "");
    EXPECT_NE(linked->editGraph("nothing", [](nlohmann::json&) {}), "");
    EXPECT_NE(linked->editGuides("nothing", [](GuideHierarchy&) {}), "");
    EXPECT_NE(linked->createMap("density", "vertices", false, 1.0f, 64, {}), "");
    EXPECT_FALSE(linked->canUndo());
    EXPECT_EQ(strength(*linked), was);
    ASSERT_TRUE(window.saveTo(scene));

    // Its original: a document of its own, saved back by Save.
    press(library, "library_editOriginal");
    ASSERT_FALSE(window.libraryOriginal().isEmpty()) << window.lastReport().toStdString();
    EXPECT_EQ(window.groomCount(), 1);
    EXPECT_TRUE(window.windowTitle().contains(QStringLiteral("Editing Long Curls (library)"))) << window.windowTitle().toStdString();
    EXPECT_FALSE(window.windowTitle().contains(QLatin1Char('*')));
    EXPECT_FALSE(library->current()->previous);
    ASSERT_EQ(window.document()->setParam(node, "strength", 0.123), "");
    grab(library, "library_editing");
    // Clicked from another window: this one is activated, and its card filled, between press and release.
    {
        QPushButton* save = part<QPushButton>(library, "library_saveOriginal");
        const QPoint at = save->rect().center();
        const auto mouse = [&](QEvent::Type type, Qt::MouseButtons held) {
            QMouseEvent event(type, at, save->mapToGlobal(at), Qt::LeftButton, held, Qt::NoModifier);
            QCoreApplication::sendEvent(save, &event);
        };
        mouse(QEvent::MouseButtonPress, Qt::LeftButton);
        library->refreshTargets();
        ASSERT_EQ(part<QPushButton>(library, "library_saveOriginal"), save);
        mouse(QEvent::MouseButtonRelease, Qt::NoButton);
    }
    EXPECT_TRUE(library->current()->previous) << library->status().toStdString();
    EXPECT_EQ(library->current()->tags, std::vector<std::string>{"curly"});
    EXPECT_FALSE(window.document()->dirty());
    EXPECT_FALSE(window.libraryOriginal().isEmpty());  // (to go on with)
    press(library, "library_closeOriginal");
    EXPECT_EQ(window.document()->path(), scene.toStdString());  // the document it was opened from
    ASSERT_EQ(window.groomCount(), 2);

    // The scene has what it had until it is updated.
    ASSERT_TRUE(window.activateGroom(1));
    linked = window.document();
    EXPECT_EQ(strength(*linked), was);
    EXPECT_EQ(window.libraryLinks().at(0).state, GroomLinkState::Update);
    ASSERT_TRUE(library->pick(QStringLiteral("Long Curls")));
    EXPECT_EQ(library->behind(library->current()->path).size(), 1u);
    grab(library, "library_update");
    const Vec3f at = middle(roots(*linked));
    const ui::Bindings edit = AppActions::bindings(window);
    press(library, "library_update");
    EXPECT_EQ(window.document(), linked);
    EXPECT_EQ(strength(*linked), 0.123) << library->status().toStdString();
    EXPECT_EQ(window.libraryLinks().at(0).state, GroomLinkState::Current);
    EXPECT_LT((middle(roots(*linked)) - at).length(), 0.01f * size(*linked->file().data.scalp));
    edit.at("edit.undo").trigger(nlohmann::json(), false);
    EXPECT_EQ(strength(*linked), was);
    EXPECT_EQ(window.libraryLinks().at(0).state, GroomLinkState::Update);
    edit.at("edit.redo").trigger(nlohmann::json(), false);
    EXPECT_EQ(strength(*linked), 0.123);
    EXPECT_EQ(window.libraryLinks().at(0).state, GroomLinkState::Current);

    // A groom of its own again, until that is undone.
    press(library, "library_makeLocal");
    EXPECT_TRUE(window.libraryLinks().empty());
    EXPECT_FALSE(part<QFrame>(library, "libraryLinkCard")->isVisibleTo(library));
    EXPECT_EQ(linked->setParam(node, "strength", 0.4), "");
    edit.at("edit.undo").trigger(nlohmann::json(), false);
    edit.at("edit.undo").trigger(nlohmann::json(), false);
    EXPECT_EQ(window.libraryLinks().size(), 1u);
    EXPECT_NE(linked->setParam(node, "strength", 0.4), "");
}

// Fitted to another head and transferred by hand, the link goes along: an update puts it there again.
TEST_F(AppLibrary, LinkedGroomMovedToAnotherHeadIsUpdatedThere) {
    MainWindow window;
    ASSERT_TRUE(window.addSampleMesh(QStringLiteral("nika")));
    ASSERT_TRUE(window.applyPreset(QStringLiteral("hair_basics")));
    LibraryWindow* library = window.openLibrary();
    save(library, "Hair");
    ASSERT_TRUE(library->current());
    const QString path = qs(library->current()->path);
    window.addFromLibrary(path, {}, true);
    GroomDocument* groom = window.document();
    MeshPtr head = groom->file().data.scalp;
    std::vector<Vec3f> points = head->points();
    for (Vec3f& p : points) p = p * 1.5f + Vec3f{60, 5, 0};
    TransferOptions options;
    options.method = TransferMethod::Bounds;
    options.fitSize = true;
    const auto bigger = std::make_shared<ScalpMesh>(plainScalp(*head)->withPoints(points));
    ASSERT_EQ(groom->transferToScalp(bigger, options, true), "");
    EXPECT_NE(groom->linkRefusal(), "");
    const std::vector<Vec3f> before = roots(*groom);
    window.saveGroomsToLibrary({0}, {"Hair", "groom", {}}, {}, path.toStdString(), {}, nullptr);
    std::vector<std::string> left;
    EXPECT_EQ(window.updateFromLibrary({}, &left).size(), 1);
    const std::vector<Vec3f> after = roots(*groom);
    EXPECT_NEAR(static_cast<double>(after.size()), static_cast<double>(before.size()), 0.02 * static_cast<double>(before.size()));
    EXPECT_LT((middle(after) - middle(before)).length(), 0.01f * size(*bigger));
}

TEST_F(AppLibrary, EyebrowPlacedByHandAndMirrored) {
    Vec3f at{0, 0, 0};
    std::size_t hairs = 0;
    {
        MainWindow window;
        brow(window, &at);
        if (HasFatalFailure()) return;
        hairs = roots(*window.document()).size();
        LibraryWindow* library = window.openLibrary();
        save(library, "Brow", "brows");
        ASSERT_TRUE(library->current()) << library->status().toStdString();
        expectPicture(*library->current(), true);
    }
    MainWindow window;
    ASSERT_TRUE(window.addSampleMesh(QStringLiteral("nika")));
    window.resize(1280, 800);
    const MeshPtr head = window.document()->file().data.scalp;
    const float unit = size(*head) / 100.0f;
    LibraryWindow* library = window.openLibrary();
    ASSERT_TRUE(library->pick(QStringLiteral("Brow")));
    part<QCheckBox>(library, "libraryLinked")->setChecked(true);
    library->place();
    LibraryPlacing* placing = window.libraryPlacing();
    ASSERT_TRUE(placing) << library->status().toStdString();
    EXPECT_EQ(window.viewport()->tool(), placing);
    EXPECT_TRUE(part<QFrame>(library, "libraryPlaceCard")->isVisibleTo(library));
    EXPECT_FALSE(part<QPushButton>(library, "libraryAdd")->isEnabled());
    // Set down somewhere else, then back, twice the size, both sides.
    placing->put(at + Vec3f{-8.0f, 6.0f, 0.0f} * unit);
    ASSERT_TRUE(placing->ready());
    EXPECT_TRUE(part<QPushButton>(library, "libraryPlaceDone")->isEnabled());
    placing->put(at);
    emit part<ValueSlider>(library, "libraryPlaceSize")->valueChanged(1.5);
    EXPECT_FLOAT_EQ(placing->placing().placer().size(), 1.5f);
    part<QCheckBox>(library, "libraryPlaceMirror")->setChecked(true);
    ASSERT_TRUE(placing->placing().mirror());
    EXPECT_EQ(placing->placing().spots().size(), 2u);
    EXPECT_FALSE(placing->lines().empty());
    EXPECT_FALSE(placing->overlay().positions.empty());
    grab(library, "library_place");
    if (const char* to = std::getenv("GROOMLAB_APP_GRAB")) {
        GroomRenderer renderer;  // the head, the hair over it and the ring, as the viewport draws them
        renderer.setShowScalp(true);
        renderer.setScalp(head);
        renderer.setOtherGrooms(placing->lines());
        renderer.setToolOverlay(placing->overlay(), placing->overlayVersion());
        OrbitCamera camera = window.viewport()->camera();
        camera.orbit(-camera.yaw(), -camera.pitch());
        renderOffscreen(renderer, camera, {1000, 800}, 4).image.save(QString::fromUtf8(to) + QStringLiteral("/viewport_place.png"));
    }
    press(library, "libraryPlaceDone");
    ASSERT_FALSE(window.libraryPlacing());
    EXPECT_FALSE(window.viewport()->tool());
    ASSERT_EQ(window.groomCount(), 3) << library->status().toStdString() << window.lastReport().toStdString();
    // Both stand on the head, on either side of it, the hair there alone.
    const std::vector<Vec3f> one = roots(*window.groomAt(1)), other = roots(*window.groomAt(2));
    // (The same hairs farther apart: none of them cut off at the edge of where it was set down.)
    EXPECT_NEAR(static_cast<double>(one.size()), static_cast<double>(hairs), 0.15 * static_cast<double>(hairs));
    EXPECT_NEAR(static_cast<double>(other.size()), static_cast<double>(hairs), 0.15 * static_cast<double>(hairs));
    const Vec3f a = middle(one), b = middle(other);
    const float mid = middle(head->points()).x;
    EXPECT_LT((a - at).length(), 15.0f * unit);
    EXPECT_NEAR((a.x - mid) + (b.x - mid), 0.0f, 6.0f * unit);
    EXPECT_GT(std::abs(a.x - b.x), 10.0f * unit);
    EXPECT_LT(reach(one), 40.0f * unit);
    EXPECT_LT(reach(other), 40.0f * unit);
    for (int g : {1, 2}) EXPECT_EQ(window.groomAt(g)->file().data.scalp->topologyFingerprint(), head->topologyFingerprint());

    // Linked: the brow saved again, both are updated where they were put, each on its side.
    part<QCheckBox>(library, "libraryLinked")->setChecked(false);
    ASSERT_EQ(window.libraryLinks().size(), 2u);
    {
        MainWindow own;
        own.addFromLibrary(qs(library->current()->path), {});
        own.saveGroomsToLibrary({0}, {"Brow", "groom", {}}, {}, library->current()->path, {}, nullptr);
    }
    library->run("library.updateAll");
    for (const auto& [g, was] : {std::make_pair(1, one), std::make_pair(2, other)}) {
        const std::vector<Vec3f> now = roots(*window.groomAt(g));
        EXPECT_NEAR(static_cast<double>(now.size()), static_cast<double>(was.size()), 0.05 * static_cast<double>(was.size()));
        EXPECT_LT((middle(now) - middle(was)).length(), 1.0f * unit) << library->status().toStdString();
        EXPECT_NEAR(reach(now), reach(was), 2.0f * unit);
    }
    for (const LibraryLink& l : window.libraryLinks()) EXPECT_EQ(l.state, GroomLinkState::Current);

    // Cancelled: nothing is added, the tool let go.
    ASSERT_TRUE(library->pick(QStringLiteral("Brow")));
    library->place();
    ASSERT_TRUE(window.libraryPlacing());
    window.libraryPlacing()->put(at);
    press(library, "libraryPlaceCancel");
    EXPECT_FALSE(window.libraryPlacing());
    EXPECT_EQ(window.groomCount(), 3);
    // With the pointer alone: over the head, pressed, turned with Ctrl, Enter. Alt stays the camera's.
    library->place();
    ASSERT_TRUE(window.libraryPlacing());
    Viewport* view = window.viewport();
    const auto mouse = [view](QEvent::Type type, const QPointF& to, Qt::MouseButton button, Qt::KeyboardModifiers keys = Qt::NoModifier) {
        const Qt::MouseButtons held = type == QEvent::MouseMove ? Qt::MouseButtons(button) : type == QEvent::MouseButtonPress ? Qt::MouseButtons(button) : Qt::NoButton;
        QMouseEvent event(type, to, view->mapToGlobal(to), type == QEvent::MouseMove ? Qt::NoButton : button, held, keys);
        QCoreApplication::sendEvent(view, &event);
    };
    const QPointF middleOfView(view->width() / 2.0, view->height() / 2.0);
    EXPECT_TRUE(window.libraryPlacing()->ready());  // (on the mesh it was made on: where it was, from the start)
    mouse(QEvent::MouseButtonPress, middleOfView, Qt::LeftButton);
    mouse(QEvent::MouseButtonRelease, middleOfView, Qt::LeftButton);
    EXPECT_TRUE(window.libraryPlacing()->placing().placer().down());
    const float yaw = view->camera().yaw();
    mouse(QEvent::MouseButtonPress, middleOfView, Qt::LeftButton, Qt::ControlModifier);
    mouse(QEvent::MouseMove, middleOfView + QPointF(60, 0), Qt::LeftButton, Qt::ControlModifier);
    mouse(QEvent::MouseButtonRelease, middleOfView + QPointF(60, 0), Qt::LeftButton, Qt::ControlModifier);
    const float turn = window.libraryPlacing()->placing().placer().turn();
    EXPECT_GT(std::abs(turn), 5.0f);
    EXPECT_FLOAT_EQ(view->camera().yaw(), yaw);
    mouse(QEvent::MouseButtonPress, middleOfView, Qt::LeftButton, Qt::AltModifier);
    mouse(QEvent::MouseMove, middleOfView + QPointF(40, 0), Qt::LeftButton, Qt::AltModifier);
    mouse(QEvent::MouseButtonRelease, middleOfView + QPointF(40, 0), Qt::LeftButton, Qt::AltModifier);
    EXPECT_NE(view->camera().yaw(), yaw);
    EXPECT_FLOAT_EQ(window.libraryPlacing()->placing().placer().turn(), turn);
    QKeyEvent enter(QEvent::KeyPress, Qt::Key_Return, Qt::NoModifier);
    QCoreApplication::sendEvent(view, &enter);
    EXPECT_FALSE(window.libraryPlacing());
    EXPECT_EQ(window.groomCount(), 4) << window.lastReport().toStdString();
    ASSERT_TRUE(library->pick(QStringLiteral("Brow")));
    // And by closing the library.
    library->place();
    ASSERT_TRUE(window.libraryPlacing());
    library->close();
    EXPECT_FALSE(window.libraryPlacing());
}

}  // namespace
}  // namespace groomlab::app
