#include "kernel/Export.h"

#include <BRepBuilderAPI_Copy.hxx>
#include <BRepMesh_IncrementalMesh.hxx>
#include <BRepTools.hxx>
#include <BRep_Tool.hxx>
#include <IFSelect_ReturnStatus.hxx>
#include <Interface_Static.hxx>
#include <Poly_Triangulation.hxx>
#include <STEPControl_Writer.hxx>
#include <Standard_Failure.hxx>
#include <StlAPI_Writer.hxx>
#include <TopExp_Explorer.hxx>
#include <TopoDS.hxx>

#include <cmath>

namespace hcad::kernel {

StlTolerance stlTolerance(StlQuality q) {
  switch (q) {
  case StlQuality::Low: return {0.2, 30};
  case StlQuality::High: return {0.01, 6};
  case StlQuality::Medium: break;
  }
  return {0.05, 15};
}

const char* toString(StlQuality q) {
  switch (q) {
  case StlQuality::Low: return "Low";
  case StlQuality::High: return "High";
  case StlQuality::Medium: break;
  }
  return "Medium";
}

std::string exportStl(const TopoDS_Shape& shapeIn, const std::string& path, StlQuality quality, bool ascii, int* triangles) {
  if (shapeIn.IsNull()) return "Nothing to export";
  try {
    // Mesh a copy so the export tolerance does not change the triangulation
    // the viewport uses.
    TopoDS_Shape shape = BRepBuilderAPI_Copy(shapeIn, true, false).Shape();
    BRepTools::Clean(shape);
    const StlTolerance t = stlTolerance(quality);
    BRepMesh_IncrementalMesh mesh(shape, t.linear, false, t.angular * M_PI / 180.0, true);
    if (!mesh.IsDone()) return "Could not mesh the model";
    int count = 0;
    for (TopExp_Explorer ex(shape, TopAbs_FACE); ex.More(); ex.Next()) {
      TopLoc_Location loc;
      Handle(Poly_Triangulation) tri = BRep_Tool::Triangulation(TopoDS::Face(ex.Current()), loc);
      if (tri.IsNull()) return "A face could not be meshed";
      count += tri->NbTriangles();
    }
    if (count == 0) return "The model has no faces to export";
    StlAPI_Writer w;
    w.ASCIIMode() = ascii;
    if (!w.Write(shape, path.c_str())) return "Could not write " + path;
    if (triangles) *triangles = count;
    return {};
  } catch (const Standard_Failure& e) {
    return std::string("Kernel exception: ") + e.GetMessageString();
  }
}

std::string exportStep(const TopoDS_Shape& shape, const std::string& path) {
  if (shape.IsNull()) return "Nothing to export";
  try {
    STEPControl_Writer w;
    Interface_Static::SetCVal("write.step.unit", "MM");
    Interface_Static::SetCVal("write.step.schema", "AP214IS");
    if (w.Transfer(shape, STEPControl_AsIs) != IFSelect_RetDone) return "Could not convert the model to STEP";
    if (w.Write(path.c_str()) != IFSelect_RetDone) return "Could not write " + path;
    return {};
  } catch (const Standard_Failure& e) {
    return std::string("Kernel exception: ") + e.GetMessageString();
  }
}

} // namespace hcad::kernel
