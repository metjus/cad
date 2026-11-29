// Sketch lines, arcs, constraints and the constraint solver.
#include "core/ConstraintSolver.h"
#include "document/Document.h"
#include "document/Features.h"
#include "document/Serialization.h"

#include <BRepGProp.hxx>
#include <GProp_GProps.hxx>
#include <TopExp_Explorer.hxx>
#include <gtest/gtest.h>

#include <cmath>

using namespace hcad;
using doc::SketchConstraint;
using T = doc::SketchConstraint::Type;

namespace {

double area(const TopoDS_Shape& s) {
  GProp_GProps g;
  BRepGProp::SurfaceProperties(s, g);
  return g.Mass();
}

double volume(const TopoDS_Shape& s) {
  GProp_GProps g;
  BRepGProp::VolumeProperties(s, g);
  return g.Mass();
}

int faceCount(const TopoDS_Shape& s) {
  int n = 0;
  for (TopExp_Explorer ex(s, TopAbs_FACE); ex.More(); ex.Next()) ++n;
  return n;
}

SketchConstraint con(T t, std::vector<std::string> refs) {
  SketchConstraint c;
  c.type = t;
  c.refs = std::move(refs);
  return c;
}

// Four lines drawn roughly as a rectangle, joined end to end.
doc::SketchFeature* roughRectangle(doc::Document& d) {
  auto* s = d.addFeature(std::make_unique<doc::SketchFeature>("Sketch1", kernel::SketchPlane::XY));
  s->addLine("0 mm", "0 mm", "30 mm", "1 mm");
  s->addLine("30 mm", "1 mm", "31 mm", "20 mm");
  s->addLine("31 mm", "20 mm", "-1 mm", "19 mm");
  s->addLine("-1 mm", "19 mm", "0 mm", "0 mm");
  d.recompute();
  return s;
}

std::string add(doc::SketchFeature* s, T t, std::vector<std::string> refs, const std::string& value = {}) {
  std::string err;
  const std::string n = s->addConstraint(con(t, std::move(refs)), value, &err);
  EXPECT_FALSE(n.empty()) << err;
  return n;
}

} // namespace

TEST(Solver, SolvesASmallNonLinearSystem) {
  std::vector<double> x{1.0, 1.0};
  std::vector<core::SolverEquation> eqs{
    {[](const std::vector<double>& v) { return v[0] * v[0] + v[1] * v[1] - 25; }, 0},
    {[](const std::vector<double>& v) { return v[0] - 3; }, 1},
  };
  auto r = core::solveEquations(x, eqs);
  EXPECT_TRUE(r.converged);
  EXPECT_NEAR(x[0], 3, 1e-9);
  EXPECT_NEAR(x[1], 4, 1e-9);
  EXPECT_EQ(r.dof, 0);
  EXPECT_TRUE(r.redundant.empty());
}

TEST(Solver, ReportsFreedomAndRedundancy) {
  std::vector<double> x{0, 0, 0};
  std::vector<core::SolverEquation> eqs{
    {[](const std::vector<double>& v) { return v[0] - v[1]; }, 0},
    {[](const std::vector<double>& v) { return 2 * v[0] - 2 * v[1]; }, 1}, // same as the first
  };
  auto r = core::solveEquations(x, eqs);
  EXPECT_TRUE(r.converged);
  EXPECT_EQ(r.rank, 1);
  EXPECT_EQ(r.dof, 2);
  ASSERT_EQ(r.redundant.size(), 1u);
  EXPECT_EQ(r.redundant[0], 1);
  EXPECT_FALSE(r.determined[0]);
  EXPECT_FALSE(r.determined[2]);
}

TEST(SketchLines, ClosedChainOfLinesIsAProfile) {
  doc::Document d;
  auto* s = d.addFeature(std::make_unique<doc::SketchFeature>("Sketch1", kernel::SketchPlane::XY));
  s->addLine("0 mm", "0 mm", "40 mm", "0 mm");
  s->addLine("40 mm", "0 mm", "0 mm", "30 mm");
  s->addLine("0 mm", "30 mm", "0 mm", "0 mm");
  d.recompute();
  ASSERT_EQ(s->status, doc::FeatureStatus::Ok) << s->error;
  ASSERT_FALSE(s->result.body.isNull());
  EXPECT_NEAR(area(s->result.body.shape()), 600, 1e-6);
  // Edges are named after the lines.
  EXPECT_TRUE(s->result.body.resolve("L2.1").has_value());
  EXPECT_TRUE(s->result.body.resolve("Sketch1.L1").has_value());
}

TEST(SketchLines, OpenLinesAreNotAProfile) {
  doc::Document d;
  auto* s = d.addFeature(std::make_unique<doc::SketchFeature>("Sketch1", kernel::SketchPlane::XY));
  s->addLine("0 mm", "0 mm", "40 mm", "0 mm");
  s->addLine("40 mm", "0 mm", "40 mm", "30 mm");
  s->addLine("0 mm", "0 mm", "0 mm", "30 mm", true); // construction
  d.recompute();
  ASSERT_EQ(s->status, doc::FeatureStatus::Ok) << s->error;
  EXPECT_TRUE(s->result.body.isNull());
  EXPECT_FALSE(s->openCurves().IsNull());
  EXPECT_FALSE(s->constructionCurves().IsNull());
  TopoDS_Wire w;
  EXPECT_EQ(s->pathWire(w), "");
}

TEST(SketchConstraints, RectangleFromLinesBecomesFullyConstrained) {
  doc::Document d;
  auto* s = roughRectangle(d);
  for (auto [a, b] : {std::pair{"L1.P2", "L2.P1"}, {"L2.P2", "L3.P1"}, {"L3.P2", "L4.P1"}, {"L4.P2", "L1.P1"}})
    add(s, T::Coincident, {a, b});
  add(s, T::Horizontal, {"L1"});
  add(s, T::Horizontal, {"L3"});
  add(s, T::Vertical, {"L2"});
  add(s, T::Vertical, {"L4"});
  add(s, T::Coincident, {"L1.P1", "O"});
  d.recompute();
  EXPECT_EQ(s->solveInfo().dof, 2);
  EXPECT_EQ(s->solveInfo().state, doc::SketchSolveInfo::State::Under);
  const std::string w = add(s, T::Distance, {"L1"}, "50 mm");
  const std::string h = add(s, T::Distance, {"L2"}, "20 mm");
  d.recompute();
  ASSERT_EQ(s->status, doc::FeatureStatus::Ok) << s->error;
  EXPECT_EQ(s->solveInfo().state, doc::SketchSolveInfo::State::Full);
  EXPECT_EQ(s->solveInfo().dof, 0);
  EXPECT_NEAR(area(s->result.body.shape()), 1000, 1e-5);
  gp_Pnt2d p;
  ASSERT_TRUE(s->pointAt("L2.P2", p));
  EXPECT_NEAR(p.X(), 50, 1e-7);
  EXPECT_NEAR(p.Y(), 20, 1e-7);

  // Dimensions are parameters: they take named parameters and follow them.
  d.parameters().add("Width", "70 mm");
  s->param(w)->expression = "Width";
  d.recompute();
  ASSERT_EQ(s->status, doc::FeatureStatus::Ok) << s->error;
  EXPECT_NEAR(area(s->result.body.shape()), 1400, 1e-5);
  d.parameters().setExpression("Width", "35 mm");
  d.recompute();
  EXPECT_NEAR(area(s->result.body.shape()), 700, 1e-5);
  (void)h;
}

TEST(SketchConstraints, ConflictingAndRepeatedConstraintsAreRefused) {
  doc::Document d;
  auto* s = roughRectangle(d);
  add(s, T::Horizontal, {"L1"});
  std::string err;
  EXPECT_TRUE(s->addConstraint(con(T::Horizontal, {"L1"}), {}, &err).empty());
  EXPECT_NE(err.find("already"), std::string::npos) << err;
  add(s, T::Distance, {"L1"}, "30 mm");
  err.clear();
  EXPECT_TRUE(s->addConstraint(con(T::Vertical, {"L1"}), {}, &err).empty());
  EXPECT_NE(err.find("conflicts"), std::string::npos) << err;
  // An impossible dimension value is reported by the recompute: the
  // horizontal part of L3 longer than L3 itself.
  add(s, T::Distance, {"L3"}, "30 mm");
  const std::string h = add(s, T::HDistance, {"L3"}, "20 mm");
  d.recompute();
  ASSERT_EQ(s->status, doc::FeatureStatus::Ok) << s->error;
  s->param(h)->expression = "40 mm";
  d.recompute();
  EXPECT_EQ(s->status, doc::FeatureStatus::Error);
  EXPECT_NE(s->error.find("cannot all be met"), std::string::npos) << s->error;
}

TEST(SketchConstraints, ParallelPerpendicularEqualAngle) {
  doc::Document d;
  auto* s = d.addFeature(std::make_unique<doc::SketchFeature>("Sketch1", kernel::SketchPlane::XY));
  s->addLine("0 mm", "0 mm", "20 mm", "2 mm");
  s->addLine("0 mm", "10 mm", "15 mm", "14 mm");
  s->addLine("30 mm", "0 mm", "33 mm", "20 mm");
  d.recompute();
  add(s, T::Parallel, {"L1", "L2"});
  add(s, T::Equal, {"L1", "L2"});
  add(s, T::Perpendicular, {"L1", "L3"});
  std::string err;
  EXPECT_TRUE(s->addConstraint(con(T::Angle, {"L1", "L2"}), {}, &err).empty()); // parallel lines: repeats Parallel
  d.recompute();
  ASSERT_EQ(s->status, doc::FeatureStatus::Ok) << s->error;
  doc::SketchCurve2D c1, c2, c3;
  s->curveAt("L1", c1);
  s->curveAt("L2", c2);
  s->curveAt("L3", c3);
  auto dir = [](const doc::SketchCurve2D& c) { return gp_Vec2d(c.a, c.b); };
  EXPECT_NEAR(dir(c1).Crossed(dir(c2)), 0, 1e-6);
  EXPECT_NEAR(dir(c1).Magnitude(), dir(c2).Magnitude(), 1e-6);
  EXPECT_NEAR(dir(c1).Dot(dir(c3)), 0, 1e-6);
  // Angle between L1 and L3 set to 60 deg (Perpendicular removed first).
  for (const auto& c : s->constraints())
    if (c.type == T::Perpendicular) {
      s->removeConstraint(c.name);
      break;
    }
  const std::string ang = add(s, T::Angle, {"L1", "L3"}, "60 deg");
  d.recompute();
  ASSERT_EQ(s->status, doc::FeatureStatus::Ok) << s->error;
  s->curveAt("L1", c1);
  s->curveAt("L3", c3);
  EXPECT_NEAR(dir(c1).Angle(dir(c3)) * 180 / M_PI, 60, 1e-5);
  EXPECT_NEAR(s->value(ang), 60, 1e-9);
}

TEST(SketchConstraints, SlotFromArcsAndLinesWithTangents) {
  // Two half circles of radius 5 joined by two lines: a slot 30 x 10.
  doc::Document d;
  auto* s = d.addFeature(std::make_unique<doc::SketchFeature>("Sketch1", kernel::SketchPlane::XY));
  s->addLine("0 mm", "-5 mm", "30 mm", "-5 mm");
  s->addArc("30 mm", "0 mm", "5 mm", "-90 deg", "90 deg");
  s->addLine("30 mm", "5 mm", "0 mm", "5 mm");
  s->addArc("0 mm", "0 mm", "5 mm", "90 deg", "270 deg");
  d.recompute();
  add(s, T::Coincident, {"L1.P2", "A1.P1"});
  add(s, T::Coincident, {"A1.P2", "L2.P1"});
  add(s, T::Coincident, {"L2.P2", "A2.P1"});
  add(s, T::Coincident, {"A2.P2", "L1.P1"});
  add(s, T::Tangent, {"L1", "A1"});
  add(s, T::Tangent, {"L2", "A2"});
  add(s, T::Equal, {"A1", "A2"});
  add(s, T::Radius, {"A1"}, "6 mm");
  d.recompute();
  ASSERT_EQ(s->status, doc::FeatureStatus::Ok) << s->error;
  ASSERT_FALSE(s->result.body.isNull());
  // Area = rectangle 30 x 12 + circle r 6.
  EXPECT_NEAR(area(s->result.body.shape()), 30 * 12 + M_PI * 36, 0.05);
  // Extrude it.
  d.addFeature(std::make_unique<doc::ExtrudeFeature>("Extrude1", "Sketch1", "10 mm"));
  d.recompute();
  const auto* ex = d.feature("Extrude1");
  ASSERT_EQ(ex->status, doc::FeatureStatus::Ok) << ex->error;
  EXPECT_NEAR(volume(ex->result.body.shape()), (30 * 12 + M_PI * 36) * 10, 0.5);
  EXPECT_EQ(faceCount(ex->result.body.shape()), 6);
  EXPECT_EQ(ex->result.body.unnamedFaceCount(), 0u);
}

TEST(SketchConstraints, LockedShapeDimensionIsKept) {
  doc::Document d;
  auto* s = d.addFeature(std::make_unique<doc::SketchFeature>("Sketch1", kernel::SketchPlane::XY));
  s->addRectangle("0 mm", "0 mm", "40 mm", "20 mm");
  s->addLine("0 mm", "30 mm", "25 mm", "30 mm");
  s->locked.insert("R1.W");
  d.recompute();
  add(s, T::Equal, {"R1.S1", "L1"}); // the line follows the locked width
  d.recompute();
  ASSERT_EQ(s->status, doc::FeatureStatus::Ok) << s->error;
  EXPECT_NEAR(s->value("R1.W"), 40, 1e-9);
  doc::SketchCurve2D c;
  s->curveAt("L1", c);
  EXPECT_NEAR(c.a.Distance(c.b), 40, 1e-6);
  EXPECT_TRUE(s->solveInfo().determined.count("R1.W"));
}

TEST(SketchConstraints, SaveAndReopenKeepsConstraints) {
  doc::Document d;
  auto* s = roughRectangle(d);
  add(s, T::Coincident, {"L1.P2", "L2.P1"});
  add(s, T::Horizontal, {"L1"});
  const std::string dim = add(s, T::Distance, {"L1"}, "45 mm");
  s->setConstruction("L3", true);
  s->locked.insert("L4.X1");
  d.recompute();
  const std::string text = doc::toJsonText(d, true);
  doc::Document e;
  ASSERT_EQ(doc::fromJsonText(e, text), "");
  e.recompute();
  auto* s2 = dynamic_cast<doc::SketchFeature*>(e.feature("Sketch1"));
  ASSERT_TRUE(s2);
  EXPECT_EQ(s2->constraints().size(), 3u);
  EXPECT_EQ(s2->param(dim)->expression, "45 mm");
  EXPECT_TRUE(s2->entity("L3")->construction);
  EXPECT_TRUE(s2->locked.count("L4.X1"));
  EXPECT_EQ(doc::toJsonText(e, true), text);
}

TEST(SketchConstraints, RevolveAboutASketchLine) {
  doc::Document d;
  auto* s = d.addFeature(std::make_unique<doc::SketchFeature>("Sketch1", kernel::SketchPlane::XZ));
  s->addRectangle("20 mm", "0 mm", "10 mm", "10 mm");
  s->addLine("15 mm", "0 mm", "15 mm", "30 mm", true);
  auto rv = std::make_unique<doc::RevolveFeature>("Revolve1", "Sketch1", doc::RevolveAxis::SketchLine, "360");
  rv->axisRef = "L1";
  d.addFeature(std::move(rv));
  d.recompute();
  const auto* r = d.feature("Revolve1");
  ASSERT_EQ(r->status, doc::FeatureStatus::Ok) << r->error;
  // Ring around x = 15: inner radius 5, outer 15, height 10.
  EXPECT_NEAR(volume(r->result.body.shape()), M_PI * (15 * 15 - 5 * 5) * 10, 1e-3);
}
