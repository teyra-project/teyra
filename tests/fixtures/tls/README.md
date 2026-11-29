# TLS test fixture

`localhost.pem` and `localhost-key.pem` are a throwaway self-signed certificate
and key for `localhost` / `127.0.0.1` only. They exist so the macOS WSS test can
prove a real local TLS handshake with a pinned CA file.

`otherhost.pem` and `otherhost-key.pem` are a second throwaway self-signed
certificate for `otherhost` only. The synchronous WSS negative test pins this
certificate as trusted while connecting to `localhost`, proving that chain trust
without hostname match is rejected.

Do not reuse these keys outside tests.
