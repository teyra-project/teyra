use super::*;

fn host() -> Host {
    Host::new(&json!({"fuel": 100_000, "memoryBytes": 196608})).unwrap()
}
fn load(host: &mut Host, name: &str, wat: &str) {
    let bytes = wat::parse_str(wat).unwrap();
    host.run(&json!({"name": name, "op": "load"}), &bytes)
        .unwrap();
}
fn get(host: &mut Host, query: Json) -> Json {
    let Reply::Json(v) = host.run(&query, &[]).unwrap() else {
        panic!("expected data")
    };
    v
}
fn call(host: &mut Host, name: &str, export: &str, args: Json) -> Json {
    get(
        host,
        json!({"op":"call", "name":name, "export":export, "arguments":args}),
    )
}

#[test]
fn isolated_instances_keep_state_and_bound_memory_and_fuel() {
    let mut h = host();
    load(
        &mut h,
        "counter",
        r#"(module
      (memory 1)
      (memory (export "data") 1 5)
      (global $count (mut i64) (i64.const 9007199254740992))
      (func (export "next") (result i64 i32)
        global.get $count i64.const 1 i64.add global.set $count
        global.get $count i32.const 3 i32.load8_u 1)
      (func (export "spin") (loop $loop br $loop)))"#,
    );
    let query = json!({"op":"write","name":"counter","memory":"data","offset":3});
    h.run(&query, &[255, 0, 4]).unwrap();
    assert_eq!(
        call(&mut h, "counter", "next", json!([])),
        json!([9007199254740993i64, 255])
    );
    let Reply::Bytes(b) = h
        .run(
            &json!({"op":"read","name":"counter","memory":"data","offset":3,"length":3}),
            &[],
        )
        .unwrap()
    else {
        panic!("expected bytes")
    };
    assert_eq!(b, [255, 0, 4]);
    assert!(
        h.run(
            &json!({"op":"read","name":"counter","memory":"data","offset":65535,"length":2}),
            &[]
        )
        .is_err()
    );
    assert!(
        h.run(
            &json!({"op":"read","name":"counter","memory":"memory","length":1}),
            &[]
        )
        .is_err()
    );
    let grow = json!({"op":"grow", "name":"counter", "memory":"data","pages":1});
    assert_eq!(get(&mut h, grow.clone()), json!(1));
    assert!(h.run(&grow, &[]).is_err());
    let err = h
        .run(
            &json!({"op":"call", "name":"counter","export":"spin","arguments":[]}),
            &[],
        )
        .err()
        .unwrap();
    assert!(format!("{err:#}").contains("fuel"), "{err:#}");
    assert_eq!(
        call(&mut h, "counter", "next", json!([])),
        json!([9007199254740994i64, 255])
    );
}

#[test]
fn link_only_explicit_modules_and_preserve_full_width() {
    let mut h = host();
    load(
        &mut h,
        "base",
        r#"(module (func (export "id") (param i64) (result i64) local.get 0))"#,
    );
    let input = wat::parse_str(
        r#"(module
      (import "base" "id" (func $id (param i64) (result i64)))
      (func (export "pass") (param i64) (result i64) local.get 0 call $id))"#,
    )
    .unwrap();
    assert!(h.run(&json!({"op":"load","name":"dep"}), &input).is_err());
    let query = json!({"op":"load","name":"dep","modules":["base"]});
    h.run(&query, &input).unwrap();
    assert!(h.run(&query, &input).is_err());
    assert_eq!(
        call(&mut h, "dep", "pass", json!([i64::MIN])),
        json!([i64::MIN])
    );
    let wasi = wat::parse_str(
        r#"(module (import "wasi_snapshot_preview1" "proc_exit" (func (param i32))))"#,
    )
    .unwrap();
    assert!(h.run(&json!({"op":"load","name":"wasi"}), &wasi).is_err());
}

const IDENTITY: &str = include_str!("../tests/echo.wat");

#[test]
fn component_values_interfaces_wave_and_wit() {
    let mut h = host();
    let bytes = wat::parse_str(IDENTITY).unwrap();
    let Reply::Json(wit) = h.run(&json!({"op":"wit"}), &bytes).unwrap() else {
        panic!("expected WIT")
    };
    assert!(wit.as_str().unwrap().contains("echo: func"));
    load(&mut h, "echo", IDENTITY);
    for text in ["", "hi", "текст\0🪐", "again"] {
        assert_eq!(call(&mut h, "echo", "echo", json!([text])), json!([text]));
    }
    let wave = json!({"op":"wave","name":"echo","export":"echo","arguments":["\"Teyra\""]});
    assert_eq!(get(&mut h, wave), json!(["\"Teyra\""]));
    let mut query = json!({"op":"call","name":"echo","interface":"numbers","export":"id","arguments":[u64::MAX]});
    assert_eq!(get(&mut h, query.clone()), json!([u64::MAX]));
    query["arguments"] = json!([-1]);
    assert!(h.run(&query, &[]).is_err());
}

unsafe extern "C" fn plus_one(input: *const u8, len: u64, output: *mut u8, cap: u64) -> i32 {
    let parsed: Json =
        serde_json::from_slice(unsafe { slice::from_raw_parts(input, len as usize) }).unwrap();
    if parsed["name"] != "inc" || parsed["arguments"] != json!([41]) || cap < 4 {
        return 0;
    }
    unsafe {
        ptr::copy_nonoverlapping(b"[42]".as_ptr(), output, 4);
    }
    4
}

#[test]
fn callback_grants_core_and_component_imports_for_one_request_only() {
    let mut h = host();
    for (name, namespace, wat) in [
        (
            "core",
            "math",
            r#"(module (import "math" "inc" (func $i (param i32) (result i32))) (export "inc" (func $i)))"#,
        ),
        (
            "component",
            "",
            r#"(component
            (import "inc" (func $i (param "n" s32) (result s32)))
            (core func $c (canon lower (func $i)))
            (core module $m
              (import "h" "f" (func $f (param i32) (result i32)))
              (func (export "go") (param i32) (result i32) local.get 0 call $f))
            (core instance $x (instantiate $m (with "h" (instance (export "f" (func $c))))))
            (func (export "inc") (param "n" s32) (result s32) (canon lift (core func $x "go"))))"#,
        ),
    ] {
        let bytes = wat::parse_str(wat).unwrap();
        assert!(h.run(&json!({"op":"load","name":name}), &bytes).is_err());
        let query =
            json!({"op":"load","name":name,"imports":[{"interface":namespace,"name":"inc"}]});
        h.run(&query, &bytes).unwrap();
        h.store.data_mut().callback = Some(plus_one);
        assert_eq!(call(&mut h, name, "inc", json!([41])), json!([42]));
        h.store.data_mut().callback = None;
        assert!(
            h.run(
                &json!({"op":"call","name":name,"export":"inc","arguments":[41]}),
                &[]
            )
            .is_err()
        );
    }
}

const RESOURCE: &str = r#"(component
 (type $raw-ticket (resource (rep i32)))
 (export $ticket "ticket" (type $raw-ticket))
 (core func $new (canon resource.new $ticket))
 (core func $drop (canon resource.drop $ticket))
 (core module $m
    (import "host" "new" (func $new (param i32) (result i32)))
    (import "host" "drop" (func $drop (param i32)))
    (func (export "issue") (param i32) (result i32) local.get 0 call $new)
    (func (export "read") (param i32) (result i32) local.get 0)
    (func (export "take") (param i32) local.get 0 call $drop))
 (core instance $m (instantiate $m (with "host" (instance (export "new" (func $new)) (export "drop" (func $drop))))))
 (func (export "issue") (param "n" u32) (result (own $ticket)) (canon lift (core func $m "issue")))
 (func (export "read") (param "key" (borrow $ticket)) (result u32) (canon lift (core func $m "read")))
 (func (export "take") (param "key" (own $ticket)) (canon lift (core func $m "take"))))"#;

#[test]
fn component_resources_obey_instance_identity_move_borrow_and_drop() {
    let mut h = host();
    load(&mut h, "a", RESOURCE);
    load(&mut h, "b", RESOURCE);
    let ticket = call(&mut h, "a", "issue", json!([42]));
    assert_eq!(ticket[0]["kind"], "resource");
    let read = json!({"op":"call","name":"a","export":"read","arguments":ticket});
    assert_eq!(get(&mut h, read.clone()), json!([42]));
    assert_eq!(get(&mut h, read.clone()), json!([42]));
    let mut wrong = read.clone();
    wrong["name"] = json!("b");
    assert!(h.run(&wrong, &[]).is_err());
    assert_eq!(call(&mut h, "a", "take", ticket), json!([]));
    assert!(h.run(&read, &[]).is_err());
    let next = call(&mut h, "a", "issue", json!([9]));
    let release = json!({"op":"drop","handle":next[0]});
    get(&mut h, release.clone());
    assert!(h.run(&release, &[]).is_err());
}

#[test]
fn nested_canonical_values_roundtrip_and_require_valid_shapes() {
    let mut h = host();
    load(
        &mut h,
        "types",
        r#"(component
      (type $raw-record (record (field "key" u32) (field "flag" bool)))
      (export $record "pair" (type $raw-record))
      (type $raw-choice (variant (case "left" u32) (case "right" string)))
      (export $choice "choice" (type $raw-choice))
      (type $raw-color (enum "red" "blue"))
      (export $color "color" (type $raw-color))
      (type $raw-rights (flags "read" "write"))
      (export $rights "rights" (type $raw-rights))
      (core module $m
        (memory (export "memory") 1)
        (global $p (mut i32) (i32.const 64))
        (func (export "alloc") (param i32 i32 i32 i32) (result i32)
          global.get $p global.get $p i32.const 64 i32.add global.set $p)
        (func (export "ok") (param i32 i32 i32 i32 i32 i32 i32 i32 i32 i32 i32 i32 i32 i32 i32 i32)))
      (core instance $c (instantiate $m))
      (func (export "ok") (param "tuple" (tuple char s8)) (param "record" $record)
        (param "items" (list u16)) (param "choice" $choice) (param "rights" $rights) (param "color" $color)
        (param "nested" (option (option u8))) (param "response" (result u32 (error s32)))
        (canon lift (core func $c "ok") (memory (core memory $c "memory")) (realloc (core func $c "alloc")))))"#,
    );
    let instance = h.components["types"];
    let ty = instance.get_func(&mut h.store, "ok").unwrap().ty(&h.store);
    let values = json!([["🪐",-3],{"flag":true,"key":7},[0,65535],{"right":"str"},["read","write"],"red",{"some":null},{"err":-5}]);
    assert_eq!(call(&mut h, "types", "ok", values.clone()), json!([]));
    let invalid = json!([["ab",9],{"wrong":false,"key":0},[65536],{"other":null},["read","read"],"green",{"some":42},{"unknown":2}]);
    for (i, (_, ty)) in ty.params().enumerate() {
        let v = h
            .handles
            .lower(&ty, &values[i], &mut Default::default(), 0)
            .unwrap();
        assert_eq!(
            h.handles.lift(&v, &mut 0, 0, Some(ty.clone())).unwrap(),
            values[i]
        );
        assert!(
            h.handles
                .lower(&ty, &invalid[i], &mut Default::default(), 0)
                .is_err()
        );
    }
}

#[test]
fn wrap_validate_resolve_and_reject_incompatible_world() {
    let mut h = host();
    let query = json!({"op":"wrap", "source":"package sample:math; world math { export inc: func(n: s32) -> s32; }"});
    let core = wat::parse_str(
        r#"(module (func (export "inc") (param i32) (result i32)
         local.get 0 i32.const 1 i32.add))"#,
    )
    .unwrap();
    let Reply::Bytes(component) = h.run(&query, &core).unwrap() else {
        panic!("expected a binary")
    };
    let mut verify = query;
    verify["op"] = json!("targets");
    h.run(&verify, &component).unwrap();
    verify["source"] =
        json!("package sample:wrong; world math { export inc: func(n: string) -> string; }");
    assert!(h.run(&verify, &component).is_err());
    h.run(&json!({"op":"load","name":"calc"}), &component)
        .unwrap();
    assert_eq!(call(&mut h, "calc", "inc", json!([41])), json!([42]));
    let graph = get(
        &mut h,
        json!({
            "op":"resolve",
            "source":"package sample:app; world use-api { import sample:math/api; }",
            "dependencies":["package sample:math; interface api { inc: func(n: s32) -> s32; }"]
        }),
    );
    assert_eq!(graph["package"], "sample:app");
    assert_eq!(graph["graph"]["packages"].as_array().unwrap().len(), 2);
}

#[test]
fn compose_in_memory_and_reject_ambiguous_or_disconnected_graphs() {
    let mut h = host();
    let socket = wat::parse_str(include_str!("../tests/consumer.wat")).unwrap();
    let plug = wat::parse_str(include_str!("../tests/provider.wat")).unwrap();
    let bytes = [&socket[..], &plug].concat();
    let mut req = json!({"op":"compose", "parts":[{"name":"","size":socket.len()}, {"name":"plug","size":plug.len()}], "connections":[]});
    let Reply::Bytes(result) = h.run(&req, &bytes).unwrap() else {
        panic!()
    };
    h.run(&json!({"op":"load", "name":"joined"}), &result)
        .unwrap();
    assert_eq!(call(&mut h, "joined", "answer", json!([20])), json!([42]));
    assert!(h.run(&req, &bytes[..bytes.len() - 1]).is_err());
    let edge = json!({"from":"plug","export":"twice","to":"","import":"twice"});
    req["connections"] = json!([edge]);
    assert!(h.run(&req, &bytes).is_ok());
    req["connections"] = json!([edge, edge]);
    assert!(h.run(&req, &bytes).is_err());
    req["parts"]
        .as_array_mut()
        .unwrap()
        .push(json!({"name":"more","size":plug.len()}));
    let bytes = [bytes, plug].concat();
    req["connections"] = json!([edge]);
    assert!(h.run(&req, &bytes).is_err());
    req["connections"] = json!([]);
    assert!(h.run(&req, &bytes).is_err());
    req["parts"][2]["name"] = json!("plug");
    assert!(h.run(&req, &bytes).is_err());
    req["op"] = json!("link");
    assert!(h.run(&req, &bytes).is_err());
}

#[test]
fn async_callback_future_and_stream_are_driven_by_the_owner() {
    let mut h = host();
    load(&mut h, "clock", include_str!("../tests/async.wat"));
    assert_eq!(call(&mut h, "clock", "twice", json!([21])), json!([42]));
    assert!(
        h.run(
            &json!({"op":"wave","name":"clock","export":"number","arguments":[]}),
            &[]
        )
        .is_err()
    );
    let future = call(&mut h, "clock", "number", json!([]))[0].clone();
    let stream = call(&mut h, "clock", "bytes", json!([]))[0].clone();
    assert_eq!(future["kind"], "future");
    assert_eq!(stream["kind"], "stream");
    let fp = json!({"op":"poll","handle":future});
    let sp = json!({"op":"poll","handle":stream,"limit":4});
    assert_eq!(get(&mut h, fp.clone()), json!({"values":[],"done":false}));
    assert_eq!(get(&mut h, sp.clone()), json!({"values":[],"done":false}));
    call(&mut h, "clock", "resolve", json!([4294967295u32]));
    assert_eq!(
        get(&mut h, fp.clone()),
        json!({"values":[4294967295u32],"done":true})
    );
    assert!(h.run(&fp, &[]).is_err());
    call(&mut h, "clock", "finish", json!([]));
    call(&mut h, "clock", "emit", json!([]));
    let first = get(&mut h, json!({"op":"poll","handle":stream,"limit":2}));
    assert_eq!(first, json!({"values":[0,1],"done":false}));
    call(&mut h, "clock", "end", json!([]));
    assert_eq!(
        get(&mut h, sp.clone()),
        json!({"values":[128,255],"done":true})
    );
    assert!(h.run(&sp, &[]).is_err());
    assert_eq!(
        h.handles.queued.load(std::sync::atomic::Ordering::Relaxed),
        0
    );
    assert!(h.handles.readers.is_empty() && h.handles.live.is_empty());
}

#[test]
fn polling_validates_before_consuming_and_bounds_pending_state() {
    let mut h = host();
    load(&mut h, "clock", include_str!("../tests/async.wat"));
    load(&mut h, "tickets", RESOURCE);
    let ticket = call(&mut h, "tickets", "issue", json!([7]))[0].clone();
    assert!(h.run(&json!({"op":"poll","handle":ticket}), &[]).is_err());
    assert_eq!(call(&mut h, "tickets", "read", json!([ticket])), json!([7]));
    get(&mut h, json!({"op":"drop","handle":ticket}));
    let stream = call(&mut h, "clock", "bytes", json!([]))[0].clone();
    let mut other = host();
    assert!(
        other
            .run(&json!({"op":"poll","handle":stream}), &[])
            .is_err()
    );
    for limit in [0, 65537] {
        assert!(
            h.run(&json!({"op":"poll","handle":stream,"limit":limit}), &[])
                .is_err()
        );
    }
    let poll = json!({"op":"poll","handle":stream,"limit":4});
    assert_eq!(get(&mut h, poll.clone()), json!({"done":false,"values":[]}));
    call(&mut h, "clock", "emit", json!([]));
    let close = json!({"op":"drop","handle":stream});
    get(&mut h, close.clone());
    assert!(h.run(&close, &[]).is_err());
    assert!(h.run(&poll, &[]).is_err());
    call(&mut h, "clock", "end", json!([]));
    assert!(h.handles.readers.is_empty());
    assert_eq!(
        h.handles.queued.load(std::sync::atomic::Ordering::Relaxed),
        0
    );
}

#[test]
fn bindings_reject_source_injection_and_unknown_worlds() {
    use wit_parser::{Resolve, WorldItem};
    let mut r = Resolve::default();
    let package = r
        .push_str(
            "example.wit",
            r#"
        package test:demo;
        // This comment must not be copied into Teyra code.
        world app { export foo: func(%true: bool, true-value: bool); }
    "#,
        )
        .unwrap();
    let id = r.select_world(&[package], None).unwrap();
    let code = crate::bindings::generate(&r, id).unwrap();
    assert!(!code.contains("This comment"));
    assert!(code.contains("trueValue: bool, trueValue2: bool"));
    // Model a non-WIT name encountered through an alternate binary decoder.
    let WorldItem::Function(f) = r.worlds[id].exports.values_mut().next().unwrap() else {
        panic!()
    };
    f.name = "x\");panic(\"unexpected".to_string();
    assert!(crate::bindings::generate(&r, id).is_err());
    let mut h = host();
    let query = json!({"op":"bindings","source":"package demo:app; world a {} world b {}"});
    assert!(h.run(&query, &[]).is_err());
    let component = wat::parse_str(include_str!("../tests/tickets.wat")).unwrap();
    let Reply::Bytes(bytes) = h.run(&json!({"op":"binary-bindings"}), &component).unwrap() else {
        panic!()
    };
    let source = std::str::from_utf8(&bytes).unwrap();
    assert!(source.contains("apiRead(self: &Self, key: &Ticket)"));
    assert!(source.contains("apiTake(self: &Self, key: Ticket)"));
    assert!(
        h.run(&json!({"op":"binary-bindings","world":"bogus"}), &component)
            .is_err()
    );
}

#[test]
fn bindings_bound_expansion_before_printing_types() {
    let mut r = wit_parser::Resolve::default();
    let mut source = "package test:max; interface a { type leaf = u8;".to_string();
    let mut prev = String::from("leaf");
    for i in 0..16 {
        source.push_str(&format!("type pair{i} = result<{prev}, {prev}>;"));
        prev = format!("pair{i}");
    }
    source.push_str("} world test { export a; }");
    let package = r.push_str("nested.wit", &source).unwrap();
    let id = r.select_world(&[package], None).unwrap();
    assert!(crate::bindings::generate(&r, id).is_err());
}
