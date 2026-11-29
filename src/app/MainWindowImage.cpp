// Reference images ("canvas"): a picture on a plane to trace over, with
// opacity and scale calibration from one known distance. Display data only.
#include "app/MainWindow.h"
#include "app/DragHandle.h"
#include "app/SketchEditor.h"
#include "app/SketchMode.h"

#include <AIS_Shape.hxx>
#include <BRepBuilderAPI_MakeVertex.hxx>
#include <BRep_Builder.hxx>
#include <ElSLib.hxx>
#include <Graphic3d_ZLayerId.hxx>
#include <Prs3d_PointAspect.hxx>
#include <TopoDS_Compound.hxx>
#include <gp_Pln.hxx>

#include <QApplication>
#include <QCheckBox>
#include <QComboBox>
#include <QDoubleSpinBox>
#include <QFile>
#include <QFileDialog>
#include <QFileInfo>
#include <QFormLayout>
#include <QGroupBox>
#include <QHBoxLayout>
#include <QImageReader>
#include <QInputDialog>
#include <QLabel>
#include <QMessageBox>
#include <QPushButton>
#include <QSlider>
#include <QStatusBar>
#include <QVBoxLayout>

#include <algorithm>

namespace hcad::app {

// Two clicks on the picture's plane, then the real distance between them.
class ImageCalibrateTool : public ViewTool {
public:
  ImageCalibrateTool(MainWindow* w, OcctViewWidget* v, std::string id) : w_(w), v_(v), id_(std::move(id)) {}
  ~ImageCalibrateTool() override { clearMarks(); }

  void toolHover(const QPoint&, Qt::KeyboardModifiers) override {}
  bool toolKey(int key) override {
    if (key != Qt::Key_Escape) return false;
    w_->endImageCalibration("Calibration cancelled");
    return true;
  }
  void toolClick(const QPoint& px, Qt::KeyboardModifiers) override {
    const doc::ReferenceImage* im = w_->document().image(id_);
    if (!im) return;
    const gp_Pln pln(kernel::sketchFrame(im->plane, im->offset));
    gp_Pnt p;
    if (!v_->planePoint(px, pln, p)) return;
    double u, v;
    ElSLib::Parameters(pln, p, u, v);
    pts_.emplace_back(u, v);
    showMarks(pln);
    if (pts_.size() == 1) {
      w_->statusBar()->showMessage("Calibrate: click the second point of a distance you know (Esc cancels)");
      return;
    }
    const gp_Pnt2d a = pts_[0], b = pts_[1];
    const double picked = a.Distance(b);
    bool ok = true;
    double real = picked;
    if (!qApp->property("hcad.noPrompts").toBool())
      real = QInputDialog::getDouble(w_, "Calibrate picture", QString("The points are %1 apart in the picture now.\nReal distance (mm):")
                                                                 .arg(w_->fmtLength(picked)),
                                     picked, 0.001, 1e6, 3, &ok);
    const std::string id = id_;
    w_->endImageCalibration({});
    if (ok) {
      const QString err = w_->calibrateImage(id, a, b, real);
      if (!err.isEmpty()) w_->statusBar()->showMessage(err, 8000);
    }
  }

private:
  void showMarks(const gp_Pln& pln) {
    clearMarks();
    TopoDS_Compound c;
    BRep_Builder bb;
    bb.MakeCompound(c);
    for (const auto& p : pts_) bb.Add(c, BRepBuilderAPI_MakeVertex(ElSLib::Value(p.X(), p.Y(), pln)).Vertex());
    marks_ = new AIS_Shape(c);
    marks_->Attributes()->SetPointAspect(new Prs3d_PointAspect(Aspect_TOM_O_PLUS, Quantity_Color(1.0, 0.71, 0.24, Quantity_TOC_sRGB), 3.0));
    v_->markHelper(marks_);
    v_->context()->Display(marks_, AIS_WireFrame, -1, false);
    v_->context()->Deactivate(marks_);
    v_->context()->SetZLayer(marks_, Graphic3d_ZLayerId_Topmost);
    v_->redraw();
  }
  void clearMarks() {
    if (!marks_.IsNull() && v_->isReady() && v_->context()->IsDisplayed(marks_)) v_->context()->Remove(marks_, true);
    marks_.Nullify();
  }

  MainWindow* w_;
  OcctViewWidget* v_;
  std::string id_;
  std::vector<gp_Pnt2d> pts_;
  Handle(AIS_Shape) marks_;
};

void MainWindow::refreshScene() {
  if (!view_->isReady()) return;
  scene_->rebuild(doc_);
  scene_->restoreSelection(doc_, selection_);
  if (sketch_ && sketch_->active()) sketch_->redisplay();
  if (sketchEdit_ && inSketch()) sketchEdit_->redisplay();
  refreshHandle();
  refreshMeasure();
}

QString MainWindow::importImageFile(const QString& path, kernel::SketchPlane plane, double widthMm) {
  QFile f(path);
  if (!f.open(QIODevice::ReadOnly)) return "Cannot open " + path;
  const QByteArray bytes = f.readAll();
  QImage img = QImage::fromData(bytes);
  if (img.isNull()) return QFileInfo(path).fileName() + " is not a picture HybridCAD can read (use PNG or JPEG)";
  doc::ReferenceImage im;
  im.id = doc_.nextImageId();
  im.name = QFileInfo(path).fileName().toStdString();
  im.data = std::make_shared<std::vector<unsigned char>>(bytes.begin(), bytes.end());
  im.pixelWidth = img.width();
  im.pixelHeight = img.height();
  im.plane = plane;
  im.width = widthMm > 0 ? widthMm : 100;
  // Lower-left corner on the origin: tracing starts in positive coordinates.
  im.centerU = im.width / 2;
  im.centerV = im.height() / 2;
  undo_.record(doc_, "Insert picture");
  doc_.images().push_back(im);
  refreshScene();
  refreshProjectTree();
  showImage(im.id);
  updateTitle();
  commands_->refreshStates();
  statusBar()->showMessage(QString("Inserted %1. Use Calibrate to set its real size.").arg(QFileInfo(path).fileName()), 8000);
  return {};
}

void MainWindow::importImageDialog() {
  const QString path = QFileDialog::getOpenFileName(this, "Insert reference picture", {}, "Pictures (*.png *.jpg *.jpeg *.bmp);;All files (*)");
  if (path.isEmpty()) return;
  bool ok = false;
  const QStringList planes{"XY (top)", "XZ (front)", "YZ (right side)"};
  const QString p = QInputDialog::getItem(this, "Picture plane", "Place the picture on:", planes, 0, false, &ok);
  if (!ok) return;
  const kernel::SketchPlane pl[] = {kernel::SketchPlane::XY, kernel::SketchPlane::XZ, kernel::SketchPlane::YZ};
  const QString err = importImageFile(path, pl[planes.indexOf(p)], 100);
  if (!err.isEmpty()) QMessageBox::warning(this, "Insert picture", err);
}

QString MainWindow::calibrateImage(const std::string& id, const gp_Pnt2d& a, const gp_Pnt2d& b, double realMm) {
  doc::ReferenceImage* im = doc_.image(id);
  if (!im) return "The picture no longer exists";
  doc::ReferenceImage copy = *im;
  const std::string err = copy.calibrate(a.X(), a.Y(), b.X(), b.Y(), realMm);
  if (!err.empty()) return QString::fromStdString(err);
  undo_.record(doc_, "Calibrate picture");
  *doc_.image(id) = copy;
  refreshScene();
  if (currentImage_ == id) showImage(id);
  updateTitle();
  commands_->refreshStates();
  statusBar()->showMessage(QString("Picture scaled: it is now %1 wide").arg(fmtLength(copy.width)), 8000);
  return {};
}

void MainWindow::startImageCalibration(const std::string& id) {
  if (inSketch() || !doc_.image(id)) return;
  endImageCalibration({});
  calibrateTool_ = new ImageCalibrateTool(this, view_, id);
  view_->setTool(calibrateTool_);
  statusBar()->showMessage("Calibrate: click the first point of a distance you know on the picture (Esc cancels)");
}

void MainWindow::endImageCalibration(const QString& message) {
  if (!calibrateTool_) return;
  if (view_->tool() == calibrateTool_) view_->setTool(nullptr);
  // Called from inside the tool's own handler: delete it afterwards.
  ImageCalibrateTool* t = calibrateTool_;
  calibrateTool_ = nullptr;
  QMetaObject::invokeMethod(this, [t] { delete t; }, Qt::QueuedConnection);
  if (!message.isEmpty()) statusBar()->showMessage(message, 5000);
}

void MainWindow::destroyCalibrationTool() {
  if (!calibrateTool_) return;
  if (view_->tool() == calibrateTool_) view_->setTool(nullptr);
  delete calibrateTool_;
  calibrateTool_ = nullptr;
}

void MainWindow::buildImageBox(QVBoxLayout* pv) {
  imageBox_ = new QGroupBox("Reference picture (not CAD geometry)");
  imageForm_ = new QFormLayout(imageBox_);
  pv->addWidget(imageBox_);
  imageBox_->hide();
}

void MainWindow::editImage(const std::string& id, const QString& what, const std::function<void(doc::ReferenceImage&)>& change) {
  if (!doc_.image(id)) return;
  // One undo step per control while it is being adjusted.
  const QString key = QString::fromStdString(id) + "/" + what;
  if (key != lastImageEdit_ || imageEditClock_.elapsed() > 1500) undo_.record(doc_, ("Picture " + what).toStdString());
  lastImageEdit_ = key;
  imageEditClock_.restart();
  change(*doc_.image(id));
  refreshScene();
  updateTitle();
  commands_->refreshStates();
}

void MainWindow::showImage(const std::string& id) {
  const doc::ReferenceImage* im = doc_.image(id);
  if (!im) return;
  currentImage_ = id;
  featureBox_->hide();
  meshBox_->hide();
  imageBox_->show();
  while (imageForm_->rowCount() > 0) imageForm_->removeRow(0);
  imageBox_->setTitle(QString("%1 — reference picture").arg(QString::fromStdString(id)));
  imageForm_->addRow("File", new QLabel(QString::fromStdString(im->name)));
  imageForm_->addRow("Pixels", new QLabel(QString("%1 × %2").arg(im->pixelWidth).arg(im->pixelHeight)));

  auto* plane = new QComboBox;
  plane->addItems({"XY (top)", "XZ (front)", "YZ (right side)"});
  plane->setCurrentIndex(static_cast<int>(im->plane));
  connect(plane, &QComboBox::currentIndexChanged, this, [this, id](int i) {
    editImage(id, "plane", [i](doc::ReferenceImage& m) { m.plane = static_cast<kernel::SketchPlane>(i); });
  });
  imageForm_->addRow("Plane", plane);

  auto spin = [this, id](double value, double min, const QString& what, std::function<void(doc::ReferenceImage&, double)> set) {
    auto* s = new QDoubleSpinBox;
    s->setRange(min, 1e6);
    s->setDecimals(2);
    s->setSuffix(" mm");
    s->setValue(value);
    s->setObjectName("image_" + what);
    connect(s, &QDoubleSpinBox::valueChanged, this, [this, id, what, set](double v) {
      editImage(id, what, [&](doc::ReferenceImage& m) { set(m, v); });
    });
    return s;
  };
  imageForm_->addRow("Offset", spin(im->offset, -1e6, "offset", [](doc::ReferenceImage& m, double v) { m.offset = v; }));
  imageForm_->addRow("Centre U", spin(im->centerU, -1e6, "centreU", [](doc::ReferenceImage& m, double v) { m.centerU = v; }));
  imageForm_->addRow("Centre V", spin(im->centerV, -1e6, "centreV", [](doc::ReferenceImage& m, double v) { m.centerV = v; }));
  imageForm_->addRow("Width", spin(im->width, 0.01, "width", [](doc::ReferenceImage& m, double v) { m.width = v; }));
  imageForm_->addRow("Height", new QLabel(fmtLength(im->height()) + "  (follows the width)"));

  auto* op = new QSlider(Qt::Horizontal);
  op->setObjectName("imageOpacity");
  op->setRange(5, 100);
  op->setValue(static_cast<int>(std::lround(im->opacity * 100)));
  auto* opLabel = new QLabel(QString("%1 %").arg(op->value()));
  connect(op, &QSlider::valueChanged, this, [this, id, opLabel](int v) {
    opLabel->setText(QString("%1 %").arg(v));
    editImage(id, "opacity", [v](doc::ReferenceImage& m) { m.opacity = v / 100.0; });
  });
  auto* opRow = new QWidget;
  auto* oh = new QHBoxLayout(opRow);
  oh->setContentsMargins(0, 0, 0, 0);
  oh->addWidget(op, 1);
  oh->addWidget(opLabel);
  imageForm_->addRow("Opacity", opRow);

  auto* vis = new QCheckBox("Visible");
  vis->setChecked(im->visible);
  connect(vis, &QCheckBox::toggled, this, [this, id](bool on) { editImage(id, "visibility", [on](doc::ReferenceImage& m) { m.visible = on; }); });
  imageForm_->addRow("", vis);

  auto* cal = new QPushButton("Calibrate…");
  cal->setToolTip("Click two points on the picture whose real distance you know, then type that distance");
  connect(cal, &QPushButton::clicked, this, [this, id] { startImageCalibration(id); });
  auto* del = new QPushButton("Delete Picture");
  connect(del, &QPushButton::clicked, this, [this, id] {
    QMetaObject::invokeMethod(this, [this, id] { deleteImage(id); }, Qt::QueuedConnection);
  });
  auto* btns = new QWidget;
  auto* bh = new QHBoxLayout(btns);
  bh->setContentsMargins(0, 0, 0, 0);
  bh->addWidget(cal);
  bh->addWidget(del);
  imageForm_->addRow(btns);
  auto* hint = new QLabel("The picture is only for tracing. It is saved in the project but never exported.");
  hint->setObjectName("hint");
  hint->setWordWrap(true);
  imageForm_->addRow(hint);
}

void MainWindow::deleteImage(const std::string& id) {
  auto& v = doc_.images();
  auto it = std::find_if(v.begin(), v.end(), [&](const doc::ReferenceImage& m) { return m.id == id; });
  if (it == v.end()) return;
  undo_.record(doc_, "Delete picture");
  doc_.images().erase(std::find_if(doc_.images().begin(), doc_.images().end(), [&](const doc::ReferenceImage& m) { return m.id == id; }));
  if (currentImage_ == id) {
    currentImage_.clear();
    imageBox_->hide();
    featureBox_->show();
    refreshProperties();
  }
  refreshScene();
  refreshProjectTree();
  updateTitle();
  commands_->refreshStates();
}

} // namespace hcad::app
