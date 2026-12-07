#!/bin/sh
set -eu
OUT="${1:-/etc/elms/certs}"
HOST_IP="${2:-10.117.255.1}"

mkdir -p "$OUT"
chmod 0700 "$OUT"

openssl req -x509 -newkey rsa:2048 -nodes -days 3650 \
    -keyout "$OUT/ca.key" -out "$OUT/ca.crt" \
    -subj "/CN=ELMS-Lab-CA"

openssl req -newkey rsa:2048 -nodes \
    -keyout "$OUT/agent.key" -out "$OUT/agent.csr" \
    -subj "/CN=RPI-001"
printf "subjectAltName=IP:%s,IP:127.0.0.1\n" "$HOST_IP" > "$OUT/agent.ext"
openssl x509 -req -in "$OUT/agent.csr" -CA "$OUT/ca.crt" -CAkey "$OUT/ca.key" \
    -CAcreateserial -out "$OUT/agent.crt" -days 825 -extfile "$OUT/agent.ext"

openssl req -newkey rsa:2048 -nodes \
    -keyout "$OUT/cli.key" -out "$OUT/cli.csr" \
    -subj "/CN=elms-cli"
openssl x509 -req -in "$OUT/cli.csr" -CA "$OUT/ca.crt" -CAkey "$OUT/ca.key" \
    -CAcreateserial -out "$OUT/cli.crt" -days 825

rm -f "$OUT"/*.csr "$OUT"/*.ext "$OUT"/*.srl
chmod 0644 "$OUT/ca.crt" "$OUT/agent.crt" "$OUT/cli.crt"
chmod 0600 "$OUT/ca.key" "$OUT/agent.key" "$OUT/cli.key"
echo "Generated CA, agent, and cli certificates in $OUT"
