#pragma once

// Whether a master, as it was made, can be printed (step 066): documented geometry criteria measured on the output mesh itself, not on the numbers the planner built it from.
//
//   one body      the mesh is one closed, manifold solid;
//   on the bed    its lowest point is the print bed (z = 0 in its own frame) and it has a flat underside to stand on;
//   fits          its box stands within the printer's build volume, as it is or turned a quarter turn about the vertical (when a build volume is given);
//   walls         the thinnest outer wall and base, measured with a ray inward from the faces on the outside of its box and the underside, are at least the thickness the master declares
//                 (`minimumWallMm`) and at least the thin-feature limit of the planner;
//   overhang      the area facing down steeper than 45 degrees above the bed: reported, with the assumption it carries (print support), never a failure.
// Nothing here says anything of the strength of the print, the adhesion of its layers or how the mold-making material will behave: those need data this planner does not have.

#include <optional>
#include <string>
#include <vector>

#include "master/MasterContract.h"

namespace craft {

struct PrintCriterion {
  std::string name;
  bool met = true;
  double measured = 0, limit = 0;  // where there is a number: what was measured, what it had to be at least (or at most)
  std::string note;
};

struct PrintabilityReport {
  std::vector<PrintCriterion> criteria;
  double overhangAreaMm2 = 0;
  double measuredWallMm = 0;
  bool met() const {
    for (const PrintCriterion& c : criteria)
      if (!c.met) return false;
    return true;
  }
  std::string summary() const;  // one line: each criterion, met or not, with its figure
};

PrintabilityReport checkPrintability(const MasterTool& tool, const std::optional<Point3>& printerBuildVolume);

}  // namespace craft
