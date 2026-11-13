#!/bin/sh
set -eu

if [ "$#" -ne 4 ]; then
    printf '%s\n' "usage: root007-backend-macos.sh <generation-1-veyra> <project-root> <artifact-dir> <grpcurl-v1.9.4>" >&2
    exit 2
fi

VEYRA_BIN=$1
PROJECT_ROOT=$2
ARTIFACT_DIR=$3
GRPCURL_BIN=$4
EXPECTED_GRPCURL_SHA=a9c522d2bc859ad6fb6498f594dfe4de84cbb4ebde62b3130205ab2917e0ad44
TIMEOUT_BIN=$(command -v timeout || command -v gtimeout || true)

if [ ! -x "$VEYRA_BIN" ] || [ ! -d "$PROJECT_ROOT" ] || [ ! -x "$GRPCURL_BIN" ] || [ -z "$TIMEOUT_BIN" ]; then
    printf '%s\n' "compiler, project root, grpcurl, and timeout utility must be available" >&2
    exit 2
fi
mkdir -p "$ARTIFACT_DIR"
cd "$PROJECT_ROOT"
shasum -a 256 "$VEYRA_BIN" > "$ARTIFACT_DIR/generation-1-compiler.sha256"

ACTUAL_GRPCURL_SHA=$(shasum -a 256 "$GRPCURL_BIN" | awk '{print $1}')
if [ "$ACTUAL_GRPCURL_SHA" != "$EXPECTED_GRPCURL_SHA" ]; then
    printf '%s\n' "grpcurl SHA-256 mismatch: $ACTUAL_GRPCURL_SHA" >&2
    exit 2
fi
"$GRPCURL_BIN" -version > "$ARTIFACT_DIR/grpcurl-version.log" 2>&1

run_logged() {
    label=$1
    shift
    started=$(date +%s)
    if "$TIMEOUT_BIN" 300 "$@" > "$ARTIFACT_DIR/$label.log" 2>&1; then
        finished=$(date +%s)
        printf '0\n' > "$ARTIFACT_DIR/$label.exit"
        printf '%s\n' "$((finished - started))" > "$ARTIFACT_DIR/$label.seconds"
        cat "$ARTIFACT_DIR/$label.log"
    else
        result=$?
        finished=$(date +%s)
        printf '%s\n' "$result" > "$ARTIFACT_DIR/$label.exit"
        printf '%s\n' "$((finished - started))" > "$ARTIFACT_DIR/$label.seconds"
        cat "$ARTIFACT_DIR/$label.log" >&2
        printf 'gate step %s failed with exit %s\n' "$label" "$result" >&2
        return "$result"
    fi
}

# Canonical imports are intentional: these checks must use the frozen
# generation-1 catalog, not task-local relative-import overlays.
run_logged check-openapi "$VEYRA_BIN" check tests/server_openapi_test.ve
run_logged check-pagination "$VEYRA_BIN" check tests/server_pagination_test.ve
run_logged check-http1-framing "$VEYRA_BIN" check tests/fixtures/server/http1_request_framing.ve
run_logged check-http1-lifecycle "$VEYRA_BIN" check tests/fixtures/server/tcp_server_macos_loopback.ve
run_logged check-crud-loopback "$VEYRA_BIN" check tests/fixtures/server/notes_crud_loopback.ve
run_logged check-h2-session "$VEYRA_BIN" check tests/http2_session_test.ve
run_logged check-h2-hpack "$VEYRA_BIN" check std/http2_hpack_test.ve
run_logged check-protobuf-codec "$VEYRA_BIN" check std/protobuf_codec_test.ve
run_logged check-protobuf-message "$VEYRA_BIN" check std/protobuf_message_test.ve
run_logged check-protobuf-schema "$VEYRA_BIN" check std/protobuf_schema_test.ve
run_logged check-protobuf-wire "$VEYRA_BIN" check std/protobuf_wire_test.ve
run_logged check-grpc-envelope "$VEYRA_BIN" check std/grpc_message_envelope_test.ve
run_logged check-grpc-unary-mapping "$VEYRA_BIN" check std/grpc_unary_mapping_test.ve
run_logged check-grpc-h2-unary "$VEYRA_BIN" check std/grpc_h2_unary_test.ve
run_logged check-grpc-finite "$VEYRA_BIN" check std/grpc_h2_server_stream_test.ve
run_logged check-protobuf-generated "$VEYRA_BIN" check tests/fixtures/protobuf/service-descriptors-v1.generated_test.ve
run_logged check-grpc-live-server "$VEYRA_BIN" check tests/fixtures/grpcurl/live-server.ve
run_logged check-grpc-live-runner "$VEYRA_BIN" check tests/fixtures/grpcurl/live-runner.ve
run_logged check-grpc-client-server "$VEYRA_BIN" check tests/fixtures/grpcurl/client-stream-server.ve
run_logged check-grpc-client-runner "$VEYRA_BIN" check tests/fixtures/grpcurl/client-stream-runner.ve

# Test deadlines are enforced by Veyra. Network cases need permission to bind
# only to loopback; run this script serially and never parallelize fixed ports.
run_logged test-openapi "$VEYRA_BIN" test tests/server_openapi_test.ve --jobs 1 --memory-check --timeout 120
run_logged test-pagination "$VEYRA_BIN" test tests/server_pagination_test.ve --jobs 1 --memory-check --timeout 120
run_logged test-json-response-limit "$VEYRA_BIN" test tests/server_json_response_limit_test.ve --jobs 1 --memory-check --timeout 120
run_logged run-http1-framing "$VEYRA_BIN" run tests/fixtures/server/http1_request_framing.ve --memory-check
if ! grep -Fq 'bounded HTTP/1.1 request framing ok' "$ARTIFACT_DIR/run-http1-framing.log"; then
    printf '1\n' > "$ARTIFACT_DIR/run-http1-framing-marker.exit"
    printf '%s\n' "HTTP/1 framing fixture omitted its expected success marker" >&2
    exit 1
fi
printf '0\n' > "$ARTIFACT_DIR/run-http1-framing-marker.exit"
run_logged test-http1-lifecycle "$VEYRA_BIN" test tests/fixtures/server/tcp_server_macos_loopback.ve --jobs 1 --memory-check --timeout 180
run_logged test-crud-pagination "$VEYRA_BIN" test tests/fixtures/server/notes_crud_loopback.ve --jobs 1 --memory-check --timeout 180
run_logged test-h2-session "$VEYRA_BIN" test tests/http2_session_test.ve --jobs 1 --memory-check --timeout 180
run_logged test-h2-hpack "$VEYRA_BIN" test std/http2_hpack_test.ve --jobs 1 --memory-check --timeout 180
run_logged test-protobuf-codec "$VEYRA_BIN" test std/protobuf_codec_test.ve --jobs 1 --memory-check --timeout 180
run_logged test-protobuf-message "$VEYRA_BIN" test std/protobuf_message_test.ve --jobs 1 --memory-check --timeout 180
run_logged test-protobuf-schema "$VEYRA_BIN" test std/protobuf_schema_test.ve --jobs 1 --memory-check --timeout 180
run_logged test-protobuf-wire "$VEYRA_BIN" test std/protobuf_wire_test.ve --jobs 1 --memory-check --timeout 180
run_logged test-grpc-envelope "$VEYRA_BIN" test std/grpc_message_envelope_test.ve --jobs 1 --memory-check --timeout 120
run_logged test-grpc-unary-mapping "$VEYRA_BIN" test std/grpc_unary_mapping_test.ve --jobs 1 --memory-check --timeout 120
run_logged test-grpc-h2-unary "$VEYRA_BIN" test std/grpc_h2_unary_test.ve --jobs 1 --memory-check --timeout 180
run_logged test-grpc-finite "$VEYRA_BIN" test std/grpc_h2_server_stream_test.ve --jobs 1 --memory-check --timeout 120
run_logged test-protobuf-generated "$VEYRA_BIN" test tests/fixtures/protobuf/service-descriptors-v1.generated_test.ve --jobs 1 --memory-check --timeout 180

run_logged build-grpc-server-stream "$VEYRA_BIN" build tests/fixtures/grpcurl/live-server.ve --release --memory-check -o "$ARTIFACT_DIR/grpc-live-server"
shasum -a 256 "$ARTIFACT_DIR/grpc-live-server" > "$ARTIFACT_DIR/grpc-live-server.sha256"
run_logged peer-grpc-server-stream "$VEYRA_BIN" run tests/fixtures/grpcurl/live-runner.ve -- "$ARTIFACT_DIR/grpc-live-server" "$GRPCURL_BIN" "$PROJECT_ROOT"
run_logged build-grpc-client-stream "$VEYRA_BIN" build tests/fixtures/grpcurl/client-stream-server.ve --release --memory-check -o "$ARTIFACT_DIR/grpc-client-stream-server"
shasum -a 256 "$ARTIFACT_DIR/grpc-client-stream-server" > "$ARTIFACT_DIR/grpc-client-stream-server.sha256"
run_logged peer-grpc-client-stream "$VEYRA_BIN" run tests/fixtures/grpcurl/client-stream-runner.ve -- "$ARTIFACT_DIR/grpc-client-stream-server" "$GRPCURL_BIN" "$PROJECT_ROOT"

printf '%s\n' "ROOT007 macOS backend gate passed; logs: $ARTIFACT_DIR"
