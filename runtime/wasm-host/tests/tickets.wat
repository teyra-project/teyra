(component
  (type $ticket (resource (rep i32)))
  (core func $new (canon resource.new $ticket))
  (core func $drop (canon resource.drop $ticket))
  (core module $m
    (import "host" "new" (func $new (param i32) (result i32)))
    (import "host" "drop" (func $drop (param i32)))
    (func (export "issue") (param i32) (result i32) local.get 0 call $new)
    (func (export "read") (param i32) (result i32) local.get 0)
    (func (export "take") (param i32) local.get 0 call $drop))
  (core instance $m (instantiate $m
    (with "host" (instance (export "new" (func $new)) (export "drop" (func $drop))))))
  (func $issue (param "n" u32) (result (own $ticket)) (canon lift (core func $m "issue")))
  (func $read (param "key" (borrow $ticket)) (result u32) (canon lift (core func $m "read")))
  (func $take (param "key" (own $ticket)) (canon lift (core func $m "take")))
  (instance $api
    (export "ticket" (type $ticket))
    (export "issue" (func $issue))
    (export "read" (func $read))
    (export "take" (func $take)))
  (export "api" (instance $api)))
