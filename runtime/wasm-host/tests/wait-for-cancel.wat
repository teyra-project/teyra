;; Counterpart for a lowered async import. It can only finish by receiving a
;; cancellation event; a synchronous import or a leaked subtask fails the test.
(component
  (type $input (future u32))
  (type $task (func async (param "input" $input) (result u32)))
  (core func $cancel (canon task.cancel))
  (core func $drop (canon future.drop-readable $input))
  (core func $new (canon waitable-set.new))
  (core func $free (canon waitable-set.drop))
  (core module $peer
    (import "h" "cancel" (func $cancel))
    (import "h" "drop" (func $drop (param i32)))
    (import "h" "new" (func $new (result i32)))
    (import "h" "free" (func $free (param i32)))
    (global $set (mut i32) i32.const 0)
    (global $reader (mut i32) i32.const 0)
    (global $count (mut i32) i32.const 0)
    (func (export "start") (param i32) (result i32)
      local.get 0 global.set $reader
      call $new global.set $set
      global.get $set i32.const 4 i32.shl i32.const 2 i32.or)
    (func (export "resume") (param i32 i32 i32) (result i32)
      local.get 0 i32.const 6 i32.ne if unreachable end
      global.get $reader call $drop
      global.get $set call $free
      global.get $count i32.const 1 i32.add global.set $count
      call $cancel i32.const 0)
    (func (export "count") (result i32) global.get $count))
  (core instance $p (instantiate $peer
    (with "h" (instance (export "cancel" (func $cancel)) (export "drop" (func $drop))
      (export "new" (func $new)) (export "free" (func $free))))))
  (alias core export $p "resume" (core func $resume))
  (func (export "park") (type $task) (canon lift (core func $p "start") async (callback $resume)))
  (func (export "count") (result u32) (canon lift (core func $p "count"))))
