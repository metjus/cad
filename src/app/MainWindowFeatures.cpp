// Commands and dialogs for sweep, loft, shell, draft, combine, construction
// planes and axes, patterns and mirror.
#include "app/CommandRegistry.h"
#include "app/MainWindow.h"
#include "document/Features.h"
#include "kernel/Advanced.h"

#include <BRepAdaptor_Surface.hxx>
#include <TopoDS.hxx>

#include <QApplication>
#include <QCheckBox>
#include <QComboBox>
#include <QFormLayout>
#include <QLabel>
#include <QListWidget>
#include <QMessageBox>
#include <QStatusBar>

namespace hcad::app {

namespace {

bool noPrompts() { return qApp->property("hcad.noPrompts").toBool(); }

using Op = doc::ExtrudeOperation;

QComboBox* operationBox(bool allowNew) {
  auto* b = new QComboBox;
  if (allowNew) b->addItem(doc::toString(Op::NewBody), static_cast<int>(Op::NewBody));
  for (auto o : {Op::Join, Op::Cut, Op::Intersect}) b->addItem(doc::toString(o), static_cast<int>(o));
  return b;
}

} // namespace

// ---------------------------------------------------------------- helpers

void MainWindow::explain(const QString& title, const QString& msg) {
  statusBar()->showMessage(msg, 10000);
  if (!noPrompts()) QMessageBox::information(this, title, msg);
}

QStringList MainWindow::solidBodies() const {
  QStringList out;
  for (const doc::Feature* f : doc_.tipFeatures())
    if (!f->result.body.isNull() && !f->result.nurbs && !dynamic_cast<const doc::SketchFeature*>(f)) out << QString::fromStdString(f->id());
  return out;
}

QStringList MainWindow::sketchesWithProfiles() const {
  QStringList out;
  for (int i = 0; i < doc_.activeCount() && i < static_cast<int>(doc_.features().size()); ++i) {
    const auto* s = dynamic_cast<const doc::SketchFeature*>(doc_.features()[i].get());
    if (s && !s->result.body.isNull()) out << QString::fromStdString(s->id());
  }
  return out;
}

QStringList MainWindow::sketchesWithPaths() const {
  QStringList out;
  for (int i = 0; i < doc_.activeCount() && i < static_cast<int>(doc_.features().size()); ++i) {
    const auto* s = dynamic_cast<const doc::SketchFeature*>(doc_.features()[i].get());
    TopoDS_Wire w;
    if (s && s->status == doc::FeatureStatus::Ok && s->pathWire(w).empty()) out << QString::fromStdString(s->id());
  }
  return out;
}

QStringList MainWindow::constructionFeatures(bool planes) const {
  QStringList out;
  for (int i = 0; i < doc_.activeCount() && i < static_cast<int>(doc_.features().size()); ++i) {
    const doc::Feature* f = doc_.features()[i].get();
    if (f->status == doc::FeatureStatus::Ok && (planes ? f->result.plane.has_value() : f->result.axis.has_value()))
      out << QString::fromStdString(f->id());
  }
  return out;
}

QStringList MainWindow::repeatableSteps() const {
  QStringList out;
  for (int i = 0; i < doc_.activeCount() && i < static_cast<int>(doc_.features().size()); ++i) {
    const doc::Feature* f = doc_.features()[i].get();
    if (f->status != doc::FeatureStatus::Ok) continue;
    Op op = Op::NewBody;
    if (auto* x = dynamic_cast<const doc::ExtrudeFeature*>(f)) op = x->operation;
    else if (auto* r = dynamic_cast<const doc::RevolveFeature*>(f)) op = r->operation;
    else if (auto* s = dynamic_cast<const doc::SweepFeature*>(f)) op = s->operation;
    else if (auto* l = dynamic_cast<const doc::LoftFeature*>(f)) op = l->operation;
    else continue;
    if (op == Op::Join || op == Op::Cut) out << QString::fromStdString(f->id());
  }
  return out;
}

std::string MainWindow::addStep(std::unique_ptr<doc::Feature> f, const QString& label, const std::string& redirectFrom,
                                std::string* error) {
  const std::string id = f->id();
  insertFeature(std::move(f), label);
  if (!redirectFrom.empty()) doc_.redirectLaterSteps(id, redirectFrom);
  currentFeature_ = id;
  recomputeAndRefresh();
  if (error) *error = doc_.feature(id)->error;
  return id;
}

// Faces of one solid in the selection (in pick order).
std::string MainWindow::selectedFaces(const std::vector<SelectionRef>& sel, std::string& body, std::vector<std::string>& faces) const {
  body.clear();
  faces.clear();
  for (const auto& r : sel) {
    if (r.reference.empty()) continue;
    const doc::Feature* f = doc_.feature(r.featureId);
    auto sub = f ? f->result.body.resolve(r.reference) : std::nullopt;
    if (!sub || sub->ShapeType() != TopAbs_FACE) continue;
    if (!body.empty() && body != r.featureId) return "All faces must belong to the same body";
    body = r.featureId;
    faces.push_back(r.reference);
  }
  return {};
}

// ---------------------------------------------------------------- API (also used by tests)

std::string MainWindow::addShell(const std::vector<SelectionRef>& sel, const std::string& thickness, std::string* error) {
  std::string body;
  std::vector<std::string> faces;
  std::string err = selectedFaces(sel, body, faces);
  if (err.empty() && faces.empty()) err = "Select the faces to open (press 3, then click; Shift+click adds more)";
  if (!err.empty()) {
    if (error) *error = err;
    return {};
  }
  return addStep(std::make_unique<doc::ShellFeature>(doc_.nextId("Shell"), body, faces, thickness), "Shell", body, error);
}

std::string MainWindow::addDraft(const std::vector<SelectionRef>& sel, const std::string& angle, std::string* error) {
  std::string body;
  std::vector<std::string> faces;
  std::string err = selectedFaces(sel, body, faces);
  if (err.empty() && faces.size() < 2)
    err = "Select the faces to tilt, then last the flat face that stays fixed (press 3; Shift+click adds more)";
  if (!err.empty()) {
    if (error) *error = err;
    return {};
  }
  const std::string neutral = faces.back();
  faces.pop_back();
  return addStep(std::make_unique<doc::DraftFeature>(doc_.nextId("Draft"), body, faces, neutral, angle), "Draft", body, error);
}

std::string MainWindow::addSweep(const std::string& profile, const std::string& path, Op op, const std::string& target, std::string* error) {
  if (!dynamic_cast<doc::SketchFeature*>(doc_.feature(profile)) || !dynamic_cast<doc::SketchFeature*>(doc_.feature(path))) {
    if (error) *error = "Choose a profile sketch and a path sketch";
    return {};
  }
  return addStep(std::make_unique<doc::SweepFeature>(doc_.nextId("Sweep"), profile, path, op, target), "Sweep",
                 op == Op::NewBody ? std::string() : target, error);
}

std::string MainWindow::addLoft(const std::vector<std::string>& sections, bool ruled, Op op, const std::string& target, std::string* error) {
  return addStep(std::make_unique<doc::LoftFeature>(doc_.nextId("Loft"), sections, ruled, op, target), "Loft",
                 op == Op::NewBody ? std::string() : target, error);
}

std::string MainWindow::addCombine(const std::string& target, const std::string& tool, Op op, bool keepTool, std::string* error) {
  return addStep(std::make_unique<doc::CombineFeature>(doc_.nextId("Combine"), target, tool, op, keepTool), "Combine", target, error);
}

std::string MainWindow::addConstruction(std::unique_ptr<doc::Feature> f, std::string* error) {
  const QString label = QString::fromStdString(f->type());
  return addStep(std::move(f), label, {}, error);
}

std::string MainWindow::addPattern(std::unique_ptr<doc::PatternFeature> f, std::string* error) {
  const std::string body = f->inputId();
  return addStep(std::move(f), "Pattern", body, error);
}

std::string MainWindow::addMirror(std::unique_ptr<doc::MirrorFeature> f, std::string* error) {
  const std::string body = f->inputId();
  return addStep(std::move(f), "Mirror", body, error);
}

std::string MainWindow::startSketchOnPlane(const std::string& planeId, std::string* error) {
  const doc::Feature* p = doc_.feature(planeId);
  if (!p || !p->result.plane) {
    if (error) *error = "'" + planeId + "' is not a construction plane";
    return {};
  }
  if (inSketch()) finishSketch();
  const std::string id = doc_.nextId("Sketch");
  auto sk = std::make_unique<doc::SketchFeature>(id, kernel::SketchPlane::XY);
  sk->planeFeature = planeId;
  insertFeature(std::move(sk), "New sketch on plane");
  editSketch(id);
  return id;
}

// ---------------------------------------------------------------- dialogs

void MainWindow::shellDialog() {
  std::string body;
  std::vector<std::string> faces;
  std::string err = selectedFaces(selection_, body, faces);
  if (err.empty() && faces.empty()) err = "Select the faces to remove first: press 3, then click faces (Shift+click adds more).";
  if (!err.empty()) return explain("Shell", QString::fromStdString(err));
  undo_.record(doc_, "Shell");
  const std::string id = doc_.nextId("Shell");
  doc_.insertFeature(std::make_unique<doc::ShellFeature>(id, body, faces, "2 mm"));
  currentFeature_ = id;
  recomputeAndRefresh();
  if (runFeatureEditor(QString("Shell %1 (%2 open face(s))").arg(QString::fromStdString(body)).arg(faces.size()), id)) {
    doc_.redirectLaterSteps(id, body);
    recomputeAndRefresh();
  }
}

void MainWindow::draftDialog() {
  std::string body;
  std::vector<std::string> faces;
  std::string err = selectedFaces(selection_, body, faces);
  if (err.empty() && faces.size() < 2)
    err = "Select the faces to tilt and, as the last pick, the flat face that stays fixed (press 3; Shift+click adds more).";
  if (!err.empty()) return explain("Draft", QString::fromStdString(err));
  undo_.record(doc_, "Draft");
  const std::string id = doc_.nextId("Draft");
  const std::string neutral = faces.back();
  faces.pop_back();
  doc_.insertFeature(std::make_unique<doc::DraftFeature>(id, body, faces, neutral, "3 deg"));
  currentFeature_ = id;
  recomputeAndRefresh();
  auto* extra = new QLabel(QString("Fixed face: %1").arg(QString::fromStdString(neutral)));
  extra->setWordWrap(true);
  if (runFeatureEditor(QString("Draft %1 face(s)").arg(faces.size()), id, extra)) {
    doc_.redirectLaterSteps(id, body);
    recomputeAndRefresh();
  }
}

void MainWindow::sweepDialog() {
  const QStringList profiles = sketchesWithProfiles(), paths = sketchesWithPaths();
  if (profiles.isEmpty() || paths.isEmpty())
    return explain("Sweep", "A sweep needs two sketches: one with a closed profile, and one with an open chain of lines / arcs as "
                            "the path. Draw the profile where the path starts.");
  const QStringList bodies = solidBodies();
  QString profile = profiles.last(), path = paths.last();
  if (profile == path && profiles.size() > 1) profile = profiles[profiles.size() - 2];
  undo_.record(doc_, "Sweep");
  const std::string id = doc_.nextId("Sweep");
  doc_.insertFeature(std::make_unique<doc::SweepFeature>(id, profile.toStdString(), path.toStdString()));
  currentFeature_ = id;
  recomputeAndRefresh();
  auto* extra = new QWidget;
  auto* form = new QFormLayout(extra);
  form->setContentsMargins(0, 0, 0, 0);
  auto* profBox = new QComboBox;
  profBox->addItems(profiles);
  profBox->setCurrentText(profile);
  auto* pathBox = new QComboBox;
  pathBox->addItems(paths);
  pathBox->setCurrentText(path);
  auto* opBox = operationBox(true);
  auto* targetBox = new QComboBox;
  targetBox->addItems(bodies);
  targetBox->setCurrentIndex(static_cast<int>(bodies.size()) - 1);
  targetBox->setEnabled(false);
  opBox->setEnabled(!bodies.isEmpty());
  form->addRow("Profile", profBox);
  form->addRow("Path", pathBox);
  form->addRow("Operation", opBox);
  form->addRow("Body", targetBox);
  auto apply = [this, id, profBox, pathBox, opBox, targetBox] {
    auto* s = dynamic_cast<doc::SweepFeature*>(doc_.feature(id));
    if (!s) return;
    s->setInputId(profBox->currentText().toStdString());
    s->pathSketch = pathBox->currentText().toStdString();
    s->operation = static_cast<Op>(opBox->currentData().toInt());
    s->targetId = s->operation == Op::NewBody ? std::string() : targetBox->currentText().toStdString();
    targetBox->setEnabled(s->operation != Op::NewBody);
    recomputeAndRefresh();
  };
  for (QComboBox* b : {profBox, pathBox, opBox, targetBox}) connect(b, &QComboBox::currentIndexChanged, this, apply);
  if (runFeatureEditor("Sweep", id, extra))
    if (auto* s = dynamic_cast<doc::SweepFeature*>(doc_.feature(id)); s && s->operation != Op::NewBody) {
      doc_.redirectLaterSteps(id, s->targetId);
      recomputeAndRefresh();
    }
}

void MainWindow::loftDialog() {
  const QStringList sketches = sketchesWithProfiles();
  if (sketches.size() < 2)
    return explain("Loft", "A loft needs at least two sketches with one closed profile each, e.g. on planes at different heights "
                           "(New Sketch with an offset, or on a construction plane).");
  // Selected sketches (in history order), else the last two.
  std::vector<std::string> chosen;
  for (const auto& s : sketches)
    for (const auto& r : selection_)
      if (r.featureId == s.toStdString() && std::find(chosen.begin(), chosen.end(), r.featureId) == chosen.end()) chosen.push_back(r.featureId);
  if (chosen.size() < 2) chosen = {sketches[sketches.size() - 2].toStdString(), sketches.last().toStdString()};
  const QStringList bodies = solidBodies();
  undo_.record(doc_, "Loft");
  const std::string id = doc_.nextId("Loft");
  doc_.insertFeature(std::make_unique<doc::LoftFeature>(id, chosen));
  currentFeature_ = id;
  recomputeAndRefresh();
  auto* extra = new QWidget;
  auto* form = new QFormLayout(extra);
  form->setContentsMargins(0, 0, 0, 0);
  auto* list = new QListWidget;
  list->setToolTip("Tick the sketches to loft through; they are used in timeline order");
  for (const auto& s : sketches) {
    auto* it = new QListWidgetItem(s, list);
    it->setFlags(it->flags() | Qt::ItemIsUserCheckable);
    it->setCheckState(std::find(chosen.begin(), chosen.end(), s.toStdString()) != chosen.end() ? Qt::Checked : Qt::Unchecked);
  }
  list->setMaximumHeight(120);
  auto* ruled = new QCheckBox("Straight sides");
  auto* opBox = operationBox(true);
  auto* targetBox = new QComboBox;
  targetBox->addItems(bodies);
  targetBox->setCurrentIndex(static_cast<int>(bodies.size()) - 1);
  targetBox->setEnabled(false);
  opBox->setEnabled(!bodies.isEmpty());
  form->addRow("Sketches", list);
  form->addRow(ruled);
  form->addRow("Operation", opBox);
  form->addRow("Body", targetBox);
  auto apply = [this, id, list, ruled, opBox, targetBox] {
    auto* l = dynamic_cast<doc::LoftFeature*>(doc_.feature(id));
    if (!l) return;
    l->sections.clear();
    for (int i = 0; i < list->count(); ++i)
      if (list->item(i)->checkState() == Qt::Checked) l->sections.push_back(list->item(i)->text().toStdString());
    if (!l->sections.empty()) l->setInputId(l->sections.front());
    l->ruled = ruled->isChecked();
    l->operation = static_cast<Op>(opBox->currentData().toInt());
    l->targetId = l->operation == Op::NewBody ? std::string() : targetBox->currentText().toStdString();
    targetBox->setEnabled(l->operation != Op::NewBody);
    recomputeAndRefresh();
  };
  connect(list, &QListWidget::itemChanged, this, apply);
  connect(ruled, &QCheckBox::toggled, this, apply);
  connect(opBox, &QComboBox::currentIndexChanged, this, apply);
  connect(targetBox, &QComboBox::currentIndexChanged, this, apply);
  if (runFeatureEditor("Loft", id, extra))
    if (auto* l = dynamic_cast<doc::LoftFeature*>(doc_.feature(id)); l && l->operation != Op::NewBody) {
      doc_.redirectLaterSteps(id, l->targetId);
      recomputeAndRefresh();
    }
}

void MainWindow::combineDialog() {
  const QStringList bodies = solidBodies();
  if (bodies.size() < 2) return explain("Combine", "Combine needs two bodies that are shown in the model.");
  // Selected bodies first: the first pick is the target, the second the tool.
  QStringList picked;
  for (const auto& r : selection_)
    if (bodies.contains(QString::fromStdString(r.featureId)) && !picked.contains(QString::fromStdString(r.featureId)))
      picked << QString::fromStdString(r.featureId);
  const QString target = picked.size() >= 1 ? picked[0] : bodies[bodies.size() - 2];
  QString tool = picked.size() >= 2 ? picked[1] : bodies.last();
  if (tool == target) tool = bodies.last() == target ? bodies.first() : bodies.last();
  undo_.record(doc_, "Combine");
  const std::string id = doc_.nextId("Combine");
  doc_.insertFeature(std::make_unique<doc::CombineFeature>(id, target.toStdString(), tool.toStdString(), Op::Join));
  currentFeature_ = id;
  recomputeAndRefresh();
  auto* extra = new QWidget;
  auto* form = new QFormLayout(extra);
  form->setContentsMargins(0, 0, 0, 0);
  auto* targetBox = new QComboBox;
  targetBox->addItems(bodies);
  targetBox->setCurrentText(target);
  auto* toolBox = new QComboBox;
  toolBox->addItems(bodies);
  toolBox->setCurrentText(tool);
  auto* opBox = operationBox(false);
  auto* keep = new QCheckBox("Keep the tool body");
  form->addRow("Body", targetBox);
  form->addRow("Tool body", toolBox);
  form->addRow("Operation", opBox);
  form->addRow(keep);
  auto apply = [this, id, targetBox, toolBox, opBox, keep] {
    auto* c = dynamic_cast<doc::CombineFeature*>(doc_.feature(id));
    if (!c) return;
    c->setInputId(targetBox->currentText().toStdString());
    c->toolId = toolBox->currentText().toStdString();
    c->operation = static_cast<Op>(opBox->currentData().toInt());
    c->keepTool = keep->isChecked();
    recomputeAndRefresh();
  };
  for (QComboBox* b : {targetBox, toolBox, opBox}) connect(b, &QComboBox::currentIndexChanged, this, apply);
  connect(keep, &QCheckBox::toggled, this, apply);
  if (runFeatureEditor("Combine", id, extra)) {
    doc_.redirectLaterSteps(id, doc_.feature(id)->inputId());
    recomputeAndRefresh();
  }
}

void MainWindow::constructionPlaneDialog() {
  std::string body, face, why;
  const bool onFace = selectedPlanarFace(body, face, &why);
  undo_.record(doc_, "Construction plane");
  const std::string id = doc_.nextId("Plane");
  if (onFace) doc_.insertFeature(doc::ConstructionPlaneFeature::onFace(id, body, face, "10 mm"));
  else doc_.insertFeature(std::make_unique<doc::ConstructionPlaneFeature>(id, kernel::SketchPlane::XY, "10 mm"));
  currentFeature_ = id;
  recomputeAndRefresh();
  QWidget* extra = nullptr;
  if (onFace) {
    extra = new QLabel(QString("On face %1 of %2. Offset moves it along the face normal.")
                         .arg(QString::fromStdString(face), QString::fromStdString(body)));
    static_cast<QLabel*>(extra)->setWordWrap(true);
    // Tilt applies to standard planes only.
    if (auto* f = doc_.feature(id)) {
      auto& ps = f->params();
      ps.erase(std::remove_if(ps.begin(), ps.end(), [](const doc::FeatureParam& p) { return p.key == "Angle"; }), ps.end());
    }
  } else {
    extra = new QWidget;
    auto* form = new QFormLayout(extra);
    form->setContentsMargins(0, 0, 0, 0);
    auto* planeBox = new QComboBox;
    planeBox->addItem("XY plane (top)", "XY");
    planeBox->addItem("XZ plane (front)", "XZ");
    planeBox->addItem("YZ plane (right)", "YZ");
    auto* tiltBox = new QComboBox;
    tiltBox->addItem("about its horizontal axis (U)", "U");
    tiltBox->addItem("about its vertical axis (V)", "V");
    form->addRow("Base plane", planeBox);
    form->addRow("Tilt", tiltBox);
    auto apply = [this, id, planeBox, tiltBox] {
      auto* p = dynamic_cast<doc::ConstructionPlaneFeature*>(doc_.feature(id));
      if (!p) return;
      kernel::sketchPlaneFromString(planeBox->currentData().toString().toStdString(), p->plane);
      p->tiltAxis = tiltBox->currentData().toString() == "V" ? 'V' : 'U';
      recomputeAndRefresh();
    };
    connect(planeBox, &QComboBox::currentIndexChanged, this, apply);
    connect(tiltBox, &QComboBox::currentIndexChanged, this, apply);
  }
  runFeatureEditor("Construction Plane", id, extra);
}

void MainWindow::constructionAxisDialog() {
  // A selected straight / round edge or a cylindrical face gives the axis.
  std::string body, ref;
  for (const auto& r : selection_) {
    const doc::Feature* f = doc_.feature(r.featureId);
    if (!f || r.reference.empty() || f->result.body.isNull()) continue;
    gp_Ax1 ax;
    if (kernel::axisOfRef(f->result.body, r.reference, ax).empty()) {
      body = r.featureId;
      ref = r.reference;
      break;
    }
  }
  undo_.record(doc_, "Construction axis");
  const std::string id = doc_.nextId("Axis");
  if (!body.empty()) doc_.insertFeature(std::make_unique<doc::ConstructionAxisFeature>(id, body, ref));
  else doc_.insertFeature(std::make_unique<doc::ConstructionAxisFeature>(id, 'Z'));
  currentFeature_ = id;
  recomputeAndRefresh();
  QWidget* extra = nullptr;
  if (!body.empty()) {
    auto* l = new QLabel(QString("Through %1 of %2").arg(QString::fromStdString(ref), QString::fromStdString(body)));
    l->setWordWrap(true);
    extra = l;
  } else {
    extra = new QWidget;
    auto* form = new QFormLayout(extra);
    form->setContentsMargins(0, 0, 0, 0);
    auto* axisBox = new QComboBox;
    for (const char* a : {"X", "Y", "Z"}) axisBox->addItem(QString("%1 axis").arg(a), QString(a));
    axisBox->setCurrentIndex(2);
    form->addRow("Axis", axisBox);
    auto* hint = new QLabel("Tip: select a straight edge, a round edge or a cylindrical face first to put the axis there.");
    hint->setObjectName("hint");
    hint->setWordWrap(true);
    form->addRow(hint);
    connect(axisBox, &QComboBox::currentIndexChanged, this, [this, id, axisBox] {
      if (auto* a = dynamic_cast<doc::ConstructionAxisFeature*>(doc_.feature(id))) {
        a->standard = axisBox->currentData().toString().toStdString()[0];
        recomputeAndRefresh();
      }
    });
  }
  runFeatureEditor("Construction Axis", id, extra);
}

void MainWindow::patternDialog(bool circular) {
  const QStringList bodies = solidBodies();
  if (bodies.isEmpty()) return explain(circular ? "Circular Pattern" : "Linear Pattern", "There is no body to pattern yet.");
  QString body = bodies.last();
  for (const auto& r : selection_)
    if (bodies.contains(QString::fromStdString(r.featureId))) body = QString::fromStdString(r.featureId);
  const QStringList steps = repeatableSteps(), axes = constructionFeatures(false);
  undo_.record(doc_, "Pattern");
  const std::string id = doc_.nextId("Pattern");
  const auto kind = circular ? doc::PatternFeature::Kind::Circular : doc::PatternFeature::Kind::Linear;
  doc_.insertFeature(std::make_unique<doc::PatternFeature>(id, kind, body.toStdString(), circular ? "Z" : "X", circular ? "6" : "3",
                                                           circular ? "360 deg" : "20 mm"));
  currentFeature_ = id;
  recomputeAndRefresh();
  auto* extra = new QWidget;
  auto* form = new QFormLayout(extra);
  form->setContentsMargins(0, 0, 0, 0);
  auto* whatBox = new QComboBox;
  whatBox->addItem("The whole body", QString());
  for (const auto& s : steps) whatBox->addItem("Step " + s, s);
  auto* bodyBox = new QComboBox;
  bodyBox->addItems(bodies);
  bodyBox->setCurrentText(body);
  auto* axisBox = new QComboBox;
  for (const char* a : {"X", "Y", "Z"}) axisBox->addItem(QString("%1 axis").arg(a), QString(a));
  for (const auto& a : axes) axisBox->addItem(a, a);
  axisBox->setCurrentIndex(circular ? 2 : 0);
  form->addRow("Repeat", whatBox);
  form->addRow("Body", bodyBox);
  form->addRow(circular ? "Around" : "Along", axisBox);
  auto apply = [this, id, whatBox, bodyBox, axisBox] {
    auto* p = dynamic_cast<doc::PatternFeature*>(doc_.feature(id));
    if (!p) return;
    p->sourceFeature = whatBox->currentData().toString().toStdString();
    p->setInputId(bodyBox->currentText().toStdString());
    p->axis = axisBox->currentData().toString().toStdString();
    recomputeAndRefresh();
  };
  for (QComboBox* b : {whatBox, bodyBox, axisBox}) connect(b, &QComboBox::currentIndexChanged, this, apply);
  if (runFeatureEditor(circular ? "Circular Pattern" : "Linear Pattern", id, extra)) {
    doc_.redirectLaterSteps(id, doc_.feature(id)->inputId());
    recomputeAndRefresh();
  }
}

void MainWindow::mirrorDialog() {
  const QStringList bodies = solidBodies();
  if (bodies.isEmpty()) return explain("Mirror", "There is no body to mirror yet.");
  QString body = bodies.last();
  for (const auto& r : selection_)
    if (bodies.contains(QString::fromStdString(r.featureId))) body = QString::fromStdString(r.featureId);
  std::string faceBody, face;
  const bool hasFace = selectedPlanarFace(faceBody, face) && faceBody == body.toStdString();
  const QStringList steps = repeatableSteps(), planes = constructionFeatures(true);
  QString plane = hasFace ? QString::fromStdString("Face:" + face) : QString("YZ");
  for (const auto& r : selection_)
    if (planes.contains(QString::fromStdString(r.featureId))) plane = QString::fromStdString(r.featureId);
  undo_.record(doc_, "Mirror");
  const std::string id = doc_.nextId("Mirror");
  doc_.insertFeature(std::make_unique<doc::MirrorFeature>(id, body.toStdString(), plane.toStdString()));
  currentFeature_ = id;
  recomputeAndRefresh();
  auto* extra = new QWidget;
  auto* form = new QFormLayout(extra);
  form->setContentsMargins(0, 0, 0, 0);
  auto* whatBox = new QComboBox;
  whatBox->addItem("The whole body", QString());
  for (const auto& s : steps) whatBox->addItem("Step " + s, s);
  auto* bodyBox = new QComboBox;
  bodyBox->addItems(bodies);
  bodyBox->setCurrentText(body);
  auto* planeBox = new QComboBox;
  planeBox->addItem("XY plane", "XY");
  planeBox->addItem("XZ plane", "XZ");
  planeBox->addItem("YZ plane", "YZ");
  for (const auto& p : planes) planeBox->addItem(p, p);
  if (hasFace) planeBox->addItem("Selected face " + QString::fromStdString(face), QString::fromStdString("Face:" + face));
  planeBox->setCurrentIndex(std::max(0, planeBox->findData(plane)));
  form->addRow("Mirror", whatBox);
  form->addRow("Body", bodyBox);
  form->addRow("About", planeBox);
  auto apply = [this, id, whatBox, bodyBox, planeBox] {
    auto* m = dynamic_cast<doc::MirrorFeature*>(doc_.feature(id));
    if (!m) return;
    m->sourceFeature = whatBox->currentData().toString().toStdString();
    m->setInputId(bodyBox->currentText().toStdString());
    m->plane = planeBox->currentData().toString().toStdString();
    recomputeAndRefresh();
  };
  for (QComboBox* b : {whatBox, bodyBox, planeBox}) connect(b, &QComboBox::currentIndexChanged, this, apply);
  if (runFeatureEditor("Mirror", id, extra)) {
    doc_.redirectLaterSteps(id, doc_.feature(id)->inputId());
    recomputeAndRefresh();
  }
}

void MainWindow::registerModelCommands() {
  auto& c = *commands_;
  auto add = [&](const char* id, const char* text, const char* desc, const char* category, const char* key, const char* icon,
                 std::function<void()> run) {
    CommandDef d{id, text, desc, category, QKeySequence(QString(key)), icon, false, std::move(run)};
    d.enabled = [this] { return !inSketch(); };
    c.add(std::move(d));
  };
  add("create.sweep", "Sweep…", "Move a sketch profile along a path drawn with lines and arcs in another sketch", "Create", "", "feature-sweep",
      [this] { sweepDialog(); });
  add("create.loft", "Loft…", "Make a solid that passes through profiles of two or more sketches", "Create", "", "feature-loft",
      [this] { loftDialog(); });
  add("create.shell", "Shell…", "Hollow out a body; the selected faces are removed (select faces with 3 first)", "Create", "", "feature-shell",
      [this] { shellDialog(); });
  add("create.draft", "Draft…", "Tilt the selected faces; the last selected flat face stays fixed (for moulded parts)", "Create", "",
      "feature-draft", [this] { draftDialog(); });
  add("create.combine", "Combine…", "Join, cut or intersect two bodies", "Create", "", "feature-union", [this] { combineDialog(); });
  add("create.patternLinear", "Linear Pattern…", "Repeat a body or a step in a row along an axis", "Create", "", "feature-pattern-linear",
      [this] { patternDialog(false); });
  add("create.patternCircular", "Circular Pattern…", "Repeat a body or a step around an axis", "Create", "", "feature-pattern-circular",
      [this] { patternDialog(true); });
  add("create.mirror", "Mirror…", "Mirror a body or a step about a plane", "Create", "", "feature-mirror", [this] { mirrorDialog(); });
  add("construct.plane", "Construction Plane…",
      "Add a reference plane: offset or tilted from a standard plane, or offset from a selected flat face", "Construct", "",
      "construct-plane", [this] { constructionPlaneDialog(); });
  add("construct.axis", "Construction Axis…", "Add a reference axis: X / Y / Z, or through a selected edge or cylindrical face",
      "Construct", "", "construct-axis", [this] { constructionAxisDialog(); });
}

} // namespace hcad::app
