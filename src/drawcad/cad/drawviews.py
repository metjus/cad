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

Overlay: the drawing's view region (the tight box around the part outline in
that view, from analysis.json views[].region) is scaled to fit the model's 2D
outline; model lines are drawn on top in red (visible) and blue dashes
(hidden). The ratio of width to height of both is compared: a large
difference means a proportion is wrong, even if every checked dimension
passes.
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
    model_aspect: float  # width / height of the model's outline in this view
    drawing_aspect: float  # width / height of the region in the drawing
    aspect_error_pct: float
    mm_per_px: float  # drawing scale implied by the fit

    def to_dict(self) -> dict:
        return {
            "overlay": str(self.path),
            "model_aspect": round(self.model_aspect, 4),
            "drawing_aspect": round(self.drawing_aspect, 4),
            "aspect_error_pct": round(self.aspect_error_pct, 2),
            "mm_per_px": round(self.mm_per_px, 5),
        }


def render_overlay(
    view: LineView, image: Path, region: tuple[int, int, int, int], path: Path
) -> OverlayResult:
    """Model lines drawn over the view's region of the drawing image."""
    import pymupdf

    rx0, ry0, rx1, ry1 = region
    rw, rh = rx1 - rx0, ry1 - ry0
    if rw <= 2 or rh <= 2:
        raise ViewError(f"region {list(region)} is empty")
    x0, y0, x1, y1 = view.bounds()
    w, h = max(x1 - x0, 1e-6), max(y1 - y0, 1e-6)

    pad = 0.08  # show a little of the drawing around the region
    px0, py0 = rx0 - pad * rw, ry0 - pad * rh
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
    # model -> page: fit the outline into the region, keep proportions, centre it
    k = min(rw / w, rh / h)  # image pixels per mm
    ox = rx0 + (rw - w * k) / 2
    oy = ry0 + (rh - h * k) / 2

    def transform(p):
        return ((ox + (p[0] - x0) * k - px0) * s, (oy + (y1 - p[1]) * k - py0) * s)

    _draw(page, view, transform, 1.4)
    page.get_pixmap(alpha=False).save(str(path))
    doc.close()

    model_aspect, drawing_aspect = w / h, rw / rh
    error = abs(model_aspect / drawing_aspect - 1) * 100
    return OverlayResult(path, model_aspect, drawing_aspect, error, 1 / k)


def draw_views(part, specs: list[dict], out_dir: Path) -> list[dict]:
    """Render each spec {"view": name, "image"?: path, "region"?: [x0,y0,x1,y1], "id"?: "V1"}."""
    out_dir.mkdir(parents=True, exist_ok=True)
    results = []
    for spec in specs:
        name = spec.get("view", "")
        tag = spec.get("id") or name
        entry: dict = {"view": name, "id": spec.get("id")}
        try:
            view = line_view(part, name)
            w, h = view.size
            entry["model_size_mm"] = [round(w, 4), round(h, 4)]
            entry["png"] = str(render_view(view, out_dir / f"{tag}-model.png"))
            if spec.get("image") and spec.get("region"):
                overlay = render_overlay(
                    view, Path(spec["image"]), tuple(spec["region"]), out_dir / f"{tag}-overlay.png"
                )
                entry.update(overlay.to_dict())
        except (ViewError, RuntimeError, ValueError) as exc:
            entry["error"] = str(exc)
        results.append(entry)
    return results
