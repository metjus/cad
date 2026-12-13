"""Find where a model view sits on the drawing, independent of a precise region.

The region from analysis.json only says roughly where a view is. Here the
model's visible edges are matched against the drawing's ink (dark pixels):
for a range of scales, the best position is found at once by correlating a
picture of the model's edges with a "nearness to ink" map (FFT), then the best
candidate is refined on the full-resolution image. Dimension lines and text
match nothing in the model, so they barely move the result.

The result also tells how much of the model's outline lies on drawing lines
(coverage): a low value means the model and the drawing really differ, or the
view is not the one named.
"""

from __future__ import annotations

from dataclasses import dataclass
from pathlib import Path

import numpy as np

INK_LEVEL = 170  # grey values below this are drawing lines
NEAR_PX = 2.5  # a model point within this distance of ink counts as matched
COARSE_PX = 700  # long side of the image used for the coarse search
SAMPLE_STEP_PX = 2.0  # spacing of the model edge samples at the drawing's scale


@dataclass
class Fit:
    k: float  # image pixels per mm
    ox: float  # image x of the model's minimum x
    oy: float  # image y of the model's maximum y (image y grows downwards)
    coverage: float  # share of model edge points that lie on drawing ink
    mean_px: float  # mean distance of model edge points to ink, capped

    def to_image(self, x: float, y: float, x0: float, y1: float) -> tuple[float, float]:
        return self.ox + (x - x0) * self.k, self.oy + (y1 - y) * self.k


def load_ink(image: Path) -> np.ndarray:
    """Boolean array, True where the drawing has a line."""
    import pymupdf

    pix = pymupdf.Pixmap(str(image))
    if pix.alpha:
        pix = pymupdf.Pixmap(pix, 0)
    if pix.n != 1:
        pix = pymupdf.Pixmap(pymupdf.csGRAY, pix)
    grey = np.frombuffer(pix.samples, dtype=np.uint8).reshape(pix.height, pix.stride)
    return grey[:, : pix.width] < INK_LEVEL


def _samples(lines: list[list[tuple[float, float]]], step_mm: float) -> np.ndarray:
    """Points along the polylines, about step_mm apart, in model mm."""
    out = []
    for line in lines:
        pts = np.asarray(line, dtype=float)
        for a, b in zip(pts[:-1], pts[1:], strict=True):
            n = max(1, int(np.ceil(np.linalg.norm(b - a) / step_mm)))
            t = np.linspace(0.0, 1.0, n, endpoint=False)[:, None]
            out.append(a + (b - a) * t)
        out.append(pts[-1:])
    return np.concatenate(out) if out else np.zeros((0, 2))


def _nearness(ink: np.ndarray) -> tuple[np.ndarray, np.ndarray]:
    from scipy.ndimage import distance_transform_edt

    dist = distance_transform_edt(~ink)
    return dist, np.exp(-dist / 2.0)


def fit_view(
    lines: list[list[tuple[float, float]]],
    bounds: tuple[float, float, float, float],
    ink: np.ndarray,
    region: tuple[float, float, float, float],
    scale_range: tuple[float, float] = (0.55, 1.15),
    fixed_k: float | None = None,
) -> Fit:
    """Best scale and position of the model view inside (a padded) region."""
    from scipy.signal import fftconvolve

    x0, y0, x1, y1 = bounds
    w, h = max(x1 - x0, 1e-6), max(y1 - y0, 1e-6)
    rx0, ry0, rx1, ry1 = region
    rw, rh = max(rx1 - rx0, 2), max(ry1 - ry0, 2)
    pad = 0.25
    cx0 = int(max(0, rx0 - pad * rw))
    cy0 = int(max(0, ry0 - pad * rh))
    cx1 = int(min(ink.shape[1], rx1 + pad * rw))
    cy1 = int(min(ink.shape[0], ry1 + pad * rh))
    crop = ink[cy0:cy1, cx0:cx1]
    if crop.size == 0 or not crop.any():
        raise ValueError("the view region contains no drawing lines")

    k_region = min(rw / w, rh / h)
    if fixed_k is not None:
        ks = fixed_k * np.linspace(0.98, 1.02, 5)
    else:
        ks = k_region * np.linspace(scale_range[0], scale_range[1], 25)

    # coarse search on a reduced image
    f = min(1.0, COARSE_PX / max(crop.shape))
    if f < 1.0:
        from scipy.ndimage import zoom

        small = zoom(crop.astype(float), f, order=1) > 0.2
    else:
        small = crop
    _, near_small = _nearness(small)
    best = (-1.0, 0.0, 0.0, 0.0)
    for k in ks:
        kk = k * f
        if w * kk >= small.shape[1] or h * kk >= small.shape[0] or w * kk < 4 or h * kk < 4:
            continue
        pts = _samples(lines, max(SAMPLE_STEP_PX / kk, 1e-3))
        kernel = np.zeros((int(h * kk) + 2, int(w * kk) + 2))
        ix = np.clip(((pts[:, 0] - x0) * kk).round().astype(int), 0, kernel.shape[1] - 1)
        iy = np.clip(((y1 - pts[:, 1]) * kk).round().astype(int), 0, kernel.shape[0] - 1)
        kernel[iy, ix] = 1.0
        score = fftconvolve(near_small, kernel[::-1, ::-1], mode="valid") / max(kernel.sum(), 1)
        j = np.unravel_index(np.argmax(score), score.shape)
        if score[j] > best[0]:
            best = (float(score[j]), float(k), j[1] / f, j[0] / f)
    if best[0] < 0:
        raise ValueError("the model does not fit into the view region at a plausible scale")

    # refine on the full-resolution crop
    dist, _ = _nearness(crop)
    _, k, tx, ty = best

    def cost(k: float, tx: float, ty: float) -> tuple[float, float]:
        pts = _samples(lines, max(SAMPLE_STEP_PX / k, 1e-3))
        px = tx + (pts[:, 0] - x0) * k
        py = ty + (y1 - pts[:, 1]) * k
        ix = np.clip(px.round().astype(int), 0, crop.shape[1] - 1)
        iy = np.clip(py.round().astype(int), 0, crop.shape[0] - 1)
        d = np.minimum(dist[iy, ix], 10.0)
        return float(d.mean()), float((d <= NEAR_PX).mean())

    current = cost(k, tx, ty)[0]
    for step_k, step_t in ((0.01, 3.0), (0.003, 1.0), (0.001, 0.5)):
        improved = True
        while improved:
            improved = False
            for dk, dx, dy in (
                (step_k, 0, 0),
                (-step_k, 0, 0),
                (0, step_t, 0),
                (0, -step_t, 0),
                (0, 0, step_t),
                (0, 0, -step_t),
            ):
                nk = k * (1 + dk)
                if fixed_k is not None and abs(nk / fixed_k - 1) > 0.02:
                    continue
                c = cost(nk, tx + dx, ty + dy)[0]
                if c < current - 1e-4:
                    current, k, tx, ty, improved = c, nk, tx + dx, ty + dy, True
    mean_px, coverage = cost(k, tx, ty)
    return Fit(k=k, ox=cx0 + tx, oy=cy0 + ty, coverage=coverage, mean_px=mean_px)
