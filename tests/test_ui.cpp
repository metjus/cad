// UI-layer tests that need no OpenGL and never show a window.
#include "app/AppPaths.h"
#include "app/CommandPalette.h"
#include "app/CommandRegistry.h"
#include "app/Icons.h"
#include "app/MainWindow.h"
#include "app/Preferences.h"
#include "app/SketchMode.h"
#include "app/SketchEditor.h"
#include "app/TimelineWidget.h"
#include "app/UpdateService.h"
#include "app/Version.h"

#include <QApplication>
#include <QDir>
#include <QFile>
#include <QImage>
#include <QFileInfo>
#include <QMenuBar>
#include <QSettings>
#include <QStandardPaths>
#include <QToolBar>
#include <QWidgetAction>
#include <gtest/gtest.h>

#ifdef _WIN32
#include <windows.h>
#include <cstdlib>
#endif

using namespace hcad::app;
using hcad::LengthUnit;

TEST(Version, IsSemVerAndMatchesComponents) {
  const QString v = HCAD_VERSION;
  EXPECT_TRUE(v.startsWith(QString("%1.%2.%3").arg(HCAD_VERSION_MAJOR).arg(HCAD_VERSION_MINOR).arg(HCAD_VERSION_PATCH)));
  EXPECT_STREQ(HCAD_PACK_ID, "HybridCAD.App");
}

TEST(CommandRegistry, TriggerRespectsEnabledAndEmits) {
  QWidget host;
  CommandRegistry reg(&host);
  int runs = 0;
  bool enabled = true;
  CommandDef d{"test.cmd", "Do Thing", "Does a thing", "Test", QKeySequence("Ctrl+Shift+T"), "view-fit", false, [&] { ++runs; }};
  d.enabled = [&] { return enabled; };
  QAction* a = reg.add(d);
  ASSERT_NE(a, nullptr);
  EXPECT_EQ(reg.action("test.cmd"), a);
  EXPECT_FALSE(a->icon().isNull());
  EXPECT_TRUE(a->toolTip().contains("Does a thing"));
  int emitted = 0;
  QObject::connect(&reg, &CommandRegistry::triggered, [&](const QString& id) { if (id == "test.cmd") ++emitted; });
  EXPECT_TRUE(reg.trigger("test.cmd"));
  EXPECT_EQ(runs, 1);
  EXPECT_EQ(emitted, 1);
  a->trigger(); // menu/toolbar/shortcut path
  EXPECT_EQ(runs, 2);
  enabled = false;
  reg.refreshStates();
  EXPECT_FALSE(a->isEnabled());
  EXPECT_FALSE(reg.trigger("test.cmd"));
  EXPECT_EQ(runs, 2);
  EXPECT_FALSE(reg.trigger("no.such"));
}

TEST(CommandRegistry, CheckedStateFollowsModel) {
  QWidget host;
  CommandRegistry reg(&host);
  bool on = false;
  CommandDef d{"test.toggle", "Toggle", "", "Test", {}, {}, true, [&] { on = !on; }};
  d.checked = [&] { return on; };
  QAction* a = reg.add(d);
  reg.trigger("test.toggle");
  EXPECT_TRUE(a->isChecked());
  reg.trigger("test.toggle");
  EXPECT_FALSE(a->isChecked());
}

TEST(CommandRegistry, SearchRanksBestMatchFirstAndSkipsDisabled) {
  QWidget host;
  CommandRegistry reg(&host);
  auto add = [&](const char* id, const char* text, const char* cat, bool en = true) {
    CommandDef d{id, text, "", cat, {}, {}, false, [] {}};
    d.enabled = [en] { return en; };
    reg.add(d);
  };
  add("view.top", "Top View", "View");
  add("view.fitAll", "Fit All", "View");
  add("view.grid", "Show Grid", "View");
  add("x.hidden", "Top Secret", "Test", false);
  const QStringList r = reg.search("top");
  ASSERT_FALSE(r.isEmpty());
  EXPECT_EQ(r.front(), "view.top");
  EXPECT_FALSE(r.contains("x.hidden"));
  EXPECT_EQ(reg.search("grid").front(), "view.grid");
  EXPECT_TRUE(reg.search("qqq").isEmpty());
  EXPECT_EQ(reg.search("").size(), 3);
}

TEST(CommandPalette, FiltersAndRunsCommand) {
  QWidget host;
  CommandRegistry reg(&host);
  int fit = 0;
  reg.add({"view.fitAll", "Fit All", "Frame everything", "View", {}, "fit", false, [&] { ++fit; }});
  reg.add({"view.top", "Top View", "Look from above", "View", {}, "view-top", false, [] {}});
  CommandPalette pal(&reg, &host);
  pal.setQuery("fit");
  ASSERT_EQ(pal.visibleIds().size(), 1);
  EXPECT_EQ(pal.visibleIds().front(), "view.fitAll");
  EXPECT_TRUE(pal.runCurrent());
  EXPECT_EQ(fit, 1);
  // Recently used commands come first for an empty query.
  pal.setQuery("");
  EXPECT_EQ(pal.visibleIds().front(), "view.fitAll");
}

TEST(Icons, EveryIconHasAllStates) {
  const QStringList names = Icons::names();
  EXPECT_GE(names.size(), 20);
  for (const auto& n : names) {
    const QIcon i = Icons::get(n);
    ASSERT_FALSE(i.isNull()) << n.toStdString();
    for (auto mode : {QIcon::Normal, QIcon::Active, QIcon::Disabled})
      EXPECT_FALSE(i.pixmap(24, 24, mode, QIcon::Off).isNull()) << n.toStdString();
    // Checked state uses the accent colour, so it must differ from normal
    // (except the fixed-colour application mark).
    if (n != "app") EXPECT_NE(i.pixmap(24, 24, QIcon::Normal, QIcon::On).toImage(), i.pixmap(24, 24, QIcon::Normal, QIcon::Off).toImage())
      << n.toStdString();
  }
  EXPECT_TRUE(Icons::get("does-not-exist").isNull());
}

TEST(AppPaths, UserDataIsOutsideInstallDir) {
  EXPECT_FALSE(AppPaths::isInside(AppPaths::dataDir(), AppPaths::installDir()));
  EXPECT_FALSE(AppPaths::isInside(AppPaths::logsDir(), AppPaths::installDir()));
  EXPECT_FALSE(AppPaths::isInside(AppPaths::projectsDir(), AppPaths::installDir()));
  EXPECT_TRUE(AppPaths::isInside(AppPaths::logsDir(), AppPaths::dataDir()));
  EXPECT_TRUE(AppPaths::isInside("/a/b/c", "/a/b"));
  EXPECT_FALSE(AppPaths::isInside("/a/bc", "/a/b"));
}

TEST(Preferences, RoundTrip) {
  Preferences p;
  p.units = LengthUnit::Inch;
  p.showWelcome = false;
  p.welcomeCompleted = true;
  p.checkUpdatesOnStartup = false;
  p.updateChannel = "beta";
  p.updateFeed = "C:/feed";
  p.save();
  const Preferences q = Preferences::load();
  EXPECT_EQ(q.units, LengthUnit::Inch);
  EXPECT_FALSE(q.showWelcome);
  EXPECT_TRUE(q.welcomeCompleted);
  EXPECT_FALSE(q.checkUpdatesOnStartup);
  EXPECT_EQ(q.updateChannel, "beta");
  EXPECT_EQ(q.updateFeed, "C:/feed");
  QSettings().clear();
  EXPECT_EQ(Preferences::load().units, LengthUnit::Millimetre);
}

TEST(UpdateService, DeveloperBuildReportsUnsupported) {
  if (UpdateService::velopackEnabled()) GTEST_SKIP() << "Velopack build";
  auto s = UpdateService::create();
  EXPECT_EQ(s->state(), UpdateService::State::Unsupported);
  EXPECT_EQ(s->currentVersion(), HCAD_VERSION);
  s->check();
  EXPECT_EQ(s->state(), UpdateService::State::Unsupported);
  EXPECT_FALSE(s->applyAndRestart());
}

// No decorative UI (brief §4): every menu and toolbar entry is a registered,
// described command, and every command is reachable from a menu.
TEST(MainWindow, MenusAndToolbarsAreGeneratedFromCommands) {
  MainWindow w(Preferences{});
  auto& reg = w.commands();
  ASSERT_GE(reg.all().size(), 30u);
  QSet<QString> inMenus;
  for (QAction* top : w.menuBar()->actions()) {
    ASSERT_NE(top->menu(), nullptr);
    std::function<void(QMenu*)> walk = [&](QMenu* m) {
      for (QAction* a : m->actions()) {
        if (a->isSeparator()) continue;
        if (a->menu()) {
          // Open Recent lists files, not commands.
          if (a->menu()->objectName() != "recentMenu") walk(a->menu());
          continue;
        }
        ASSERT_NE(reg.def(a->objectName()), nullptr) << "menu item without command: " << a->text().toStdString();
        inMenus.insert(a->objectName());
      }
    };
    walk(top->menu());
  }
  for (const auto& d : reg.all()) {
    EXPECT_TRUE(inMenus.contains(d.id)) << "command not in any menu: " << d.id.toStdString();
    EXPECT_FALSE(d.description.isEmpty()) << d.id.toStdString();
    EXPECT_FALSE(d.category.isEmpty()) << d.id.toStdString();
  }
  for (QToolBar* tb : w.findChildren<QToolBar*>())
    for (QAction* a : tb->actions())
      if (!a->isSeparator() && !qobject_cast<QWidgetAction*>(a)) { // widgets (snap step box) are controls, not commands
        EXPECT_NE(reg.def(a->objectName()), nullptr) << a->text().toStdString();
        EXPECT_FALSE(a->icon().isNull()) << "toolbar action without icon: " << a->objectName().toStdString();
      }
  // Shortcuts are unique.
  QHash<QString, QString> seen;
  for (const auto& d : reg.all())
    for (const auto& k : reg.action(d.id)->shortcuts()) {
      const QString key = k.toString();
      EXPECT_FALSE(seen.contains(key)) << key.toStdString() << " used by " << seen.value(key).toStdString() << " and "
                                       << d.id.toStdString();
      seen.insert(key, d.id);
    }
}

TEST(MainWindow, ExampleAndEmptyProjects) {
  MainWindow w(Preferences{});
  w.openExampleProject();
  EXPECT_FALSE(w.document().features().empty());
  EXPECT_NE(w.document().feature("Fillet1"), nullptr);
  w.newEmptyProject(false);
  EXPECT_TRUE(w.document().features().empty());
  EXPECT_TRUE(w.commands().trigger("file.openExample"));
  EXPECT_NE(w.document().feature("Box1"), nullptr);
}

TEST(MainWindow, SelectionModeCommandsAreExclusive) {
  MainWindow w(Preferences{});
  w.commands().trigger("select.edge");
  EXPECT_EQ(w.viewport()->selectionMode(), SelectionMode::Edge);
  EXPECT_TRUE(w.commands().action("select.edge")->isChecked());
  EXPECT_FALSE(w.commands().action("select.object")->isChecked());
  w.commands().trigger("select.face");
  EXPECT_FALSE(w.commands().action("select.edge")->isChecked());
}

TEST(MainWindow, ShortcutsFollowOwnerLayout) {
  // Owner decision 2026-11-29: 1/2/3 = vertex/edge/face (as in Blender's edit
  // mode), 4 = objects; 7/8/9 = front/top/right, Ctrl = opposite side.
  MainWindow w(Preferences{});
  auto key = [&](const char* id) { return w.commands().action(id)->shortcut().toString(); };
  EXPECT_EQ(key("select.vertex"), "1");
  EXPECT_EQ(key("select.edge"), "2");
  EXPECT_EQ(key("select.face"), "3");
  EXPECT_EQ(key("select.object"), "4");
  EXPECT_EQ(key("view.front"), "7");
  EXPECT_EQ(key("view.top"), "8");
  EXPECT_EQ(key("view.right"), "9");
  EXPECT_EQ(key("view.back"), "Ctrl+7");
  EXPECT_EQ(key("view.bottom"), "Ctrl+8");
  EXPECT_EQ(key("view.left"), "Ctrl+9");
  EXPECT_EQ(key("view.iso"), "0");
}

TEST(MainWindow, MeshesAreOpaqueByDefault) {
  MainWindow w(Preferences{});
  EXPECT_FALSE(w.scene().meshTransparent());
  EXPECT_FALSE(w.commands().action("view.meshTransparency")->isChecked());
}

// Draws a 40 x 20 rectangle on XY with the sketch tool, extrudes it 10 mm.
static void drawBlock(MainWindow& w) {
  const std::string sk = w.startSketch(hcad::kernel::SketchPlane::XY);
  ASSERT_TRUE(w.inSketch());
  EXPECT_EQ(w.activeSketch(), sk);
  w.commands().trigger("sketch.rectangle");
  w.sketchMode()->clickAt(0, 0);
  w.sketchMode()->clickAt(40, 20);
  w.finishSketch();
  EXPECT_FALSE(w.inSketch());
  auto* s = dynamic_cast<hcad::doc::SketchFeature*>(w.document().feature(sk));
  ASSERT_NE(s, nullptr);
  ASSERT_EQ(s->entities().size(), 1u);
  EXPECT_EQ(s->param("R1.W")->expression, "40 mm");
  std::string err;
  const std::string ex = w.addExtrude(sk, "10 mm", hcad::doc::ExtrudeOperation::NewBody, {}, &err);
  EXPECT_EQ(err, "");
  EXPECT_EQ(w.document().feature(ex)->status, hcad::doc::FeatureStatus::Ok);
}

TEST(MainWindow, SketchExtrudeChamferFromTheUi) {
  MainWindow w(Preferences{});
  w.newEmptyProject(false);
  drawBlock(w);
  std::string err;
  const std::string ch = w.addEdgeBlend(hcad::doc::EdgeBlendFeature::Kind::Chamfer,
                                        {{"Extrude1", "Edge(Extrude1.End.R1|Extrude1.R1.1)"}}, "2 mm", &err);
  EXPECT_EQ(err, "");
  ASSERT_EQ(ch, "Chamfer1");
  EXPECT_EQ(w.document().feature(ch)->status, hcad::doc::FeatureStatus::Ok);
  // Without edges the command explains what to do instead of failing silently.
  EXPECT_EQ(w.addEdgeBlend(hcad::doc::EdgeBlendFeature::Kind::Fillet, {}, "1 mm", &err), "");
  EXPECT_NE(err.find("Select one or more edges"), std::string::npos);
  // Timeline shows every step with an icon and a hover text.
  auto* tl = w.timeline();
  ASSERT_EQ(tl->items().size(), 3u);
  for (const auto& it : tl->items()) EXPECT_FALSE(it.icon.isNull());
  EXPECT_TRUE(tl->toolTipFor(1).contains("Extrude1"));
  EXPECT_TRUE(tl->toolTipFor(1).contains("10.00 mm"));
}

TEST(MainWindow, SketchOnFaceAndFaceExtrude) {
  MainWindow w(Preferences{});
  w.newEmptyProject(false);
  drawBlock(w);
  std::string err;
  // A curved or unknown face is refused with a reason, nothing is added.
  EXPECT_EQ(w.startSketchOnFace("Extrude1", "Extrude1.Nope", &err), "");
  EXPECT_FALSE(err.empty());
  EXPECT_FALSE(w.inSketch());
  EXPECT_EQ(w.document().features().size(), 2u);

  const std::string sk = w.startSketchOnFace("Extrude1", "Extrude1.End.R1", &err);
  ASSERT_FALSE(sk.empty()) << err;
  ASSERT_TRUE(w.inSketch());
  // The sketch plane is the top face; the body stays visible while sketching.
  EXPECT_NEAR(w.sketchMode()->frame().Location().Z(), 10, 1e-9);
  EXPECT_EQ(w.document().tipFeatures().size(), 2u);
  w.setSnapStep(5);
  EXPECT_EQ(w.sketchMode()->snapStep(), 5.0);
  EXPECT_EQ(w.viewport()->gridStep(), 5.0);
  w.commands().trigger("sketch.circle");
  w.sketchMode()->clickAt(20, 10);
  w.sketchMode()->clickAt(25, 10);
  w.finishSketch();
  EXPECT_EQ(w.viewport()->gridStep(), 10.0); // back to the normal grid
  const std::string cut = w.addExtrude(sk, "-4 mm", hcad::doc::ExtrudeOperation::Cut, "Extrude1", &err);
  EXPECT_EQ(err, "");
  EXPECT_EQ(w.document().feature(cut)->status, hcad::doc::FeatureStatus::Ok);

  // Pull the front face (y = 0) out by 5 mm.
  const std::string pull = w.addFaceExtrude(cut, "Extrude1.R1.1", "5 mm", hcad::doc::ExtrudeOperation::Join, &err);
  EXPECT_EQ(err, "");
  ASSERT_EQ(w.document().feature(pull)->status, hcad::doc::FeatureStatus::Ok);
  auto tips = w.document().tipFeatures();
  ASSERT_EQ(tips.size(), 1u);
  EXPECT_EQ(tips[0]->id(), pull);
  EXPECT_EQ(w.timeline()->items().size(), 5u);
  w.undo();
  EXPECT_EQ(w.document().features().size(), 4u);
}

// Owner report: a second rectangle right next to the first gave an error.
TEST(MainWindow, TouchingRectanglesInOneSketch) {
  MainWindow w(Preferences{});
  w.newEmptyProject(false);
  const std::string sk = w.startSketch(hcad::kernel::SketchPlane::XY);
  w.commands().trigger("sketch.rectangle");
  w.sketchMode()->clickAt(0, 0);
  w.sketchMode()->clickAt(20, 20);
  w.sketchMode()->clickAt(20, 0);
  w.sketchMode()->clickAt(40, 10);
  w.finishSketch();
  const auto* s = w.document().feature(sk);
  EXPECT_EQ(s->status, hcad::doc::FeatureStatus::Ok) << s->error;
  std::string err;
  const std::string ex = w.addExtrude(sk, "5 mm", hcad::doc::ExtrudeOperation::NewBody, {}, &err);
  EXPECT_EQ(err, "");
  EXPECT_EQ(w.document().feature(ex)->result.body.shape().ShapeType(), TopAbs_SOLID);
}

TEST(MainWindow, ExportsBodiesAsStlAndStep) {
  MainWindow w(Preferences{});
  w.newEmptyProject(false);
  EXPECT_TRUE(w.exportBodyIds().empty());
  EXPECT_FALSE(w.commands().action("file.exportStl")->isEnabled());
  w.openExampleProject();
  w.commands().refreshStates();
  const auto ids = w.exportBodyIds();
  ASSERT_FALSE(ids.empty());
  for (const auto& id : ids) EXPECT_EQ(dynamic_cast<const hcad::doc::SketchFeature*>(w.document().feature(id)), nullptr);
  EXPECT_TRUE(w.commands().action("file.exportStl")->isEnabled());
  EXPECT_TRUE(w.commands().action("file.exportStep")->isEnabled());
  const QString dir = QDir::temp().filePath("hcad_ui_export");
  QDir().mkpath(dir);
  int low = 0, high = 0;
  EXPECT_EQ(w.exportFile(dir + "/low.stl", MainWindow::ExportFormat::Stl, 0, false, &low), "");
  EXPECT_EQ(w.exportFile(dir + "/high.stl", MainWindow::ExportFormat::Stl, 2, false, &high), "");
  EXPECT_GT(high, low);
  EXPECT_EQ(QFileInfo(dir + "/high.stl").size(), 84 + 50 * qint64(high));
  EXPECT_EQ(w.exportFile(dir + "/part.step", MainWindow::ExportFormat::Step), "");
  QFile step(dir + "/part.step");
  ASSERT_TRUE(step.open(QIODevice::ReadOnly));
  EXPECT_TRUE(step.read(64).startsWith("ISO-10303-21"));
  QDir(dir).removeRecursively();
}

TEST(SketchEditing, SelectMoveReshapeDeleteAndDimensions) {
  MainWindow w(Preferences{});
  w.newEmptyProject(false);
  const std::string sk = w.startSketch(hcad::kernel::SketchPlane::XY);
  EXPECT_EQ(w.sketchMode()->tool(), SketchMode::Tool::Rectangle); // empty sketch opens for drawing
  w.sketchMode()->clickAt(0, 0);
  w.sketchMode()->clickAt(20, 10);
  w.commands().trigger("sketch.circle");
  w.sketchMode()->clickAt(50, 0);
  w.sketchMode()->clickAt(55, 0);
  auto sketch = [&] { return static_cast<const hcad::doc::SketchFeature*>(w.document().feature(sk)); };
  SketchEditor* ed = w.sketchEditor();
  EXPECT_FALSE(ed->enabled());

  // Esc leaves the drawing tool for Select, where the editor is on.
  EXPECT_TRUE(w.sketchMode()->toolKey(Qt::Key_Escape));
  EXPECT_EQ(w.sketchMode()->tool(), SketchMode::Tool::None);
  EXPECT_TRUE(ed->enabled());
  EXPECT_TRUE(w.commands().action("sketch.select")->isChecked());

  // Hit testing: outline, inside, nothing.
  EXPECT_EQ(ed->entityAt(gp_Pnt2d(10, 0.2), 0.5), "R1");
  EXPECT_EQ(ed->entityAt(gp_Pnt2d(5, 5), 0.5), "R1");
  EXPECT_EQ(ed->entityAt(gp_Pnt2d(50, 1), 0.5), "C1");
  EXPECT_EQ(ed->entityAt(gp_Pnt2d(30, 30), 0.5), "");

  // Move the whole rectangle.
  ASSERT_TRUE(ed->select("R1"));
  EXPECT_EQ(ed->gripAt("R1", gp_Pnt2d(20.1, 10), 0.5), 2);
  ASSERT_EQ(ed->beginDrag("R1", -1, gp_Pnt2d(5, 5)), "");
  ed->dragTo(gp_Pnt2d(8, 9));
  ed->endDrag();
  EXPECT_DOUBLE_EQ(sketch()->value("R1.X"), 3);
  EXPECT_DOUBLE_EQ(sketch()->value("R1.Y"), 4);
  EXPECT_DOUBLE_EQ(sketch()->value("R1.W"), 20);
  ASSERT_TRUE(w.commands().trigger("edit.undo")); // one undo step per drag
  EXPECT_DOUBLE_EQ(sketch()->value("R1.X"), 0);

  // Drag the top-right corner; the opposite corner stays put, also when the
  // drag crosses it.
  ASSERT_EQ(ed->beginDrag("R1", 2, gp_Pnt2d(20, 10)), "");
  ed->dragTo(gp_Pnt2d(30, 25));
  EXPECT_DOUBLE_EQ(sketch()->value("R1.W"), 30);
  EXPECT_DOUBLE_EQ(sketch()->value("R1.H"), 25);
  ed->dragTo(gp_Pnt2d(-5, -6));
  ed->endDrag();
  EXPECT_DOUBLE_EQ(sketch()->value("R1.X"), -5);
  EXPECT_DOUBLE_EQ(sketch()->value("R1.Y"), -6);
  EXPECT_DOUBLE_EQ(sketch()->value("R1.W"), 5);
  EXPECT_DOUBLE_EQ(sketch()->value("R1.H"), 6);
  EXPECT_EQ(sketch()->status, hcad::doc::FeatureStatus::Ok) << sketch()->error;

  // Circle: rim grip sets the diameter, centre grip moves it.
  ASSERT_EQ(ed->beginDrag("C1", 1, gp_Pnt2d(55, 0)), "");
  ed->dragTo(gp_Pnt2d(58, 0));
  ed->endDrag();
  EXPECT_DOUBLE_EQ(sketch()->value("C1.D"), 16);
  ASSERT_EQ(ed->beginDrag("C1", 0, gp_Pnt2d(50, 0)), "");
  ed->dragTo(gp_Pnt2d(60, 10));
  ed->endDrag();
  EXPECT_DOUBLE_EQ(sketch()->value("C1.X"), 60);
  EXPECT_DOUBLE_EQ(sketch()->value("C1.D"), 16);

  // Dimensions of the selected shape; typing a value or an expression.
  ASSERT_TRUE(ed->select("R1"));
  const auto dims = ed->dimensions();
  ASSERT_EQ(dims.size(), 2u);
  EXPECT_EQ(dims[0].key, "R1.W");
  EXPECT_EQ(ed->editDimension("R1.W", "35"), "");
  EXPECT_EQ(w.document().feature(sk)->param("R1.W")->expression, "35 mm");
  EXPECT_EQ(ed->editDimension("R1.H", "4 mm * 3"), "");
  EXPECT_DOUBLE_EQ(sketch()->value("R1.H"), 12);
  const size_t undoDepth = w.undoStack().undoCount();
  EXPECT_NE(ed->editDimension("R1.W", "-2"), ""); // rejected, value kept, no undo step
  EXPECT_EQ(w.document().feature(sk)->param("R1.W")->expression, "35 mm");
  EXPECT_EQ(w.undoStack().undoCount(), undoDepth);

  // A value driven by an expression is not overwritten by dragging.
  EXPECT_NE(ed->beginDrag("R1", 2, gp_Pnt2d(30, 6)), "");
  EXPECT_FALSE(ed->dragging());
  EXPECT_EQ(ed->beginDrag("R1", -1, gp_Pnt2d(0, 0)), ""); // moving only touches X and Y
  ed->endDrag();

  // Delete key removes the selected shape.
  EXPECT_TRUE(w.sketchMode()->toolKey(Qt::Key_Delete));
  EXPECT_EQ(sketch()->entities().size(), 1u);
  EXPECT_EQ(ed->selected(), "");

  // Esc with nothing selected finishes the sketch; editing it again opens in Select.
  EXPECT_TRUE(w.sketchMode()->toolKey(Qt::Key_Escape));
  EXPECT_FALSE(w.inSketch());
  EXPECT_FALSE(ed->enabled());
  w.editSketch(sk);
  EXPECT_EQ(w.sketchMode()->tool(), SketchMode::Tool::None);
  EXPECT_TRUE(ed->enabled());
  w.finishSketch();
}

TEST(SketchConstraintsUi, LinesArcsConstraintsAndDimensions) {
  MainWindow w(Preferences{});
  w.newEmptyProject(false);
  const std::string sk = w.startSketch(hcad::kernel::SketchPlane::XY);
  auto sketch = [&] { return static_cast<const hcad::doc::SketchFeature*>(w.document().feature(sk)); };
  using T = hcad::doc::SketchConstraint::Type;
  using S = hcad::doc::SketchSolveInfo::State;
  // A closed chain of four lines: joined ends and horizontal / vertical rules.
  w.commands().trigger("sketch.line");
  ASSERT_EQ(w.sketchMode()->tool(), SketchMode::Tool::Line);
  w.sketchMode()->clickAt(5, 5);
  w.sketchMode()->clickAt(35, 5);
  w.sketchMode()->clickAt(35, 25);
  w.sketchMode()->clickAt(5, 25);
  w.sketchMode()->clickAt(5, 5); // back on the first point closes the chain
  ASSERT_EQ(sketch()->entities().size(), 4u);
  int coincident = 0, hv = 0;
  for (const auto& c : sketch()->constraints()) {
    if (c.type == T::Coincident) ++coincident;
    if (c.type == T::Horizontal || c.type == T::Vertical) ++hv;
  }
  EXPECT_EQ(coincident, 4);
  EXPECT_EQ(hv, 4);
  EXPECT_FALSE(sketch()->result.body.isNull()); // the loop is a profile
  EXPECT_EQ(sketch()->solveInfo().state, S::Under);
  EXPECT_EQ(sketch()->solveInfo().dof, 4);
  EXPECT_TRUE(w.undo()); // one undo step per line
  EXPECT_EQ(sketch()->entities().size(), 3u);
  EXPECT_TRUE(w.redo());
  EXPECT_EQ(sketch()->entities().size(), 4u);

  // Constraints from the selection.
  EXPECT_TRUE(w.sketchMode()->toolKey(Qt::Key_Escape));
  SketchEditor* ed = w.sketchEditor();
  std::string err;
  ed->select({});
  EXPECT_EQ(w.applySketchConstraint(T::Parallel, &err), "");
  EXPECT_NE(err.find("Select two lines"), std::string::npos);
  ASSERT_TRUE(ed->select("L1"));
  const std::string d1 = w.applySketchConstraint(T::Distance, &err); // length of L1
  ASSERT_FALSE(d1.empty()) << err;
  ASSERT_TRUE(ed->select("L2"));
  const std::string d2 = w.applySketchConstraint(T::Distance, &err);
  ASSERT_FALSE(d2.empty()) << err;
  ASSERT_TRUE(ed->select("L1.P1"));
  ASSERT_TRUE(ed->toggle("O"));
  ASSERT_FALSE(w.applySketchConstraint(T::Coincident, &err).empty()) << err;
  EXPECT_EQ(sketch()->solveInfo().state, S::Full);
  EXPECT_NEAR(sketch()->value("L1.X1"), 0, 1e-6);
  EXPECT_NEAR(sketch()->value("L2.Y2"), 20, 1e-6);
  // Typing a dimension drives the geometry; the rest follows.
  EXPECT_EQ(ed->editDimension(d1, "40"), "");
  EXPECT_NEAR(sketch()->value("L3.X1"), 40, 1e-6);
  // A redundant rule is refused with a reason and changes nothing.
  const size_t before = sketch()->constraints().size();
  ASSERT_TRUE(ed->select("L1"));
  EXPECT_EQ(w.applySketchConstraint(T::Horizontal, &err), "");
  EXPECT_FALSE(err.empty());
  EXPECT_EQ(sketch()->constraints().size(), before);
  // Dragging a fully constrained point is refused.
  EXPECT_NE(ed->beginDrag("L1", 0, gp_Pnt2d(0, 0)), "");

  // A construction line is not a profile edge and can be the revolve axis.
  w.commands().trigger("sketch.line");
  w.sketchMode()->clickAt(-10, 0);
  w.sketchMode()->clickAt(-10, 30);
  EXPECT_TRUE(w.sketchMode()->toolKey(Qt::Key_Escape));
  ASSERT_TRUE(ed->select("L5"));
  EXPECT_TRUE(w.toggleConstruction());
  EXPECT_TRUE(sketch()->entity("L5")->construction);
  // An arc whose start snaps onto a line end gets joined to it.
  w.commands().trigger("sketch.arc");
  w.sketchMode()->clickAtRef(40, 20, "L2.P2");
  w.sketchMode()->clickAt(60, 20);
  w.sketchMode()->clickAt(50, 30);
  ASSERT_NE(sketch()->entity("A1"), nullptr);
  bool joined = false;
  for (const auto& c : sketch()->constraints())
    if (c.type == T::Coincident && std::find(c.refs.begin(), c.refs.end(), "L2.P2") != c.refs.end()) joined = true;
  EXPECT_TRUE(joined);
  w.finishSketch();
  EXPECT_FALSE(w.addRevolve(sk, hcad::doc::RevolveAxis::SketchV, "360 deg", hcad::doc::ExtrudeOperation::NewBody, {}, &err).empty())
      << err;
}

TEST(ModelSteps, ShellPatternMirrorPlanesAndParametersFromTheUi) {
  MainWindow w(Preferences{});
  w.newEmptyProject(false);
  drawBlock(w); // Sketch1 + Extrude1: 40 x 20 x 10
  using Op = hcad::doc::ExtrudeOperation;
  std::string err;
  // Nothing selected: shell explains what to pick and adds nothing.
  const size_t steps = w.document().features().size();
  EXPECT_EQ(w.addShell({}, "2 mm", &err), "");
  EXPECT_NE(err.find("Select the faces"), std::string::npos);
  EXPECT_EQ(w.document().features().size(), steps);
  const std::string sh = w.addShell({{"Extrude1", "Extrude1.End.R1"}}, "2 mm", &err);
  ASSERT_FALSE(sh.empty());
  EXPECT_EQ(err, "");
  EXPECT_EQ(w.document().tipFeatures().size(), 1u);
  EXPECT_TRUE(w.undo());
  EXPECT_EQ(w.document().features().size(), steps);
  EXPECT_TRUE(w.redo());

  // Construction plane above the block, a sketch on it, joined back on.
  const std::string pl = w.addConstruction(std::make_unique<hcad::doc::ConstructionPlaneFeature>("Plane1", hcad::kernel::SketchPlane::XY, "10 mm"), &err);
  ASSERT_EQ(pl, "Plane1") << err;
  const std::string sk2 = w.startSketchOnPlane(pl, &err);
  ASSERT_FALSE(sk2.empty()) << err;
  EXPECT_NEAR(w.sketchMode()->frame().Location().Z(), 10, 1e-9);
  w.commands().trigger("sketch.circle");
  w.sketchMode()->clickAt(10, 10);
  w.sketchMode()->clickAt(12, 10);
  w.finishSketch();
  const std::string boss = w.addExtrude(sk2, "5 mm", Op::Join, sh, &err);
  ASSERT_FALSE(boss.empty());
  EXPECT_EQ(err, "");
  // Repeat the boss three times along X, then mirror the body about YZ.
  const std::string pat = w.addPattern(
    std::make_unique<hcad::doc::PatternFeature>(w.document().nextId("Pattern"), hcad::doc::PatternFeature::Kind::Linear, boss, "X", "3", "10 mm", boss),
    &err);
  ASSERT_FALSE(pat.empty());
  EXPECT_EQ(err, "");
  const std::string mi = w.addMirror(std::make_unique<hcad::doc::MirrorFeature>(w.document().nextId("Mirror"), pat, "YZ"), &err);
  ASSERT_FALSE(mi.empty());
  EXPECT_EQ(err, "");
  for (const auto& f : w.document().features()) EXPECT_EQ(f->error, "") << f->id();
  // The timeline shows the new steps with their own icons.
  for (const auto& it : w.timeline()->items()) EXPECT_FALSE(it.icon.isNull());
  // Model commands exist and are enabled outside a sketch.
  for (const char* id : {"create.sweep", "create.loft", "create.shell", "create.draft", "create.combine", "create.patternLinear",
                         "create.patternCircular", "create.mirror", "construct.plane", "construct.axis", "edit.parameters"}) {
    ASSERT_NE(w.commands().action(id), nullptr) << id;
    EXPECT_TRUE(w.commands().action(id)->isEnabled()) << id;
  }

  // Parameter manager: add, use, rename (users follow), refuse delete while used.
  EXPECT_EQ(w.addParameter("Wall", "3 mm", "shell wall"), "");
  EXPECT_NE(w.addParameter("Wall", "1 mm"), "");
  w.document().feature(sh)->param("Thickness")->expression = "Wall";
  w.recomputeAndRefresh();
  EXPECT_EQ(w.renameParameter("Wall", "WallThickness"), "");
  EXPECT_EQ(w.document().feature(sh)->param("Thickness")->expression, "WallThickness");
  EXPECT_NE(w.removeParameter("WallThickness"), "");
  EXPECT_TRUE(w.document().parameters().find("WallThickness"));
  EXPECT_TRUE(w.undo()); // rename undone
  EXPECT_TRUE(w.document().parameters().find("Wall"));
}

TEST(MainWindow, RevolveFromTheUi) {
  MainWindow w(Preferences{});
  w.newEmptyProject(false);
  EXPECT_TRUE(w.commands().action("create.revolve")->isEnabled());
  const std::string sk = w.startSketch(hcad::kernel::SketchPlane::XZ);
  w.sketchMode()->clickAt(20, 0);
  w.sketchMode()->clickAt(25, 30);
  EXPECT_FALSE(w.commands().action("create.revolve")->isEnabled()); // not inside a sketch
  w.finishSketch();
  // Prompts are off in tests: the command picks the free axis and turns 360 degrees.
  ASSERT_TRUE(w.commands().trigger("create.revolve"));
  const auto tips = w.document().tipFeatures();
  ASSERT_EQ(tips.size(), 1u);
  const auto* rv = dynamic_cast<const hcad::doc::RevolveFeature*>(tips[0]);
  ASSERT_NE(rv, nullptr);
  EXPECT_EQ(rv->status, hcad::doc::FeatureStatus::Ok) << rv->error;
  EXPECT_EQ(rv->axis, hcad::doc::RevolveAxis::SketchV);
  std::string err;
  const std::string sk2 = w.startSketch(hcad::kernel::SketchPlane::XY);
  w.sketchMode()->clickAt(-5, -5);
  w.sketchMode()->clickAt(5, 5);
  w.finishSketch();
  const std::string ex = w.addExtrude(sk2, "3 mm", hcad::doc::ExtrudeOperation::NewBody, {}, &err);
  auto* x = static_cast<hcad::doc::ExtrudeFeature*>(w.document().feature(ex));
  x->setExtent(hcad::doc::ExtrudeExtent::Symmetric);
  w.recomputeAndRefresh();
  EXPECT_EQ(x->status, hcad::doc::FeatureStatus::Ok) << x->error;
  EXPECT_EQ(x->summary().find("both sides") != std::string::npos, true);
}

TEST(MainWindow, MeasureAndSectionCommands) {
  MainWindow w(Preferences{});
  w.openExampleProject();
  ASSERT_NE(w.commands().action("inspect.measure"), nullptr);
  ASSERT_NE(w.commands().action("inspect.section"), nullptr);
  const auto m = w.measureRefs({{"Fillet1", "Box1.Top"}});
  ASSERT_TRUE(m.ok()) << m.error;
  ASSERT_FALSE(m.rows.empty());
  EXPECT_EQ(m.rows.front().first, "Area");
  EXPECT_FALSE(w.measureRefs({}).ok());
  w.setSection(true, 1, 5);
  EXPECT_TRUE(w.sectionOn());
  w.setSection(false);
  EXPECT_FALSE(w.sectionOn());
}

TEST(MainWindow, ReferencePictureInsertCalibrateUndoSave) {
  MainWindow w(Preferences{});
  w.newEmptyProject(false);
  const QString dir = QDir::temp().filePath("hcad_ui_image");
  QDir().mkpath(dir);
  QImage pic(200, 100, QImage::Format_RGB32);
  pic.fill(Qt::white);
  ASSERT_TRUE(pic.save(dir + "/plan.png"));
  QFile junk(dir + "/junk.png");
  ASSERT_TRUE(junk.open(QIODevice::WriteOnly));
  junk.write("not a picture");
  junk.close();
  EXPECT_NE(w.importImageFile(dir + "/junk.png", hcad::kernel::SketchPlane::XY), "");
  EXPECT_TRUE(w.document().images().empty());

  ASSERT_EQ(w.importImageFile(dir + "/plan.png", hcad::kernel::SketchPlane::XZ, 100), "");
  ASSERT_EQ(w.document().images().size(), 1u);
  const auto& im = w.document().images()[0];
  EXPECT_EQ(im.pixelWidth, 200);
  EXPECT_DOUBLE_EQ(im.height(), 50);
  EXPECT_DOUBLE_EQ(im.centerU, 50); // lower-left corner on the origin
  EXPECT_TRUE(w.isModified());

  // 10 mm on the picture are really 25 mm.
  EXPECT_EQ(w.calibrateImage("Image1", gp_Pnt2d(0, 0), gp_Pnt2d(10, 0), 25), "");
  EXPECT_DOUBLE_EQ(w.document().images()[0].width, 250);
  EXPECT_NE(w.calibrateImage("Image1", gp_Pnt2d(0, 0), gp_Pnt2d(0, 0), 25), "");
  ASSERT_TRUE(w.undo());
  EXPECT_DOUBLE_EQ(w.document().images()[0].width, 100);
  ASSERT_TRUE(w.redo());

  const QString path = dir + "/with_picture.hcad";
  ASSERT_TRUE(w.saveProjectTo(path));
  w.newEmptyProject(false);
  EXPECT_TRUE(w.document().images().empty());
  ASSERT_TRUE(w.openProjectFile(path));
  ASSERT_EQ(w.document().images().size(), 1u);
  EXPECT_DOUBLE_EQ(w.document().images()[0].width, 250);
  EXPECT_EQ(w.document().images()[0].plane, hcad::kernel::SketchPlane::XZ);
  // A picture is never exported.
  EXPECT_TRUE(w.exportBodyIds().empty());
  w.deleteImage("Image1");
  EXPECT_TRUE(w.document().images().empty());
  ASSERT_TRUE(w.undo());
  EXPECT_EQ(w.document().images().size(), 1u);
  QDir(dir).removeRecursively();
}

TEST(MainWindow, UndoRedoAndUnsavedChanges) {
  MainWindow w(Preferences{});
  w.newEmptyProject(false);
  EXPECT_FALSE(w.isModified());
  EXPECT_FALSE(w.commands().action("edit.undo")->isEnabled());
  drawBlock(w);
  EXPECT_TRUE(w.isModified());
  EXPECT_TRUE(w.windowTitle().contains("Untitled"));
  const size_t steps = w.document().features().size();
  ASSERT_TRUE(w.commands().trigger("edit.undo")); // removes the extrude
  EXPECT_EQ(w.document().features().size(), steps - 1);
  ASSERT_TRUE(w.commands().trigger("edit.redo"));
  EXPECT_EQ(w.document().features().size(), steps);
  // Undo is not a timeline step.
  EXPECT_EQ(w.timeline()->items().size(), steps);
  while (w.undo()) {}
  EXPECT_TRUE(w.document().features().empty());
  EXPECT_FALSE(w.isModified());
}

TEST(MainWindow, SaveOpenAndRecentFiles) {
  const QString path = QDir::temp().filePath("hcad_ui_roundtrip.hcad");
  QFile::remove(path);
  {
    MainWindow w(Preferences{});
    w.newEmptyProject(false);
    drawBlock(w);
    ASSERT_TRUE(w.saveProjectTo(path));
    EXPECT_FALSE(w.isModified());
    EXPECT_TRUE(w.windowTitle().contains("hcad_ui_roundtrip.hcad"));
    EXPECT_EQ(w.recentFiles().value(0), QFileInfo(path).absoluteFilePath());
    w.document().parameters().add("X", "1 mm");
    EXPECT_TRUE(w.isModified());
  }
  MainWindow w(Preferences{});
  ASSERT_TRUE(w.openProjectFile(path));
  EXPECT_FALSE(w.isModified());
  EXPECT_EQ(w.projectPath(), QFileInfo(path).absoluteFilePath());
  ASSERT_NE(w.document().feature("Extrude1"), nullptr);
  EXPECT_EQ(w.document().feature("Extrude1")->status, hcad::doc::FeatureStatus::Ok);
  EXPECT_FALSE(w.openProjectFile(path + ".missing"));
  QFile::remove(path);
}

TEST(MainWindow, TimelineMarkerAndDeletingSteps) {
  MainWindow w(Preferences{});
  w.newEmptyProject(false);
  drawBlock(w);
  w.setMarker(1); // only the sketch is computed
  EXPECT_EQ(w.document().rollbackIndex(), 0);
  EXPECT_EQ(w.timeline()->activeCount(), 1);
  EXPECT_EQ(w.document().feature("Extrude1")->status, hcad::doc::FeatureStatus::RolledBack);
  EXPECT_EQ(w.deleteStepsAfterMarker(false), 1);
  EXPECT_EQ(w.document().features().size(), 1u);
  ASSERT_TRUE(w.undo());
  EXPECT_EQ(w.document().features().size(), 2u);
  // Deleting a step that others use keeps them, marked as errors.
  w.setMarker(2);
  ASSERT_TRUE(w.deleteFeature("Sketch1"));
  ASSERT_NE(w.document().feature("Extrude1"), nullptr);
  EXPECT_EQ(w.document().feature("Extrude1")->status, hcad::doc::FeatureStatus::Error);
  EXPECT_EQ(w.timeline()->items().front().status, hcad::doc::FeatureStatus::Error);
}

TEST(MainWindow, EditingAnOldSketchUpdatesLaterSteps) {
  MainWindow w(Preferences{});
  w.newEmptyProject(false);
  drawBlock(w);
  w.editSketch("Sketch1");
  EXPECT_EQ(w.document().rollbackIndex(), 0); // model shown as it was at the sketch
  w.commands().trigger("sketch.circle");
  w.sketchMode()->clickAt(20, 10);
  w.sketchMode()->clickAt(24, 10); // 8 mm hole
  w.finishSketch();
  EXPECT_EQ(w.document().rollbackIndex(), -1); // marker back at the end
  auto* ex = w.document().feature("Extrude1");
  ASSERT_EQ(ex->status, hcad::doc::FeatureStatus::Ok);
  EXPECT_TRUE(ex->result.body.resolve("Extrude1.C1.1")); // the hole wall exists now
}

TEST(MainWindow, RecoversAutosaveOfACrashedSession) {
  MainWindow a(Preferences{});
  a.newEmptyProject(false);
  drawBlock(a);
  a.autosaveNow();
  ASSERT_TRUE(QFile::exists(a.autosavePath()));
  // Simulate a crash: copy the backup under another session id without a lock.
  const QString orphan = QFileInfo(a.autosavePath()).absolutePath() + "/crashed-session.hcad";
  QFile::remove(orphan);
  ASSERT_TRUE(QFile::copy(a.autosavePath(), orphan));
  MainWindow b(Preferences{});
  EXPECT_TRUE(b.checkRecovery(false));
  EXPECT_NE(b.document().feature("Extrude1"), nullptr);
  EXPECT_TRUE(b.isModified()); // recovered work is not saved yet
  EXPECT_FALSE(QFile::exists(orphan));
  // A running session's backup is never taken over.
  EXPECT_TRUE(QFile::exists(a.autosavePath()));
}

int main(int argc, char** argv) {
#ifdef _WIN32
  // Never block a CI run on an error dialog (crash, abort, missing plugin).
  SetErrorMode(SEM_FAILCRITICALERRORS | SEM_NOGPFAULTERRORBOX | SEM_NOOPENFILEERRORBOX);
  _set_abort_behavior(0, _WRITE_ABORT_MSG | _CALL_REPORTFAULT);
#endif
  ::testing::InitGoogleTest(&argc, argv);
  if (::testing::GTEST_FLAG(list_tests)) return RUN_ALL_TESTS(); // test discovery: no Qt start-up
#ifndef _WIN32
  qputenv("QT_QPA_PLATFORM", "offscreen"); // no X server needed
#endif
  // (On Windows the native platform plugin works without showing windows.)
  QStandardPaths::setTestModeEnabled(true);
  QApplication app(argc, argv);
  app.setProperty("hcad.noPrompts", true); // never block on a question box
  QApplication::setOrganizationName("HybridCAD");
  QApplication::setApplicationName("HybridCAD-UnitTest");
  QSettings().clear();
  const int rc = RUN_ALL_TESTS();
  QSettings().clear();
  return rc;
}
