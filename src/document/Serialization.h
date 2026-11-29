#pragma once
#include "document/Document.h"

#include <filesystem>
#include <string>
#include <vector>

namespace hcad::doc {

// .hcad project files: UTF-8 JSON. Feature parameters are stored as their
// expressions, so a loaded project recomputes exactly like the saved one.
// Imported meshes are embedded (base64) so a project never depends on the
// original STL/OBJ still being on disk.
constexpr int kProjectFormatVersion = 4; // 2: sketches on faces, face extrude; 3: revolve, extrude extent, reference images;
                                         // 4: sketch lines, arcs, constraints; shell, draft, sweep, loft, patterns, mirror, planes, axes

// Returns the project as JSON text. Without meshes the text is a compact
// fingerprint of the editable state (used for undo and "unsaved changes").
std::string toJsonText(const Document& doc, bool includeMeshes, const std::string& appVersion = {});
// Replaces `doc` with the parsed project. Returns error text (doc unchanged
// on error).
std::string fromJsonText(Document& doc, const std::string& text);

// Everything that defines a step (type, inputs, references, expressions) as
// text; used to skip recomputing steps that did not change.
std::string featureFingerprint(const Feature& f);

// Atomic save: writes a temporary file next to `path`, then renames it.
std::string saveProject(const Document& doc, const std::filesystem::path& path, const std::string& appVersion);
std::string loadProject(Document& doc, const std::filesystem::path& path);

// Undo/redo by whole-document snapshots. Mesh data is shared, not copied.
struct DocumentSnapshot {
  std::string json; // without meshes
  std::vector<MeshReference> meshes;
  std::vector<ReferenceImage> images;
  std::string label;
};
DocumentSnapshot takeSnapshot(const Document& doc, std::string label = {});
std::string restoreSnapshot(Document& doc, const DocumentSnapshot& s);

class UndoStack {
public:
  explicit UndoStack(size_t limit = 200) : limit_(limit) {}
  // Call *before* changing the document. Clears the redo list.
  void record(const Document& before, std::string label);
  bool canUndo() const { return !undo_.empty(); }
  size_t undoCount() const { return undo_.size(); }
  bool canRedo() const { return !redo_.empty(); }
  std::string undoLabel() const { return undo_.empty() ? std::string() : undo_.back().label; }
  std::string redoLabel() const { return redo_.empty() ? std::string() : redo_.back().label; }
  bool undo(Document& doc);
  bool redo(Document& doc);
  void clear() { undo_.clear(); redo_.clear(); }
  // Forgets the last record (the change it announced did not happen).
  void dropLast() { if (!undo_.empty()) undo_.pop_back(); }
  // Restores the last record without offering it for redo (a cancelled
  // operation).
  bool revertLast(Document& doc);

private:
  size_t limit_;
  std::vector<DocumentSnapshot> undo_, redo_;
};

} // namespace hcad::doc
