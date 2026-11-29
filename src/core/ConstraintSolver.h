#pragma once
#include <functional>
#include <string>
#include <vector>

namespace hcad::core {

// Small dense non-linear equation solver for 2D sketch constraints.
//
// The sketch owns the meaning of the variables and equations; this solver
// only sees a vector x and a list of residual functions r_i(x) that must
// become zero. It uses damped Gauss-Newton steps of minimum norm
//   dx = -J^T (J J^T + lambda I)^-1 r
// so that an under-constrained sketch moves as little as possible from where
// it is (the shape the user drew stays recognisable).
//
// After solving it analyses the Jacobian:
//   rank         number of independent equations
//   dof          variables - rank (0 = fully constrained)
//   redundant    equations that add nothing (already implied by earlier ones)
//   determined   per variable: fixed by the equations (no free motion)
//
// The interface is deliberately independent of the solver behind it so that a
// third-party solver (ADR-005) can replace it without touching the sketch.
struct SolverEquation {
  std::function<double(const std::vector<double>& x)> f;
  int owner = -1; // index of the constraint that produced the equation
};

struct SolverResult {
  bool converged = false;
  double residual = 0;     // max |r_i| at the end
  int iterations = 0;
  int rank = 0;
  int dof = 0;
  std::vector<int> redundant;      // equation indices
  std::vector<bool> determined;    // per variable
};

struct SolverOptions {
  double tolerance = 1e-9;  // |r_i| below this counts as satisfied
  int maxIterations = 200;
};

// Solves in place (x is the start and the result). Never throws.
SolverResult solveEquations(std::vector<double>& x, const std::vector<SolverEquation>& eqs,
                            const SolverOptions& opt = {});

// Jacobian analysis only (no solving), at the given x.
SolverResult analyseEquations(const std::vector<double>& x, const std::vector<SolverEquation>& eqs);

} // namespace hcad::core
