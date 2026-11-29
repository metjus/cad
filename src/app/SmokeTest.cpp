#include "app/SmokeTest.h"
#include "app/MainWindow.h"
#include "app/CommandPalette.h"
#include "app/PreferencesDialog.h"
#include "app/WelcomeDialog.h"
#include "app/SketchMode.h"
#include "app/SketchEditor.h"
#include "app/DragHandle.h"
#include "app/TimelineWidget.h"
#include "document/Features.h"

#include <BRepGProp.hxx>
#include <GProp_GProps.hxx>

#include <QApplication>
#include <QImage>
#include <QLabel>
#include <QSlider>
#include <QDoubleSpinBox>
#include <QComboBox>
#include <QLineEdit>
#include <QKeyEvent>
#include <QDir>
#include <QElapsedTimer>
#include <QFile>
#include <QPainter>
#include <QMouseEvent>
#include <QTimer>
#include <Graphic3d_Camera.hxx>
#include <algorithm>
#include <cmath>
#include <cstdio>

namespace hcad::app {
namespace {

struct Runner {
  MainWindow* w;
  QString dir;
  QString mesh;
  int failures = 0;

  void check(bool ok, const QString& what) {
    std::printf("[%s] %s\n", ok ? "PASS" : "FAIL", what.toUtf8().constData());
    std::fflush(stdout);
    if (!ok) ++failures;
  }
  void settle() {
    w->viewport()->finishAnimation();
    for (int i = 0; i < 10; ++i) QApplication::processEvents();
    w->viewport()->redraw();
    QApplication::processEvents();
  }
  // Screenshot of a top-level dialog on its own.
  void shotDialog(QWidget* dlg, const QString& name) {
    dlg->show();
    settle();
    check(dlg->grab().save(dir + "/" + name + ".png"), "screenshot " + name);
    dlg->hide();
  }
  void shot(const QString& name, QWidget* overlay = nullptr) {
    settle();
    // Widgets are grabbed by Qt; the native OpenGL viewport is rendered by
    // OCCT (V3d_View::Dump) and composited into its rectangle. Screen grabs of
    // GL windows are unreliable on virtual X servers.
    const QString vp = dir + "/" + name + "_viewport.png";
    check(w->viewport()->dump(vp), "viewport render " + name);
    QPixmap pm = w->grab();
    {
      QPainter p(&pm);
      const QRect rect(w->viewport()->mapTo(w, QPoint(0, 0)), w->viewport()->size());
      p.drawImage(rect, QImage(vp));
    }
    if (overlay && overlay->isVisible()) {
      QPainter p(&pm);
      p.drawPixmap(overlay->mapToGlobal(QPoint(0, 0)) - w->mapToGlobal(QPoint(0, 0)), overlay->grab());
    }
    QFile::remove(vp);
    check(pm.save(dir + "/" + name + ".png"), "screenshot " + name);
  }
  // Picks the centroid of a persistently named sub-shape of a feature body.
  bool pickRef(const std::string& featureId, const std::string& ref, bool add = false) {
    w->viewport()->finishAnimation();
    const auto* f = w->document().feature(featureId);
    if (!f) return false;
    auto s = f->result.body.resolve(ref);
    if (!s) return false;
    GProp_GProps p;
    if (s->ShapeType() == TopAbs_FACE) BRepGProp::SurfaceProperties(*s, p);
    else if (s->ShapeType() == TopAbs_EDGE) BRepGProp::LinearProperties(*s, p);
    else { BRepGProp::LinearProperties(*s, p); }
    gp_Pnt c = s->ShapeType() == TopAbs_VERTEX ? BRep_Tool_Pnt(*s) : p.CentreOfMass();
    QPoint px = w->viewport()->project(c.X(), c.Y(), c.Z());
    w->viewport()->pickAtPixel(px.x(), px.y(), add);
    settle();
    return true;
  }
  static gp_Pnt BRep_Tool_Pnt(const TopoDS_Shape& v);
};

} // namespace
} // namespace hcad::app

#include <BRep_Tool.hxx>
#include <TopoDS.hxx>
gp_Pnt hcad::app::Runner::BRep_Tool_Pnt(const TopoDS_Shape& v) { return BRep_Tool::Pnt(TopoDS::Vertex(v)); }

namespace hcad::app {

void runSmokeTest(MainWindow* w, const QString& outDir, const QString& meshPath) {
  QDir().mkpath(outDir);
  QTimer::singleShot(1500, w, [w, outDir, meshPath] {
    Runner r{w, outDir, meshPath};
    r.settle();
    w->viewport()->fitAll();
    r.settle();
    const auto& doc = w->document();
    r.check(doc.feature("Fillet1") && doc.feature("Fillet1")->status == doc::FeatureStatus::Ok, "demo history computed");
    r.shot("01_overview");

    w->setSelectionMode(SelectionMode::Face);
    r.pickRef("Fillet1", "Box1.Top");
    r.check(w->selectionText() == "Fillet1 : Box1.Top", "face pick resolves to persistent name: " + w->selectionText());
    r.shot("02_face_selected");

    w->document().parameters().setExpression("Width", "90 mm");
    int restored = w->recomputeAndRefresh();
    r.settle();
    r.check(restored == 1 && w->selectionText() == "Fillet1 : Box1.Top",
            "after Width=90 the same face is re-selected: " + w->selectionText());
    const auto* ch = doc.feature("Chamfer1");
    r.check(ch && ch->status == doc::FeatureStatus::Ok, "chamfer still valid after upstream edit");
    w->viewport()->fitAll();
    r.shot("03_after_width_edit");

    w->setSelectionMode(SelectionMode::Edge);
    r.pickRef("Fillet1", "Edge(Box1.Front|Box1.Left)");
    r.check(w->selectionText() == "Fillet1 : Edge(Box1.Front|Box1.Left)", "edge pick: " + w->selectionText());
    r.shot("04_edge_selected");

    w->setSelectionMode(SelectionMode::Vertex);
    r.pickRef("Fillet1", "Vertex(Box1.Bottom|Box1.Front|Box1.Left)");
    r.check(w->selectionText() == "Fillet1 : Vertex(Box1.Bottom|Box1.Front|Box1.Left)", "vertex pick: " + w->selectionText());

    w->setSelectionMode(SelectionMode::Face);
    w->viewport()->setStandardView(V3d_XnegYposZpos); // look at the surface side
    r.pickRef("CPEdit2", "Surface1.Surface");
    r.check(w->selectionText() == "CPEdit2 : Surface1.Surface", "NURBS face pick: " + w->selectionText());
    r.shot("05_nurbs_selected");

    // ---- Phase 1: view cube, command palette, onboarding, preferences
    {
      r.check(w->commands().trigger("view.front"), "front view command");
      r.settle();
      double dx, dy, dz;
      w->viewport()->view()->Proj(dx, dy, dz);
      r.check(std::abs(dy + 1.0) < 1e-6, "front view looks along +Y");
      // The cube sits 85 px from the top-right corner. Click along its
      // vertical centre line until a cube part other than Front is hit.
      const double dpr = w->viewport()->devicePixelRatioF();
      const int cx = static_cast<int>((w->viewport()->width() - 85) * dpr);
      w->setSelectionMode(SelectionMode::Object);
      bool changed = false;
      for (int off = -40; off <= 40 && !changed; off += 4) {
        w->viewport()->pickAtPixel(cx, static_cast<int>((85 + off) * dpr), false);
        w->viewport()->finishAnimation();
        w->viewport()->view()->Proj(dx, dy, dz);
        changed = std::abs(dy + 1.0) > 1e-3;
      }
      r.settle();
      r.check(changed, QString("view cube click changes the view (proj %1 %2 %3)").arg(dx).arg(dy).arg(dz));
      r.check(w->selectionText().isEmpty(), "view cube click does not select model geometry");
      r.check(w->commands().trigger("view.iso"), "isometric view command");
      r.shot("07_view_cube");

      // Turntable orbit (Shift+MMB) in orthographic projection: a horizontal
      // drag turns around world Z, so the view direction keeps its height
      // and Z stays up on screen.
      if (w->viewport()->perspective()) w->commands().trigger("view.perspective");
      double ux, uy, uz, px0, py0, pz0, px1, py1, pz1;
      w->viewport()->view()->Proj(px0, py0, pz0);
      w->viewport()->orbitBy(120, 0);
      w->viewport()->view()->Proj(px1, py1, pz1);
      w->viewport()->view()->Up(ux, uy, uz);
      r.check(std::abs(px1 - px0) + std::abs(py1 - py0) > 0.2 && std::abs(pz1 - pz0) < 1e-6,
              QString("orthographic orbit turns around Z (proj z %1 -> %2)").arg(pz0).arg(pz1));
      r.check(uz > 0.5, QString("Z stays up after orbit (up z %1)").arg(uz));
      w->viewport()->orbitBy(0, 60);
      w->viewport()->view()->Proj(px1, py1, pz1);
      r.check(std::abs(pz1 - pz0) > 0.05, "vertical drag tilts the view");
      r.settle();
      r.shot("07b_orbit_ortho");
      w->commands().trigger("view.iso");

      const bool gridBefore = w->viewport()->gridVisible();
      w->commands().trigger("view.grid");
      r.check(w->viewport()->gridVisible() != gridBefore && w->commands().action("view.grid")->isChecked() == !gridBefore,
              "grid toggle command updates viewport and check state");
      w->commands().trigger("view.grid");

      w->palette()->popup();
      w->palette()->setQuery("view");
      r.check(w->palette()->visibleIds().size() >= 7, QString("palette lists view commands (%1)").arg(w->palette()->visibleIds().size()));
      r.shot("08_command_palette", w->palette());
      w->palette()->setQuery("fit al");
      r.check(!w->palette()->visibleIds().isEmpty() && w->palette()->visibleIds().front() == "view.fitAll", "palette: 'fit al' -> Fit All");
      r.check(w->palette()->runCurrent(), "palette runs the highlighted command");

      WelcomeDialog welcome(w->preferences(), w);
      r.shotDialog(&welcome, "09_welcome");
      PreferencesDialog prefs(w->preferences(), w);
      r.shotDialog(&prefs, "10_preferences");
    }

    if (!meshPath.isEmpty()) {
      r.check(w->importMeshFile(meshPath), "mesh import " + meshPath);
      r.check(!w->document().meshes().empty() && w->document().meshes().back().report.closed, "imported mesh is watertight");
      w->viewport()->fitAll();
      r.shot("06_mesh_reference");
    }

    // ---- Phase 2: sketch -> extrude -> cut -> fillet, timeline, files, undo
    {
      w->newEmptyProject(false);
      r.settle();
      if (!w->viewport()->perspective()) w->commands().trigger("view.perspective"); // default projection
      const std::string sk = w->startSketch(kernel::SketchPlane::XY);
      r.settle();
      r.check(w->inSketch(), "new sketch opens sketch mode");
      double dx, dy, dz;
      w->viewport()->view()->Proj(dx, dy, dz);
      double ux, uy, uz;
      w->viewport()->view()->Up(ux, uy, uz);
      r.check(std::abs(dz - 1.0) < 1e-6 && std::abs(uy - 1.0) < 1e-6,
              QString("sketch on XY looks from the top with Y up, not twisted (up %1 %2 %3)").arg(ux).arg(uy).arg(uz));
      {
        // Centre the view on the sketch area without changing the direction.
        Handle(Graphic3d_Camera) cam = w->viewport()->view()->Camera();
        const gp_Vec shift(cam->Center(), gp_Pnt(30, 20, 0));
        cam->SetEyeAndCenter(cam->Eye().Translated(shift), cam->Center().Translated(shift));
        w->viewport()->view()->SetScale(4.0);
      }
      r.settle();
      // Real viewport clicks: pixel -> plane -> 1 mm snap.
      // Real mouse events through the viewport widget, as a user clicks.
      auto click = [&](double x, double y, double z = 0) {
        const QPoint px = w->viewport()->project(x, y, z);
        const double dpr = w->viewport()->devicePixelRatioF();
        const QPointF local(px.x() / dpr, px.y() / dpr);
        const QPointF global = w->viewport()->mapToGlobal(local);
        QMouseEvent move(QEvent::MouseMove, local, global, Qt::NoButton, Qt::NoButton, Qt::NoModifier);
        QApplication::sendEvent(w->viewport(), &move);
        QMouseEvent press(QEvent::MouseButtonPress, local, global, Qt::LeftButton, Qt::LeftButton, Qt::NoModifier);
        QApplication::sendEvent(w->viewport(), &press);
        QMouseEvent release(QEvent::MouseButtonRelease, local, global, Qt::LeftButton, Qt::NoButton, Qt::NoModifier);
        QApplication::sendEvent(w->viewport(), &release);
        r.settle();
      };
      w->commands().trigger("sketch.rectangle");
      click(0, 0);
      click(60, 40);
      auto* s = dynamic_cast<doc::SketchFeature*>(w->document().feature(sk));
      r.check(s && s->entities().size() == 1 && s->param("R1.W")->expression == "60 mm" && s->param("R1.H")->expression == "40 mm",
              QString("rectangle drawn with clicks snaps to 60 x 40 mm (%1 x %2)")
                .arg(s && s->param("R1.W") ? QString::fromStdString(s->param("R1.W")->expression) : "-",
                     s && s->param("R1.H") ? QString::fromStdString(s->param("R1.H")->expression) : "-"));
      w->commands().trigger("sketch.circle");
      click(45, 20);
      w->sketchMode()->toolHover(w->viewport()->project(52, 20, 0), Qt::NoModifier);
      r.shot("11_sketch_mode");
      click(52, 20);
      r.check(s && s->entities().size() == 2, "circle drawn");
      w->finishSketch();
      r.check(!w->inSketch(), "finish sketch");

      std::string err;
      const std::string ex = w->addExtrude(sk, "15 mm", doc::ExtrudeOperation::NewBody, {}, &err);
      r.check(err.empty(), "extrude: " + QString::fromStdString(err));
      const std::string sk2 = w->startSketch(kernel::SketchPlane::XY, "15 mm");
      w->commands().trigger("sketch.rectangle");
      w->sketchMode()->clickAt(5, 5);
      w->sketchMode()->clickAt(25, 35);
      w->finishSketch();
      const std::string cut = w->addExtrude(sk2, "-6 mm", doc::ExtrudeOperation::Cut, ex, &err);
      r.check(err.empty(), "pocket cut: " + QString::fromStdString(err));
      w->commands().trigger("view.iso");
      w->setSelectionMode(SelectionMode::Edge);
      r.check(r.pickRef(cut, "Edge(Extrude1.End.R1|Extrude1.R1.1)"), "pick top front edge");
      const std::string fil = w->addEdgeBlend(doc::EdgeBlendFeature::Kind::Fillet, w->selection(), "3 mm", &err);
      r.check(!fil.empty() && err.empty(), "fillet on the picked edge: " + QString::fromStdString(err));
      w->setSelectionMode(SelectionMode::Object);
      w->viewport()->fitAll();
      r.check(w->timeline()->items().size() == 5, "timeline shows 5 steps");
      r.shot("12_model_and_timeline");

      // Drag arrows (0.2.3): real mouse drag on the arrow tip changes the value.
      auto dragHandle = [&](double target) {
        DragHandle* h = w->dragHandle();
        const QPoint from = h->tipPixel();
        const gp_Pnt t = h->base().Translated(gp_Vec(h->direction()) * target);
        const QPoint to = w->viewport()->project(t.X(), t.Y(), t.Z());
        const double dpr = w->viewport()->devicePixelRatioF();
        auto send = [&](QEvent::Type type, const QPoint& px, Qt::MouseButton b, Qt::MouseButtons bs) {
          const QPointF local(px.x() / dpr, px.y() / dpr);
          QMouseEvent ev(type, local, w->viewport()->mapToGlobal(local), b, bs, Qt::NoModifier);
          QApplication::sendEvent(w->viewport(), &ev);
        };
        send(QEvent::MouseMove, from, Qt::NoButton, Qt::NoButton);
        send(QEvent::MouseButtonPress, from, Qt::LeftButton, Qt::LeftButton);
        for (int i = 1; i <= 5; ++i) send(QEvent::MouseMove, from + (to - from) * i / 5, Qt::NoButton, Qt::LeftButton);
        send(QEvent::MouseButtonRelease, to, Qt::LeftButton, Qt::NoButton);
        r.settle();
      };
      w->viewport()->fitAll();
      r.check(w->attachHandle(fil) && w->dragHandle()->visible(), "fillet shows a drag arrow");
      r.check(std::abs(w->dragHandle()->value() - 3.0) < 1e-9, "arrow starts at the fillet radius (3 mm)");
      dragHandle(4.0); // the pocket wall is 5 mm from the edge
      {
        const auto* fp = w->document().feature(fil);
        const double rad = fp->value("Radius");
        r.check(std::abs(rad - 4.0) < 0.25 && fp->status == doc::FeatureStatus::Ok,
                QString("dragging the arrow changes the radius live (%1 mm, expression '%2')")
                  .arg(rad).arg(QString::fromStdString(fp->param("Radius")->expression)));
      }
      r.shot("17_fillet_arrow");
      w->detachHandle();
      r.check(!w->dragHandle()->visible(), "arrow disappears when the editor closes");
      r.check(w->attachHandle(ex), "extrude shows a drag arrow");
      dragHandle(20.0);
      r.check(std::abs(w->document().feature(ex)->value("Distance") - 20.0) < 0.5 &&
                w->document().feature(fil)->status == doc::FeatureStatus::Ok,
              QString("dragging the extrude arrow changes the distance (%1 mm); later steps follow")
                .arg(w->document().feature(ex)->value("Distance")));
      w->detachHandle();
      w->viewport()->fitAll();

      // Smooth camera: a view command animates instead of jumping.
      {
        double ax, ay, az;
        w->viewport()->view()->Proj(ax, ay, az);
        w->commands().trigger("view.top");
        r.check(w->viewport()->isAnimating(), "view change is animated");
        QElapsedTimer et;
        et.start();
        while (et.elapsed() < 120) QApplication::processEvents();
        double mx, my, mz;
        w->viewport()->view()->Proj(mx, my, mz);
        r.check(mz < 0.999 && std::abs(mz - az) > 1e-3, QString("camera is between the two views mid-way (z %1)").arg(mz));
        r.settle();
        w->viewport()->view()->Proj(mx, my, mz);
        r.check(std::abs(mz - 1.0) < 1e-6, "camera ends exactly in the top view");
        w->commands().trigger("view.iso");
        r.settle();
      }

      w->setMarker(2);
      r.check(w->document().feature(fil)->status == doc::FeatureStatus::RolledBack, "marker rolls the model back");
      r.shot("13_rolled_back");
      w->setMarker(5);

      w->beginChange("Edit Extrude1");
      w->document().feature(ex)->param("Distance")->expression = "25 mm";
      w->recomputeAndRefresh();
      r.check(w->document().feature(fil)->status == doc::FeatureStatus::Ok, "fillet still valid after changing the first extrude");

      const QString path = outDir + "/smoke_project.hcad";
      r.check(w->saveProjectTo(path) && !w->isModified(), "save project");
      r.check(w->openProjectFile(path) && w->document().features().size() == 5 &&
                w->document().feature(fil)->status == doc::FeatureStatus::Ok,
              "reopen project recomputes all steps");
      r.check(w->undoStack().canUndo() == false, "a freshly opened project has no undo history");
      w->deleteFeature(sk2);
      r.check(w->document().feature(cut)->status == doc::FeatureStatus::Error, "steps using a deleted step turn red");
      const auto tips = w->document().tipFeatures();
      r.check(std::any_of(tips.begin(), tips.end(), [&](const doc::Feature* f) { return f->id() == ex; }),
              "the last valid body stays visible while later steps are broken");
      r.settle();
      r.shot("14_broken_step");
      r.check(w->undo() && w->document().feature(cut)->status == doc::FeatureStatus::Ok, "undo restores the deleted step");

      // ---- 0.2.2: sketch on a selected face, snap step, face extrude
      w->newEmptyProject(false);
      r.settle();
      const std::string base = w->startSketch(kernel::SketchPlane::XY);
      w->commands().trigger("sketch.rectangle");
      w->sketchMode()->clickAt(0, 0);
      w->sketchMode()->clickAt(60, 40);
      w->finishSketch();
      const std::string block = w->addExtrude(base, "15 mm", doc::ExtrudeOperation::NewBody, {}, &err);
      w->commands().trigger("view.iso");
      w->setSelectionMode(SelectionMode::Face);
      r.pickRef(block, "Extrude1.End.R1");
      r.check(w->selectionText().contains("Extrude1.End.R1"), "top face selected: " + w->selectionText());
      w->commands().trigger("create.sketch");
      r.settle();
      auto* fs = dynamic_cast<doc::SketchFeature*>(w->document().feature(w->activeSketch()));
      r.check(w->inSketch() && fs && fs->onFace() && fs->faceRef == "Extrude1.End.R1",
              "S with a face selected starts a sketch on that face");
      w->viewport()->view()->Proj(dx, dy, dz);
      r.check(std::abs(dz - 1.0) < 1e-6, "the view turns to face the sketched face");
      r.check(std::abs(w->sketchMode()->frame().Location().Z() - 15) < 1e-9, "sketch plane lies on the face (z = 15)");
      w->setSnapStep(5);
      r.check(w->viewport()->gridStep() == 5.0, "grid follows the 5 mm snap step");
      w->commands().trigger("sketch.rectangle");
      click(11.4, 8.7, 15); // snaps to (10, 10)
      click(28.9, 31.2, 15); // snaps to (30, 30)
      r.check(fs && fs->entities().size() == 1 && fs->param("R1.X")->expression == "10 mm" && fs->param("R1.W")->expression == "20 mm" &&
                fs->param("R1.H")->expression == "20 mm",
              QString("clicks on the face snap to the 5 mm grid (%1, %2 x %3)")
                .arg(fs && fs->param("R1.X") ? QString::fromStdString(fs->param("R1.X")->expression) : "-",
                     fs && fs->param("R1.W") ? QString::fromStdString(fs->param("R1.W")->expression) : "-",
                     fs && fs->param("R1.H") ? QString::fromStdString(fs->param("R1.H")->expression) : "-"));
      r.check(w->document().tipFeatures().size() == 2, "the block stays visible under the sketch");
      w->commands().trigger("sketch.circle");
      click(45, 20, 15);
      w->sketchMode()->toolHover(w->viewport()->project(52, 21, 15), Qt::NoModifier);
      gp_Pnt2d cur;
      r.check(w->sketchMode()->cursor(cur) && std::abs(cur.X() - 50) < 1e-9 && std::abs(cur.Y() - 20) < 1e-9,
              "snap cross sits on the snapped grid point");
      r.settle();
      r.shot("15_sketch_on_face");
      w->sketchMode()->cancelCurrent();
      w->finishSketch();
      w->setSelectionMode(SelectionMode::Object);
      w->commands().trigger("create.extrude"); // no prompts: Join 10 mm into the block
      const auto tips2 = w->document().tipFeatures();
      const auto* boss = tips2.size() == 1 ? dynamic_cast<const doc::ExtrudeFeature*>(tips2[0]) : nullptr;
      r.check(boss && boss->status == doc::FeatureStatus::Ok && boss->inputId() == fs->id(), "E extrudes the face sketch into the block");

      w->commands().trigger("view.iso");
      w->setSelectionMode(SelectionMode::Face);
      r.pickRef(boss->id(), "Extrude1.R1.1");
      r.check(w->selectionText().contains("Extrude1.R1.1"), "front face selected: " + w->selectionText());
      w->commands().trigger("create.extrude");
      const auto tips3 = w->document().tipFeatures();
      const auto* pull = tips3.size() == 1 ? dynamic_cast<const doc::ExtrudeFeature*>(tips3[0]) : nullptr;
      r.check(pull && pull->isFaceMode() && pull->status == doc::FeatureStatus::Ok,
              "E with a face selected pulls the face out" + QString(pull ? " (" + QString::fromStdString(pull->error) + ")" : ""));
      w->setSelectionMode(SelectionMode::Object);
      w->viewport()->fitAll();
      r.settle();
      r.shot("16_face_extrude");

      // ---- 0.2.5: editing sketch shapes in the viewport with the mouse
      w->newEmptyProject(false);
      r.settle();
      const std::string esk = w->startSketch(kernel::SketchPlane::XY);
      r.settle();
      {
        Handle(Graphic3d_Camera) cam = w->viewport()->view()->Camera();
        const gp_Vec shift(cam->Center(), gp_Pnt(30, 20, 0));
        cam->SetEyeAndCenter(cam->Eye().Translated(shift), cam->Center().Translated(shift));
        w->viewport()->view()->SetScale(4.0);
      }
      w->setSnapStep(1);
      r.settle();
      w->commands().trigger("sketch.rectangle");
      click(0, 0);
      click(40, 30);
      const double dpr = w->viewport()->devicePixelRatioF();
      auto sendMouse = [&](QEvent::Type type, const QPoint& px, Qt::MouseButton b, Qt::MouseButtons bs) {
        const QPointF local(px.x() / dpr, px.y() / dpr);
        QMouseEvent ev(type, local, w->viewport()->mapToGlobal(local), b, bs, Qt::NoModifier);
        QApplication::sendEvent(w->viewport(), &ev);
      };
      auto mouseDrag = [&](const gp_Pnt& a, const gp_Pnt& b) {
        const QPoint from = w->viewport()->project(a.X(), a.Y(), a.Z());
        const QPoint to = w->viewport()->project(b.X(), b.Y(), b.Z());
        sendMouse(QEvent::MouseMove, from, Qt::NoButton, Qt::NoButton);
        sendMouse(QEvent::MouseButtonPress, from, Qt::LeftButton, Qt::LeftButton);
        for (int i = 1; i <= 6; ++i) sendMouse(QEvent::MouseMove, from + (to - from) * i / 6, Qt::NoButton, Qt::LeftButton);
        sendMouse(QEvent::MouseButtonRelease, to, Qt::LeftButton, Qt::NoButton);
        r.settle();
      };
      auto key = [&](int k) {
        QKeyEvent ev(QEvent::KeyPress, k, Qt::NoModifier);
        QApplication::sendEvent(w->viewport(), &ev);
        r.settle();
      };
      key(Qt::Key_Escape);
      r.check(w->sketchMode()->tool() == SketchMode::Tool::None && w->sketchEditor()->enabled() && w->inSketch(),
              "Esc after drawing switches to Select and stays in the sketch");
      auto* es = dynamic_cast<doc::SketchFeature*>(w->document().feature(esk));
      click(20, 0.3); // on the bottom edge
      r.check(w->sketchEditor()->selected() == "R1", "click on the rectangle selects it");
      mouseDrag(gp_Pnt(40, 30, 0), gp_Pnt(50.3, 39.8, 0)); // top-right corner grip
      es = dynamic_cast<doc::SketchFeature*>(w->document().feature(esk));
      r.check(es && es->param("R1.W")->expression == "50 mm" && es->param("R1.H")->expression == "40 mm",
              QString("dragging the corner resizes to 50 x 40 mm (%1 x %2)")
                  .arg(es ? QString::fromStdString(es->param("R1.W")->expression) : "-",
                       es ? QString::fromStdString(es->param("R1.H")->expression) : "-"));
      mouseDrag(gp_Pnt(20, 20, 0), gp_Pnt(25.2, 20, 0)); // inside: move
      es = dynamic_cast<doc::SketchFeature*>(w->document().feature(esk));
      r.check(es && es->param("R1.X")->expression == "5 mm" && es->param("R1.Y")->expression == "0 mm",
              QString("dragging the shape moves it by 5 mm (X %1)").arg(es ? QString::fromStdString(es->param("R1.X")->expression) : "-"));
      r.check(w->sketchEditor()->dimensions().size() == 2, "the selected rectangle shows width and height");
      r.shot("18_sketch_edit");
      {
        const QPoint lp = w->sketchEditor()->dimensionPixel(0);
        sendMouse(QEvent::MouseMove, lp, Qt::NoButton, Qt::NoButton);
        sendMouse(QEvent::MouseButtonPress, lp, Qt::LeftButton, Qt::LeftButton);
        sendMouse(QEvent::MouseButtonRelease, lp, Qt::LeftButton, Qt::NoButton);
        r.settle();
        QLineEdit* ed = nullptr;
        for (QWidget* tw : QApplication::topLevelWidgets())
          if (tw->objectName() == "dimensionEditor" && tw->isVisible()) ed = qobject_cast<QLineEdit*>(tw);
        r.check(ed != nullptr, "clicking the width dimension opens a value field");
        if (ed) {
          r.shot("19_dimension_field");
          ed->setText("70");
          QKeyEvent enter(QEvent::KeyPress, Qt::Key_Return, Qt::NoModifier);
          QApplication::sendEvent(ed, &enter);
          r.settle();
        }
        es = dynamic_cast<doc::SketchFeature*>(w->document().feature(esk));
        r.check(es && es->param("R1.W")->expression == "70 mm", "typing 70 sets the width to 70 mm");
      }
      key(Qt::Key_Delete);
      es = dynamic_cast<doc::SketchFeature*>(w->document().feature(esk));
      r.check(es && es->entities().empty(), "Delete removes the selected shape");
      r.check(w->undo(), "undo the delete");
      w->finishSketch();
      w->setSelectionMode(SelectionMode::Object);
      r.settle();
      {
        const QPoint px = w->viewport()->project(30, 15, 0);
        sendMouse(QEvent::MouseMove, px, Qt::NoButton, Qt::NoButton);
        sendMouse(QEvent::MouseButtonPress, px, Qt::LeftButton, Qt::LeftButton);
        sendMouse(QEvent::MouseButtonRelease, px, Qt::LeftButton, Qt::NoButton);
        sendMouse(QEvent::MouseButtonDblClick, px, Qt::LeftButton, Qt::LeftButton);
        sendMouse(QEvent::MouseButtonRelease, px, Qt::LeftButton, Qt::NoButton);
        r.settle();
        r.settle();
      }
      r.check(w->inSketch() && w->activeSketch() == esk && w->sketchMode()->tool() == SketchMode::Tool::None,
              "double-click on a sketch in the model opens it for editing");
      w->finishSketch();

      // ---- 0.2.6: revolve and symmetric extrude
      w->newEmptyProject(false);
      r.settle();
      const std::string rsk = w->startSketch(kernel::SketchPlane::XZ);
      w->commands().trigger("sketch.polygon");
      for (auto [u, v] : std::vector<std::pair<double, double>>{{10, 0}, {25, 0}, {25, 8}, {15, 8}, {15, 30}, {10, 30}})
        w->sketchMode()->clickAt(u, v);
      w->sketchMode()->closePolygon();
      w->finishSketch();
      const std::string rv = w->addRevolve(rsk, doc::RevolveAxis::SketchV, "360", doc::ExtrudeOperation::NewBody, {}, &err);
      r.check(err.empty(), "revolve an L profile about the sketch vertical axis: " + QString::fromStdString(err));
      const std::string bsk = w->startSketch(kernel::SketchPlane::XZ);
      w->commands().trigger("sketch.circle");
      w->sketchMode()->clickAt(0, 20);
      w->sketchMode()->clickAt(4, 20);
      w->finishSketch();
      const std::string sym = w->addExtrude(bsk, "30 mm", doc::ExtrudeOperation::Cut, rv, &err);
      static_cast<doc::ExtrudeFeature*>(w->document().feature(sym))->setExtent(doc::ExtrudeExtent::Symmetric);
      w->recomputeAndRefresh();
      r.check(w->document().feature(sym)->status == doc::FeatureStatus::Ok,
              "symmetric cut goes through both walls: " + QString::fromStdString(w->document().feature(sym)->error));
      w->commands().trigger("view.iso");
      w->viewport()->fitAll();
      r.settle();
      r.shot("20_revolve_symmetric_cut");

      // ---- 0.2.7: measure and section view
      w->newEmptyProject(false);
      r.settle();
      const std::string m1 = w->startSketch(kernel::SketchPlane::XY);
      w->commands().trigger("sketch.rectangle");
      w->sketchMode()->clickAt(0, 0);
      w->sketchMode()->clickAt(40, 30);
      w->sketchMode()->clickAt(60, 0);
      w->sketchMode()->clickAt(80, 30);
      w->finishSketch();
      const std::string mb = w->addExtrude(m1, "20 mm", doc::ExtrudeOperation::NewBody, {}, &err);
      w->commands().trigger("view.iso");
      w->viewport()->fitAll();
      w->commands().trigger("inspect.measure");
      w->setSelectionMode(SelectionMode::Face);
      r.pickRef(mb, "Extrude1.End.R1");
      r.pickRef(mb, "Extrude1.End.R2", true);
      const auto mm = w->measureRefs(w->selection());
      r.check(w->selection().size() == 2 && mm.ok() && std::abs(mm.distance - 20) < 1e-6 && mm.hasAngle && std::abs(mm.angleDeg) < 1e-6,
              QString("measure two top faces: distance %1 mm, angle %2 (%3 picked)").arg(mm.distance).arg(mm.angleDeg).arg(w->selection().size()));
      r.shot("21_measure");
      w->commands().trigger("inspect.measure");
      w->setSelectionMode(SelectionMode::Object);
      w->commands().trigger("inspect.section");
      if (auto* box = w->findChild<QComboBox*>("sectionPlane")) box->setCurrentIndex(1);
      if (auto* off = w->findChild<QDoubleSpinBox*>("sectionOffset")) off->setValue(15);
      r.settle();
      auto pres = w->scene().bodyPresentation(mb);
      r.check(w->sectionOn() && !pres.IsNull() && !pres->ClipPlanes().IsNull() && pres->ClipPlanes()->Size() == 1,
              "section view clips the bodies");
      r.shot("22_section");
      w->commands().trigger("inspect.section");
      pres = w->scene().bodyPresentation(mb);
      r.check(!w->sectionOn() && (pres->ClipPlanes().IsNull() || pres->ClipPlanes()->Size() == 0), "closing the section shows the whole body");

      // ---- reference picture: insert, opacity, calibrate with real clicks
      w->newEmptyProject(false);
      r.settle();
      {
        QImage pic(400, 300, QImage::Format_RGB32);
        pic.fill(QColor(245, 240, 225));
        QPainter pp(&pic);
        pp.setPen(QPen(QColor(40, 60, 140), 6));
        pp.drawEllipse(QPoint(200, 150), 110, 110);
        pp.drawLine(20, 280, 380, 280);
        pp.end();
        const QString picPath = QDir::temp().filePath("hcad_smoke_picture.png");
        pic.save(picPath);
        r.check(w->importImageFile(picPath, kernel::SketchPlane::XY, 80).isEmpty(), "insert a reference picture on XY (80 mm wide)");
      }
      w->commands().trigger("view.top");
      w->viewport()->fitAll();
      r.settle();
      if (auto* op = w->findChild<QSlider*>("imageOpacity")) op->setValue(70);
      r.check(std::abs(w->document().images()[0].opacity - 0.7) < 1e-9, "opacity slider sets 70 %");
      w->startImageCalibration("Image1");
      click(10, 5);
      click(70, 5);
      r.check(!w->calibrating(), "calibration ends after two clicks on the picture");
      r.check(w->calibrateImage("Image1", gp_Pnt2d(10, 5), gp_Pnt2d(70, 5), 120).isEmpty() &&
                std::abs(w->document().images()[0].width - 160) < 1e-9,
              "60 mm on the picture calibrated to 120 mm doubles its size");
      w->viewport()->fitAll();
      const std::string tsk = w->startSketch(kernel::SketchPlane::XY);
      w->commands().trigger("sketch.circle");
      w->sketchMode()->clickAt(70, 55); // traces the circle in the picture
      w->sketchMode()->clickAt(114, 55);
      r.settle();
      r.shot("23_reference_picture");
      w->finishSketch();

      // ---- 0.5: lines with constraints drawn with real clicks, dimension, DOF
      w->newEmptyProject(false);
      r.settle();
      const std::string lsk = w->startSketch(kernel::SketchPlane::XY);
      w->commands().trigger("view.top");
      w->setSnapStep(5);
      w->viewport()->finishAnimation();
      r.settle();
      w->commands().trigger("sketch.line");
      for (auto [x, y] : std::vector<std::pair<double, double>>{{0, 0}, {50, 0}, {50, 30}, {0, 30}, {0, 0}}) click(x, y);
      w->viewport()->fitAll();
      r.settle();
      auto* ls = dynamic_cast<doc::SketchFeature*>(w->document().feature(lsk));
      r.check(ls && ls->entities().size() == 4 && !ls->result.body.isNull(),
              QString("four clicked lines close a profile (%1 lines)").arg(ls ? ls->entities().size() : 0));
      r.check(ls && ls->solveInfo().state == doc::SketchSolveInfo::State::Under && ls->solveInfo().dof == 2,
              QString("joined ends, start on the origin, horizontal/vertical: 2 degrees of freedom left (%1)").arg(ls ? ls->solveInfo().dof : -1));
      key(Qt::Key_Escape);
      w->sketchEditor()->select("L1");
      w->commands().trigger("sketch.dimension");
      w->sketchEditor()->select("L2");
      w->commands().trigger("sketch.dimension");
      ls = dynamic_cast<doc::SketchFeature*>(w->document().feature(lsk));
      r.check(ls && ls->solveInfo().state == doc::SketchSolveInfo::State::Full, "width and height dimensions fully constrain it");
      if (auto* lbl = w->findChild<QLabel*>("sketchDof"))
        r.check(lbl->text().contains("Fully constrained"), "the sketch bar shows: " + lbl->text());
      r.check(w->sketchEditor()->editDimension("D1", "60").isEmpty(), "typing 60 into the first dimension");
      ls = dynamic_cast<doc::SketchFeature*>(w->document().feature(lsk));
      r.check(ls && std::abs(ls->value("L2.X1") - 60) < 1e-6, "the right side follows the new width");
      w->commands().trigger("sketch.line");
      click(70, 0);
      click(70, 30);
      key(Qt::Key_Escape);
      w->sketchEditor()->select("L5");
      w->commands().trigger("sketch.construction");
      w->commands().trigger("sketch.select");
      w->sketchEditor()->select({});
      w->viewport()->fitAll();
      w->viewport()->finishAnimation();
      r.settle();
      r.shot("24_constraints");
      w->finishSketch();

      // ---- 0.5: shell, construction plane, pattern, mirror
      const std::string plate = w->addExtrude(lsk, "20 mm", doc::ExtrudeOperation::NewBody, {}, &err);
      w->commands().trigger("view.iso");
      w->setSelectionMode(SelectionMode::Face);
      r.pickRef(plate, "Extrude1.End.L1");
      const size_t before = w->document().features().size();
      w->commands().trigger("create.shell");
      r.check(w->document().features().size() == before + 1 && w->document().features().back()->error.empty(),
              "Shell from the menu opens the picked top face");
      w->setSelectionMode(SelectionMode::Object);
      w->commands().trigger("construct.plane");
      w->commands().trigger("create.patternLinear");
      const auto* pf = w->document().features().back().get();
      r.check(pf->type() == "Linear Pattern" && pf->error.empty(), "Linear Pattern repeats the body: " + QString::fromStdString(pf->error));
      w->commands().trigger("create.mirror");
      const auto* mf = w->document().features().back().get();
      r.check(mf->type() == "Mirror" && mf->error.empty(), "Mirror about YZ: " + QString::fromStdString(mf->error));
      w->viewport()->fitAll();
      r.settle();
      r.shot("25_shell_pattern_mirror");
    }
    std::printf("SMOKE TEST %s (%d failure(s))\n", r.failures ? "FAILED" : "PASSED", r.failures);
    QApplication::exit(r.failures ? 1 : 0);
  });
}

} // namespace hcad::app
