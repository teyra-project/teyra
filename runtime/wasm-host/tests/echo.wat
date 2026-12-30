(component
 (core module $m
   (memory (export "memory") 1)
   (func (export "alloc") (param i32 i32 i32 i32) (result i32) i32.const 64)
   (func (export "echo") (param i32 i32) (result i32)
     i32.const 8 local.get 0 i32.store
     i32.const 12 local.get 1 i32.store
     i32.const 8)
   (func (export "id") (param i64) (result i64) local.get 0))
 (core instance $c (instantiate $m))
 (func (export "echo") (param "text" string) (result string)
   (canon lift (core func $c "echo") (memory (core memory $c "memory")) (realloc (core func $c "alloc"))))
 (func $id (param "n" u64) (result u64) (canon lift (core func $c "id")))
 (instance (export "numbers") (export "id" (func $id))))
