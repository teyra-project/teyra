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
            .handles()
            .lower(&ty, &values[i], &mut Default::default(), 0)
            .unwrap();
        assert_eq!(
            h.handles_mut()
                .lift(&v, &mut 0, 0, Some(ty.clone()))
                .unwrap(),
            values[i]
        );
        assert!(
            h.handles()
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
        h.handles()
            .queued
            .load(std::sync::atomic::Ordering::Relaxed),
        0
    );
    assert!(h.handles().readers.is_empty() && h.handles().live.is_empty());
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
    assert!(h.handles().readers.is_empty());
    assert_eq!(
        h.handles()
            .queued
            .load(std::sync::atomic::Ordering::Relaxed),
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

#[test]
fn dynamic_packet_reader_canonical_abi() {
    for is_stream in [true, false] {
        let mut h = Host::new(&json!({})).unwrap();
        load(&mut h, "packets", include_str!("../tests/packets.wat"));
        let (kind, method, write, finish) = if is_stream {
            ("stream", "packets", "send", "end")
        } else {
            ("future", "next", "resolve", "finish")
        };
        let tokens = get(
            &mut h,
            json!({"op":"call","name":"packets","interface":"events","export":method,"arguments":[]}),
        );
        let source = include_str!("read-channel.wat.in")
            .replace("@KIND@",kind)
            .replace("@DEFS@",r#"(type $r (record (field "id" u32) (field "name" string))) (export $t "shape" (type $r))"#)
            .replace("@ITEM@","$t")
            .replace("@COUNT-TYPE@",if is_stream {"i32"}else{""})
            .replace("@COUNT@",if is_stream {"i32.const 1"}else{""});
        load(&mut h, "reader", &source);
        call(&mut h, "reader", "start", tokens);
        assert_eq!(
            call(&mut h, "reader", "advance", json!([])),
            json!([u32::MAX])
        );
        let reply = call(
            &mut h,
            "packets",
            write,
            if is_stream { json!([16]) } else { json!([]) },
        );
        let status = call(&mut h, "reader", "advance", json!([]));
        let complete = if is_stream { json!([16]) } else { json!([0]) };
        assert_eq!(reply, complete);
        assert_eq!(status, complete);
        assert_eq!(
            call(&mut h, "reader", "item", json!([])),
            json!([[0,0,{"id":42,"name":"hello 🪐"}]])
        );
        call(&mut h, "packets", finish, json!([]));
        if is_stream {
            assert_eq!(call(&mut h, "reader", "advance", json!([])), json!([1]));
        }
        call(&mut h, "reader", "stop", json!([]));
    }
}

#[test]
fn structured_readers_poll_without_waiting_and_reuse_adapters() {
    let mut h = Host::new(&json!({"memoryBytes":5*65536})).unwrap();
    load(&mut h, "packets", include_str!("../tests/packets.wat"));
    let expected = json!({"id":42,"name":"hello 🪐"});
    let empty = json!({"values":[],"done":false});
    for i in 0..36 {
        let stream = i % 2 == 0;
        let name = if stream { "packets" } else { "next" };
        let token = get(
            &mut h,
            json!({"op":"call","name":"packets","interface":"events","export":name,"arguments":[]}),
        )[0]
        .clone();
        let poll = json!({"op":"poll","handle":token,"limit":2});
        let drop = json!({"op":"drop","handle":token});
        let send = json!({"op":"call","name":"packets","export":if stream{"send"}else{"resolve"},"arguments":if stream {json!([16])}else{json!([])}});
        // Writes can be initiated before the host subscribes.
        if i % 6 < 2 {
            get(&mut h, send.clone());
        } else {
            assert_eq!(get(&mut h, poll.clone()), empty);
            assert_eq!(get(&mut h, poll.clone()), empty);
            if i % 6 < 4 {
                get(&mut h, send);
            }
        }
        let finish = if stream { "end" } else { "finish" };
        if i % 6 >= 4 {
            get(&mut h, drop.clone());
            if !stream {
                call(&mut h, "packets", "resolve", json!([]));
            }
            call(&mut h, "packets", finish, json!([]));
        } else {
            assert_eq!(
                get(&mut h, poll.clone()),
                json!({"values":[expected],"done":!stream})
            );
            if i % 6 < 2 {
                let ack = if stream { "ack-stream" } else { "ack-future" };
                assert_eq!(
                    call(&mut h, "packets", ack, json!([])),
                    if stream { json!([16]) } else { json!([0]) }
                );
            }
            if stream {
                assert_eq!(get(&mut h, poll.clone()), empty);
                call(&mut h, "packets", "send", json!([28]));
                assert_eq!(
                    get(&mut h, poll.clone()),
                    json!({"values":[{"id":17,"name":"hello"}],"done":false})
                );
            }
            call(&mut h, "packets", finish, json!([]));
            if stream {
                assert_eq!(get(&mut h, poll.clone()), json!({"values":[],"done":true}));
            }
        }
        assert!(h.run(&poll, &[]).is_err());
        assert!(h.run(&drop, &[]).is_err());
        assert_eq!(h.handles().count(), 0);
    }
}

#[test]
fn structured_reader_preserves_the_resource_destructor() {
    let mut h = Host::new(&json!({})).unwrap();
    load(&mut h, "sender", include_str!("../tests/resource-pipe.wat"));
    for i in 1..=3 {
        let chan = call(&mut h, "sender", "tickets", json!([]))[0].clone();
        let poll = json!({"op":"poll","handle":chan});
        assert_eq!(get(&mut h, poll.clone()), json!({"values":[],"done":false}));
        assert_eq!(call(&mut h, "sender", "send", json!([])), json!([16]));
        if i != 2 {
            let value = get(&mut h, poll)["values"][0].clone();
            assert_eq!(value["kind"], "resource");
            assert_eq!(call(&mut h, "sender", "read", json!([value])), json!([42]));
            get(&mut h, json!({"op":"drop","handle":value}));
        }
        get(&mut h, json!({"op":"drop","handle":chan}));
        call(&mut h, "sender", "end", json!([]));
        assert_eq!(call(&mut h, "sender", "count", json!([])), json!([i]));
    }
}

#[test]
fn nested_future_releases_owned_payload_after_completion_or_cancel() {
    let mut h = Host::new(&json!({})).unwrap();
    let source = include_str!("../tests/resource-pipe.wat")
        .replace("(stream (own $ticket))", "(future (tuple (own $ticket)))")
        .replace("canon stream.", "canon future.")
        .replace("(param i32 i32 i32)", "(param i32 i32)")
        .replace("i32.const 1 call $write", "call $write")
        .replacen("(component", "(component $user", 1);
    let nested = format!(
        "(component {source} (instance $i (instantiate $user)) (export \"app\" (instance $i)))"
    );
    load(&mut h, "future", &nested);
    let operation = |name: &str| json!({"op":"call","name":"future","interface":"app","export":name,"arguments":[]});
    for i in 1..=4 {
        let token = get(&mut h, operation("tickets"))[0].clone();
        let poll = json!({"op":"poll","handle":token});
        let cancel = json!({"op":"drop","handle":token});
        assert_eq!(get(&mut h, poll.clone()), json!({"done":false,"values":[]}));
        assert_eq!(get(&mut h, operation("send")), json!([0]));
        if i % 2 == 0 {
            get(&mut h, cancel.clone());
        } else {
            let result = get(&mut h, poll.clone());
            assert_eq!(result["done"], true);
            let ticket = &result["values"][0][0];
            assert_eq!(ticket["kind"], "resource");
            get(&mut h, json!({"op":"drop","handle":ticket}));
        }
        get(&mut h, operation("end"));
        assert!(h.run(&poll, &[]).is_err());
        assert!(h.run(&cancel, &[]).is_err());
        assert_eq!(get(&mut h, operation("count")), json!([i]));
        assert_eq!(h.handles().count(), 0);
    }
}

#[test]
fn tasks_wait_for_a_later_call_without_blocking_the_application() {
    let mut h = Host::new(&json!({})).unwrap();
    load(&mut h, "sender", include_str!("../tests/async.wat"));
    load(
        &mut h,
        "consumer",
        include_str!("../tests/wait-for-number.wat"),
    );
    for i in 0..48 {
        let input = call(&mut h, "sender", "number", json!([]))[0].clone();
        let start = json!({"op":"start","name":"consumer","export":"double","arguments":[input]});
        let ticket = get(&mut h, start.clone())[0].clone();
        assert!(h.run(&start, &[]).is_err());
        let poll = json!({"op":"poll","handle":ticket});
        let drop = json!({"op":"drop","handle":ticket});
        assert_eq!(get(&mut h, poll.clone()), json!({"values":[],"done":false}));
        assert!(h.run(&drop, &[]).is_err());
        assert_eq!(get(&mut h, poll.clone()), json!({"values":[],"done":false}));
        call(&mut h, "sender", "resolve", json!([i]));
        if i % 2 == 0 {
            get(&mut h, drop.clone());
        } else {
            assert_eq!(
                get(&mut h, poll.clone()),
                json!({"values":[2*i],"done":true})
            );
        }
        call(&mut h, "sender", "finish", json!([]));
        assert!(h.run(&poll, &[]).is_err());
        assert!(h.run(&drop, &[]).is_err());
        assert_eq!(h.handles().count(), 0);
    }
}

#[test]
fn tasks_pin_borrowed_handles_and_bound_the_number_of_jobs() {
    let mut h = Host::new(&json!({})).unwrap();
    load(&mut h, "server", include_str!("../tests/tickets.wat"));
    let api = |op: &str, name: &str, value: &Json| json!({"name":"server","op":op,"interface":"api","export":name,"arguments":[value]});
    let ticket = get(&mut h, api("call", "issue", &json!(42)))[0].clone();
    let borrowed = api("start", "read", &ticket);
    let take = api("call", "take", &ticket);
    let release = json!({"op":"drop","handle":ticket});
    let tasks: Vec<_> = (0..32)
        .map(|_| get(&mut h, borrowed.clone())[0].clone())
        .collect();
    assert!(h.run(&borrowed, &[]).is_err());
    assert!(h.run(&api("start", "take", &ticket), &[]).is_err());
    for (n, t) in tasks.into_iter().enumerate() {
        assert!(h.run(&take, &[]).is_err());
        assert!(h.run(&release, &[]).is_err());
        let poll = json!({"op":"poll","handle":t});
        let mut result = get(&mut h, poll.clone());
        for _ in 0..32 {
            if result["done"] == true {
                break;
            }
            assert_eq!(result, json!({"done":false,"values":[]}));
            assert!(h.run(&release, &[]).is_err());
            result = get(&mut h, poll.clone());
        }
        assert_eq!(result, json!({"done":true,"values":[42]}), "job {n}");
    }
    assert_eq!(get(&mut h, take), json!([]));
    assert!(h.run(&release, &[]).is_err());
    assert_eq!(h.handles().count(), 0);
}

#[test]
fn a_blocked_sync_call_cannot_park_the_caller_or_resume_later() {
    let mut h = Host::new(&json!({})).unwrap();
    for name in ["a", "b"] {
        load(&mut h, name, include_str!("../tests/async.wat"));
    }
    for name in ["x", "y"] {
        load(&mut h, name, include_str!("../tests/wait-for-number.wat"));
    }
    let a = call(&mut h, "a", "number", json!([]));
    let b = call(&mut h, "b", "number", json!([]));
    let ticket = get(
        &mut h,
        json!({"op":"start","name":"x","export":"double","arguments":a}),
    )[0]
    .clone();
    let request = json!({"op":"poll","handle":ticket});
    assert_eq!(get(&mut h, request.clone())["done"], false);
    let stuck = json!({"op":"call","name":"y","export":"double","arguments":b});
    let failure = h
        .run(&stuck, &[])
        .err()
        .expect("blocked calls must not report success");
    assert!(failure.to_string().contains("startCall"), "{failure:#}");
    assert!(h.run(&request, &[]).is_err());
}

#[test]
fn live_links_use_the_same_instance_and_resolve_only_explicit_dependencies() {
    let mut h = Host::new(&json!({})).unwrap();
    let source=include_str!("../tests/provider.wat").replace(
        "(func (export \"double\")", "(global $calls (mut i32) i32.const 0) (func (export \"double\")"
    ).replace("local.get 0 i32.const 2 i32.mul", "global.get $calls i32.const 1 i32.add global.set $calls local.get 0 global.get $calls i32.add");
    load(&mut h, "counter", &source);
    load(&mut h, "other", &source);
    load(&mut h, "wrong", &source.replace("u32", "s32"));
    assert_eq!(call(&mut h, "counter", "twice", json!([39])), json!([40]));
    let consumer = wat::parse_str(include_str!("../tests/consumer.wat")).unwrap();
    let client = |names: Json| json!({"op":"load","name":"client","modules":names});
    for names in [
        json!([]),
        json!(["missing"]),
        json!(["wrong"]),
        json!(["counter", "other"]),
        json!(["counter", "counter"]),
    ] {
        assert!(h.run(&client(names), &consumer).is_err());
    }
    h.run(&client(json!(["counter"])), &consumer).unwrap();
    assert_eq!(call(&mut h, "client", "answer", json!([38])), json!([42]));
    assert_eq!(call(&mut h, "counter", "twice", json!([39])), json!([42]));
    assert_eq!(call(&mut h, "other", "twice", json!([40])), json!([41]));
}

#[test]
fn live_async_call_runs_without_reentry() {
    let mut h = Host::new(&json!({})).unwrap();
    load(&mut h, "math", include_str!("../tests/async.wat"));
    let bytes = wat::parse_str(include_str!("../tests/async-client.wat")).unwrap();
    h.run(
        &json!({"op":"load","name":"client","modules":["math"]}),
        &bytes,
    )
    .unwrap();
    assert_eq!(call(&mut h, "client", "answer", json!([20])), json!([42]));
    assert_eq!(call(&mut h, "math", "twice", json!([22])), json!([44]));
    let number = call(&mut h, "math", "number", json!([]));
    get(&mut h, json!({"op":"drop","handle":number[0]}));
}

#[test]
fn live_interface_selection_and_mode_changes_preserve_providers() {
    let math = include_str!("../tests/provider.wat");
    let interface = include_str!("../tests/consumer.wat").replace(
        "(import \"twice\" (func $double (param \"n\" u32) (result u32)))",
        r#"(import "math" (instance $math (export "twice" (func (param "n" u32) (result u32)))))
           (alias export $math "twice" (func $double))"#,
    );
    let client = wat::parse_str(&interface).unwrap();
    let asynchronous = wat::parse_str(include_str!("../tests/async-client.wat")).unwrap();
    for first_plain in [true, false] {
        let mut h = Host::new(&json!({})).unwrap();
        load(&mut h, "math", math);
        load(&mut h, "later", include_str!("../tests/async.wat"));
        let link = |provider: &str| json!({"op":"load","name":format!("client-{provider}"),"modules":[provider]});
        let (first, good, second, next) = if first_plain {
            ("math", &client, "later", &asynchronous)
        } else {
            ("later", &asynchronous, "math", &client)
        };
        h.run(&link(first), good).unwrap();
        h.run(&link(second), next).unwrap();
        assert_eq!(
            call(&mut h, &format!("client-{second}"), "answer", json!([20])),
            json!([42])
        );
        let name = format!("client-{first}");
        assert_eq!(call(&mut h, &name, "answer", json!([20])), json!([42]));
        let task = get(
            &mut h,
            json!({"op":"start","name":name,"export":"answer","arguments":[20]}),
        );
        assert_eq!(
            get(&mut h, json!({"op":"poll","handle":task[0]})),
            json!({"values":[42],"done":true})
        );
        load(
            &mut h,
            "core",
            "(module (func (export \"answer\") (result i32) i32.const 42))",
        );
        assert_eq!(call(&mut h, "core", "answer", json!([])), json!([42]));
        assert_eq!(call(&mut h, "math", "twice", json!([21])), json!([42]));
        assert_eq!(call(&mut h, "later", "twice", json!([21])), json!([42]));
    }
}

#[test]
fn named_host_grants_also_satisfy_async_imports() {
    let mut h = Host::new(&json!({})).unwrap();
    let bytes =
        wat::parse_str(include_str!("../tests/async-client.wat").replace("twice", "inc")).unwrap();
    let request = |name: &str| json!({"op":"load","name":"client","imports":[{"name":name}]});
    assert!(h.run(&request("missing"), &bytes).is_err());
    h.run(&request("inc"), &bytes).unwrap();
    h.store.data_mut().callback = Some(plus_one);
    assert_eq!(call(&mut h, "client", "answer", json!([41])), json!([44]));
}

#[test]
fn generated_guest_accepts_only_local_modules_and_wraps_verified_canonical_signatures() {
    let mut h = host();
    let source = "package test:wire; world service { export add-one: func(n: u32) -> u32; }";
    let mut query = json!({"op":"bindings","source":source,"guest":"./user"});
    let Reply::Bytes(text) = h.run(&query, &[]).unwrap() else {
        panic!("expected source")
    };
    let text = String::from_utf8(text).unwrap();
    assert!(text.contains("// export teyraGuest0=add-one\n"));
    assert!(text.contains("// export fn addOne(n: u32): u32"));
    assert!(text.contains("addOne as _impl0"));
    for invalid in [
        "other",
        "/private/app",
        ".//evil",
        "../",
        "./x\";\nimport x",
        "./x\\ignore",
    ] {
        query["guest"] = json!(invalid);
        assert!(h.run(&query, &[]).is_err());
    }
    query["guest"] = json!("./user");
    query["op"] = json!("wrap");
    let missing = wat::parse_str(
        r#"(module (func (export "add-one") (param i32) (result i32) local.get 0))"#,
    )
    .unwrap();
    assert!(h.run(&query, &missing).is_err());
    let raw = wat::parse_str(
        r#"(module
        (func (export "teyraGuest0") (param i32)(result i32) local.get 0 i32.const 1 i32.add)
        (func (export "teyraPost0") (param i32)))"#,
    )
    .unwrap();
    let Reply::Bytes(component) = h.run(&query, &raw).unwrap() else {
        panic!("expected a component")
    };
    h.run(&json!({"op":"load","name":"calc"}), &component)
        .unwrap();
    assert_eq!(call(&mut h, "calc", "add-one", json!([41])), json!([42]));
}

#[test]
fn guest_preserves_imported_borrows_and_separates_own_representation() {
    let mut h = host();
    let source = r#"package test:resources;
        interface local { resource key; value: func(k: borrow<key>) -> u32; }
        interface external { resource ticket; }
        world service {
            import external;
            use external.{ticket};
            export local;
            export run: func(input: list<option<borrow<ticket>>>);
        }"#;
    let Reply::Bytes(text) = h
        .run(
            &json!({"op":"bindings","source":source,"guest":"./service"}),
            &[],
        )
        .unwrap()
    else {
        panic!("source")
    };
    let text = String::from_utf8(text).unwrap();
    assert!(text.contains("BorrowedKey.representation"));
    assert!(!text.contains("BorrowedTicket.representation"));
    assert!(text.contains("fn _endBorrowedTicket("));
    assert!(text.contains("_endWitList(_area + 0);"));
    assert!(text.contains("fn destroyKey("));
}

#[test]
fn guest_channels_have_distinct_read_write_types_and_return_unconsumed_payloads() {
    let mut h = host();
    let source = r#"package tests:channels;
        interface io {
            resource file;
            watch: func() -> stream<file>;
            status: func() -> future;
        }
        world app {
            import io;
            export run: func(f: future<string>, s: stream<u32>) -> future<string>;
        }"#;
    let query = json!({"op":"bindings","source":source,"guest":"./handler"});
    let Reply::Bytes(text) = h.run(&query, &[]).unwrap() else {
        panic!("expected guest source");
    };
    let code = String::from_utf8(text).unwrap();
    assert!(code.contains("[export]$root#[async-lower][future-read-0]run"));
    assert!(code.contains("[export]$root#[async-lower][stream-write-1]run"));
    assert!(code.contains("tests:channels/io#[future-drop-readable-0]status"));
    assert!(code.contains("Pending(File)"));
    assert!(code.contains("Closed(File)"));
    assert!(code.contains(".takeReader(self: &mut Self)"));
    assert!(code.contains(".takeWriter(self: &mut Self)"));
    assert_eq!(code.matches("export fn WitFuture.pipe()").count(), 1);
    assert_eq!(code.matches("export fn WitStream.pipe()").count(), 1);
    for operation in [
        "waitable-set-new",
        "waitable-set-wait",
        "waitable-join",
        "waitable-set-drop",
    ] {
        assert_eq!(code.matches(&format!("=[{operation}]\n")).count(), 1);
    }
    for kind in 2..=5 {
        assert!(code.contains(&format!("_waitForChannel(handle, u32({kind}))")));
    }
    assert!(code.contains("CancelWrite(handle)"));
    assert!(code.contains("CancelRead(handle)"));
}
