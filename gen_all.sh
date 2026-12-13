#!/bin/bash
set -euo pipefail

# Regenerate bb-extra.h from bb-extra.json:
#   ./gen_all.sh > bb-extra.h
#   ./gen_all.sh other-rules.json > bb-extra.h

src="${1:-bb-extra.json}"

echo "/* generated from $src by gen_all.sh -- do not edit */"
jq -r 'keys[]' "$src" | while read -r key; do
    jq -c --arg k "$key" '.[$k]' "$src" | ./genc.sh "$key"
    echo
done
echo "#undef BB_EXTRA_TOK"
