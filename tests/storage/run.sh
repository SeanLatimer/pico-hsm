#!/bin/bash
# Builds this firmware and, from git, the firmware it replaces (OLD_REF, default
# rp2350/upstream-sync, the last with the old file system, with the SDK commit
# that ref records) as emulators, then runs
# tests/storage. Run from the repository root inside the tests/docker/bookworm
# image, with pypicohsm installed.
set -eu

ROOT="$(pwd)"
RUN="$(mktemp -d /tmp/storage-run.XXXXXX)"
STATE="$RUN/.pico-hsm-emulation"
OLD_REF="${OLD_REF:-rp2350/upstream-sync}"
OLD_TREE="${OLD_TREE:-/tmp/storage-old-tree}"
GIT="git -c safe.directory=*"

if [ ! -d "$OLD_TREE" ]; then
    mkdir -p "$OLD_TREE/pico-keys-sdk"
    $GIT -C "$ROOT" archive "$OLD_REF" | tar -x -C "$OLD_TREE"
    SDK_REF="$($GIT -C "$ROOT" rev-parse "$OLD_REF:pico-keys-sdk")"
    $GIT -C "$ROOT/pico-keys-sdk" archive "$SDK_REF" | tar -x -C "$OLD_TREE/pico-keys-sdk"
    # dependencies fetched into the SDK checkout, not tracked by it
    for d in mbedtls mlkem third-party tinycbor; do
        if [ -d "$ROOT/pico-keys-sdk/$d" ] && [ -z "$(ls -A "$OLD_TREE/pico-keys-sdk/$d" 2>/dev/null)" ]; then
            mkdir -p "$OLD_TREE/pico-keys-sdk/$d"
            cp -a "$ROOT/pico-keys-sdk/$d/." "$OLD_TREE/pico-keys-sdk/$d/"
        fi
    done
fi

cmake -S "$ROOT" -B /tmp/storage-new -DENABLE_EMULATION=1 -D__FOR_CI=1 > "$RUN/configure.log"
cmake --build /tmp/storage-new -j "$(nproc)" > "$RUN/build.log"
cmake -S "$OLD_TREE" -B /tmp/storage-old -DENABLE_EMULATION=1 -D__FOR_CI=1 > "$RUN/configure-old.log"
cmake --build /tmp/storage-old -j "$(nproc)" > "$RUN/build-old.log"
export PICO_HSM_EMULATOR=/tmp/storage-new/pico_hsm PICO_HSM_EMULATOR_OLD=/tmp/storage-old/pico_hsm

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
python3 -m pytest tests/storage -v -p no:cacheprovider -W ignore::DeprecationWarning || status=$?
pkill -x pico_hsm || true
pkill -f "swtpm socket" || true
echo "Logs in $RUN"
exit $status
