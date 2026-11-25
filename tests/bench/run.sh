#!/bin/bash
# Builds the emulator with -DPICOKEYS_BENCHMARK=ON and runs tools/bench.py
# against it. Run from the repository root inside the tests/docker/bookworm
# image (pcscd, vsmartcard, swtpm, OpenSC, pyscard).
#
# The timings measure the host CPU: they are EMULATOR-ONLY and say nothing
# about the RP2350. Use this to check the tooling works; take real numbers
# on a board.
set -eu

ROOT="$(pwd)"
BUILD="${BENCH_BUILD_DIR:-/tmp/bench-build}"
RUN="$(mktemp -d /tmp/bench-run.XXXXXX)"
STATE="$RUN/.pico-hsm-emulation"

cmake -S "$ROOT" -B "$BUILD" -DENABLE_EMULATION=1 -D__FOR_CI=1 -DPICOKEYS_BENCHMARK=ON > "$RUN/configure.log" 2>&1
cmake --build "$BUILD" -j "$(nproc)" > "$RUN/build.log"

mkdir -p "$STATE/swtpm-state"
openssl rand -hex 32 > "$STATE/device-id"
export PICO_HSM_CI_DEVICE_ID="$(cat "$STATE/device-id")"
export PICO_NOVUS_PEER_KEY_FILE="$STATE/otp_peer_p256.bin"
export TPM2TOOLS_TCTI="swtpm:path=$RUN/swtpm.sock"
export PICO_NOVUS_TPM_PIN="123456"

pgrep -x pcscd > /dev/null || { /usr/sbin/pcscd; sleep 2; }
swtpm socket --tpm2 --tpmstate dir="$STATE/swtpm-state" \
    --server type=unixio,path="$RUN/swtpm.sock" \
    --ctrl type=unixio,path="$RUN/swtpm.sock.ctrl" \
    --flags startup-clear --daemon
sleep 1

(cd "$RUN" && "$BUILD/pico_hsm" > "$RUN/pico_hsm.log" 2>&1 &)
for _ in $(seq 1 100); do
    opensc-tool -an 2>/dev/null | grep -qi "3b:fe:18:00:00:81:31:fe:45" && break
    sleep 0.2
done

status=0
python3 "$ROOT/tools/bench.py" --rsa4096 --json "$RUN/bench.json" "$@" || status=$?
pkill -x pico_hsm || true
pkill -f "swtpm socket" || true
echo "Logs and bench.json in $RUN"
exit $status
