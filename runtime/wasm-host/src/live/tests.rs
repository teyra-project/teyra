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
fn mixed_imports_in_one_client_leave_the_store_uncommitted() {
    let sync = r#"(import "twice" (func (param "n" u32) (result u32)))"#;
    let later = r#"(import "later" (func async (param "n" u32) (result u32)))"#;
    for (first, second, edge) in [(sync, later, "b#later"), (later, sync, "a#twice")] {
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
        let reason = load(&mut host, "app", &source, &["a", "b"])
            .unwrap_err()
            .to_string();
        assert!(
            reason.contains("one component") && reason.contains(edge),
            "{reason}"
        );
        assert!(reason.contains("compose"));
        assert!(host.mode == super::Mode::Unlinked);
        assert_eq!(host.code_left, before);
        assert!(!host.components.contains_key("app"));
        // A failed load must not implicitly grant a provider on the next attempt.
        assert!(load(&mut host, "app", SYNC_CLIENT, &[]).is_err());
        load(&mut host, "app", SYNC_CLIENT, &["a"]).unwrap();
        let answer = json!({"op":"call","name":"app","export":"answer","arguments":[20]});
        assert_eq!(request(&mut host, answer), json!([42]));
    }
}

#[test]
fn conflicting_client_does_not_interrupt_pending_work_or_existing_calls() {
    for (first, other, first_client, other_client, kind) in [
        (
            "sync",
            "async",
            SYNC_CLIENT,
            ASYNC_CLIENT,
            "add asynchronous",
        ),
        (
            "async",
            "sync",
            ASYNC_CLIENT,
            SYNC_CLIENT,
            "add synchronous",
        ),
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

        let reason = load(&mut host, "second", other_client, &[other])
            .unwrap_err()
            .to_string();
        assert!(
            reason.contains("current store") && reason.contains(kind),
            "{reason}"
        );
        assert!(!host.components.contains_key("second"));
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
        assert_eq!(host.handles.count(), 0);
    }
}

#[test]
fn synchronous_chain_survives_a_denied_host_grant_and_a_conflicting_client() {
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
    let error = host
        .run(
            &request_with_async_grant,
            &wat::parse_str(ASYNC_CLIENT).unwrap(),
        )
        .err()
        .unwrap();
    assert!(error.to_string().contains("add asynchronous"));
    assert_eq!(request(&mut host, call), json!([42]));
}
