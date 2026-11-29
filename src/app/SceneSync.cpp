#include "app/SceneSync.h"
#include "app/OcctViewWidget.h"
#include "kernel/MeshBridge.h"
#include "kernel/Nurbs.h"
#include "document/Features.h"

#include <AIS_PointCloud.hxx>
#include <BRepBuilderAPI_MakeEdge.hxx>
#include <BRepBuilderAPI_MakeFace.hxx>
#include <gp_Lin.hxx>
#include <Graphic3d_AspectFillArea3d.hxx>
#include <Graphic3d_Texture2Dmanual.hxx>
#include <Image_PixMap.hxx>
#include <Standard_Failure.hxx>
#include <TopoDS_Edge.hxx>
#include <TopoDS_Face.hxx>
#include <gp_Pln.hxx>
#include <QImage>
#include <algorithm>
#include <cstring>
#include <AIS_Triangulation.hxx>
#include <Graphic3d_ArrayOfPoints.hxx>
#include <Graphic3d_MaterialAspect.hxx>
#include <Prs3d_Drawer.hxx>
#include <Prs3d_LineAspect.hxx>
#include <Prs3d_PointAspect.hxx>
#include <Prs3d_ShadingAspect.hxx>
#include <SelectMgr_Selection.hxx>
#include <SelectMgr_SensitiveEntity.hxx>
#include <StdSelect_BRepOwner.hxx>
#include <TopAbs.hxx>

namespace hcad::app {

static Quantity_Color rgb(int r, int g, int b) {
  return Quantity_Color(r / 255.0, g / 255.0, b / 255.0, Quantity_TOC_sRGB);
}

void SceneSync::rebuild(const doc::Document& doc) {
  auto ctx = view_->context();
  // Rebuild without showing a half-built frame (the model would blink).
  view_->beginBatch();
  ctx->RemoveAll(false);
  view_->clearHelpers();
  view_->setViewCubeVisible(view_->viewCubeVisible()); // re-add overlays
  view_->setAxesVisible(view_->axesVisible());
  owners_.clear();
  bodies_.clear();

  for (const doc::Feature* f : doc.tipFeatures()) {
    if (const auto* sk = dynamic_cast<const doc::SketchFeature*>(f); sk && !sk->suppressed) {
      // Lines and arcs that do not close a profile (solid) and construction
      // geometry (dashed). Picking them is done by the sketch editor.
      const bool active = f->id() == activeSketch_;
      auto showCurves = [&](const TopoDS_Shape& s, Aspect_TypeOfLine type, const Quantity_Color& c) {
        if (s.IsNull()) return;
        Handle(AIS_Shape) w = new AIS_Shape(s);
        w->SetColor(c);
        w->Attributes()->SetWireAspect(new Prs3d_LineAspect(c, type, 2.0));
        w->Attributes()->SetLineAspect(new Prs3d_LineAspect(c, type, 2.0));
        view_->markHelper(w);
        ctx->Display(w, AIS_WireFrame, -1, false);
        ctx->Deactivate(w);
        if (active) ctx->SetZLayer(w, Graphic3d_ZLayerId_Topmost);
      };
      try {
        showCurves(sk->openCurves(), Aspect_TOL_SOLID, rgb(120, 180, 255));
        showCurves(sk->constructionCurves(), Aspect_TOL_DASH, rgb(150, 160, 175));
      } catch (const Standard_Failure&) {
      }
    }
    if ((f->result.plane || f->result.axis) && !f->suppressed) {
      // Construction geometry: a see-through square / a dashed line. Picked
      // as a whole (sketch on a plane, mirror about it, pattern about an axis).
      TopoDS_Shape s;
      try {
        if (f->result.plane) {
          const gp_Pln pln(*f->result.plane);
          s = BRepBuilderAPI_MakeFace(pln, -40, 40, -40, 40).Face();
        } else {
          const gp_Ax1& a = *f->result.axis;
          s = BRepBuilderAPI_MakeEdge(gp_Lin(a), -60, 60).Edge();
        }
      } catch (const Standard_Failure&) {
      }
      if (!s.IsNull()) {
        Handle(AIS_Shape) ais = new AIS_Shape(s);
        const Quantity_Color c = rgb(235, 170, 80);
        ais->SetColor(c);
        if (f->result.plane) {
          ais->SetTransparency(0.82);
          ais->Attributes()->SetFaceBoundaryDraw(true);
          ais->Attributes()->SetFaceBoundaryAspect(new Prs3d_LineAspect(c, Aspect_TOL_DASH, 1.5));
        } else {
          ais->Attributes()->SetWireAspect(new Prs3d_LineAspect(c, Aspect_TOL_DOTDASH, 2.0));
          ais->Attributes()->SetLineAspect(new Prs3d_LineAspect(c, Aspect_TOL_DOTDASH, 2.0));
        }
        ctx->Display(ais, f->result.plane ? AIS_Shaded : AIS_WireFrame, 0, false);
        owners_[ais.get()] = f->id();
        bodies_[f->id()] = ais;
        view_->activateSelectionMode(ais);
      }
    }
    if (f->result.body.isNull()) continue;
    Handle(AIS_Shape) ais = new AIS_Shape(f->result.body.shape());
    const bool isSurface = f->result.nurbs.has_value();
    const bool isSketch = dynamic_cast<const doc::SketchFeature*>(f) != nullptr;
    ais->SetMaterial(Graphic3d_MaterialAspect(Graphic3d_NameOfMaterial_Satin));
    ais->SetColor(isSurface ? rgb(110, 175, 150) : isSketch ? rgb(90, 150, 230) : rgb(178, 182, 190));
    if (isSketch) {
      // Sketch profiles: translucent blue faces with clear outlines.
      ais->SetTransparency(0.55);
      ais->Attributes()->SetFaceBoundaryDraw(true);
      ais->Attributes()->SetFaceBoundaryAspect(new Prs3d_LineAspect(rgb(120, 180, 255), Aspect_TOL_SOLID, 2.0));
    }
    if (isSurface) {
      // Show both sides of an open sheet clearly.
      ais->Attributes()->SetFaceBoundaryDraw(true);
    }
    // Display with mode 0 so the object is registered with the selector;
    // displaying with -1 and activating later leaves sub-shape modes unpickable
    // (observed with OCCT 7.6).
    if (!clip_.IsNull() && !isSketch) ais->AddClipPlane(clip_);
    ctx->Display(ais, AIS_Shaded, 0, false);
    if (isSketch && f->id() == activeSketch_) ctx->SetZLayer(ais, Graphic3d_ZLayerId_Topmost);
    owners_[ais.get()] = f->id();
    bodies_[f->id()] = ais;
    view_->activateSelectionMode(ais);

    if (isSurface) {
      // Control cage (polygon) and control points: display helpers.
      const auto& def = *f->result.nurbs;
      Handle(AIS_Shape) cage = new AIS_Shape(kernel::controlCage(def));
      cage->SetColor(rgb(240, 200, 90));
      cage->SetWidth(1.0);
      cage->Attributes()->SetLineAspect(new Prs3d_LineAspect(rgb(240, 200, 90), Aspect_TOL_SOLID, 1.0));
      cage->Attributes()->SetWireAspect(new Prs3d_LineAspect(rgb(240, 200, 90), Aspect_TOL_SOLID, 1.0));
      cage->Attributes()->SetPointAspect(new Prs3d_PointAspect(Aspect_TOM_EMPTY, rgb(240, 200, 90), 0.1));
      view_->markHelper(cage);
      ctx->Display(cage, AIS_WireFrame, -1, false);
      ctx->Deactivate(cage);

      Handle(Graphic3d_ArrayOfPoints) pts = new Graphic3d_ArrayOfPoints(static_cast<int>(def.poles.size()));
      for (const auto& p : def.poles) pts->AddVertex(p);
      Handle(AIS_PointCloud) cloud = new AIS_PointCloud();
      cloud->SetPoints(pts);
      cloud->SetColor(rgb(255, 215, 110));
      cloud->Attributes()->SetPointAspect(new Prs3d_PointAspect(Aspect_TOM_O_POINT, rgb(255, 215, 110), 2.0));
      view_->markHelper(cloud);
      ctx->Display(cloud, AIS_PointCloud::DM_Points, -1, false);
      ctx->Deactivate(cloud);
    }
  }

  for (const auto& m : doc.meshes()) {
    if (!m.visible) continue;
    Handle(AIS_Triangulation) tri = new AIS_Triangulation(kernel::toPolyTriangulation(*m.mesh));
    // AIS_Triangulation reads the shading aspect directly; SetColor() alone
    // has no effect on it. Violet = reference mesh (never CAD geometry).
    Handle(Prs3d_ShadingAspect) shade = new Prs3d_ShadingAspect();
    Graphic3d_MaterialAspect meshMat(Graphic3d_NameOfMaterial_Plastified);
    meshMat.SetColor(rgb(150, 120, 210));
    shade->SetMaterial(meshMat);
    shade->SetColor(rgb(150, 120, 210));
    shade->SetTransparency(meshTransparent_ ? 0.6f : 0.0f); // opaque by default (owner request)
    tri->Attributes()->SetShadingAspect(shade);
    if (!clip_.IsNull()) tri->AddClipPlane(clip_);
    view_->markHelper(tri); // reference meshes are not CAD-selectable in Phase 0
    ctx->Display(tri, 0, -1, false);
    ctx->Deactivate(tri);
    owners_[tri.get()] = m.id;
  }
  for (const auto& im : doc.images()) {
    if (!im.visible || !im.data) continue;
    Handle(Image_PixMap) pix = pixmapFor(im);
    if (pix.IsNull()) continue;
    const double w = im.width, h = im.height();
    const gp_Ax3 frame = kernel::sketchFrame(im.plane, im.offset);
    TopoDS_Face face;
    try {
      face = BRepBuilderAPI_MakeFace(gp_Pln(frame), im.centerU - w / 2, im.centerU + w / 2, im.centerV - h / 2, im.centerV + h / 2).Face();
    } catch (const Standard_Failure&) {
      continue;
    }
    Handle(AIS_Shape) ais = new AIS_Shape(face);
    ais->SetColor(Quantity_NOC_WHITE);
    ais->Attributes()->SetupOwnShadingAspect();
    Handle(Graphic3d_AspectFillArea3d) asp = ais->Attributes()->ShadingAspect()->Aspect();
    Handle(Graphic3d_Texture2Dmanual) tex = new Graphic3d_Texture2Dmanual(pix);
    tex->EnableModulate();
    asp->SetTextureMap(tex);
    asp->SetTextureMapOn();
    asp->SetShadingModel(Graphic3d_TypeOfShadingModel_Unlit);
    asp->SetPolygonOffsets(Aspect_POM_Fill, 1.0f, 2.0f); // stays behind sketches drawn on the same plane
    ais->SetTransparency(1.0 - std::clamp(im.opacity, 0.0, 1.0));
    view_->markHelper(ais); // a picture is never CAD geometry
    ctx->Display(ais, AIS_Shaded, -1, false);
    ctx->Deactivate(ais);
  }
  view_->redraw();
  view_->endBatch();
}

Handle(Image_PixMap) SceneSync::pixmapFor(const doc::ReferenceImage& im) {
  auto it = pixmaps_.find(im.data.get());
  if (it != pixmaps_.end()) return it->second.second;
  QImage q = QImage::fromData(im.data->data(), static_cast<int>(im.data->size()));
  Handle(Image_PixMap) pix;
  if (!q.isNull()) {
    if (q.width() > 4096 || q.height() > 4096) q = q.scaled(4096, 4096, Qt::KeepAspectRatio, Qt::SmoothTransformation);
    // Row order as in the file; OCCT maps texture row 0 to the face's top.
    q = q.convertToFormat(QImage::Format_RGBA8888);
    pix = new Image_PixMap();
    if (pix->InitTrash(Image_Format_RGBA, q.width(), q.height())) {
      for (int y = 0; y < q.height(); ++y) std::memcpy(pix->ChangeRow(y), q.constScanLine(y), static_cast<size_t>(q.width()) * 4);
    } else {
      pix.Nullify();
    }
  }
  pixmaps_[im.data.get()] = {im.data, pix}; // keeps the bytes alive, so the key stays unique
  return pix;
}

const std::string* SceneSync::featureOf(const Handle(AIS_InteractiveObject)& obj) const {
  auto it = owners_.find(obj.get());
  return it == owners_.end() ? nullptr : &it->second;
}

Handle(AIS_Shape) SceneSync::bodyPresentation(const std::string& id) const {
  auto it = bodies_.find(id);
  return it == bodies_.end() ? Handle(AIS_Shape)() : it->second;
}

std::vector<SelectionRef> SceneSync::currentSelection(const doc::Document& doc) const {
  std::vector<SelectionRef> out;
  auto ctx = view_->context();
  for (ctx->InitSelected(); ctx->MoreSelected(); ctx->NextSelected()) {
    const std::string* fid = featureOf(ctx->SelectedInteractive());
    if (!fid) continue;
    SelectionRef ref{*fid, {}};
    if (view_->selectionMode() != SelectionMode::Object && ctx->HasSelectedShape()) {
      const doc::Feature* f = doc.feature(*fid);
      if (f && !f->result.body.isNull()) { // construction planes / axes are picked whole
        auto name = f->result.body.nameOf(ctx->SelectedShape());
        ref.reference = name ? *name : std::string("<unnamed ") + TopAbs::ShapeTypeToString(ctx->SelectedShape().ShapeType()) + ">";
      }
    }
    out.push_back(ref);
  }
  return out;
}

int SceneSync::restoreSelection(const doc::Document& doc, const std::vector<SelectionRef>& refs) {
  auto ctx = view_->context();
  ctx->ClearSelected(false);
  int restored = 0;
  for (const auto& r : refs) {
    Handle(AIS_Shape) ais = bodyPresentation(r.featureId);
    const doc::Feature* f = doc.feature(r.featureId);
    if (ais.IsNull() || !f) continue;
    if (r.reference.empty()) {
      ctx->AddOrRemoveSelected(ais, false);
      ++restored;
      continue;
    }
    auto target = f->result.body.resolve(r.reference);
    if (!target) continue;
    const int mode = AIS_Shape::SelectionMode(target->ShapeType());
    if (!ais->HasSelection(mode)) continue;
    const Handle(SelectMgr_Selection)& sel = ais->Selection(mode);
    for (const auto& entity : sel->Entities()) {
      Handle(StdSelect_BRepOwner) owner = Handle(StdSelect_BRepOwner)::DownCast(entity->BaseSensitive()->OwnerId());
      if (!owner.IsNull() && owner->Shape().IsSame(*target)) {
        ctx->AddOrRemoveSelected(owner, false);
        ++restored;
        break;
      }
    }
  }
  view_->redraw();
  return restored;
}

} // namespace hcad::app
