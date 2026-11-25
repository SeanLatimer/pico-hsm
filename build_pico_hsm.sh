#!/bin/bash
# Builds one UF2 per board profile in boards/*.cmake.
# Pass profile names to build only those: ./build_pico_hsm.sh tenstar_rp2350

VERSION_MAJOR="6"
VERSION_MINOR="6"
SUFFIX="${VERSION_MAJOR}.${VERSION_MINOR}"
#if ! [[ -z "${GITHUB_SHA}" ]]; then
#    SUFFIX="${SUFFIX}.${GITHUB_SHA}"
#fi

mkdir -p build_release
mkdir -p release
rm -rf -- release/*
cd build_release

PICO_SDK_PATH="${PICO_SDK_PATH:-../../pico-sdk}"
SECURE_BOOT_PKEY="${SECURE_BOOT_PKEY:-../../ec_private_key.pem}"

if [ $# -gt 0 ]; then
    boards=("$@")
else
    boards=()
    for f in ../boards/*.cmake; do
        boards+=("$(basename "$f" .cmake)")
    done
fi

for board_name in "${boards[@]}"
do
    rm -rf -- ./*
    PICO_SDK_PATH="${PICO_SDK_PATH}" cmake .. -DHSM_BOARD="$board_name" -DSECURE_BOOT_PKEY="${SECURE_BOOT_PKEY}" || exit 1
    make -j`nproc` || exit 1
    mv pico_hsm.uf2 "../release/pico_hsm_${board_name}-${SUFFIX}.uf2"
done
