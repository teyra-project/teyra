(component
  (type $record (record (field "key" u32) (field "flag" bool)))
  (type $choice (variant (case "left" u32) (case "right" string)))
  (type $color (enum "red" "blue"))
  (type $rights (flags "read" "write"))
  (core module $m
    (memory (export "memory") 1)
    (global $p (mut i32) (i32.const 64))
    (func (export "alloc") (param i32 i32 i32 i32) (result i32)
      global.get $p global.get $p i32.const 64 i32.add global.set $p)
    ;; Check representative fields after canonical lowering.
    (func (export "ok") (param i32 i32 i32 i32 i32 i32 i32 i32 i32 i32 i32 i32 i32 i32 i32 i32)
      local.get 0 i32.const 0x1fa90 i32.ne if unreachable end
      local.get 1 i32.const -3 i32.ne if unreachable end
      local.get 2 i32.const 1 i32.ne if unreachable end
      local.get 3 i32.eqz if unreachable end
      local.get 4 i32.load16_u offset=2 i32.const 65535 i32.ne if unreachable end
      local.get 5 i32.const 2 i32.ne if unreachable end
      local.get 6 i32.const 1 i32.ne if unreachable end
      local.get 8 i32.const 12 i32.ne if unreachable end
      local.get 9 i32.const 3 i32.ne if unreachable end
      local.get 10 if unreachable end
      local.get 11 i32.const 1 i32.ne if unreachable end
      local.get 12 if unreachable end
      local.get 14 i32.const 1 i32.ne if unreachable end
      local.get 15 i32.const -5 i32.ne if unreachable end))
  (core instance $c (instantiate $m))
  (func $ok (param "tuple" (tuple char s8)) (param "record" $record)
    (param "items" (list u16)) (param "choice" $choice) (param "rights" $rights) (param "color" $color)
    (param "nested" (option (option u8))) (param "response" (result u32 (error s32)))
    (canon lift (core func $c "ok") (memory (core memory $c "memory")) (realloc (core func $c "alloc"))))
  (instance $api
    (export "pair" (type $record))
    (export "choice" (type $choice))
    (export "color" (type $color))
    (export "rights" (type $rights))
    (export "ok" (func $ok)))
  (export "api" (instance $api)))
