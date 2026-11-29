#pragma once
#include "app/CommandRegistry.h"
#include "app/OcctViewWidget.h"
#include "app/Preferences.h"
#include "app/UpdateService.h"
#include "app/SceneSync.h"

#include <Graphic3d_Camera.hxx>
#include <gp_Pnt2d.hxx>
#include <Graphic3d_ClipPlane.hxx>
#include "kernel/Measure.h"
#include <functional>
#include "core/Units.h"
#include "document/Document.h"
#include "document/Features.h"
#include "document/Serialization.h"

#include <QElapsedTimer>
#include <QMainWindow>
#include <memory>

class QComboBox;
class QFormLayout;
class QGroupBox;
class QLabel;
class QListWidget;
class QTableWidget;
class QTreeWidget;
class QPlainTextEdit;
class QCheckBox;
class QDockWidget;
class QToolButton;
class QLockFile;
class QMenu;
class QToolBar;

class QDoubleSpinBox;
class QVBoxLayout;
class QFormLayout;
class QGroupBox;
class QCheckBox;
class QComboBox;
class QLabel;
class QDockWidget;

namespace hcad::app {

class CommandPalette;
class SketchMode;
class DragHandle;
class SketchEditor;
class ImageCalibrateTool;
class TimelineWidget;

class MainWindow : public QMainWindow {
  Q_OBJECT
public:
  explicit MainWindow(const Preferences& prefs);
  ~MainWindow() override;

  CommandRegistry& commands() { return *commands_; }
  CommandPalette* palette() { return palette_; }
  UpdateService& updates() { return *updates_; }
  const Preferences& preferences() const { return prefs_; }
  void applyPreferences(const Preferences& p);

  void newEmptyProject(bool confirm = true);
  void openExampleProject();
  // Shows the first-launch welcome if enabled; returns immediately otherwise.
  void maybeShowWelcome();
  void showWelcome();

  doc::Document& document() { return doc_; }
  OcctViewWidget* viewport() { return view_; }
  SceneSync& scene() { return *scene_; }

  // Recomputes the document, rebuilds the scene and restores the selection by
  // persistent reference. Returns the number of restored selection items.
  int recomputeAndRefresh();
  bool importMeshFile(const QString& path, double unitToMm = 1.0);
  void setSelectionMode(SelectionMode m);
  QString selectionText() const;
  const std::vector<SelectionRef>& selection() const { return selection_; }

  // ---- Project files
  bool openProjectFile(const QString& path); // no unsaved-changes prompt
  bool saveProjectTo(const QString& path);
  bool save();
  bool saveAs();
  bool isModified() const;

  // ---- Export (exact CAD bodies only; mesh references are never exported)
  enum class ExportFormat { Stl, Step };
  // Bodies that an export writes: the selected bodies, or every body when
  // nothing is selected. Sketches and mesh references are left out.
  std::vector<std::string> exportBodyIds() const;
  // Returns error text, empty on success. `triangles` gets the STL count.
  QString exportFile(const QString& path, ExportFormat format, int stlQuality = 1, bool ascii = false,
                     int* triangles = nullptr);
  void exportDialog(ExportFormat format);

  // ---- Inspect
  kernel::Measurement measureRefs(const std::vector<SelectionRef>& refs) const;
  // Section view: plane 0 = XY, 1 = XZ, 2 = YZ; `offset` along its normal.
  void setSection(bool on, int plane = 0, double offset = 0, bool flip = false);
  bool sectionOn() const { return sectionOn_; }

  // ---- Reference pictures
  QString importImageFile(const QString& path, kernel::SketchPlane plane, double widthMm = 100);
  QString calibrateImage(const std::string& id, const gp_Pnt2d& a, const gp_Pnt2d& b, double realMm);
  void startImageCalibration(const std::string& id);
  void endImageCalibration(const QString& message);
  bool calibrating() const { return calibrateTool_ != nullptr; }
  void showImage(const std::string& id);
  void deleteImage(const std::string& id);
  QString fmtLength(double mm) const;
  QString projectPath() const { return filePath_; }
  QStringList recentFiles() const;
  // Offers autosaved work of a session that did not end normally. Returns
  // true if something was recovered.
  bool checkRecovery(bool ask = true);
  void autosaveNow();
  QString autosavePath() const;

  // ---- Undo / redo (whole-document snapshots; not timeline steps)
  // Call before every change to the document.
  void beginChange(const QString& label);
  bool undo();
  bool redo();
  doc::UndoStack& undoStack() { return undo_; }

  // ---- Modelling (used by commands, dialogs and tests)
  std::string startSketch(kernel::SketchPlane plane, const std::string& offset = "0 mm");
  // Sketch on a planar face of a body (face given by its persistent name).
  std::string startSketchOnFace(const std::string& bodyId, const std::string& faceRef, std::string* error = nullptr);
  void editSketch(const std::string& id);
  void finishSketch();
  bool inSketch() const;
  SketchEditor* sketchEditor() const { return sketchEdit_; }
  std::string activeSketch() const { return sketchId_; }
  SketchMode* sketchMode() { return sketch_; }
  // Returns the new feature id, or empty with `error` set.
  std::string addRevolve(const std::string& sketchId, doc::RevolveAxis axis, const std::string& angle, doc::ExtrudeOperation op,
                         const std::string& targetId = {}, std::string* error = nullptr);
  std::string addExtrude(const std::string& sketchId, const std::string& distance, doc::ExtrudeOperation op,
                         const std::string& targetId, std::string* error = nullptr);
  // Pulls a planar face of a body out (Join) or pushes it in (Cut).
  std::string addFaceExtrude(const std::string& bodyId, const std::string& faceRef, const std::string& distance,
                             doc::ExtrudeOperation op, std::string* error = nullptr);
  void setSnapStep(double mm);
  // Adds a sketch constraint of the given kind for the current sketch
  // selection (Distance = "Dimension": the kind follows the selection).
  // Returns the constraint name, or empty with `error` set.
  std::string applySketchConstraint(doc::SketchConstraint::Type type, std::string* error = nullptr);
  bool toggleConstruction();
  // Phase 4 / 5 steps (dialog-free, return the new step id or empty with `error`).
  std::string addShell(const std::vector<SelectionRef>& faces, const std::string& thickness, std::string* error = nullptr);
  // The last selected face is the fixed (neutral) face.
  std::string addDraft(const std::vector<SelectionRef>& faces, const std::string& angle, std::string* error = nullptr);
  std::string addSweep(const std::string& profile, const std::string& path, doc::ExtrudeOperation op, const std::string& target,
                       std::string* error = nullptr);
  std::string addLoft(const std::vector<std::string>& sections, bool ruled, doc::ExtrudeOperation op, const std::string& target,
                      std::string* error = nullptr);
  std::string addCombine(const std::string& target, const std::string& tool, doc::ExtrudeOperation op, bool keepTool,
                         std::string* error = nullptr);
  std::string addConstruction(std::unique_ptr<doc::Feature> f, std::string* error = nullptr);
  std::string addPattern(std::unique_ptr<doc::PatternFeature> f, std::string* error = nullptr);
  std::string addMirror(std::unique_ptr<doc::MirrorFeature> f, std::string* error = nullptr);
  std::string startSketchOnPlane(const std::string& planeId, std::string* error = nullptr);
  // Parameter manager actions (undoable). Return error text.
  std::string addParameter(const std::string& name, const std::string& expression, const std::string& comment = {});
  std::string renameParameter(const std::string& from, const std::string& to);
  std::string removeParameter(const std::string& name);
  // Drag arrow for a feature's main length (extrude distance, fillet radius,
  // chamfer distance). Returns false if the feature has none.
  bool attachHandle(const std::string& featureId);
  void detachHandle();
  DragHandle* dragHandle() { return handle_; }
  std::string addEdgeBlend(doc::EdgeBlendFeature::Kind kind, const std::vector<SelectionRef>& edges, const std::string& size,
                           std::string* error = nullptr);
  void setMarker(int activeCount);
  bool deleteFeature(const std::string& id);
  int deleteStepsAfterMarker(bool confirm);
  void setSuppressed(const std::string& id, bool on);
  TimelineWidget* timeline() { return timeline_; }

protected:
  void closeEvent(QCloseEvent* e) override;

private:
  void buildUi();
  void registerCommands();
  void buildMenus();
  void buildToolbars();
  void showShortcuts();
  void showUpdateDialog();
  void showPreferences();
  void restartToUpdate();
  void syncUpdateIndicator();
  void setUnits(LengthUnit u);
  void refreshParameterTable();
  void refreshHistory();
  void refreshProjectTree();
  void refreshProperties();
  void showFeature(const std::string& id);
  void showMesh(const std::string& id);
  void onViewportSelection();
  void onParameterEdited(int row, int column);
  void importMeshDialog();

  bool maybeSave();
  void openDialog();
  void markSaved();
  void updateTitle();
  void addRecent(const QString& path);
  void rebuildRecentMenu();
  void removeAutosave();
  void resetProjectState();
  void refreshTimeline();
  void showFeatureMenu(const std::string& id, const QPoint& globalPos);
  void newSketchDialog();
  void extrudeDialog();
  void revolveDialog();
  void edgeBlendDialog(doc::EdgeBlendFeature::Kind kind);
  // Shows a small modal editor for a just-inserted feature with live
  // preview. Cancel reverts the insertion.
  bool runFeatureEditor(const QString& title, const std::string& featureId, QWidget* extra = nullptr);
  std::string sketchForExtrude() const;
  // First selected planar face of a solid (body id, face name); false if none.
  bool selectedPlanarFace(std::string& bodyId, std::string& faceRef, std::string* why = nullptr) const;
  void faceExtrudeDialog(const std::string& bodyId, const std::string& faceRef);
  std::string insertFeature(std::unique_ptr<doc::Feature> f, const QString& label);

  Preferences prefs_;
  CommandRegistry* commands_ = nullptr;
  CommandPalette* palette_ = nullptr;
  std::unique_ptr<UpdateService> updates_;
  QToolButton* updateBadge_ = nullptr;
  QDockWidget* browserDock_ = nullptr;
  QDockWidget* propsDock_ = nullptr;
  QLabel* navHint_ = nullptr;

  doc::Document doc_;
  OcctViewWidget* view_ = nullptr;
  std::unique_ptr<SceneSync> scene_;
  LengthUnit unit_ = LengthUnit::Millimetre;
  std::string currentFeature_;
  std::vector<SelectionRef> selection_;
  bool updating_ = false;

  QTableWidget* paramTable_ = nullptr;
  QListWidget* history_ = nullptr;
  QTreeWidget* project_ = nullptr;
  QGroupBox* featureBox_ = nullptr;
  QFormLayout* featureForm_ = nullptr;
  QGroupBox* selectionBox_ = nullptr;
  QLabel* selectionInfo_ = nullptr;
  QGroupBox* meshBox_ = nullptr;
  QPlainTextEdit* meshInfo_ = nullptr;

  QLabel* modeLabel_ = nullptr;
  QLabel* selLabel_ = nullptr;
  QLabel* coordLabel_ = nullptr;
  QLabel* unitLabel_ = nullptr;
  QLabel* recomputeLabel_ = nullptr;

  QString filePath_;
  std::string savedState_;
  std::string autosavedState_;
  doc::UndoStack undo_;
  QTimer* autosaveTimer_ = nullptr;
  QString sessionId_;
  std::unique_ptr<QLockFile> sessionLock_;
  QMenu* recentMenu_ = nullptr;

  TimelineWidget* timeline_ = nullptr;
  QDockWidget* timelineDock_ = nullptr;
  SketchMode* sketch_ = nullptr;
  QToolBar* sketchBar_ = nullptr;
  QToolBar* sketchRulesBar_ = nullptr;
  QComboBox* snapBox_ = nullptr;
  std::string sketchId_;
  int sketchSavedActive_ = -1;
  DragHandle* handle_ = nullptr;
  SketchEditor* sketchEdit_ = nullptr;
  void buildInspectDocks();
  void setupSketchDrawing();
  void registerModelCommands();
  void explain(const QString& title, const QString& msg);
  QStringList solidBodies() const;
  QStringList sketchesWithProfiles() const;
  QStringList sketchesWithPaths() const;
  QStringList constructionFeatures(bool planes) const;
  QStringList repeatableSteps() const;
  std::string addStep(std::unique_ptr<doc::Feature> f, const QString& label, const std::string& redirectFrom, std::string* error);
  std::string selectedFaces(const std::vector<SelectionRef>& sel, std::string& body, std::vector<std::string>& faces) const;
  void shellDialog();
  void draftDialog();
  void sweepDialog();
  void loftDialog();
  void combineDialog();
  void constructionPlaneDialog();
  void constructionAxisDialog();
  void patternDialog(bool circular);
  void mirrorDialog();
  void onParameterCellChanged(int row, int column);
  void addParameterRow();
  void removeSelectedParameter();
  void registerSketchCommands();
  void buildSketchConstraintBar(QToolBar* bar);
  void refreshSketchStatus();
  QString sketchStatusText(const doc::SketchFeature& s) const;
  std::string chainFirst_, chainLast_; // line chain being drawn
  QLabel* dofLabel_ = nullptr;
  void refreshMeasure();
  void clearMeasureGraphics();
  QDockWidget* measureDock_ = nullptr;
  QDockWidget* sectionDock_ = nullptr;
  QLabel* measureText_ = nullptr;
  QComboBox* sectionPlaneBox_ = nullptr;
  QDoubleSpinBox* sectionOffset_ = nullptr;
  QCheckBox* sectionFlip_ = nullptr;
  std::vector<Handle(AIS_InteractiveObject)> measureGraphics_;
  Handle(Graphic3d_ClipPlane) sectionPlane_;
  bool sectionOn_ = false;
  void refreshScene();
  void importImageDialog();
  void buildImageBox(QVBoxLayout* pv);
  void editImage(const std::string& id, const QString& what, const std::function<void(doc::ReferenceImage&)>& change);
  QGroupBox* imageBox_ = nullptr;
  QFormLayout* imageForm_ = nullptr;
  std::string currentImage_;
  QString lastImageEdit_;
  QElapsedTimer imageEditClock_;
  ImageCalibrateTool* calibrateTool_ = nullptr; // owned; see endImageCalibration
  void destroyCalibrationTool();
  std::string handleFeature_, handleKey_;
  std::function<void(const QString&)> handleSync_; // updates the editor's text field
  bool handleGeometry(const std::string& featureId, gp_Pnt& base, gp_Dir& dir, std::string& key, double& min) const;
  void refreshHandle();
  Handle(Graphic3d_Camera) sketchCamera_; // view before the sketch, restored after it
};

} // namespace hcad::app
