// Inspect tools: Measure (one or two picked items) and Section (a clipping
// plane through the bodies, with the cut faces filled).
#include "app/MainWindow.h"
#include "app/SketchEditor.h"
#include "app/SketchMode.h"
#include <TopoDS_Edge.hxx>
#include "kernel/Measure.h"

#include <AIS_Shape.hxx>
#include <AIS_TextLabel.hxx>
#include <BRepBuilderAPI_MakeEdge.hxx>
#include <Graphic3d_ClipPlane.hxx>
#include <Graphic3d_ZLayerId.hxx>
#include <Prs3d_LineAspect.hxx>
#include <TCollection_ExtendedString.hxx>

#include <QCheckBox>
#include <QComboBox>
#include <QDockWidget>
#include <QDoubleSpinBox>
#include <QFormLayout>
#include <QLabel>
#include <QStatusBar>
#include <QVBoxLayout>

namespace hcad::app {

namespace {
Quantity_Color measureColor() { return Quantity_Color(1.0, 0.86, 0.35, Quantity_TOC_sRGB); }
} // namespace

void MainWindow::buildInspectDocks() {
  // ---- Measure
  auto* mw = new QWidget;
  auto* ml = new QVBoxLayout(mw);
  measureText_ = new QLabel;
  measureText_->setObjectName("measureResult");
  measureText_->setWordWrap(true);
  measureText_->setTextInteractionFlags(Qt::TextSelectableByMouse);
  ml->addWidget(measureText_);
  ml->addStretch(1);
  measureDock_ = new QDockWidget("Measure", this);
  measureDock_->setObjectName("measureDock");
  measureDock_->setWidget(mw);
  addDockWidget(Qt::RightDockWidgetArea, measureDock_);
  measureDock_->hide();
  connect(measureDock_, &QDockWidget::visibilityChanged, this, [this](bool) {
    refreshMeasure();
    if (commands_) commands_->refreshStates();
  });

  // ---- Section
  auto* sw = new QWidget;
  auto* sf = new QFormLayout(sw);
  sectionPlaneBox_ = new QComboBox;
  sectionPlaneBox_->setObjectName("sectionPlane");
  sectionPlaneBox_->addItem("XY (cut along Z)", 0);
  sectionPlaneBox_->addItem("XZ (cut along Y)", 1);
  sectionPlaneBox_->addItem("YZ (cut along X)", 2);
  sectionOffset_ = new QDoubleSpinBox;
  sectionOffset_->setObjectName("sectionOffset");
  sectionOffset_->setRange(-10000, 10000);
  sectionOffset_->setDecimals(2);
  sectionOffset_->setSingleStep(1.0);
  sectionOffset_->setSuffix(" mm");
  sectionFlip_ = new QCheckBox("Keep the other side");
  sf->addRow("Plane", sectionPlaneBox_);
  sf->addRow("Offset", sectionOffset_);
  sf->addRow("", sectionFlip_);
  auto* hint = new QLabel("Only the view is cut; the model is not changed. Cut faces are filled in orange.");
  hint->setObjectName("hint");
  hint->setWordWrap(true);
  sf->addRow(hint);
  sectionDock_ = new QDockWidget("Section", this);
  sectionDock_->setObjectName("sectionDock");
  sectionDock_->setWidget(sw);
  addDockWidget(Qt::RightDockWidgetArea, sectionDock_);
  sectionDock_->hide();
  auto apply = [this] { setSection(sectionDock_->isVisible(), sectionPlaneBox_->currentData().toInt(), sectionOffset_->value(), sectionFlip_->isChecked()); };
  connect(sectionPlaneBox_, &QComboBox::currentIndexChanged, this, apply);
  connect(sectionOffset_, &QDoubleSpinBox::valueChanged, this, apply);
  connect(sectionFlip_, &QCheckBox::toggled, this, apply);
  connect(sectionDock_, &QDockWidget::visibilityChanged, this, [this, apply](bool) {
    apply();
    if (commands_) commands_->refreshStates();
  });
}

kernel::Measurement MainWindow::measureRefs(const std::vector<SelectionRef>& refs) const {
  std::vector<TopoDS_Shape> shapes;
  for (const auto& r : refs) {
    const doc::Feature* f = doc_.feature(r.featureId);
    if (!f || f->result.body.isNull()) continue;
    if (r.reference.empty()) {
      shapes.push_back(f->result.body.shape());
    } else if (auto s = f->result.body.resolve(r.reference)) {
      shapes.push_back(*s);
    }
  }
  return kernel::measure(shapes);
}

void MainWindow::clearMeasureGraphics() {
  if (!view_->isReady()) return;
  auto ctx = view_->context();
  for (auto& o : measureGraphics_)
    if (!o.IsNull() && ctx->IsDisplayed(o)) ctx->Remove(o, false);
  measureGraphics_.clear();
}

void MainWindow::refreshMeasure() {
  if (!measureDock_) return;
  clearMeasureGraphics();
  if (!measureDock_->isVisible()) {
    if (view_->isReady()) view_->redraw();
    return;
  }
  const QString help = "<span style='color:#8a8e94'>Pick one or two items. Shift+click adds the second one. "
                       "1 / 2 / 3 / 4 pick vertices, edges, faces or bodies.</span>";
  if (selection_.empty()) {
    measureText_->setText(help);
    return;
  }
  const auto m = measureRefs(selection_);
  if (!m.ok()) {
    measureText_->setText(QString::fromStdString(m.error) + "<br><br>" + help);
    return;
  }
  QString html = "<table cellspacing='4'>";
  for (const auto& [label, value] : m.rows)
    html += QString("<tr><td><b>%1</b></td><td>%2</td></tr>")
                .arg(QString::fromStdString(label).toHtmlEscaped(), QString::fromStdString(value).toHtmlEscaped());
  html += "</table>";
  measureText_->setText(html);
  if (m.hasDistance && view_->isReady() && m.distance > 1e-6) {
    // A line between the closest points with the distance at its middle.
    Handle(AIS_Shape) line = new AIS_Shape(BRepBuilderAPI_MakeEdge(m.p1, m.p2).Edge());
    line->SetColor(measureColor());
    line->Attributes()->SetWireAspect(new Prs3d_LineAspect(measureColor(), Aspect_TOL_DASH, 2.0));
    line->Attributes()->SetLineAspect(new Prs3d_LineAspect(measureColor(), Aspect_TOL_DASH, 2.0));
    view_->markHelper(line);
    view_->context()->Display(line, AIS_WireFrame, -1, false);
    view_->context()->Deactivate(line);
    view_->context()->SetZLayer(line, Graphic3d_ZLayerId_Topmost);
    Handle(AIS_TextLabel) label = new AIS_TextLabel();
    label->SetText(TCollection_ExtendedString(fmtLength(m.distance).toUtf8().constData(), true));
    label->SetPosition(gp_Pnt((m.p1.XYZ() + m.p2.XYZ()) / 2));
    label->SetColor(measureColor());
    label->SetHeight(15 * view_->pixelRatio());
    label->SetFont("Arial");
    label->SetZoomable(false);
    view_->markHelper(label);
    view_->context()->Display(label, 0, -1, false);
    view_->context()->Deactivate(label);
    view_->context()->SetZLayer(label, Graphic3d_ZLayerId_Topmost);
    measureGraphics_ = {line, label};
    view_->redraw();
  }
}

void MainWindow::setSection(bool on, int plane, double offset, bool flip) {
  sectionOn_ = on;
  if (!on) {
    scene_->setClipPlane(nullptr);
  } else {
    const gp_Dir n = plane == 0 ? gp::DZ() : plane == 1 ? gp::DY() : gp::DX();
    gp_Pnt o(0, 0, 0);
    o.Translate(gp_Vec(n) * offset);
    // OCCT keeps the half-space the plane normal points into. By default
    // the part between the plane and the usual (isometric) camera goes, so
    // the filled cut faces the viewer: below XY, behind XZ, left of YZ.
    const bool keepPositive = (plane == 1) != flip;
    const gp_Pln pln(o, keepPositive ? n : n.Reversed());
    if (sectionPlane_.IsNull()) {
      sectionPlane_ = new Graphic3d_ClipPlane(pln);
      sectionPlane_->SetCapping(true);
      sectionPlane_->SetUseObjectMaterial(false);
      sectionPlane_->SetCappingColor(Quantity_Color(0.86, 0.47, 0.25, Quantity_TOC_sRGB)); // cut faces stand out
    } else {
      sectionPlane_->SetEquation(pln);
    }
    sectionPlane_->SetOn(true);
    scene_->setClipPlane(sectionPlane_);
  }
  if (view_->isReady()) {
    scene_->rebuild(doc_);
    scene_->restoreSelection(doc_, selection_);
    if (sketch_ && sketch_->active()) sketch_->redisplay();
    if (sketchEdit_ && inSketch()) sketchEdit_->redisplay();
    refreshHandle();
    refreshMeasure();
  }
}

} // namespace hcad::app
