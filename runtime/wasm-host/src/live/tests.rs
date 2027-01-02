use crate::{Host, Reply};
use serde_json::{Value, json};

const SYNC_PROVIDER: &str = include_str!("../../tests/provider.wat");
const ASYNC_PROVIDER: &str = include_str!("../../tests/async.wat");
const SYNC_CLIENT: &str = include_str!("../../tests/consumer.wat");
const ASYNC_CLIENT: &str = include_str!("../../tests/async-client.wat");

fn load(host: &mut Host, name: &str, source: &str, modules: &[&str]) -> wasmtime::Result<()> {
    let request = json!({"op":"load","name":name,"modules":modules});
    host.run(&request, &wat::parse_str(source).unwrap())
        .map(drop)
}

fn request(host: &mut Host, query: Value) -> Value {
    let Reply::Json(reply) = host.run(&query, &[]).unwrap() else {
        panic!("expected JSON")
    };
    reply
}

#[test]
fn async_and_sync_exports_share_a_stateful_provider_and_a_suspending_import() {
    let mut h = Host::new(&json!({})).unwrap();
    let stateful = SYNC_PROVIDER.replace("(func (export \"double\")",
        "(global $calls (mut i32) i32.const 0) (func (export \"double\")")
        .replace("local.get 0 i32.const 2 i32.mul",
          "global.get $calls i32.const 1 i32.add global.set $calls local.get 0 global.get $calls i32.add");
    load(&mut h, "sync", &stateful, &[]).unwrap();
    let counter = json!({"op":"call","name":"sync","export":"twice","arguments":[0]});
    assert_eq!(request(&mut h, counter.clone()), json!([1]));
    load(
        &mut h,
        "async",
        &ASYNC_PROVIDER.replace("\"twice\"", "\"later\""),
        &[],
    )
    .unwrap();
    let client = include_str!("../../tests/mixed-client.wat");
    load(&mut h, "mixed", client, &["sync", "async"]).unwrap();
    assert_eq!(
        request(
            &mut h,
            json!({"op":"call","name":"mixed","export":"both","arguments":[18]})
        ),
        json!([42])
    );
    assert_eq!(
        request(
            &mut h,
            json!({"op":"call","name":"mixed","export":"one","arguments":[39]})
        ),
        json!([42])
    );
    assert_eq!(request(&mut h, counter), json!([4]));
    // A callback-lifted export can also call a synchronous live import.
    let cb = ASYNC_CLIENT
        .replace("(import \"twice\"", "(import \"later\"")
        .replace("(type $task (func", "(import \"twice\" (func $now (param \"n\" u32) (result u32))) (core func $now (canon lower (func $now))) (type $task (func")
        .replace("(import \"env\" \"mem\"", "(import \"env\" \"now\" (func $now (param i32) (result i32))) (import \"env\" \"mem\"")
        .replace("(export \"mem\" (memory $m))", "(export \"now\" (func $now)) (export \"mem\" (memory $m))")
        .replace("i32.load i32.const 2 i32.add", "i32.load call $now");
    load(&mut h, "callback", &cb, &["sync", "async"]).unwrap();
    assert_eq!(
        request(
            &mut h,
            json!({"op":"call","name":"callback","export":"answer","arguments":[20]})
        ),
        json!([45])
    );
}

#[test]
fn live_resource_import_uses_the_original_owner_and_destructor() {
    let source = include_str!("../../tests/tickets.wat").replace(
        "(type $ticket (resource (rep i32)))",
        r#"(core module $audit
            (global $total (mut i32) i32.const 0)
            (func (export "drop") (param i32) global.get $total local.get 0 i32.add global.set $total)
            (func (export "total") (result i32) global.get $total))
           (core instance $audit (instantiate $audit))
           (func (export "total") (result u32) (canon lift (core func $audit "total")))
           (type $ticket (resource (rep i32) (dtor (core func $audit "drop"))))"#);
    let wrapped = format!(
        r#"(component
        (component $child {body})
        (instance $instance (instantiate $child))
        (alias export $instance "total" (func $total))
        (alias export $instance "api" (instance $api))
        (export "api" (instance $api))
        (export "total" (func $total)))"#,
        body = &source.trim()[10..source.trim().len() - 1]
    );
    for provider in [source, wrapped] {
        let mut h = Host::new(&json!({})).unwrap();
        load(&mut h, "owner", &provider, &[]).unwrap();
        load(
            &mut h,
            "app",
            include_str!("../../tests/ticket-client.wat"),
            &["owner"],
        )
        .unwrap();
        let count = json!({"op":"call","name":"owner","export":"total","arguments":[]});
        assert_eq!(request(&mut h, count.clone()), json!([0]));
        let call = |h: &mut Host, f: &str, args: Value| {
            request(
                h,
                json!({"op":"call","name":"app","export":f,"arguments":args}),
            )
        };
        assert_eq!(call(&mut h, "run", json!([42])), json!([42]));
        assert_eq!(request(&mut h, count.clone()), json!([42]));
        let key = call(&mut h, "make", json!([7]));
        assert_eq!(call(&mut h, "inspect", key.clone()), json!([7]));
        request(&mut h, json!({"op":"drop","handle":key[0]}));
        assert_eq!(request(&mut h, count.clone()), json!([49]));
        call(&mut h, "save", json!([3]));
        assert_eq!(request(&mut h, count.clone()), json!([52]));
        assert_eq!(h.handles().count(), 0);
        assert!(
            h.run(
                &json!({"op":"call","name":"owner","export":"teyra-private-drop0","arguments":[1]}),
                &[]
            )
            .is_err()
        );
    }
}

#[test]
fn live_constructors_keep_their_wit_names_and_ownership() {
    let original = include_str!("../../tests/tickets.wat")
        .split("(instance $api")
        .next()
        .unwrap();
    let source = format!(
        r#"{}
        (export "[constructor]ticket" (func $issue))
        (export "read" (func $read))
        (export "take" (func $take)))"#,
        original
            .replace(
                "(func $issue (param",
                "(export $public \"ticket\" (type $ticket)) (func $issue (param"
            )
            .replace("(own $ticket)", "(own $public)")
            .replace("(borrow $ticket)", "(borrow $public)")
    );
    let client = include_str!("../../tests/ticket-client.wat")
        .replace("\"issue\"", "\"[constructor]ticket\"");
    let mut h = Host::new(&json!({})).unwrap();
    load(&mut h, "api", &source, &[]).unwrap();
    load(&mut h, "client", &client, &["api"]).unwrap();
    let answer = json!({"op":"call","name":"client","export":"run","arguments":[42]});
    assert_eq!(request(&mut h, answer), json!([42]));
}

#[test]
fn mixed_imports_check_original_signatures_before_publishing() {
    let sync = r#"(import "twice" (func (param "n" u32) (result u32)))"#;
    let later = r#"(import "later" (func async (param "n" u32) (result u32)))"#;
    for (first, second) in [(sync, later), (later, sync)] {
        let mut host = Host::new(&json!({})).unwrap();
        load(&mut host, "a", SYNC_PROVIDER, &[]).unwrap();
        load(
            &mut host,
            "b",
            &ASYNC_PROVIDER.replace("\"twice\"", "\"later\""),
            &[],
        )
        .unwrap();
        let source = format!("(component {first} {second})");
        let before = host.code_left;
        let wrong = source.replace("func async", "func");
        let reason = load(&mut host, "app", &wrong, &["a", "b"])
            .unwrap_err()
            .to_string();
        assert!(
            reason.contains("incompatible component function later"),
            "{reason}"
        );
        assert_eq!(host.code_left, before);
        assert!(!host.components.contains_key("app"));
        // A failed load must not implicitly grant a provider on the next attempt.
        assert!(load(&mut host, "app", SYNC_CLIENT, &[]).is_err());
        load(&mut host, "mixed", &source, &["a", "b"]).unwrap();
        load(&mut host, "app", SYNC_CLIENT, &["a"]).unwrap();
        let answer = json!({"op":"call","name":"app","export":"answer","arguments":[20]});
        assert_eq!(request(&mut host, answer), json!([42]));
    }
}

#[test]
fn linking_either_mode_keeps_pending_work_and_existing_calls() {
    for (first, other, first_client, other_client) in [
        ("sync", "async", SYNC_CLIENT, ASYNC_CLIENT),
        ("async", "sync", ASYNC_CLIENT, SYNC_CLIENT),
    ] {
        let mut host = Host::new(&json!({})).unwrap();
        load(&mut host, "sync", SYNC_PROVIDER, &[]).unwrap();
        load(&mut host, "async", ASYNC_PROVIDER, &[]).unwrap();
        load(
            &mut host,
            "wait",
            include_str!("../../tests/wait-for-number.wat"),
            &[],
        )
        .unwrap();
        load(&mut host, "first", first_client, &[first]).unwrap();
        let answer = json!({"op":"call","name":"first","export":"answer","arguments":[20]});
        assert_eq!(request(&mut host, answer.clone()), json!([42]));

        let input = request(
            &mut host,
            json!({"op":"call","name":"async","export":"number","arguments":[]}),
        );
        let task = request(
            &mut host,
            json!({"op":"start","name":"wait","export":"double","arguments":input}),
        );
        let poll = json!({"op":"poll","handle":task[0]});
        assert_eq!(
            request(&mut host, poll.clone()),
            json!({"done":false,"values":[]})
        );

        load(&mut host, "second", other_client, &[other]).unwrap();
        let next = json!({"op":"call","name":"second","export":"answer","arguments":[20]});
        assert_eq!(request(&mut host, next), json!([42]));
        assert_eq!(
            request(&mut host, poll.clone()),
            json!({"done":false,"values":[]})
        );
        request(
            &mut host,
            json!({"op":"call","name":"async","export":"resolve","arguments":[21]}),
        );
        request(
            &mut host,
            json!({"op":"call","name":"async","export":"finish","arguments":[]}),
        );
        assert_eq!(request(&mut host, poll), json!({"done":true,"values":[42]}));
        assert_eq!(request(&mut host, answer), json!([42]));
        assert_eq!(host.handles().count(), 0);
    }
}

#[test]
fn synchronous_chain_survives_a_denied_host_grant_and_an_async_client() {
    let mut host = Host::new(&json!({})).unwrap();
    load(&mut host, "base", SYNC_PROVIDER, &[]).unwrap();
    load(&mut host, "middle", SYNC_CLIENT, &["base"]).unwrap();
    let source = SYNC_CLIENT
        .replace("\"answer\"", "\"outer\"")
        .replace("import \"twice\"", "import \"answer\"");
    let request_with_grant =
        json!({"op":"load","name":"app","modules":["middle"],"imports":[{"name":"answer"}]});
    let error = host
        .run(&request_with_grant, &wat::parse_str(&source).unwrap())
        .err()
        .unwrap();
    assert!(
        error
            .to_string()
            .contains("duplicate host and component import")
    );
    load(&mut host, "app", &source, &["middle"]).unwrap();
    let call = json!({"op":"call","name":"app","export":"outer","arguments":[19]});
    assert_eq!(request(&mut host, call.clone()), json!([42]));

    let request_with_async_grant = json!({"op":"load","name":"other","imports":[{"name":"twice"}]});
    host.run(
        &request_with_async_grant,
        &wat::parse_str(ASYNC_CLIENT).unwrap(),
    )
    .unwrap();
    let wrong = source.replace(
        "(import \"answer\" (func $double",
        "(import \"answer\" (func $double async",
    );
    assert!(load(&mut host, "mismatch", &wrong, &["middle"]).is_err());
    assert_eq!(request(&mut host, call), json!([42]));
}
