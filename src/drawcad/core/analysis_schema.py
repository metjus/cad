"""Data model of analysis.json (see docs/ARCHITECTURE.md, chapter 7).

This module is the single source of truth for the format. The JSON Schema in
docs/analysis.schema.json is generated from it.

All lengths are in millimetres, all angles in degrees.
"""

from __future__ import annotations

import json
from pathlib import Path
from typing import Literal

from pydantic import BaseModel, ConfigDict, Field, model_validator

SCHEMA_VERSION = 1

DimensionKind = Literal[
    "linear", "diameter", "radius", "angle", "depth", "thread", "position", "thickness"
]
DimensionSource = Literal["drawing", "derived", "standard", "user", "estimated", "missing"]
FeatureType = Literal[
    "base",
    "hole",
    "thread",
    "fillet",
    "chamfer",
    "slot",
    "pocket",
    "boss",
    "rib",
    "groove",
    "cutout",
    "pattern",
    "other",
]
ViewType = Literal[
    "front", "top", "right", "left", "bottom", "rear", "iso", "section", "detail", "photo", "other"
]


class _Model(BaseModel):
    model_config = ConfigDict(extra="forbid")


class Tolerance(_Model):
    """Tolerance of one dimension.

    general:   the drawing's general tolerance applies (drawing.general_tolerance)
    symmetric: +/- plus
    limits:    value + lower .. value + upper
    fit:       ISO 286 fit such as H7; upper/lower are the resolved deviations in mm
    """

    type: Literal["general", "symmetric", "limits", "fit"] = "general"
    plus: float | None = None
    upper: float | None = None
    lower: float | None = None
    fit: str | None = None

    @model_validator(mode="after")
    def _check_fields(self) -> Tolerance:
        if self.type == "symmetric" and (self.plus is None or self.plus < 0):
            raise ValueError("symmetric tolerance needs a non-negative 'plus'")
        if self.type == "limits":
            if self.upper is None or self.lower is None:
                raise ValueError("limits tolerance needs 'upper' and 'lower'")
            if self.lower > self.upper:
                raise ValueError("limits tolerance: 'lower' is greater than 'upper'")
        if self.type == "fit" and not self.fit:
            raise ValueError("fit tolerance needs 'fit', for example 'H7'")
        return self


class Envelope(_Model):
    x: float = Field(gt=0)
    y: float = Field(gt=0)
    z: float = Field(gt=0)


class Part(_Model):
    name: str
    description: str = ""
    material: str | None = None
    purpose: Literal["fdm", "machining", "other", "unknown"] = "unknown"
    envelope_mm: Envelope | None = None


class View(_Model):
    id: str = Field(pattern=r"^V\d+$")
    source: str
    type: ViewType
    label: str = ""
    scale: str | None = None
    region: tuple[int, int, int, int] | None = Field(
        default=None, description="Pixel rectangle [x0, y0, x1, y1] of the view in the source image"
    )


class Scale(_Model):
    declared: str | None = None
    consistent: bool | None = None
    note: str = ""


class Drawing(_Model):
    projection: Literal["first_angle", "third_angle", "unknown"] = "unknown"
    scale: Scale = Scale()
    general_tolerance: str | None = Field(default=None, description="For example 'ISO 2768-m'")
    title_block: dict[str, str] = {}


class Units(_Model):
    source: Literal["mm", "inch"] = "mm"
    model: Literal["mm"] = "mm"


class Dimension(_Model):
    id: str = Field(pattern=r"^D\d+$")
    name: str
    kind: DimensionKind
    value: float | None = None
    tolerance: Tolerance = Tolerance()
    belongs_to: str | None = Field(default=None, description="Feature id, for example 'F2'")
    view: str | None = None
    source: DimensionSource
    confidence: float | None = Field(default=None, ge=0, le=1)
    reasoning: str | None = None

    @model_validator(mode="after")
    def _check_source(self) -> Dimension:
        if self.source == "missing":
            if self.value is not None:
                raise ValueError(f"{self.id}: a missing dimension must have value null")
        elif self.value is None:
            raise ValueError(f"{self.id}: value is null but source is '{self.source}'")
        if self.source == "estimated" and (self.confidence is None or not self.reasoning):
            raise ValueError(f"{self.id}: an estimated dimension needs confidence and reasoning")
        if self.source == "derived" and not self.reasoning:
            raise ValueError(f"{self.id}: a derived dimension needs reasoning")
        return self


class Pattern(_Model):
    type: Literal["linear", "circular", "grid", "other"]
    count: int = Field(ge=1)
    pitch_dim: str | None = None
    note: str = ""


class Thread(_Model):
    designation: str = Field(description="For example 'M4x0.7'")
    standard: str = "ISO 261"
    length: float | None = None
    modeled_as: Literal["core_diameter", "nominal_diameter"] = "core_diameter"
    core_diameter: float | None = None


class Feature(_Model):
    id: str = Field(pattern=r"^F\d+$")
    type: FeatureType
    description: str
    dimensions: list[str] = []
    count: int = Field(default=1, ge=1)
    through: bool | None = None
    pattern: Pattern | None = None
    thread: Thread | None = None


class Estimate(_Model):
    value: float
    confidence: float = Field(ge=0, le=1)
    reasoning: str
    basis: list[str] = []


class Resolution(_Model):
    method: Literal["user", "estimated", "stopped"]
    value: float | None = None


class Issue(_Model):
    id: str = Field(pattern=r"^I\d+$")
    kind: Literal["missing", "conflict", "ambiguous", "illegible"]
    severity: Literal["blocking", "warning"]
    message: str
    dimension: str | None = None
    features: list[str] = []
    estimate: Estimate | None = None
    resolution: Resolution | None = None


class Analysis(_Model):
    schema_version: Literal[1] = SCHEMA_VERSION
    mode: Literal["drawing", "photo"]
    approximate: bool = False
    units: Units = Units()
    part: Part
    views: list[View] = []
    drawing: Drawing = Drawing()
    dimensions: list[Dimension]
    features: list[Feature] = []
    issues: list[Issue] = []

    @model_validator(mode="after")
    def _check_references(self) -> Analysis:
        errors: list[str] = []
        for kind, items in (
            ("dimension", self.dimensions),
            ("feature", self.features),
            ("view", self.views),
            ("issue", self.issues),
        ):
            seen: set[str] = set()
            for item in items:
                if item.id in seen:
                    errors.append(f"duplicate {kind} id {item.id}")
                seen.add(item.id)

        dim_ids = {d.id for d in self.dimensions}
        feat_ids = {f.id for f in self.features}
        view_ids = {v.id for v in self.views}
        for d in self.dimensions:
            if d.belongs_to and d.belongs_to not in feat_ids:
                errors.append(f"{d.id}: belongs_to {d.belongs_to} is not a feature id")
            if d.view and d.view not in view_ids:
                errors.append(f"{d.id}: view {d.view} is not a view id")
        for f in self.features:
            for ref in f.dimensions:
                if ref not in dim_ids:
                    errors.append(f"{f.id}: dimension {ref} does not exist")
        for i in self.issues:
            if i.dimension and i.dimension not in dim_ids:
                errors.append(f"{i.id}: dimension {i.dimension} does not exist")
            for ref in i.features:
                if ref not in feat_ids:
                    errors.append(f"{i.id}: feature {ref} does not exist")
        for d in self.dimensions:
            if d.source == "missing" and not any(i.dimension == d.id for i in self.issues):
                errors.append(f"{d.id}: missing dimension has no issue describing it")
        if errors:
            raise ValueError("; ".join(errors))
        return self

    # --- convenience -----------------------------------------------------

    def dimension(self, dim_id: str) -> Dimension:
        for d in self.dimensions:
            if d.id == dim_id:
                return d
        raise KeyError(dim_id)

    def blocking_issues(self) -> list[Issue]:
        return [i for i in self.issues if i.severity == "blocking" and i.resolution is None]

    def is_ready_for_modeling(self) -> bool:
        return not self.blocking_issues() and all(d.value is not None for d in self.dimensions)


def load_analysis(path: Path) -> Analysis:
    return Analysis.model_validate_json(path.read_text(encoding="utf-8"))


def save_analysis(analysis: Analysis, path: Path) -> None:
    path.write_text(analysis.model_dump_json(indent=2, exclude_none=True) + "\n", encoding="utf-8")


def json_schema() -> str:
    return json.dumps(Analysis.model_json_schema(), indent=2, ensure_ascii=False) + "\n"


def tool_json_schema() -> dict:
    """The analysis schema with every $ref inlined, for an MCP tool parameter.

    A tool's parameter schema is nested under the tool's input schema, where "#/$defs/..."
    would point to the wrong place, so the definitions are substituted in.
    """
    return inline_refs(Analysis.model_json_schema())


def inline_refs(schema: dict, drop: tuple[str, ...] = ()) -> dict:
    """A JSON schema with its $defs substituted in; `drop` removes top-level properties."""
    schema = dict(schema)
    defs = schema.pop("$defs", {})
    if drop:
        schema["properties"] = {
            k: v for k, v in schema.get("properties", {}).items() if k not in drop
        }

    def inline(node):
        if isinstance(node, dict):
            ref = node.get("$ref")
            if isinstance(ref, str) and ref.startswith("#/$defs/"):
                rest = {k: v for k, v in node.items() if k != "$ref"}
                return {**inline(defs[ref.split("/")[-1]]), **inline(rest)}
            return {k: inline(v) for k, v in node.items()}
        if isinstance(node, list):
            return [inline(v) for v in node]
        return node

    return inline(schema)


# --- lenient input ------------------------------------------------------------

_VIEW_TYPES = {
    "isometric": "iso",
    "isometric view": "iso",
    "axonometric": "iso",
    "3d": "iso",
    "back": "rear",
    "sectional": "section",
    "section view": "section",
    "cross_section": "section",
    "cross-section": "section",
    "side": "right",
    "right side": "right",
    "left side": "left",
    "plan": "top",
    "elevation": "front",
}
_DIMENSION_KINDS = {
    "length": "linear",
    "width": "linear",
    "height": "linear",
    "distance": "linear",
    "dia": "diameter",
    "angular": "angle",
    "rad": "radius",
}


def _key(value) -> str:
    return str(value).strip().lower()


def normalize_analysis(data: dict) -> tuple[dict, list[str]]:
    """Fix harmless spelling variants before validation.

    Returns the corrected copy and a list of what was changed. Only obvious variants are
    mapped (case, hyphens, synonyms, fractional pixels); everything else is left for the
    validator to report.
    """
    import copy

    if not isinstance(data, dict):
        return data, []
    data = copy.deepcopy(data)
    notes: list[str] = []

    def enum(container: dict, field: str, allowed: tuple[str, ...], synonyms=None, where=""):
        if not isinstance(container, dict) or field not in container:
            return
        raw = container[field]
        if not isinstance(raw, str) or raw in allowed:
            return
        k = _key(raw)
        candidates = (k, k.replace("-", "_").replace(" ", "_"))
        for c in candidates:
            if c in allowed:
                container[field] = c
                break
            if synonyms and c in synonyms:
                container[field] = synonyms[c]
                break
        else:
            if synonyms and k in synonyms:
                container[field] = synonyms[k]
        if container[field] != raw:
            notes.append(f"{where}{field} '{raw}' -> '{container[field]}'")

    drawing = data.get("drawing")
    if isinstance(drawing, dict):
        enum(drawing, "projection", ("first_angle", "third_angle", "unknown"), where="drawing.")
        block = drawing.get("title_block")
        if isinstance(block, dict):
            cleaned = {str(k): str(v) for k, v in block.items() if v is not None}
            if cleaned != block:
                drawing["title_block"] = cleaned
                notes.append("drawing.title_block values converted to text")
        elif block is None and "title_block" in drawing:
            drawing.pop("title_block")
    part = data.get("part")
    if isinstance(part, dict):
        enum(part, "purpose", ("fdm", "machining", "other", "unknown"), where="part.")

    view_types = (
        "front", "top", "right", "left", "bottom", "rear", "iso", "section", "detail",
        "photo", "other",
    )  # fmt: skip
    for view in data.get("views") or []:
        if not isinstance(view, dict):
            continue
        enum(view, "type", view_types, _VIEW_TYPES, where=f"{view.get('id', 'view')}.")
        region = view.get("region")
        if isinstance(region, list | tuple) and all(isinstance(v, int | float) for v in region):
            rounded = [int(round(v)) for v in region]
            if rounded != list(region):
                view["region"] = rounded
                notes.append(f"{view.get('id', 'view')}.region rounded to whole pixels")

    dim_kinds = (
        "linear", "diameter", "radius", "angle", "depth", "thread", "position", "thickness",
    )  # fmt: skip
    for dim in data.get("dimensions") or []:
        if not isinstance(dim, dict):
            continue
        where = f"{dim.get('id', 'dimension')}."
        enum(dim, "kind", dim_kinds, _DIMENSION_KINDS, where=where)
        enum(
            dim,
            "source",
            ("drawing", "derived", "standard", "user", "estimated", "missing"),
            where=where,
        )
        conf = dim.get("confidence")
        if isinstance(conf, int | float) and 1 < conf <= 100:
            dim["confidence"] = conf / 100
            notes.append(f"{where}confidence {conf} read as percent")
        tol = dim.get("tolerance")
        if tol is None and "tolerance" in dim:
            dim.pop("tolerance")
        elif isinstance(tol, dict):
            enum(tol, "type", ("general", "symmetric", "limits", "fit"), where=where + "tolerance.")
    for feat in data.get("features") or []:
        if isinstance(feat, dict):
            enum(
                feat,
                "type",
                (
                    "base",
                    "hole",
                    "thread",
                    "fillet",
                    "chamfer",
                    "slot",
                    "pocket",
                    "boss",
                    "rib",
                    "groove",
                    "cutout",
                    "pattern",
                    "other",
                ),  # fmt: skip
                where=f"{feat.get('id', 'feature')}.",
            )
    for issue in data.get("issues") or []:
        if isinstance(issue, dict):
            where = f"{issue.get('id', 'issue')}."
            enum(issue, "kind", ("missing", "conflict", "ambiguous", "illegible"), where=where)
            enum(issue, "severity", ("blocking", "warning"), where=where)
    return data, notes
