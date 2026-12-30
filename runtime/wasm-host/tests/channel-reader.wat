(component
  (type $events (stream u32))
  (type $answer (future u32))
  (core module $heap (memory (export "m") 1))
  (core instance $h (instantiate $heap))
  (alias core export $h "m" (core memory $m))
  (core func $read (canon stream.read $events (memory $m) async))
  (core func $close (canon stream.drop-readable $events))
  (core func $get (canon future.read $answer (memory $m) async))
  (core func $drop (canon future.drop-readable $answer))
  (core func $set (canon waitable-set.new))
  (core func $join (canon waitable.join))
  (core func $poll (canon waitable-set.poll (memory $m)))
  (core func $free (canon waitable-set.drop))
  (core module $consumer
    (import "env" "m" (memory 1))
    (import "env" "read" (func $read (param i32 i32 i32) (result i32)))
    (import "env" "close" (func $close (param i32)))
    (import "env" "get" (func $get (param i32 i32) (result i32)))
    (import "env" "drop" (func $drop (param i32)))
    (import "env" "set" (func $set (result i32)))
    (import "env" "join" (func $join (param i32 i32)))
    (import "env" "poll" (func $poll (param i32 i32) (result i32)))
    (import "env" "free" (func $free (param i32)))
    (global $sr (mut i32) i32.const 0)
    (global $fr (mut i32) i32.const 0)
    (func $ack (param $handle i32) (result i32) (local $set i32)
      local.get $handle call $set local.tee $set call $join
      local.get $set i32.const 0 call $poll i32.eqz if unreachable end
      local.get $handle i32.const 0 call $join
      local.get $set call $free
      i32.const 4 i32.load)
    (func (export "listen") (param $s i32) (param $f i32)
      local.get $s global.set $sr
      local.get $f global.set $fr
      local.get $s i32.const 16 i32.const 1 call $read i32.const -1 i32.ne if unreachable end
      local.get $f i32.const 24 call $get i32.const -1 i32.ne if unreachable end)
    (func (export "finish") (result i32)
      global.get $sr call $ack i32.const 16 i32.ne if unreachable end
      global.get $fr call $ack if unreachable end
      global.get $sr call $close
      global.get $fr call $drop
      i32.const 16 i32.load i32.const 24 i32.load i32.add))
  (core instance $i (instantiate $consumer
    (with "env" (instance
      (export "m" (memory $m)) (export "read" (func $read)) (export "close" (func $close))
      (export "get" (func $get)) (export "drop" (func $drop))
      (export "set" (func $set)) (export "join" (func $join))
      (export "poll" (func $poll)) (export "free" (func $free))))))
  (func (export "listen") (param "events" $events) (param "answer" $answer)
    (canon lift (core func $i "listen")))
  (func (export "finish") (result u32) (canon lift (core func $i "finish"))))
