// File > Export STL / STEP. Only exact CAD bodies are written: sketches are
// construction data and mesh references are never passed off as CAD output.
#include "app/MainWindow.h"
#include "kernel/Export.h"

#include <BRep_Builder.hxx>
#include <TopoDS_Compound.hxx>

#include <QApplication>
#include <QCheckBox>
#include <QComboBox>
#include <QDialog>
#include <QDialogButtonBox>
#include <QFileDialog>
#include <QFileInfo>
#include <QFormLayout>
#include <QLabel>
#include <QMessageBox>
#include <QPushButton>
#include <QSettings>
#include <QStatusBar>
#include <QVBoxLayout>

#include <algorithm>

namespace hcad::app {

namespace {
bool isBody(const doc::Feature* f) {
  return f && !f->result.body.isNull() && !dynamic_cast<const doc::SketchFeature*>(f);
}
} // namespace

std::vector<std::string> MainWindow::exportBodyIds() const {
  std::vector<std::string> all;
  for (const doc::Feature* f : doc_.tipFeatures())
    if (isBody(f)) all.push_back(f->id());
  std::vector<std::string> picked;
  for (const auto& r : selection_)
    if (std::find(all.begin(), all.end(), r.featureId) != all.end() &&
        std::find(picked.begin(), picked.end(), r.featureId) == picked.end())
      picked.push_back(r.featureId);
  return picked.empty() ? all : picked;
}

QString MainWindow::exportFile(const QString& path, ExportFormat format, int stlQuality, bool ascii, int* triangles) {
  const auto ids = exportBodyIds();
  if (ids.empty()) return "There is no body to export";
  TopoDS_Compound c;
  BRep_Builder b;
  b.MakeCompound(c);
  for (const auto& id : ids) b.Add(c, doc_.feature(id)->result.body.shape());
  const TopoDS_Shape shape = ids.size() == 1 ? doc_.feature(ids.front())->result.body.shape() : TopoDS_Shape(c);
  const std::string p = path.toUtf8().toStdString();
  std::string err;
  if (format == ExportFormat::Stl)
    err = kernel::exportStl(shape, p, static_cast<kernel::StlQuality>(std::clamp(stlQuality, 0, 2)), ascii, triangles);
  else
    err = kernel::exportStep(shape, p);
  return QString::fromStdString(err);
}

void MainWindow::exportDialog(ExportFormat format) {
  const auto ids = exportBodyIds();
  if (ids.empty()) {
    QMessageBox::information(this, "Export", "There is no body to export yet.");
    return;
  }
  QStringList names;
  for (const auto& id : ids) names << QString::fromStdString(id);
  const bool hasMeshes = !doc_.meshes().empty();
  QSettings settings;
  int quality = settings.value("export/stlQuality", 1).toInt();
  bool ascii = settings.value("export/stlAscii", false).toBool();

  if (format == ExportFormat::Stl) {
    QDialog d(this);
    d.setWindowTitle("Export STL");
    auto* lay = new QVBoxLayout(&d);
    auto* what = new QLabel(QString("Bodies: %1").arg(names.join(", ")));
    what->setWordWrap(true);
    lay->addWidget(what);
    auto* form = new QFormLayout;
    auto* q = new QComboBox;
    q->setObjectName("stlQuality");
    for (int i = 0; i < 3; ++i) {
      const auto t = kernel::stlTolerance(static_cast<kernel::StlQuality>(i));
      q->addItem(QString("%1 (deviation %2 mm, %3°)")
                     .arg(kernel::toString(static_cast<kernel::StlQuality>(i)))
                     .arg(t.linear)
                     .arg(t.angular));
    }
    q->setCurrentIndex(std::clamp(quality, 0, 2));
    form->addRow("Quality", q);
    auto* a = new QCheckBox("ASCII instead of binary (bigger file)");
    a->setChecked(ascii);
    form->addRow("", a);
    lay->addLayout(form);
    auto* note = new QLabel(QString("Higher quality makes curved surfaces smoother and the file bigger.") +
                            (hasMeshes ? "\nMesh references are not exported." : ""));
    note->setWordWrap(true);
    lay->addWidget(note);
    auto* bb = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel);
    bb->button(QDialogButtonBox::Ok)->setText("Export…");
    connect(bb, &QDialogButtonBox::accepted, &d, &QDialog::accept);
    connect(bb, &QDialogButtonBox::rejected, &d, &QDialog::reject);
    lay->addWidget(bb);
    if (d.exec() != QDialog::Accepted) return;
    quality = q->currentIndex();
    ascii = a->isChecked();
    settings.setValue("export/stlQuality", quality);
    settings.setValue("export/stlAscii", ascii);
  }

  const QString ext = format == ExportFormat::Stl ? "stl" : "step";
  const QString dir = settings.value("export/dir", filePath_.isEmpty() ? QString() : QFileInfo(filePath_).absolutePath()).toString();
  const QString base = filePath_.isEmpty() ? (ids.size() == 1 ? names.front() : QString("export")) : QFileInfo(filePath_).completeBaseName();
  const QString filter = format == ExportFormat::Stl ? "STL mesh (*.stl)" : "STEP (*.step *.stp)";
  QString path = QFileDialog::getSaveFileName(this, format == ExportFormat::Stl ? "Export STL" : "Export STEP",
                                              dir.isEmpty() ? base + "." + ext : dir + "/" + base + "." + ext, filter);
  if (path.isEmpty()) return;
  const QString suffix = QFileInfo(path).suffix().toLower();
  if (format == ExportFormat::Stl ? suffix != "stl" : (suffix != "step" && suffix != "stp")) path += "." + ext;
  settings.setValue("export/dir", QFileInfo(path).absolutePath());

  QApplication::setOverrideCursor(Qt::WaitCursor);
  int tris = 0;
  const QString err = exportFile(path, format, quality, ascii, &tris);
  QApplication::restoreOverrideCursor();
  if (!err.isEmpty()) {
    QMessageBox::warning(this, "Export failed", err);
    return;
  }
  const QString file = QFileInfo(path).fileName();
  statusBar()->showMessage(format == ExportFormat::Stl
                               ? QString("Exported %1 body(ies) to %2 (%3 triangles)").arg(ids.size()).arg(file).arg(tris)
                               : QString("Exported %1 body(ies) to %2").arg(ids.size()).arg(file),
                           8000);
}

} // namespace hcad::app
