// Project files, undo/redo and history editing (insert at marker, delete
// after marker, broken steps stay in the history).
#include "document/Document.h"
#include "document/Features.h"
#include "document/Serialization.h"

#include <BRepGProp.hxx>
#include <GProp_GProps.hxx>
#include <gtest/gtest.h>

#include <filesystem>
#include <fstream>

using namespace hcad;
using namespace hcad::doc;

static double volume(const Feature* f) {
  GProp_GProps g;
  BRepGProp::VolumeProperties(f->result.body.shape(), g);
  return g.Mass();
}

// Plate 80 x 50 x 10 with a 20 mm hole cut 10 deep, top edge chamfered.
static void buildPlate(Document& d) {
  d.parameters().add("W", "80 mm");
  auto* s = d.addFeature(std::make_unique<SketchFeature>("Sketch1", kernel::SketchPlane::XY));
  s->addRectangle("0 mm", "0 mm", "W", "50 mm");
  d.addFeature(std::make_unique<ExtrudeFeature>("Extrude1", "Sketch1", "10 mm"));
  auto* s2 = d.addFeature(std::make_unique<SketchFeature>("Sketch2", kernel::SketchPlane::XY, "10 mm"));
  s2->addCircle("W / 2", "25 mm", "20 mm");
  d.addFeature(std::make_unique<ExtrudeFeature>("Extrude2", "Sketch2", "-10 mm", ExtrudeOperation::Cut, "Extrude1"));
  d.addFeature(std::make_unique<EdgeBlendFeature>("Chamfer1", EdgeBlendFeature::Kind::Chamfer, "Extrude2",
                                                  std::vector<std::string>{"Edge(Extrude1.End.R1|Extrude1.R1.1)"}, "2 mm"));
}

TEST(DocumentIO, SketchExtrudeCutChamfer) {
  Document d;
  buildPlate(d);
  auto rep = d.recompute();
  ASSERT_EQ(rep.failed, 0) << (rep.messages.empty() ? "" : rep.messages.front());
  const double hole = M_PI * 100 * 10;
  EXPECT_NEAR(volume(d.feature("Chamfer1")), 80 * 50 * 10 - hole - 80 * 2, 1e-4);
  auto tips = d.tipFeatures();
  ASSERT_EQ(tips.size(), 1u);
  EXPECT_EQ(tips[0]->id(), "Chamfer1");

  // Editing an early dimension recomputes everything after it.
  d.parameters().setExpression("W", "100 mm");
  ASSERT_EQ(d.recompute().failed, 0);
  EXPECT_NEAR(volume(d.feature("Chamfer1")), 100 * 50 * 10 - hole - 100 * 2, 1e-4);
}

TEST(DocumentIO, SaveAndLoadRoundTrip) {
  Document d;
  buildPlate(d);
  d.feature("Chamfer1")->suppressed = true;
  d.setRollbackIndex(3);
  const auto path = std::filesystem::temp_directory_path() / "hcad_roundtrip.hcad";
  ASSERT_EQ(saveProject(d, path, "0.2.0-test"), "");

  Document e;
  ASSERT_EQ(loadProject(e, path), "");
  EXPECT_EQ(toJsonText(e, false), toJsonText(d, false));
  EXPECT_EQ(e.rollbackIndex(), 3);
  EXPECT_TRUE(e.feature("Chamfer1")->suppressed);
  e.setRollbackIndex(-1);
  ASSERT_EQ(e.recompute().failed, 0);
  EXPECT_EQ(e.feature("Chamfer1")->status, FeatureStatus::Suppressed);
  std::filesystem::remove(path);
}

TEST(DocumentIO, MeshesAreEmbedded) {
  Document d;
  ASSERT_EQ(d.importMesh(std::string(HCAD_TEST_DATA) + "/cube_ascii.stl"), "");
  const auto json = toJsonText(d, true);
  Document e;
  ASSERT_EQ(fromJsonText(e, json), "");
  ASSERT_EQ(e.meshes().size(), 1u);
  EXPECT_EQ(e.meshes()[0].mesh->triangles, d.meshes()[0].mesh->triangles);
  EXPECT_EQ(e.meshes()[0].mesh->vertices, d.meshes()[0].mesh->vertices);
  EXPECT_EQ(e.meshes()[0].report.triangleCount, 12u);
}

TEST(DocumentIO, RejectsForeignAndNewerFiles) {
  Document d;
  EXPECT_NE(fromJsonText(d, "{not json"), "");
  EXPECT_NE(fromJsonText(d, R"({"format":"Something else","formatVersion":1})"), "");
  EXPECT_NE(fromJsonText(d, R"({"format":"HybridCAD project","formatVersion":99})"), "");
  EXPECT_NE(fromJsonText(d, R"({"format":"HybridCAD project","formatVersion":1,"features":[{"type":"Warp","id":"W1"}]})"), "");
}

TEST(DocumentIO, UndoRedo) {
  Document d;
  UndoStack undo;
  undo.record(d, "Add sketch");
  auto* s = d.addFeature(std::make_unique<SketchFeature>("Sketch1", kernel::SketchPlane::XY));
  s->addRectangle("0", "0", "10", "10");
  undo.record(d, "Extrude");
  d.addFeature(std::make_unique<ExtrudeFeature>("Extrude1", "Sketch1", "5 mm"));
  const std::string full = toJsonText(d, false);

  ASSERT_TRUE(undo.undo(d));
  EXPECT_EQ(d.features().size(), 1u);
  EXPECT_EQ(undo.redoLabel(), "Extrude");
  ASSERT_TRUE(undo.undo(d));
  EXPECT_TRUE(d.features().empty());
  EXPECT_FALSE(undo.canUndo());
  ASSERT_TRUE(undo.redo(d));
  ASSERT_TRUE(undo.redo(d));
  EXPECT_EQ(toJsonText(d, false), full);
  ASSERT_EQ(d.recompute().failed, 0);
  // A new change clears redo.
  undo.undo(d);
  undo.record(d, "Other");
  EXPECT_FALSE(undo.canRedo());
}

TEST(DocumentIO, InsertAtMarkerAndDeleteAfterMarker) {
  Document d;
  buildPlate(d);
  d.setRollbackIndex(1); // after Extrude1
  auto* s = d.insertFeature(std::make_unique<SketchFeature>("Sketch3", kernel::SketchPlane::XY, "10 mm"));
  EXPECT_EQ(d.indexOf("Sketch3"), 2);
  EXPECT_EQ(d.rollbackIndex(), 2);
  static_cast<SketchFeature*>(s)->addCircle("10 mm", "10 mm", "6 mm");
  d.insertFeature(std::make_unique<ExtrudeFeature>("Extrude3", "Sketch3", "5 mm", ExtrudeOperation::Join, "Extrude1"));
  EXPECT_EQ(d.rollbackIndex(), 3);
  auto rep = d.recompute();
  EXPECT_EQ(rep.failed, 0);
  EXPECT_EQ(d.feature("Chamfer1")->status, FeatureStatus::RolledBack);

  EXPECT_EQ(d.deleteAfterMarker(), 3); // Sketch2, Extrude2, Chamfer1
  EXPECT_EQ(d.rollbackIndex(), -1);
  EXPECT_EQ(d.features().size(), 4u);
}

TEST(DocumentIO, BrokenStepsStayAndTurnRed) {
  Document d;
  buildPlate(d);
  ASSERT_TRUE(d.removeFeature("Sketch2"));
  auto rep = d.recompute();
  EXPECT_EQ(d.feature("Extrude2")->status, FeatureStatus::Error);
  EXPECT_EQ(d.feature("Chamfer1")->status, FeatureStatus::Error);
  EXPECT_EQ(d.features().size(), 4u);
  EXPECT_GE(rep.failed, 2);
  // Suppressing the broken cut passes the target body through.
  d.feature("Extrude2")->suppressed = true;
  rep = d.recompute();
  EXPECT_EQ(rep.failed, 0);
  EXPECT_NEAR(volume(d.feature("Chamfer1")), 80 * 50 * 10 - 80 * 2, 1e-4);
}

TEST(DocumentIO, InsertedChamferFeedsLaterSteps) {
  Document d;
  buildPlate(d);
  d.setRollbackIndex(1); // after Extrude1, before the cut
  d.insertFeature(std::make_unique<EdgeBlendFeature>("Fillet1", EdgeBlendFeature::Kind::Fillet, "Extrude1",
                                                     std::vector<std::string>{"Edge(Extrude1.R1.2|Extrude1.R1.3)"}, "3 mm"));
  d.redirectLaterSteps("Fillet1", "Extrude1");
  EXPECT_EQ(static_cast<ExtrudeFeature*>(d.feature("Extrude2"))->targetId, "Fillet1");
  d.setRollbackIndex(-1);
  ASSERT_EQ(d.recompute().failed, 0);
  auto tips = d.tipFeatures();
  ASSERT_EQ(tips.size(), 1u);
  EXPECT_EQ(tips[0]->id(), "Chamfer1");
  EXPECT_TRUE(tips[0]->result.body.resolve("Fillet1.Edge(Extrude1.R1.2|Extrude1.R1.3)"));
}

// Sketch on the top face of a plate, pocket cut into it, then the front
// face pulled out. Survives a width change and a save/load.
TEST(DocumentIO, SketchOnFaceAndPressPull) {
  Document d;
  d.parameters().add("W", "80 mm");
  auto* s = d.addFeature(std::make_unique<SketchFeature>("Sketch1", kernel::SketchPlane::XY));
  s->addRectangle("0 mm", "0 mm", "W", "50 mm");
  d.addFeature(std::make_unique<ExtrudeFeature>("Extrude1", "Sketch1", "10 mm"));
  auto* s2 = d.addFeature(std::make_unique<SketchFeature>("Sketch2", kernel::SketchPlane::XY));
  s2->faceFeature = "Extrude1";
  s2->faceRef = "Extrude1.End.R1";
  ASSERT_EQ(d.recompute().failed, 0);
  // An empty sketch on a face does not hide the body.
  auto tips = d.tipFeatures();
  EXPECT_EQ(tips.size(), 2u);
  EXPECT_NEAR(s2->frame().Location().Z(), 10, 1e-9);
  s2->addCircle("W / 2", "25 mm", "20 mm");
  d.addFeature(std::make_unique<ExtrudeFeature>("Extrude2", "Sketch2", "-4 mm", ExtrudeOperation::Cut, "Extrude1"));
  d.addFeature(ExtrudeFeature::onFace("Extrude3", "Extrude2", "Extrude1.R1.1", "5 mm"));
  auto rep = d.recompute();
  ASSERT_EQ(rep.failed, 0) << (rep.messages.empty() ? "" : rep.messages.front());
  const double hole = M_PI * 100 * 4;
  EXPECT_NEAR(volume(d.feature("Extrude3")), 80 * 50 * 10 - hole + 80 * 10 * 5, 1e-3);
  tips = d.tipFeatures();
  ASSERT_EQ(tips.size(), 1u);
  EXPECT_EQ(tips[0]->id(), "Extrude3");

  d.parameters().setExpression("W", "100 mm");
  ASSERT_EQ(d.recompute().failed, 0);
  EXPECT_NEAR(volume(d.feature("Extrude3")), 100 * 50 * 10 - hole + 100 * 10 * 5, 1e-3);

  const std::string text = toJsonText(d, true);
  Document e;
  ASSERT_EQ(fromJsonText(e, text), "");
  ASSERT_EQ(e.recompute().failed, 0);
  EXPECT_NEAR(volume(e.feature("Extrude3")), volume(d.feature("Extrude3")), 1e-6);
  EXPECT_EQ(static_cast<SketchFeature*>(e.feature("Sketch2"))->faceRef, "Extrude1.End.R1");
  EXPECT_EQ(static_cast<ExtrudeFeature*>(e.feature("Extrude3"))->faceRef, "Extrude1.R1.1");

  // Pushing the face in instead.
  static_cast<ExtrudeFeature*>(d.feature("Extrude3"))->operation = ExtrudeOperation::Cut;
  ASSERT_EQ(d.recompute().failed, 0);
  EXPECT_NEAR(volume(d.feature("Extrude3")), 100 * 50 * 10 - hole - 100 * 10 * 5, 1e-3);
}

TEST(DocumentIO, ExtrudeDirectionsAndRevolveRoundTrip) {
  Document d;
  auto* s = d.addFeature(std::make_unique<SketchFeature>("Sketch1", kernel::SketchPlane::XY));
  s->addRectangle("10 mm", "0 mm", "10 mm", "5 mm");
  auto* x = d.addFeature(std::make_unique<ExtrudeFeature>("Extrude1", "Sketch1", "4 mm"));
  x->setExtent(ExtrudeExtent::Symmetric);
  ASSERT_EQ(d.recompute().failed, 0);
  EXPECT_NEAR(volume(d.feature("Extrude1")), 50 * 8, 1e-6);
  EXPECT_EQ(x->param("Distance2"), nullptr);
  x->setExtent(ExtrudeExtent::TwoSides, "6 mm");
  ASSERT_NE(x->param("Distance2"), nullptr);
  ASSERT_EQ(d.recompute().failed, 0);
  EXPECT_NEAR(volume(d.feature("Extrude1")), 50 * 10, 1e-6);
  x->param("Distance2")->expression = "-4 mm"; // both distances cancel out
  EXPECT_EQ(d.recompute().failed, 1);
  x->param("Distance2")->expression = "6 mm";

  auto* s2 = d.addFeature(std::make_unique<SketchFeature>("Sketch2", kernel::SketchPlane::XZ));
  s2->addRectangle("30 mm", "0 mm", "5 mm", "10 mm");
  d.addFeature(std::make_unique<RevolveFeature>("Revolve1", "Sketch2", RevolveAxis::SketchV, "180 deg"));
  auto rep = d.recompute();
  ASSERT_EQ(rep.failed, 0) << (rep.messages.empty() ? "" : rep.messages.front());
  EXPECT_NEAR(volume(d.feature("Revolve1")), M_PI * (35 * 35 - 30 * 30) * 10 / 2, 1e-3);

  const std::string text = toJsonText(d, true);
  Document e;
  ASSERT_EQ(fromJsonText(e, text), "");
  ASSERT_EQ(e.recompute().failed, 0);
  auto* ex = static_cast<ExtrudeFeature*>(e.feature("Extrude1"));
  EXPECT_EQ(ex->extent(), ExtrudeExtent::TwoSides);
  EXPECT_EQ(ex->param("Distance2")->expression, "6 mm");
  auto* rv = static_cast<RevolveFeature*>(e.feature("Revolve1"));
  EXPECT_EQ(rv->axis, RevolveAxis::SketchV);
  EXPECT_EQ(rv->param("Angle")->expression, "180 deg");
  EXPECT_NEAR(volume(e.feature("Revolve1")), volume(d.feature("Revolve1")), 1e-6);
}

TEST(DocumentIO, ReferenceImagesRoundTripAndCalibrate) {
  Document d;
  ReferenceImage im;
  im.id = d.nextImageId();
  im.name = "plan.png";
  im.data = std::make_shared<std::vector<unsigned char>>(std::vector<unsigned char>{0x89, 'P', 'N', 'G', 1, 2, 3});
  im.pixelWidth = 400;
  im.pixelHeight = 200;
  im.plane = kernel::SketchPlane::XZ;
  im.width = 100;
  d.images().push_back(im);
  EXPECT_EQ(d.nextImageId(), "Image2");
  ReferenceImage* p = d.image("Image1");
  ASSERT_NE(p, nullptr);
  EXPECT_DOUBLE_EQ(p->height(), 50);
  // Two points 20 mm apart on the picture are really 50 mm apart.
  EXPECT_EQ(p->calibrate(10, 0, 30, 0, 50), "");
  EXPECT_DOUBLE_EQ(p->width, 250);
  EXPECT_DOUBLE_EQ(p->centerU, 10 + (0 - 10) * 2.5);
  EXPECT_NE(p->calibrate(1, 1, 1, 1, 5), "");
  EXPECT_NE(p->calibrate(0, 0, 1, 0, 0), "");

  UndoStack undo;
  undo.record(d, "Opacity");
  d.image("Image1")->opacity = 0.9;
  ASSERT_TRUE(undo.undo(d));
  EXPECT_DOUBLE_EQ(d.image("Image1")->opacity, 0.5);

  const std::string text = toJsonText(d, true);
  Document e;
  ASSERT_EQ(fromJsonText(e, text), "");
  ASSERT_EQ(e.images().size(), 1u);
  EXPECT_EQ(e.images()[0].plane, kernel::SketchPlane::XZ);
  EXPECT_DOUBLE_EQ(e.images()[0].width, 250);
  EXPECT_EQ(*e.images()[0].data, *d.images()[0].data);
}
