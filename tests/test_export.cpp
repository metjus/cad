// STL / STEP export: files are written, read back and match the model.
#include "kernel/Export.h"
#include "kernel/Primitives.h"
#include "kernel/Sketch.h"

#include <BRepGProp.hxx>
#include <GProp_GProps.hxx>
#include <RWStl.hxx>
#include <STEPControl_Reader.hxx>
#include <gtest/gtest.h>

#include <filesystem>

using namespace hcad;

static double volume(const TopoDS_Shape& s) {
  GProp_GProps g;
  BRepGProp::VolumeProperties(s, g);
  return g.Mass();
}

static TopoDS_Shape cylinder() {
  kernel::Profile2D c;
  c.name = "C1";
  c.kind = kernel::Profile2D::Kind::Circle;
  c.center = gp_Pnt2d(0, 0);
  c.radius = 10;
  auto s = kernel::makeSketchFaces(kernel::SketchPlane::XY, 0, {c}, "S");
  return kernel::extrudeFaces(s.shape, gp::DZ(), 20, "E").shape.shape();
}

TEST(Export, StlQualityControlsTriangleCount) {
  const auto dir = std::filesystem::temp_directory_path() / "hcad_export_test";
  std::filesystem::create_directories(dir);
  const TopoDS_Shape cyl = cylinder();
  int low = 0, high = 0;
  ASSERT_EQ(kernel::exportStl(cyl, (dir / "low.stl").string(), kernel::StlQuality::Low, false, &low), "");
  ASSERT_EQ(kernel::exportStl(cyl, (dir / "high.stl").string(), kernel::StlQuality::High, false, &high), "");
  EXPECT_GT(high, low * 3);
  Handle(Poly_Triangulation) back = RWStl::ReadFile((dir / "high.stl").string().c_str());
  ASSERT_FALSE(back.IsNull());
  EXPECT_EQ(back->NbTriangles(), high);
  // Binary STL size: 84 + 50 bytes per triangle.
  EXPECT_EQ(std::filesystem::file_size(dir / "high.stl"), 84u + 50u * static_cast<unsigned>(high));
  ASSERT_EQ(kernel::exportStl(cyl, (dir / "ascii.stl").string(), kernel::StlQuality::Low, true), "");
  EXPECT_GT(std::filesystem::file_size(dir / "ascii.stl"), std::filesystem::file_size(dir / "low.stl"));
  EXPECT_NE(kernel::exportStl(TopoDS_Shape(), (dir / "x.stl").string(), kernel::StlQuality::Low), "");
}

TEST(Export, StepRoundTripKeepsTheSolid) {
  const auto dir = std::filesystem::temp_directory_path() / "hcad_export_test";
  std::filesystem::create_directories(dir);
  const TopoDS_Shape cyl = cylinder();
  const std::string path = (dir / "part.step").string();
  ASSERT_EQ(kernel::exportStep(cyl, path), "");
  STEPControl_Reader rd;
  ASSERT_EQ(rd.ReadFile(path.c_str()), IFSelect_RetDone);
  ASSERT_GT(rd.TransferRoots(), 0);
  const TopoDS_Shape back = rd.OneShape();
  EXPECT_NEAR(volume(back), M_PI * 100 * 20, 1e-3); // exact geometry, not a mesh
}
