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


# --- force-cp --------------------------------------------------------------
# Same contract as the Python rule: copy the first non-null source, or write
# the fallback (a JSON null when absent) when every source is missing/null.


def test_force_cp_copies_existing_value() -> None:
    data = {"a": 1}

    BetterDeal([["force-cp", "$.a", "$.b"]]).run(data)

    assert data == {"a": 1, "b": 1}


def test_force_cp_writes_null_when_missing() -> None:
    data: dict = {}

    BetterDeal([["force-cp", "$.missing", "$.b"]]).run(data)

    assert data == {"b": None}


def test_force_cp_writes_null_when_source_is_null() -> None:
    data = {"a": None}

    BetterDeal([["force-cp", "$.a", "$.b"]]).run(data)

    assert data == {"a": None, "b": None}


def test_force_cp_literal_fallback() -> None:
    data: dict = {}

    BetterDeal([["force-cp", "$.missing", "$.b", "fallback"]]).run(data)

    assert data == {"b": "fallback"}


def test_force_cp_multi_source_first_non_null() -> None:
    data = {"a": None, "b": 2}

    BetterDeal([["force-cp", ["$.a", "$.missing", "$.b"], "$.out"]]).run(data)

    assert data["out"] == 2


def test_force_cp_multi_source_all_missing_uses_fallback() -> None:
    data: dict = {}

    BetterDeal([["force-cp", ["$.a", "$.b"], "$.out", 7]]).run(data)

    assert data["out"] == 7


# --- rm --------------------------------------------------------------------
# Native delete: same semantics as the CDJ rule, in-place only.  The Python
# backend compacts arrays (the json-c one leaves null holes instead), and
# filters re-loop so consecutive matches are all removed.


def test_rm_native_object() -> None:
    cbd = BetterDeal([["rm", "$.a.b"], ["rm", "$.missing"], ["rm", "$"]])

    def fallback(line, json_in, json_out, extra_roots) -> None:
        raise AssertionError(f"rm went through the callback: {line}")

    cbd.set_callback(fallback)
    data = {"a": {"b": 1, "keep": 2}, "top": 3}

    cbd.run(data)

    assert data == {"a": {"keep": 2}, "top": 3}


def test_rm_array_compacts() -> None:
    data = {"items": ["a", "b", "c"]}

    BetterDeal([["rm", "$.items[1]"]]).run(data)

    assert data == {"items": ["a", "c"]}


def test_rm_wildcard_empties() -> None:
    data = {"items": [1, 2, 3]}

    BetterDeal([["rm", "$.items[*]"]]).run(data)

    assert data == {"items": []}


def test_rm_filter_reloops() -> None:
    data = {
        "users": [
            {"type": "a", "n": 1},
            {"type": "a", "n": 2},
            {"type": "b", "n": 3},
        ]
    }

    BetterDeal([["rm", '$.users[?type == "a"]']]).run(data)

    assert data == {"users": [{"type": "b", "n": 3}]}


def test_rm_extra_roots() -> None:
    cbd = BetterDeal(
        [["foreach-ref", "$.items[*]", [["rm", "$2.drop"]]]]
    )
    data = {"items": [{"drop": 1, "keep": 2}, {"drop": 3, "keep": 4}]}

    cbd.run(data)

    assert data == {"items": [{"keep": 2}, {"keep": 4}]}


def test_rm_separate_output_raises() -> None:
    cbd = BetterDeal([["rm", "$.a"]])
    json_in = {"a": 1}
    json_out: dict = {}

    with pytest.raises(RuntimeError, match="separate output"):
        cbd.run(json_in, json_out)

    assert json_in == {"a": 1}
    assert json_out == {}


# --- listify / unlistify ---------------------------------------------------
# Generated from cbd-extra.json into cbd-extra.h; they are sugar for a
# cbd_script sub-program built with if-type / if-empty / fail.


def test_listify_native() -> None:
    cbd = BetterDeal(
        [
            ["listify", "$.a.b"],
        ]
    )
    data = {"a": {"b": 42}, "list": [7, 8, 9]}

    cbd.run(data)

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

    BetterDeal([["listify", "$.a"]]).run(data)

    assert data["a"] == expected


def test_listify_is_noop_on_array() -> None:
    data = {"a": [1, 2]}

    BetterDeal([["listify", "$.a"]]).run(data)

    assert data == {"a": [1, 2]}


def test_listify_many() -> None:
    data = {"a": 1, "b": [2], "c": None}

    BetterDeal([["listify", "$.*"]]).run(data)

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

    BetterDeal([["unlistify", "$.a"]]).run(data)

    assert data["a"] == expected


@pytest.mark.parametrize("value", [1, "x", {"k": 1}, None, True])
def test_unlistify_is_noop_on_non_arrays(value) -> None:
    data = {"a": value}

    BetterDeal([["unlistify", "$.a"]]).run(data)

    assert data == {"a": value}


def test_unlistify_empty_array_raises() -> None:
    data = {"a": []}

    with pytest.raises(
        ValueError, match=r"unlistify: cannot unlistify empty list at '\$\.a'"
    ):
        BetterDeal([["unlistify", "$.a"]]).run(data)


def test_listify_unlistify_roundtrip() -> None:
    data = {"a": {"k": 1}}

    BetterDeal([["listify", "$.a"], ["unlistify", "$.a"]]).run(data)

    assert data == {"a": {"k": 1}}


def test_listify_inside_foreach_ref() -> None:
    cbd = BetterDeal([["foreach-ref", "$.items[*]", [["listify", "$2.x"]]]])
    data = {"items": [{"x": 1}, {"x": [2]}]}

    cbd.run(data)

    assert data == {"items": [{"x": [1]}, {"x": [2]}]}


def test_unlistify_inside_foreach_ref() -> None:
    cbd = BetterDeal([["foreach-ref", "$.items[*]", [["unlistify", "$2.x"]]]])
    data = {"items": [{"x": [1]}, {"x": [2, 3]}]}

    cbd.run(data)

    assert data == {"items": [{"x": 1}, {"x": 2}]}


def test_unlistify_empty_inside_foreach_ref_reports_rule_path() -> None:
    cbd = BetterDeal([["foreach-ref", "$.items[*]", [["unlistify", "$2.x"]]]])
    data = {"items": [{"x": []}]}

    with pytest.raises(ValueError, match=r"at '\$2\.x'"):
        cbd.run(data)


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


def test_foreach_ref_aliases() -> None:
    cbd = BetterDeal(
        [
            [
                "foreach-ref",
                "$.items[*]",
                [["cp", "$item.name", "$.out[$index].name"]],
            ],
        ]
    )
    data = {
        "items": [{"name": "Alice"}, {"name": "Bob"}],
        "out": [],
    }

    cbd.run(data)

    assert data["out"] == [{"name": "Alice"}, {"name": "Bob"}]


def test_foreach_ref_aliases_with_count_path() -> None:
    cbd = BetterDeal(
        [
            [
                "foreach-ref",
                "$.items[*]",
                [["cp", "$item.name", "$.out[$index].name"]],
                "$.out",
            ],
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
    with pytest.raises(ValueError, match="path must be a string"):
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


def test_cbd_script_aliases() -> None:
    cbd = BetterDeal(
        [
            [
                "cbd_script",
                "$.items[*]",
                [["mk-object", "$[$key]"], ["cp", "$value", "$[$key].v"]],
            ]
        ]
    )
    data = {"items": [1, 2, 3]}

    cbd.run(data)

    assert data == {"items": [{"v": 1}, {"v": 2}, {"v": 3}]}


def test_cbd_script_aliases_with_extra_root() -> None:
    cbd = BetterDeal(
        [
            [
                "cbd_script",
                "$.items[*]",
                [["cp", "$3", "$[$key].ctx"]],
            ]
        ]
    )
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

    BetterDeal(_if_type_program()).run(data)

    assert data == {"a": [1], "kind": "array"}


def test_if_type_else() -> None:
    data = {"a": 1}

    BetterDeal(_if_type_program()).run(data)

    assert data == {"a": 1, "kind": "other"}


def test_if_type_without_else() -> None:
    cbd = BetterDeal(
        [
            ["if-type", "$.a", "array", [["set", "$.seen", True]]],
            ["set", "$.after", True],
        ]
    )
    data: dict = {"a": 1}

    cbd.run(data)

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
    cbd = BetterDeal(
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

    cbd.run(data)

    assert data["ok"] is True


def test_if_type_nested() -> None:
    cbd = BetterDeal(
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

    cbd.run(data)

    assert data["kind"] == "int"


def test_if_type_extra_roots() -> None:
    cbd = BetterDeal(
        [
            [
                "cbd_script",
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

    cbd.run(data)

    assert data == {
        "items": [{"x": 1, "int": True}, {"x": "a", "int": False}]
    }


def test_if_type_unknown_callback() -> None:
    cbd = BetterDeal([["if-type", "$.a", "array", [["custom", "x"]], []]])
    seen: list[str] = []

    def callback(line, json_in, json_out, extra_roots) -> None:
        seen.append(line[0])

    cbd.set_callback(callback)
    cbd.run({"a": []})

    assert seen == ["custom"]


def test_if_type_bad_type() -> None:
    with pytest.raises(ValueError, match="invalid type"):
        BetterDeal([["if-type", "$.a", "wat", []]])


def test_if_type_needs_program() -> None:
    with pytest.raises(ValueError, match="rules must be an array"):
        BetterDeal([["if-type", "$.a", "array"]])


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
    cbd = BetterDeal(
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

    cbd.run(data)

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

    BetterDeal(_if_empty_program()).run(data)

    assert data == {"a": [], "empty": True}


def test_if_empty_else() -> None:
    data = {"a": [1]}

    BetterDeal(_if_empty_program()).run(data)

    assert data == {"a": [1], "empty": False}


@pytest.mark.parametrize("value", [None, 1, "x", {}, [None]])
def test_if_empty_only_matches_empty_array(value) -> None:
    data = {"a": value}

    BetterDeal(_if_empty_program()).run(data)

    assert data["empty"] is False


def test_if_empty_without_else() -> None:
    cbd = BetterDeal(
        [
            ["if-empty", "$.a", [["set", "$.seen", True]]],
            ["set", "$.after", True],
        ]
    )
    data: dict = {"a": [1]}

    cbd.run(data)

    assert data == {"a": [1], "after": True}


def test_if_empty_extra_root() -> None:
    cbd = BetterDeal(
        [
            [
                "cbd_script",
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

    cbd.run(data)

    assert data == {"items": ["empty", "full"]}


def test_fail() -> None:
    cbd = BetterDeal([["fail", "boom"]])

    with pytest.raises(ValueError, match="boom"):
        cbd.run({})


def test_fail_inside_if_empty() -> None:
    cbd = BetterDeal(
        [["if-empty", "$.a", [["fail", "empty list"]], [["set", "$.ok", True]]]]
    )
    data = {"a": []}

    with pytest.raises(ValueError, match="empty list"):
        cbd.run(data)


def test_fail_needs_message() -> None:
    with pytest.raises(ValueError, match="fail"):
        BetterDeal([["fail", 42]])


# --- reuse / mixed dispatch ------------------------------------------------
# One program (one bound label table) reused on several payloads; each run
# takes both branches of if-type and goes through force-cp + cbd_script.


def test_program_reused_across_payloads() -> None:
    cbd = BetterDeal(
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
                "cbd_script",
                "$.extra[*]",
                [["mk-object", "$[$2]"], ["cp", "$1", "$[$2].v"]],
            ],
        ]
    )
    numbers = {"items": [1, 2], "extra": [7]}
    strings = {"items": ["a"], "extra": []}

    cbd.run(numbers)
    cbd.run(strings)

    assert numbers["out"] == [{"n": 1}, {"n": 2}]
    assert numbers["extra"] == [{"v": 7}]
    assert strings["out"] == [{"s": "a"}]
    assert strings["extra"] == []


# --- non-string paths ------------------------------------------------------
# CBD_GET_STR_STRICT keeps the "NULL when not a string" contract, so a bad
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
        [["cbd_script", 42, []]],
        [["if-type", 42, "array", []]],
        [["if-empty", 42, []]],
        [["rm", 42]],
        [["rm"]],
    ],
)
def test_non_string_path(program) -> None:
    with pytest.raises(ValueError, match="path must be a string"):
        BetterDeal(program)
