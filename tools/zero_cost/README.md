# Zero-cost comparisons

[Build the compiler](../../README.md#build-the-compiler) and run the checks from
the repository root.

```sh
TEYRA="$PWD/build/teyra" ./tools/zero_cost/smoke.sh
```

The runner checks the [fixtures](fixtures/) listed in [cases.json](cases.json).
A successful run means each positive case passed and each negative case
was detected. Inspect `.build/zero-cost-smoke/receipt.json` for individual
comparisons. The next run replaces that directory. See [run.te](run.te)
for the comparison rules and receipt format.
