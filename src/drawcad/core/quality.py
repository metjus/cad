"""Input quality: detect drawings too poor to read reliably, and sharpen them.

The enhancement is purely an image operation (enlarge, even out contrast, sharpen). It
never adds or changes content, so it is safe to apply before any reading.
"""

from __future__ import annotations

from dataclasses import dataclass
from pathlib import Path

import numpy as np

LOW_RES_PX = 1600  # long side of an image below this: small text on a sheet is hard to read
LOW_DPI = 150  # scanned PDF pages below this effective resolution
BLUR_LIMIT = 0.15  # strongest-edge gradient: sharp scans ~0.3, blurred ones ~0.1
ENHANCE_TARGET_PX = 3200
ENHANCE_MAX_FACTOR = 3.0


@dataclass
class QualityProblem:
    file: str
    detail: str

    def __str__(self) -> str:
        return f"{self.file}: {self.detail}"


def _grey(path: Path) -> np.ndarray:
    """Image as float greyscale 0..1."""
    import pymupdf

    pix = pymupdf.Pixmap(str(path))
    if pix.alpha:
        pix = pymupdf.Pixmap(pix, 0)
    if pix.n != 1:
        pix = pymupdf.Pixmap(pymupdf.csGRAY, pix)
    data = np.frombuffer(pix.samples, dtype=np.uint8).reshape(pix.height, pix.width, -1)
    return data[:, :, 0].astype(np.float32) / 255.0


def _sharpness(grey: np.ndarray) -> float:
    """Mean strength of the strongest edges; low for blurred or washed-out images."""
    gy, gx = np.gradient(grey)
    mag = np.hypot(gx, gy)
    strong = mag[mag > np.percentile(mag, 99)]
    return float(strong.mean()) if strong.size else 0.0


def assess_image(path: Path, label: str | None = None) -> list[QualityProblem]:
    import pymupdf

    label = label or Path(path).name
    try:
        pix = pymupdf.Pixmap(str(path))
    except Exception:  # noqa: BLE001 - unreadable files are reported when they are prepared
        return []
    problems = []
    if max(pix.width, pix.height) < LOW_RES_PX:
        problems.append(QualityProblem(label, f"low resolution ({pix.width} x {pix.height} px)"))
    if _sharpness(_grey(Path(path))) < BLUR_LIMIT:
        problems.append(QualityProblem(label, "blurred or low contrast"))
    return problems


def assess_pdf(path: Path) -> list[QualityProblem]:
    """Scanned pages (an image and no vector drawing) with a low effective resolution."""
    import pymupdf

    problems = []
    with pymupdf.open(path) as doc:
        for number, page in enumerate(doc, 1):
            if page.get_text().strip() or len(page.get_drawings()) > 20:
                continue  # a vector drawing: sharp at any zoom
            images = page.get_images(full=True)
            if not images:
                continue
            width_px = max(doc.extract_image(img[0]).get("width", 0) for img in images)
            dpi = width_px / (page.rect.width / 72.0) if page.rect.width else 0
            if dpi < LOW_DPI:
                problems.append(
                    QualityProblem(f"{path.name} page {number}", f"scanned at about {dpi:.0f} dpi")
                )
    return problems


def assess_inputs(files: list[Path]) -> list[QualityProblem]:
    """Problems that make small dimension text hard to read. Empty when all is fine."""
    problems: list[QualityProblem] = []
    for f in files:
        f = Path(f)
        try:
            if f.suffix.lower() == ".pdf":
                problems += assess_pdf(f)
            else:
                problems += assess_image(f)
        except Exception:  # noqa: BLE001 - never block a project on the quality check
            continue
    return problems


def enhance_image(src: Path, dest: Path) -> tuple[int, int]:
    """Enlarged, evened-out and sharpened greyscale copy of a drawing page (PNG).

    Returns the new size. Nothing is drawn or removed: only interpolation, a contrast
    stretch and an unsharp mask.
    """
    import pymupdf
    from scipy import ndimage

    grey = _grey(Path(src))
    h, w = grey.shape
    factor = min(ENHANCE_MAX_FACTOR, max(1.0, ENHANCE_TARGET_PX / max(h, w)))
    if factor > 1.0:
        grey = ndimage.zoom(grey, factor, order=3, prefilter=True)
    flat = grey
    # contrast stretch: paper to white, darkest ink to black (never crush grey text to blobs)
    paper = float(np.percentile(flat, 75))
    lo, hi = min(float(np.percentile(flat, 0.5)), 0.2), max(0.5, paper - 0.04)
    if hi - lo > 0.05:
        flat = np.clip((flat - lo) / (hi - lo), 0.0, 1.0)
    # unsharp mask, sized to the enlargement
    blurred = ndimage.gaussian_filter(flat, sigma=0.8 * factor)
    sharp = np.clip(flat + 0.8 * (flat - blurred), 0.0, 1.0)
    out = (sharp * 255.0 + 0.5).astype(np.uint8)
    dest.parent.mkdir(parents=True, exist_ok=True)
    pix = pymupdf.Pixmap(pymupdf.csGRAY, out.shape[1], out.shape[0], out.tobytes(), False)
    pix.save(str(dest))
    return out.shape[1], out.shape[0]
