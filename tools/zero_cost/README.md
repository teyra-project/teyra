# zero_cost

GATE-01 zero-cost gate prototype. Run:

```sh
./tools/zero_cost/smoke.sh
```

Set `TEYRA` to test a compiler built from this tree instead of the seed:

```sh
./bin/teyra build compiler/main.te -o build/teyra-inline
TEYRA=build/teyra-inline ./tools/zero_cost/smoke.sh
```

See [docs/zero-cost-gate.md](../../docs/zero-cost-gate.md) for the comparison
dimensions, thresholds, receipt schema and the private-wrapper linkage rule.
