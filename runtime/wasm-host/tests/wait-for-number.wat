(component
  (type $input (future u32))
  (type $task (func async (param "input" $input) (result u32)))
  (core module $heap (memory (export "m") 1))
  (core instance $h (instantiate $heap))
  (alias core export $h "m" (core memory $m))
  (core func $return (canon task.return (result u32)))
  (core func $read (canon future.read $input (memory $m) async))
  (core func $drop (canon future.drop-readable $input))
  (core func $new (canon waitable-set.new))
  (core func $join (canon waitable.join))
  (core func $free (canon waitable-set.drop))
  (core module $consumer
    (import "h" "m" (memory 1))
    (import "h" "return" (func $return (param i32)))
    (import "h" "read" (func $read (param i32 i32) (result i32)))
    (import "h" "drop" (func $drop (param i32)))
    (import "h" "new" (func $new (result i32)))
    (import "h" "join" (func $join (param i32 i32)))
    (import "h" "free" (func $free (param i32)))
    (global $set (mut i32) i32.const 0)
    (func $done (param i32) (result i32)
      local.get 0 call $drop
      i32.const 0 i32.load i32.const 2 i32.mul call $return i32.const 0)
    (func (export "start") (param i32) (result i32)
      local.get 0 i32.const 0 call $read i32.const -1 i32.ne
      if local.get 0 call $done return end
      call $new global.set $set
      local.get 0 global.get $set call $join
      global.get $set i32.const 4 i32.shl i32.const 2 i32.or)
    (func (export "resume") (param i32 i32 i32) (result i32)
      local.get 0 i32.const 4 i32.ne if unreachable end
      local.get 1 i32.const 0 call $join
      global.get $set call $free
      local.get 1 call $done))
  (core instance $i (instantiate $consumer
    (with "h" (instance (export "m" (memory $m))
      (export "return" (func $return)) (export "read" (func $read))
      (export "drop" (func $drop)) (export "new" (func $new))
      (export "join" (func $join)) (export "free" (func $free))))))
  (alias core export $i "resume" (core func $resume))
  (func (export "double") (type $task) (canon lift (core func $i "start") async (callback $resume))))
