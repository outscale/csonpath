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
            ["custom", "$.role", "admin"],
            ["set", "$.count", 3],
        ]
    )

    calls: list[str] = []

    def fallback(line, json_in, json_out, extra_roots) -> None:
        calls.append(line[0])
        assert line[0] == "custom"
        csonpath.CsonPath(line[1]).update_or_create(json_out, line[2])

    cbd.set_callback(fallback)

    json_in = {"user": {"name": "alice", "age": 30}}
    json_out: dict = {}

    cbd.run(json_in, json_out)

    assert calls == ["custom"]
    assert json_out == {
        "name": "alice",
        "age": 30,
        "greeting": "hello",
        "role": "admin",
        "count": 3,
    }
    assert json_in == {"user": {"name": "alice", "age": 30}}


def test_set_native_values() -> None:
    cbd = BetterDeal(
        [
            ["set", "$.greeting", "hello"],
            ["set", "$.count", 3],
            ["set", "$.enabled", True],
            ["set", "$.nothing", None],
            ["change-val", "$.nested", {"k": [1, 2]}],
        ]
    )

    calls: list[str] = []

    def fallback(line, json_in, json_out, extra_roots) -> None:
        calls.append(line[0])

    cbd.set_callback(fallback)
    data: dict = {}
    cbd.run(data)

    assert calls == []
    assert data == {
        "greeting": "hello",
        "count": 3,
        "enabled": True,
        "nothing": None,
        "nested": {"k": [1, 2]},
    }


def test_set_is_reusable() -> None:
    cbd = BetterDeal([["set", "$.status", "active"]])

    first: dict = {}
    cbd.run(first)
    second = {"keep": 1}
    cbd.run(second)

    assert first == {"status": "active"}
    assert second == {"keep": 1, "status": "active"}


def test_set_under_foreach_ref() -> None:
    cbd = BetterDeal(
        [["foreach-ref", "$.items[*]", [["set", "$.out[$1]", "x"]]]]
    )
    data = {"items": [{"value": 10}, {"value": 20}]}
    cbd.run(data)
    assert data["out"] == ["x", "x"]


def test_set_bad_path() -> None:
    with pytest.raises(ValueError, match="unclose union"):
        BetterDeal([["set", "$.[", 1]])


def test_set_missing_value() -> None:
    with pytest.raises(ValueError, match="set needs a value"):
        BetterDeal([["set", "$.a"]])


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


def test_mk_array_and_object_native() -> None:
    cbd = BetterDeal(
        [
            ["mk-array", "$.a"],
            ["mk-object", "$.b"],
            ["mk-object", "$.nested.deep"],
        ]
    )

    def fallback(line, json_in, json_out, extra_roots) -> None:
        raise AssertionError(f"mk rule went through the callback: {line}")

    cbd.set_callback(fallback)
    data: dict = {}
    cbd.run(data)

    assert data == {"a": [], "b": {}, "nested": {"deep": {}}}


def test_mk_array_and_object_overwrite() -> None:
    cbd = BetterDeal([["mk-array", "$.a"], ["mk-object", "$.b"]])
    data = {"a": 1, "b": [2]}
    cbd.run(data)
    assert data == {"a": [], "b": {}}


def test_mk_object_in_foreach_ref() -> None:
    cbd = BetterDeal([["foreach-ref", "$.items[*]", [["mk-object", "$.out[$1]"]]]])
    data = {"items": [10, 20]}
    cbd.run(data)
    assert data["out"] == [{}, {}]


def test_mk_array_bad_path() -> None:
    with pytest.raises(ValueError, match="unclose union"):
        BetterDeal([["mk-array", "$.["]])


def test_mk_object_non_string_path() -> None:
    # The Python backend raises before BetterDeal can report its own message.
    with pytest.raises(TypeError):
        BetterDeal([["mk-object", 42]])


# --- csonpath -> BetterDeal ------------------------------------------------
# CsonPath walks the path in write mode and runs the compiled CBD sub-program
# on each match, exposing $1 = value, $2 = key/index, $3... = extra_objs.


def test_csonpath_cbd_array() -> None:
    cbd = BetterDeal([["mk-object", "$[$2]"], ["cp", "$1", "$[$2].v"]])
    data = {"items": [1, 2, 3]}

    assert csonpath.CsonPath("$.items[*]").update_or_create_cbd(data, cbd) == 3
    assert data == {"items": [{"v": 1}, {"v": 2}, {"v": 3}]}


def test_csonpath_cbd_object_key() -> None:
    cbd = BetterDeal([["mk-object", "$[$2]"], ["cp", "$1", "$[$2].v"]])
    data = {"items": {"a": 10}}

    assert csonpath.CsonPath("$.items.a").update_or_create_cbd(data, cbd) == 1
    assert data == {"items": {"a": {"v": 10}}}


def test_csonpath_cbd_extra_objects() -> None:
    cbd = BetterDeal([["cp", "$3", "$[$2].ctx"]])
    data = {"items": [{"x": 5}]}

    assert (
        csonpath.CsonPath("$.items[*]").update_or_create_cbd(
            data, cbd, extra_objs=["outer"]
        )
        == 1
    )
    assert data == {"items": [{"x": 5, "ctx": "outer"}]}


def test_csonpath_cbd_unknown_callback() -> None:
    cbd = BetterDeal([["custom", "x"]])
    seen: list[tuple] = []

    def callback(line, json_in, json_out, extra_roots) -> None:
        seen.append((extra_roots[0], extra_roots[1]))

    cbd.set_callback(callback)
    data = {"items": [10, 20]}

    assert csonpath.CsonPath("$.items[1]").update_or_create_cbd(data, cbd) == 1
    assert seen == [(20, 1)]


def test_csonpath_cbd_root_error() -> None:
    cbd = BetterDeal([["set", "$[$2].v", 1]])

    with pytest.raises(RuntimeError, match="cannot write the root"):
        csonpath.CsonPath("$").update_or_create_cbd({"a": 1}, cbd)


def test_csonpath_cbd_sub_error() -> None:
    cbd = BetterDeal([["set", "$", 1]])

    # The Python backend raises its own exception, which must propagate.
    with pytest.raises(ValueError, match="can't update root"):
        csonpath.CsonPath("$.items[*]").update_or_create_cbd({"items": [1]}, cbd)


def test_csonpath_cbd_missing_leaf() -> None:
    cbd = BetterDeal([["set", "$[$2].created", True]])
    data: dict = {}

    assert csonpath.CsonPath("$.a.b").update_or_create_cbd(data, cbd) == 1
    assert data == {"a": {"b": {"created": True}}}


def test_csonpath_cbd_missing_leaf_is_none() -> None:
    cbd = BetterDeal([["custom", "x"]])
    seen: list[tuple] = []

    def callback(line, json_in, json_out, extra_roots) -> None:
        seen.append((extra_roots[0], extra_roots[1]))

    cbd.set_callback(callback)

    assert csonpath.CsonPath("$.a.b").update_or_create_cbd({}, cbd) == 1
    assert seen == [(None, "b")]


def test_csonpath_cbd_requires_better_deal() -> None:
    with pytest.raises(TypeError, match="cbd must be a BetterDeal"):
        csonpath.CsonPath("$").update_or_create_cbd({}, object())


# --- CBD -> csonpath instruction -------------------------------------------
# ["cbd_script", path, sub] walks path in write mode and runs the compiled
# sub-program on each match with the same $1/$2/$3... contract as the
# direct primitive.


def test_cbd_script_array() -> None:
    cbd = BetterDeal(
        [
            [
                "cbd_script",
                "$.items[*]",
                [["mk-object", "$[$2]"], ["cp", "$1", "$[$2].v"]],
            ]
        ]
    )
    data = {"items": [1, 2, 3]}

    cbd.run(data)

    assert data == {"items": [{"v": 1}, {"v": 2}, {"v": 3}]}


def test_cbd_script_object_key() -> None:
    cbd = BetterDeal(
        [
            [
                "cbd_script",
                "$.items.a",
                [["mk-object", "$[$2]"], ["cp", "$1", "$[$2].v"]],
            ]
        ]
    )
    data = {"items": {"a": 10}}

    cbd.run(data)

    assert data == {"items": {"a": {"v": 10}}}


def test_cbd_script_extra_roots() -> None:
    cbd = BetterDeal([["cbd_script", "$.items[*]", [["cp", "$3", "$[$2].ctx"]]]])
    data = {"items": [{"x": 5}]}

    cbd.run(data, extra_objs=["outer"])

    assert data == {"items": [{"x": 5, "ctx": "outer"}]}


def test_cbd_script_unknown_callback() -> None:
    cbd = BetterDeal([["cbd_script", "$.items[*]", [["custom", "x"]]]])
    seen: list[tuple] = []

    def callback(line, json_in, json_out, extra_roots) -> None:
        seen.append((extra_roots[0], extra_roots[1]))

    cbd.set_callback(callback)
    data = {"items": [10, 20]}

    cbd.run(data)

    assert seen == [(10, 0), (20, 1)]


def test_cbd_script_root_error() -> None:
    cbd = BetterDeal([["cbd_script", "$", [["set", "$[$2].v", 1]]]])

    with pytest.raises(RuntimeError, match="cannot write the root"):
        cbd.run({"a": 1})


def test_cbd_script_sub_error() -> None:
    cbd = BetterDeal([["cbd_script", "$.items[*]", [["set", "$", 1]]]])

    with pytest.raises(ValueError, match="can't update root"):
        cbd.run({"items": [1]})


def test_cbd_script_missing_leaf() -> None:
    cbd = BetterDeal(
        [["cbd_script", "$.a.b", [["set", "$[$2].created", True]]]]
    )
    data: dict = {}

    cbd.run(data)

    assert data == {"a": {"b": {"created": True}}}


def test_cbd_script_bad_sub_program() -> None:
    with pytest.raises(ValueError, match="rules must be an array"):
        BetterDeal([["cbd_script", "$.a", "not a program"]])
