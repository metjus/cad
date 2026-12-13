"""2D line views of the model (hidden-line removal) and overlays on the drawing.

Model axes and drawing views (the convention the modelling skill tells Claude):

    front   seen from -Y, X to the right, Z up
    top     seen from +Z, X to the right, Y up (the front face is at the bottom)
    right   seen from +X, Y to the right, Z up
    left    seen from -X, -Y to the right, Z up
    rear    seen from +Y, -X to the right, Z up
    bottom  seen from -Z, X to the right, -Y up
    iso     seen from (+1, -1, +1), Z up

The projection method (first or third angle) only decides where a view is
placed on the sheet, not what it shows, so it does not matter here.

Overlay: analysis.json views[].region says roughly where a view is on the
page. drawcad.cad.align finds the exact scale and position by matching the
model's edges with the drawing's lines, so a loose region (with dimensions
around the part) still works. Model lines are drawn on top in red (visible)
and blue dashes (hidden). Coverage = share of the model's visible edges that
lie on drawing lines; a low value means the shapes differ.
"""

from __future__ import annotations

from dataclasses import dataclass
from pathlib import Path

VIEW_DIRECTIONS: dict[str, tuple[tuple[float, float, float], tuple[float, float, float]]] = {
    # name: (direction from the centre towards the viewer, up)
    "front": ((0, -1, 0), (0, 0, 1)),
    "rear": ((0, 1, 0), (0, 0, 1)),
    "top": ((0, 0, 1), (0, 1, 0)),
    "bottom": ((0, 0, -1), (0, -1, 0)),
    "right": ((1, 0, 0), (0, 0, 1)),
    "left": ((-1, 0, 0), (0, 0, 1)),
    "iso": ((1, -1, 1), (0, 0, 1)),
}

MODEL_PX = 900  # longest side of a model-only view image
OVERLAY_PX = 1000  # longest side of an overlay image
VISIBLE = (0.85, 0.05, 0.05)  # overlay: model lines over the drawing
HIDDEN = (0.1, 0.35, 0.9)
PLAIN_VISIBLE = (0.1, 0.1, 0.12)  # model-only view: looks like a drawing
PLAIN_HIDDEN = (0.45, 0.45, 0.5)


class ViewError(ValueError):
    pass


Polyline = list[tuple[float, float]]


@dataclass
class LineView:
    name: str
    visible: list[Polyline]
    hidden: list[Polyline]

    def bounds(self) -> tuple[float, float, float, float]:
        pts = [p for line in self.visible + self.hidden for p in line]
        if not pts:
            raise ViewError(f"view '{self.name}' has no edges")
        xs, ys = [p[0] for p in pts], [p[1] for p in pts]
        return min(xs), min(ys), max(xs), max(ys)

    @property
    def size(self) -> tuple[float, float]:
        x0, y0, x1, y1 = self.bounds()
        return x1 - x0, y1 - y0


def _polyline(edge) -> Polyline:
    from build123d import GeomType

    if edge.geom_type == GeomType.LINE:
        ts = [0.0, 1.0]
    else:
        n = int(min(200, max(12, edge.length / 0.5)))
        ts = [i / n for i in range(n + 1)]
    return [(p.X, p.Y) for p in (edge.position_at(t) for t in ts)]


def line_view(part, name: str) -> LineView:
    """Visible and hidden edges of the part in one standard view, in mm."""
    if name not in VIEW_DIRECTIONS:
        raise ViewError(f"unknown view '{name}', use one of: {', '.join(VIEW_DIRECTIONS)}")
    direction, up = VIEW_DIRECTIONS[name]
    bb = part.bounding_box()
    center = bb.center()
    distance = 10 * max(bb.size.X, bb.size.Y, bb.size.Z, 1.0)
    norm = sum(c * c for c in direction) ** 0.5
    viewpoint = tuple(c + distance * d / norm for c, d in zip(center, direction, strict=True))
    out = part.drawing_view(viewpoint, up=up, look_at=center)
    return LineView(
        name=name,
        visible=[_polyline(e) for e in out.visible],
        hidden=[_polyline(e) for e in out.hidden],
    )


def _draw(page, view: LineView, transform, width: float, plain: bool = False) -> None:
    visible, hidden = (PLAIN_VISIBLE, PLAIN_HIDDEN) if plain else (VISIBLE, HIDDEN)
    for lines, color, dashes in ((view.hidden, hidden, "[6 4] 0"), (view.visible, visible, None)):
        shape = page.new_shape()
        for line in lines:
            shape.draw_polyline([transform(p) for p in line])
        shape.finish(color=color, width=width, dashes=dashes, closePath=False, stroke_opacity=0.9)
        shape.commit()


def render_view(view: LineView, path: Path) -> Path:
    """The model's line view alone, white background."""
    import pymupdf

    x0, y0, x1, y1 = view.bounds()
    w, h = max(x1 - x0, 1e-6), max(y1 - y0, 1e-6)
    margin = 30
    s = (MODEL_PX - 2 * margin) / max(w, h)
    doc = pymupdf.open()
    page = doc.new_page(width=w * s + 2 * margin, height=h * s + 2 * margin)
    _draw(page, view, lambda p: (margin + (p[0] - x0) * s, margin + (y1 - p[1]) * s), 1.6, True)
    page.get_pixmap(alpha=False).save(str(path))
    doc.close()
    return path


@dataclass
class OverlayResult:
    path: Path
    mm_per_px: float  # drawing scale found by the alignment
    coverage: float  # share of the model's visible edges lying on drawing lines
    mean_px: float  # mean distance of model edges to the nearest drawing line
    region_used: tuple[int, int, int, int]  # where the model landed on the image

    def to_dict(self) -> dict:
        return {
            "overlay": str(self.path),
            "mm_per_px": round(self.mm_per_px, 5),
            "coverage_pct": round(100 * self.coverage, 1),
            "mean_distance_px": round(self.mean_px, 2),
            "aligned_region": list(self.region_used),
        }


def fit_on_drawing(
    view: LineView, ink, region: tuple[int, int, int, int], fixed_k: float | None = None
):
    from drawcad.cad.align import fit_view

    rx0, ry0, rx1, ry1 = region
    if rx1 - rx0 <= 2 or ry1 - ry0 <= 2:
        raise ViewError(f"region {list(region)} is empty")
    try:
        return fit_view(view.visible or view.hidden, view.bounds(), ink, region, fixed_k=fixed_k)
    except ValueError as exc:
        raise ViewError(str(exc)) from exc


def render_overlay(view: LineView, image: Path, fit, path: Path) -> OverlayResult:
    """Model lines drawn over the drawing where the alignment placed them."""
    import pymupdf

    x0, y0, x1, y1 = view.bounds()
    w, h = max(x1 - x0, 1e-6), max(y1 - y0, 1e-6)
    ax0, ay0 = fit.ox, fit.oy
    ax1, ay1 = ax0 + w * fit.k, ay0 + h * fit.k
    rw, rh = ax1 - ax0, ay1 - ay0

    pad = 0.12  # show a little of the drawing around the part
    px0, py0 = ax0 - pad * rw, ay0 - pad * rh
    pw, ph = rw * (1 + 2 * pad), rh * (1 + 2 * pad)
    s = OVERLAY_PX / max(pw, ph)  # page points per image pixel

    img = pymupdf.Pixmap(str(image))
    doc = pymupdf.open()
    page = doc.new_page(width=pw * s, height=ph * s)
    page.draw_rect(page.rect, color=None, fill=(1, 1, 1))
    page.insert_image(
        pymupdf.Rect(-px0 * s, -py0 * s, (img.width - px0) * s, (img.height - py0) * s),
        filename=str(image),
        keep_proportion=False,
    )
    page.draw_rect(page.rect, color=None, fill=(1, 1, 1), fill_opacity=0.35)  # fade the drawing

    def transform(p):
        ix, iy = fit.to_image(p[0], p[1], x0, y1)
        return ((ix - px0) * s, (iy - py0) * s)

    _draw(page, view, transform, 1.4)
    page.get_pixmap(alpha=False).save(str(path))
    doc.close()
    return OverlayResult(
        path,
        1 / fit.k,
        fit.coverage,
        fit.mean_px,
        (round(ax0), round(ay0), round(ax1), round(ay1)),
    )


def draw_views(part, specs: list[dict], out_dir: Path) -> list[dict]:
    """Render each spec {"view": name, "image"?: path, "region"?: [x0,y0,x1,y1], "id"?: "V1",
    "detail"?: bool}.

    Views with an image and a region are aligned on the drawing. All
    non-detail views on one sheet share the drawing's scale, so after a first
    independent fit each is fitted again at the common (median) scale.
    """
    import statistics

    out_dir.mkdir(parents=True, exist_ok=True)
    results: list[dict] = []
    views: dict[int, LineView] = {}
    for i, spec in enumerate(specs):
        name = spec.get("view", "")
        tag = spec.get("id") or name
        entry: dict = {"view": name, "id": spec.get("id")}
        try:
            view = line_view(part, name)
            views[i] = view
            w, h = view.size
            entry["model_size_mm"] = [round(w, 4), round(h, 4)]
            entry["png"] = str(render_view(view, out_dir / f"{tag}-model.png"))
        except (ViewError, RuntimeError, ValueError) as exc:
            entry["error"] = str(exc)
        results.append(entry)

    inks: dict[str, object] = {}
    fits: dict[int, object] = {}
    for i, spec in enumerate(specs):
        if i not in views or not (spec.get("image") and spec.get("region")):
            continue
        try:
            if spec["image"] not in inks:
                from drawcad.cad.align import load_ink

                inks[spec["image"]] = load_ink(Path(spec["image"]))
            fits[i] = fit_on_drawing(views[i], inks[spec["image"]], tuple(spec["region"]))
        except (ViewError, RuntimeError, ValueError) as exc:
            results[i]["overlay_error"] = str(exc)

    # one scale per sheet (detail views have their own)
    by_sheet: dict[str, list[int]] = {}
    for i in fits:
        if specs[i].get("view") != "iso" and not specs[i].get("detail"):
            by_sheet.setdefault(specs[i]["image"], []).append(i)
    for image, idx in by_sheet.items():
        if len(idx) < 2:
            continue
        common = statistics.median(fits[i].k for i in idx)
        for i in idx:
            try:
                refit = fit_on_drawing(
                    views[i], inks[image], tuple(specs[i]["region"]), fixed_k=common
                )
            except ViewError:
                continue
            if refit.mean_px <= fits[i].mean_px * 1.5:
                fits[i] = refit

    for i, fit in fits.items():
        tag = specs[i].get("id") or specs[i].get("view")
        try:
            overlay = render_overlay(
                views[i], Path(specs[i]["image"]), fit, out_dir / f"{tag}-overlay.png"
            )
            results[i].update(overlay.to_dict())
        except (ViewError, RuntimeError, ValueError) as exc:
            results[i]["overlay_error"] = str(exc)
    return results
