#!/usr/bin/env python3
"""Small csonpath.BetterDeal example.

Reads the input JSON document from stdin, runs the rules from rules.json and
writes the resulting JSON document to stdout.
"""

import json
import sys
from pathlib import Path

import csonpath


def handle_custom_rule(line, json_in, json_out, extra_roots):
    name = line[0]

    if name == "uppercase":
        src, dst = line[1], line[2]
        value = csonpath.CsonPath(src).find_first(json_in)
        if isinstance(value, str):
            csonpath.CsonPath(dst).update_or_create(json_out, value.upper())
        return

    if name == "sum":
        src, dst = line[1], line[2]
        values = csonpath.CsonPath(src).find_all(json_in) or []
        total = sum(
            value
            for value in values
            if isinstance(value, (int, float)) and not isinstance(value, bool)
        )
        csonpath.CsonPath(dst).update_or_create(json_out, total)
        return

    raise ValueError(f"unknown rule: {name}")


def main():
    rules_path = Path(__file__).with_name("rules.json")
    with rules_path.open(encoding="utf-8") as f:
        rules = json.load(f)

    data = json.load(sys.stdin)

    cbd = csonpath.BetterDeal(rules)
    cbd.set_callback(handle_custom_rule)

    output = {}
    cbd.run(data, output)

    json.dump(output, sys.stdout, indent=2)
    sys.stdout.write("\n")


if __name__ == "__main__":
    main()
