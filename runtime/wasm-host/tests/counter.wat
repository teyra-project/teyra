(module
  (global $counter (mut i64) i64.const 0)
  (func (export "evaluate") (param i64) (result i64)
    global.get $counter i64.const 1 i64.add global.set $counter
    global.get $counter local.get 0 i64.add))
