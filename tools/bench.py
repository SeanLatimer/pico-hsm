#!/usr/bin/env python3
"""
Read the benchmark probes of a pico-hsm built with -DPICOKEYS_BENCHMARK=ON.

    python3 tools/bench.py                 # synthetic tests except RSA-4096
    python3 tools/bench.py --rsa4096       # include RSA-4096 (slow on device)
    python3 tools/bench.py --probes-only   # just dump what real commands recorded
    python3 tools/bench.py --json out.json

The synthetic tests run on the device with throwaway keys and random data;
nothing stored on the device is read. Probes in the real command paths
(key generation, key unwrap, RSA reconstruction, sign, decrypt, flash)
record whatever commands the host sent since the last reset, so a typical
session is: --reset, run the pytest suite or pkcs11-tool, then
--probes-only.

Timings from the emulator measure the host CPU and are labelled
EMULATOR-ONLY; they say nothing about the RP2350.

Needs pyscard.
"""

import argparse
import json
import struct
import sys

from smartcard.System import readers

INS_BENCHMARK = 0xBE
SC_HSM_AID = [0xE8, 0x2B, 0x06, 0x01, 0x04, 0x01, 0x81, 0xC3, 0x1F, 0x02, 0x01]

PROBE_NAMES = {
    1: "rsa_keygen", 2: "rsa_unwrap", 3: "rsa_reconstruct", 4: "rsa_sign",
    5: "rsa_decrypt", 6: "rsa_verify", 7: "ec_keygen", 8: "ec_unwrap",
    9: "ecdsa_sign", 10: "ecdsa_verify", 11: "ecdh", 12: "aes_cbc_enc",
    13: "aes_cbc_dec", 14: "aes_gcm_enc", 15: "sha256", 16: "sha512",
    17: "rng_fill", 18: "rng_hw64", 19: "flash_erase", 20: "flash_program",
    21: "flash_erase_program", 22: "apdu", 23: "rsa_priv_cold",
    24: "rsa_priv_mont", 25: "rsa_priv_warm",
}
# mbedtls_ecp_group_id values used as the param of EC probes
CURVES = {1: "secp192r1", 2: "secp224r1", 3: "secp256r1", 4: "secp384r1",
          5: "secp521r1", 6: "bp256r1", 7: "bp384r1", 8: "bp512r1",
          9: "curve25519", 10: "secp192k1", 11: "secp224k1", 12: "secp256k1",
          13: "curve448"}
EC_PROBES = {7, 8, 9, 10, 11}

TESTS = [(0x01, "sha"), (0x02, "aes"), (0x03, "rng"), (0x04, "ec"),
         (0x05, "rsa2048"), (0x06, "rsa3072")]
TEST_RSA4096 = (0x07, "rsa4096")
# where the first RSA-2048 private op's setup goes; run with --only rsasplit
TEST_RSA_SPLIT = (0x08, "rsasplit")


class Card:
    def __init__(self, reader_index):
        rs = readers()
        if not rs:
            sys.exit("no PC/SC reader found")
        self.conn = rs[reader_index].createConnection()
        self.conn.connect()
        self.apdu(0x00, 0xA4, 0x04, 0x00, SC_HSM_AID)

    def apdu(self, cla, ins, p1, p2, data=None, le=0):
        cmd = [cla, ins, p1, p2]
        if data:
            cmd += [len(data)] + list(data)
        cmd += [le]
        resp, sw1, sw2 = self.conn.transmit(cmd)
        while sw1 == 0x61:
            more, sw1, sw2 = self.conn.transmit([0x00, 0xC0, 0x00, 0x00, sw2])
            resp += more
        sw = (sw1 << 8) | sw2
        return bytes(resp), sw

    def bench(self, p1, p2=0):
        resp, sw = self.apdu(0x80, INS_BENCHMARK, p1, p2)
        if sw == 0x6D00:
            sys.exit("device has no benchmark command: build with -DPICOKEYS_BENCHMARK=ON")
        if sw != 0x9000:
            raise RuntimeError(f"benchmark P1={p1:02X} P2={p2:02X} failed: SW {sw:04X}")
        return resp


def read_info(card):
    r = card.bench(0x00)
    ver, platform, has_cycles, _, hz, count, dropped, per_page = struct.unpack(">BBBBIBIB", r[:14])
    return {"version": ver, "platform": "emulator" if platform == 1 else "device",
            "has_cycles": bool(has_cycles), "sys_hz": hz, "count": count,
            "dropped": dropped, "per_page": per_page}


def read_probes(card, info):
    out = []
    pages = (info["count"] + info["per_page"] - 1) // info["per_page"]
    for page in range(pages):
        r = card.bench(0x01, page)
        for off in range(0, len(r), 33):
            pid, param, count, total_us, min_us, max_us, cycles = struct.unpack(">BIIQIIQ", r[off:off + 33])
            name = PROBE_NAMES.get(pid, f"probe{pid}")
            if pid in EC_PROBES and param in CURVES:
                label = CURVES[param]
            elif pid == 22:
                label = f"INS {param:02X}"
            else:
                label = str(param)
            out.append({"probe": name, "param": label, "count": count,
                        "mean_us": total_us / count if count else 0,
                        "min_us": min_us, "max_us": max_us,
                        "mean_cycles": (cycles / count) if (count and info["has_cycles"] and cycles) else None})
    return out


def read_memory(card):
    r = card.bench(0x03)
    keys = ["heap_total", "heap_arena_peak", "heap_in_use", "core0_stack_total",
            "core0_stack_used", "core1_stack_total", "core1_stack_used"]
    return dict(zip(keys, struct.unpack(">7I", r[:28])))


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--reader", type=int, default=0)
    ap.add_argument("--reset", action="store_true", help="clear the probe table and exit")
    ap.add_argument("--probes-only", action="store_true")
    ap.add_argument("--rsa4096", action="store_true")
    ap.add_argument("--only", help="comma-separated test names to run, e.g. sha,aes,ec,rsa2048 "
                    "(RSA key generation is slow: rsa3072 can take about 10 minutes on an RP2350)")
    ap.add_argument("--json", help="also write the results to this file")
    args = ap.parse_args()

    card = Card(args.reader)
    if args.reset:
        card.bench(0x02)
        return

    if not args.probes_only:
        card.bench(0x02)
        tests = TESTS + ([TEST_RSA4096] if args.rsa4096 else [])
        if args.only:
            wanted = {n.strip() for n in args.only.split(",") if n.strip()}
            known = {name for _, name in TESTS + [TEST_RSA4096, TEST_RSA_SPLIT]}
            if wanted - known:
                sys.exit(f"unknown test(s): {', '.join(sorted(wanted - known))}")
            tests = [(tid, name) for tid, name in TESTS + [TEST_RSA4096, TEST_RSA_SPLIT] if name in wanted]
        for tid, name in tests:
            print(f"running {name}...", file=sys.stderr)
            card.bench(0x10, tid)

    info = read_info(card)
    probes = read_probes(card, info)
    memory = read_memory(card)

    banner = "EMULATOR-ONLY timings (host CPU, not RP2350)" if info["platform"] == "emulator" \
        else f"device, clk_sys {info['sys_hz'] / 1e6:.0f} MHz"
    print(f"# {banner}")
    if info["dropped"]:
        print(f"# {info['dropped']} samples dropped: probe table full")
    print(f"{'probe':<22}{'param':>11}{'n':>6}{'mean ms':>12}{'min ms':>10}{'max ms':>10}{'Mcycles':>10}")
    for p in probes:
        cyc = f"{p['mean_cycles'] / 1e6:.3f}" if p["mean_cycles"] else "-"
        print(f"{p['probe']:<22}{p['param']:>11}{p['count']:>6}{p['mean_us'] / 1000:>12.3f}"
              f"{p['min_us'] / 1000:>10.3f}{p['max_us'] / 1000:>10.3f}{cyc:>10}")
    print("# memory (bytes; stack figures are 0 on the emulator)")
    for k, v in memory.items():
        print(f"{k:<22}{v:>10}")

    if args.json:
        with open(args.json, "w") as f:
            json.dump({"info": info, "probes": probes, "memory": memory}, f, indent=2)


if __name__ == "__main__":
    main()
