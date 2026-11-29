#pragma once
#include <TopoDS_Shape.hxx>
#include <gp_Pnt.hxx>

#include <string>
#include <utility>
#include <vector>

namespace hcad::kernel {

// Result of measuring one or two picked shapes (vertex, edge, face, body).
//   one shape:  vertex position, edge length (+ radius), face area
//               (+ radius / normal), body volume and area
//   two shapes: minimum distance with its two points and X/Y/Z parts, and
//               the angle between two flat faces or two straight edges
struct Measurement {
  std::string error;           // empty on success
  std::vector<std::pair<std::string, std::string>> rows; // label, value (mm, mm2, mm3, deg)
  bool hasDistance = false;
  double distance = 0;
  gp_Pnt p1, p2;               // closest points (two shapes)
  bool hasAngle = false;
  double angleDeg = 0;
  bool ok() const { return error.empty(); }
};

Measurement measure(const std::vector<TopoDS_Shape>& shapes);

} // namespace hcad::kernel
