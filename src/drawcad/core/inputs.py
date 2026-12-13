"""Prepare input files for Claude: PDF pages are rasterised to PNG.

Claude Code can read PDFs, but long ones need poppler on Windows. Rasterising
here removes that dependency and gives every page as one image with a known
resolution (useful for scale checks in pixels).
"""

from __future__ import annotations

import shutil
from pathlib import Path

from drawcad.core.project import Project

PDF_DPI = 300
IMAGE_SUFFIXES = (".png", ".jpg", ".jpeg", ".webp")
SUPPORTED_SUFFIXES = (".pdf", *IMAGE_SUFFIXES)
MAX_PAGES = 20


class InputError(ValueError):
    pass


def prepare_inputs(project: Project, dpi: int = PDF_DPI) -> list[Path]:
    """Fill input/pages from input/original. Returns the page images."""
    originals = sorted(p for p in project.input_original.iterdir() if p.is_file())
    if not originals:
        raise InputError("no input files")
    project.input_pages.mkdir(parents=True, exist_ok=True)
    for old in project.input_pages.iterdir():
        old.unlink()

    pages: list[Path] = []
    counter = 1
    for src in originals:
        suffix = src.suffix.lower()
        if suffix == ".pdf":
            import pymupdf

            with pymupdf.open(src) as doc:
                if doc.page_count == 0:
                    raise InputError(f"{src.name} has no pages")
                if doc.page_count > MAX_PAGES:
                    raise InputError(f"{src.name} has {doc.page_count} pages; at most {MAX_PAGES}")
                for page in doc:
                    out = project.input_pages / f"page-{counter:02d}.png"
                    page.get_pixmap(dpi=dpi).save(out)
                    pages.append(out)
                    counter += 1
        elif suffix in IMAGE_SUFFIXES:
            out = project.input_pages / f"page-{counter:02d}{suffix}"
            shutil.copy2(src, out)
            pages.append(out)
            counter += 1
        else:
            raise InputError(f"unsupported file type: {src.name}")
    return pages


LOW_RES_PX = 1600  # long side below this: small text on a full sheet is hard to read


def low_resolution_pages(pages: list[Path]) -> list[str]:
    """Names of page images too small to read small dimension text reliably."""
    import pymupdf

    small = []
    for page in pages:
        try:
            pix = pymupdf.Pixmap(str(page))
        except Exception:  # noqa: S112 - unreadable images are reported elsewhere
            continue
        if max(pix.width, pix.height) < LOW_RES_PX:
            small.append(f"{page.name} ({pix.width} x {pix.height} px)")
    return small
