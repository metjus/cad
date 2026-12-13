import pytest

from drawcad.cad.params import ParamsError, apply_overrides, parse_params

SOURCE = """from build123d import *
# === PARAMETERS (mm) ===
LENGTH = 120.0  # [D1] overall length
WALL = 8        # [D3] wall, with a "quoted" comment
OFFSET = -2.5   # no tag
# === END PARAMETERS ===
DERIVED = LENGTH / 2
"""


def test_parse_params_reads_names_values_and_tags():
    params = parse_params(SOURCE)
    assert [(p.name, p.value, p.dim) for p in params] == [
        ("LENGTH", 120.0, "D1"),
        ("WALL", 8.0, "D3"),
        ("OFFSET", -2.5, None),
    ]


def test_apply_overrides_by_name_and_dimension_id_changes_only_the_literal():
    new = apply_overrides(SOURCE, {"D1": 150, "OFFSET": 1.25})
    assert "LENGTH = 150.0  # [D1] overall length" in new
    assert "OFFSET = 1.25   # no tag" in new
    assert "WALL = 8        # [D3]" in new
    assert "DERIVED = LENGTH / 2" in new


def test_apply_overrides_rejects_unknown_keys():
    with pytest.raises(ParamsError, match="unknown"):
        apply_overrides(SOURCE, {"D99": 1})


@pytest.mark.parametrize(
    "block, message",
    [
        ("X = 1 + 2", "plain number"),
        ("length = 1", "UPPER_CASE"),
        ("A = B = 1", "only 'NAME = number'"),
        ("A = 1  # [D1]\nB = 2  # [D1]", "tagged more than once"),
        ("A = 1\nA = 2", "assigned twice"),
    ],
)
def test_parse_params_enforces_the_contract(block, message):
    source = f"# === PARAMETERS (mm) ===\n{block}\n# === END PARAMETERS ===\n"
    with pytest.raises(ParamsError, match=message):
        parse_params(source)


def test_missing_markers_are_reported():
    with pytest.raises(ParamsError, match="parameter block not found"):
        parse_params("A = 1\n")
