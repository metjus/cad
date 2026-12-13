import pytest

from drawcad.cad.standards import StandardError, lookup
from drawcad.cad.standards.holes import clearance_hole, counterbore
from drawcad.cad.standards.threads import metric_thread
from drawcad.cad.standards.tolerances import fit_deviation, general_linear


def test_coarse_thread_m4():
    t = metric_thread("M4")
    assert t.pitch == 0.7
    assert t.coarse
    assert t.minor_diameter_internal == pytest.approx(3.242, abs=1e-3)
    assert t.tap_drill == pytest.approx(3.3)


def test_fine_thread_designation():
    t = metric_thread("M8 x 1")
    assert t.pitch == 1.0 and not t.coarse
    assert t.designation == "M8x1"


def test_clearance_holes_iso_273():
    assert clearance_hole("M4").diameter == 4.5
    assert clearance_hole("M6", "fine").diameter == 6.4
    assert clearance_hole(8, "coarse").diameter == 10.0


def test_counterbore_m6():
    cb = counterbore("M6")
    assert cb.counterbore_diameter == 11.0
    assert cb.clearance_diameter == 6.6
    assert cb.typical_depth == 6.4


@pytest.mark.parametrize(
    "fit, nominal, upper, lower",
    [
        ("H7", 10, 0.015, 0.0),
        ("H7", 30, 0.021, 0.0),
        ("g6", 10, -0.005, -0.014),
        ("h6", 25, 0.0, -0.013),
        ("f7", 40, -0.025, -0.050),
        ("k6", 20, 0.015, 0.002),
        ("p6", 50, 0.042, 0.026),
        ("G7", 10, 0.020, 0.005),
        ("JS7", 18, 0.009, -0.009),
    ],
)
def test_iso_286_fits(fit, nominal, upper, lower):
    dev = fit_deviation(fit, nominal)
    assert dev.upper == pytest.approx(upper, abs=1e-6)
    assert dev.lower == pytest.approx(lower, abs=1e-6)


def test_unsupported_fit_is_refused_not_guessed():
    with pytest.raises(ValueError, match="not supported"):
        fit_deviation("K7", 10)


def test_iso_2768_linear():
    assert general_linear(120, "ISO 2768-m") == 0.3
    assert general_linear(120.5, "ISO 2768-mK") == 0.5
    assert general_linear(5, "f") == 0.05


def test_lookup_dispatch_and_errors():
    assert lookup("clearance_hole", size="M5")["diameter"] == 5.5
    assert (
        lookup("general_tolerance", tol_class="ISO 2768-c", value=10, kind="radius")["plus_minus"]
        == 2.0
    )
    with pytest.raises(StandardError, match="missing argument"):
        lookup("fit", fit="H7")
    with pytest.raises(StandardError, match="unknown table"):
        lookup("bolts")
