(component
  (import "twice" (func $sync (param "n" u32) (result u32)))
  (import "later" (func $async async (param "n" u32) (result u32)))
  (core func $sync (canon lower (func $sync)))
  (core func $async (canon lower (func $async)))
  (core module $caller
    (import "env" "now" (func $now (param i32) (result i32)))
    (import "env" "later" (func $later (param i32) (result i32)))
    (func (export "both") (param i32) (result i32)
      local.get 0 call $now call $later i32.const 2 i32.add)
    (func (export "one") (param i32) (result i32) local.get 0 call $now))
  (core instance $i (instantiate $caller
    (with "env" (instance (export "now" (func $sync)) (export "later" (func $async))))))
  (func (export "both") async (param "n" u32) (result u32) (canon lift (core func $i "both")))
  (func (export "one") (param "n" u32) (result u32) (canon lift (core func $i "one"))))
