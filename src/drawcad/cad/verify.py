"""Compare the built solid with the dimension table of analysis.json.

The expected value always comes from analysis.json. model.py only says where
to measure (CHECKS); its parameters are never used as the expected value.
"""

from __future__ import annotations

from dataclasses import asdict, dataclass, field
from typing import Literal

from build123d import Shape

from drawcad.cad.measure import MeasureError, measure_check
from drawcad.cad.validity import ValidityReport, check_validity
from drawcad.core.analysis_schema import Analysis

MAX_DEVIATION_MM = 0.01

RowStatus = Literal["ok", "fail", "unverifiable", "no_check", "error", "unknown_dimension"]


@dataclass
class VerifyRow:
    dim: str
    name: str
    expected: float | None
    measured: float | None
    deviation: float | None
    status: RowStatus
    source: str | None
    check: str | None
    message: str = ""


@dataclass
class VerifyReport:
    ok: bool
    validity: ValidityReport
    rows: list[VerifyRow] = field(default_factory=list)
    max_deviation_mm: float = MAX_DEVIATION_MM

    @property
    def failures(self) -> list[VerifyRow]:
        return [r for r in self.rows if r.status not in ("ok", "unverifiable")]

    def to_dict(self) -> dict:
        data = asdict(self)
        data["validity"] = self.validity.to_dict()
        return data

    def summary(self) -> str:
        """Short plain-text summary, also returned to Claude by the MCP server."""
        lines = []
        if not self.validity.ok:
            lines += [f"INVALID SOLID: {e}" for e in self.validity.errors]
        for r in self.rows:
            if r.status == "ok":
                continue
            if r.status == "fail":
                lines.append(
                    f"{r.dim} ({r.name}): expected {r.expected:.4f}, measured {r.measured:.4f}, "
                    f"deviation {r.deviation:+.4f} mm"
                )
            else:
                lines.append(f"{r.dim} ({r.name}): {r.status} {r.message}".rstrip())
        passed = sum(1 for r in self.rows if r.status == "ok")
        head = "PASS" if self.ok else "FAIL"
        total = len(self.rows)
        lines.insert(0, f"{head}: {passed}/{total} dimensions within {MAX_DEVIATION_MM} mm")
        return "\n".join(lines)


def verify(shape: Shape, checks: list[dict], analysis: Analysis) -> VerifyReport:
    validity = check_validity(shape)
    dims = {d.id: d for d in analysis.dimensions}
    checks_by_dim: dict[str, list[dict]] = {}
    rows: list[VerifyRow] = []

    for check in checks:
        if check["dim"] not in dims:
            rows.append(
                VerifyRow(
                    dim=check["dim"],
                    name="",
                    expected=None,
                    measured=None,
                    deviation=None,
                    status="unknown_dimension",
                    source=None,
                    check=check["kind"],
                    message="CHECKS refers to a dimension that is not in analysis.json",
                )
            )
            continue
        checks_by_dim.setdefault(check["dim"], []).append(check)

    for dim in analysis.dimensions:
        dim_checks = checks_by_dim.get(dim.id, [])
        base = {"dim": dim.id, "name": dim.name, "expected": dim.value, "source": dim.source}
        if not dim_checks:
            rows.append(
                VerifyRow(
                    **base,
                    measured=None,
                    deviation=None,
                    status="no_check",
                    check=None,
                    message="add a check or check.unverifiable(...) to CHECKS",
                )
            )
            continue
        for check in dim_checks:
            if check["kind"] == "unverifiable":
                rows.append(
                    VerifyRow(
                        **base,
                        measured=None,
                        deviation=None,
                        status="unverifiable",
                        check="unverifiable",
                        message=check["params"].get("reason", ""),
                    )
                )
                continue
            if dim.value is None:
                rows.append(
                    VerifyRow(
                        **base,
                        measured=None,
                        deviation=None,
                        status="error",
                        check=check["kind"],
                        message="the dimension has no value yet",
                    )
                )
                continue
            if dim.kind == "angle":
                rows.append(
                    VerifyRow(
                        **base,
                        measured=None,
                        deviation=None,
                        status="error",
                        check=check["kind"],
                        message="angles are not measured yet; use check.unverifiable",
                    )
                )
                continue
            try:
                measured = measure_check(shape, check)
            except (MeasureError, KeyError, ValueError) as exc:
                rows.append(
                    VerifyRow(
                        **base,
                        measured=None,
                        deviation=None,
                        status="error",
                        check=check["kind"],
                        message=str(exc),
                    )
                )
                continue
            deviation = measured - dim.value
            status: RowStatus = "ok" if abs(deviation) <= MAX_DEVIATION_MM + 1e-9 else "fail"
            rows.append(
                VerifyRow(
                    **base,
                    measured=measured,
                    deviation=deviation,
                    status=status,
                    check=check["kind"],
                )
            )

    ok = validity.ok and all(r.status in ("ok", "unverifiable") for r in rows)
    return VerifyReport(ok=ok, validity=validity, rows=rows)
