#include "core/ConstraintSolver.h"

#include <algorithm>
#include <cmath>
#include <limits>

namespace hcad::core {

namespace {

using Matrix = std::vector<std::vector<double>>;

std::vector<double> evaluate(const std::vector<double>& x, const std::vector<SolverEquation>& eqs) {
  std::vector<double> r(eqs.size());
  for (size_t i = 0; i < eqs.size(); ++i) {
    const double v = eqs[i].f(x);
    r[i] = std::isfinite(v) ? v : 1e12;
  }
  return r;
}

double maxAbs(const std::vector<double>& v) {
  double m = 0;
  for (double a : v) m = std::max(m, std::abs(a));
  return m;
}

double sumSq(const std::vector<double>& v) {
  double s = 0;
  for (double a : v) s += a * a;
  return s;
}

// Central-difference Jacobian (m x n).
Matrix jacobian(const std::vector<double>& x0, const std::vector<SolverEquation>& eqs) {
  const size_t m = eqs.size(), n = x0.size();
  Matrix J(m, std::vector<double>(n, 0.0));
  std::vector<double> x = x0;
  for (size_t j = 0; j < n; ++j) {
    const double h = 1e-6 * std::max(1.0, std::abs(x0[j]));
    x[j] = x0[j] + h;
    const auto rp = evaluate(x, eqs);
    x[j] = x0[j] - h;
    const auto rm = evaluate(x, eqs);
    x[j] = x0[j];
    for (size_t i = 0; i < m; ++i) J[i][j] = (rp[i] - rm[i]) / (2 * h);
  }
  return J;
}

// Solves A y = b for a small dense symmetric positive (semi)definite A with
// Gaussian elimination and partial pivoting. Returns false if singular.
bool solveDense(Matrix A, std::vector<double> b, std::vector<double>& y) {
  const size_t n = b.size();
  for (size_t c = 0; c < n; ++c) {
    size_t piv = c;
    for (size_t r = c + 1; r < n; ++r)
      if (std::abs(A[r][c]) > std::abs(A[piv][c])) piv = r;
    if (std::abs(A[piv][c]) < 1e-300) return false;
    std::swap(A[piv], A[c]);
    std::swap(b[piv], b[c]);
    for (size_t r = c + 1; r < n; ++r) {
      const double f = A[r][c] / A[c][c];
      if (f == 0) continue;
      for (size_t k = c; k < n; ++k) A[r][k] -= f * A[c][k];
      b[r] -= f * b[c];
    }
  }
  y.assign(n, 0.0);
  for (size_t i = n; i-- > 0;) {
    double s = b[i];
    for (size_t k = i + 1; k < n; ++k) s -= A[i][k] * y[k];
    y[i] = s / A[i][i];
  }
  for (double v : y)
    if (!std::isfinite(v)) return false;
  return true;
}

} // namespace

SolverResult analyseEquations(const std::vector<double>& x, const std::vector<SolverEquation>& eqs) {
  SolverResult res;
  const size_t n = x.size(), m = eqs.size();
  res.determined.assign(n, false);
  if (m == 0) {
    res.dof = static_cast<int>(n);
    res.converged = true;
    return res;
  }
  const Matrix J = jacobian(x, eqs);

  // Redundant equations: modified Gram-Schmidt over the rows in order. A row
  // that is (numerically) a combination of earlier rows adds nothing.
  std::vector<std::vector<double>> basis;
  for (size_t i = 0; i < m; ++i) {
    std::vector<double> v = J[i];
    const double norm0 = std::sqrt(sumSq(v));
    for (const auto& q : basis) {
      double d = 0;
      for (size_t k = 0; k < n; ++k) d += v[k] * q[k];
      for (size_t k = 0; k < n; ++k) v[k] -= d * q[k];
    }
    const double norm = std::sqrt(sumSq(v));
    if (norm0 < 1e-12 || norm < 1e-7 * std::max(1.0, norm0)) {
      res.redundant.push_back(static_cast<int>(i));
      continue;
    }
    for (double& a : v) a /= norm;
    basis.push_back(std::move(v));
  }
  res.rank = static_cast<int>(basis.size());
  res.dof = static_cast<int>(n) - res.rank;

  // Determined variables: reduced row echelon form; a pivot variable is
  // fixed when its row has no entries in the free columns.
  Matrix R = J;
  std::vector<int> pivotCol;
  size_t row = 0;
  for (size_t c = 0; c < n && row < m; ++c) {
    size_t piv = row;
    for (size_t r = row + 1; r < m; ++r)
      if (std::abs(R[r][c]) > std::abs(R[piv][c])) piv = r;
    double colMax = 0;
    for (size_t r = 0; r < m; ++r) colMax = std::max(colMax, std::abs(J[r][c]));
    if (std::abs(R[piv][c]) < 1e-7 * std::max(1.0, colMax)) continue;
    std::swap(R[piv], R[row]);
    const double p = R[row][c];
    for (size_t k = 0; k < n; ++k) R[row][k] /= p;
    for (size_t r = 0; r < m; ++r) {
      if (r == row || R[r][c] == 0) continue;
      const double f = R[r][c];
      for (size_t k = 0; k < n; ++k) R[r][k] -= f * R[row][k];
    }
    pivotCol.push_back(static_cast<int>(c));
    ++row;
  }
  std::vector<bool> isPivot(n, false);
  for (int c : pivotCol) isPivot[static_cast<size_t>(c)] = true;
  for (size_t i = 0; i < pivotCol.size(); ++i) {
    bool fixed = true;
    for (size_t c = 0; c < n && fixed; ++c)
      if (!isPivot[c] && std::abs(R[i][c]) > 1e-7) fixed = false;
    res.determined[static_cast<size_t>(pivotCol[i])] = fixed;
  }
  return res;
}

SolverResult solveEquations(std::vector<double>& x, const std::vector<SolverEquation>& eqs, const SolverOptions& opt) {
  const size_t m = eqs.size(), n = x.size();
  std::vector<double> r = evaluate(x, eqs);
  double cost = sumSq(r);
  int it = 0;
  if (m > 0 && n > 0) {
    double lambda = 1e-10;
    for (; it < opt.maxIterations; ++it) {
      if (maxAbs(r) < opt.tolerance) break;
      const Matrix J = jacobian(x, eqs);
      // A = J J^T + lambda I  (m x m)
      Matrix A(m, std::vector<double>(m, 0.0));
      double trace = 0;
      for (size_t i = 0; i < m; ++i)
        for (size_t k = i; k < m; ++k) {
          double s = 0;
          for (size_t j = 0; j < n; ++j) s += J[i][j] * J[k][j];
          A[i][k] = A[k][i] = s;
          if (i == k) trace += s;
        }
      const double scale = std::max(trace / static_cast<double>(m), 1e-12);
      bool improved = false;
      while (lambda < 1e10) {
        Matrix Al = A;
        for (size_t i = 0; i < m; ++i) Al[i][i] += lambda * scale;
        std::vector<double> y;
        if (!solveDense(Al, r, y)) {
          lambda *= 10;
          continue;
        }
        std::vector<double> xn = x;
        for (size_t j = 0; j < n; ++j) {
          double d = 0;
          for (size_t i = 0; i < m; ++i) d += J[i][j] * y[i];
          xn[j] -= d;
        }
        const auto rn = evaluate(xn, eqs);
        const double cn = sumSq(rn);
        if (cn < cost) {
          x = std::move(xn);
          r = rn;
          cost = cn;
          lambda = std::max(lambda / 10, 1e-12);
          improved = true;
          break;
        }
        lambda *= 10;
      }
      if (!improved) break;
    }
  }
  SolverResult res = analyseEquations(x, eqs);
  res.residual = maxAbs(r);
  res.converged = res.residual < std::max(opt.tolerance * 1e3, 1e-7);
  res.iterations = it;
  return res;
}

} // namespace hcad::core
