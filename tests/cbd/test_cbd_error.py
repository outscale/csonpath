from __future__ import annotations

import pytest

from csonpath import BetterDeal


def test_compile_bad_path_message() -> None:
    with pytest.raises(ValueError) as excinfo:
        BetterDeal([["cp", "$.[", "$.b"]])

    assert "unclose union" in str(excinfo.value)


def test_compile_rule_must_be_array() -> None:
    with pytest.raises(ValueError, match=r"rule 0: expected an array"):
        BetterDeal(["nope"])


def test_compile_body_must_be_array() -> None:
    with pytest.raises(ValueError, match="rules must be an array"):
        BetterDeal([["foreach-ref", "$.items[*]", "nope"]])


def test_compile_empty_cp_sources() -> None:
    with pytest.raises(ValueError, match="cp source list is empty"):
        BetterDeal([["cp", [], "$.b"]])


def test_compile_bad_argument_reports_path() -> None:
    with pytest.raises(ValueError, match="path must be a string"):
        BetterDeal([["cp"]])
