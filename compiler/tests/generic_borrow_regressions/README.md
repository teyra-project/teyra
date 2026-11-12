# Generic reference argument regression plan

Run each fixture independently with `veyra check <file>`. The candidate expectation below is not yet verified: the available bridge was built without this patch. Bridge runs were used only to record the original behavior.

| Fixture | Candidate expectation | Bridge baseline observation |
|---|---|---|
| `01_inferred_mut_saved_reference.ve` | exit 0 | fails generic inference from `&mut World<int>` |
| `02_explicit_mut_saved_reference.ve` | exit 0 | reproduces `expected @native:0<int>, found &mut @native:0<int>` with explicit `T=int` and `U` from the enclosing generic |
| `03_direct_mut_fields.ve` | exit 0 | exit 0; direct-place control |
| `04_mut_to_read_reborrow.ve` | exit 0 | reference/value mismatch (baseline fixture uses explicit generic argument) |
| `05_immutable_rejected_for_mut.ve` | exit 1; diagnostic may be the existing preview mismatch or a later mutability diagnostic | exit 1 with preview mismatch; this proves rejection only, not the desired diagnostic stage |
| `06_by_value_keeps_reference_type.ve` | exit 0 | exit 0; confirms mode 0 must not project a reference to its referent |
| `07_alias_nested_generic_inference.ve` | exit 0 | fails generic inference through the saved reference |
| `08_concrete_scalar_read_by_value.ve` | exit 0, stdout `5\n` | known passing bridge compatibility case |
| `09_readonly_aggregate_cannot_transfer.ve` | exit 1, transfer/borrow diagnostic | must not silently project a read borrow into an owned aggregate transfer |

This is a semantic `check` suite, not a runtime test. Candidate passes are pending a compiler built from the candidate. Do not interpret bridge failures on positive cases as candidate failures.
