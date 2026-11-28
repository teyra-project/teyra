# TLS test fixture

`localhost.pem` and `localhost-key.pem` are a throwaway self-signed certificate
and key for `localhost` / `127.0.0.1` only. They exist so the macOS WSS test can
prove a real local TLS handshake with a pinned CA file.

Do not reuse this key outside tests.
