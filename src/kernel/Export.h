#pragma once
#include <TopoDS_Shape.hxx>

#include <string>

namespace hcad::kernel {

// Mesh density for STL export. The tolerances are absolute (mm) and
// angular (degrees); smaller gives smoother curved surfaces and bigger files.
enum class StlQuality { Low, Medium, High };
struct StlTolerance {
  double linear;  // mm
  double angular; // degrees
};
StlTolerance stlTolerance(StlQuality q);
const char* toString(StlQuality q);

// Writes the shape as STL (binary unless `ascii`). Units: mm.
// Returns an error message, empty on success. `triangles` gets the count.
std::string exportStl(const TopoDS_Shape& shape, const std::string& pathUtf8, StlQuality quality, bool ascii = false,
                      int* triangles = nullptr);

// Writes the shape as STEP AP214 in millimetres. Exact B-Rep (no mesh).
std::string exportStep(const TopoDS_Shape& shape, const std::string& pathUtf8);

} // namespace hcad::kernel
