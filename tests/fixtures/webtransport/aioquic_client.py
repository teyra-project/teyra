#!/usr/bin/env python3
"""aioquic WebTransport client for the Teyra WebTransport server.

Exercises the handshake, a client-initiated bidirectional echo stream, an
HTTP/3 datagram echo, a server-initiated bidirectional stream, a rejected
path/origin, and close with an application code. Prints one JSON summary and
exits nonzero on the first failed expectation.
"""

import argparse
import asyncio
import json
import ssl
import sys
import traceback

from aioquic.asyncio import connect
from aioquic.asyncio.protocol import QuicConnectionProtocol
from aioquic.h3.connection import H3_ALPN, H3Connection
from aioquic.h3.events import (
    DatagramReceived,
    HeadersReceived,
    WebTransportStreamDataReceived,
)
from aioquic.quic.configuration import QuicConfiguration
from aioquic.quic.events import ProtocolNegotiated, QuicEvent


DEBUG = False


class Client(QuicConnectionProtocol):
    def __init__(self, *args, **kwargs):
        super().__init__(*args, **kwargs)
        self.http = None
        self.events = asyncio.Queue()
        self.deferred = []

    def quic_event_received(self, event: QuicEvent) -> None:
        if DEBUG:
            print(f"quic {type(event).__name__} {event!r}", file=sys.stderr, flush=True)
        if isinstance(event, ProtocolNegotiated):
            if event.alpn_protocol in H3_ALPN:
                self.http = H3Connection(self._quic, enable_webtransport=True)
        if self.http is not None:
            for http_event in self.http.handle_event(event):
                if DEBUG:
                    print(f"h3 {type(http_event).__name__} {http_event!r}", file=sys.stderr, flush=True)
                self.events.put_nowait(http_event)

    async def wait_event(self, predicate, timeout: float, what: str):
        loop = asyncio.get_running_loop()
        deadline = loop.time() + timeout
        while True:
            for index, event in enumerate(self.deferred):
                if predicate(event):
                    return self.deferred.pop(index)
            remaining = deadline - loop.time()
            if remaining <= 0:
                raise TimeoutError(f"timed out waiting for {what}")
            event = await asyncio.wait_for(self.events.get(), remaining)
            if predicate(event):
                return event
            self.deferred.append(event)

    def connect_session(self, authority: str, path: str, origin: str,
                        omit_protocol: bool = False, method: str = "CONNECT"):
        stream_id = self._quic.get_next_available_stream_id()
        headers = [
            (b":method", method.encode()),
            (b":scheme", b"https"),
            (b":authority", authority.encode()),
            (b":path", path.encode()),
        ]
        if not omit_protocol and method == "CONNECT":
            headers.insert(1, (b":protocol", b"webtransport"))
        if origin:
            headers.append((b"origin", origin.encode()))
        self.http.send_headers(stream_id, headers, end_stream=False)
        self.transmit()
        return stream_id


async def expect_status(client: Client, stream_id: int, status: int, timeout: float):
    event = await client.wait_event(
        lambda e: isinstance(e, HeadersReceived) and e.stream_id == stream_id,
        timeout,
        f"HTTP/3 response headers on stream {stream_id}",
    )
    fields = {key: value for key, value in event.headers}
    actual = int(fields.get(b":status", b"0"))
    if actual != status:
        raise AssertionError(f"CONNECT status {actual}, expected {status}")
    return fields


async def main() -> int:
    parser = argparse.ArgumentParser()
    parser.add_argument("--host", default="127.0.0.1")
    parser.add_argument("--port", type=int, required=True)
    parser.add_argument("--path", default="/echo")
    parser.add_argument("--origin", default="https://allowed.example")
    parser.add_argument("--expect-status", type=int, default=200)
    parser.add_argument("--message", default="hello-from-aioquic")
    parser.add_argument("--close-code", type=int, default=0)
    parser.add_argument("--timeout", type=float, default=10.0)
    parser.add_argument("--no-datagram", action="store_true")
    parser.add_argument("--no-server-stream", action="store_true")
    parser.add_argument("--alpn", default="h3")
    parser.add_argument("--omit-protocol", action="store_true")
    parser.add_argument("--method", default="CONNECT")
    parser.add_argument("--expect-no-stream-echo", action="store_true")
    parser.add_argument("--debug", action="store_true")
    args = parser.parse_args()

    global DEBUG
    DEBUG = args.debug
    summary = {"status": None, "stream_echo": None, "datagram_echo": None,
               "server_stream": None, "closed": False}
    configuration = QuicConfiguration(is_client=True, alpn_protocols=[args.alpn],
                                      max_datagram_frame_size=65535)
    configuration.verify_mode = ssl.CERT_NONE

    async with connect(
        args.host,
        args.port,
        configuration=configuration,
        create_protocol=Client,
        wait_connected=True,
    ) as client:
        client = client  # type: ignore[assignment]
        assert isinstance(client, Client)
        authority = f"{args.host}:{args.port}"
        session_id = client.connect_session(authority, args.path, args.origin,
                                            args.omit_protocol, args.method)
        fields = await expect_status(client, session_id, args.expect_status, args.timeout)
        summary["status"] = int(fields[b":status"])
        if args.expect_status != 200:
            client._quic.close(error_code=0)
            print(json.dumps(summary))
            return 0

        # Client-initiated bidirectional echo stream.
        stream_id = client.http.create_webtransport_stream(session_id)
        payload = args.message.encode()
        client._quic.send_stream_data(stream_id, payload, end_stream=True)
        client.transmit()
        echoed = b""
        deadline = asyncio.get_running_loop().time() + args.timeout
        while asyncio.get_running_loop().time() < deadline:
            try:
                event = await client.wait_event(
                    lambda e: isinstance(e, WebTransportStreamDataReceived)
                    and e.stream_id == stream_id,
                    min(0.5, args.timeout),
                    "client-initiated stream echo",
                )
            except TimeoutError:
                if args.expect_no_stream_echo:
                    break
                raise
            echoed += event.data
            if event.stream_ended:
                break
        if args.expect_no_stream_echo:
            if echoed:
                raise AssertionError(f"stream unexpectedly echoed {echoed!r}")
            summary["stream_echo"] = None
        else:
            if echoed != payload:
                raise AssertionError(f"stream echo {echoed!r} != {payload!r}")
            summary["stream_echo"] = echoed.decode(errors="replace")

        # Server-initiated bidirectional stream.
        if not args.no_server_stream:
            event = await client.wait_event(
                lambda e: isinstance(e, WebTransportStreamDataReceived)
                and e.stream_id != stream_id,
                args.timeout,
                "server-initiated stream",
            )
            received = event.data
            if received != b"server-initiated":
                raise AssertionError(f"server stream {received!r}")
            client._quic.send_stream_data(event.stream_id, b"aioquic-reply", end_stream=True)
            client.transmit()
            summary["server_stream"] = received.decode()

        # HTTP/3 datagram echo.
        if not args.no_datagram:
            payload = b"datagram-aioquic"
            client.http.send_datagram(session_id, payload)
            client.transmit()
            event = await client.wait_event(
                lambda e: isinstance(e, DatagramReceived) and e.stream_id == session_id,
                args.timeout,
                "datagram echo",
            )
            if event.data != payload:
                raise AssertionError(f"datagram echo {event.data!r} != {payload!r}")
            summary["datagram_echo"] = event.data.decode(errors="replace")

        # Close with an application code (or a clean FIN for zero).
        if args.close_code:
            client._quic.reset_stream(session_id, args.close_code)
        else:
            client._quic.send_stream_data(session_id, b"", end_stream=True)
        client.transmit()
        await asyncio.sleep(0.3)
        summary["closed"] = True

    print(json.dumps(summary))
    return 0


if __name__ == "__main__":
    try:
        sys.exit(asyncio.run(main()))
    except Exception as exc:  # noqa: BLE001 - fixture diagnostics
        traceback.print_exc()
        print(f"aioquic_client: {exc}", file=sys.stderr, flush=True)
        sys.exit(1)
