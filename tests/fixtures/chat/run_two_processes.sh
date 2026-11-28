#!/bin/sh
# Two independent OS processes share one live Redis Pub/Sub broker.
#
# Requires redis-server and redis-cli on PATH and a compiler at
# build/teyra-backend-chat (or TEYRA=<path>). Builds the fixture, starts a
# throwaway Redis instance, runs two chat instances, and checks that both
# observe the same two messages in the same sequence order.
set -eu
root=$(CDPATH= cd -- "$(dirname -- "$0")/../../.." && pwd)
teyra=${TEYRA:-"$root/build/teyra-backend-chat"}
if [ ! -x "$teyra" ]; then
    echo "two-process chat: compiler not found at $teyra; set TEYRA" >&2
    exit 2
fi
if ! command -v redis-server >/dev/null 2>&1 || ! command -v redis-cli >/dev/null 2>&1; then
    echo "two-process chat: redis-server/redis-cli not installed; live probe skipped" >&2
    exit 77
fi
cd "$root"
mkdir -p build
"$teyra" build tests/fixtures/chat/chat_instance.te --release -o build/chat_instance >/dev/null
port=$(python3 -c 'import socket;s=socket.socket();s.bind(("127.0.0.1",0));print(s.getsockname()[1]);s.close()')
work=$(mktemp -d "${TMPDIR:-/tmp}/teyra-chat-two.XXXXXX")
redis-server --port "$port" --save '' --appendonly no --bind 127.0.0.1 >"$work/redis.log" 2>&1 &
redis_pid=$!
trap 'kill "$redis_pid" 2>/dev/null || true; wait "$redis_pid" 2>/dev/null || true; rm -rf "$work"' EXIT INT TERM
attempt=0
until redis-cli -p "$port" ping 2>/dev/null | grep -q PONG; do
    attempt=$((attempt + 1))
    if [ "$attempt" -gt 100 ]; then
        echo "two-process chat: redis did not start" >&2
        cat "$work/redis.log" >&2
        exit 1
    fi
    sleep 0.05
done
run=$$
channel="teyra.test.two.$run"
key="teyra.test.two.seq.$run"
./build/chat_instance "$port" a "$channel" "$key" >"$work/a.txt" 2>"$work/a.err" &
a_pid=$!
./build/chat_instance "$port" b "$channel" "$key" >"$work/b.txt" 2>"$work/b.err" &
b_pid=$!
status=0
wait "$a_pid" || status=1
wait "$b_pid" || status=1
if [ "$status" -ne 0 ]; then
    echo "two-process chat: instance failed" >&2
    cat "$work/a.err" "$work/b.err" >&2
    exit 1
fi
a_line=$(cat "$work/a.txt")
b_line=$(cat "$work/b.txt")
case "$a_line" in "OK a "*) ;; *) echo "two-process chat: missing a result" >&2; exit 1;; esac
case "$b_line" in "OK b "*) ;; *) echo "two-process chat: missing b result" >&2; exit 1;; esac
a_messages=${a_line#OK a }
b_messages=${b_line#OK b }
case "$a_messages" in *"1|"*"2|"*) ;; *) echo "two-process chat: a sequence order is wrong: $a_messages" >&2; exit 1;; esac
case "$b_messages" in *"1|"*"2|"*) ;; *) echo "two-process chat: b sequence order is wrong: $b_messages" >&2; exit 1;; esac
case "$a_messages" in *"a-message"*) ;; *) echo "two-process chat: a missed a-message" >&2; exit 1;; esac
case "$a_messages" in *"b-message"*) ;; *) echo "two-process chat: a missed b-message" >&2; exit 1;; esac
case "$b_messages" in *"a-message"*) ;; *) echo "two-process chat: b missed a-message" >&2; exit 1;; esac
case "$b_messages" in *"b-message"*) ;; *) echo "two-process chat: b missed b-message" >&2; exit 1;; esac
if [ "$a_messages" != "$b_messages" ]; then
    echo "two-process chat: order differs: '$a_messages' vs '$b_messages'" >&2
    exit 1
fi
echo "two-process chat passed: $a_messages"
