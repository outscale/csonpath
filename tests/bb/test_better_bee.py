from __future__ import annotations

import pytest
import csonpath

from csonpath import BetterBee

def test_cp_only() -> None:
    bb = BetterBee(
        [
            ["cp", "$.a.b", "$.copied"],
            ["cp", "$.list[0]", "$.first"],
            ["cp", "$.list[2]", "$.last"],
        ]
    )
    data = {"a": {"b": 42}, "list": [7, 8, 9]}

    bb.run(data)

    assert data["copied"] == 42
    assert data["first"] == 7
    assert data["last"] == 9
    assert data["a"]["b"] == 42
    assert data["list"] == [7, 8, 9]


# --- force-cp --------------------------------------------------------------
# Same contract as the Python rule: copy the first non-null source, or write
# the fallback (a JSON null when absent) when every source is missing/null.


def test_force_cp_copies_existing_value() -> None:
    data = {"a": 1}

    BetterBee([["force-cp", "$.a", "$.b"]]).run(data)

    assert data == {"a": 1, "b": 1}


def test_force_cp_writes_null_when_missing() -> None:
    data: dict = {}

    BetterBee([["force-cp", "$.missing", "$.b"]]).run(data)

    assert data == {"b": None}


def test_force_cp_writes_null_when_source_is_null() -> None:
    data = {"a": None}

    BetterBee([["force-cp", "$.a", "$.b"]]).run(data)

    assert data == {"a": None, "b": None}


def test_force_cp_literal_fallback() -> None:
    data: dict = {}

    BetterBee([["force-cp", "$.missing", "$.b", "fallback"]]).run(data)

    assert data == {"b": "fallback"}


def test_force_cp_multi_source_first_non_null() -> None:
    data = {"a": None, "b": 2}

    BetterBee([["force-cp", ["$.a", "$.missing", "$.b"], "$.out"]]).run(data)

    assert data["out"] == 2


def test_force_cp_multi_source_all_missing_uses_fallback() -> None:
    data: dict = {}

    BetterBee([["force-cp", ["$.a", "$.b"], "$.out", 7]]).run(data)

    assert data["out"] == 7


# --- rm --------------------------------------------------------------------
# Native delete: same semantics as the CDJ rule, in-place only.  The Python
# backend compacts arrays (the json-c one leaves null holes instead), and
# filters re-loop so consecutive matches are all removed.


def test_rm_native_object() -> None:
    bb = BetterBee([["rm", "$.a.b"], ["rm", "$.missing"], ["rm", "$"]])

    def fallback(line, json_in, json_out, extra_roots) -> None:
        raise AssertionError(f"rm went through the callback: {line}")

    bb.set_callback(fallback)
    data = {"a": {"b": 1, "keep": 2}, "top": 3}

    bb.run(data)

    assert data == {"a": {"keep": 2}, "top": 3}


def test_rm_array_compacts() -> None:
    data = {"items": ["a", "b", "c"]}

    BetterBee([["rm", "$.items[1]"]]).run(data)

    assert data == {"items": ["a", "c"]}


def test_rm_wildcard_empties() -> None:
    data = {"items": [1, 2, 3]}

    BetterBee([["rm", "$.items[*]"]]).run(data)

    assert data == {"items": []}


def test_rm_filter_reloops() -> None:
    data = {
        "users": [
            {"type": "a", "n": 1},
            {"type": "a", "n": 2},
            {"type": "b", "n": 3},
        ]
    }

    BetterBee([["rm", '$.users[?type == "a"]']]).run(data)

    assert data == {"users": [{"type": "b", "n": 3}]}


def test_rm_extra_roots() -> None:
    bb = BetterBee(
        [["foreach-ref", "$.items[*]", [["rm", "$2.drop"]]]]
    )
    data = {"items": [{"drop": 1, "keep": 2}, {"drop": 3, "keep": 4}]}

    bb.run(data)

    assert data == {"items": [{"keep": 2}, {"keep": 4}]}


def test_rm_separate_output_raises() -> None:
    bb = BetterBee([["rm", "$.a"]])
    json_in = {"a": 1}
    json_out: dict = {}

    with pytest.raises(RuntimeError, match="separate output"):
        bb.run(json_in, json_out)

    assert json_in == {"a": 1}
    assert json_out == {}


# --- listify / unlistify ---------------------------------------------------
# Generated from bb-extra.json into bb-extra.h; they are sugar for a
# bb_script sub-program built with if-type / if-empty / fail.


def test_listify_native() -> None:
    bb = BetterBee(
        [
            ["listify", "$.a.b"],
        ]
    )
    data = {"a": {"b": 42}, "list": [7, 8, 9]}

    bb.run(data)

    assert data["a"]["b"] == [42]


@pytest.mark.parametrize(
    ("value", "expected"),
    [
        (42, [42]),
        ("x", ["x"]),
        ({"k": 1}, [{"k": 1}]),
        (None, [None]),
        (True, [True]),
    ],
)
def test_listify_wraps_non_arrays(value, expected) -> None:
    data = {"a": value}

    BetterBee([["listify", "$.a"]]).run(data)

    assert data["a"] == expected


def test_listify_is_noop_on_array() -> None:
    data = {"a": [1, 2]}

    BetterBee([["listify", "$.a"]]).run(data)

    assert data == {"a": [1, 2]}


def test_listify_many() -> None:
    data = {"a": 1, "b": [2], "c": None}

    BetterBee([["listify", "$.*"]]).run(data)

    assert data == {"a": [1], "b": [2], "c": [None]}


@pytest.mark.parametrize(
    ("value", "expected"),
    [
        ([1, 2], 1),
        ([None], None),
        (["x"], "x"),
        ([[1]], [1]),
    ],
)
def test_unlistify_takes_first(value, expected) -> None:
    data = {"a": value}

    BetterBee([["unlistify", "$.a"]]).run(data)

    assert data["a"] == expected


@pytest.mark.parametrize("value", [1, "x", {"k": 1}, None, True])
def test_unlistify_is_noop_on_non_arrays(value) -> None:
    data = {"a": value}

    BetterBee([["unlistify", "$.a"]]).run(data)

    assert data == {"a": value}


def test_unlistify_empty_array_raises() -> None:
    data = {"a": []}

    with pytest.raises(
        ValueError, match=r"unlistify: cannot unlistify empty list at '\$\.a'"
    ):
        BetterBee([["unlistify", "$.a"]]).run(data)


def test_listify_unlistify_roundtrip() -> None:
    data = {"a": {"k": 1}}

    BetterBee([["listify", "$.a"], ["unlistify", "$.a"]]).run(data)

    assert data == {"a": {"k": 1}}


def test_listify_inside_foreach_ref() -> None:
    bb = BetterBee([["foreach-ref", "$.items[*]", [["listify", "$2.x"]]]])
    data = {"items": [{"x": 1}, {"x": [2]}]}

    bb.run(data)

    assert data == {"items": [{"x": [1]}, {"x": [2]}]}


def test_unlistify_inside_foreach_ref() -> None:
    bb = BetterBee([["foreach-ref", "$.items[*]", [["unlistify", "$2.x"]]]])
    data = {"items": [{"x": [1]}, {"x": [2, 3]}]}

    bb.run(data)

    assert data == {"items": [{"x": 1}, {"x": 2}]}


def test_unlistify_empty_inside_foreach_ref_reports_rule_path() -> None:
    bb = BetterBee([["foreach-ref", "$.items[*]", [["unlistify", "$2.x"]]]])
    data = {"items": [{"x": []}]}

    with pytest.raises(ValueError, match=r"at '\$2\.x'"):
        bb.run(data)


def test_cp_and_fallback() -> None:
    bb = BetterBee(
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

    bb.set_callback(fallback)

    json_in = {"user": {"name": "alice", "age": 30}}
    json_out: dict = {}

    bb.run(json_in, json_out)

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
    bb = BetterBee(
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

    bb.set_callback(fallback)
    data: dict = {}
    bb.run(data)

    assert calls == []
    assert data == {
        "greeting": "hello",
        "count": 3,
        "enabled": True,
        "nothing": None,
        "nested": {"k": [1, 2]},
    }


def test_set_is_reusable() -> None:
    bb = BetterBee([["set", "$.status", "active"]])

    first: dict = {}
    bb.run(first)
    second = {"keep": 1}
    bb.run(second)

    assert first == {"status": "active"}
    assert second == {"keep": 1, "status": "active"}


def test_set_under_foreach_ref() -> None:
    bb = BetterBee(
        [["foreach-ref", "$.items[*]", [["set", "$.out[$1]", "x"]]]]
    )
    data = {"items": [{"value": 10}, {"value": 20}]}
    bb.run(data)
    assert data["out"] == ["x", "x"]


def test_set_bad_path() -> None:
    with pytest.raises(ValueError, match="unclose union"):
        BetterBee([["set", "$.[", 1]])


def test_set_missing_value() -> None:
    with pytest.raises(ValueError, match="set needs a value"):
        BetterBee([["set", "$.a"]])


def test_cp_array_src() -> None:
    bb = BetterBee([["cp", ["$.a", "$.b"], "$.dest"]])

    # premier chemin qui matche gagne
    first = {"a": 1, "b": 2}
    bb.run(first)
    assert first["dest"] == 1

    # premier absent -> le suivant, sur le même programme
    second = {"b": 2}
    bb.run(second)
    assert second["dest"] == 2


def test_cp_array_src_missing() -> None:
    bb = BetterBee([["cp", ["$.a", "$.b"], "$.dest"]])
    data: dict = {}
    bb.run(data)
    assert "dest" not in data

def test_foreach_ref() -> None:
    bb = BetterBee(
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

    bb.run(data)
    assert data["out"] == [{"name": "Alice"}, {"name": "Bob"}]
    assert data["first_city"] == "Wonderland"  # le cp après le foreach a tourné


def test_foreach_ref_path_to_count() -> None:
    bb = BetterBee(
        [
            ["foreach-ref", "$.items[*]", [["cp", "$2.name", "$.out[$1].name"]], "$.out"],
        ]
    )
    data = {
        "items": [{"name": "a"}, {"name": "b"}],
        "out": [{"name": "existing"}],
    }

    bb.run(data)

    assert data["out"] == [{"name": "existing"}, {"name": "a"}, {"name": "b"}]


def test_callback_exception_propagates() -> None:
    bb = BetterBee([["bogus", "$.a"]])

    def cb(line, json_in, json_out, extra_roots) -> None:
        raise ValueError("Unknown action: bogus")

    bb.set_callback(cb)
    with pytest.raises(ValueError, match="Unknown action"):
        bb.run({"a": 1})


def test_extra_roots_cleared_between_runs() -> None:
    bb = BetterBee(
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
    bb.run(first)
    assert first["rels"] == [{"labels": {"name": "a"}}]

    second = {"nodes": [{"labels": {"name": "b"}}]}
    bb.run(second)
    assert second["rels"] == [{"labels": {"name": "b"}}]


def test_mk_array_and_object_native() -> None:
    bb = BetterBee(
        [
            ["mk-array", "$.a"],
            ["mk-object", "$.b"],
            ["mk-object", "$.nested.deep"],
        ]
    )

    def fallback(line, json_in, json_out, extra_roots) -> None:
        raise AssertionError(f"mk rule went through the callback: {line}")

    bb.set_callback(fallback)
    data: dict = {}
    bb.run(data)

    assert data == {"a": [], "b": {}, "nested": {"deep": {}}}


def test_mk_array_and_object_overwrite() -> None:
    bb = BetterBee([["mk-array", "$.a"], ["mk-object", "$.b"]])
    data = {"a": 1, "b": [2]}
    bb.run(data)
    assert data == {"a": [], "b": {}}


def test_mk_object_in_foreach_ref() -> None:
    bb = BetterBee([["foreach-ref", "$.items[*]", [["mk-object", "$.out[$1]"]]]])
    data = {"items": [10, 20]}
    bb.run(data)
    assert data["out"] == [{}, {}]


def test_mk_array_bad_path() -> None:
    with pytest.raises(ValueError, match="unclose union"):
        BetterBee([["mk-array", "$.["]])


def test_mk_object_non_string_path() -> None:
    with pytest.raises(ValueError, match="path must be a string"):
        BetterBee([["mk-object", 42]])


# --- csonpath -> BetterBee ------------------------------------------------
# CsonPath walks the path in write mode and runs the compiled BB sub-program
# on each match, exposing $1 = value, $2 = key/index, $3... = extra_objs.


def test_csonpath_bb_array() -> None:
    bb = BetterBee([["mk-object", "$[$2]"], ["cp", "$1", "$[$2].v"]])
    data = {"items": [1, 2, 3]}

    assert csonpath.CsonPath("$.items[*]").update_or_create_bb(data, bb) == 3
    assert data == {"items": [{"v": 1}, {"v": 2}, {"v": 3}]}


def test_csonpath_bb_object_key() -> None:
    bb = BetterBee([["mk-object", "$[$2]"], ["cp", "$1", "$[$2].v"]])
    data = {"items": {"a": 10}}

    assert csonpath.CsonPath("$.items.a").update_or_create_bb(data, bb) == 1
    assert data == {"items": {"a": {"v": 10}}}


def test_csonpath_bb_extra_objects() -> None:
    bb = BetterBee([["cp", "$3", "$[$2].ctx"]])
    data = {"items": [{"x": 5}]}

    assert (
        csonpath.CsonPath("$.items[*]").update_or_create_bb(
            data, bb, extra_objs=["outer"]
        )
        == 1
    )
    assert data == {"items": [{"x": 5, "ctx": "outer"}]}


def test_csonpath_bb_unknown_callback() -> None:
    bb = BetterBee([["custom", "x"]])
    seen: list[tuple] = []

    def callback(line, json_in, json_out, extra_roots) -> None:
        seen.append((extra_roots[0], extra_roots[1]))

    bb.set_callback(callback)
    data = {"items": [10, 20]}

    assert csonpath.CsonPath("$.items[1]").update_or_create_bb(data, bb) == 1
    assert seen == [(20, 1)]


def test_csonpath_bb_root_error() -> None:
    bb = BetterBee([["set", "$[$2].v", 1]])

    with pytest.raises(RuntimeError, match="cannot write the root"):
        csonpath.CsonPath("$").update_or_create_bb({"a": 1}, bb)


def test_csonpath_bb_sub_error() -> None:
    bb = BetterBee([["set", "$", 1]])

    # The Python backend raises its own exception, which must propagate.
    with pytest.raises(ValueError, match="can't update root"):
        csonpath.CsonPath("$.items[*]").update_or_create_bb({"items": [1]}, bb)


def test_csonpath_bb_missing_leaf() -> None:
    bb = BetterBee([["set", "$[$2].created", True]])
    data: dict = {}

    assert csonpath.CsonPath("$.a.b").update_or_create_bb(data, bb) == 1
    assert data == {"a": {"b": {"created": True}}}


def test_csonpath_bb_missing_leaf_is_none() -> None:
    bb = BetterBee([["custom", "x"]])
    seen: list[tuple] = []

    def callback(line, json_in, json_out, extra_roots) -> None:
        seen.append((extra_roots[0], extra_roots[1]))

    bb.set_callback(callback)

    assert csonpath.CsonPath("$.a.b").update_or_create_bb({}, bb) == 1
    assert seen == [(None, "b")]


def test_csonpath_bb_requires_better_bee() -> None:
    with pytest.raises(TypeError, match="bb must be a BetterBee"):
        csonpath.CsonPath("$").update_or_create_bb({}, object())


# --- BB -> csonpath instruction -------------------------------------------
# ["bb_script", path, sub] walks path in write mode and runs the compiled
# sub-program on each match with the same $1/$2/$3... contract as the
# direct primitive.


def test_bb_script_array() -> None:
    bb = BetterBee(
        [
            [
                "bb_script",
                "$.items[*]",
                [["mk-object", "$[$2]"], ["cp", "$1", "$[$2].v"]],
            ]
        ]
    )
    data = {"items": [1, 2, 3]}

    bb.run(data)

    assert data == {"items": [{"v": 1}, {"v": 2}, {"v": 3}]}


def test_bb_script_object_key() -> None:
    bb = BetterBee(
        [
            [
                "bb_script",
                "$.items.a",
                [["mk-object", "$[$2]"], ["cp", "$1", "$[$2].v"]],
            ]
        ]
    )
    data = {"items": {"a": 10}}

    bb.run(data)

    assert data == {"items": {"a": {"v": 10}}}


def test_bb_script_extra_roots() -> None:
    bb = BetterBee([["bb_script", "$.items[*]", [["cp", "$3", "$[$2].ctx"]]]])
    data = {"items": [{"x": 5}]}

    bb.run(data, extra_objs=["outer"])

    assert data == {"items": [{"x": 5, "ctx": "outer"}]}


def test_bb_script_unknown_callback() -> None:
    bb = BetterBee([["bb_script", "$.items[*]", [["custom", "x"]]]])
    seen: list[tuple] = []

    def callback(line, json_in, json_out, extra_roots) -> None:
        seen.append((extra_roots[0], extra_roots[1]))

    bb.set_callback(callback)
    data = {"items": [10, 20]}

    bb.run(data)

    assert seen == [(10, 0), (20, 1)]


def test_bb_script_root_error() -> None:
    bb = BetterBee([["bb_script", "$", [["set", "$[$2].v", 1]]]])

    with pytest.raises(RuntimeError, match="cannot write the root"):
        bb.run({"a": 1})


def test_bb_script_sub_error() -> None:
    bb = BetterBee([["bb_script", "$.items[*]", [["set", "$", 1]]]])

    with pytest.raises(ValueError, match="can't update root"):
        bb.run({"items": [1]})


def test_bb_script_missing_leaf() -> None:
    bb = BetterBee(
        [["bb_script", "$.a.b", [["set", "$[$2].created", True]]]]
    )
    data: dict = {}

    bb.run(data)

    assert data == {"a": {"b": {"created": True}}}


def test_bb_script_bad_sub_program() -> None:
    with pytest.raises(ValueError, match="rules must be an array"):
        BetterBee([["bb_script", "$.a", "not a program"]])


# --- if-type --------------------------------------------------------------
# ["if-type", path, type, then, else?] branches on the type found at `path`.


def _if_type_program() -> list:
    return [
        [
            "if-type",
            "$.a",
            "array",
            [["set", "$.kind", "array"]],
            [["set", "$.kind", "other"]],
        ]
    ]


def test_if_type_then() -> None:
    data = {"a": [1]}

    BetterBee(_if_type_program()).run(data)

    assert data == {"a": [1], "kind": "array"}


def test_if_type_else() -> None:
    data = {"a": 1}

    BetterBee(_if_type_program()).run(data)

    assert data == {"a": 1, "kind": "other"}


def test_if_type_without_else() -> None:
    bb = BetterBee(
        [
            ["if-type", "$.a", "array", [["set", "$.seen", True]]],
            ["set", "$.after", True],
        ]
    )
    data: dict = {"a": 1}

    bb.run(data)

    assert data == {"a": 1, "after": True}


@pytest.mark.parametrize(
    ("value", "type_name"),
    [
        ([1], "array"),
        ({"x": 1}, "object"),
        ("x", "string"),
        (1, "integer"),
        (True, "boolean"),
        (None, "null"),
    ],
)
def test_if_type_matches(value, type_name) -> None:
    bb = BetterBee(
        [
            [
                "if-type",
                "$.a",
                type_name,
                [["set", "$.ok", True]],
                [["set", "$.ok", False]],
            ]
        ]
    )
    data = {"a": value}

    bb.run(data)

    assert data["ok"] is True


def test_if_type_nested() -> None:
    bb = BetterBee(
        [
            [
                "if-type",
                "$.a",
                "array",
                [
                    [
                        "if-type",
                        "$.a[0]",
                        "integer",
                        [["set", "$.kind", "int"]],
                        [["set", "$.kind", "other"]],
                    ]
                ],
                [["set", "$.kind", "not-array"]],
            ]
        ]
    )
    data = {"a": [1]}

    bb.run(data)

    assert data["kind"] == "int"


def test_if_type_extra_roots() -> None:
    bb = BetterBee(
        [
            [
                "bb_script",
                "$.items[*]",
                [
                    [
                        "if-type",
                        "$1.x",
                        "integer",
                        [["set", "$[$2].int", True]],
                        [["set", "$[$2].int", False]],
                    ]
                ],
            ]
        ]
    )
    data = {"items": [{"x": 1}, {"x": "a"}]}

    bb.run(data)

    assert data == {
        "items": [{"x": 1, "int": True}, {"x": "a", "int": False}]
    }


def test_if_type_unknown_callback() -> None:
    bb = BetterBee([["if-type", "$.a", "array", [["custom", "x"]], []]])
    seen: list[str] = []

    def callback(line, json_in, json_out, extra_roots) -> None:
        seen.append(line[0])

    bb.set_callback(callback)
    bb.run({"a": []})

    assert seen == ["custom"]


def test_if_type_bad_type() -> None:
    with pytest.raises(ValueError, match="invalid type"):
        BetterBee([["if-type", "$.a", "wat", []]])


def test_if_type_needs_program() -> None:
    with pytest.raises(ValueError, match="rules must be an array"):
        BetterBee([["if-type", "$.a", "array"]])


@pytest.mark.parametrize(
    ("value", "type_name"),
    [
        ([1], "ARRAY"),
        ({"x": 1}, "Object"),
        ("x", "STRING"),
        (1, "Integer"),
        (True, "BOOLEAN"),
        (None, "Null"),
    ],
)
def test_if_type_type_case_insensitive(value, type_name) -> None:
    bb = BetterBee(
        [
            [
                "if-type",
                "$.a",
                type_name,
                [["set", "$.ok", True]],
                [["set", "$.ok", False]],
            ]
        ]
    )
    data = {"a": value}

    bb.run(data)

    assert data["ok"] is True


# --- if-empty / fail -------------------------------------------------------


def _if_empty_program() -> list:
    return [
        [
            "if-empty",
            "$.a",
            [["set", "$.empty", True]],
            [["set", "$.empty", False]],
        ]
    ]


def test_if_empty_then() -> None:
    data = {"a": []}

    BetterBee(_if_empty_program()).run(data)

    assert data == {"a": [], "empty": True}


def test_if_empty_else() -> None:
    data = {"a": [1]}

    BetterBee(_if_empty_program()).run(data)

    assert data == {"a": [1], "empty": False}


@pytest.mark.parametrize("value", [None, 1, "x", {}, [None]])
def test_if_empty_only_matches_empty_array(value) -> None:
    data = {"a": value}

    BetterBee(_if_empty_program()).run(data)

    assert data["empty"] is False


def test_if_empty_without_else() -> None:
    bb = BetterBee(
        [
            ["if-empty", "$.a", [["set", "$.seen", True]]],
            ["set", "$.after", True],
        ]
    )
    data: dict = {"a": [1]}

    bb.run(data)

    assert data == {"a": [1], "after": True}


def test_if_empty_extra_root() -> None:
    bb = BetterBee(
        [
            [
                "bb_script",
                "$.items[*]",
                [
                    [
                        "if-empty",
                        "$1",
                        [["set", "$[$2]", "empty"]],
                        [["set", "$[$2]", "full"]],
                    ]
                ],
            ]
        ]
    )
    data = {"items": [[], [1]]}

    bb.run(data)

    assert data == {"items": ["empty", "full"]}


def test_fail() -> None:
    bb = BetterBee([["fail", "boom"]])

    with pytest.raises(ValueError, match="boom"):
        bb.run({})


def test_fail_inside_if_empty() -> None:
    bb = BetterBee(
        [["if-empty", "$.a", [["fail", "empty list"]], [["set", "$.ok", True]]]]
    )
    data = {"a": []}

    with pytest.raises(ValueError, match="empty list"):
        bb.run(data)


def test_fail_needs_message() -> None:
    with pytest.raises(ValueError, match="fail"):
        BetterBee([["fail", 42]])


# --- reuse / mixed dispatch ------------------------------------------------
# One program (one bound label table) reused on several payloads; each run
# takes both branches of if-type and goes through force-cp + bb_script.


def test_program_reused_across_payloads() -> None:
    bb = BetterBee(
        [
            [
                "foreach-ref",
                "$.items[*]",
                [
                    [
                        "if-type",
                        "$2",
                        "integer",
                        [["force-cp", "$2", "$.out[$1].n"]],
                        [["force-cp", "$2", "$.out[$1].s"]],
                    ]
                ],
                "$.out",
            ],
            [
                "bb_script",
                "$.extra[*]",
                [["mk-object", "$[$2]"], ["cp", "$1", "$[$2].v"]],
            ],
        ]
    )
    numbers = {"items": [1, 2], "extra": [7]}
    strings = {"items": ["a"], "extra": []}

    bb.run(numbers)
    bb.run(strings)

    assert numbers["out"] == [{"n": 1}, {"n": 2}]
    assert numbers["extra"] == [{"v": 7}]
    assert strings["out"] == [{"s": "a"}]
    assert strings["extra"] == []


# --- non-string paths ------------------------------------------------------
# BB_GET_STR_STRICT keeps the "NULL when not a string" contract, so a bad
# path argument is reported instead of being stringified (json-c) or raising
# a Python TypeError from PyUnicode_AsUTF8.


@pytest.mark.parametrize(
    "program",
    [
        [["cp", "$.a", 42]],
        [["cp", 42, "$.b"]],
        [["force-cp", 42, "$.b"]],
        [["foreach-ref", 42, [["set", "$.x", 1]]]],
        [["mk-array", 42]],
        [["set", 42, 1]],
        [["bb_script", 42, []]],
        [["if-type", 42, "array", []]],
        [["if-empty", 42, []]],
        [["rm", 42]],
        [["rm"]],
    ],
)
def test_non_string_path(program) -> None:
    with pytest.raises(ValueError, match="path must be a string"):
        BetterBee(program)
