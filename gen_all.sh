#!/bin/bash
set -euo pipefail

# Regenerate cbd-extra.h from cbd-extra.json:
#   ./gen_all.sh > cbd-extra.h
#   ./gen_all.sh other-rules.json > cbd-extra.h

src="${1:-cbd-extra.json}"

echo "/* generated from $src by gen_all.sh -- do not edit */"
jq -r 'keys[]' "$src" | while read -r key; do
    jq -c --arg k "$key" '.[$k]' "$src" | ./genc.sh "$key"
    echo
done
echo "#undef CBD_EXTRA_TOK"
