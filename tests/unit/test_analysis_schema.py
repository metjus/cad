import json

import pytest
from pydantic import ValidationError

from drawcad.core.analysis_schema import Analysis, json_schema, load_analysis


def test_fixture_is_valid_and_ready(bracket_dir):
    analysis = load_analysis(bracket_dir / "analysis.json")
    assert analysis.dimension("D4").tolerance.upper == 0.1
    assert analysis.is_ready_for_modeling()


def _data(bracket_dir):
    return json.loads((bracket_dir / "analysis.json").read_text(encoding="utf-8"))


def test_missing_dimension_blocks_modelling(bracket_dir):
    data = _data(bracket_dir)
    data["dimensions"][5].update(value=None, source="missing", confidence=None, reasoning=None)
    data["issues"][0]["resolution"] = None
    analysis = Analysis.model_validate(data)
    assert not analysis.is_ready_for_modeling()
    assert [i.id for i in analysis.blocking_issues()] == ["I1"]


def test_missing_dimension_needs_an_issue(bracket_dir):
    data = _data(bracket_dir)
    data["dimensions"][5].update(value=None, source="missing", confidence=None, reasoning=None)
    data["issues"] = []
    with pytest.raises(ValidationError, match="has no issue"):
        Analysis.model_validate(data)


def test_broken_references_are_reported(bracket_dir):
    data = _data(bracket_dir)
    data["features"][0]["dimensions"].append("D42")
    data["dimensions"][0]["belongs_to"] = "F9"
    with pytest.raises(ValidationError) as exc:
        Analysis.model_validate(data)
    assert "D42" in str(exc.value) and "F9" in str(exc.value)


def test_estimated_dimension_needs_reasoning(bracket_dir):
    data = _data(bracket_dir)
    data["dimensions"][5]["reasoning"] = None
    with pytest.raises(ValidationError, match="confidence and reasoning"):
        Analysis.model_validate(data)


def test_json_schema_is_generated():
    schema = json.loads(json_schema())
    assert schema["title"] == "Analysis"
    assert "dimensions" in schema["properties"]


def test_save_and_load_round_trip_with_missing_value(bracket_dir, tmp_path):
    from drawcad.core.analysis_schema import save_analysis

    data = _data(bracket_dir)
    data["dimensions"][5].update(value=None, source="missing", confidence=None, reasoning=None)
    data["issues"][0]["resolution"] = None
    analysis = Analysis.model_validate(data)
    save_analysis(analysis, tmp_path / "a.json")
    assert load_analysis(tmp_path / "a.json") == analysis
