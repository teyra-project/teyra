(component
  (import "twice" (func $double (param "n" u32) (result u32)))
  (core func $lower (canon lower (func $double)))
  (core module $main
    (import "env" "call" (func $call (param i32) (result i32)))
    (func (export "answer") (param i32) (result i32)
      local.get 0 call $call i32.const 2 i32.add))
  (core instance $i (instantiate $main
    (with "env" (instance (export "call" (func $lower))))))
  (func (export "answer") (param "n" u32) (result u32)
    (canon lift (core func $i "answer"))))
