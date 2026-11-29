from __future__ import annotations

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


if __name__ == "__main__":
    test_cp_only()
    test_cp_and_fallback()
    print("OK")
