#pragma once
#include "kernel/Primitives.h"

#include <gp_Ax1.hxx>
#include <gp_Pln.hxx>
#include <gp_Trsf.hxx>
#include <TopoDS_Wire.hxx>

#include <string>
#include <vector>

namespace hcad::kernel {

// Sweeps every face of a sketch result along `path`. Names:
//   <tag>.Start.<face> / <tag>.End.<face>   caps
//   <tag>.<edge>                            side face swept by sketch edge <edge>
OpResult sweepFaces(const NamedShape& sketch, const TopoDS_Wire& path, const std::string& tag);

// Solid through the outer boundaries of the given sections (one face each,
// in order). `ruled` = straight sides between sections. Names:
//   <tag>.Start / <tag>.End    caps at the first and last section
//   <tag>.<edge>               side face starting at edge <edge> of the first section
OpResult loftSections(const std::vector<const NamedShape*>& sections, bool ruled, const std::string& tag);

// Hollows a solid: the faces `openFaceRefs` are removed and the remaining
// walls get `thickness` (inwards). Names: kept faces keep their names, the
// inner walls are <tag>.Inner.<face>.
OpResult shellSolid(const NamedShape& body, const std::vector<std::string>& openFaceRefs, double thickness, const std::string& tag);

// Tilts the faces `faceRefs` by `angleDeg` about their intersection with the
// neutral plane (the planar face `neutralRef`), pulling along that face's
// normal. Face names are kept.
OpResult draftFaces(const NamedShape& body, const std::vector<std::string>& faceRefs, const std::string& neutralRef,
                    double angleDeg, const std::string& tag);

// Copy of a shape moved by `t` (also mirrors). Face and edge names get the
// suffix (e.g. "@2").
NamedShape transformed(const NamedShape& s, const gp_Trsf& t, const std::string& suffix);

// Several bodies joined into one (names of all inputs kept). Disjoint
// bodies stay separate solids in one result.
OpResult fuseAll(const std::vector<NamedShape>& shapes);

// Model-space plane of a planar face / axis of a straight edge or of a
// cylindrical / conical face. Return error text.
std::string planeOfFace(const NamedShape& body, const std::string& faceRef, gp_Pln& out);
std::string axisOfRef(const NamedShape& body, const std::string& ref, gp_Ax1& out);

} // namespace hcad::kernel
