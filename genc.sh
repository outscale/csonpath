#!/usr/bin/env bash
set -euo pipefail

# Turn one rule (JSON on stdin) into a CBD_EXTRA_TOK() block.
#   printf '%s' '[[...]]' | ./genc.sh listify
#
# Array variables are named after their position in the tree (a0, a0_3,
# a0_3_0, ...) so nested arrays never share a variable.
#
# A string containing "{$1 path}" is built at compile time with the path of
# the rule being compiled: the generated block can read the rule `line`.

NAME="${1:-generated}"

jq -r --arg name "$NAME" '
def emit($v; $dst; $id):
    if ($v | type) == "array" then
        "CSONPATH_JSON a\($id) = CSONPATH_NEW_ARRAY(); CSONPATH_ARRAY_APPEND(\($dst), a\($id));\n"
        + ([range(0; ($v | length)) as $i
            | emit($v[$i]; "a\($id)"; "\($id)_\($i)")] | join(""))
        + "CSONPATH_REMOVE(a\($id));\n"
    elif ($v | type) == "string" and ($v | contains("{$1 path}")) then
        ($v | split("{$1 path}")) as $parts
        | ([range(0; (($parts | length) * 2) - 1)] | map("%s") | join("")) as $fmt
        | ([range(0; ($parts | length)) as $i
            | (($parts[$i] | @json),
               (if $i < ($parts | length) - 1 then "cbd_extra_path" else empty end))]
           | join(", ")) as $args
        | "{ CSONPATH_CLEANUP_STR const char *cbd_extra_path = CBD_GET_STR_STRICT(CSONPATH_AT(line, 1)); char cbd_msg[512]; snprintf(cbd_msg, sizeof cbd_msg, \($fmt | @json), \($args)); el = CSONPATH_NEW_STR(cbd_msg); CSONPATH_ARRAY_APPEND(\($dst), el); CSONPATH_REMOVE(el); }\n"
    else
        (
            if ($v | type) == "string" then
                "CSONPATH_NEW_STR(\($v | @json))"
            elif $v == null then
                "CSONPATH_NEW_NULL()"
            elif ($v | type) == "boolean" then
                "CSONPATH_NEW_BOOL(\($v | tostring))"
            elif ($v | type) == "number" then
                "CSONPATH_NEW_NUMBER(\($v | tostring))"
            else
                error("Unsupported JSON type")
            end
        ) as $ctor
        | "el = \($ctor); CSONPATH_ARRAY_APPEND(\($dst), el); CSONPATH_REMOVE(el);\n"
    end;

"CBD_EXTRA_TOK(\($name), {",
"      CSONPATH_JSON r = CSONPATH_NEW_ARRAY();",
"      CSONPATH_JSON el;",
(
    [range(0; length) as $i | emit(.[$i]; "r"; "\($i)")]
    | join("")
    | split("\n")
    | map(select(length > 0) | "      " + .)
    | .[]
),
"      rule_json = r;",
"    })"
'
