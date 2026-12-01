// SPDX-License-Identifier: Apache-2.0
// The radial menu over the viewport (marking_menu.h, AppActions::radialMenuItems): its rings from
// engine/ui/marking_menu.json's radialMenu (Visibility, the brushes, the picked
// brush's options), its layout (no pill over another, inside the viewport), submenus opening on a
// drag and on a click, back to the ring before, release-to-pick and click-to-pick, and Y + click in
// the window's viewport picking a brush, an option and an action; the profiles (radial_profiles.h:
// the person's own menus, in a folder of the test's) and the Radial Editor's server. The offscreen
// platform; no dialog.

#include <functional>
#include <memory>
#include <set>
#include <string>
#include <vector>

#include <QCoreApplication>
#include <QDockWidget>
#include <QKeyEvent>
#include <QLineF>
#include <QMouseEvent>
#include <QShortcut>
#include <QDialog>
#include <QDir>
#include <QFile>
#include <QKeySequenceEdit>
#include <QSpinBox>
#include <QTemporaryDir>
#include <QUrlQuery>
#include <QWheelEvent>

#include <gtest/gtest.h>
#include <nlohmann/json.hpp>

#include "app_actions.h"
#include "app_shell.h"
#include "brush_session.h"
#include "definitions.h"
#include "groomlab/brush.h"
#include "groomlab/brush_catalog.h"
#include "groom_tools.h"
#include "main_window.h"
#include "tube_panel.h"
#include "marking_menu.h"
#include "overlay.h"
#include "radial_profiles.h"
#include "viewport.h"

namespace groomlab::app {
namespace {

using nlohmann::json;
using Item = MarkingMenu::Item;
using Kind = MarkingMenu::Item::Kind;

const std::string kSampleGroom = std::string(GROOMLAB_TEST_DATA) + "/strokes/strokes.groom";

// Every test of this binary reads its own empty profiles folder, never the person's
// (%APPDATA%/GroomLab/radial_menus): the menu is the shipped one unless a test picks a profile.
class ProfilesFolder : public ::testing::Environment {
public:
    void SetUp() override {
        dir_ = std::make_unique<QTemporaryDir>();
        qputenv("GROOMLAB_RADIAL_MENUS", dir_->path().toUtf8());
    }
    void TearDown() override { dir_.reset(); }

private:
    std::unique_ptr<QTemporaryDir> dir_;
};
const ::testing::Environment* const kProfilesFolder = ::testing::AddGlobalTestEnvironment(new ProfilesFolder);

// A test's own profiles folder, emptied after it.
struct ScopedProfiles {
    QTemporaryDir dir;
    QByteArray before = qgetenv("GROOMLAB_RADIAL_MENUS");
    ScopedProfiles() { qputenv("GROOMLAB_RADIAL_MENUS", dir.path().toUtf8()); }
    ~ScopedProfiles() { qputenv("GROOMLAB_RADIAL_MENUS", before); }
};

void mouse(QWidget* w, QEvent::Type type, const QPointF& at, Qt::MouseButton button = Qt::LeftButton) {
    const Qt::MouseButtons held = type == QEvent::MouseButtonRelease ? Qt::NoButton : Qt::MouseButtons(button);
    QMouseEvent event(type, at, w->mapToGlobal(at), type == QEvent::MouseMove ? Qt::NoButton : button, held, Qt::NoModifier);
    QCoreApplication::sendEvent(w, &event);
}

void key(QWidget* w, QEvent::Type type, int k) {
    QKeyEvent event(type, k, Qt::NoModifier);
    QCoreApplication::sendEvent(w, &event);
}

Item tool(const std::string& id, const char* position) {
    Item item;
    item.kind = Kind::Tool;
    item.id = id;
    item.label = QString::fromStdString(brushEntry(id)->label);
    item.position = MarkingMenu::positionIndex(position);
    return item;
}

Item submenu(const char* label, const char* position, std::vector<Item> items) {
    Item item;
    item.kind = Kind::Submenu;
    item.id = label;
    item.label = QString::fromLatin1(label);
    item.position = MarkingMenu::positionIndex(position);
    item.items = std::move(items);
    return item;
}

// Two rings by hand (no window): Brushes A (NW, three brushes) and Visibility (S), and Cut at E.
std::vector<Item> handItems() {
    Item full;
    full.kind = Kind::Action;
    full.id = "visibility.invert";
    full.label = QStringLiteral("Invert");
    full.position = MarkingMenu::positionIndex("W");
    return {submenu("Brushes A", "NW", {tool("draw", "W"), tool("comb", "NW"), tool("slide", "N")}),
            submenu("Visibility", "S", {full, tool("select", "SW"), tool("freeze", "SE")}), tool("cut", "E")};
}

void expectLaidOut(const MarkingMenu& menu, const QRect& host) {
    for (std::size_t i = 0; i < menu.ring().size(); ++i) {
        const QRectF a = menu.itemRect(static_cast<int>(i));
        ASSERT_TRUE(a.isValid()) << menu.ring()[i].id;
        EXPECT_TRUE(QRectF(host).contains(a)) << menu.ring()[i].id << " outside the viewport";
        EXPECT_GT(QLineF(a.center(), menu.center()).length(), MarkingMenu::kDeadZone) << menu.ring()[i].id;
        for (std::size_t j = i + 1; j < menu.ring().size(); ++j) {
            EXPECT_FALSE(a.intersects(menu.itemRect(static_cast<int>(j)))) << menu.ring()[i].id << " over " << menu.ring()[j].id;
        }
    }
}

const Item* find(const std::vector<Item>& items, const std::string& id) {
    for (const Item& item : items) {
        if (item.id == id || item.label.toStdString() == id) return &item;
    }
    return nullptr;
}

TEST(AppMarkingMenu, ItemsFollowTheDefinitions) {
    MainWindow window;
    ASSERT_TRUE(window.openGroom(QString::fromStdString(kSampleGroom)));
    const std::vector<Item> items = AppActions::radialMenuItems(window);
    const ui::Definitions& d = ui::Definitions::shipped();
    const json& root = d.get("radialMenu/items");
    ASSERT_EQ(items.size(), root.size());
    std::set<int> positions;
    for (std::size_t i = 0; i < root.size(); ++i) {
        EXPECT_EQ(items[i].kind, Kind::Submenu);
        EXPECT_EQ(items[i].label.toStdString(), root[i].at("label").get<std::string>());
        const json& position = root[i].at("position");  // a compass point, or a slot number (radialMenu.slots)
        EXPECT_EQ(items[i].position, position.is_number_integer() ? position.get<int>() : MarkingMenu::positionIndex(position.get<std::string>()));
        positions.insert(items[i].position);
    }
    EXPECT_EQ(positions.size(), root.size()) << "a compass point each";
    // Visibility and Brush Options (wherever the designer puts them), the brushes in their rings.
    const Item* visibility = find(items, "Visibility");
    const Item* options = find(items, "Brush Options");
    ASSERT_TRUE(visibility && options);
    // Visibility: Select, Show All, Invert, the hair and the guides (labelled by what they will do:
    // both show now).
    for (const char* id : {"visibility.select", "visibility.showAll", "visibility.invert"}) EXPECT_TRUE(find(visibility->items, id)) << id;
    const Item* hair = find(visibility->items, "display.toggleHair");
    const Item* guides = find(visibility->items, "display.toggleGuides");
    ASSERT_TRUE(hair && guides);
    EXPECT_FALSE(hair->checkable);
    EXPECT_EQ(hair->label, QStringLiteral("Hide Hair"));
    EXPECT_EQ(guides->label, QStringLiteral("Hide Guides"));
    // The brushes, each with its icon and category color; every action one the app binds.
    const ui::Bindings bound = AppActions::bindings(window);
    std::size_t brushes = 0;
    std::function<void(const std::vector<Item>&)> visit = [&](const std::vector<Item>& ring) {
        for (const Item& item : ring) {
            if (item.kind == Kind::Tool) {
                ++brushes;
                EXPECT_FALSE(item.icon.isEmpty()) << item.id;
                EXPECT_TRUE(item.color.isValid()) << item.id;
            }
            if (item.kind == Kind::Action) EXPECT_TRUE(bound.count(item.id)) << item.id;
            visit(item.items);
        }
    };
    visit(items);
    EXPECT_GE(brushes, 8u);
}

TEST(AppMarkingMenu, BrushOptionsFollowThePickedBrush) {
    MainWindow window;
    ASSERT_TRUE(window.openGroom(QString::fromStdString(kSampleGroom)));
    auto options = [&] { return *find(AppActions::radialMenuItems(window), "Brush Options"); };
    // Comb: Stretch and Add points, switches with their state, by the brush panel's names.
    window.brush().setTool("comb");
    window.brush().settings().brush.stretch = false;
    window.brush().settings().brush.stretchAddsPoints = true;
    Item comb = options();
    EXPECT_TRUE(comb.enabled);
    ASSERT_EQ(comb.items.size(), 2u);
    EXPECT_EQ(comb.items[0].kind, Kind::Option);
    EXPECT_EQ(comb.items[0].id, "stretch");
    EXPECT_TRUE(comb.items[0].checkable);
    EXPECT_FALSE(comb.items[0].checked);
    AppActions::runMarkingMenuItem(window, comb.items[0]);
    EXPECT_TRUE(window.brush().settings().brush.stretch) << "picked: flipped";
    EXPECT_TRUE(options().items[0].checked);
    EXPECT_EQ(comb.items[1].id, "stretchAddsPoints");
    EXPECT_EQ(comb.items[1].label, QStringLiteral("Add points"));
    EXPECT_TRUE(comb.items[1].checked);
    AppActions::runMarkingMenuItem(window, comb.items[1]);
    EXPECT_FALSE(window.brush().settings().brush.stretchAddsPoints) << "picked: flipped";
    // Smooth: All, Length, Shape, Curve, the one on checked.
    window.brush().setTool("smooth");
    Item smooth = options();
    std::vector<std::string> values;
    for (const Item& item : smooth.items) values.push_back(item.value);
    EXPECT_EQ(values, (std::vector<std::string>{"all", "length", "shape", "curve"}));
    EXPECT_TRUE(smooth.items[3].checked) << "Curve, as Smooth always was";
    AppActions::runMarkingMenuItem(window, smooth.items[1]);
    EXPECT_EQ(window.brush().settings().brush.smoothMode, SmoothMode::Length);
    // Tube and Roots: their rows of radialMenu.brushOptions as the file lists them (Tube's Width,
    // Flatness, Twist first), each an option or an action.
    auto expected = [](const char* tool) {
        std::vector<std::string> out;
        for (const json& row : ui::Definitions::shipped().get("radialMenu/brushOptions/tools").at(tool))
            out.push_back(row.contains("action") ? row.at("action").get<std::string>()
                                                 : row.at("setting").get<std::string>() + (row.contains("value") ? "=" + row.at("value").get<std::string>() : ""));
        return out;
    };
    window.brush().setTool("shape");
    Item tube = options();
    std::vector<std::string> ids;
    for (const Item& item : tube.items) ids.push_back(item.value.empty() ? item.id : item.id + "=" + item.value);
    EXPECT_EQ(ids, expected("shape"));
    ASSERT_GE(ids.size(), 3u);
    EXPECT_EQ(std::vector<std::string>(ids.begin(), ids.begin() + 3),
              (std::vector<std::string>{"tubeChannel=width", "tubeChannel=flatness", "tubeChannel=twist"}));
    AppActions::runMarkingMenuItem(window, tube.items[1]);
    EXPECT_EQ(window.brush().settings().brush.tubeChannel, TubeChannel::Flatness);
    window.brush().setTool("roots");
    ids.clear();
    for (const Item& item : options().items) ids.push_back(item.value.empty() ? item.id : item.id + "=" + item.value);
    EXPECT_EQ(ids, expected("roots"));
    // Select Root: the card's Select root, checked while in it; picked again, back to Draw root.
    auto selectRoot = [&] { return *find(options().items, "Select Root"); };
    EXPECT_FALSE(selectRoot().checked);
    AppActions::runMarkingMenuItem(window, selectRoot());
    EXPECT_TRUE(window.brush().rootMode());
    EXPECT_EQ(window.brush().roots().mode(), RootTubeTool::Mode::Select);
    EXPECT_TRUE(selectRoot().checked);
    AppActions::runMarkingMenuItem(window, selectRoot());
    EXPECT_EQ(window.brush().roots().mode(), RootTubeTool::Mode::Place);
    // A brush without options: the submenu there, disabled, saying so.
    window.brush().setTool("lift");
    Item lift = options();
    EXPECT_FALSE(lift.enabled);
    EXPECT_TRUE(lift.items.empty());
    EXPECT_TRUE(lift.tip.contains(QStringLiteral("Lift")));
}

TEST(AppMarkingMenu, LayoutKeepsItemsApartAndInside) {
    QWidget host;
    host.resize(1280, 900);
    MarkingMenu menu(&host);
    menu.setItems(handItems());
    host.show();
    const QPointF middle(640.0, 300.0);
    menu.popup(middle, false);
    ASSERT_TRUE(menu.shown());
    EXPECT_EQ(menu.geometry(), host.rect()) << "as big as the host";
    EXPECT_EQ(menu.depth(), 0);
    expectLaidOut(menu, host.rect());
    // Each item on its side of the middle.
    EXPECT_LT(menu.itemRect(menu.indexOf("Brushes A")).bottom(), middle.y());
    EXPECT_LT(menu.itemRect(menu.indexOf("Brushes A")).right(), middle.x());
    EXPECT_GT(menu.itemRect(menu.indexOf("Visibility")).top(), middle.y());
    EXPECT_GT(menu.itemRect(menu.indexOf("cut")).left(), middle.x() + MarkingMenu::kDeadZone);
    // A submenu's ring, around its pill, laid out the same way.
    menu.open(menu.indexOf("Brushes A"));
    EXPECT_EQ(menu.depth(), 1);
    EXPECT_EQ(menu.ring().size(), 3u);
    expectLaidOut(menu, host.rect());
    // In a corner the middle moves in so every pill shows.
    menu.popup(QPointF(1270.0, 890.0), false);
    expectLaidOut(menu, host.rect());
    EXPECT_LT(menu.center().x(), 1270.0);
    EXPECT_LT(menu.center().y(), 890.0);
}

TEST(AppMarkingMenu, RootRingOfAnotherSlotCount) {
    // radialMenu.slots: 12 slots, 30 degrees apart from the top; a submenu keeps 8.
    QWidget host;
    host.resize(1280, 900);
    MarkingMenu menu(&host);
    menu.setRootSlots(12);
    EXPECT_EQ(menu.rootSlots(), 12);
    std::vector<Item> items;
    for (int k = 0; k < 12; ++k) {
        Item item = tool(k % 2 ? "comb" : "draw", "N");
        item.id = "slot" + std::to_string(k);
        item.position = k;
        items.push_back(item);
    }
    items[3] = submenu("Sub", "N", {tool("cut", "E")});
    items[3].position = 3;  // 90 degrees: right of the middle
    menu.setItems(items);
    host.show();
    const QPointF middle(640.0, 450.0);
    menu.popup(middle, false);
    ASSERT_EQ(menu.ring().size(), 12u);
    const QRectF top = menu.itemRect(0), right = menu.itemRect(3), bottom = menu.itemRect(6);
    EXPECT_LT(top.bottom(), middle.y());
    EXPECT_GT(right.left(), middle.x());
    EXPECT_NEAR(right.center().y(), middle.y(), 1.0);
    EXPECT_GT(bottom.top(), middle.y());
    // A flick at 30 degrees picks slot 1, not slot 0 or 2.
    const qreal a = 30.0 * 3.14159265358979323846 / 180.0;
    EXPECT_EQ(menu.itemAt(middle + QPointF(std::sin(a), -std::cos(a)) * 60.0), 1);
    // Its submenu's ring is of 8: Cut at E, right of the submenu's middle.
    menu.open(3);
    ASSERT_EQ(menu.depth(), 1);
    EXPECT_GT(menu.itemRect(0).left(), menu.center().x());
    EXPECT_NEAR(menu.itemRect(0).center().y(), menu.center().y(), 1.0);
    // Out of range: clamped.
    menu.setRootSlots(40);
    EXPECT_EQ(menu.rootSlots(), MarkingMenu::kMaxSlots);
}

TEST(AppMarkingMenu, DragIntoASubmenuAndReleaseToPick) {
    QWidget host;
    host.resize(1280, 800);
    MarkingMenu menu(&host);
    menu.setItems(handItems());
    host.show();
    std::vector<std::string> picked;
    QObject::connect(&menu, &MarkingMenu::picked, [&picked](const Item& item) { picked.push_back(item.id); });
    const QPointF c(640.0, 320.0);
    // Press, drag right and let go: Cut (E), by its direction alone.
    menu.popup(c, true);
    EXPECT_TRUE(menu.held());
    menu.track(c + QPointF(40.0, 4.0));
    EXPECT_EQ(menu.hovered(), menu.indexOf("cut"));
    menu.release(c + QPointF(40.0, 4.0));
    EXPECT_EQ(picked, std::vector<std::string>{"cut"});
    EXPECT_FALSE(menu.shown());
    // Press, drag up-left onto Brushes A: its ring opens around the cursor; on up-left again: Comb.
    menu.popup(c, true);
    const QPointF pill = menu.itemRect(menu.indexOf("Brushes A")).center();
    menu.track(pill);
    ASSERT_EQ(menu.depth(), 1);
    EXPECT_EQ(menu.center(), pill);
    EXPECT_EQ(menu.hovered(), -1) << "the cursor in the new ring's middle";
    menu.track(pill + QPointF(-40.0, -40.0));
    EXPECT_EQ(menu.hovered(), menu.indexOf("comb"));
    menu.release(pill + QPointF(-40.0, -40.0));
    EXPECT_EQ(picked.back(), "comb");
    EXPECT_FALSE(menu.shown());
    // Into a submenu and let go there over nothing: it stays open for a click.
    menu.popup(c, true);
    menu.track(menu.itemRect(menu.indexOf("Visibility")).center());
    ASSERT_EQ(menu.depth(), 1);
    menu.release(menu.center());
    EXPECT_TRUE(menu.shown());
    EXPECT_FALSE(menu.held());
    const QPointF brush = menu.itemRect(menu.indexOf("freeze")).center();
    mouse(&menu, QEvent::MouseMove, brush);
    EXPECT_EQ(menu.hovered(), menu.indexOf("freeze"));
    mouse(&menu, QEvent::MouseButtonPress, brush);
    EXPECT_EQ(picked.back(), "freeze");
    // Away and back to the middle, then let go: nothing, closed.
    menu.popup(c, true);
    menu.track(c + QPointF(60.0, 0.0));
    menu.track(c);
    menu.release(c);
    EXPECT_EQ(picked.size(), 3u);
    EXPECT_FALSE(menu.shown());
}

TEST(AppMarkingMenu, ClicksOpenGoBackAndClose) {
    QWidget host;
    host.resize(1280, 800);
    MarkingMenu menu(&host);
    menu.setItems(handItems());
    host.show();
    std::vector<std::string> picked;
    QObject::connect(&menu, &MarkingMenu::picked, [&picked](const Item& item) { picked.push_back(item.id); });
    const QPointF c(640.0, 320.0);
    // A click (no drag): open for clicks; a click on Visibility opens it, on Invert picks the action.
    menu.popup(c, true);
    menu.release(c + QPointF(2.0, 1.0));
    ASSERT_TRUE(menu.shown());
    mouse(&menu, QEvent::MouseButtonPress, menu.itemRect(menu.indexOf("Visibility")).center());
    ASSERT_EQ(menu.depth(), 1);
    // Back to the root: Esc, a right click, a click in the middle; at the root they close it.
    key(&menu, QEvent::KeyPress, Qt::Key_Escape);
    EXPECT_EQ(menu.depth(), 0);
    EXPECT_TRUE(menu.shown());
    menu.open(menu.indexOf("Visibility"));
    mouse(&menu, QEvent::MouseButtonPress, menu.center(), Qt::RightButton);
    EXPECT_EQ(menu.depth(), 0);
    menu.open(menu.indexOf("Visibility"));
    mouse(&menu, QEvent::MouseButtonPress, menu.center());
    EXPECT_EQ(menu.depth(), 0);
    EXPECT_TRUE(menu.shown());
    // Moving back into the root's middle goes back too.
    menu.open(menu.indexOf("Visibility"));
    mouse(&menu, QEvent::MouseMove, c);
    EXPECT_EQ(menu.depth(), 0);
    menu.open(menu.indexOf("Visibility"));
    mouse(&menu, QEvent::MouseButtonPress, menu.itemRect(menu.indexOf("visibility.invert")).center());
    EXPECT_EQ(picked, std::vector<std::string>{"visibility.invert"});
    EXPECT_FALSE(menu.shown());
    // Esc at the root, and a click away from everything, close it.
    menu.popup(c, false);
    key(&menu, QEvent::KeyPress, Qt::Key_Escape);
    EXPECT_FALSE(menu.shown());
    menu.popup(c, false);
    mouse(&menu, QEvent::MouseButtonPress, c + QPointF(300.0, 300.0));
    EXPECT_FALSE(menu.shown());
    // A disabled item is not picked.
    std::vector<Item> items = handItems();
    items.back().enabled = false;  // Cut
    menu.setItems(items);
    menu.popup(c, false);
    mouse(&menu, QEvent::MouseButtonPress, menu.itemRect(menu.indexOf("cut")).center());
    EXPECT_EQ(picked.size(), 1u);
}

TEST(AppMarkingMenu, AltSInTheViewport) {
    MainWindow window;
    window.resize(1280, 800);
    window.show();
    QCoreApplication::processEvents();
    Viewport* view = window.overlay()->viewport();
    window.setRadialMenuShortcut(QKeySequence(Qt::ALT | Qt::Key_S));  // (the settings may hold another)
    auto* altS = window.findChild<QShortcut*>(QStringLiteral("radialMenuShortcut"));
    ASSERT_TRUE(altS);
    EXPECT_EQ(altS->key(), QKeySequence(Qt::ALT | Qt::Key_S));
    // No groom: no menu (and a message).
    emit altS->activated();
    EXPECT_FALSE(window.markingMenu()->shown());
    ASSERT_TRUE(window.openGroom(QString::fromStdString(kSampleGroom)));
    ASSERT_EQ(view->toolMode(), Viewport::ToolMode::Camera);
    // Alt+S: the menu at once, no click; move onto Create (its ring opens), down onto Draw and let S
    // go: the brush on.
    emit altS->activated();
    MarkingMenu* menu = window.markingMenu();
    ASSERT_TRUE(menu->shown());
    EXPECT_FALSE(menu->held());
    const QPointF pill = menu->itemRect(menu->indexOf("Create")).center();
    mouse(menu, QEvent::MouseMove, pill);
    ASSERT_EQ(menu->depth(), 1);
    mouse(menu, QEvent::MouseMove, pill + QPointF(0.0, 40.0));
    key(menu, QEvent::KeyRelease, Qt::Key_S);
    EXPECT_FALSE(menu->shown());
    EXPECT_EQ(view->toolMode(), Viewport::ToolMode::Brush);
    EXPECT_EQ(window.brush().toolId(), "draw");
    // S let go without moving: the menu stays for clicks; Alt+S again closes it.
    emit altS->activated();
    key(menu, QEvent::KeyRelease, Qt::Key_S);
    EXPECT_TRUE(menu->shown());
    emit altS->activated();
    EXPECT_FALSE(menu->shown());
    // Visibility > Select: the Select tool, hiding; another tool ends it.
    ASSERT_TRUE(window.showMarkingMenu(window.overlay()->rect().center(), false));
    menu->open(menu->indexOf("Visibility"));
    mouse(menu, QEvent::MouseButtonPress, menu->itemRect(menu->indexOf("visibility.select")).center());
    EXPECT_EQ(view->toolMode(), Viewport::ToolMode::Select);
    EXPECT_TRUE(window.brush().selectHides);
    view->setToolMode(Viewport::ToolMode::Camera);
    EXPECT_FALSE(window.brush().selectHides);
    // Visibility > Hide Hair: the hair off, the pill says Show Hair the next time.
    ASSERT_TRUE(window.hairVisible());
    ASSERT_TRUE(window.showMarkingMenu(window.overlay()->rect().center(), false));
    menu->open(menu->indexOf("Visibility"));
    mouse(menu, QEvent::MouseButtonPress, menu->itemRect(menu->indexOf("display.toggleHair")).center());
    EXPECT_FALSE(window.hairVisible());
    ASSERT_TRUE(window.showMarkingMenu(window.overlay()->rect().center(), false));
    menu->open(menu->indexOf("Visibility"));
    EXPECT_EQ(menu->ring()[static_cast<std::size_t>(menu->indexOf("display.toggleHair"))].label, QStringLiteral("Show Hair"));
    menu->dismiss();
}

TEST(AppMarkingMenu, VisibilityActions) {
    MainWindow window;
    ASSERT_TRUE(window.openGroom(QString::fromStdString(kSampleGroom)));
    const ui::Bindings bound = AppActions::bindings(window);
    auto run = [&](const char* id) { bound.at(id).trigger(nullptr, false); };
    auto hierarchy = [&] { return window.document()->session().authoredHierarchy(); };
    auto count = [&](auto test) {
        std::size_t n = 0;
        for (const HierarchyGuide& g : hierarchy()->guides()) n += test(g) ? 1 : 0;
        return n;
    };
    auto frozen = [&](const HierarchyGuide& g) {
        float v = 0.0f;
        return hierarchy()->effectiveAttribute(g, "freeze", &v) && v >= 0.5f;
    };
    auto hidden = [&](const HierarchyGuide& g) { return guideHidden(*hierarchy(), g); };
    const std::size_t guides = hierarchy()->guides().size();
    ASSERT_GE(guides, 2u);
    const std::size_t frozenBefore = count(frozen);
    // One guide hidden (as Visibility > Select's lasso leaves it out), Invert, Show All.
    const GuideId first = hierarchy()->guides().front().id;
    window.document()->editGuides("hide", [first](GuideHierarchy& h) { h.setAttribute(first, kHiddenLayer, 1.0f); });
    // (its children hide with it: the layer is inherited)
    const std::size_t hiddenNow = count(hidden);
    EXPECT_GE(hiddenNow, 1u);
    EXPECT_LT(hiddenNow, guides);
    run("visibility.invert");
    EXPECT_EQ(count(hidden), guides - hiddenNow) << "what showed hides, what was hidden (children too) shows";
    EXPECT_FALSE(hidden(*hierarchy()->guide(first)));
    run("visibility.showAll");
    EXPECT_EQ(count(hidden), 0u);
    EXPECT_EQ(count(frozen), frozenBefore) << "the freeze mask left as it was";
}

TEST(AppMarkingMenu, TubeLookActions) {
    MainWindow window;
    ASSERT_TRUE(window.openGroom(QString::fromStdString(kSampleGroom)));
    auto* tools = window.findChild<GroomTools*>();
    ASSERT_TRUE(tools && tools->tubePanel());
    TubePanel* tubes = tools->tubePanel();
    const ui::Bindings bound = AppActions::bindings(window);
    // Each action flips its look and says so (checked), as the Tubes panel's pill does.
    const std::vector<std::pair<const char*, std::function<bool()>>> looks = {
        {"display.tubeShaded", [tubes] { return tubes->shaded(); }},
        {"display.tubeWireframe", [tubes] { return tubes->wireframe(); }},
        {"display.tubeColors", [tubes] { return tubes->colors(); }},
        {"display.tubeLevelColors", [tubes] { return tubes->levelColors(); }},
    };
    for (const auto& [id, now] : looks) {
        const ui::Binding& b = bound.at(id);
        const bool before = now();
        EXPECT_EQ(b.checked(json()), before) << id;
        b.trigger(nullptr, false);
        EXPECT_EQ(now(), !before) << id;
        EXPECT_EQ(b.checked(json()), !before) << id;
        b.trigger(nullptr, false);
        EXPECT_EQ(now(), before) << id;
    }
}

TEST(AppMarkingMenu, VisibilityGroupsListTheGuideGroups) {
    MainWindow window;
    ASSERT_TRUE(window.openGroom(QString::fromStdString(kSampleGroom)));
    auto groupsRing = [&] {
        const std::vector<Item> items = AppActions::radialMenuItems(window);
        const Item* visibility = find(items, "Visibility");
        EXPECT_TRUE(visibility);
        const Item* groups = visibility ? find(visibility->items, "guideGroups") : nullptr;
        EXPECT_TRUE(groups);
        return groups ? *groups : Item();
    };
    const auto h = window.document()->session().authoredHierarchy();
    ASSERT_TRUE(h && !h->groups().empty());
    const std::string first = h->groups().front().name;
    Item groups = groupsRing();
    EXPECT_EQ(groups.label, QStringLiteral("Groups"));
    ASSERT_EQ(groups.items.size(), std::min<std::size_t>(h->groups().size(), 8));
    const Item* row = find(groups.items, first);
    ASSERT_TRUE(row);
    EXPECT_EQ(row->kind, Kind::Option);
    EXPECT_TRUE(row->checkable && row->checked) << "shown";
    // The groups worked with (pickWorkingGroup), set as the Guides panel's eyes are.
    window.document()->editGuides("group", [](GuideHierarchy& g) { g.addGroup("second"); });
    const std::size_t count = window.document()->session().authoredHierarchy()->groups().size();
    ASSERT_LE(count, 8u);
    auto hidden = [&]() -> std::set<std::string> { return window.document()->hiddenGroups(); };
    auto pick = [&](const std::string& name) {
        const Item ring = groupsRing();
        const Item* at = find(ring.items, name);
        ASSERT_TRUE(at) << name;
        AppActions::runMarkingMenuItem(window, *at);
    };
    // Every group shown: the one picked shows alone, the others hide (drawn unchecked next time).
    pick(first);
    EXPECT_FALSE(hidden().count(first));
    EXPECT_EQ(hidden().size(), count - 1);
    EXPECT_TRUE(find(groupsRing().items, first)->checked);
    EXPECT_FALSE(find(groupsRing().items, "second")->checked);
    // A hidden one picked joins those shown; picked again it hides.
    pick("second");
    EXPECT_FALSE(hidden().count("second"));
    EXPECT_EQ(hidden().size(), count - 2);
    pick("second");
    EXPECT_TRUE(hidden().count("second"));
    // The last one shown picked: every group again.
    pick(first);
    EXPECT_TRUE(hidden().empty());
    // Show All shows the hidden groups too.
    pick(first);
    ASSERT_FALSE(hidden().empty());
    AppActions::bindings(window).at("visibility.showAll").trigger(nullptr, false);
    EXPECT_TRUE(hidden().empty());
    EXPECT_TRUE(find(groupsRing().items, "second")->checked);
    // Past eight groups the eighth place opens the rest.
    window.document()->editGuides("groups", [](GuideHierarchy& g) {
        for (int i = 0; i < 10; ++i) g.addGroup("extra" + std::to_string(i));
    });
    groups = groupsRing();
    ASSERT_EQ(groups.items.size(), 8u);
    EXPECT_EQ(groups.items.back().kind, Kind::Submenu);
    EXPECT_EQ(groups.items.back().position, 7);
    std::size_t listed = 0;
    std::function<void(const Item&)> walk = [&](const Item& ring) {
        for (const Item& item : ring.items) {
            if (item.kind == Kind::Submenu) walk(item);
            else ++listed;
        }
    };
    walk(groups);
    EXPECT_EQ(listed, window.document()->session().authoredHierarchy()->groups().size());
}

}  // namespace
}  // namespace groomlab::app

namespace groomlab::app {
namespace {

TEST(AppMarkingMenu, SizeScalesTheRingsAndTheWheelSetsIt) {
    QWidget host;
    host.resize(1200, 900);
    MarkingMenu menu(&host);
    menu.setItems(handItems());
    const QPointF c(600.0, 450.0);
    menu.popup(c, false);
    const int cut = menu.indexOf("cut");
    const QRectF small = menu.itemRect(cut);
    menu.setScale(2.0);
    const QRectF big = menu.itemRect(cut);
    EXPECT_NEAR(big.width(), small.width() * 2.0, 1.0);
    EXPECT_NEAR(big.height(), small.height() * 2.0, 1.0);
    EXPECT_NEAR(big.center().x() - c.x(), (small.center().x() - c.x()) * 2.0, 1.0) << "the reach grows too";
    EXPECT_DOUBLE_EQ(menu.deadZone(), MarkingMenu::kDeadZone * 2.0);
    menu.setScale(10.0);
    EXPECT_DOUBLE_EQ(menu.scale(), MarkingMenu::kMaxScale);
    menu.setScale(1.0);
    // The wheel: a tenth a notch, said.
    std::vector<qreal> said;
    QObject::connect(&menu, &MarkingMenu::scaleChanged, [&](qreal s) { said.push_back(s); });
    QWheelEvent up(c, menu.mapToGlobal(c), QPoint(), QPoint(0, 240), Qt::NoButton, Qt::NoModifier, Qt::NoScrollPhase, false);
    QCoreApplication::sendEvent(&menu, &up);
    EXPECT_DOUBLE_EQ(menu.scale(), 1.2);
    ASSERT_EQ(said.size(), 1u);
    menu.dismiss();
}

TEST(AppMarkingMenu, SettingsSetTheShortcutAndTheSize) {
    MainWindow window;
    window.resize(1280, 800);
    window.show();
    QCoreApplication::processEvents();
    ASSERT_TRUE(window.openGroom(QString::fromStdString(kSampleGroom)));
    const QKeySequence before = window.radialMenuShortcut();
    const qreal beforeScale = window.markingMenu()->scale();
    QDialog* dialog = AppActions::showRadialMenuSettings(window);
    ASSERT_TRUE(dialog);
    EXPECT_EQ(AppActions::showRadialMenuSettings(window), dialog) << "one at a time";
    auto* keys = dialog->findChild<QKeySequenceEdit*>(QStringLiteral("radialShortcut"));
    auto* size = dialog->findChild<QSpinBox*>(QStringLiteral("radialScale"));
    ASSERT_TRUE(keys && size);
    // Another shortcut: the menu opens on it, its key the one held.
    keys->setKeySequence(QKeySequence(Qt::CTRL | Qt::Key_Q));
    emit keys->editingFinished();
    EXPECT_EQ(window.radialMenuShortcut(), QKeySequence(Qt::CTRL | Qt::Key_Q));
    auto* shortcut = window.findChild<QShortcut*>(QStringLiteral("radialMenuShortcut"));
    ASSERT_TRUE(shortcut);
    EXPECT_EQ(shortcut->key(), QKeySequence(Qt::CTRL | Qt::Key_Q));
    emit shortcut->activated();
    MarkingMenu* menu = window.markingMenu();
    ASSERT_TRUE(menu->shown());
    key(menu, QEvent::KeyRelease, Qt::Key_Q);  // (let go without moving: it stays)
    EXPECT_TRUE(menu->shown());
    menu->dismiss();
    // Cleared: Alt+S again.
    keys->clear();
    emit keys->editingFinished();
    EXPECT_EQ(window.radialMenuShortcut(), QKeySequence(Qt::ALT | Qt::Key_S));
    // The size, live.
    size->setValue(150);
    EXPECT_DOUBLE_EQ(menu->scale(), 1.5);
    // Back as they were (the settings are the person's).
    window.setRadialMenuShortcut(before);
    window.setRadialMenuScale(beforeScale);
    dialog->close();
}

}  // namespace
}  // namespace groomlab::app

namespace groomlab::app {
namespace {

TEST(AppRadialProfiles, SaveUseRenameDeleteAndImport) {
    ScopedProfiles scoped;
    const json shipped = ui::Definitions::shipped().get("radialMenu");
    EXPECT_EQ(radial::active(), "Default");
    EXPECT_EQ(radial::radialMenu(shipped), shipped);
    ASSERT_EQ(radial::profiles().size(), 1u);

    json mine = shipped;
    mine["slots"] = 10;
    EXPECT_EQ(radial::save("Mine", mine, true), "Mine");
    EXPECT_THROW(radial::save("MINE", mine, true), radial::Problem);  // (names match ignoring case)
    for (const char* bad : {"", "Default", "a/b", ".x", "active"}) EXPECT_FALSE(radial::nameProblem(bad).isEmpty()) << bad;
    EXPECT_THROW(radial::save("x", json{{"no", "items"}}, true), radial::Problem);

    radial::setActive("mine");
    EXPECT_EQ(radial::active(), "Mine");
    EXPECT_EQ(radial::radialMenu(shipped).value("slots", 0), 10);
    EXPECT_EQ(AppActions::radialMenuSlots(), 10);  // the app's menu reads the profile in use

    EXPECT_EQ(radial::rename("Mine", "Sculpt"), "Sculpt");
    EXPECT_EQ(radial::active(), "Sculpt");  // the one in use, renamed, still in use

    // An export is the profile's file: imported back under a free name.
    QFile file(QDir(radial::folder()).filePath("Sculpt.json"));
    ASSERT_TRUE(file.open(QIODevice::ReadOnly));
    auto [name, menu] = radial::importText(file.readAll(), "Imported");
    file.close();
    EXPECT_EQ(name, "Sculpt");
    EXPECT_EQ(radial::freeName(name), "Sculpt 2");
    EXPECT_EQ(menu.value("slots", 0), 10);
    EXPECT_EQ(radial::importText(QByteArray::fromStdString(shipped.dump()), "Bare").first, "Bare");  // a bare radialMenu
    EXPECT_THROW(radial::importText("{\"nope\": 1}", "x"), radial::Problem);

    // A broken file shows Default; deleting the one in use goes back to Default.
    ASSERT_TRUE(file.open(QIODevice::WriteOnly));
    file.write("{broken");
    file.close();
    EXPECT_EQ(radial::radialMenu(shipped), shipped);
    radial::remove("Sculpt");
    EXPECT_EQ(radial::active(), "Default");
    EXPECT_EQ(radial::profiles().size(), 1u);
}

TEST(AppRadialProfiles, EditorServerAnswersOnlyItsPage) {
    ScopedProfiles scoped;
    const json shipped = ui::Definitions::shipped().get("radialMenu");
    radial::EditorServer server(radial::editorCatalog(), shipped);
    ASSERT_TRUE(server.start());
    const QUrl url = server.url();
    const QByteArray host = "127.0.0.1:" + QByteArray::number(url.port());
    const QByteArray base = url.path().toUtf8();  // /TOKEN/
    auto get = [&](const QByteArray& path, const QByteArray& h = QByteArray()) { return server.answer("GET", base + path, h.isEmpty() ? host : h, {}); };

    // The page, its scripts and an icon, from the resources; the catalog lists what the menu can hold.
    EXPECT_EQ(get("").status, 200);
    EXPECT_TRUE(get("").body.contains("Radial Editor"));
    EXPECT_EQ(get("app.js").status, 200);
    EXPECT_EQ(get("pie.js").type, "text/javascript; charset=utf-8");
    EXPECT_EQ(get("icons/comb").type, "image/svg+xml");
    EXPECT_EQ(get("icons/ui_sliders").status, 200);
    const json catalog = json::parse(get("api/catalog").body.toStdString());
    EXPECT_GE(catalog.at("tools").size(), 10u);
    EXPECT_TRUE(catalog.at("actions").contains("display.tubeShaded"));
    EXPECT_FALSE(catalog.at("icons").empty());

    // Not its page: another token, another host name (DNS rebinding), a path out of the page.
    EXPECT_EQ(server.answer("GET", "/nope/api/profiles", host, {}).status, 403);
    EXPECT_EQ(get("api/profiles", "evil.example:" + QByteArray::number(url.port())).status, 403);
    EXPECT_NE(get("../app.js").status, 200);

    // Saving Default is refused; a new profile is saved and used, and the window would hear of it.
    int changed = 0;
    QObject::connect(&server, &radial::EditorServer::changed, [&changed] { ++changed; });
    json mine = shipped;
    mine["slots"] = 6;
    EXPECT_EQ(server.answer("POST", base + "api/menu", host, QByteArray::fromStdString(json{{"profile", "Default"}, {"radialMenu", mine}}.dump())).status, 400);
    const auto saved = server.answer("POST", base + "api/menu", host,
                                     QByteArray::fromStdString(json{{"profile", "Web"}, {"radialMenu", mine}, {"create", true}, {"activate", true}}.dump()));
    EXPECT_EQ(saved.status, 200);
    EXPECT_EQ(changed, 1);
    EXPECT_EQ(radial::active(), "Web");
    const json read = json::parse(get("api/menu?profile=web").body.toStdString());
    EXPECT_EQ(read.at("profile"), "Web");
    EXPECT_EQ(read.at("radialMenu").value("slots", 0), 6);
    const auto picked = server.answer("POST", base + "api/profiles", host, QByteArray::fromStdString(json{{"op", "activate"}, {"name", "Default"}}.dump()));
    EXPECT_EQ(picked.status, 200);
    EXPECT_EQ(radial::active(), "Default");
}

}  // namespace
}  // namespace groomlab::app
