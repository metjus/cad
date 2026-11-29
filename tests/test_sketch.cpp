// Sketch profiles -> faces -> extrude -> boolean, with persistent names.
#include "kernel/Primitives.h"
#include "kernel/ShapeInfo.h"
#include "kernel/Sketch.h"

#include <BRepGProp.hxx>
#include <GProp_GProps.hxx>
#include <TopExp.hxx>
#include <TopTools_IndexedMapOfShape.hxx>
#include <TopoDS.hxx>
#include <gtest/gtest.h>

using namespace hcad;
using kernel::Profile2D;
using kernel::SketchPlane;

static Profile2D rect(const std::string& name, double x, double y, double w, double h) {
  Profile2D p;
  p.name = name;
  p.points = {{x, y}, {x + w, y}, {x + w, y + h}, {x, y + h}};
  return p;
}

static Profile2D circle(const std::string& name, double x, double y, double d) {
  Profile2D p;
  p.name = name;
  p.kind = Profile2D::Kind::Circle;
  p.center = gp_Pnt2d(x, y);
  p.radius = d / 2;
  return p;
}

static double volume(const TopoDS_Shape& s) {
  GProp_GProps g;
  BRepGProp::VolumeProperties(s, g);
  return g.Mass();
}

static double area(const TopoDS_Shape& s) {
  GProp_GProps g;
  BRepGProp::SurfaceProperties(s, g);
  return g.Mass();
}

static gp_Pnt centre(const TopoDS_Shape& s) {
  GProp_GProps g;
  BRepGProp::SurfaceProperties(s, g);
  return g.CentreOfMass();
}

TEST(Sketch, PlaneFramesReadNaturally) {
  // XZ (front): u = X, v = Z. YZ (right): u = Y, v = Z.
  auto f = kernel::sketchFrame(SketchPlane::XZ, 0);
  EXPECT_NEAR(f.YDirection().Z(), 1.0, 1e-12);
  auto r = kernel::sketchFrame(SketchPlane::YZ, 5);
  EXPECT_NEAR(r.XDirection().Y(), 1.0, 1e-12);
  EXPECT_NEAR(r.YDirection().Z(), 1.0, 1e-12);
  EXPECT_NEAR(r.Location().X(), 5.0, 1e-12);
}

TEST(Sketch, RectangleWithHole) {
  auto r = kernel::makeSketchFaces(SketchPlane::XY, 0, {rect("R1", 0, 0, 40, 20), circle("C1", 20, 10, 8)}, "S1");
  ASSERT_TRUE(r.ok()) << r.error;
  auto face = r.shape.resolve("S1.R1");
  ASSERT_TRUE(face);
  EXPECT_NEAR(area(*face), 800 - M_PI * 16, 1e-6);
  EXPECT_FALSE(r.shape.resolve("S1.C1")); // a hole, not a face
  EXPECT_TRUE(r.shape.resolve("R1.3"));
  EXPECT_TRUE(r.shape.resolve("C1.1"));
}

TEST(Sketch, ClockwiseProfilesWork) {
  Profile2D p;
  p.name = "L1";
  p.points = {{0, 0}, {0, 10}, {10, 10}, {10, 0}};
  auto r = kernel::makeSketchFaces(SketchPlane::XY, 0, {p}, "S");
  ASSERT_TRUE(r.ok()) << r.error;
  auto e = kernel::extrudeFaces(r.shape, gp::DZ(), 5, "E");
  ASSERT_TRUE(e.ok()) << e.error;
  EXPECT_NEAR(volume(e.shape.shape()), 500, 1e-6);
}

TEST(Sketch, RejectsBadProfiles) {
  Profile2D bow;
  bow.name = "L1";
  bow.points = {{0, 0}, {10, 10}, {10, 0}, {0, 10}};
  EXPECT_FALSE(kernel::makeSketchFaces(SketchPlane::XY, 0, {bow}, "S").ok());
  EXPECT_FALSE(kernel::makeSketchFaces(SketchPlane::XY, 0, {circle("C1", 0, 0, 0)}, "S").ok());
  EXPECT_FALSE(kernel::makeSketchFaces(SketchPlane::XY, 0, {}, "S").ok());
}

TEST(Sketch, ExtrudeNamesEveryFace) {
  auto s = kernel::makeSketchFaces(SketchPlane::XY, 0, {rect("R1", 0, 0, 40, 20), circle("C1", 20, 10, 8)}, "S1");
  ASSERT_TRUE(s.ok());
  auto e = kernel::extrudeFaces(s.shape, gp::DZ(), 10, "Extrude1");
  ASSERT_TRUE(e.ok()) << e.error;
  EXPECT_EQ(e.shape.unnamedFaceCount(), 0u);
  EXPECT_NEAR(volume(e.shape.shape()), (800 - M_PI * 16) * 10, 1e-4);
  EXPECT_NEAR(centre(*e.shape.resolve("Extrude1.End.R1")).Z(), 10, 1e-9);
  EXPECT_NEAR(centre(*e.shape.resolve("Extrude1.Start.R1")).Z(), 0, 1e-9);
  EXPECT_NEAR(centre(*e.shape.resolve("Extrude1.R1.1")).Y(), 0, 1e-9); // side from (0,0) to (40,0)
  EXPECT_TRUE(e.shape.resolve("Extrude1.C1.1"));
  EXPECT_TRUE(e.shape.resolve("Edge(Extrude1.End.R1|Extrude1.R1.1)"));
}

TEST(Sketch, NegativeDistanceGoesBelowThePlane) {
  auto s = kernel::makeSketchFaces(SketchPlane::XZ, 0, {rect("R1", 0, 0, 10, 10)}, "S");
  auto e = kernel::extrudeFaces(s.shape, kernel::sketchFrame(SketchPlane::XZ, 0).Direction(), -4, "E");
  ASSERT_TRUE(e.ok()) << e.error;
  // XZ normal is -Y, so a negative distance extrudes towards +Y.
  EXPECT_NEAR(centre(*e.shape.resolve("E.End.R1")).Y(), 4, 1e-9);
}

TEST(Sketch, ChamferedEdgeSurvivesWidthChange) {
  const std::string edge = "Edge(Extrude1.End.R1|Extrude1.R1.1)";
  for (double w : {40.0, 70.0}) {
    auto s = kernel::makeSketchFaces(SketchPlane::XY, 0, {rect("R1", 0, 0, w, 20)}, "S1");
    auto e = kernel::extrudeFaces(s.shape, gp::DZ(), 10, "Extrude1");
    ASSERT_TRUE(e.ok());
    auto c = kernel::chamferEdges(e.shape, {edge}, 2, "Chamfer1");
    ASSERT_TRUE(c.ok()) << c.error;
    EXPECT_NEAR(volume(c.shape.shape()), w * 200 - w * 2, 1e-6);
  }
}

TEST(Sketch, CutAndJoinKeepNames) {
  auto box = kernel::makeBox(40, 40, 10, "Box1");
  auto s = kernel::makeSketchFaces(SketchPlane::XY, 10, {circle("C1", 20, 20, 10)}, "S1");
  auto tool = kernel::extrudeFaces(s.shape, gp::DZ(), -4, "Hole");
  ASSERT_TRUE(tool.ok()) << tool.error;
  auto cut = kernel::combine(box.shape, tool.shape, kernel::BooleanOp::Cut);
  ASSERT_TRUE(cut.ok()) << cut.error;
  EXPECT_NEAR(volume(cut.shape.shape()), 16000 - M_PI * 25 * 4, 1e-4);
  EXPECT_EQ(cut.shape.shape().ShapeType(), TopAbs_SOLID);
  EXPECT_TRUE(cut.shape.resolve("Box1.Front"));
  EXPECT_TRUE(cut.shape.resolve("Hole.C1.1"));  // pocket wall
  EXPECT_TRUE(cut.shape.resolve("Hole.End.C1")); // pocket floor
  EXPECT_EQ(cut.shape.unnamedFaceCount(), 0u);

  auto boss = kernel::extrudeFaces(s.shape, gp::DZ(), 5, "Boss");
  auto join = kernel::combine(box.shape, boss.shape, kernel::BooleanOp::Join);
  ASSERT_TRUE(join.ok()) << join.error;
  EXPECT_NEAR(volume(join.shape.shape()), 16000 + M_PI * 25 * 5, 1e-4);
  EXPECT_TRUE(join.shape.resolve("Boss.End.C1"));
  EXPECT_EQ(join.shape.unnamedFaceCount(), 0u);
}

static TopoDS_Face face(const kernel::NamedShape& s, const std::string& n) { return TopoDS::Face(*s.resolve(n)); }

TEST(SketchOnFace, FrameOfBoxFacesReadsNaturally) {
  auto box = kernel::makeBox(40, 30, 10, "Box1");
  gp_Ax3 f;
  ASSERT_EQ(kernel::planarFaceFrame(box.shape.shape(), face(box.shape, "Box1.Top"), f), "");
  EXPECT_NEAR(f.Direction().Z(), 1, 1e-12);
  EXPECT_NEAR(f.XDirection().X(), 1, 1e-12);
  EXPECT_NEAR(f.Location().Z(), 10, 1e-9);
  EXPECT_NEAR(f.Location().X(), 0, 1e-9); // world origin projected: grid matches world mm
  ASSERT_EQ(kernel::planarFaceFrame(box.shape.shape(), face(box.shape, "Box1.Bottom"), f), "");
  EXPECT_NEAR(f.Direction().Z(), -1, 1e-12); // out of the material
  // OCCT box naming: Left is the -Y wall, Front the +X wall.
  ASSERT_EQ(kernel::planarFaceFrame(box.shape.shape(), face(box.shape, "Box1.Left"), f), "");
  EXPECT_NEAR(f.Direction().Y(), -1, 1e-12);
  EXPECT_NEAR(f.YDirection().Z(), 1, 1e-12); // walls: v points up
  EXPECT_NEAR(f.XDirection().X(), 1, 1e-12); // seen from the front, u runs to the right
  ASSERT_EQ(kernel::planarFaceFrame(box.shape.shape(), face(box.shape, "Box1.Front"), f), "");
  EXPECT_NEAR(f.Direction().X(), 1, 1e-12);
  EXPECT_NEAR(f.YDirection().Z(), 1, 1e-12);
  EXPECT_NEAR(f.XDirection().Y(), 1, 1e-12);
}

TEST(SketchOnFace, RejectsCurvedFaces) {
  auto s = kernel::makeSketchFaces(SketchPlane::XY, 0, {circle("C1", 0, 0, 10)}, "S");
  auto cyl = kernel::extrudeFaces(s.shape, gp::DZ(), 5, "E");
  gp_Ax3 f;
  EXPECT_NE(kernel::planarFaceFrame(cyl.shape.shape(), face(cyl.shape, "E.C1.1"), f), "");
}

TEST(SketchOnFace, PocketInTopFace) {
  auto box = kernel::makeBox(40, 30, 10, "Box1");
  gp_Ax3 f;
  ASSERT_EQ(kernel::planarFaceFrame(box.shape.shape(), face(box.shape, "Box1.Top"), f), "");
  auto s = kernel::makeSketchFaces(f, {circle("C1", 20, 15, 10)}, "S1");
  ASSERT_TRUE(s.ok()) << s.error;
  EXPECT_NEAR(centre(*s.shape.resolve("S1.C1")).Z(), 10, 1e-9);
  auto tool = kernel::extrudeFaces(s.shape, f.Direction(), -4, "Hole");
  auto cut = kernel::combine(box.shape, tool.shape, kernel::BooleanOp::Cut);
  ASSERT_TRUE(cut.ok()) << cut.error;
  EXPECT_NEAR(volume(cut.shape.shape()), 12000 - M_PI * 25 * 4, 1e-4);
}

TEST(SketchOnFace, PressPullJoinAndCut) {
  auto box = kernel::makeBox(40, 30, 10, "Box1");
  auto up = kernel::extrudeBodyFace(box.shape, "Box1.Top", 5, "Pull");
  ASSERT_TRUE(up.ok()) << up.error;
  EXPECT_NEAR(volume(up.shape.shape()), 40 * 30 * 5, 1e-6);
  EXPECT_TRUE(up.shape.resolve("Pull.End"));
  EXPECT_TRUE(up.shape.resolve("Pull.Box1.Front")); // side face swept from the edge shared with Front
  EXPECT_EQ(up.shape.unnamedFaceCount(), 0u);
  auto joined = kernel::combine(box.shape, up.shape, kernel::BooleanOp::Join);
  ASSERT_TRUE(joined.ok()) << joined.error;
  EXPECT_NEAR(volume(joined.shape.shape()), 40 * 30 * 15, 1e-6);
  EXPECT_NEAR(centre(*joined.shape.resolve("Pull.End")).Z(), 15, 1e-9);

  auto in = kernel::extrudeBodyFace(box.shape, "Box1.Right", -3, "Push");
  ASSERT_TRUE(in.ok()) << in.error;
  auto cut = kernel::combine(box.shape, in.shape, kernel::BooleanOp::Cut);
  ASSERT_TRUE(cut.ok()) << cut.error;
  EXPECT_NEAR(volume(cut.shape.shape()), 40 * 27 * 10, 1e-6); // Right is the +Y wall

  EXPECT_FALSE(kernel::extrudeBodyFace(box.shape, "Box1.Nope", 5, "X").ok());
}

TEST(Handles, EdgeArrowPointsOutOfTheCorner) {
  auto box = kernel::makeBox(40, 30, 10, "Box1");
  gp_Pnt base;
  gp_Dir dir;
  ASSERT_EQ(kernel::edgeHandle(box.shape, "Edge(Box1.Left|Box1.Top)", base, dir), "");
  EXPECT_NEAR(base.Z(), 10, 1e-9);
  EXPECT_NEAR(base.Y(), 0, 1e-9);
  EXPECT_NEAR(dir.Z(), std::sqrt(0.5), 1e-9);  // up
  EXPECT_NEAR(dir.Y(), -std::sqrt(0.5), 1e-9); // and out of the -Y wall
  EXPECT_NE(kernel::edgeHandle(box.shape, "Edge(Box1.Top|Nope)", base, dir), "");
}

// Owner report 2026-11-29: a second rectangle touching the first gave an
// error. Touching or overlapping profiles now join into one region.
TEST(SketchRegions, TouchingRectanglesJoin) {
  auto r = kernel::makeSketchFaces(SketchPlane::XY, 0, {rect("R1", 0, 0, 10, 10), rect("R2", 10, 0, 10, 10)}, "S");
  ASSERT_TRUE(r.ok()) << r.error;
  auto f = r.shape.resolve("S.R1+R2");
  ASSERT_TRUE(f);
  EXPECT_NEAR(area(*f), 200, 1e-6);
  auto e = kernel::extrudeFaces(r.shape, gp::DZ(), 5, "E");
  ASSERT_TRUE(e.ok()) << e.error;
  EXPECT_NEAR(volume(e.shape.shape()), 1000, 1e-6);
  EXPECT_EQ(e.shape.shape().ShapeType(), TopAbs_SOLID);
  EXPECT_TRUE(e.shape.resolve("E.End.R1+R2"));
  EXPECT_TRUE(e.shape.resolve("E.R1.1")); // side faces keep their sketch names
  EXPECT_TRUE(e.shape.resolve("E.R2.3"));
}

TEST(SketchRegions, OverlappingShapesUnite) {
  auto r = kernel::makeSketchFaces(SketchPlane::XY, 0, {rect("R1", 0, 0, 10, 10), rect("R2", 5, 5, 10, 10)}, "S");
  ASSERT_TRUE(r.ok()) << r.error;
  EXPECT_NEAR(area(r.shape.shape()), 175, 1e-6);
  auto c = kernel::makeSketchFaces(SketchPlane::XY, 0, {rect("R1", 0, 0, 20, 10), circle("C1", 20, 5, 10)}, "S");
  ASSERT_TRUE(c.ok()) << c.error;
  EXPECT_NEAR(area(c.shape.shape()), 200 + M_PI * 25 / 2, 1e-6);
}

TEST(SketchRegions, SeparateAndNestedProfiles) {
  // Two separate rectangles: two faces. A circle inside the first: a hole.
  auto r = kernel::makeSketchFaces(SketchPlane::XY, 0,
                                   {rect("R1", 0, 0, 10, 10), rect("R2", 20, 0, 10, 10), circle("C1", 5, 5, 4)}, "S");
  ASSERT_TRUE(r.ok()) << r.error;
  EXPECT_NEAR(area(*r.shape.resolve("S.R1")), 100 - M_PI * 4, 1e-6);
  EXPECT_NEAR(area(*r.shape.resolve("S.R2")), 100, 1e-6);
  // Rectangle inside the hole is material again.
  auto n = kernel::makeSketchFaces(SketchPlane::XY, 0,
                                   {rect("R1", 0, 0, 40, 40), circle("C1", 20, 20, 30), rect("R2", 15, 15, 10, 10)}, "S");
  ASSERT_TRUE(n.ok()) << n.error;
  EXPECT_NEAR(area(n.shape.shape()), 1600 - M_PI * 225 + 100, 1e-6);
}

TEST(Sketch, ExtrudeFromAStartOffset) {
  auto s = kernel::makeSketchFaces(SketchPlane::XY, 0, {rect("R1", 0, 0, 10, 20), circle("C1", 5, 10, 4)}, "S");
  auto e = kernel::extrudeFaces(s.shape, gp::DZ(), 10, "E", -5); // symmetric 5 + 5
  ASSERT_TRUE(e.ok()) << e.error;
  EXPECT_EQ(e.shape.unnamedFaceCount(), 0u);
  EXPECT_NEAR(volume(e.shape.shape()), (200 - M_PI * 4) * 10, 1e-4);
  EXPECT_NEAR(centre(*e.shape.resolve("E.Start.R1")).Z(), -5, 1e-9);
  EXPECT_NEAR(centre(*e.shape.resolve("E.End.R1")).Z(), 5, 1e-9);
  EXPECT_TRUE(e.shape.resolve("Edge(E.End.R1|E.R1.1)"));
}

TEST(Revolve, FullTurnMakesARing) {
  // Profile right of the sketch V axis (world Y on XY): a ring around Y.
  auto s = kernel::makeSketchFaces(SketchPlane::XY, 0, {rect("R1", 10, 0, 10, 5)}, "S");
  const gp_Ax3 fr = kernel::sketchFrame(SketchPlane::XY, 0);
  auto r = kernel::revolveFaces(s.shape, gp_Ax1(fr.Location(), fr.YDirection()), 360, "Rev");
  ASSERT_TRUE(r.ok()) << r.error;
  EXPECT_NEAR(volume(r.shape.shape()), M_PI * (400 - 100) * 5, 1e-3);
  EXPECT_FALSE(r.shape.resolve("Rev.Start.R1")); // no caps on a full turn
  EXPECT_TRUE(r.shape.resolve("Rev.R1.1"));
  EXPECT_TRUE(r.shape.resolve("Rev.R1.3"));
}

TEST(Revolve, PartialTurnHasCapsAndAxisIsChecked) {
  auto s = kernel::makeSketchFaces(SketchPlane::XY, 0, {rect("R1", 10, 0, 10, 5)}, "S");
  const gp_Ax3 fr = kernel::sketchFrame(SketchPlane::XY, 0);
  auto r = kernel::revolveFaces(s.shape, gp_Ax1(fr.Location(), fr.YDirection()), 90, "Rev");
  ASSERT_TRUE(r.ok()) << r.error;
  EXPECT_NEAR(volume(r.shape.shape()), M_PI * (400 - 100) * 5 / 4, 1e-3);
  EXPECT_TRUE(r.shape.resolve("Rev.Start.R1"));
  EXPECT_TRUE(r.shape.resolve("Rev.End.R1"));
  EXPECT_EQ(r.shape.unnamedFaceCount(), 0u);
  // The U axis (world X) runs along the bottom edge of the profile: rejected.
  auto bad = kernel::revolveFaces(s.shape, gp_Ax1(fr.Location(), fr.XDirection()), 360, "Rev");
  EXPECT_FALSE(bad.ok());
  EXPECT_NE(bad.error.find("axis"), std::string::npos);
  EXPECT_FALSE(kernel::revolveFaces(s.shape, gp_Ax1(fr.Location(), fr.YDirection()), 0, "Rev").ok());
}
