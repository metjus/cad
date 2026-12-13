"""Transcription of a poor drawing: every piece of text Claude reads, with its place.

Claude marks an item `certain` only when it can read every character without doubt.
Everything else stays uncertain until the user confirms or corrects it. The app then
draws a clean copy of the page: certain text is typeset over the original, uncertain
text keeps the original pixels and gets a red numbered frame.
"""

from __future__ import annotations

import json
from pathlib import Path
from typing import Literal

from pydantic import BaseModel, ConfigDict, Field, model_validator

ItemKind = Literal["dimension", "tolerance", "note", "title_block", "label", "other"]


class _Model(BaseModel):
    model_config = ConfigDict(extra="forbid")


class TextItem(_Model):
    id: str = Field(pattern=r"^T\d+$")
    page: str = Field(description="File name of the input page, e.g. page-01.png")
    region: tuple[int, int, int, int] = Field(
        description="Tight pixel box [x0, y0, x1, y1] around the text on that page"
    )
    kind: ItemKind
    text: str = Field(description="Exactly what is written; for uncertain items the best reading")
    certain: bool = Field(description="True only if every character is beyond doubt")
    alternatives: list[str] = Field(
        default=[], description="Other possible readings of an uncertain item"
    )
    comment: str = ""
    confirmed_by_user: bool = False
    unreadable: bool = Field(default=False, description="Set by the user: cannot be read at all")

    @model_validator(mode="after")
    def _check(self) -> TextItem:
        x0, y0, x1, y1 = self.region
        if x1 <= x0 or y1 <= y0:
            raise ValueError(f"{self.id}: region must be [x0, y0, x1, y1] with x1 > x0, y1 > y0")
        if not self.text.strip() and not self.unreadable:
            raise ValueError(f"{self.id}: text is empty")
        if not self.certain and not self.confirmed_by_user and not self.comment:
            raise ValueError(f"{self.id}: an uncertain item needs a comment saying what is unclear")
        return self

    @property
    def settled(self) -> bool:
        return self.certain or self.confirmed_by_user or self.unreadable


class Transcription(_Model):
    items: list[TextItem]

    @model_validator(mode="after")
    def _unique(self) -> Transcription:
        ids = [i.id for i in self.items]
        dup = sorted({i for i in ids if ids.count(i) > 1})
        if dup:
            raise ValueError("duplicate item ids: " + ", ".join(dup))
        return self

    def open_items(self) -> list[TextItem]:
        return [i for i in self.items if not i.settled]

    def for_page(self, page: str) -> list[TextItem]:
        return [i for i in self.items if i.page == page]


def load_transcription(path: Path) -> Transcription:
    return Transcription.model_validate_json(path.read_text(encoding="utf-8"))


def save_transcription(t: Transcription, path: Path) -> None:
    path.write_text(t.model_dump_json(indent=2) + "\n", encoding="utf-8")


def readings_for_analysis(t: Transcription) -> str:
    """The settled readings as a list for the analysis prompt."""
    lines = []
    for i in t.items:
        if i.unreadable:
            state = "UNREADABLE (the user could not read it either): treat as missing"
        elif i.confirmed_by_user:
            state = f'"{i.text}" (confirmed by the user)'
        elif i.certain:
            state = f'"{i.text}"'
        else:
            state = f'"{i.text}" (NOT confirmed: treat as uncertain)'
        lines.append(f"- {i.id} {i.kind} on {i.page} at {list(i.region)}: {state}")
    return "\n".join(lines)


RED = (0.85, 0.1, 0.1)
BLUE = (0.05, 0.2, 0.6)


def render_redrawn(page_image: Path, items: list[TextItem], out: Path) -> Path:
    """A clean copy of one page: certain text typeset, uncertain text framed in red."""
    import pymupdf

    pix = pymupdf.Pixmap(str(page_image))
    doc = pymupdf.open()
    page = doc.new_page(width=pix.width, height=pix.height)
    page.insert_image(page.rect, filename=str(page_image))
    for item in items:
        x0, y0, x1, y1 = item.region
        rect = pymupdf.Rect(x0, y0, x1, y1)
        if item.unreadable:
            page.draw_rect(rect, color=RED, width=max(2, pix.width / 800))
            _label(page, rect, f"{item.id} ?", RED, pix.width)
        elif item.certain or item.confirmed_by_user:
            page.draw_rect(rect, color=None, fill=(1, 1, 1), width=0)
            _fit_text(page, rect, item.text, BLUE)
        else:
            page.draw_rect(rect, color=RED, width=max(2, pix.width / 800))
            _label(page, rect, item.id, RED, pix.width)
    out.parent.mkdir(parents=True, exist_ok=True)
    page.get_pixmap(alpha=False).save(str(out))
    doc.close()
    return out


def _fit_text(page, rect, text: str, colour) -> None:
    import pymupdf

    vertical = rect.height > rect.width * 1.5 and len(text) > 2
    length = rect.height if vertical else rect.width
    thick = rect.width if vertical else rect.height
    size = min(thick * 0.85, length / max(1, pymupdf.get_text_length(text, "helv", 1)))
    size = max(size, 4)
    if vertical:  # text read from bottom to top, as dimensions on vertical lines
        point = pymupdf.Point(rect.x1 - (thick - size) / 2 - size * 0.2, rect.y1)
        page.insert_text(point, text, fontsize=size, fontname="helv", color=colour, rotate=90)
    else:
        point = pymupdf.Point(rect.x0, rect.y1 - (thick - size) / 2 - size * 0.2)
        page.insert_text(point, text, fontsize=size, fontname="helv", color=colour)


def _label(page, rect, text: str, colour, page_width: int) -> None:
    import pymupdf

    size = max(10, page_width / 160)
    point = pymupdf.Point(rect.x0, max(size, rect.y0 - size * 0.3))
    width = pymupdf.get_text_length(text, "helv", size)
    page.draw_rect(
        pymupdf.Rect(point.x - 2, point.y - size, point.x + width + 2, point.y + size * 0.25),
        color=None,
        fill=(1, 1, 1),
        fill_opacity=0.85,
    )
    page.insert_text(point, text, fontsize=size, fontname="helv", color=colour)


def as_json(t: Transcription) -> str:
    return json.dumps(t.model_dump(), ensure_ascii=False)
