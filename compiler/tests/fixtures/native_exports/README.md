# Exact Linux native export boundary

`linux_runtime.ve` exports the allowed user symbol `checked_target_export`.
Its eventual Linux executable must resolve that symbol through `dlsym`, call
the exact `i32(i32)` pointer ABI and receive 42, and fail to resolve `main`.
The linker must receive the compiler-generated dynamic list and undefined
root for `checked_target_export`. No linker inputs have been emitted yet;
the private direct-LLD toolchain wrapper forwards those arguments unchanged.

`linux_reserved_prefix_negative.ve` preserves the original input byte for
byte. Its `veyra_checked_target_export` name must fail checking with
`native export requires a C identifier outside reserved runtime prefixes`.
Check it on the host to isolate this diagnostic: shared010's Linux source
check fails earlier on an unrelated Foundation import. Do not weaken the
reserved-prefix rule or SDK availability guards.

Shared010 G1 checked the corrected positive input on macOS and rejected the
negative input with that exact diagnostic. Its Linux check of the corrected
input still rejected the unavailable Foundation package. No Linux link or
guest runtime proof is claimed. Actual Linux execution waits for the matching
shared011 G1 and a separately granted native group.
