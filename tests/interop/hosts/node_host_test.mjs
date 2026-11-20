import assert from "node:assert/strict";
import { open } from "../../../examples/interop/hosts/veyra_host.mjs";

const library = process.argv[2];
const reloadLibrary = process.argv[3];
if (!library || !reloadLibrary) throw new Error("two library paths are required");

const host = open(library);
assert.deepEqual(host.abi, { major: 1, minor: 0, features: 7n });

const original = host.put("Veyra");
const alias = host.retain(original);
assert.equal(host.read(original), "Veyra");
assert.equal(host.release(original), true);
assert.equal(host.release(original), false);
assert.equal(host.read(alias), "Veyra");
assert.equal(host.release(alias), true);

const bytes = host.put(Buffer.from([0, 255, 7]));
assert.deepEqual([...host.read(bytes)], [0, 255, 7]);
assert.equal(host.release(bytes), true);

const operation = host.begin();
assert.equal(operation.check(), 0);
const answer = operation.call(({ session, operation: token, context }) => {
  assert.equal(session, host.session);
  assert.equal(token, operation.id);
  assert.equal(context, 3n);
  return 57n;
}, 3n);
assert.equal(answer, 57n);
assert.equal(operation.finish(), true);
assert.notEqual(operation.check(), 0);

const future = host.future(({ settle }) => { settle("future-value"); });
assert.equal(await future.promise, "future-value");

let disposed = false;
const resource = Buffer.from("resource");
const adopted = host.adoptReference(resource, () => { disposed = true; });
assert.equal(host.visitReference(adopted.ticket, ({ resource: value, context }) => {
  assert.notEqual(value, 0n);
  assert.equal(context, 9n);
  return 41n;
}, 9n), 41n);
assert.equal(host.release(adopted.ticket), true);
assert.equal(disposed, true);
host.unregisterDispose(adopted.disposePointer);

assert.throws(() => host.put(Symbol("bad")), /unsupported interop value/);
assert.throws(() => host.read(999999n), /InvalidHandle/);

host.close();
assert.equal(host.closed(), true);
host.dispose();
assert.equal(host.closed(), true);

// Reload after full cleanup: a second library instance starts with no session
// or ticket state from the first host.
const reloaded = open(reloadLibrary);
const reloadedTicket = reloaded.put("reloaded");
assert.equal(reloaded.read(reloadedTicket), "reloaded");
assert.throws(() => reloaded.read(alias), /InvalidHandle/);
assert.equal(reloaded.release(reloadedTicket), true);
assert.throws(() => reloaded.read(reloadedTicket), /InvalidHandle/);
reloaded.dispose();
console.log("node interop host ok");
