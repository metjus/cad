#include "kernel/Measure.h"

#include <BRepPrimAPI_MakeBox.hxx>
#include <BRepPrimAPI_MakeCylinder.hxx>
#include <TopExp.hxx>
#include <TopTools_IndexedMapOfShape.hxx>
#include <TopoDS.hxx>
#include <BRepAdaptor_Surface.hxx>
#include <gtest/gtest.h>

using namespace hcad::kernel;

namespace {
std::string row(const Measurement& m, const std::string& label) {
  for (const auto& [l, v] : m.rows)
    if (l == label) return v;
  return {};
}
// Planar face of a box with the given outward normal.
TopoDS_Shape boxFace(const TopoDS_Shape& box, const gp_Dir& n) {
  TopTools_IndexedMapOfShape faces;
  TopExp::MapShapes(box, TopAbs_FACE, faces);
  for (int i = 1; i <= faces.Extent(); ++i) {
    BRepAdaptor_Surface s(TopoDS::Face(faces(i)));
    gp_Dir d = s.Plane().Axis().Direction();
    if (faces(i).Orientation() == TopAbs_REVERSED) d.Reverse();
    if (d.IsEqual(n, 1e-9)) return faces(i);
  }
  return {};
}
} // namespace

TEST(Measure, SingleItems) {
  const TopoDS_Shape box = BRepPrimAPI_MakeBox(10, 20, 30).Shape();
  auto m = measure({box});
  ASSERT_TRUE(m.ok()) << m.error;
  EXPECT_EQ(row(m, "Volume"), "6000.000 mm\xc2\xb3");
  m = measure({boxFace(box, gp::DZ())});
  EXPECT_EQ(row(m, "Area"), "200.000 mm\xc2\xb2");
  EXPECT_EQ(row(m, "Normal"), "0.000, 0.000, 1.000");
  const TopoDS_Shape cyl = BRepPrimAPI_MakeCylinder(5, 10).Shape();
  TopTools_IndexedMapOfShape edges;
  TopExp::MapShapes(cyl, TopAbs_EDGE, edges);
  bool sawCircle = false;
  for (int i = 1; i <= edges.Extent(); ++i) {
    auto e = measure({edges(i)});
    if (!row(e, "Radius").empty()) {
      sawCircle = true;
      EXPECT_EQ(row(e, "Diameter"), "10.000 mm");
    }
  }
  EXPECT_TRUE(sawCircle);
  EXPECT_FALSE(measure({}).ok());
}

TEST(Measure, DistanceAndAngle) {
  const TopoDS_Shape box = BRepPrimAPI_MakeBox(10, 20, 30).Shape();
  auto m = measure({boxFace(box, gp::DZ()), boxFace(box, -gp::DZ())});
  ASSERT_TRUE(m.ok()) << m.error;
  ASSERT_TRUE(m.hasDistance);
  EXPECT_NEAR(m.distance, 30, 1e-9);
  EXPECT_EQ(row(m, "\xce\x94Z"), "30.000 mm");
  ASSERT_TRUE(m.hasAngle);
  EXPECT_NEAR(m.angleDeg, 180, 1e-9); // opposite faces
  m = measure({boxFace(box, gp::DZ()), boxFace(box, gp::DX())});
  EXPECT_NEAR(m.distance, 0, 1e-9); // they share an edge
  EXPECT_NEAR(m.angleDeg, 90, 1e-9);
  const TopoDS_Shape other = BRepPrimAPI_MakeBox(gp_Pnt(15, 0, 0), 5, 5, 5).Shape();
  m = measure({box, other});
  EXPECT_NEAR(m.distance, 5, 1e-9);
  EXPECT_FALSE(m.hasAngle);
}
