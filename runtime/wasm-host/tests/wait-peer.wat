;; Accept both readers immediately. The host explicitly unblocks one write at a
;; time. A missing or cancelled pending write is a test failure, not a retry.
(component
  (type $events (stream u8))
  (type $answer (future u32))
  (type $listen (func async (param "events" $events) (param "answer" $answer)))
  (core module $heap (memory (export "m") 1))
  (core instance $h (instantiate $heap))
  (alias core export $h "m" (core memory $m))
  (core func $return (canon task.return))
  (core func $read (canon stream.read $events (memory $m) async))
  (core func $close (canon stream.drop-readable $events))
  (core func $get (canon future.read $answer (memory $m) async))
  (core func $drop (canon future.drop-readable $answer))
  (core module $peer
    (import "h" "m" (memory 1))
    (import "h" "return" (func $return))
    (import "h" "read" (func $read (param i32 i32 i32) (result i32)))
    (import "h" "close" (func $close (param i32)))
    (import "h" "get" (func $get (param i32 i32) (result i32)))
    (import "h" "drop" (func $drop (param i32)))
    (global $stream (mut i32) i32.const 0)
    (global $future (mut i32) i32.const 0)
    (func (export "listen") (param i32 i32) (result i32)
      local.get 0 global.set $stream
      local.get 1 global.set $future
      call $return i32.const 0)
    (func (export "resume") (param i32 i32 i32) (result i32) unreachable)
    (func (export "next") (result i32)
      global.get $stream i32.const 0 i32.const 1 call $read
      i32.const 4 i32.shr_u i32.const 1 i32.ne if unreachable end
      global.get $stream call $close
      i32.const 0 i32.load8_u)
    (func (export "result") (result i32)
      global.get $future i32.const 4 call $get if unreachable end
      global.get $future call $drop
      i32.const 4 i32.load))
  (core instance $i (instantiate $peer
    (with "h" (instance (export "m" (memory $m)) (export "return" (func $return))
      (export "read" (func $read)) (export "close" (func $close))
      (export "get" (func $get)) (export "drop" (func $drop))))))
  (alias core export $i "resume" (core func $resume))
  (func (export "listen") (type $listen) (canon lift (core func $i "listen") async (callback $resume)))
  (func (export "next") (result u32) (canon lift (core func $i "next")))
  (func (export "result") (result u32) (canon lift (core func $i "result"))))
