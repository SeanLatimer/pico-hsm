#!/bin/bash
# Builds the emulator with the presence test hook and runs tests/presence.
# Run from the repository root inside the tests/docker/bookworm image, which
# provides pcscd, vsmartcard, swtpm and OpenSC. Needs pypicohsm, e.g. from
# the librekeys/pypicohsm and librekeys/pypicokey-mirror repositories.
set -eu

ROOT="$(pwd)"
BUILD="${PRESENCE_BUILD_DIR:-/tmp/presence-build}"
RUN="$(mktemp -d /tmp/presence-run.XXXXXX)"
STATE="$RUN/.pico-hsm-emulation"

cmake -S "$ROOT" -B "$BUILD" -DENABLE_EMULATION=1 -D__FOR_CI=1 -DHSM_PRESENCE_TEST_HOOK=1 > "$RUN/configure.log"
cmake --build "$BUILD" -j "$(nproc)" > "$RUN/build.log"

mkdir -p "$STATE/swtpm-state"
openssl rand -hex 32 > "$STATE/device-id"
export PICO_HSM_CI_DEVICE_ID="$(cat "$STATE/device-id")"
export PICO_NOVUS_PEER_KEY_FILE="$STATE/otp_peer_p256.bin"
export TPM2TOOLS_TCTI="swtpm:path=$RUN/swtpm.sock"
export PICO_NOVUS_TPM_PIN="123456"
export PICO_HSM_PRESENCE_CTRL="$RUN/presence.answer"
export PICO_HSM_PRESENCE_LOG="$RUN/presence.log"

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
python3 -m pytest tests/presence -v -p no:cacheprovider -W ignore::DeprecationWarning || status=$?
pkill -x pico_hsm || true
pkill -f "swtpm socket" || true
echo "Logs in $RUN"
exit $status
