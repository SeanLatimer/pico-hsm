#!/bin/bash
# Builds this firmware and an older one as emulators and runs tests/rsakey.
# OLD_TREE must name a source tree whose firmware stores RSA keys as P || Q
# (format 1). Run from the repository root inside the tests/docker/bookworm
# image, with pypicohsm installed.
set -eu

ROOT="$(pwd)"
RUN="$(mktemp -d /tmp/rsakey-run.XXXXXX)"
STATE="$RUN/.pico-hsm-emulation"
: "${OLD_TREE:?set OLD_TREE to a source tree from before RSA key format 2}"

cmake -S "$ROOT" -B /tmp/rsakey-new -DENABLE_EMULATION=1 -D__FOR_CI=1 > "$RUN/configure.log"
cmake --build /tmp/rsakey-new -j "$(nproc)" > "$RUN/build.log"
cmake -S "$OLD_TREE" -B /tmp/rsakey-old -DENABLE_EMULATION=1 -D__FOR_CI=1 > "$RUN/configure-old.log"
cmake --build /tmp/rsakey-old -j "$(nproc)" > "$RUN/build-old.log"
export PICO_HSM_EMULATOR=/tmp/rsakey-new/pico_hsm PICO_HSM_EMULATOR_OLD=/tmp/rsakey-old/pico_hsm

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
python3 -m pytest tests/rsakey -v -p no:cacheprovider -W ignore::DeprecationWarning || status=$?
pkill -x pico_hsm || true
pkill -f "swtpm socket" || true
echo "Logs in $RUN"
exit $status
