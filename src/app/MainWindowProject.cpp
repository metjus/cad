// MainWindow: project files, autosave/recovery, undo/redo, timeline and the
// modelling commands (sketch, extrude, fillet, chamfer).
#include "app/AppPaths.h"
#include "app/Icons.h"
#include "app/MainWindow.h"
#include "app/SketchEditor.h"
#include "app/DragHandle.h"
#include "app/SketchMode.h"
#include "app/TimelineWidget.h"
#include "app/Version.h"

#include <TopoDS.hxx>
#include <QEventLoop>
#include <map>
#include <QApplication>
#include <QCloseEvent>
#include <QComboBox>
#include <QDateTime>
#include <QDialog>
#include <QDialogButtonBox>
#include <QDir>
#include <QDockWidget>
#include <QFile>
#include <QFileDialog>
#include <QFileInfo>
#include <QFormLayout>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLabel>
#include <QLineEdit>
#include <QLockFile>
#include <QMenu>
#include <QMessageBox>
#include <QSettings>
#include <QStatusBar>
#include <QStyle>
#include <QTimer>
#include <QToolBar>
#include <QVBoxLayout>

#include <algorithm>
#include <filesystem>

namespace hcad::app {

namespace {

// Automated runs (smoke test, UI tests) set this so no modal question can
// block them.
bool promptsDisabled() { return qApp->property("hcad.noPrompts").toBool(); }

std::filesystem::path fsPath(const QString& p) {
#ifdef _WIN32
  return std::filesystem::path(p.toStdWString());
#else
  return std::filesystem::path(p.toStdString());
#endif
}

QString iconForFeature(const doc::Feature& f) {
  const std::string& t = f.type();
  if (t == "Sketch") return "sketch-new";
  if (t == "Extrude") {
    const auto* e = dynamic_cast<const doc::ExtrudeFeature*>(&f);
    if (e && e->operation == doc::ExtrudeOperation::Cut) return "feature-subtract";
    if (e && e->operation == doc::ExtrudeOperation::Intersect) return "feature-intersect";
    return "feature-extrude";
  }
  if (t == "Revolve") return "feature-revolve";
  if (t == "Chamfer") return "feature-chamfer";
  if (t == "Fillet") return "feature-fillet";
  if (t == "Box") return "select-object";
  if (t == "NURBS Surface") return "surface-nurbs";
  if (t == "Move Control Point") return "construct-point";
  if (t == "Sweep") return "feature-sweep";
  if (t == "Loft") return "feature-loft";
  if (t == "Shell") return "feature-shell";
  if (t == "Draft") return "feature-draft";
  if (t == "Combine") {
    const auto* c = dynamic_cast<const doc::CombineFeature*>(&f);
    if (c && c->operation == doc::ExtrudeOperation::Cut) return "feature-subtract";
    if (c && c->operation == doc::ExtrudeOperation::Intersect) return "feature-intersect";
    return "feature-union";
  }
  if (t == "Construction Plane") return "construct-plane";
  if (t == "Construction Axis") return "construct-axis";
  if (t == "Linear Pattern") return "feature-pattern-linear";
  if (t == "Circular Pattern") return "feature-pattern-circular";
  if (t == "Mirror") return "feature-mirror";
  return "edit-feature";
}

V3d_TypeOfOrientation viewFor(kernel::SketchPlane p) {
  switch (p) {
  case kernel::SketchPlane::XZ: return V3d_Yneg;
  case kernel::SketchPlane::YZ: return V3d_Xpos;
  case kernel::SketchPlane::XY: break;
  }
  return V3d_Zpos;
}

constexpr int kMaxRecent = 8;

// Selected edges -> (owning body, persistent edge references). Returns an
// error message, empty on success.
std::string collectEdges(const doc::Document& d, const std::vector<SelectionRef>& sel, std::string& input,
                         std::vector<std::string>& refs) {
  input.clear();
  refs.clear();
  for (const auto& r : sel) {
    if (r.reference.empty()) continue;
    const doc::Feature* f = d.feature(r.featureId);
    auto sub = f ? f->result.body.resolve(r.reference) : std::nullopt;
    if (!sub || sub->ShapeType() != TopAbs_EDGE) continue;
    if (!input.empty() && input != r.featureId) return "All edges must belong to the same body";
    input = r.featureId;
    refs.push_back(r.reference);
  }
  if (refs.empty()) return "Select one or more edges first: press 2, then click edges (Shift+click adds more).";
  return {};
}

} // namespace

// ---------------------------------------------------------------- state

bool MainWindow::isModified() const { return doc::toJsonText(doc_, false) != savedState_; }

void MainWindow::markSaved() {
  savedState_ = doc::toJsonText(doc_, false);
  updateTitle();
}

void MainWindow::updateTitle() {
  const QString name = filePath_.isEmpty() ? QString("Untitled") : QFileInfo(filePath_).fileName();
  setWindowTitle(QString("%1[*] — HybridCAD %2").arg(name, HCAD_VERSION));
  setWindowModified(isModified());
}

void MainWindow::resetProjectState() {
  filePath_.clear();
  currentFeature_.clear();
  selection_.clear();
  undo_.clear();
  markSaved();
  removeAutosave();
}

bool MainWindow::maybeSave() {
  if (!isModified() || promptsDisabled()) return true;
  const QString name = filePath_.isEmpty() ? QString("Untitled") : QFileInfo(filePath_).fileName();
  const auto r = QMessageBox::warning(this, "Unsaved changes", QString("Save the changes to %1?").arg(name),
                                      QMessageBox::Save | QMessageBox::Discard | QMessageBox::Cancel, QMessageBox::Save);
  if (r == QMessageBox::Save) return save();
  return r == QMessageBox::Discard;
}

void MainWindow::closeEvent(QCloseEvent* e) {
  if (inSketch()) finishSketch();
  if (!maybeSave()) {
    e->ignore();
    return;
  }
  removeAutosave();
  if (sessionLock_) sessionLock_->unlock();
  e->accept();
}

// ---------------------------------------------------------------- files

bool MainWindow::save() {
  if (filePath_.isEmpty()) return saveAs();
  return saveProjectTo(filePath_);
}

bool MainWindow::saveAs() {
  const QString start = filePath_.isEmpty() ? AppPaths::projectsDir() + "/Untitled.hcad" : filePath_;
  QString path = QFileDialog::getSaveFileName(this, "Save project", start, "HybridCAD projects (*.hcad)");
  if (path.isEmpty()) return false;
  if (!path.endsWith(".hcad", Qt::CaseInsensitive)) path += ".hcad";
  return saveProjectTo(path);
}

bool MainWindow::saveProjectTo(const QString& path) {
  QDir().mkpath(QFileInfo(path).absolutePath());
  const std::string err = doc::saveProject(doc_, fsPath(path), HCAD_VERSION);
  if (!err.empty()) {
    qWarning().noquote() << "Save failed:" << QString::fromStdString(err);
    if (!promptsDisabled()) QMessageBox::critical(this, "Save failed", QString::fromStdString(err));
    return false;
  }
  filePath_ = QFileInfo(path).absoluteFilePath();
  markSaved();
  addRecent(filePath_);
  removeAutosave();
  statusBar()->showMessage(QString("Saved %1").arg(QDir::toNativeSeparators(filePath_)), 5000);
  qInfo().noquote() << "Saved project" << filePath_;
  return true;
}

void MainWindow::openDialog() {
  if (!maybeSave()) return;
  const QString start = filePath_.isEmpty() ? AppPaths::projectsDir() : QFileInfo(filePath_).absolutePath();
  const QString path = QFileDialog::getOpenFileName(this, "Open project", start, "HybridCAD projects (*.hcad);;All files (*)");
  if (!path.isEmpty()) openProjectFile(path);
}

bool MainWindow::openProjectFile(const QString& path) {
  doc::Document d;
  const std::string err = doc::loadProject(d, fsPath(path));
  if (!err.empty()) {
    qWarning().noquote() << "Open failed:" << path << QString::fromStdString(err);
    if (!QFileInfo::exists(path)) {
      QStringList recent = recentFiles();
      recent.removeAll(QFileInfo(path).absoluteFilePath());
      QSettings().setValue("files/recent", recent);
      rebuildRecentMenu();
    }
    if (!promptsDisabled()) QMessageBox::warning(this, "Cannot open project", QString::fromStdString(err));
    return false;
  }
  if (inSketch()) finishSketch();
  doc_ = std::move(d);
  resetProjectState();
  filePath_ = QFileInfo(path).absoluteFilePath();
  recomputeAndRefresh();
  markSaved();
  addRecent(filePath_);
  view_->fitAll();
  statusBar()->showMessage(QString("Opened %1").arg(QDir::toNativeSeparators(filePath_)), 5000);
  qInfo().noquote() << "Opened project" << filePath_;
  return true;
}

QStringList MainWindow::recentFiles() const { return QSettings().value("files/recent").toStringList(); }

void MainWindow::addRecent(const QString& path) {
  QStringList r = recentFiles();
  r.removeAll(path);
  r.prepend(path);
  while (r.size() > kMaxRecent) r.removeLast();
  QSettings().setValue("files/recent", r);
  rebuildRecentMenu();
}

void MainWindow::rebuildRecentMenu() {
  if (!recentMenu_) return;
  recentMenu_->clear();
  const QStringList r = recentFiles();
  if (r.isEmpty()) {
    recentMenu_->addAction("No recent projects")->setEnabled(false);
    return;
  }
  int n = 1;
  for (const QString& p : r) {
    const QFileInfo fi(p);
    auto* a = recentMenu_->addAction(QString("&%1  %2").arg(n++).arg(fi.fileName()));
    a->setToolTip(QDir::toNativeSeparators(p));
    a->setStatusTip(QDir::toNativeSeparators(p));
    connect(a, &QAction::triggered, this, [this, p] {
      if (maybeSave()) openProjectFile(p);
    });
  }
  recentMenu_->addSeparator();
  connect(recentMenu_->addAction("Clear List"), &QAction::triggered, this, [this] {
    QSettings().remove("files/recent");
    rebuildRecentMenu();
  });
}

// ---------------------------------------------------------------- autosave

QString MainWindow::autosavePath() const { return AppPaths::recoveryDir() + "/" + sessionId_ + ".hcad"; }

void MainWindow::autosaveNow() {
  if (!isModified()) {
    removeAutosave();
    return;
  }
  const std::string state = doc::toJsonText(doc_, false);
  if (state == autosavedState_) return;
  QDir().mkpath(AppPaths::recoveryDir());
  const std::string err = doc::saveProject(doc_, fsPath(autosavePath()), HCAD_VERSION);
  if (!err.empty()) {
    qWarning().noquote() << "Autosave failed:" << QString::fromStdString(err);
    return;
  }
  QFile meta(AppPaths::recoveryDir() + "/" + sessionId_ + ".json");
  if (meta.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
    QJsonObject o{{"originalPath", filePath_}, {"savedAt", QDateTime::currentDateTime().toString(Qt::ISODate)}};
    meta.write(QJsonDocument(o).toJson());
  }
  autosavedState_ = state;
  qInfo() << "Autosaved to" << autosavePath();
}

void MainWindow::removeAutosave() {
  if (sessionId_.isEmpty()) return;
  QFile::remove(autosavePath());
  QFile::remove(AppPaths::recoveryDir() + "/" + sessionId_ + ".json");
  autosavedState_.clear();
}

bool MainWindow::checkRecovery(bool ask) {
  const QDir dir(AppPaths::recoveryDir());
  struct Orphan { QString base; QDateTime time; };
  std::vector<Orphan> orphans;
  for (const QFileInfo& fi : dir.entryInfoList({"*.hcad"}, QDir::Files)) {
    const QString id = fi.completeBaseName();
    if (id == sessionId_) continue;
    // A running session holds its lock; a crashed one left a stale lock (or none).
    QLockFile lock(dir.filePath(id + ".lock"));
    lock.setStaleLockTime(0);
    if (!lock.tryLock(0)) continue;
    lock.unlock();
    orphans.push_back({dir.filePath(id), fi.lastModified()});
  }
  if (orphans.empty()) return false;
  std::sort(orphans.begin(), orphans.end(), [](const Orphan& a, const Orphan& b) { return a.time > b.time; });
  const Orphan& o = orphans.front();
  QString original;
  {
    QFile meta(o.base + ".json");
    if (meta.open(QIODevice::ReadOnly)) original = QJsonDocument::fromJson(meta.readAll()).object().value("originalPath").toString();
  }
  bool recover = true;
  if (ask && !promptsDisabled()) {
    const QString what = original.isEmpty() ? QString("an unsaved project") : QFileInfo(original).fileName();
    recover = QMessageBox::question(this, "Recover unsaved work",
                                    QString("HybridCAD did not close normally last time.\n\nRecover the automatic backup of %1 from %2?")
                                      .arg(what, QLocale().toString(o.time, QLocale::ShortFormat)),
                                    QMessageBox::Yes | QMessageBox::No, QMessageBox::Yes) == QMessageBox::Yes;
  }
  bool recovered = false;
  if (recover) {
    doc::Document d;
    const std::string err = doc::loadProject(d, fsPath(o.base + ".hcad"));
    if (err.empty()) {
      if (inSketch()) finishSketch();
      doc_ = std::move(d);
      resetProjectState();
      filePath_ = original;
      savedState_.clear(); // recovered work is unsaved until the user saves it
      recomputeAndRefresh();
      view_->fitAll();
      statusBar()->showMessage("Recovered the automatic backup. Save it to keep it.", 10000);
      qInfo().noquote() << "Recovered autosave" << o.base;
      recovered = true;
    } else {
      qWarning().noquote() << "Recovery failed:" << QString::fromStdString(err);
      if (!promptsDisabled()) QMessageBox::warning(this, "Recovery failed", QString::fromStdString(err));
    }
  }
  for (const auto& x : orphans)
    for (const char* ext : {".hcad", ".json", ".lock"}) QFile::remove(x.base + ext);
  return recovered;
}

// ---------------------------------------------------------------- undo

void MainWindow::beginChange(const QString& label) { undo_.record(doc_, label.toStdString()); }

bool MainWindow::undo() {
  if (!undo_.canUndo()) return false;
  const QString label = QString::fromStdString(undo_.undoLabel());
  if (!undo_.undo(doc_)) return false;
  if (inSketch() && !doc_.feature(sketchId_)) {
    sketch_->end();
    sketchBar_->hide();
    sketchRulesBar_->hide();
    sketchId_.clear();
  }
  recomputeAndRefresh();
  statusBar()->showMessage("Undo: " + label, 4000);
  return true;
}

bool MainWindow::redo() {
  if (!undo_.canRedo()) return false;
  const QString label = QString::fromStdString(undo_.redoLabel());
  if (!undo_.redo(doc_)) return false;
  recomputeAndRefresh();
  statusBar()->showMessage("Redo: " + label, 4000);
  return true;
}

// ---------------------------------------------------------------- timeline

void MainWindow::refreshTimeline() {
  if (!timeline_) return;
  std::vector<TimelineWidget::Item> items;
  for (const auto& f : doc_.features()) {
    TimelineWidget::Item it;
    it.id = QString::fromStdString(f->id());
    it.type = QString::fromStdString(f->type());
    it.summary = QString::fromStdString(f->summary());
    it.error = QString::fromStdString(f->error);
    it.icon = Icons::get(iconForFeature(*f));
    it.status = f->status;
    it.suppressed = f->suppressed;
    items.push_back(std::move(it));
  }
  timeline_->setItems(std::move(items), doc_.activeCount());
  timeline_->setCurrent(QString::fromStdString(currentFeature_));
}

void MainWindow::showFeatureMenu(const std::string& id, const QPoint& globalPos) {
  doc::Feature* f = doc_.feature(id);
  if (!f || inSketch()) return;
  const int index = doc_.indexOf(id);
  QMenu menu;
  if (dynamic_cast<doc::SketchFeature*>(f)) menu.addAction(Icons::get("edit-feature"), "Edit Sketch", this, [this, id] { editSketch(id); });
  else menu.addAction(Icons::get("edit-feature"), "Edit", this, [this, id] { showFeature(id); });
  menu.addAction(Icons::get("edit-suppress"), f->suppressed ? "Unsuppress" : "Suppress", this,
                 [this, id, on = !f->suppressed] { setSuppressed(id, on); });
  menu.addSeparator();
  menu.addAction(Icons::get("edit-rollback"), "Move Marker Here", this, [this, index] { setMarker(index + 1); });
  if (doc_.rollbackIndex() >= 0)
    menu.addAction("Move Marker to End", this, [this] { setMarker(static_cast<int>(doc_.features().size())); });
  menu.addSeparator();
  menu.addAction(Icons::get("edit-delete"), "Delete", this, [this, id] { deleteFeature(id); });
  if (doc_.rollbackIndex() >= 0) menu.addAction("Delete Steps After Marker", this, [this] { deleteStepsAfterMarker(true); });
  menu.exec(globalPos);
}

void MainWindow::setMarker(int activeCount) {
  if (inSketch() || doc_.features().empty()) return;
  const int n = static_cast<int>(doc_.features().size());
  activeCount = std::clamp(activeCount, 1, n);
  const int rb = activeCount >= n ? -1 : activeCount - 1;
  if (rb == doc_.rollbackIndex()) return;
  beginChange("Move timeline marker");
  doc_.setRollbackIndex(rb);
  recomputeAndRefresh();
}

bool MainWindow::deleteFeature(const std::string& id) {
  if (!doc_.feature(id) || inSketch()) return false;
  beginChange(QString("Delete %1").arg(QString::fromStdString(id)));
  doc_.removeFeature(id);
  if (currentFeature_ == id) currentFeature_.clear();
  recomputeAndRefresh();
  statusBar()->showMessage(QString("Deleted %1. Steps that used it are marked red. Undo (Ctrl+Z) brings it back.")
                             .arg(QString::fromStdString(id)), 8000);
  return true;
}

int MainWindow::deleteStepsAfterMarker(bool confirm) {
  if (inSketch()) return 0;
  const int n = static_cast<int>(doc_.features().size()) - doc_.activeCount();
  if (n <= 0) return 0;
  if (confirm && !promptsDisabled() &&
      QMessageBox::question(this, "Delete steps", QString("Delete the %1 step(s) after the marker?\n\nUndo (Ctrl+Z) can bring them back.").arg(n)) !=
        QMessageBox::Yes)
    return 0;
  beginChange("Delete steps after marker");
  doc_.deleteAfterMarker();
  if (!doc_.feature(currentFeature_)) currentFeature_.clear();
  recomputeAndRefresh();
  return n;
}

void MainWindow::setSuppressed(const std::string& id, bool on) {
  doc::Feature* f = doc_.feature(id);
  if (!f || f->suppressed == on) return;
  beginChange(QString("%1 %2").arg(on ? "Suppress" : "Unsuppress", QString::fromStdString(id)));
  doc_.feature(id)->suppressed = on;
  recomputeAndRefresh();
}

// ---------------------------------------------------------------- sketch

bool MainWindow::inSketch() const { return sketch_ && sketch_->active(); }

std::string MainWindow::insertFeature(std::unique_ptr<doc::Feature> f, const QString& label) {
  beginChange(label);
  const std::string id = f->id();
  doc_.insertFeature(std::move(f));
  return id;
}

bool MainWindow::selectedPlanarFace(std::string& bodyId, std::string& faceRef, std::string* why) const {
  for (const auto& r : selection_) {
    if (r.reference.empty()) continue;
    const doc::Feature* f = doc_.feature(r.featureId);
    if (!f || f->result.body.isNull() || dynamic_cast<const doc::SketchFeature*>(f)) continue;
    auto sub = f->result.body.resolve(r.reference);
    if (!sub || sub->ShapeType() != TopAbs_FACE) continue;
    gp_Ax3 frame;
    const std::string err = kernel::planarFaceFrame(f->result.body.shape(), TopoDS::Face(*sub), frame);
    if (!err.empty()) {
      if (why) *why = err;
      continue;
    }
    bodyId = r.featureId;
    faceRef = r.reference;
    return true;
  }
  return false;
}

std::string MainWindow::startSketchOnFace(const std::string& bodyId, const std::string& faceRef, std::string* error) {
  if (inSketch()) finishSketch();
  const std::string id = doc_.nextId("Sketch");
  auto sk = std::make_unique<doc::SketchFeature>(id, kernel::SketchPlane::XY);
  sk->faceFeature = bodyId;
  sk->faceRef = faceRef;
  insertFeature(std::move(sk), "New sketch on face");
  recomputeAndRefresh();
  const doc::Feature* f = doc_.feature(id);
  if (f && f->status == doc::FeatureStatus::Error) {
    if (error) *error = f->error;
    undo_.revertLast(doc_);
    recomputeAndRefresh();
    return {};
  }
  editSketch(id);
  return id;
}

void MainWindow::newSketchDialog() {
  if (inSketch()) return;
  for (const auto& r : selection_)
    if (const doc::Feature* f = doc_.feature(r.featureId); f && f->result.plane) {
      startSketchOnPlane(r.featureId);
      return;
    }
  {
    std::string body, face, why;
    if (selectedPlanarFace(body, face, &why)) {
      std::string err;
      if (startSketchOnFace(body, face, &err).empty()) {
        statusBar()->showMessage(QString::fromStdString(err), 8000);
        if (!promptsDisabled()) QMessageBox::information(this, "New Sketch", QString::fromStdString(err));
      }
      return;
    }
    if (!why.empty()) {
      const QString msg = QString::fromStdString(why) + ". Select a flat face (3, then click), or clear the selection to pick a standard plane.";
      statusBar()->showMessage(msg, 8000);
      if (!promptsDisabled()) QMessageBox::information(this, "New Sketch", msg);
      return;
    }
  }
  if (promptsDisabled()) {
    startSketch(kernel::SketchPlane::XY);
    return;
  }
  QDialog dlg(this);
  dlg.setWindowTitle("New Sketch");
  auto* form = new QFormLayout(&dlg);
  auto* plane = new QComboBox;
  plane->addItem("XY plane (top)", "XY");
  plane->addItem("XZ plane (front)", "XZ");
  plane->addItem("YZ plane (right)", "YZ");
  for (const auto& cp : constructionFeatures(true)) plane->addItem(cp + " (construction plane)", "@" + cp);
  auto* offset = new QLineEdit("0 mm");
  offset->setToolTip("Distance of the sketch plane from the origin along its normal. Expressions and parameters work here.");
  form->addRow("Plane", plane);
  form->addRow("Offset", offset);
  auto* bb = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel);
  connect(bb, &QDialogButtonBox::accepted, &dlg, &QDialog::accept);
  connect(bb, &QDialogButtonBox::rejected, &dlg, &QDialog::reject);
  form->addRow(bb);
  connect(plane, &QComboBox::currentIndexChanged, offset, [plane, offset] { offset->setEnabled(!plane->currentData().toString().startsWith('@')); });
  if (dlg.exec() != QDialog::Accepted) return;
  if (plane->currentData().toString().startsWith('@')) {
    startSketchOnPlane(plane->currentData().toString().mid(1).toStdString());
    return;
  }
  kernel::SketchPlane p = kernel::SketchPlane::XY;
  kernel::sketchPlaneFromString(plane->currentData().toString().toStdString(), p);
  const QString off = offset->text().trimmed();
  startSketch(p, off.isEmpty() ? "0 mm" : off.toStdString());
}

std::string MainWindow::startSketch(kernel::SketchPlane plane, const std::string& offset) {
  if (inSketch()) finishSketch();
  const std::string id = doc_.nextId("Sketch");
  insertFeature(std::make_unique<doc::SketchFeature>(id, plane, offset), "New sketch");
  editSketch(id);
  return id;
}

void MainWindow::editSketch(const std::string& id) {
  auto* s = dynamic_cast<doc::SketchFeature*>(doc_.feature(id));
  if (!s) return;
  if (inSketch()) finishSketch();
  endImageCalibration({});
  // Like editing any earlier step: the model is shown as it was at the
  // sketch; the marker goes back to where it was when the sketch is done.
  sketchSavedActive_ = doc_.activeCount();
  const int idx = doc_.indexOf(id);
  doc_.setRollbackIndex(idx == static_cast<int>(doc_.features().size()) - 1 ? -1 : idx);
  sketchId_ = id;
  scene_->setActiveSketch(id);
  recomputeAndRefresh();
  s = dynamic_cast<doc::SketchFeature*>(doc_.feature(id));
  const gp_Ax3 frame = s->frame();
  if (view_->isReady()) sketchCamera_ = view_->cameraCopy();
  sketch_->begin(frame);
  // An existing sketch opens for editing; an empty one for drawing.
  if (!s->entities().empty()) sketch_->setTool(SketchMode::Tool::None);
  if (s->onFace()) view_->lookAlong(frame.Direction(), frame.YDirection(), true);
  else view_->setStandardView(viewFor(s->plane), true);
  sketchBar_->show();
  sketchRulesBar_->show();
  setSelectionMode(SelectionMode::Object);
  showFeature(id);
  commands_->refreshStates();
  qInfo().noquote() << "Editing sketch" << QString::fromStdString(id);
}

void MainWindow::finishSketch() {
  if (!inSketch()) return;
  sketchEdit_->clear();
  sketch_->end();
  sketchBar_->hide();
  sketchRulesBar_->hide();
  const std::string id = sketchId_;
  sketchId_.clear();
  scene_->setActiveSketch({});
  if (!sketchCamera_.IsNull()) view_->animateTo(sketchCamera_); // back to the view before the sketch
  sketchCamera_.Nullify();
  const int n = static_cast<int>(doc_.features().size());
  if (sketchSavedActive_ > 0) doc_.setRollbackIndex(sketchSavedActive_ >= n ? -1 : sketchSavedActive_ - 1);
  recomputeAndRefresh();
  commands_->refreshStates();
  const auto* s = dynamic_cast<const doc::SketchFeature*>(doc_.feature(id));
  if (s && !s->entities().empty())
    statusBar()->showMessage("Sketch finished. Press E to extrude it.", 6000);
}

// ---------------------------------------------------------------- features

std::string MainWindow::sketchForExtrude() const {
  for (const auto& r : selection_)
    if (dynamic_cast<const doc::SketchFeature*>(doc_.feature(r.featureId))) return r.featureId;
  if (dynamic_cast<const doc::SketchFeature*>(doc_.feature(currentFeature_)) && doc_.indexOf(currentFeature_) < doc_.activeCount())
    return currentFeature_;
  // The most recent sketch with profiles that nothing uses yet.
  const auto tips = doc_.tipFeatures();
  for (auto it = tips.rbegin(); it != tips.rend(); ++it)
    if (dynamic_cast<const doc::SketchFeature*>(*it) && !(*it)->result.body.isNull()) return (*it)->id();
  return {};
}

std::string MainWindow::addExtrude(const std::string& sketchId, const std::string& distance, doc::ExtrudeOperation op,
                                   const std::string& targetId, std::string* error) {
  if (!dynamic_cast<doc::SketchFeature*>(doc_.feature(sketchId))) {
    if (error) *error = "Choose a sketch to extrude";
    return {};
  }
  const std::string id = doc_.nextId("Extrude");
  insertFeature(std::make_unique<doc::ExtrudeFeature>(id, sketchId, distance, op, targetId), "Extrude");
  if (op != doc::ExtrudeOperation::NewBody) doc_.redirectLaterSteps(id, targetId);
  currentFeature_ = id;
  recomputeAndRefresh();
  if (error) *error = doc_.feature(id)->error;
  return id;
}

std::string MainWindow::addEdgeBlend(doc::EdgeBlendFeature::Kind kind, const std::vector<SelectionRef>& edges, const std::string& size,
                                     std::string* error) {
  auto fail = [&](const std::string& e) {
    if (error) *error = e;
    return std::string();
  };
  std::vector<std::string> refs;
  std::string input;
  if (auto e = collectEdges(doc_, edges, input, refs); !e.empty()) return fail(e);
  const bool chamfer = kind == doc::EdgeBlendFeature::Kind::Chamfer;
  const std::string id = doc_.nextId(chamfer ? "Chamfer" : "Fillet");
  insertFeature(std::make_unique<doc::EdgeBlendFeature>(id, kind, input, refs, size), chamfer ? "Chamfer" : "Fillet");
  doc_.redirectLaterSteps(id, input);
  currentFeature_ = id;
  recomputeAndRefresh();
  if (error) *error = doc_.feature(id)->error;
  return id;
}

bool MainWindow::handleGeometry(const std::string& featureId, gp_Pnt& base, gp_Dir& dir, std::string& key, double& min) const {
  const doc::Feature* f = doc_.feature(featureId);
  if (!f) return false;
  if (const auto* b = dynamic_cast<const doc::EdgeBlendFeature*>(f)) {
    const doc::Feature* in = doc_.feature(b->inputId());
    if (!in || in->result.body.isNull() || b->edgeRefs.empty()) return false;
    if (!kernel::edgeHandle(in->result.body, b->edgeRefs.front(), base, dir).empty()) return false;
    key = b->kind == doc::EdgeBlendFeature::Kind::Chamfer ? "Distance" : "Radius";
    min = 0.01;
    return true;
  }
  if (const auto* e = dynamic_cast<const doc::ExtrudeFeature*>(f)) {
    const doc::Feature* in = doc_.feature(e->inputId());
    if (!in || in->result.body.isNull()) return false;
    key = "Distance";
    if (e->isFaceMode()) {
      auto sub = in->result.body.resolve(e->faceRef);
      if (!sub || sub->ShapeType() != TopAbs_FACE) return false;
      gp_Ax3 fr;
      if (!kernel::planarFaceFrame(in->result.body.shape(), TopoDS::Face(*sub), fr).empty()) return false;
      base = kernel::facesCentre(*sub);
      dir = e->operation == doc::ExtrudeOperation::Cut ? fr.Direction().Reversed() : fr.Direction();
      min = 0.01;
      return true;
    }
    const auto* sk = dynamic_cast<const doc::SketchFeature*>(in);
    if (!sk) return false;
    base = kernel::facesCentre(in->result.body.shape());
    dir = sk->frame().Direction();
    min = -1e6;
    return true;
  }
  return false;
}

bool MainWindow::attachHandle(const std::string& featureId) {
  handleFeature_ = featureId;
  handleKey_.clear();
  refreshHandle();
  return handle_->visible();
}

void MainWindow::detachHandle() {
  handleFeature_.clear();
  handleKey_.clear();
  handleSync_ = nullptr;
  handle_->hide();
}

void MainWindow::refreshHandle() {
  if (!handle_ || handleFeature_.empty()) return;
  if (handle_->dragging() && !handleKey_.empty()) {
    handle_->redisplay(); // keep following the mouse; geometry does not change during a drag
    return;
  }
  gp_Pnt base;
  gp_Dir dir;
  std::string key;
  double min = 0;
  const doc::Feature* f = doc_.feature(handleFeature_);
  if (!f || !handleGeometry(handleFeature_, base, dir, key, min) || !f->param(key)) {
    handle_->hide();
    return;
  }
  handleKey_ = key;
  handle_->setRange(min, 1e6);
  handle_->setGeometry(base, dir);
  handle_->setValue(f->value(key));
  if (!handle_->visible()) handle_->show();
  else handle_->redisplay();
}

bool MainWindow::runFeatureEditor(const QString& title, const std::string& featureId, QWidget* extra) {
  if (promptsDisabled()) {
    delete extra;
    return true;
  }
  QDialog dlg(this);
  dlg.setWindowTitle(title);
  auto* form = new QFormLayout(&dlg);
  auto* status = new QLabel;
  status->setWordWrap(true);
  auto updateStatus = [this, featureId, status] {
    const doc::Feature* f = doc_.feature(featureId);
    if (f && f->status == doc::FeatureStatus::Error) {
      status->setObjectName("error");
      status->setText(QString::fromStdString(f->error));
    } else {
      status->setObjectName("hint");
      status->setText(f ? QString::fromStdString(f->summary()) : QString());
    }
    status->style()->unpolish(status);
    status->style()->polish(status);
  };
  auto* timer = new QTimer(&dlg);
  timer->setSingleShot(true);
  timer->setInterval(120);
  connect(timer, &QTimer::timeout, this, [this, updateStatus] {
    recomputeAndRefresh();
    updateStatus();
  });
  std::map<std::string, QLineEdit*> edits;
  if (doc::Feature* f = doc_.feature(featureId)) {
    for (const auto& p : f->params()) {
      auto* edit = new QLineEdit(QString::fromStdString(p.expression));
      const std::string key = p.key;
      connect(edit, &QLineEdit::textEdited, this, [this, featureId, key, timer](const QString& t) {
        if (auto* ft = doc_.feature(featureId))
          if (auto* prm = ft->param(key)) prm->expression = t.trimmed().toStdString();
        timer->start();
      });
      edits[key] = edit;
      form->addRow(QString::fromStdString(p.label), edit);
    }
  }
  if (extra) form->addRow(extra);
  form->addRow(status);
  auto* bb = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel);
  connect(bb, &QDialogButtonBox::accepted, &dlg, &QDialog::accept);
  connect(bb, &QDialogButtonBox::rejected, &dlg, &QDialog::reject);
  form->addRow(bb);
  updateStatus();
  // Drag arrow in the viewport; it writes the same expression as typing.
  attachHandle(featureId);
  handleSync_ = [this, edits, updateStatus](const QString& text) {
    auto it = edits.find(handleKey_);
    if (it != edits.end()) it->second->setText(text);
    updateStatus();
  };
  if (handle_->visible())
    statusBar()->showMessage("Drag the arrow in the view, or type a value. Ctrl while dragging = finer steps.", 8000);
  dlg.move(mapToGlobal(QPoint(width() - 420, 120)));
  // Not modal: the viewport stays usable for the arrow and for navigation.
  // Other commands (except view commands) are locked meanwhile.
  commands_->setLocked(true, {"View", "Selection"});
  dlg.setModal(false);
  dlg.show();
  QEventLoop loop;
  connect(&dlg, &QDialog::finished, &loop, &QEventLoop::quit);
  connect(qApp, &QCoreApplication::aboutToQuit, &loop, &QEventLoop::quit);
  loop.exec();
  const bool ok = dlg.result() == QDialog::Accepted;
  detachHandle();
  commands_->setLocked(false);
  timer->stop();
  if (!ok) {
    undo_.revertLast(doc_);
    recomputeAndRefresh();
    return false;
  }
  recomputeAndRefresh();
  return true;
}

void MainWindow::setSnapStep(double mm) {
  sketch_->setSnapStep(mm);
  if (snapBox_) {
    const int i = snapBox_->findData(mm);
    if (i >= 0 && i != snapBox_->currentIndex()) snapBox_->setCurrentIndex(i);
  }
  statusBar()->showMessage(QString("Snap step %1 mm. Hold Ctrl to place points freely.").arg(mm), 4000);
}

std::string MainWindow::addFaceExtrude(const std::string& bodyId, const std::string& faceRef, const std::string& distance,
                                       doc::ExtrudeOperation op, std::string* error) {
  if (!doc_.feature(bodyId)) {
    if (error) *error = "Choose a face of a body to extrude";
    return {};
  }
  const std::string id = doc_.nextId("Extrude");
  insertFeature(doc::ExtrudeFeature::onFace(id, bodyId, faceRef, distance, op), "Extrude face");
  if (op != doc::ExtrudeOperation::NewBody) doc_.redirectLaterSteps(id, bodyId);
  currentFeature_ = id;
  recomputeAndRefresh();
  if (error) *error = doc_.feature(id)->error;
  return id;
}

void MainWindow::faceExtrudeDialog(const std::string& bodyId, const std::string& faceRef) {
  undo_.record(doc_, "Extrude face");
  const std::string id = doc_.nextId("Extrude");
  doc_.insertFeature(doc::ExtrudeFeature::onFace(id, bodyId, faceRef, "10 mm", doc::ExtrudeOperation::Join));
  currentFeature_ = id;
  recomputeAndRefresh();

  auto* extra = new QWidget;
  auto* form = new QFormLayout(extra);
  form->setContentsMargins(0, 0, 0, 0);
  auto* opBox = new QComboBox;
  opBox->addItem("Join (pull the face out)", static_cast<int>(doc::ExtrudeOperation::Join));
  opBox->addItem("Cut (push the face in)", static_cast<int>(doc::ExtrudeOperation::Cut));
  opBox->addItem("New Body", static_cast<int>(doc::ExtrudeOperation::NewBody));
  form->addRow("Operation", opBox);
  connect(opBox, &QComboBox::currentIndexChanged, this, [this, id, opBox] {
    auto* e = dynamic_cast<doc::ExtrudeFeature*>(doc_.feature(id));
    if (!e) return;
    e->operation = static_cast<doc::ExtrudeOperation>(opBox->currentData().toInt());
    recomputeAndRefresh();
  });
  if (runFeatureEditor("Extrude face of " + QString::fromStdString(bodyId), id, extra)) {
    if (auto* e = dynamic_cast<doc::ExtrudeFeature*>(doc_.feature(id)); e && e->operation != doc::ExtrudeOperation::NewBody) {
      doc_.redirectLaterSteps(id, bodyId);
      recomputeAndRefresh();
    }
  }
}

void MainWindow::extrudeDialog() {
  // A selected sketch wins, then a selected flat face, then the most recent
  // unused sketch.
  bool sketchSelected = false;
  for (const auto& r : selection_)
    sketchSelected = sketchSelected || dynamic_cast<const doc::SketchFeature*>(doc_.feature(r.featureId));
  if (!sketchSelected) {
    std::string body, face, why;
    if (selectedPlanarFace(body, face, &why)) {
      faceExtrudeDialog(body, face);
      return;
    }
    if (!why.empty()) {
      const QString msg = QString::fromStdString(why) + ".";
      statusBar()->showMessage(msg, 8000);
      if (!promptsDisabled()) QMessageBox::information(this, "Extrude", msg);
      return;
    }
  }
  const std::string sketchId = sketchForExtrude();
  if (sketchId.empty()) {
    const QString msg = "Nothing to extrude yet. Draw a sketch first (S), or select a flat face of a body (3, then click).";
    statusBar()->showMessage(msg, 8000);
    if (!promptsDisabled()) QMessageBox::information(this, "Extrude", msg);
    return;
  }
  // Bodies the result can be combined with: solids shown before the marker.
  QStringList bodies;
  for (const doc::Feature* f : doc_.tipFeatures())
    if (!f->result.body.isNull() && !f->result.nurbs && !dynamic_cast<const doc::SketchFeature*>(f))
      bodies << QString::fromStdString(f->id());
  const auto op = bodies.isEmpty() ? doc::ExtrudeOperation::NewBody : doc::ExtrudeOperation::Join;
  const std::string target = bodies.isEmpty() ? std::string() : bodies.last().toStdString();
  undo_.record(doc_, "Extrude");
  const std::string id = doc_.nextId("Extrude");
  doc_.insertFeature(std::make_unique<doc::ExtrudeFeature>(id, sketchId, "10 mm", op, target));
  currentFeature_ = id;
  recomputeAndRefresh();

  auto* extra = new QWidget;
  auto* form = new QFormLayout(extra);
  form->setContentsMargins(0, 0, 0, 0);
  auto* opBox = new QComboBox;
  for (auto o : {doc::ExtrudeOperation::NewBody, doc::ExtrudeOperation::Join, doc::ExtrudeOperation::Cut, doc::ExtrudeOperation::Intersect})
    opBox->addItem(doc::toString(o), static_cast<int>(o));
  opBox->setCurrentIndex(static_cast<int>(op));
  auto* targetBox = new QComboBox;
  targetBox->addItems(bodies);
  targetBox->setCurrentIndex(static_cast<int>(bodies.size()) - 1);
  targetBox->setEnabled(op != doc::ExtrudeOperation::NewBody);
  if (bodies.isEmpty()) opBox->setEnabled(false);
  auto* extentBox = new QComboBox;
  extentBox->setObjectName("extrudeExtent");
  for (auto x : {doc::ExtrudeExtent::OneSide, doc::ExtrudeExtent::Symmetric, doc::ExtrudeExtent::TwoSides})
    extentBox->addItem(doc::toString(x), static_cast<int>(x));
  auto* otherSide = new QLineEdit("10 mm");
  otherSide->setObjectName("extrudeDistance2");
  otherSide->setToolTip("Distance on the other side of the sketch plane");
  form->addRow("Direction", extentBox);
  form->addRow("Other side", otherSide);
  form->setRowVisible(otherSide, false);
  form->addRow("Operation", opBox);
  form->addRow("Body", targetBox);
  auto apply = [this, id, opBox, targetBox, extentBox, otherSide, form] {
    auto* e = dynamic_cast<doc::ExtrudeFeature*>(doc_.feature(id));
    if (!e) return;
    e->operation = static_cast<doc::ExtrudeOperation>(opBox->currentData().toInt());
    e->targetId = e->operation == doc::ExtrudeOperation::NewBody ? std::string() : targetBox->currentText().toStdString();
    targetBox->setEnabled(e->operation != doc::ExtrudeOperation::NewBody);
    const auto ext = static_cast<doc::ExtrudeExtent>(extentBox->currentData().toInt());
    e->setExtent(ext, otherSide->text().trimmed().toStdString());
    if (auto* p2 = e->param("Distance2")) p2->expression = otherSide->text().trimmed().toStdString();
    form->setRowVisible(otherSide, ext == doc::ExtrudeExtent::TwoSides);
    recomputeAndRefresh();
  };
  connect(opBox, &QComboBox::currentIndexChanged, this, apply);
  connect(targetBox, &QComboBox::currentIndexChanged, this, apply);
  connect(extentBox, &QComboBox::currentIndexChanged, this, apply);
  connect(otherSide, &QLineEdit::textEdited, this, apply);
  if (runFeatureEditor("Extrude " + QString::fromStdString(sketchId), id, extra)) {
    if (auto* e = dynamic_cast<doc::ExtrudeFeature*>(doc_.feature(id)); e && e->operation != doc::ExtrudeOperation::NewBody) {
      doc_.redirectLaterSteps(id, e->targetId);
      recomputeAndRefresh();
    }
  }
}

void MainWindow::edgeBlendDialog(doc::EdgeBlendFeature::Kind kind) {
  const bool chamfer = kind == doc::EdgeBlendFeature::Kind::Chamfer;
  std::vector<std::string> refs;
  std::string input;
  const std::string err = collectEdges(doc_, selection_, input, refs);
  if (!err.empty()) {
    statusBar()->showMessage(QString::fromStdString(err), 8000);
    if (!promptsDisabled()) QMessageBox::information(this, chamfer ? "Chamfer" : "Fillet", QString::fromStdString(err));
    return;
  }
  undo_.record(doc_, chamfer ? "Chamfer" : "Fillet");
  const std::string id = doc_.nextId(chamfer ? "Chamfer" : "Fillet");
  doc_.insertFeature(std::make_unique<doc::EdgeBlendFeature>(id, kind, input, refs, chamfer ? "1 mm" : "2 mm"));
  currentFeature_ = id;
  recomputeAndRefresh();
  if (runFeatureEditor(QString("%1 on %2 edge(s)").arg(chamfer ? "Chamfer" : "Fillet").arg(refs.size()), id)) {
    doc_.redirectLaterSteps(id, input);
    recomputeAndRefresh();
  }
}

// ---------------------------------------------------------------- revolve

std::string MainWindow::addRevolve(const std::string& sketchId, doc::RevolveAxis axis, const std::string& angle,
                                   doc::ExtrudeOperation op, const std::string& targetId, std::string* error) {
  if (!dynamic_cast<doc::SketchFeature*>(doc_.feature(sketchId))) {
    if (error) *error = "Choose a sketch to revolve";
    return {};
  }
  const std::string id = doc_.nextId("Revolve");
  insertFeature(std::make_unique<doc::RevolveFeature>(id, sketchId, axis, angle, op, targetId), "Revolve");
  if (op != doc::ExtrudeOperation::NewBody) doc_.redirectLaterSteps(id, targetId);
  currentFeature_ = id;
  recomputeAndRefresh();
  if (error) *error = doc_.feature(id)->error;
  return id;
}

void MainWindow::revolveDialog() {
  const std::string sketchId = sketchForExtrude();
  if (sketchId.empty()) {
    const QString msg = "Nothing to revolve yet. Draw a sketch first (S); the profile must lie on one side of a sketch axis.";
    statusBar()->showMessage(msg, 8000);
    if (!promptsDisabled()) QMessageBox::information(this, "Revolve", msg);
    return;
  }
  QStringList bodies;
  for (const doc::Feature* f : doc_.tipFeatures())
    if (!f->result.body.isNull() && !f->result.nurbs && !dynamic_cast<const doc::SketchFeature*>(f))
      bodies << QString::fromStdString(f->id());
  // Pick the axis the profiles do not cross (V first: a profile right of the
  // vertical axis gives the usual turned part).
  const auto* sk = dynamic_cast<const doc::SketchFeature*>(doc_.feature(sketchId));
  doc::RevolveAxis axis = doc::RevolveAxis::SketchV;
  for (auto a : {doc::RevolveAxis::SketchV, doc::RevolveAxis::SketchU})
    if (kernel::revolveFaces(sk->result.body, doc::RevolveFeature::axisFor(sk->frame(), a), 360, "probe").ok()) {
      axis = a;
      break;
    }
  std::string axisLine; // a construction line in the sketch is the usual axis
  for (const auto& en : sk->entities())
    if (en.kind == doc::SketchEntity::Kind::Line && en.construction) {
      gp_Ax1 ax;
      if (doc::RevolveFeature::axisFor(*sk, doc::RevolveAxis::SketchLine, en.name, ax).empty() &&
          kernel::revolveFaces(sk->result.body, ax, 360, "probe").ok()) {
        axisLine = en.name;
        break;
      }
    }
  undo_.record(doc_, "Revolve");
  const std::string id = doc_.nextId("Revolve");
  {
    auto rv = std::make_unique<doc::RevolveFeature>(id, sketchId, axisLine.empty() ? axis : doc::RevolveAxis::SketchLine, "360",
                                                    doc::ExtrudeOperation::NewBody);
    rv->axisRef = axisLine;
    doc_.insertFeature(std::move(rv));
  }
  currentFeature_ = id;
  recomputeAndRefresh();

  auto* extra = new QWidget;
  auto* form = new QFormLayout(extra);
  form->setContentsMargins(0, 0, 0, 0);
  auto* axisBox = new QComboBox;
  axisBox->setObjectName("revolveAxis");
  axisBox->addItem("Sketch horizontal axis (U)", QString("U"));
  axisBox->addItem("Sketch vertical axis (V)", QString("V"));
  for (const auto& en : sk->entities())
    if (en.kind == doc::SketchEntity::Kind::Line)
      axisBox->addItem(QString("Line %1%2").arg(QString::fromStdString(en.name), en.construction ? " (construction)" : ""),
                       QString::fromStdString("L:" + en.name));
  axisBox->setCurrentIndex(!axisLine.empty() ? std::max(0, axisBox->findData(QString::fromStdString("L:" + axisLine)))
                           : axis == doc::RevolveAxis::SketchU ? 0 : 1);
  auto* opBox = new QComboBox;
  for (auto o : {doc::ExtrudeOperation::NewBody, doc::ExtrudeOperation::Join, doc::ExtrudeOperation::Cut, doc::ExtrudeOperation::Intersect})
    opBox->addItem(doc::toString(o), static_cast<int>(o));
  auto* targetBox = new QComboBox;
  targetBox->addItems(bodies);
  targetBox->setCurrentIndex(static_cast<int>(bodies.size()) - 1);
  targetBox->setEnabled(false);
  if (bodies.isEmpty()) opBox->setEnabled(false);
  form->addRow("Axis", axisBox);
  form->addRow("Operation", opBox);
  form->addRow("Body", targetBox);
  auto apply = [this, id, axisBox, opBox, targetBox] {
    auto* r = dynamic_cast<doc::RevolveFeature*>(doc_.feature(id));
    if (!r) return;
    const QString a = axisBox->currentData().toString();
    r->axis = a == "U" ? doc::RevolveAxis::SketchU : a == "V" ? doc::RevolveAxis::SketchV : doc::RevolveAxis::SketchLine;
    r->axisRef = r->axis == doc::RevolveAxis::SketchLine ? a.mid(2).toStdString() : std::string();
    r->operation = static_cast<doc::ExtrudeOperation>(opBox->currentData().toInt());
    r->targetId = r->operation == doc::ExtrudeOperation::NewBody ? std::string() : targetBox->currentText().toStdString();
    targetBox->setEnabled(r->operation != doc::ExtrudeOperation::NewBody);
    recomputeAndRefresh();
  };
  connect(axisBox, &QComboBox::currentIndexChanged, this, apply);
  connect(opBox, &QComboBox::currentIndexChanged, this, apply);
  connect(targetBox, &QComboBox::currentIndexChanged, this, apply);
  if (runFeatureEditor("Revolve " + QString::fromStdString(sketchId), id, extra)) {
    if (auto* r = dynamic_cast<doc::RevolveFeature*>(doc_.feature(id)); r && r->operation != doc::ExtrudeOperation::NewBody) {
      doc_.redirectLaterSteps(id, r->targetId);
      recomputeAndRefresh();
    }
  }
}

} // namespace hcad::app
