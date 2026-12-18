"""Cleaning and checking model.py before it is saved."""

import pytest

from drawcad.cad.sanitize import ModelSourceError, check_model_source, clean_model_source

GOOD = """from build123d import *
from drawcad_kit import check, feature

# === PARAMETERS (mm) ===
L = 10.0  # [D1] length
# === END PARAMETERS ===


def build():
    with BuildPart() as p:
        with feature("F1"):
            Box(L, 5, 2)
    return p.part


CHECKS = [check.bbox("D1", axis="X")]
"""


def test_good_source_is_unchanged():
    cleaned = clean_model_source(GOOD)
    assert cleaned.source == GOOD and cleaned.fixes == []
    assert check_model_source(cleaned.source, {"D1"}) == []


def test_fence_crlf_tabs_and_typographic_characters_are_fixed():
    messy = (
        "Here is the model:\r\n```python\r\n"
        + GOOD.replace("Box(L, 5, 2)", "Box(L, 5, 2 − 0)")
        .replace("    ", "\t")
        .replace('"F1"', "“F1”")
        .replace("# [D1] length", "# [D1] length – “over all”")
        + "```\r\nDone."
    )
    cleaned = clean_model_source(messy)
    assert "```" not in cleaned.source and "\r" not in cleaned.source and "\t" not in cleaned.source
    assert "Box(L, 5, 2 - 0)" in cleaned.source
    assert 'feature("F1")' in cleaned.source
    assert "“over all”" in cleaned.source  # comments keep their characters
    assert len(cleaned.fixes) == 3
    check_model_source(cleaned.source, {"D1"})


def test_missing_imports_are_added():
    bare = GOOD.replace("from build123d import *\nfrom drawcad_kit import check, feature\n", "")
    cleaned = clean_model_source(bare)
    assert cleaned.source.startswith(
        "from build123d import *\nfrom drawcad_kit import check, feature"
    )
    assert len(cleaned.fixes) == 2
    check_model_source(cleaned.source, {"D1"})


@pytest.mark.parametrize(
    ("change", "message"),
    [
        (("Box(L, 5, 2)", "Box(L, 5, 2"), "syntax error on line"),
        (("from build123d import *", "import os\nfrom build123d import *"), "import of 'os'"),
        (("    return p.part", "    open('x', 'w')\n    return p.part"), "open() is not allowed"),
        (("def build():", "def make():"), "build()"),
        (("def build():", "def build(size):"), "required arguments"),
        (("    return p.part", "    pass"), "must return the part"),
        (('CHECKS = [check.bbox("D1", axis="X")]', ""), "CHECKS"),
        (
            (
                'CHECKS = [check.bbox("D1", axis="X")]',
                'CHECKS = [check.bbox("D1", axis="X"), check.bbox("D1", axis="Y")]',
            ),
            "more than once",
        ),
        (
            ('CHECKS = [check.bbox("D1", axis="X")]', 'CHECKS = [check.bbox("D9", axis="X")]'),
            "not in analysis.json: D9",
        ),
    ],
)
def test_contract_problems_are_reported(change, message):
    source = GOOD.replace(*change)
    with pytest.raises(ModelSourceError, match=message.replace("(", r"\(").replace(")", r"\)")):
        check_model_source(source, {"D1"})


def test_missing_checks_are_a_warning():
    warnings = check_model_source(GOOD, {"D1", "D2", "D10"})
    assert warnings and "D2, D10" in warnings[0]
