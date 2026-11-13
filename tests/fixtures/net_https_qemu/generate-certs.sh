#!/bin/sh
set -eu
openssl_bin=${OPENSSL_BIN:-openssl}
out=${1:?usage: generate-certs.sh OUTPUT_DIR}
mkdir -p "$out"
cd "$out"
"$openssl_bin" req -x509 -newkey rsa:2048 -nodes -keyout ca.key -out ca.pem -days 45 -subj '/CN=Veyra TLS fixture trusted root' -addext 'basicConstraints=critical,CA:TRUE' -addext 'keyUsage=critical,keyCertSign,cRLSign'
"$openssl_bin" req -newkey rsa:2048 -nodes -keyout server.key -out server.csr -subj '/CN=tls.fixture.test'
cat > server.ext <<'EXT'
basicConstraints=critical,CA:FALSE
keyUsage=critical,digitalSignature,keyEncipherment
extendedKeyUsage=serverAuth
subjectAltName=DNS:tls.fixture.test
EXT
"$openssl_bin" x509 -req -in server.csr -CA ca.pem -CAkey ca.key -CAcreateserial -out server.pem -days 30 -sha256 -extfile server.ext
"$openssl_bin" req -x509 -newkey rsa:2048 -nodes -keyout unknown-ca.key -out unknown-ca.pem -days 45 -subj '/CN=Veyra TLS fixture unknown root' -addext 'basicConstraints=critical,CA:TRUE' -addext 'keyUsage=critical,keyCertSign,cRLSign'
"$openssl_bin" req -newkey rsa:2048 -nodes -keyout untrusted-server.key -out untrusted-server.csr -subj '/CN=untrusted.fixture.test'
sed 's/tls\.fixture\.test/untrusted.fixture.test/' server.ext > untrusted-server.ext
"$openssl_bin" x509 -req -in untrusted-server.csr -CA unknown-ca.pem -CAkey unknown-ca.key -CAcreateserial -out untrusted-server.pem -days 30 -sha256 -extfile untrusted-server.ext
