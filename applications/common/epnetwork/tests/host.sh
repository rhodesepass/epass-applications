#!/bin/sh
set -eu
: "${BMC:?set BMC to the epass_bmc checkout}"
: "${OUT:?set OUT to a temporary output directory}"
mkdir -p "$OUT"
out=$(realpath "$OUT")
bmc=$(realpath "$BMC")
cd "$(dirname "$0")/.."
compile() {
    cc -pthread -Wall -Wextra -Werror -O2 -std=gnu11 -I. -I"$bmc/main" \
        -DEPNETWORK_SOCKET='"broker.sock"' -DEPNETWORK_KEEP='"keep"' \
        -DEPNETWORK_PROFILE='"wifi.conf"' -DEPNETWORK_OWNER='"owner"' \
        -DEPNETWORK_USE_BROKER -DTCP_HOST_EPOCH "$@"
}
compile tests/sim.c client.c epnetworkd.c "$bmc/main/bmc_tcp.c" -o "$out/epnetworkd"
compile tests/broker.c epnetwork.c client.c -o "$out/broker"
cc -pthread -Wall -Wextra -Werror -std=gnu11 -I"$bmc/main" \
    tests/legacy_bridge.c tests/legacy_test.c "$bmc/main/bmc_tcp.c" -o "$out/legacy"
if [ -n "${MBEDTLS:-}" ]; then
    compile -I"$MBEDTLS/include" tests/https.c epnetwork.c client.c tls.c http.c \
        -L"$MBEDTLS/lib" -lmbedtls -lmbedx509 -lmbedcrypto -o "$out/https"
fi
cd "$out"
./legacy
./epnetworkd &
pid=$!
trap 'kill "$pid" || :; wait "$pid" || :' EXIT
./broker
if [ -n "${MBEDTLS:-}" ]; then
    umask 077
    openssl req -new -newkey ec -pkeyopt ec_paramgen_curve:prime256v1 -nodes -x509 \
        -days 2 -subj /CN=TestCA -keyout ca.key -out ca.pem
    for name in server client; do
        openssl req -new -newkey ec -pkeyopt ec_paramgen_curve:prime256v1 -nodes \
            -subj /CN=localhost -addext subjectAltName=DNS:localhost -keyout "$name.key" \
          | openssl x509 -req -copy_extensions copy -CA ca.pem -CAkey ca.key -days 1 -out "$name.pem"
    done
    ./https
fi
