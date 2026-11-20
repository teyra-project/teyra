#!/bin/bash
set -euo pipefail
root=${1:?new private fixture directory}
ssl=${2:-openssl}
server_dns=${3:-localhost}
[[ "$server_dns" =~ ^[A-Za-z0-9][A-Za-z0-9.-]{0,252}$ ]]
umask 077
mkdir "$root"

make_ca() {
    local name=$1
    "$ssl" req -new -newkey ec -pkeyopt ec_paramgen_curve:P-256 -noenc -x509 -sha256 -days 2 \
        -subj "/CN=Veyra local $name fixture CA" -addext 'basicConstraints=critical,CA:TRUE' \
        -addext 'keyUsage=critical,keyCertSign,cRLSign' -out "$root/$name.pem" -keyout "$root/$name.key"
}
make_leaf() {
    local name=$1 ca=$2 role=$3
    "$ssl" req -new -newkey ec -pkeyopt ec_paramgen_curve:P-256 -noenc \
        -subj "/CN=$name" -out "$root/$name.csr" -keyout "$root/$name.key"
    printf 'basicConstraints=critical,CA:FALSE\nkeyUsage=critical,digitalSignature\nextendedKeyUsage=%s\n' "$role" > "$root/$name.ext"
    if [[ "$role" == serverAuth ]]; then
        printf 'subjectAltName=DNS:%s\n' "$server_dns" >> "$root/$name.ext"
    fi
    "$ssl" x509 -req -in "$root/$name.csr" -CA "$root/$ca.pem" -CAkey "$root/$ca.key" \
        -CAcreateserial -days 2 -sha256 -extfile "$root/$name.ext" -out "$root/$name.pem"
    "$ssl" x509 -in "$root/$name.pem" -outform DER | "$ssl" dgst -sha256 -binary > "$root/$name.sha256"
}
make_ca ca
make_ca rogue-ca
make_leaf server ca serverAuth
make_leaf approved ca clientAuth
make_leaf other ca clientAuth
make_leaf rogue rogue-ca clientAuth
"$ssl" verify -CAfile "$root/ca.pem" -purpose sslserver "$root/server.pem"
"$ssl" verify -CAfile "$root/ca.pem" -purpose sslclient "$root/approved.pem" "$root/other.pem"
"$ssl" verify -CAfile "$root/rogue-ca.pem" -purpose sslclient "$root/rogue.pem"
rm -- "$root/ca.key" "$root/rogue-ca.key" "$root/"*.csr "$root/"*.ext "$root/"*.srl
