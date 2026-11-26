#!/usr/bin/env python3
"""Minimal aioquic WebTransport echo peer for the Teyra loopback test.

It speaks HTTP/3 extended CONNECT with :protocol=webtransport, echoes each
bidirectional WebTransport stream on the stream it arrived on, and echoes each
HTTP/3 datagram on the same session. On startup it prints one JSON line with
the bound UDP port and the SHA-256 of the DER certificate, then serves until it
is terminated.
"""

import argparse
import asyncio
import hashlib
import json
import ssl
import sys

from aioquic.asyncio import QuicConnectionProtocol, serve
from aioquic.asyncio.server import QuicServer
from aioquic.h3.connection import H3_ALPN, H3Connection
from aioquic.h3.events import (
    DatagramReceived,
    HeadersReceived,
    WebTransportStreamDataReceived,
)
from aioquic.quic.configuration import QuicConfiguration
from aioquic.quic.events import ProtocolNegotiated, QuicEvent


DEBUG = False


class EchoProtocol(QuicConnectionProtocol):
    def __init__(self, *args, **kwargs):
        super().__init__(*args, **kwargs)
        self._http = None
        self._sessions = set()

    def quic_event_received(self, event: QuicEvent) -> None:
        if DEBUG:
            print(f"quic event {type(event).__name__} {event!r}", file=sys.stderr, flush=True)
        if isinstance(event, ProtocolNegotiated):
            if event.alpn_protocol in H3_ALPN:
                self._http = H3Connection(self._quic, enable_webtransport=True)
        if self._http is not None:
            for http_event in self._http.handle_event(event):
                self._handle_http_event(http_event)

    def _handle_http_event(self, event) -> None:
        if DEBUG:
            print(f"h3 event {type(event).__name__} {event!r}", file=sys.stderr, flush=True)
        if isinstance(event, HeadersReceived) and not event.is_trailers:
            headers = {key: value for key, value in event.headers}
            if (
                headers.get(b":method") == b"CONNECT"
                and headers.get(b":protocol") == b"webtransport"
            ):
                self._sessions.add(event.stream_id)
                self._http.send_headers(
                    stream_id=event.stream_id,
                    headers=[
                        (b":status", b"200"),
                        (b"sec-webtransport-http3-draft", b"draft02"),
                        (b"server", b"teyra-aioquic-echo"),
                    ],
                )
                self.transmit()
        elif isinstance(event, WebTransportStreamDataReceived):
            self._quic.send_stream_data(
                event.stream_id, event.data, end_stream=event.stream_ended
            )
            self.transmit()
        elif isinstance(event, DatagramReceived):
            if event.stream_id in self._sessions:
                try:
                    self._http.send_datagram(event.stream_id, event.data)
                    self.transmit()
                except Exception as exc:  # noqa: BLE001 - diagnostic only
                    print(f"datagram echo failed: {exc}", file=sys.stderr, flush=True)


async def main() -> None:
    parser = argparse.ArgumentParser()
    parser.add_argument("--cert", required=True)
    parser.add_argument("--key", required=True)
    parser.add_argument("--host", default="127.0.0.1")
    parser.add_argument("--port", type=int, default=0)
    parser.add_argument("--debug", action="store_true")
    args = parser.parse_args()

    if args.debug:
        global DEBUG
        DEBUG = True
        original_datagram_received = QuicServer.datagram_received

        def traced_datagram_received(self, data, addr):
            print(f"udp {len(data)} bytes from {addr}", file=sys.stderr, flush=True)
            return original_datagram_received(self, data, addr)

        QuicServer.datagram_received = traced_datagram_received

    with open(args.cert, "rb") as handle:
        certificate_pem = handle.read()
    certificate = ssl.PEM_cert_to_DER_cert(certificate_pem.decode("ascii"))

    configuration = QuicConfiguration(
        alpn_protocols=H3_ALPN,
        is_client=False,
        max_datagram_frame_size=65535,
    )
    configuration.load_cert_chain(args.cert, args.key)

    server = await serve(
        args.host,
        args.port,
        configuration=configuration,
        create_protocol=EchoProtocol,
    )
    sockname = server._transport.get_extra_info("sockname")
    print(
        json.dumps(
            {
                "port": sockname[1],
                "certificate_sha256": hashlib.sha256(certificate).hexdigest(),
            }
        ),
        flush=True,
    )
    await asyncio.Future()


if __name__ == "__main__":
    asyncio.run(main())
