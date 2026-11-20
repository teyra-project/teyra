import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[3] / "examples" / "interop" / "hosts"))
from veyra_host import InteropError, open_host  # noqa: E402

library = sys.argv[1]
reload_library = sys.argv[2]

host = open_host(library)
assert host.abi == {"major": 1, "minor": 0, "features": 7}

original = host.put("Veyra")
alias = host.retain(original)
assert host.read(original) == "Veyra"
assert host.release(original) is True
assert host.release(original) is False
assert host.read(alias) == "Veyra"
assert host.release(alias) is True

bytes_ticket = host.put(b"\x00\xff\x07")
assert host.read(bytes_ticket) == b"\x00\xff\x07"
assert host.release(bytes_ticket) is True

operation = host.begin()
assert operation.check() == 0
seen = {}

def callback(session, token, context):
    seen.update(session=session, token=token, context=context)
    return 57

assert operation.call(callback, 3) == 57
assert seen == {"session": host.session, "token": operation.id, "context": 3}
assert operation.finish() is True
assert operation.check() != 0

future = host.future(lambda op: "future-value")
assert future.result(timeout=5) == "future-value"

disposed = []
resource = b"resource"
ticket = host.adopt_reference(id(resource), lambda value: disposed.append(value))

def visit(value, context):
    assert value != 0
    assert context == 9
    return 41

assert host.visit_reference(ticket, visit, 9) == 41
assert host.release(ticket) is True
assert disposed and disposed[0] != 0

try:
    host.read(999999)
except InteropError as error:
    assert error.code == 4
else:
    raise AssertionError("stale ticket was accepted")

host.close()
assert host.closed() is True
host.dispose()
assert host.closed() is True

reloaded = open_host(reload_library)
reloaded_ticket = reloaded.put("reloaded")
assert reloaded.read(reloaded_ticket) == "reloaded"
try:
    reloaded.read(alias)
except InteropError as error:
    assert error.code == 4
else:
    raise AssertionError("foreign ticket survived a library generation")
assert reloaded.release(reloaded_ticket) is True
try:
    reloaded.read(reloaded_ticket)
except InteropError as error:
    assert error.code == 4
else:
    raise AssertionError("stale ticket survived reload")
reloaded.dispose()
print("python interop host ok")
