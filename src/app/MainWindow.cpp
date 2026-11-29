#include "app/MainWindow.h"
#include "app/AppPaths.h"
#include "app/CommandPalette.h"
#include "app/Icons.h"
#include "app/Logging.h"
#include "app/PreferencesDialog.h"
#include "app/SketchMode.h"
#include "app/SketchEditor.h"
#include "app/DragHandle.h"
#include "app/TimelineWidget.h"
#include "app/UpdateDialog.h"
#include "app/Version.h"
#include "app/WelcomeDialog.h"
#include "document/Features.h"
#include "kernel/ShapeInfo.h"

#include <Standard_Version.hxx>

#include <QAction>
#include <QActionGroup>
#include <QApplication>
#include <QCheckBox>
#include <QCloseEvent>
#include <QComboBox>
#include <QRegularExpression>
#include <QDesktopServices>
#include <QDialogButtonBox>
#include <QDockWidget>
#include <QFileDialog>
#include <QFileInfo>
#include <QFormLayout>
#include <QGroupBox>
#include <QHeaderView>
#include <QInputDialog>
#include <QLabel>
#include <QLineEdit>
#include <QLockFile>
#include <QListWidget>
#include <QMenu>
#include <QMenuBar>
#include <QMessageBox>
#include <QPainter>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QDir>
#include <QScrollArea>
#include <QSettings>
#include <QStatusBar>
#include <QTabWidget>
#include <QTableWidget>
#include <QTimer>
#include <QToolBar>
#include <QToolButton>
#include <QUrl>
#include <QUuid>
#include <QTreeWidget>
#include <QVBoxLayout>

namespace hcad::app {

// Bumped when toolbars change, so an older saved layout is not restored.
constexpr int kUiStateVersion = 5;

namespace {
QIcon statusDot(const QColor& c) {
  QPixmap pm(12, 12);
  pm.fill(Qt::transparent);
  QPainter p(&pm);
  p.setRenderHint(QPainter::Antialiasing);
  p.setBrush(c);
  p.setPen(Qt::NoPen);
  p.drawEllipse(2, 2, 8, 8);
  return QIcon(pm);
}

QColor statusColor(doc::FeatureStatus s) {
  switch (s) {
  case doc::FeatureStatus::Ok: return QColor(110, 190, 120);
  case doc::FeatureStatus::Error: return QColor(230, 100, 90);
  case doc::FeatureStatus::Suppressed: return QColor(130, 134, 140);
  case doc::FeatureStatus::RolledBack: return QColor(80, 84, 90);
  default: return QColor(200, 180, 90);
  }
}

// "Edge(Box1.Front|Box1.Top)" -> "Box1"; "Chamfer1.Edge(...)" -> "Chamfer1".
std::string owningFeature(const std::string& ref) {
  std::string s = ref;
  for (const char* k : {"Edge(", "Vertex("}) if (s.rfind(k, 0) == 0) s = s.substr(std::string(k).size());
  return s.substr(0, s.find('.'));
}
} // namespace

MainWindow::MainWindow(const Preferences& prefs) : prefs_(prefs) {
  setWindowIcon(Icons::get("app"));
  resize(1440, 900);
  unit_ = prefs_.units;
  commands_ = new CommandRegistry(this);
  updates_ = UpdateService::create(this);
  buildUi();
  registerCommands();
  buildMenus();
  buildToolbars();
  palette_ = new CommandPalette(commands_, this);
  applyPreferences(prefs_);

  connect(view_, &OcctViewWidget::viewReady, this, [this] {
    recomputeAndRefresh();
    commands_->refreshStates();
    QTimer::singleShot(0, view_, &OcctViewWidget::fitAll);
  });
  connect(view_, &OcctViewWidget::selectionChanged, this, &MainWindow::onViewportSelection);
  connect(view_, &OcctViewWidget::cursorModel, this, [this](double x, double y, double z) {
    coordLabel_->setText(QString("X %1  Y %2  Z %3").arg(fmtLength(x), fmtLength(y), fmtLength(z)));
  });
  connect(updates_.get(), &UpdateService::stateChanged, this, &MainWindow::syncUpdateIndicator);

  QSettings s;
  restoreGeometry(s.value("ui/geometry").toByteArray());
  restoreState(s.value("ui/state").toByteArray(), kUiStateVersion);
  connect(qApp, &QApplication::aboutToQuit, this, [this] {
    QSettings st;
    st.setValue("ui/geometry", saveGeometry());
    st.setValue("ui/state", saveState(kUiStateVersion));
  });

  if (UpdateService::velopackEnabled()) {
    updates_->configure(prefs_.updateFeed.isEmpty() ? QString(HCAD_DEFAULT_UPDATE_FEED) : prefs_.updateFeed, prefs_.updateChannel);
    if (prefs_.checkUpdatesOnStartup && updates_->state() == UpdateService::State::Idle)
      QTimer::singleShot(4000, updates_.get(), &UpdateService::check);
  }
  syncUpdateIndicator();

  // Autosave: this session's recovery file is locked while the app runs, so
  // a later start can tell a crashed session's file from a running one.
  sessionId_ = QUuid::createUuid().toString(QUuid::WithoutBraces);
  QDir().mkpath(AppPaths::recoveryDir());
  sessionLock_ = std::make_unique<QLockFile>(AppPaths::recoveryDir() + "/" + sessionId_ + ".lock");
  sessionLock_->setStaleLockTime(0);
  sessionLock_->tryLock(0);
  autosaveTimer_ = new QTimer(this);
  autosaveTimer_->setInterval(60 * 1000);
  connect(autosaveTimer_, &QTimer::timeout, this, &MainWindow::autosaveNow);
  autosaveTimer_->start();
  markSaved();
  qInfo().noquote() << "Main window ready; data dir" << AppPaths::dataDir();
}

MainWindow::~MainWindow() {
  // Docks are hidden while the window is torn down; their visibility signal
  // must not reach commands whose state lambdas read the (destroyed) document.
  for (auto* d : {browserDock_, propsDock_, timelineDock_, measureDock_, sectionDock_})
    if (d) disconnect(d, nullptr, commands_, nullptr);
  if (measureDock_) disconnect(measureDock_, nullptr, this, nullptr);
  if (sectionDock_) disconnect(sectionDock_, nullptr, this, nullptr);
  destroyCalibrationTool();
  if (sketch_) view_->setTool(nullptr);
}

void MainWindow::applyPreferences(const Preferences& p) {
  prefs_ = p;
  if (navHint_) navHint_->setText(OcctViewWidget::navigationHint() + " · F3 commands");
  setUnits(p.units);
}

void MainWindow::setUnits(LengthUnit u) {
  unit_ = u;
  unitLabel_->setText(u == LengthUnit::Inch ? "in" : "mm");
  refreshParameterTable();
  refreshProperties();
  commands_->refreshStates();
}

void MainWindow::newEmptyProject(bool confirm) {
  if (confirm && !maybeSave()) return;
  if (inSketch()) finishSketch();
  doc_ = doc::Document{};
  resetProjectState();
  recomputeAndRefresh();
  statusBar()->showMessage("Empty project. Press S to start a sketch, Ctrl+E opens the example project, Ctrl+I imports a mesh reference.", 8000);
  qInfo() << "New empty project";
}

void MainWindow::openExampleProject() {
  if (!maybeSave()) return;
  if (inSketch()) finishSketch();
  doc_ = doc::Document{};
  doc::buildDemoDocument(doc_);
  resetProjectState();
  recomputeAndRefresh();
  view_->fitAll();
  statusBar()->showMessage("Example project opened. Try editing Width in the Parameters table.", 8000);
  qInfo() << "Opened example project";
}

void MainWindow::maybeShowWelcome() {
  if (checkRecovery()) return;
  if (prefs_.showWelcome || !prefs_.welcomeCompleted) showWelcome();
  else openExampleProject();
}

void MainWindow::showWelcome() {
  WelcomeDialog dlg(prefs_, this);
  if (dlg.exec() != QDialog::Accepted) {
    if (doc_.features().empty()) openExampleProject();
    return;
  }
  Preferences p = dlg.result(prefs_);
  p.save();
  applyPreferences(p);
  if (dlg.start() == WelcomeDialog::Start::Example) openExampleProject();
  else newEmptyProject(false);
}

QString MainWindow::fmtLength(double mm) const {
  return QString::fromStdString(formatLength(mm, unit_, unit_ == LengthUnit::Inch ? 4 : 2));
}

void MainWindow::buildUi() {
  view_ = new OcctViewWidget(this);
  setCentralWidget(view_);
  scene_ = std::make_unique<SceneSync>(view_);

  // ---- Left dock: project browser + feature history
  auto* leftTabs = new QTabWidget;
  project_ = new QTreeWidget;
  project_->setHeaderHidden(true);
  leftTabs->addTab(project_, "Project");
  history_ = new QListWidget;
  history_->setContextMenuPolicy(Qt::CustomContextMenu);
  leftTabs->addTab(history_, "History");
  browserDock_ = new QDockWidget("Browser", this);
  browserDock_->setObjectName("browserDock");
  browserDock_->setWidget(leftTabs);
  addDockWidget(Qt::LeftDockWidgetArea, browserDock_);
  leftTabs->setCurrentIndex(1);

  connect(history_, &QListWidget::currentRowChanged, this, [this](int row) {
    if (updating_ || row < 0 || row >= static_cast<int>(doc_.features().size())) return;
    showFeature(doc_.features()[static_cast<size_t>(row)]->id());
  });
  connect(history_, &QListWidget::customContextMenuRequested, this, [this](const QPoint& pos) {
    int row = history_->indexAt(pos).row();
    if (row < 0) return;
    QMenu menu;
    showFeatureMenu(doc_.features()[static_cast<size_t>(row)]->id(), history_->viewport()->mapToGlobal(pos));
  });
  connect(project_, &QTreeWidget::itemClicked, this, [this](QTreeWidgetItem* item) {
    const QString id = item->data(0, Qt::UserRole).toString();
    const QString kind = item->data(0, Qt::UserRole + 1).toString();
    if (kind == "mesh") showMesh(id.toStdString());
    else if (kind == "image") showImage(id.toStdString());
    else if (!id.isEmpty()) showFeature(id.toStdString());
  });

  // ---- Right dock: context-sensitive properties
  auto* props = new QWidget;
  auto* pv = new QVBoxLayout(props);
  pv->setContentsMargins(6, 6, 6, 6);

  selectionBox_ = new QGroupBox("Selection");
  auto* sl = new QVBoxLayout(selectionBox_);
  selectionInfo_ = new QLabel;
  selectionInfo_->setWordWrap(true);
  selectionInfo_->setTextInteractionFlags(Qt::TextSelectableByMouse);
  sl->addWidget(selectionInfo_);
  pv->addWidget(selectionBox_);

  featureBox_ = new QGroupBox("Feature");
  featureForm_ = new QFormLayout(featureBox_);
  pv->addWidget(featureBox_);

  meshBox_ = new QGroupBox("Mesh reference (not CAD geometry)");
  auto* ml = new QVBoxLayout(meshBox_);
  meshInfo_ = new QPlainTextEdit;
  meshInfo_->setReadOnly(true);
  meshInfo_->setMinimumHeight(220);
  ml->addWidget(meshInfo_);
  pv->addWidget(meshBox_);
  meshBox_->hide();
  buildImageBox(pv);

  auto* paramBox = new QGroupBox("Parameters");
  auto* pl = new QVBoxLayout(paramBox);
  paramTable_ = new QTableWidget(0, 5);
  paramTable_->setObjectName("parameterTable");
  paramTable_->setHorizontalHeaderLabels({"Name", "Expression", "Value", "Comment", "Used by"});
  paramTable_->horizontalHeader()->setSectionResizeMode(QHeaderView::Stretch);
  paramTable_->verticalHeader()->hide();
  paramTable_->setMinimumHeight(170);
  pl->addWidget(paramTable_);
  {
    auto* row = new QHBoxLayout;
    auto* addBtn = new QPushButton(Icons::get("file-new"), "Add");
    addBtn->setToolTip("Add a named parameter");
    auto* delBtn = new QPushButton(Icons::get("edit-delete"), "Delete");
    delBtn->setToolTip("Delete the selected parameter (only when nothing uses it)");
    connect(addBtn, &QPushButton::clicked, this, [this] { addParameterRow(); });
    connect(delBtn, &QPushButton::clicked, this, [this] { removeSelectedParameter(); });
    row->addWidget(addBtn);
    row->addWidget(delBtn);
    row->addStretch();
    pl->addLayout(row);
  }
  auto* hint = new QLabel("Edit a name (expressions that use it follow), an expression, e.g. <i>Width * 0.5</i> or <i>2 in</i>, "
                          "or a comment, then press Enter.");
  hint->setObjectName("hint");
  hint->setWordWrap(true);
  pl->addWidget(hint);
  pv->addWidget(paramBox);
  pv->addStretch();
  connect(paramTable_, &QTableWidget::cellChanged, this, &MainWindow::onParameterCellChanged);

  auto* scroll = new QScrollArea;
  scroll->setWidget(props);
  scroll->setWidgetResizable(true);
  propsDock_ = new QDockWidget("Properties", this);
  propsDock_->setObjectName("propertiesDock");
  propsDock_->setWidget(scroll);
  propsDock_->setMinimumWidth(340);
  addDockWidget(Qt::RightDockWidgetArea, propsDock_);

  // ---- Bottom dock: timeline
  timeline_ = new TimelineWidget;
  auto* tlScroll = new QScrollArea;
  tlScroll->setWidget(timeline_);
  tlScroll->setWidgetResizable(true);
  tlScroll->setVerticalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
  tlScroll->setFrameShape(QFrame::NoFrame);
  tlScroll->setFixedHeight(timeline_->minimumSizeHint().height() + 14);
  timelineDock_ = new QDockWidget("Timeline", this);
  timelineDock_->setObjectName("timelineDock");
  timelineDock_->setWidget(tlScroll);
  timelineDock_->setFeatures(QDockWidget::DockWidgetClosable | QDockWidget::DockWidgetMovable);
  addDockWidget(Qt::BottomDockWidgetArea, timelineDock_);
  buildInspectDocks();
  connect(timeline_, &TimelineWidget::stepClicked, this, [this](const QString& id) { showFeature(id.toStdString()); });
  connect(timeline_, &TimelineWidget::stepDoubleClicked, this, [this](const QString& id) {
    const std::string fid = id.toStdString();
    if (dynamic_cast<doc::SketchFeature*>(doc_.feature(fid))) editSketch(fid);
    else showFeature(fid);
  });
  connect(timeline_, &TimelineWidget::stepMenuRequested, this,
          [this](const QString& id, const QPoint& pos) { showFeatureMenu(id.toStdString(), pos); });
  connect(timeline_, &TimelineWidget::markerMoved, this, [this](int n) { setMarker(n); });

  // ---- Sketch mode
  sketch_ = new SketchMode(view_);
  handle_ = new DragHandle(view_);
  connect(handle_, &DragHandle::dragged, this, [this](double v) {
    doc::Feature* f = doc_.feature(handleFeature_);
    if (!f || !f->param(handleKey_)) return;
    const QString text = QString("%1 mm").arg(QString::number(v, 'f', 2).remove(QRegularExpression("\\.?0+$")));
    f->param(handleKey_)->expression = text.toStdString();
    if (handleSync_) handleSync_(text);
    recomputeAndRefresh();
  });
  connect(handle_, &DragHandle::released, this, [this](double) { refreshHandle(); });
  connect(sketch_, &SketchMode::statusText, this, [this](const QString& t) { statusBar()->showMessage(t); });
  connect(sketch_, &SketchMode::cursorMoved, this, [this](double u, double v) {
    coordLabel_->setText(QString("Sketch  U %1  V %2").arg(fmtLength(u), fmtLength(v)));
  });
  connect(sketch_, &SketchMode::finishRequested, this, &MainWindow::finishSketch);
  sketchEdit_ = new SketchEditor(view_, sketch_);
  sketchEdit_->setSketchSource([this] { return dynamic_cast<doc::SketchFeature*>(doc_.feature(sketchId_)); });
  sketchEdit_->setFormatter([this](double v) { return fmtLength(v); });
  connect(sketchEdit_, &SketchEditor::aboutToChange, this, [this](const QString& what) { beginChange(what); });
  connect(sketchEdit_, &SketchEditor::changed, this, [this] { recomputeAndRefresh(); });
  connect(sketchEdit_, &SketchEditor::changeCancelled, this, [this] {
    undo_.dropLast();
    updateTitle();
    commands_->refreshStates();
  });
  connect(sketchEdit_, &SketchEditor::statusText, this, [this](const QString& t) { statusBar()->showMessage(t, 8000); });
  connect(sketch_, &SketchMode::toolChanged, this, [this](SketchMode::Tool t) {
    sketchEdit_->setEnabled(inSketch() && t == SketchMode::Tool::None);
    commands_->refreshStates();
  });
  connect(sketch_, &SketchMode::emptyClick, this, [this] { sketchEdit_->select({}); });
  sketch_->setSelectKeys([this](int k) { return sketchEdit_->key(k); });
  setupSketchDrawing();
  // Double-click on a sketch in the model opens it for editing.
  connect(view_, &OcctViewWidget::doubleClicked, this, [this](const QPoint&) {
    if (inSketch()) return;
    for (const auto& r : selection_)
      if (dynamic_cast<doc::SketchFeature*>(doc_.feature(r.featureId))) {
        const std::string id = r.featureId;
        QMetaObject::invokeMethod(this, [this, id] { editSketch(id); }, Qt::QueuedConnection);
        return;
      }
  });
  auto num = [](double v) { return QString::number(v, 'g', 12).toStdString() + " mm"; };
  connect(sketch_, &SketchMode::rectangleDrawn, this, [this, num](double x, double y, double w, double h) {
    auto* s = dynamic_cast<doc::SketchFeature*>(doc_.feature(sketchId_));
    if (!s) return;
    beginChange("Draw rectangle");
    s->addRectangle(num(x), num(y), num(w), num(h));
    recomputeAndRefresh();
  });
  connect(sketch_, &SketchMode::circleDrawn, this, [this, num](double x, double y, double d) {
    auto* s = dynamic_cast<doc::SketchFeature*>(doc_.feature(sketchId_));
    if (!s) return;
    beginChange("Draw circle");
    s->addCircle(num(x), num(y), num(d));
    recomputeAndRefresh();
  });
  connect(sketch_, &SketchMode::polygonDrawn, this, [this, num](const std::vector<gp_Pnt2d>& pts) {
    auto* s = dynamic_cast<doc::SketchFeature*>(doc_.feature(sketchId_));
    if (!s) return;
    beginChange("Draw polygon");
    std::vector<std::pair<std::string, std::string>> c;
    for (const auto& p : pts) c.emplace_back(num(p.X()), num(p.Y()));
    s->addPolygon(c);
    recomputeAndRefresh();
  });

  // ---- Status bar
  modeLabel_ = new QLabel;
  selLabel_ = new QLabel("Nothing selected");
  coordLabel_ = new QLabel;
  unitLabel_ = new QLabel("mm");
  recomputeLabel_ = new QLabel;
  navHint_ = new QLabel;
  navHint_->setObjectName("hint");
  updateBadge_ = new QToolButton;
  updateBadge_->setIcon(Icons::get("help-updates"));
  updateBadge_->setAutoRaise(true);
  updateBadge_->setToolButtonStyle(Qt::ToolButtonTextBesideIcon);
  updateBadge_->hide();
  connect(updateBadge_, &QToolButton::clicked, this, &MainWindow::showUpdateDialog);
  statusBar()->addWidget(modeLabel_);
  statusBar()->addWidget(selLabel_, 1);
  statusBar()->addPermanentWidget(updateBadge_);
  statusBar()->addPermanentWidget(navHint_);
  statusBar()->addPermanentWidget(coordLabel_);
  statusBar()->addPermanentWidget(unitLabel_);
  statusBar()->addPermanentWidget(recomputeLabel_);
  modeLabel_->setText("Mode: Object");
}

void MainWindow::registerCommands() {
  auto& c = *commands_;
  // ---- File
  c.add({"file.new", "New Empty Project", "Close the current project and start with an empty one", "File",
         QKeySequence::New, "file-new", false, [this] { newEmptyProject(); }});
  c.add({"file.open", "Open…", "Open a HybridCAD project (.hcad)", "File", QKeySequence::Open, "file-open", false, [this] { openDialog(); }});
  c.add({"file.save", "Save", "Save the project; asks for a file name the first time", "File", QKeySequence::Save, "file-save", false,
         [this] { save(); }});
  c.add({"file.saveAs", "Save As…", "Save the project under a new file name", "File", QKeySequence("Ctrl+Shift+S"), "file-save-as", false,
         [this] { saveAs(); }});
  c.add({"file.openExample", "Open Example Project", "Open the parametric example: block, chamfer, fillet and a NURBS surface", "File",
         QKeySequence("Ctrl+E"), "file-example", false, [this] { openExampleProject(); }});
  c.add({"file.importMesh", "Import Mesh Reference…", "Import an STL or OBJ scan as reference data (kept separate from CAD geometry)", "File",
         QKeySequence("Ctrl+I"), "file-import-mesh", false, [this] { importMeshDialog(); }});
  CommandDef img{"file.insertImage", "Insert Reference Picture…",
                 "Put a picture (PNG/JPEG) on a plane to trace over; set its opacity and calibrate its real size", "File", {},
                 "insert-image", false, [this] { importImageDialog(); }};
  img.enabled = [this] { return !inSketch(); };
  c.add(std::move(img));
  CommandDef exStl{"file.exportStl", "Export STL…", "Write the selected bodies (or all bodies) as an STL mesh for 3D printing", "File",
                   QKeySequence("Ctrl+Shift+E"), "file-export", false, [this] { exportDialog(ExportFormat::Stl); }};
  exStl.enabled = [this] { return !inSketch() && !exportBodyIds().empty(); };
  c.add(std::move(exStl));
  CommandDef exStep{"file.exportStep", "Export STEP…", "Write the selected bodies (or all bodies) as exact STEP geometry for other CAD apps",
                    "File", QKeySequence(), "file-export", false, [this] { exportDialog(ExportFormat::Step); }};
  exStep.enabled = [this] { return !inSketch() && !exportBodyIds().empty(); };
  c.add(std::move(exStep));
  c.add({"file.preferences", "Preferences…", "Navigation style, units, updates and data locations", "File",
         QKeySequence("Ctrl+,"), "file-preferences", false, [this] { showPreferences(); }});
  c.add({"file.quit", "Quit", "Close HybridCAD (asks about unsaved changes)", "File", QKeySequence::Quit, "file-quit", false, [this] { close(); }});

  // ---- Edit
  CommandDef undoCmd{"edit.undo", "Undo", "Undo the last change to the project", "Edit", QKeySequence::Undo, "edit-undo", false,
                     [this] { undo(); }};
  undoCmd.enabled = [this] { return undo_.canUndo(); };
  c.add(std::move(undoCmd));
  CommandDef redoCmd{"edit.redo", "Redo", "Redo the change that was undone last", "Edit", QKeySequence("Ctrl+Y"), "edit-redo", false,
                     [this] { redo(); }};
  redoCmd.enabled = [this] { return undo_.canRedo(); };
  c.add(std::move(redoCmd));
  c.action("edit.redo")->setShortcuts({QKeySequence("Ctrl+Y"), QKeySequence("Ctrl+Shift+Z")});
  CommandDef del{"edit.deleteStep", "Delete Step", "Delete the selected timeline step; steps that used it turn red and stay", "Edit",
                 QKeySequence::Delete, "edit-delete", false, [this] { deleteFeature(currentFeature_); }};
  del.enabled = [this] { return doc_.feature(currentFeature_) != nullptr && !inSketch(); };
  c.add(std::move(del));
  CommandDef sup{"edit.suppress", "Suppress Step", "Switch the selected step off without deleting it (or back on)", "Edit",
                 QKeySequence("Ctrl+Shift+X"), "edit-suppress", true, [this] {
                   if (auto* f = doc_.feature(currentFeature_)) setSuppressed(f->id(), !f->suppressed);
                 }};
  sup.enabled = [this] { return doc_.feature(currentFeature_) != nullptr && !inSketch(); };
  sup.checked = [this] { auto* f = doc_.feature(currentFeature_); return f && f->suppressed; };
  c.add(std::move(sup));
  CommandDef rollEnd{"edit.rollToEnd", "Move Marker to End", "Compute every step of the timeline again", "Edit", QKeySequence("Ctrl+End"),
                     "edit-rollback", false, [this] { setMarker(static_cast<int>(doc_.features().size())); }};
  rollEnd.enabled = [this] { return doc_.rollbackIndex() >= 0 && !inSketch(); };
  c.add(std::move(rollEnd));
  CommandDef delAfter{"edit.deleteAfterMarker", "Delete Steps After Marker", "Delete every step after the timeline marker (can be undone)",
                      "Edit", {}, {}, false, [this] { deleteStepsAfterMarker(true); }};
  delAfter.enabled = [this] { return doc_.rollbackIndex() >= 0 && !inSketch(); };
  c.add(std::move(delAfter));

  // ---- Create
  CommandDef newSketch{"create.sketch", "New Sketch…", "Start a sketch on the selected flat face, or on the XY, XZ or YZ plane", "Create", QKeySequence("S"), "sketch-new",
                       false, [this] { newSketchDialog(); }};
  newSketch.enabled = [this] { return !inSketch(); };
  c.add(std::move(newSketch));
  CommandDef ext{"create.extrude", "Extrude…", "Push the profiles of a sketch into a solid, or pull / push a selected flat face of a body", "Create",
                 QKeySequence("E"), "feature-extrude", false, [this] { extrudeDialog(); }};
  ext.enabled = [this] { return !inSketch(); };
  c.add(std::move(ext));
  CommandDef fil{"create.fillet", "Fillet…", "Round the selected edges (select edges with 2 first)", "Create", QKeySequence("F"),
                 "feature-fillet", false, [this] { edgeBlendDialog(doc::EdgeBlendFeature::Kind::Fillet); }};
  fil.enabled = [this] { return !inSketch(); };
  c.add(std::move(fil));
  CommandDef rev{"create.revolve", "Revolve…", "Turn the sketch profiles about a sketch axis (lathe-like parts)", "Create",
                 QKeySequence("Shift+R"), "feature-revolve", false, [this] { revolveDialog(); }};
  rev.enabled = [this] { return !inSketch(); };
  c.add(std::move(rev));
  CommandDef cha{"create.chamfer", "Chamfer…", "Bevel the selected edges (select edges with 2 first)", "Create", QKeySequence("Ctrl+B"),
                 "feature-chamfer", false, [this] { edgeBlendDialog(doc::EdgeBlendFeature::Kind::Chamfer); }};
  cha.enabled = [this] { return !inSketch(); };
  c.add(std::move(cha));

  // ---- Sketch tools (only while a sketch is open)
  const struct { const char* id; const char* text; const char* key; const char* icon; SketchMode::Tool t; const char* desc; } tools[] = {
    {"sketch.select", "Select", "", "select-object", SketchMode::Tool::None,
     "Select, move and reshape sketch shapes; click a dimension to type it (Esc also switches here)"},
    {"sketch.rectangle", "Rectangle", "R", "sketch-rectangle", SketchMode::Tool::Rectangle, "Draw a rectangle from two corners"},
    {"sketch.circle", "Circle", "C", "sketch-circle", SketchMode::Tool::Circle, "Draw a circle from its centre and a point on it"},
    {"sketch.polygon", "Polygon", "P", "sketch-polygon", SketchMode::Tool::Polygon,
     "Draw a closed polygon corner by corner; click the first corner or press Enter to close it"},
    {"sketch.line", "Line", "L", "sketch-line", SketchMode::Tool::Line,
     "Draw connected lines click by click; ends snap to existing points. Close on the first point, Enter or Esc ends the chain"},
    {"sketch.arc", "Arc", "A", "sketch-arc", SketchMode::Tool::Arc, "Draw an arc: click its start, its end, then a point on the arc"},
  };
  for (const auto& t : tools) {
    const SketchMode::Tool tool = t.t;
    CommandDef d{t.id, t.text, t.desc, "Sketch", QKeySequence(QString(t.key)), t.icon, true, [this, tool] { sketch_->setTool(tool); }};
    d.enabled = [this] { return inSketch(); };
    d.checked = [this, tool] { return inSketch() && sketch_->tool() == tool; };
    c.add(std::move(d));
  }
  CommandDef fin{"sketch.finish", "Finish Sketch", "Close the sketch and return to modelling (Esc or Enter in the viewport also work)",
                 "Sketch", QKeySequence("Ctrl+Return"), "sketch-finish", false, [this] { finishSketch(); }};
  fin.enabled = [this] { return inSketch(); };
  c.add(std::move(fin));
  registerSketchCommands();
  registerModelCommands();
  CommandDef pm{"edit.parameters", "Parameters…", "Show the parameter list: add, rename (expressions follow), comment and delete named values",
                "Edit", QKeySequence("Ctrl+Shift+P"), "view-parameters", false, [this] {
                  propsDock_->show();
                  propsDock_->raise();
                  paramTable_->setFocus();
                }};
  c.add(std::move(pm));

  // ---- Selection modes
  const struct { SelectionMode m; const char* id; const char* text; const char* key; const char* icon; const char* desc; } modes[] = {
    {SelectionMode::Vertex, "select.vertex", "Select Vertices", "1", "select-vertex", "Pick B-Rep vertices"},
    {SelectionMode::Edge, "select.edge", "Select Edges", "2", "select-edge", "Pick B-Rep edges"},
    {SelectionMode::Face, "select.face", "Select Faces", "3", "select-face", "Pick B-Rep faces"},
    {SelectionMode::Object, "select.object", "Select Objects", "4", "select-object", "Pick whole bodies, surfaces and mesh references"},
  };
  for (const auto& md : modes) {
    const SelectionMode m = md.m;
    CommandDef d{md.id, md.text, md.desc, "Selection", QKeySequence(md.key), md.icon, true, [this, m] { setSelectionMode(m); }};
    d.checked = [this, m] { return view_->selectionMode() == m; };
    c.add(std::move(d));
  }

  // ---- View
  c.add({"view.fitAll", "Fit All", "Frame all visible geometry", "View", QKeySequence(Qt::Key_Home), "view-fit", false, [this] { view_->fitAll(); }});
  const struct { const char* id; const char* text; const char* key; const char* icon; V3d_TypeOfOrientation o; } views[] = {
    {"view.iso", "Isometric View", "0", "view-iso", V3d_XposYnegZpos},
    {"view.front", "Front View", "7", "view-front", V3d_Yneg},
    {"view.back", "Back View", "Ctrl+7", "", V3d_Ypos},
    {"view.top", "Top View", "8", "view-top", V3d_Zpos},
    {"view.bottom", "Bottom View", "Ctrl+8", "", V3d_Zneg},
    {"view.right", "Right View", "9", "view-right", V3d_Xpos},
    {"view.left", "Left View", "Ctrl+9", "", V3d_Xneg},
  };
  for (const auto& vw : views) {
    const V3d_TypeOfOrientation o = vw.o;
    c.add({vw.id, vw.text, QString("Look at the model from the %1 and fit it to the window").arg(QString(vw.text).section(' ', 0, 0).toLower()),
           "View", QKeySequence(vw.key), vw.icon, false, [this, o] { view_->setStandardView(o, true); }});
  }
  CommandDef persp{"view.perspective", "Perspective Projection", "Switch between perspective and orthographic projection", "View",
                   QKeySequence("5"), "view-perspective", true, [this] { view_->setPerspective(!view_->perspective()); }};
  persp.checked = [this] { return view_->perspective(); };
  c.add(std::move(persp));
  CommandDef grid{"view.grid", "Show Grid", "Show the 10 mm construction grid on the XY plane", "View",
                  QKeySequence("Shift+G"), "view-grid", true, [this] { view_->setGridVisible(!view_->gridVisible()); }};
  grid.checked = [this] { return view_->gridVisible(); };
  c.add(std::move(grid));
  CommandDef axes{"view.axes", "Show Axes", "Show the X/Y/Z axis indicator in the lower-left corner", "View",
                  QKeySequence("Shift+A"), "view-axes", true, [this] { view_->setAxesVisible(!view_->axesVisible()); }};
  axes.checked = [this] { return view_->axesVisible(); };
  c.add(std::move(axes));
  CommandDef cube{"view.viewCube", "Show View Cube", "Show the orientation cube; click its faces, edges or corners to change the view", "View",
                  QKeySequence("Shift+C"), "view-cube", true, [this] { view_->setViewCubeVisible(!view_->viewCubeVisible()); }};
  cube.checked = [this] { return view_->viewCubeVisible(); };
  c.add(std::move(cube));
  CommandDef seeThrough{"view.meshTransparency", "See-Through Meshes", "Show imported mesh references semi-transparent instead of opaque", "View",
                        QKeySequence("Shift+T"), {}, true, [this] {
                          scene_->setMeshTransparent(!scene_->meshTransparent());
                          scene_->rebuild(doc_);
                        }};
  seeThrough.checked = [this] { return scene_ && scene_->meshTransparent(); };
  c.add(std::move(seeThrough));
  CommandDef mm{"view.unitsMm", "Display Millimetres", "Show lengths in millimetres", "View", {}, {}, true, [this] { setUnits(LengthUnit::Millimetre); }};
  mm.checked = [this] { return unit_ == LengthUnit::Millimetre; };
  c.add(std::move(mm));
  CommandDef in{"view.unitsIn", "Display Inches", "Show lengths in inches", "View", {}, {}, true, [this] { setUnits(LengthUnit::Inch); }};
  in.checked = [this] { return unit_ == LengthUnit::Inch; };
  c.add(std::move(in));
  CommandDef pb{"view.browserPanel", "Browser Panel", "Show or hide the project browser and feature history", "Window",
                QKeySequence("Ctrl+1"), "view-history", true, [this] { browserDock_->setVisible(!browserDock_->isVisible()); }};
  pb.checked = [this] { return browserDock_->isVisible(); };
  c.add(std::move(pb));
  CommandDef pp{"view.propertiesPanel", "Properties Panel", "Show or hide feature properties and the parameter table", "Window",
                QKeySequence("Ctrl+2"), "view-parameters", true, [this] { propsDock_->setVisible(!propsDock_->isVisible()); }};
  pp.checked = [this] { return propsDock_->isVisible(); };
  c.add(std::move(pp));
  CommandDef meas{"inspect.measure", "Measure", "Distance, angle, length, area or volume of one or two picked items", "Inspect",
                  QKeySequence("M"), "inspect-measure", true, [this] { measureDock_->setVisible(!measureDock_->isVisible()); }};
  meas.checked = [this] { return measureDock_ && measureDock_->isVisible(); };
  c.add(std::move(meas));
  CommandDef sec{"inspect.section", "Section View", "Cut the view with a plane to look inside the bodies (the model is not changed)",
                 "Inspect", QKeySequence("Ctrl+Shift+C"), "inspect-section", true, [this] { sectionDock_->setVisible(!sectionDock_->isVisible()); }};
  sec.checked = [this] { return sectionDock_ && sectionDock_->isVisible(); };
  c.add(std::move(sec));
  CommandDef tl{"view.timelinePanel", "Timeline", "Show or hide the timeline of modelling steps at the bottom", "Window",
                QKeySequence("Ctrl+3"), "view-history", true, [this] { timelineDock_->setVisible(!timelineDock_->isVisible()); }};
  tl.checked = [this] { return timelineDock_->isVisible(); };
  c.add(std::move(tl));

  // ---- Help
  c.add({"help.commandSearch", "Search Commands…", "Find and run any command by typing part of its name", "Help",
         QKeySequence(Qt::Key_F3), "help-search", false, [this] { palette_->popup(); }});
  c.action("help.commandSearch")->setShortcuts({QKeySequence(Qt::Key_F3), QKeySequence("Ctrl+K")});
  c.add({"help.welcome", "Welcome Screen", "Show the welcome screen: navigation, units and first steps", "Help",
         {}, "help-welcome", false, [this] { showWelcome(); }});
  c.add({"help.shortcuts", "Keyboard Shortcuts", "List every command with its shortcut", "Help",
         QKeySequence("Ctrl+F1"), "help-shortcuts", false, [this] { showShortcuts(); }});
  c.add({"help.checkUpdates", "Check for Updates…", "Check for a newer HybridCAD version and install it in place", "Help",
         {}, "help-updates", false, [this] { showUpdateDialog(); updates_->check(); }});
  c.add({"help.openLogs", "Open Log Folder", "Open the folder with HybridCAD's log files (useful for bug reports)", "Help",
         {}, "help-logs", false, [] { QDesktopServices::openUrl(QUrl::fromLocalFile(AppPaths::logsDir())); }});
  c.add({"help.about", "About HybridCAD", "Version, geometry kernel and licence information", "Help", {}, "help-about", false, [this] {
    QMessageBox::about(this, "About HybridCAD",
      QString("<b>HybridCAD %1</b><br>Early alpha.<br><br>Geometry kernel: Open CASCADE Technology %2<br>UI: Qt %3<br><br>"
              "Third-party licences are listed in docs/LICENCES.md.").arg(HCAD_VERSION, OCC_VERSION_COMPLETE, QT_VERSION_STR));
  }});
}

void MainWindow::buildMenus() {
  auto& c = *commands_;
  auto addAll = [&c](QMenu* m, std::initializer_list<const char*> ids) {
    for (const char* id : ids) {
      if (!*id) m->addSeparator();
      else m->addAction(c.action(id));
    }
  };
  auto* file = menuBar()->addMenu("&File");
  addAll(file, {"file.new", "file.open"});
  recentMenu_ = file->addMenu("Open Recent");
  recentMenu_->setObjectName("recentMenu");
  addAll(file, {"file.save", "file.saveAs", "", "file.openExample", "", "file.importMesh", "file.insertImage", "file.exportStl", "file.exportStep", "", "file.preferences", "", "file.quit"});
  rebuildRecentMenu();
  addAll(menuBar()->addMenu("&Edit"), {"edit.undo", "edit.redo", "", "edit.deleteStep", "edit.suppress", "", "edit.rollToEnd",
                                       "edit.deleteAfterMarker", "", "edit.parameters"});
  addAll(menuBar()->addMenu("&Create"), {"create.sketch", "create.extrude", "create.revolve", "create.sweep", "create.loft", "",
                                         "create.fillet", "create.chamfer", "create.shell", "create.draft", "", "create.combine",
                                         "create.patternLinear", "create.patternCircular", "create.mirror"});
  addAll(menuBar()->addMenu("C&onstruct"), {"construct.plane", "construct.axis"});
  addAll(menuBar()->addMenu("S&ketch"), {"sketch.select", "sketch.line", "sketch.arc", "sketch.rectangle", "sketch.circle", "sketch.polygon", "",
                                              "sketch.dimension", "sketch.coincident", "sketch.horizontal", "sketch.vertical",
                                              "sketch.parallel", "sketch.perpendicular", "sketch.equal", "sketch.tangent",
                                              "sketch.midpoint", "sketch.concentric", "sketch.fix", "sketch.hdistance",
                                              "sketch.vdistance", "sketch.construction", "", "sketch.finish"});
  auto* select = menuBar()->addMenu("&Select");
  auto* modeGroup = new QActionGroup(this);
  for (const char* id : {"select.vertex", "select.edge", "select.face", "select.object"}) {
    modeGroup->addAction(c.action(id));
    select->addAction(c.action(id));
  }
  auto* view = menuBar()->addMenu("&View");
  addAll(view, {"view.fitAll", "", "view.iso", "view.front", "view.back", "view.top", "view.bottom", "view.right", "view.left", "",
                "view.perspective", "view.grid", "view.axes", "view.viewCube", "view.meshTransparency"});
  auto* units = view->addMenu("Display Units");
  auto* unitGroup = new QActionGroup(this);
  for (const char* id : {"view.unitsMm", "view.unitsIn"}) {
    unitGroup->addAction(c.action(id));
    units->addAction(c.action(id));
  }
  addAll(menuBar()->addMenu("&Inspect"), {"inspect.measure", "inspect.section"});
  addAll(menuBar()->addMenu("&Window"), {"view.browserPanel", "view.propertiesPanel", "view.timelinePanel"});
  addAll(menuBar()->addMenu("&Help"), {"help.commandSearch", "help.shortcuts", "help.welcome", "", "help.checkUpdates", "help.openLogs", "",
                                       "help.about"});
  // Keep check marks in sync when docks are closed with their own buttons.
  for (auto* d : {browserDock_, propsDock_, timelineDock_})
    connect(d, &QDockWidget::visibilityChanged, commands_, &CommandRegistry::refreshStates);
}

void MainWindow::buildToolbars() {
  auto& c = *commands_;
  auto* tb = new QToolBar("Selection and View", this);
  tb->setObjectName("toolsBar");
  tb->setOrientation(Qt::Vertical);
  tb->setMovable(false);
  tb->setIconSize(QSize(24, 24));
  tb->setToolButtonStyle(Qt::ToolButtonIconOnly);
  addToolBar(Qt::LeftToolBarArea, tb);
  for (const char* id : {"select.vertex", "select.edge", "select.face", "select.object", "", "view.fitAll", "view.iso", "view.front",
                         "view.top", "view.right", "", "view.grid", "view.perspective", "", "help.commandSearch"}) {
    if (!*id) tb->addSeparator();
    else tb->addAction(c.action(id));
  }

  auto* model = new QToolBar("Model", this);
  model->setObjectName("modelBar");
  model->setMovable(false);
  model->setIconSize(QSize(24, 24));
  addToolBar(Qt::TopToolBarArea, model);
  for (const char* id : {"file.open", "file.save", "", "edit.undo", "edit.redo", "", "create.sketch", "create.extrude", "create.revolve", "create.sweep",
                         "create.loft", "", "create.fillet", "create.chamfer", "create.shell", "create.draft", "", "create.combine",
                         "create.patternLinear", "create.patternCircular", "create.mirror", "", "construct.plane", "construct.axis"}) {
    if (!*id) model->addSeparator();
    else model->addAction(c.action(id));
  }
  sketchBar_ = new QToolBar("Sketch", this);
  sketchBar_->setObjectName("sketchBar");
  sketchBar_->setMovable(false);
  sketchBar_->setIconSize(QSize(24, 24));
  sketchBar_->setToolButtonStyle(Qt::ToolButtonTextBesideIcon);
  addToolBarBreak(Qt::TopToolBarArea);
  addToolBar(Qt::TopToolBarArea, sketchBar_);
  for (const char* id : {"sketch.select", "sketch.line", "sketch.arc", "sketch.rectangle", "sketch.circle", "sketch.polygon"})
    sketchBar_->addAction(c.action(id));
  sketchBar_->addSeparator();
  auto* snapLabel = new QLabel("  Snap ");
  snapLabel->setToolTip("Clicked points snap to this grid step. Hold Ctrl to place a point freely.");
  sketchBar_->addWidget(snapLabel);
  snapBox_ = new QComboBox;
  snapBox_->setObjectName("snapStep");
  snapBox_->setToolTip(snapLabel->toolTip());
  for (double v : {0.5, 1.0, 2.0, 5.0, 10.0}) snapBox_->addItem(QString("%1 mm").arg(v), v);
  snapBox_->setCurrentIndex(1);
  connect(snapBox_, &QComboBox::currentIndexChanged, this, [this] { setSnapStep(snapBox_->currentData().toDouble()); });
  sketchBar_->addWidget(snapBox_);
  sketchBar_->addSeparator();
  sketchBar_->addAction(c.action("sketch.finish"));
  sketchBar_->hide();
  sketchRulesBar_ = new QToolBar("Sketch Constraints", this);
  sketchRulesBar_->setObjectName("sketchRulesBar");
  sketchRulesBar_->setMovable(false);
  sketchRulesBar_->setIconSize(QSize(22, 22));
  sketchRulesBar_->setToolButtonStyle(Qt::ToolButtonIconOnly);
  addToolBarBreak(Qt::TopToolBarArea);
  addToolBar(Qt::TopToolBarArea, sketchRulesBar_);
  buildSketchConstraintBar(sketchRulesBar_);
  sketchRulesBar_->hide();
}

void MainWindow::showShortcuts() {
  QDialog dlg(this);
  dlg.setWindowTitle("Keyboard Shortcuts");
  dlg.resize(640, 560);
  auto* v = new QVBoxLayout(&dlg);
  auto* table = new QTableWidget(0, 3);
  table->setHorizontalHeaderLabels({"Command", "Shortcut", "Category"});
  table->horizontalHeader()->setSectionResizeMode(0, QHeaderView::Stretch);
  table->verticalHeader()->hide();
  table->setEditTriggers(QAbstractItemView::NoEditTriggers);
  for (const auto& d : commands_->all()) {
    QStringList keys;
    for (const auto& k : commands_->action(d.id)->shortcuts()) keys << k.toString(QKeySequence::NativeText);
    const int r = table->rowCount();
    table->insertRow(r);
    auto* name = new QTableWidgetItem(commands_->action(d.id)->icon(), d.text);
    name->setToolTip(d.description);
    table->setItem(r, 0, name);
    table->setItem(r, 1, new QTableWidgetItem(keys.join("  or  ")));
    table->setItem(r, 2, new QTableWidgetItem(d.category));
  }
  table->resizeColumnsToContents();
  table->horizontalHeader()->setSectionResizeMode(0, QHeaderView::Stretch);
  v->addWidget(table);
  auto* nav = new QLabel("Viewport: " + OcctViewWidget::navigationHint() + ". Alt + left mouse emulates the middle button.");
  nav->setWordWrap(true);
  nav->setObjectName("hint");
  v->addWidget(nav);
  auto* bb = new QDialogButtonBox(QDialogButtonBox::Close);
  connect(bb, &QDialogButtonBox::rejected, &dlg, &QDialog::reject);
  v->addWidget(bb);
  dlg.exec();
}

void MainWindow::showPreferences() {
  PreferencesDialog dlg(prefs_, this);
  if (dlg.exec() != QDialog::Accepted) return;
  Preferences p = dlg.result(prefs_);
  const bool feedChanged = p.updateFeed != prefs_.updateFeed || p.updateChannel != prefs_.updateChannel;
  p.save();
  applyPreferences(p);
  if (feedChanged && UpdateService::velopackEnabled())
    updates_->configure(p.updateFeed.isEmpty() ? QString(HCAD_DEFAULT_UPDATE_FEED) : p.updateFeed, p.updateChannel);
}

void MainWindow::showUpdateDialog() {
  auto* dlg = findChild<UpdateDialog*>();
  if (!dlg) {
    dlg = new UpdateDialog(updates_.get(), this);
    connect(dlg, &UpdateDialog::restartRequested, this, &MainWindow::restartToUpdate);
  }
  dlg->show();
  dlg->raise();
}

void MainWindow::restartToUpdate() {
  qInfo() << "Restarting to apply update" << updates_->availableVersion();
  if (updates_->applyAndRestart(true)) QApplication::quit();
}

void MainWindow::syncUpdateIndicator() {
  using S = UpdateService::State;
  const S s = updates_->state();
  if (s == S::Available) updateBadge_->setText(QString("Update %1 available").arg(updates_->availableVersion()));
  else if (s == S::ReadyToRestart) updateBadge_->setText("Restart to update");
  updateBadge_->setVisible(s == S::Available || s == S::ReadyToRestart);
}

void MainWindow::setSelectionMode(SelectionMode m) {
  view_->setSelectionMode(m);
  commands_->refreshStates();
  modeLabel_->setText(QString("Mode: %1").arg(toString(m)));
}

int MainWindow::recomputeAndRefresh() {
  view_->beginBatch();
  struct EndBatch {
    OcctViewWidget* v;
    ~EndBatch() { v->endBatch(); }
  } endBatch{view_};
  if (view_->isReady()) selection_ = scene_->currentSelection(doc_);
  auto rep = doc_.recompute();
  int restored = 0;
  if (view_->isReady()) {
    scene_->rebuild(doc_);
    restored = scene_->restoreSelection(doc_, selection_);
  }
  recomputeLabel_->setText(rep.failed == 0
    ? QString("Recomputed %1 step(s), %2 unchanged, in %3 ms").arg(rep.computed).arg(rep.reused).arg(rep.totalMs, 0, 'f', 1)
    : QString("<span style='color:#ff7a6a'>%1 feature(s) failed</span>").arg(rep.failed));
  refreshParameterTable();
  refreshHistory();
  refreshProjectTree();
  refreshTimeline();
  onViewportSelection();
  if (sketch_ && sketch_->active()) sketch_->redisplay();
  if (sketchEdit_ && inSketch()) sketchEdit_->redisplay();
  refreshSketchStatus();
  refreshHandle();
  if (imageBox_ && imageBox_->isVisible()) {
    if (doc_.image(currentImage_)) showImage(currentImage_);
    else {
      imageBox_->hide();
      featureBox_->show();
    }
  }
  updateTitle();
  commands_->refreshStates();
  return restored;
}

void MainWindow::refreshParameterTable() {
  updating_ = true;
  const auto& params = doc_.parameters().parameters();
  paramTable_->setRowCount(static_cast<int>(params.size()));
  for (int i = 0; i < static_cast<int>(params.size()); ++i) {
    const auto& p = params[static_cast<size_t>(i)];
    auto* name = new QTableWidgetItem(QString::fromStdString(p.name));
    name->setToolTip(QString::fromStdString(p.comment));
    auto* expr = new QTableWidgetItem(QString::fromStdString(p.expression));
    auto v = doc_.parameters().value(p.name);
    auto* val = new QTableWidgetItem(v ? fmtLength(*v) : QString::fromStdString(doc_.parameters().error(p.name)));
    val->setFlags(val->flags() & ~Qt::ItemIsEditable);
    if (!v) val->setForeground(QColor(255, 122, 106));
    paramTable_->setItem(i, 0, name);
    paramTable_->setItem(i, 1, expr);
    paramTable_->setItem(i, 2, val);
    paramTable_->setItem(i, 3, new QTableWidgetItem(QString::fromStdString(p.comment)));
    QStringList users;
    for (const auto& u : doc_.parameterUsers(p.name)) users << QString::fromStdString(u);
    auto* used = new QTableWidgetItem(users.isEmpty() ? QString("-") : users.join(", "));
    used->setFlags(used->flags() & ~Qt::ItemIsEditable);
    used->setToolTip(users.join("\n"));
    paramTable_->setItem(i, 4, used);
  }
  updating_ = false;
}

void MainWindow::onParameterEdited(int row, int column) { onParameterCellChanged(row, column); }

void MainWindow::onParameterCellChanged(int row, int column) {
  if (updating_ || row < 0 || row >= static_cast<int>(doc_.parameters().parameters().size())) return;
  const auto p = doc_.parameters().parameters()[static_cast<size_t>(row)];
  const std::string text = paramTable_->item(row, column)->text().trimmed().toStdString();
  if (column == 0 && text != p.name) {
    const std::string err = renameParameter(p.name, text);
    if (!err.empty()) {
      statusBar()->showMessage(QString::fromStdString(err), 8000);
      QMetaObject::invokeMethod(this, [this] { refreshParameterTable(); }, Qt::QueuedConnection);
    }
  } else if (column == 1 && text != p.expression) {
    beginChange(QString("Edit parameter %1").arg(QString::fromStdString(p.name)));
    doc_.parameters().setExpression(p.name, text);
    recomputeAndRefresh();
  } else if (column == 3 && text != p.comment) {
    beginChange(QString("Comment on %1").arg(QString::fromStdString(p.name)));
    doc_.parameters().setComment(p.name, text);
    updateTitle();
    QMetaObject::invokeMethod(this, [this] { refreshParameterTable(); }, Qt::QueuedConnection);
  }
}

std::string MainWindow::addParameter(const std::string& name, const std::string& expression, const std::string& comment) {
  doc::ParameterTable probe = doc_.parameters();
  if (auto err = probe.add(name, expression, comment); !err.empty()) return err;
  beginChange(QString("Add parameter %1").arg(QString::fromStdString(name)));
  doc_.parameters().add(name, expression, comment);
  recomputeAndRefresh();
  return {};
}

std::string MainWindow::renameParameter(const std::string& from, const std::string& to) {
  doc::Document probe;
  probe.parameters() = doc_.parameters();
  if (auto err = probe.parameters().rename(from, to); !err.empty()) return err;
  beginChange(QString("Rename parameter %1 to %2").arg(QString::fromStdString(from), QString::fromStdString(to)));
  doc_.renameParameter(from, to);
  recomputeAndRefresh();
  return {};
}

std::string MainWindow::removeParameter(const std::string& name) {
  const auto users = doc_.parameterUsers(name);
  if (!doc_.parameters().find(name)) return "Parameter '" + name + "' does not exist";
  if (!users.empty()) return doc_.removeParameter(name); // explains who uses it, changes nothing
  beginChange(QString("Delete parameter %1").arg(QString::fromStdString(name)));
  doc_.removeParameter(name);
  recomputeAndRefresh();
  return {};
}

void MainWindow::addParameterRow() {
  int n = 1;
  while (doc_.parameters().find("Param" + std::to_string(n))) ++n;
  const std::string name = "Param" + std::to_string(n);
  if (addParameter(name, "10 mm").empty()) {
    const int row = static_cast<int>(doc_.parameters().parameters().size()) - 1;
    paramTable_->setCurrentCell(row, 0);
    paramTable_->editItem(paramTable_->item(row, 0));
  }
}

void MainWindow::removeSelectedParameter() {
  const int row = paramTable_->currentRow();
  if (row < 0 || row >= static_cast<int>(doc_.parameters().parameters().size())) {
    statusBar()->showMessage("Select a parameter in the list first", 6000);
    return;
  }
  const std::string err = removeParameter(doc_.parameters().parameters()[static_cast<size_t>(row)].name);
  if (!err.empty()) explain("Delete Parameter", QString::fromStdString(err));
}

void MainWindow::refreshHistory() {
  updating_ = true;
  const int keep = history_->currentRow();
  history_->clear();
  for (const auto& f : doc_.features()) {
    auto* it = new QListWidgetItem(statusDot(statusColor(f->status)),
                                   QString("%1   %2").arg(QString::fromStdString(f->id()), QString::fromStdString(f->summary())));
    QString tip = QString("<b>%1</b> — %2").arg(QString::fromStdString(f->type()), toString(f->status));
    if (!f->error.empty()) tip += "<br><span style='color:#ff7a6a'>" + QString::fromStdString(f->error).toHtmlEscaped() + "</span>";
    it->setToolTip(tip);
    if (f->status == doc::FeatureStatus::RolledBack || f->status == doc::FeatureStatus::Suppressed) it->setForeground(QColor(120, 124, 130));
    history_->addItem(it);
  }
  if (keep >= 0 && keep < history_->count()) history_->setCurrentRow(keep);
  updating_ = false;
}

void MainWindow::refreshProjectTree() {
  project_->clear();
  auto* solids = new QTreeWidgetItem(project_, {"Solids"});
  auto* surfaces = new QTreeWidgetItem(project_, {"Surfaces"});
  auto* meshes = new QTreeWidgetItem(project_, {"Mesh References"});
  for (const doc::Feature* f : doc_.tipFeatures()) {
    if (f->result.body.isNull()) continue;
    if (dynamic_cast<const doc::SketchFeature*>(f)) continue; // sketches live in the timeline
    auto* parent = f->result.nurbs ? surfaces : solids;
    auto* it = new QTreeWidgetItem(parent, {QString::fromStdString(f->id())});
    it->setData(0, Qt::UserRole, QString::fromStdString(f->id()));
    it->setToolTip(0, QString::fromStdString(f->summary()));
  }
  if (!doc_.images().empty()) {
    auto* images = new QTreeWidgetItem(project_, {"Reference Pictures"});
    for (const auto& im : doc_.images()) {
      auto* it = new QTreeWidgetItem(images, {QString("%1 (%2)").arg(QString::fromStdString(im.name), QString::fromStdString(im.id))});
      it->setData(0, Qt::UserRole, QString::fromStdString(im.id));
      it->setData(0, Qt::UserRole + 1, "image");
    }
  }
  for (const auto& m : doc_.meshes()) {
    auto* it = new QTreeWidgetItem(meshes, {QString("%1 (%2)").arg(QString::fromStdString(m.mesh->name), QString::fromStdString(m.id))});
    it->setData(0, Qt::UserRole, QString::fromStdString(m.id));
    it->setData(0, Qt::UserRole + 1, "mesh");
  }
  project_->expandAll();
}

void MainWindow::showFeature(const std::string& id) {
  currentFeature_ = id;
  if (timeline_) timeline_->setCurrent(QString::fromStdString(id));
  commands_->refreshStates();
  meshBox_->hide();
  if (imageBox_) imageBox_->hide();
  featureBox_->show();
  refreshProperties();
}

void MainWindow::showMesh(const std::string& id) {
  for (const auto& m : doc_.meshes()) {
    if (m.id != id) continue;
    featureBox_->hide();
    if (imageBox_) imageBox_->hide();
    meshBox_->show();
    meshInfo_->setPlainText(QString("Source: %1\nFormat: %2\n\n%3\n\nThis is polygon reference data. It is kept unchanged and is not an "
                                    "editable CAD solid. Reconstruction to CAD is planned for Phase 6.")
                              .arg(QFileInfo(QString::fromStdString(m.sourcePath)).fileName(), QString::fromStdString(m.format),
                                   QString::fromStdString(m.report.summary())));
  }
}

void MainWindow::refreshProperties() {
  while (featureForm_->rowCount() > 0) featureForm_->removeRow(0);
  doc::Feature* f = doc_.feature(currentFeature_);
  if (!f) {
    featureBox_->setTitle("Feature");
    featureForm_->addRow(new QLabel("Select a feature in History, or a face/edge in the viewport."));
    return;
  }
  featureBox_->setTitle(QString("%1 — %2").arg(QString::fromStdString(f->id()), QString::fromStdString(f->type())));
  for (auto& p : f->params()) {
    auto* edit = new QLineEdit(QString::fromStdString(p.expression));
    edit->setToolTip(p.error.empty() ? QString("= %1").arg(p.kind == doc::ParamKind::Length ? fmtLength(p.value) : QString::number(p.value))
                                     : QString::fromStdString(p.error));
    const std::string key = p.key, fid = f->id();
    connect(edit, &QLineEdit::editingFinished, this, [this, fid, key, edit] {
      auto* ft = doc_.feature(fid);
      auto* prm = ft ? ft->param(key) : nullptr;
      const std::string e = edit->text().trimmed().toStdString();
      if (!prm || prm->expression == e) return;
      beginChange(QString("Edit %1").arg(QString::fromStdString(fid)));
      prm = doc_.feature(fid)->param(key);
      prm->expression = e;
      QMetaObject::invokeMethod(this, [this] { recomputeAndRefresh(); refreshProperties(); }, Qt::QueuedConnection);
    });
    auto* row = new QWidget;
    auto* h = new QHBoxLayout(row);
    h->setContentsMargins(0, 0, 0, 0);
    h->addWidget(edit, 1);
    auto* val = new QLabel(p.kind == doc::ParamKind::Length ? fmtLength(p.value) : QString::number(p.value));
    val->setObjectName("hint");
    val->setMinimumWidth(80);
    h->addWidget(val);
    featureForm_->addRow(QString::fromStdString(p.label), row);
  }
  if (auto* blend = dynamic_cast<doc::EdgeBlendFeature*>(f)) {
    QStringList refs;
    for (const auto& r : blend->edgeRefs) refs << QString::fromStdString(r);
    auto* l = new QLabel(refs.join("\n"));
    l->setWordWrap(true);
    l->setToolTip("Persistent edge references (named by adjacent faces, not by index)");
    featureForm_->addRow("Edges", l);
  }
  if (auto* ex = dynamic_cast<doc::ExtrudeFeature*>(f)) {
    if (ex->isFaceMode()) {
      const QString op = ex->operation == doc::ExtrudeOperation::Join  ? "Join (pull the face out)"
                         : ex->operation == doc::ExtrudeOperation::Cut ? "Cut (push the face in)"
                                                                        : doc::toString(ex->operation);
      featureForm_->addRow("Operation", new QLabel(op));
      featureForm_->addRow("Body", new QLabel(QString::fromStdString(ex->inputId())));
      auto* l = new QLabel(QString::fromStdString(ex->faceRef));
      l->setWordWrap(true);
      l->setToolTip("Persistent face name");
      featureForm_->addRow("Face", l);
    } else {
      QString op = doc::toString(ex->operation);
      if (ex->operation != doc::ExtrudeOperation::NewBody) op += " with " + QString::fromStdString(ex->targetId);
      featureForm_->addRow("Operation", new QLabel(op));
      featureForm_->addRow("Sketch", new QLabel(QString::fromStdString(ex->inputId())));
      auto* dirBox = new QComboBox;
      dirBox->setObjectName("propExtent");
      for (auto x : {doc::ExtrudeExtent::OneSide, doc::ExtrudeExtent::Symmetric, doc::ExtrudeExtent::TwoSides})
        dirBox->addItem(doc::toString(x), static_cast<int>(x));
      dirBox->setCurrentIndex(static_cast<int>(ex->extent()));
      const std::string fid = ex->id();
      connect(dirBox, &QComboBox::currentIndexChanged, this, [this, fid, dirBox](int) {
        const auto x = static_cast<doc::ExtrudeExtent>(dirBox->currentData().toInt());
        QMetaObject::invokeMethod(this, [this, fid, x] {
          auto* e = dynamic_cast<doc::ExtrudeFeature*>(doc_.feature(fid));
          if (!e || e->extent() == x) return;
          beginChange(QString("Extrude direction: %1").arg(doc::toString(x)));
          static_cast<doc::ExtrudeFeature*>(doc_.feature(fid))->setExtent(x);
          recomputeAndRefresh();
        }, Qt::QueuedConnection);
      });
      featureForm_->addRow("Direction", dirBox);
    }
  }
  if (auto* rv = dynamic_cast<doc::RevolveFeature*>(f)) {
    QString op = doc::toString(rv->operation);
    if (rv->operation != doc::ExtrudeOperation::NewBody) op += " with " + QString::fromStdString(rv->targetId);
    featureForm_->addRow("Operation", new QLabel(op));
    featureForm_->addRow("Sketch", new QLabel(QString::fromStdString(rv->inputId())));
    auto* axisBox = new QComboBox;
    axisBox->setObjectName("revolveAxis");
    axisBox->addItem("Sketch horizontal axis (U)", QString("U"));
    axisBox->addItem("Sketch vertical axis (V)", QString("V"));
    if (const auto* sk = dynamic_cast<const doc::SketchFeature*>(doc_.feature(rv->inputId())))
      for (const auto& en : sk->entities())
        if (en.kind == doc::SketchEntity::Kind::Line)
          axisBox->addItem(QString("Line %1%2").arg(QString::fromStdString(en.name), en.construction ? " (construction)" : ""),
                           QString::fromStdString("L:" + en.name));
    const QString cur = rv->axis == doc::RevolveAxis::SketchU   ? QString("U")
                        : rv->axis == doc::RevolveAxis::SketchV ? QString("V")
                                                                : QString::fromStdString("L:" + rv->axisRef);
    axisBox->setCurrentIndex(std::max(0, axisBox->findData(cur)));
    const std::string fid = rv->id();
    connect(axisBox, &QComboBox::currentIndexChanged, this, [this, fid, axisBox](int) {
      const QString d = axisBox->currentData().toString();
      QMetaObject::invokeMethod(this, [this, fid, d] {
        auto* r = dynamic_cast<doc::RevolveFeature*>(doc_.feature(fid));
        if (!r) return;
        const auto a = d == "U" ? doc::RevolveAxis::SketchU : d == "V" ? doc::RevolveAxis::SketchV : doc::RevolveAxis::SketchLine;
        const std::string ref = a == doc::RevolveAxis::SketchLine ? d.mid(2).toStdString() : std::string();
        if (r->axis == a && r->axisRef == ref) return;
        beginChange("Revolve axis");
        r = static_cast<doc::RevolveFeature*>(doc_.feature(fid));
        r->axis = a;
        r->axisRef = ref;
        recomputeAndRefresh();
      }, Qt::QueuedConnection);
    });
    featureForm_->addRow("Axis", axisBox);
  }
  if (auto* sk = dynamic_cast<doc::SketchFeature*>(f)) {
    if (sk->onFace()) {
      auto* l = new QLabel(QString::fromStdString(sk->faceRef + " of " + sk->faceFeature));
      l->setWordWrap(true);
      l->setToolTip("The sketch follows this face when earlier steps change");
      featureForm_->addRow("Face", l);
    } else {
      featureForm_->addRow("Plane", new QLabel(kernel::toString(sk->plane)));
    }
    const std::string fid = f->id();
    for (const auto& en : sk->entities()) {
      auto* row = new QWidget;
      auto* h = new QHBoxLayout(row);
      h->setContentsMargins(0, 0, 0, 0);
      h->addWidget(new QLabel(QString("%1 (%2)").arg(QString::fromStdString(en.name), doc::toString(en.kind))), 1);
      auto* rm = new QToolButton;
      rm->setIcon(Icons::get("edit-delete"));
      rm->setToolTip("Delete this shape (and its constraints) from the sketch");
      rm->setAutoRaise(true);
      const std::string name = en.name;
      connect(rm, &QToolButton::clicked, this, [this, fid, name] {
        QMetaObject::invokeMethod(this, [this, fid, name] {
          auto* s = dynamic_cast<doc::SketchFeature*>(doc_.feature(fid));
          if (!s) return;
          beginChange(QString("Delete profile %1").arg(QString::fromStdString(name)));
          static_cast<doc::SketchFeature*>(doc_.feature(fid))->removeEntity(name);
          recomputeAndRefresh();
        }, Qt::QueuedConnection);
      });
      h->addWidget(rm);
      featureForm_->addRow(en.construction ? "Construction" : "Shape", row);
    }
    for (const auto& con : sk->constraints()) {
      auto* row = new QWidget;
      auto* h = new QHBoxLayout(row);
      h->setContentsMargins(0, 0, 0, 0);
      QString refs;
      for (const auto& r : con.refs) refs += (refs.isEmpty() ? "" : ", ") + QString::fromStdString(r);
      QString text = QString("%1 %2 (%3)").arg(QString::fromStdString(con.name), doc::toString(con.type), refs);
      if (con.isDimension())
        if (const auto* p = sk->param(con.name)) text += " = " + QString::fromStdString(p->expression);
      auto* lbl = new QLabel(text);
      lbl->setWordWrap(true);
      h->addWidget(lbl, 1);
      auto* rm = new QToolButton;
      rm->setIcon(Icons::get("edit-delete"));
      rm->setToolTip("Delete this constraint");
      rm->setAutoRaise(true);
      const std::string name = con.name;
      connect(rm, &QToolButton::clicked, this, [this, fid, name] {
        QMetaObject::invokeMethod(this, [this, fid, name] {
          auto* s = dynamic_cast<doc::SketchFeature*>(doc_.feature(fid));
          if (!s) return;
          beginChange(QString("Delete constraint %1").arg(QString::fromStdString(name)));
          static_cast<doc::SketchFeature*>(doc_.feature(fid))->removeConstraint(name);
          recomputeAndRefresh();
        }, Qt::QueuedConnection);
      });
      h->addWidget(rm);
      featureForm_->addRow("Constraint", row);
    }
    if (!sk->constraints().empty() || !sk->solveInfo().message.empty())
      featureForm_->addRow("Solver", new QLabel(sketchStatusText(*sk)));
    if (!inSketch()) {
      auto* editBtn = new QPushButton("Edit Sketch");
      connect(editBtn, &QPushButton::clicked, this, [this, fid] {
        QMetaObject::invokeMethod(this, [this, fid] { editSketch(fid); }, Qt::QueuedConnection);
      });
      featureForm_->addRow(editBtn);
    }
  }
  auto* sup = new QCheckBox("Suppressed");
  sup->setChecked(f->suppressed);
  const std::string supId = f->id();
  connect(sup, &QCheckBox::toggled, this, [this, supId](bool on) {
    QMetaObject::invokeMethod(this, [this, supId, on] { setSuppressed(supId, on); refreshProperties(); }, Qt::QueuedConnection);
  });
  featureForm_->addRow(sup);
  auto* st = new QLabel(QString("Status: %1  (%2 ms)").arg(toString(f->status)).arg(f->lastComputeMs, 0, 'f', 1));
  featureForm_->addRow(st);
  if (!f->error.empty()) {
    auto* err = new QLabel(QString::fromStdString(f->error));
    err->setObjectName("error");
    err->setWordWrap(true);
    featureForm_->addRow(err);
  }
  if (!f->result.body.isNull()) {
    auto* info = new QLabel(QString::fromStdString(kernel::describe(kernel::shapeStats(f->result.body.shape()))));
    info->setObjectName("hint");
    featureForm_->addRow(info);
  }
}

QString MainWindow::selectionText() const {
  QStringList parts;
  for (const auto& r : selection_)
    parts << QString::fromStdString(r.reference.empty() ? r.featureId : r.featureId + " : " + r.reference);
  return parts.join(", ");
}

void MainWindow::onViewportSelection() {
  if (!view_->isReady()) return;
  selection_ = scene_->currentSelection(doc_);
  refreshMeasure();
  if (selection_.empty()) {
    selLabel_->setText("Nothing selected");
    selectionInfo_->setText(QString("<span style='color:#8a8e94'>Click geometry in the viewport. Current mode: <b>%1</b>.</span>")
                              .arg(toString(view_->selectionMode())));
    refreshProperties();
    return;
  }
  selLabel_->setText(QString("Selected: %1").arg(selectionText()));
  QString html;
  for (const auto& r : selection_) {
    html += QString("<b>%1</b><br>").arg(QString::fromStdString(r.featureId));
    if (!r.reference.empty())
      html += QString("Persistent reference:<br><code>%1</code><br>").arg(QString::fromStdString(r.reference).toHtmlEscaped());
  }
  selectionInfo_->setText(html);
  // Context-sensitive: show the feature that created the selected element.
  const auto& r = selection_.front();
  std::string owner = r.reference.empty() ? r.featureId : owningFeature(r.reference);
  if (!doc_.feature(owner)) owner = r.featureId;
  currentFeature_ = owner;
  meshBox_->hide();
  if (imageBox_) imageBox_->hide();
  featureBox_->show();
  refreshProperties();
}

bool MainWindow::importMeshFile(const QString& path, double unitToMm) {
  undo_.record(doc_, "Import mesh");
  std::string err = doc_.importMesh(path.toStdString(), unitToMm);
  if (!err.empty()) {
    undo_.dropLast();
    QMessageBox::warning(this, "Mesh import failed", QString::fromStdString(err));
    return false;
  }
  scene_->rebuild(doc_);
  view_->setSelectionMode(view_->selectionMode());
  refreshProjectTree();
  showMesh(doc_.meshes().back().id);
  statusBar()->showMessage(QString("Imported %1 as mesh reference").arg(QFileInfo(path).fileName()), 5000);
  updateTitle();
  commands_->refreshStates();
  return true;
}

void MainWindow::importMeshDialog() {
  const QString path = QFileDialog::getOpenFileName(this, "Import mesh reference", {}, "Meshes (*.stl *.obj);;All files (*)");
  if (path.isEmpty()) return;
  bool ok = false;
  const QStringList units{"Millimetres", "Centimetres", "Metres", "Inches"};
  const QString u = QInputDialog::getItem(this, "Mesh units", "STL/OBJ files carry no units. The file is in:", units, 0, false, &ok);
  if (!ok) return;
  const double f[] = {1.0, 10.0, 1000.0, 25.4};
  importMeshFile(path, f[units.indexOf(u)]);
}

} // namespace hcad::app
