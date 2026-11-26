#!/bin/bash
# Builds the emulator with the counter test hook and runs tests/counters.
# Run from the repository root inside the tests/docker/bookworm image, which
# provides pcscd, vsmartcard, swtpm and pyscard. If OLD_TREE names a copy of
# the source from before the counter log, it is built too and the migration
# test runs against it.
set -eu

ROOT="$(pwd)"
BUILD="${COUNTER_BUILD_DIR:-/tmp/counter-build}"
RUN="$(mktemp -d /tmp/counter-run.XXXXXX)"
STATE="$RUN/.pico-hsm-emulation"

cmake -S "$ROOT" -B "$BUILD" -DENABLE_EMULATION=1 -D__FOR_CI=1 -DHSM_COUNTER_TEST_HOOK=1 > "$RUN/configure.log"
cmake --build "$BUILD" -j "$(nproc)" > "$RUN/build.log"
export PICO_HSM_EMULATOR="$BUILD/pico_hsm"
if [ -n "${OLD_TREE:-}" ]; then
    cmake -S "$OLD_TREE" -B /tmp/counter-build-old -DENABLE_EMULATION=1 -D__FOR_CI=1 > "$RUN/configure-old.log"
    cmake --build /tmp/counter-build-old -j "$(nproc)" > "$RUN/build-old.log"
    export PICO_HSM_EMULATOR_OLD=/tmp/counter-build-old/pico_hsm
fi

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

status=0
python3 -m pytest tests/counters -v -p no:cacheprovider -W ignore::DeprecationWarning || status=$?
pkill -x pico_hsm || true
pkill -f "swtpm socket" || true
echo "Logs in $RUN"
exit $status
