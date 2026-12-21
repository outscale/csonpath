# cbd-py example

Small `csonpath.BetterDeal` example with rules loaded from `rules.json` and two
custom rules (`uppercase` and `sum`) implemented through `set_callback()`.

Run from the repository root:

```sh
PYTHONPATH=. ./examples/cbd-py/main.py <<'EOF'
{"user":{"name":"alice"},"orders":[{"amount":10},{"amount":5}]}
EOF
```

Output:

```json
{
  "name": "alice",
  "active": true,
  "display_name": "ALICE",
  "total": 15
}
```
