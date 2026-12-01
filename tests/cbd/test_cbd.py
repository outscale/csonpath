from __future__ import annotations

import pytest
import csonpath

from csonpath import BetterDeal

def test_cp_only() -> None:
    cbd = BetterDeal(
        [
            ["cp", "$.a.b", "$.copied"],
            ["cp", "$.list[0]", "$.first"],
            ["cp", "$.list[2]", "$.last"],
        ]
    )
    data = {"a": {"b": 42}, "list": [7, 8, 9]}

    cbd.run(data)

    assert data["copied"] == 42
    assert data["first"] == 7
    assert data["last"] == 9
    assert data["a"]["b"] == 42
    assert data["list"] == [7, 8, 9]


def test_cp_and_fallback() -> None:
    cbd = BetterDeal(
        [
            ["cp", "$.user.name", "$.name"],
            ["set", "$.greeting", "hello"],
            ["cp", "$.user.age", "$.age"],
            ["set", "$.role", "admin"],
            ["set", "$.count", 3],
        ]
    )

    calls: list[str] = []

    def fallback(line, json_in, json_out, extra_roots) -> None:
        calls.append(line[0])
        assert line[0] == "set"
        csonpath.CsonPath(line[1]).update_or_create(json_out, line[2])

        cbd.set_callback(fallback)

        json_in = {"user": {"name": "alice", "age": 30}}
        json_out: dict = {}

        cbd.run(json_in, json_out)

        assert calls == ["set", "set", "set"]
        assert json_out == {
            "name": "alice",
            "age": 30,
            "greeting": "hello",
            "role": "admin",
            "count": 3,
    }
        assert json_in == {"user": {"name": "alice", "age": 30}}


def test_cp_array_src() -> None:
    cbd = BetterDeal([["cp", ["$.a", "$.b"], "$.dest"]])

    # premier chemin qui matche gagne
    first = {"a": 1, "b": 2}
    cbd.run(first)
    assert first["dest"] == 1

    # premier absent -> le suivant, sur le même programme
    second = {"b": 2}
    cbd.run(second)
    assert second["dest"] == 2


def test_cp_array_src_missing() -> None:
    cbd = BetterDeal([["cp", ["$.a", "$.b"], "$.dest"]])
    data: dict = {}
    cbd.run(data)
    assert "dest" not in data

def test_foreach_ref() -> None:
    cbd = BetterDeal(
        [
            ["foreach-ref", "$.items[*]", [["cp", "$2.name", "$.out[$1].name"]]],
            ["cp", "$.items[0].city", "$.first_city"],
        ]
    )
    data = {
        "items": [
            {"name": "Alice", "city": "Wonderland"},
            {"name": "Bob", "city": "Builderland"},
        ],
        "out": [],
    }

    cbd.run(data)
    assert data["out"] == [{"name": "Alice"}, {"name": "Bob"}]
    assert data["first_city"] == "Wonderland"  # le cp après le foreach a tourné


def test_foreach_ref_path_to_count() -> None:
    cbd = BetterDeal(
        [
            ["foreach-ref", "$.items[*]", [["cp", "$2.name", "$.out[$1].name"]], "$.out"],
        ]
    )
    data = {
        "items": [{"name": "a"}, {"name": "b"}],
        "out": [{"name": "existing"}],
    }

    cbd.run(data)

    assert data["out"] == [{"name": "existing"}, {"name": "a"}, {"name": "b"}]


def test_callback_exception_propagates() -> None:
    cbd = BetterDeal([["bogus", "$.a"]])

    def cb(line, json_in, json_out, extra_roots) -> None:
        raise ValueError("Unknown action: bogus")

    cbd.set_callback(cb)
    with pytest.raises(ValueError, match="Unknown action"):
        cbd.run({"a": 1})


def test_extra_roots_cleared_between_runs() -> None:
    cbd = BetterDeal(
        [
            [
                "foreach-ref",
                "$.nodes[*]",
                [["cp", "$2.labels", "$.rels[$1].labels"]],
                "$.rels",
            ]
        ]
    )

    first = {"nodes": [{"labels": {"name": "a"}}]}
    cbd.run(first)
    assert first["rels"] == [{"labels": {"name": "a"}}]

    second = {"nodes": [{"labels": {"name": "b"}}]}
    cbd.run(second)
    assert second["rels"] == [{"labels": {"name": "b"}}]
