#pragma once
#include <Graphic3d_ClipPlane.hxx>
#include <Image_PixMap.hxx>
#include "document/Document.h"

#include <AIS_InteractiveObject.hxx>
#include <AIS_Shape.hxx>

#include <map>
#include <optional>
#include <string>
#include <vector>

namespace hcad::app {

class OcctViewWidget;

// A selected element expressed in persistent, document-level terms.
struct SelectionRef {
  std::string featureId; // feature that owns the displayed body
  std::string reference; // persistent sub-shape name, or empty for whole object
};

// Mirrors the document into AIS presentations. Rebuilt after every recompute.
class SceneSync {
public:
  explicit SceneSync(OcctViewWidget* view) : view_(view) {}

  void rebuild(const doc::Document& doc);

  // Current viewer selection converted into persistent references.
  std::vector<SelectionRef> currentSelection(const doc::Document& doc) const;
  // Re-selects persistent references after a recompute. Returns the number of
  // references that could be resolved.
  int restoreSelection(const doc::Document& doc, const std::vector<SelectionRef>& refs);

  const std::string* featureOf(const Handle(AIS_InteractiveObject)& obj) const;
  Handle(AIS_Shape) bodyPresentation(const std::string& featureId) const;

  // The sketch being edited is drawn on top of the model.
  void setActiveSketch(std::string id) { activeSketch_ = std::move(id); }

  // Imported meshes are opaque unless the user asks for see-through.
  void setMeshTransparent(bool on) { meshTransparent_ = on; }
  bool meshTransparent() const { return meshTransparent_; }

  // Section view: clips bodies and meshes (not sketches or helpers).
  void setClipPlane(const Handle(Graphic3d_ClipPlane)& p) { clip_ = p; }

private:
  OcctViewWidget* view_;
  std::map<const AIS_InteractiveObject*, std::string> owners_;
  std::map<std::string, Handle(AIS_Shape)> bodies_;
  bool meshTransparent_ = false;
  std::string activeSketch_;
  Handle(Graphic3d_ClipPlane) clip_;
  Handle(Image_PixMap) pixmapFor(const doc::ReferenceImage& im);
  std::map<const void*, std::pair<std::shared_ptr<const std::vector<unsigned char>>, Handle(Image_PixMap)>> pixmaps_;
};

} // namespace hcad::app
