use super::*;
use crate::{Host, Reply};
use std::cell::RefCell;

#[derive(Default)]
struct State {
    borrowed: Json,
    owned: Json,
    drops: Vec<u32>,
    override_result: Option<Json>,
}

thread_local! { static STATE: RefCell<State> = RefCell::default(); }

unsafe extern "C" fn respond(input: *const u8, len: u64, output: *mut u8, cap: u64) -> i32 {
    let input = unsafe { std::slice::from_raw_parts(input, len as usize) };
    let Ok(q) = serde_json::from_slice::<Json>(input) else {
        return 0;
    };
    let response = STATE.with_borrow_mut(|state| {
        let arg = &q["arguments"][0];
        match q["name"].as_str()? {
            "issue" => Some(json!([state
                .override_result
                .take()
                .unwrap_or_else(|| json!({"$new":arg}))])),
            "read" => {
                state.borrowed = arg.clone();
                Some(json!([arg["id"]]))
            }
            "take" => {
                state.owned = arg.clone();
                Some(json!([]))
            }
            "[resource-drop]ticket" => {
                state.drops.push(arg.as_u64()? as u32);
                Some(json!([]))
            }
            "send" => {
                state.owned = arg.clone();
                Some(json!([]))
            }
            "receive" => Some(json!([state.owned.take()])),
            "echo" => Some(json!([arg])),
            _ => None,
        }
    });
    let Some(out) = response.and_then(|v| serde_json::to_vec(&v).ok()) else {
        return 0;
    };
    if out.len() > cap as usize {
        return 0;
    }
    unsafe { std::ptr::copy_nonoverlapping(out.as_ptr(), output, out.len()) };
    out.len() as i32
}

fn host() -> Host {
    STATE.set(State::default());
    let mut host = Host::new(&json!({})).unwrap();
    host.store.data_mut().callback = Some(respond);
    host
}

fn load(h: &mut Host) {
    let bytes = wat::parse_str(include_str!("../../tests/ticket-client.wat")).unwrap();
    let mut grants: Vec<_> = ["issue", "read", "take"]
        .map(|n| json!({"interface":"api","name":n}))
        .into();
    assert!(
        h.run(&json!({"op":"load","name":"app","imports":grants}), &bytes)
            .is_err()
    );
    grants.push(json!({"interface":"api","name":"[resource-drop]ticket"}));
    h.run(&json!({"op":"load","name":"app","imports":grants}), &bytes)
        .unwrap();
}

fn call(h: &mut Host, name: &str, args: Json) -> Result<Json> {
    let Reply::Json(v) = h.run(
        &json!({"op":"call","name":"app","export":name,"arguments":args}),
        &[],
    )?
    else {
        unreachable!()
    };
    Ok(v)
}

#[test]
fn callbacks_move_nested_channels_in_and_out_of_the_shared_store_once() {
    let mut h = host();
    let source = r#"(component
        (type $n (future u32))
        (type $packet (tuple $n))
        (import "send" (func $send (param "value" $packet)))
        (import "receive" (func $receive (result $packet)))
        (import "echo" (func $echo async (param "value" $packet) (result $packet)))
        (core func $send (canon lower (func $send)))
        (core func $receive (canon lower (func $receive)))
        (core func $echo (canon lower (func $echo)))
        (core module $m
            (import "h" "send" (func $send (param i32)))
            (import "h" "receive" (func $receive (result i32)))
            (import "h" "echo" (func $echo (param i32) (result i32)))
            (func (export "put") (param i32) local.get 0 call $echo call $send)
            (func (export "get") (result i32) call $receive))
        (core instance $i (instantiate $m (with "h" (instance
            (export "send" (func $send)) (export "receive" (func $receive))
            (export "echo" (func $echo))))))
        (func (export "put") (param "n" $n) (canon lift (core func $i "put")))
        (func (export "get") (result $n) (canon lift (core func $i "get"))))"#;
    let provider = wat::parse_str(include_str!("../../tests/async.wat")).unwrap();
    h.run(&json!({"op":"load","name":"provider"}), &provider)
        .unwrap();
    let bytes = wat::parse_str(source).unwrap();
    let req = json!({"op":"load","name":"app","imports":[{"name":"echo"},{"name":"send"},{"name":"receive"}]});
    h.run(&req, &bytes).unwrap();
    let Reply::Json(token) = h
        .run(
            &json!({"op":"call","name":"provider","export":"number","arguments":[]}),
            &[],
        )
        .unwrap()
    else {
        panic!()
    };
    call(&mut h, "put", token.clone()).unwrap();
    assert!(call(&mut h, "put", token).is_err());
    let saved = STATE.with_borrow(|s| s.owned[0].clone());
    assert_eq!(saved["kind"], "future");
    let now = call(&mut h, "get", json!([])).unwrap();
    assert!(h.run(&json!({"op":"drop","handle":saved}), &[]).is_err());
    let poll = json!({"op":"poll","handle":now[0]});
    h.run(&poll, &[]).unwrap();
    h.run(
        &json!({"op":"call","name":"provider","export":"resolve","arguments":[42]}),
        &[],
    )
    .unwrap();
    let Reply::Json(read) = h.run(&poll, &[]).unwrap() else {
        panic!()
    };
    assert_eq!(read, json!({"done":true,"values":[42]}));
    assert_eq!(h.handles().count(), 0);
}

#[test]
fn host_owns_the_representation_and_borrows_expire_at_callback_return() {
    let mut h = host();
    load(&mut h);
    assert_eq!(call(&mut h, "run", json!([42])).unwrap(), json!([42]));
    let borrowed = STATE.with_borrow(|s| s.borrowed.clone());
    assert_eq!(borrowed["id"], 42);
    assert!(call(&mut h, "inspect", json!([borrowed])).is_err());
    assert!(h.run(&json!({"op":"drop","handle":borrowed}), &[]).is_err());
    assert_eq!(h.handles().count(), 0);
    call(&mut h, "save", json!([73])).unwrap();
    let owner = STATE.with_borrow(|s| s.owned.clone());
    assert_eq!(owner["id"], 73);
    assert_eq!(
        call(&mut h, "inspect", json!([owner])).unwrap(),
        json!([73])
    );
    h.run(&json!({"op":"drop","handle":owner}), &[]).unwrap();
    assert!(h.run(&json!({"op":"drop","handle":owner}), &[]).is_err());
    let created = call(&mut h, "make", json!([81])).unwrap();
    assert_eq!(
        call(&mut h, "inspect", created.clone()).unwrap(),
        json!([81])
    );
    call(&mut h, "consume", created.clone()).unwrap();
    assert!(call(&mut h, "consume", created).is_err());
    STATE.with_borrow_mut(|s| s.override_result = Some(s.owned.clone()));
    assert_eq!(call(&mut h, "run", json!([0])).unwrap(), json!([81]));
    assert_eq!(h.handles().count(), 0);
    STATE.with_borrow(|s| assert_eq!(s.drops, [42, 73, 81]));
    assert!(h.store.data().resources.active.is_empty());
}

#[test]
fn a_callback_cannot_forge_a_borrow_or_duplicate_a_live_resource() {
    for duplicate in [false, true] {
        let mut h = host();
        load(&mut h);
        let owner = call(&mut h, "make", json!([7])).unwrap();
        call(&mut h, "inspect", owner.clone()).unwrap();
        if !duplicate {
            STATE.with_borrow_mut(|s| s.override_result = Some(s.borrowed.clone()));
        }
        let reason = call(&mut h, "make", json!([7])).unwrap_err();
        let expected = if duplicate {
            "duplicate host resource id"
        } else {
            "expired component handle"
        };
        assert!(format!("{reason:#}").contains(expected), "{reason:#}");
        assert_eq!(h.handles().count(), 1);
        h.run(&json!({"op":"drop","handle":owner[0]}), &[]).unwrap();
        STATE.with_borrow(|s| assert_eq!(s.drops, [7]));
    }
}
