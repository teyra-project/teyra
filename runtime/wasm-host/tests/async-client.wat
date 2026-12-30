(component
  (import "twice" (func $twice async (param "n" u32) (result u32)))
  (type $task (func async (param "value" u32) (result u32)))
  (core module $heap (memory (export "m") 1))
  (core instance $heap (instantiate $heap))
  (alias core export $heap "m" (core memory $m))
  (core func $run (canon lower (func $twice) (memory $m) async))
  (core func $return (canon task.return (result u32)))
  (core func $new (canon waitable-set.new))
  (core func $join (canon waitable.join))
  (core func $free (canon waitable-set.drop))
  (core func $drop (canon subtask.drop))
  (core module $client
    (import "env" "mem" (memory 1))
    (import "env" "run" (func $run (param i32 i32) (result i32)))
    (import "env" "return" (func $return (param i32)))
    (import "env" "new" (func $new (result i32)))
    (import "env" "join" (func $join (param i32 i32)))
    (import "env" "free" (func $free (param i32)))
    (import "env" "drop" (func $drop (param i32)))
    (global $set (mut i32) i32.const 0)
    (func $wait (result i32)
      global.get $set i32.const 4 i32.shl i32.const 2 i32.or)
    (func $done (result i32)
      i32.const 0 i32.load i32.const 2 i32.add call $return i32.const 0)
    (func (export "start") (param i32) (result i32) (local $id i32)
      local.get 0 i32.const 0 call $run local.tee $id i32.const 2 i32.eq
      if call $done return end
      call $new global.set $set
      local.get $id i32.const 4 i32.shr_u global.get $set call $join
      call $wait)
    (func (export "callback") (param i32 i32 i32) (result i32)
      local.get 0 i32.const 1 i32.ne if unreachable end
      local.get 2 i32.const 2 i32.lt_u if call $wait return end
      local.get 1 i32.const 0 call $join
      global.get $set call $free
      local.get 1 call $drop
      call $done))
  (core instance $i (instantiate $client
    (with "env" (instance (export "mem" (memory $m)) (export "run" (func $run))
      (export "return" (func $return)) (export "new" (func $new))
      (export "join" (func $join)) (export "free" (func $free)) (export "drop" (func $drop))))))
  (alias core export $i "callback" (core func $callback))
  (func (export "answer") (type $task) (canon lift (core func $i "start") async (callback $callback))))
