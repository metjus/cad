from pathlib import Path

import pytest

FIXTURES = Path(__file__).parent / "fixtures"


@pytest.fixture
def bracket_dir() -> Path:
    return FIXTURES / "bracket"
