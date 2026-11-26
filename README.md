# Pico HSM — seanlatimer fork (RP2350 boards)

> **This is a fork of [polhenarejos/pico-hsm](https://github.com/polhenarejos/pico-hsm)**,
> by way of [schmidtw/pico-hsm](https://github.com/schmidtw/pico-hsm).
> Branch `rp2350/upstream-sync` is upstream `0457d69` (SDK `325c0a9`) plus
> this fork's board configuration and physical-presence changes.
> `master` mirrors upstream; build from the branch, not from `master`.
>
> Devices built from this tree report USB manufacturer `seanlatimer/pico-hsm`.
> Nothing here needs the PicoKey App. Upstream's documentation follows below
> and still applies.

## Target hardware

Each supported board has a profile in [`boards/`](boards/), selected with
`-DHSM_BOARD=<name>`.

| Profile | Board | Flash | Status LED | Data partition |
|---|---|---|---|---|
| `waveshare_rp2350` | Waveshare RP2350A, e.g. RP2350-One | 2 MB / 4 MB (One: 4 MB) | WS2812 on GP16, RGB order (checked on an RP2350-One) | upstream table (to 4 MB, clamped to the chip) |
| `tenstar_rp2350` | TENSTAR RP2350-USB (RP2350A) | 16 MB | WS2812 on GP22, GRB order | `boards/tenstar_rp2350.pt.json`, about 15 MB |

All profiles build with `PICO_BOARD=pico2` and USB ID `20A0:4230`
(Nitrokey HSM). On both boards the BOOT button is the standard BOOTSEL
button, which the firmware reads as the presence button.

The TENSTAR values (GP22, GRB, 16 MB, BOOTSEL wiring) come from the RS-Key
project's board preset and issue reports, not from a vendor schematic. Its
crystal start-up time and flash clock are unknown; the profile uses the
`pico2` defaults for both. Confirm a cold plug-in boots reliably.

The USB ID is deliberate. `libccid` resolves readers against the **stock**
`ifd-ccid.bundle/Contents/Info.plist` only — it ignores the bundle it was
loaded from — so a supplementary CCID bundle can never register a new
VID/PID. Any other ID means patching `pcsc-lite-ccid` on every host.

## Prerequisites

You need an Arm GNU toolchain (`arm-none-eabi-gcc`), CMake 3.13 or later,
Ninja or Make, Git and Python 3. The Pico SDK is a separate checkout and is
**not** vendored here. Only its `tinyusb` and `mbedtls` submodules are
needed:

```sh
git clone -b 2.2.0 --depth 1 https://github.com/raspberrypi/pico-sdk.git
git -C pico-sdk submodule update --init --depth 1 lib/tinyusb lib/mbedtls
```

Pin `2.2.0`; that is the version this branch is built against. It is also
the minimum for RP2350 A4 silicon.

On Fedora: `sudo dnf install -y arm-none-eabi-gcc-cs arm-none-eabi-gcc-cs-c++
arm-none-eabi-newlib arm-none-eabi-binutils-cs cmake make git python3`.

On Windows, unpack the Arm GNU Toolchain zip from developer.arm.com
anywhere and point `PICO_TOOLCHAIN_PATH` at its `bin` folder. The build
compiles `picotool` with a native compiler, so one must be on `PATH`
(llvm-mingw works). It was built here with Arm GNU Toolchain 15.2.Rel1,
CMake 4.3 and Ninja 1.13.

The first configure needs network access: `cmake` fetches `picotool`, and
the SDK fetches `mbedtls` 3.6.7, `tinycbor`, `cJSON` and `libcvc` into
`pico-keys-sdk/third-party/`. `libcvc` is fetched from its `main` branch,
so that dependency is not pinned to a commit.

## Build

```sh
git clone --recursive -b rp2350/upstream-sync \
    https://github.com/seanlatimer/pico-hsm.git
cd pico-hsm

PICO_SDK_PATH=../pico-sdk cmake -S . -B build-tenstar -G Ninja -DHSM_BOARD=tenstar_rp2350
cmake --build build-tenstar
```

The image is `build-tenstar/pico_hsm.uf2`. In a shell without `VAR=value`
prefixes (PowerShell, Nushell), set `PICO_SDK_PATH` and, on Windows,
`PICO_TOOLCHAIN_PATH` as environment variables first, then run the two
`cmake` commands on their own.

On Windows the Arm `ranlib` sometimes fails with `unable to copy file
'libmbedtls.a'; reason: Invalid argument`. Something briefly holds the
file, typically antivirus. Running `cmake --build` again continues.

`./build_pico_hsm.sh` builds every profile into `release/` with Make; give
it profile names to build only those.

Use a fresh build directory per board. CMake caches values from earlier
runs, and a profile never overrides a value that is already set.

### Board profiles and options

A profile is a short CMake file that sets the options below with
`board_default(NAME value)`. A `-D` on the command line overrides it, so
`-DHSM_BOARD=tenstar_rp2350 -DLED_BRIGHTNESS=8` works. For a new board,
copy an existing profile into `boards/`, or keep it outside the tree and
pass its path: `-DHSM_BOARD=/path/to/myboard.cmake`.

| Option | Purpose | Default |
|---|---|---|
| `PICO_BOARD` | Pico SDK board; `pico2` for RP2350A. A wrong value gives an incompatible UF2 family | `pico` without a profile |
| `VIDPID` | `NitroHSM` = `20A0:4230`, the only ID stock `libccid` recognises | `None` |
| `WS2812_PIN` | Selects the WS2812 driver and its GPIO. Without it the firmware drives GP25 | unset |
| `LED_ORDER` | `RGB`, `RBG`, `GRB`, `GBR`, `BRG` or `BGR`. Wrong order swaps colours | `GRB` |
| `LED_BRIGHTNESS` | 0–15 | 15 |
| `UP_BTN_TIMEOUT` | Seconds to wait for a BOOT press (1–60). A floor: a smaller value in the host-writable PHY record is ignored | unset |
| `FORCE_BUTTON_WAIT` | Never treat a zero timeout as a press; a zero timeout waits 30 s instead | `ON` |
| `REQUIRE_PRESENCE` | Require a press for private-key use unless the host opts out | `ON` |
| `VENDOR_SECURE_BOOT` | Keep the rescue command that enables secure boot with the **upstream vendor's** key | `OFF` |
| `DEVICE_MANUFACTURER` | USB and PKCS#15 manufacturer string, at most 31 characters | `seanlatimer/pico-hsm` |
| `PICOKEYS_PARTITION_TABLE` | RP2350 partition table JSON; the data partition bounds the filesystem | `pico-keys-sdk/config/rp2350/pt.json` |
| `SECURE_BOOT_PKEY` | PEM key to sign the image with | unset |

LED order, brightness, LED GPIO and the button timeout are build-time
*defaults*. A value stored in the device's PHY record (`EF_PHY`) takes
precedence, except that a stored button timeout below `UP_BTN_TIMEOUT`
is raised to it.

**Never pass `-DCMAKE_C_FLAGS`.** It replaces the Pico SDK toolchain's
architecture flags and the build fails deep inside the SDK with a
misleading spin-lock error.

Confirm the options reached the compiler:

```sh
grep -o -E 'PICOKEYS_DEFAULT_[A-Z_]+=[^ ]+|PICO_DEFAULT_WS2812_PIN=[0-9]+' build-tenstar/build.ninja | sort -u
```

### Flash layout

On RP2350 the firmware finds its filesystem through the partition table
embedded in the image, clamped to the flash size it reads over JEDEC at
boot. Upstream's table:

| Partition | Range | Bootloader access |
|---|---|---|
| 0 Firmware | 0 – 1024K | read/write |
| 2 Binding | 1024K – 1032K | write only |
| 1 Data | 1032K – 4096K | **read** |

On a 2 MB chip the data partition is clamped to the chip. On the 16 MB
TENSTAR it would leave 12 MB unused, so that profile uses its own table
with data from `0x102000` to `0xFFF000`. The last sector stays outside every
partition because picotool's RP2350-E10 workaround writes there. The
firmware keeps the last two sectors of the data partition for itself.

**Choose the table before provisioning.** The filesystem is anchored at
the end of the data partition, so a device provisioned under one table
sees an empty filesystem under another. Restore keys from a DKEK backup if
that happens.

## Flash

Hold **BOOT** while plugging the board in. It mounts as a drive named
`RP2350`; copy `pico_hsm.uf2` onto it. On Linux:

```sh
cp build-tenstar/pico_hsm.uf2 /run/media/$USER/RP2350/ && sync
```

The board reboots itself. A copy error at the end is normal — the device
disconnects mid-write by design. Verify:

```sh
lsusb | grep 20a0:4230
opensc-tool -l            # "Nitrokey Nitrokey HSM ... "
```

**Always confirm the board is running *your* build before testing anything:**

```sh
lsusb -d 20a0:4230 -v 2>/dev/null | grep iManufacturer
```

It must report `seanlatimer/pico-hsm` (or your `DEVICE_MANUFACTURER`). A
stock image says `Pol Henarejos`.

A normal UF2 only rewrites the firmware partition; the data partition
survives, so **a reflashed device still holds its previous keys and PINs.**
Checked on a Waveshare RP2350-One on 2026-11-26: after rewriting the same
UF2, the device key, a generated key and both PIN counters were unchanged.

## Physical presence

Upstream requires a button press only for a few operations, and only when
the host has set `HSM_OPT_BOOTSEL_BUTTON` in `EF_DEVOPS`. Since INITIALIZE
rewrites `EF_DEVOPS` from APDU tag `0x80`, any host could clear that bit
and then wipe the device. Upstream also treats a button timeout of 0 (no
PHY record) as "already pressed". This fork closes all three gaps.

### How you interact with it

**Send the command, then press BOOT when the LED turns yellow.** Yellow
means the device is waiting for you. Nothing happens without the press:
after the timeout the command is refused (`6982` for HSM commands, `6985`
for rescue commands) and the device is unchanged. Checks run *before*
anything is written, so a refusal never leaves half-finished state.

The timeout is the larger of `UP_BTN_TIMEOUT` and the PHY record's value.
With neither set, `FORCE_BUTTON_WAIT` makes it 30 s.

### Two layers, deliberately different

**Destructive commands — always gated, cannot be turned off.** Compiled in
and independent of `EF_DEVOPS`, so no host can disable them:

| INS | Command |
|---|---|
| `50` | INITIALIZE — erases every key and file |
| `E4` | DELETE_FILE — deletes keys and certificates (see below) |
| `46` / `48` | KEYPAIR_GEN / KEY_GEN — overwrite an existing key id (see below) |
| `74` | UNWRAP — can overwrite a key id (see below) |
| `52` P1=3,4 | KEY_DOMAIN delete / reset shares — discards the DKEK |
| `D7` | UPDATE_EF — overwriting an existing file (see below) |
| `24` / `2C` | CHANGE_PIN / RESET_RETRY — credential changes |
| `1F` (rescue) | REBOOT_BOOTSEL |
| `1C` P1=1 (rescue) | PHY write — LED, VID/PID, button timeout, USB interfaces |

**One press per action.** OpenSC never edits a file in place. Generating
a key sends KEYPAIR_GEN, then deletes the key's certificate file, rewrites
it in pieces and writes the key's description: nine gated commands.
Importing a 4 KB certificate deletes the old file and writes the new one in
about 30 pieces. So a press approves what the action is about, for the rest
of the session:

- A press for a key (KEYPAIR_GEN, KEY_GEN, UNWRAP), or for deleting or
  overwriting one of its files, approves that key's files: the key, its
  description (`C4`), its certificate (`CE`) and certificate description
  (`C8`). The device key (id 0) is never approved this way.
- A press for any other existing file approves that file.
- Creating a PKCS#15 object file (descriptions, certificates, data
  objects) needs no press, and approves only that file, so its remaining
  pieces go through. Creating a key's certificate does not approve the key:
  deleting the key still asks. The firmware's own files always ask.
- Approvals end with the session: when the applet is selected again or
  unloaded, and after INITIALIZE.

Another key's files, and anything not covered above, still ask. Generating
a key and importing a certificate each cost one press. Checked on a
Waveshare RP2350-One (2026-11-26) with `pkcs11-tool`: generating an EC key
took one press (four or five before this change), and importing a 3.9 KB
certificate in a new session took one press and read back identical. The
import took 44 s, nearly all of it flash writes: every piece is committed
separately.

The rescue-applet checks are upstream's. This fork makes them real by
defining `FORCE_BUTTON_WAIT`. `1F` matters more than it looks: it drops
the device into the UF2 bootloader, from which arbitrary firmware can be
written over USB with no further authentication.

**Private-key use — gated by default, host can opt out.** With
`REQUIRE_PRESENCE=ON` (the default) every signature, decryption and key
derivation needs a press. This is the upstream `HSM_OPT_BOOTSEL_BUTTON`
check with its sense inverted: the bit now *disables* the requirement
rather than enabling it, so a device that has never been configured is
protected rather than exposed.

To opt out, set the bit during initialize:

```python
h.initialize(pin=..., sopin=..., options=0x0101)   # 0x0100 disables presence
```

Note `EF_DEVOPS` is rewritten by every INITIALIZE, so an opt-out must be
repeated each time the device is provisioned. Not asking for it is what
gives you the secure state.

The firmware's own use of the device key (signing the CVC that INITIALIZE
and KEYPAIR_GEN return, secure-messaging key agreement) does not ask for a
second press. Each of those commands asks exactly once.

`tests/presence` checks this gating against the emulator, using a test-only
stand-in for the button (see [Tests](#tests)). On a Waveshare RP2350-One
(2026-11-26), INITIALIZE, KEYPAIR_GEN, the UPDATE_EF writes that follow key
generation, and the rescue REBOOT_BOOTSEL each waited for a press and went
ahead after one; without a press, REBOOT_BOOTSEL was refused after the 15 s
timeout. Signing with presence required has not been tried on hardware yet.

### Consequences worth accepting on purpose

- Recovery needs physical access. A device in another location cannot be
  reinitialised, unblocked or re-PINned remotely.
- Every key you generate — the root, and each intermediate — costs a press.
- A host holding the PIN can create new descriptions, certificates and data
  objects without a press, for example a certificate for a key that has
  none. Replacing or deleting anything that already exists still asks.
- Read-only operations are untouched: `sc-hsm-tool` status, `LIST_KEYS`,
  `SELECT_FILE`, `READ_BINARY` and PIN verification need no press.

## Provisioning

`sc-hsm-tool --initialize` works on a new device. On a device that has
been used with other firmware, initialising with an unchanged PIN recovers
the old MKEK and keeps the existing device key. Upstream now regenerates
that key when it cannot be parsed (`cmd_initialize.c`, `recreate_dev_key`),
which removes the `CKR_GENERAL_ERROR` / SW `6400` failure the previous
version of this fork worked around.

If key generation still fails after initialising, break MKEK recovery by
initialising twice, with different PINs the first time. Both the user PIN
and the SO-PIN must differ, since recovering either one keeps the old key.
This fallback was verified on the v6.6 base, not on this branch:

```sh
sc-hsm-tool --initialize --so-pin 00112233445566AA --pin 999111 --dkek-shares 1
sc-hsm-tool --initialize --so-pin "$SOPIN" --pin "$USERPIN" --dkek-shares 1
```

SO-PIN is exactly 16 hex characters; the user PIN is 6–15 characters.
Power-cycle the board afterwards. Then verify:

```sh
pkcs11-tool --login --pin "$USERPIN" --keypairgen \
    --key-type EC:secp384r1 --id 05 --label test
```

Delete the test key when done.

## Configuring a device without the PicoKey App

The firmware has no licence check. Everything the app configures is
reachable another way:

| Task | How |
|---|---|
| LED pin, order, brightness, button timeout, VID/PID | Build options above, or a PHY write through the rescue applet (`80 1C 01`, needs a press). `pypicokey-mirror` writes PHY records but cannot set LED order |
| PIN, SO-PIN, DKEK, keys, certificates | OpenSC (`sc-hsm-tool`, `pkcs11-tool`), or `pypicohsm` |
| Firmware update | UF2 copy or `picotool load` from BOOTSEL; rescue `80 1F 01` reboots into BOOTSEL (needs a press) |
| Secure boot with your own key | `picotool` |

`tools/pico-hsm-tool.py phy` does not work against this firmware: it sends
`80 64 1B`, and `cmd_extras.c` has no handler for that subcommand.

## Python tooling

`pypicohsm` and `pypicokey` were removed from PyPI and from upstream's
GitHub. Mirrors exist under the [LibreKeys](https://github.com/librekeys)
org (`pypicohsm`, `pypicokey-mirror`, `pycvc`). Install with
`--system-site-packages` to reuse a distro `pyscard`, since building it
needs `pcsc-lite-devel`.

`PicoHSM()` defaults to PIN `648219` — always pass `PicoHSM(pin=...)`, or
constructing it burns a user-PIN retry.

`pypicohsm`'s `initialize()` POSTs the device public key to
`https://www.picokeys.com/pico/pico-hsm/cvc/` to obtain a signed
certificate chain. Pass `no_dev_cert=True` to skip it; the firmware writes
a self-signed chain itself. Use `pycvc` if you want a chain you control.

## Tests

All suites run against the emulator build (`-DENABLE_EMULATION=1`) inside
the Docker image under `tests/docker/bookworm`. They need `pypicohsm` and
`pypicokey` from the LibreKeys mirrors. The emulator is the firmware built
as a Linux program: it tests command logic, not RP2350 hardware, timing or
the button.

- **C unit tests:** `ctest` in the emulator build directory.
- **pytest suite** (`tests/pico-hsm`) and **OpenSC PKCS#11 scripts**
  (`tests/scripts/pkcs11.sh`). Upstream's CI starts these from a
  pre-provisioned device image encrypted with a CI secret. Without that
  secret, provision a fresh emulated device yourself, as upstream's
  `tests/prepare-memory-in-docker.sh` does. The mirrored `pypicohsm`
  requests a device certificate from picokeys.com unless `initialize()` is
  given `no_dev_cert=True`; that service no longer answers. Provisioned
  that way, 19 tests fail identically on this branch and on unmodified
  upstream: `test_termca`, the public-key authentication and XKEK tests,
  and one test each in `test_011` and `test_013`. They appear to need the
  PKI-issued device chain that upstream's CI image carries.
- **Presence gates** (`tests/presence`): `tests/presence/run.sh` builds the
  emulator with `-DHSM_PRESENCE_TEST_HOOK=1`, which replaces the button
  with a scripted answer per request, and checks every gated command,
  including that refused commands leave state unchanged. The hook is
  refused outside emulator builds.
- **PIN retry counters** (`tests/counters`): `tests/counters/run.sh` builds
  the emulator with `-DHSM_COUNTER_TEST_HOOK=1` (power-cut points, and 24
  events per log epoch so rollovers come quickly). Each test runs its own
  emulator and restarts it on the same flash: counts survive restarts, a
  power cut after the attempt is recorded costs the try, a blocked PIN
  writes nothing, rollovers carry counts, torn bytes are sealed, and
  INITIALIZE starts a new epoch. With `OLD_TREE` set to a source tree from
  before the log, it also checks migration from the old counter files.

## Changes from upstream

| Repo | Change |
|---|---|
| hsm | Board profiles in `boards/`, selected with `HSM_BOARD`; TENSTAR profile with a 16 MB partition table |
| hsm | `WS2812_PIN`, `LED_ORDER` (all six orders), `LED_BRIGHTNESS`, `UP_BTN_TIMEOUT` build options |
| hsm | Physical presence required for destructive commands, independent of `EF_DEVOPS` |
| hsm | A press approves a key's files, or one file, for the session: one press per OpenSC action |
| sdk, hsm | PIN retry counters in an append-only log: the attempt is in flash before the PIN is compared, no erase per login |
| hsm | Presence for private-key use defaults to on; `HSM_OPT_BOOTSEL_BUTTON` now opts *out* |
| hsm | Presence requests carry the configured timeout; `FORCE_BUTTON_WAIT` on by default |
| hsm | Vendor-key secure-boot command compiled out by default (`VENDOR_SECURE_BOOT`) |
| hsm | The firmware's own device-key use does not ask for a second press |
| tests | Emulator presence-gate tests (`tests/presence`, `HSM_PRESENCE_TEST_HOOK`) |
| hsm | `DEVICE_MANUFACTURER` sets the USB and PKCS#15 manufacturer |
| sdk | Build-time fallbacks for LED order and brightness, read when `EF_PHY` has no value |
| sdk | `PICOKEYS_DEFAULT_UP_BTN` is a floor on the button timeout |
| sdk | `PICOKEYS_USB_MANUFACTURER`, `PICOKEYS_PARTITION_TABLE`, `PICOKEYS_DISABLE_VENDOR_SECURE_BOOT` |
| sdk | RP2350 boot-key slot bounded to 0–3 (upstream accepted 0–5) |
| sdk | Random bytes are cleared from the RNG pool once handed out |
| sdk | `PICOKEYS_RP2350_HW_SHA256=OFF` builds software SHA-256 on RP2350 |
| sdk | Third-party dependencies pinned to commit SHAs and verified on configure |
| sdk | Build date fixed to the commit date, local paths mapped out (`PICOKEYS_REPRODUCIBLE`) |
| hsm, sdk | Benchmark builds (`PICOKEYS_BENCHMARK`, off by default): probes, `80 BE` APDU, `tools/bench.py` |

The product string stays `Pico Key`: interface descriptors are composed as
`<product> <interface>`, so changing it would rename the CCID interface and
pcscd's reader name.

---

# Pico HSM
This project aims to transform a Raspberry Pi Pico or ESP32 microcontroller into a Hardware Security Module (HSM). The modified Pico or ESP32 board will be capable of generating and storing private keys, performing AES encryption or decryption, and signing data without exposing the private key. Specifically, the private key remains securely on the board and cannot be retrieved since it is encrypted within the flash memory.

## Capabilities
### > Key generation and encrypted storage
Private and secret keys are secured using a master AES 256 key (MKEK). The MKEK is encrypted with a hashed and salted version of the PIN.
**No private/secret keys, DKEK or PIN are stored in plain text ever. Never.**

### > RSA Key Generation (1024 to 4096 Bits)
RSA key generation is supported for 1024, 2048, 3072, and 4096 bits. Private keys never leave the device.

### > ECDSA Key Generation (192 to 521 Bits)
ECDSA key generation supports various curves from 192 to 521 bits.

### > ECC Curves
Supported ECC curves include secp192r1, secp256r1, secp384r1, secp521r1, brainpoolP256r1, brainpoolP384r1, brainpoolP512r1, secp192k1 (insecure), secp256k1, Curve25519, and Curve448.

### > SHA Digests
ECDSA and RSA signatures can be combined with SHA-1, SHA-224, SHA-256, SHA-384, and SHA-512 digests.

### > Multiple RSA Signature Algorithms
Supported RSA signature algorithms include RSA-PSS, RSA-PKCS, and raw RSA signatures.

### > ECDSA Signatures
ECDSA signatures can be raw or pre-hashed.

### > ECDH Key Derivation
Supports the ECDH algorithm for calculating shared secrets.

### > EC Private Key Derivation
Allows ECDSA key derivation.

### > RSA Decryption
Supports RSA-OEP and RSA-X.509 decryption.

### > AES Key Generation
Supports AES key generation with keys of 128, 192, and 256 bits.

### > AES-CBC Encryption/Decryption
Performs AES-CBC encryption and decryption.

### > Advanced AES Modes
Supports AES encryption and decryption in ECB, CBC, CFB, OFB, XTS, CTR, GCM, and CCM modes, with customizable IV/nonce and additional authenticated data (AAD).[^4]

### > AES Key Generation (128, 192, 256, 512 Bits)
Supports AES key generation up to 512 bits, useful for AES XTS where two 256-bit keys are concatenated.

### > CMAC
Supports AES-CMAC authentication.[^1]

### > AES Secret Key Derivation
Supports AES secret key derivation.[^1]

### > PIN Authorization
Private and secret keys require prior PIN authentication. Supports alphanumeric PINs.

### > PKCS11 Compliant Interface
Interfacing with the PKCS11 standard is supported.

### > Hardware Random Number Generator (HRNG)
Contains an HRNG designed for maximum entropy.

### > Device Key Encryption Key (DKEK) Shares
Supports importing DKEK shares to wrap, unwrap, and encrypt keys.

### > DKEK n-of-m Threshold Scheme
Supports an n-of-m threshold scheme to prevent outages when a DKEK custodian is unavailable.

### > USB/CCID Support
Full USB CCID stack for communication with the host via OpenSC and PCSC, allowing the use of frontend applications like OpenSSL via the PKCS11 module.

### > Extended APDU Support
Supports extended APDU packets, allowing up to 65535 bytes.

### > CV Certificates
Handles CVC certificates and requests to minimize internal certificate storage.

### > Attestation
Each generated key is attached to a certificate signed by an external PKI, ensuring the key was generated by the specific device.

### > Import External Keys and Certificates
Allows importing private keys and certificates via WKY or PKCS#12 files.[^2][^3]

### > Transport PIN
Allows a transport PIN for provisioning, ensuring the device has not been tampered with during transportation.[^2]

### > Press-to-Confirm Button
Uses the BOOTSEL button to confirm operations with private/secret keys, providing a 15-second window to confirm the operation to protect against unauthorized use.

### > Store and Retrieve Binary Data
Allows the storage of arbitrary binary data files.

### > Real-Time Clock (RTC)
Includes an RTC with external date and time setting and retrieval.

### > Secure Messaging
Supports secure channels to encrypt data packets between the host and device, preventing man-in-the-middle attacks.

### > Session PIN
A specific session PIN can be set during session opening to avoid systematic PIN usage.

### > PKI CVCert Remote Issuing for Secure Messaging
Secure channel messages are secured with a certificate issued by an external PKI.

### > Multiple Key Domains
Supports separate key domains protected by independent DKEKs, allowing different keys in different domains.

### > Key Usage Counter
Tracks and limits the usage of private/secret keys, disabling keys once their usage counter reaches zero.

### > Public Key Authentication (PKA)
Supports PKA for enhanced security, requiring a secondary device for authentication using a challenge-response mechanism.

### > Secure Lock
Adds an extra layer of security by locking the Pico HSM to a specific computer using a private key.

### > ChaCha20-Poly1305
Supports the ChaCha20-Poly1305 encryption algorithm for secure data encryption.[^4]

### > X25519 and X448
Supports DH X25519 and X448 for key agreement, though these cannot be used for signing.

### > Key Derivation Functions
Supports HKDF, PBKDF2, and X963-KDF for symmetric key derivation.

### > HMAC
Supports HMAC generation with SHA digest algorithms.

### > CMAC
Supports CMAC with AES for keys of 128, 192, and 256 bits.

### > XKEK
Supports an advanced key sharing scheme (XKEK) for securely wrapping and unwrapping keys within authorized domains.

### > Master Key Encryption Key (MKEK)
Uses an MKEK to securely store all keys, encrypted with an ephemeral key derived from the hashed PIN.

### > Hierarchical Deterministic Key Generation
Supports BIP32 for asymmetric key derivation and SLIP10 for symmetric key derivation, enabling crypto wallet deployment with infinite key generation. Supports NIST 256 and Koblitz 256 curves for master key generation.[^4]

### > One Time Programming (OTP) Storage
The OTP securely stores the MKEK (Master Key Encryption Key) and Device Key permanently, making it inaccessible from external interfaces. This ensures that the key is protected against unauthorized access and tampering.

### > Secure Boot
Secure Boot ensures only authenticated firmware can run on the device, verifying each firmware’s digital signature to block unauthorized code.

### > Secure Lock
Secure Lock restricts the device to the manufacturer’s firmware only, locking out debug access and preventing any further boot key installations.

### > Rescue Interface
 A built-in rescue interface allows recovery of the device if it becomes unresponsive or undetectable. This feature provides a way to restore the device to operational status without compromising security.

### > LED Customization
 The LED can be customized to reflect device status and user preferences, offering flexible color and brightness options for an enhanced user experience.

[^1]: PKCS11 modules (`pkcs11-tool` and `sc-tool`) do not support CMAC and key derivation. It must be processed through raw APDU command (`opensc-tool -s`).
[^2]: Available via SCS3 tool. See [SCS3](/doc/scs3.md "SCS3") for more information.
[^3]: Imports are available only if the Pico HSM is previously initialized with a DKEK and DKEK shares are available during the import process.
[^4]: Available by using PicoHSM python tool.

### > ESP32-S3 support
Pico HSM also supports ESP32-S3 boards, which add secure storage, flash encryption and secure boot.

### > Dynamic VID/PID
Supports setting VID & PID on-the-fly. U

### > Rescue Pico HSM
Pico HSM Tool implements a new CCID stack to rescue the Pico HSM in case it has wrong VID/PID values and it is not recognized by the OS.

## Security considerations
All secret keys (both asymmetric and symmetric) are encrypted and stored in the flash memory. The MKEK, a 256-bit AES key, is used to protect these private and secret keys. Keys are held in RAM only during signature and decryption operations, and are loaded and cleared each time to avoid potential security vulnerabilities.

The MKEK itself is encrypted using a doubly salted and hashed PIN, and the PIN is hashed in memory during sessions. This ensures that the PIN is never stored in plaintext, neither in flash memory nor in RAM. However, if no secure channel is used, the PIN may be transmitted in plaintext from the host to the HSM.

DKEKs are used during the export and import of private/secret keys and are part of a Key Domain. A Key Domain is a set of secret/private keys that share the same DKEK. These are also shared by the custodians and are not specific to Pico HSM. Therefore, if a key does not belong to a Key Domain (and thus lacks a DKEK), it cannot be exported.

In the event that the Pico is stolen, the private and secret key contents cannot be accessed without the PIN, even if the flash memory is dumped.

### RP2350 and ESP32-S3
RP2350 and ESP32-S3 microcontrollers are equipped with advanced security features, including Secure Boot and Secure Lock, ensuring that firmware integrity and authenticity are tightly controlled. Both devices support the storage of the Master Key Encryption Key (MKEK) in an OTP (One-Time Programmable) memory region, making it permanently inaccessible for external access or tampering. This secure, non-volatile region guarantees that critical security keys are embedded into the hardware, preventing unauthorized access and supporting robust defenses against code injection or firmware modification. Together, Secure Boot and Secure Lock enforce firmware authentication, while the MKEK in OTP memory solidifies the foundation for secure operations.

## Download
**If you own an ESP32-S3 board, go to [ESP32 Flasher](https://www.picokeys.com/esp32-flasher/) for flashing your Pico HSM.**

If you own a Raspberry Pico (RP2040 or RP2350), go to [Download page](https://www.picokeys.com/getting-started/). If your board is mounted with the RP2040, then select Pico. If your board is mounted with the RP2350 or RP2354, select Pico2.

UF2 files are shiped with a VID/PID granted by RaspberryPi (2E8A:10FD). If you plan to use it with OpenSC or similar tools, you should modify Info.plist of CCID driver to add these VID/PID or use the [PicoKey App](https://www.picokeys.com/picokeyapp/ "PicoKey App").

You can use whatever VID/PID for internal purposes, but remember that you are not authorized to distribute the binary with a VID/PID that you do not own.

Note that the [PicoKey App](https://www.picokeys.com/picokeyapp/ "PicoKey App") is the most recommended.

## Build for Raspberry Pico
Before building, ensure you have installed the toolchain for the Pico and the Pico SDK is properly located in your drive.

```
git clone https://github.com/polhenarejos/pico-hsm
cd pico-hsm
git submodule update --init --recursive
mkdir build
cd build
PICO_SDK_PATH=/path/to/pico-sdk cmake .. -DPICO_BOARD=board_type -DUSB_VID=0x1234 -DUSB_PID=0x5678
make
```
Note that `PICO_BOARD`, `USB_VID` and `USB_PID` are optional. If not provided, `pico` board and VID/PID `FEFF:FCFD` will be used.

Additionally, you can pass the `VIDPID=value` parameter to build the firmware with a known VID/PID. The supported values are:

- `NitroHSM`
- `NitroFIDO2`
- `NitroStart`
- `NitroPro`
- `Nitro3`
- `Yubikey5`
- `YubikeyNeo`
- `YubiHSM`
- `Gnuk`
- `GnuPG`

After running `make`, the binary file `pico_hsm.uf2` will be generated. To load this onto your Pico board:

1. Put the Pico board into loading mode by holding the `BOOTSEL` button while plugging it in.
2. Copy the `pico_hsm.uf2` file to the new USB mass storage device that appears.
3. Once the file is copied, the Pico mass storage device will automatically disconnect, and the Pico board will reset with the new firmware.
4. A blinking LED will indicate that the device is ready to work.

### Docker
Independent from your Linux distribution or when using another OS that supports Docker, you could build a specific pico-hsm version in a Linux container.

```
sudo docker build \
    --build-arg VERSION_PICO_SDK=2.0.0 \
    --build-arg VERSION_MAJOR=5 \
    --build-arg VERSION_MINOR=0 \
    --build-arg PICO_BOARD=waveshare_rp2040_zero \
    --build-arg USB_VID=0xfeff \
    --build-arg USB_PID=0xfcfd \
    -t pico-hsm-builder .

sudo docker run \
    --name mybuild \
    -it pico-hsm-builder \
    ls -l /home/builduser/pico-hsm/build_release/pico_hsm.uf2

sudo docker cp mybuild:/home/builduser/pico-hsm/build_release/pico_hsm.uf2 .

sudo docker rm mybuild
```

## Usage
The firmware uploaded to the Pico contains a reader and a virtual smart card, similar to having a physical reader with an inserted SIM card. We recommend using [OpenSC](http://github.com/opensc/opensc/ "OpenSC") to communicate with the reader. If OpenSC is not installed, you can download and build it or install the binaries for your system.

To ensure that the Pico is detected as an HSM, use the following command:
```sh
opensc-tool -an
```
It should return a text similar to:
```sh
Using reader with a card: Free Software Initiative of Japan Gnuk
3b:fe:18:00:00:81:31:fe:45:80:31:81:54:48:53:4d:31:73:80:21:40:81:07:fa
SmartCard-HSM
```
The name of the reader may vary if you modified the VID/PID.

For further details and operations, refer to the following documentation:

- Initialization and Asymmetric Operations [doc/usage.md](/doc/usage.md)
- Signing and Verification Operations [doc/sign-verify.md](/doc/sign-verify.md)
- Asymmetric Encryption and Decryption [doc/asymmetric-ciphering.md](/doc/asymmetric-ciphering.md)
- Backup, Restore, and DKEK Share Management [doc/backup-and-restore.md](/doc/backup-and-restore.md)
- AES Key Generation, Encryption, and Decryption [doc/aes.md](/doc/aes.md)
- 4096 Bits RSA Support [doc/scs3.md](/doc/scs3.md)
- Storing and Retrieving Arbitrary Data [doc/store_data.md](/doc/store_data.md)
- Extra Options (e.g., set/get real datetime, enable/disable press-to-confirm button [doc/extra_command.md](/doc/extra_command.md)
- Public Key Authentication [doc/public_key_authentication.md](/doc/public_key_authentication.md)

## Operation time
### Keypair generation
Generating EC keys is almost instant. RSA keypair generation takes some time, specially for `3072` and `4096` bits.

| RSA key length (bits) | Average time (seconds) |
| :---: | :---: |
| 1024 | 16 |
| 2048 | 124 |
| 3072 | 600 |
| 4096 | ~1000 |

### Signature and decrypt
| RSA key length (bits) | Average time (seconds) |
| :---: | :---: |
| 1024 | 1 |
| 2048 | 3 |
| 3072 | 7 |
| 4096 | 15 |

## Press-to-confirm button
The Raspberry Pico includes a BOOTSEL button used for loading firmware initially. Once the Pico HSM firmware is running, this button can be repurposed for additional functionalities. Specifically, the Pico HSM utilizes this button to confirm private and secret operations, a feature that is optional but highly recommended for enhanced security.

When enabled, each time a private or secret key operation is initiated, the Pico HSM enters a waiting state where it awaits user confirmation by pressing the BOOTSEL button. During this waiting period, the Pico HSM's LED remains mostly illuminated but blinks off briefly every second, signaling to the user to press the button for confirmation. If no action is taken, the Pico HSM will continue to wait indefinitely. This operation mode includes periodic timeout commands sent to the host to prevent the session from timing out prematurely.

This feature adds an additional layer of security by requiring physical user intervention for sensitive operations such as signing or decrypting data. It mitigates risks associated with unauthorized applications or scripts using the Pico HSM without user awareness. However, it is not recommended for server environments or other automated settings where physical access to press the button may not be practical.

For more details on configuring and using this feature, refer to the [doc/extra_command.md](/doc/extra_command.md) document.

## Led blink
Pico HSM uses the led to indicate the current status. Four states are available:

### Press to confirm
The Led is almost on all the time. It goes off for 100 miliseconds every second.

![Press to confirm](https://user-images.githubusercontent.com/55573252/162008917-6a730eac-396c-44cc-890e-802294be30a3.gif)

### Idle mode
In idle mode, the Pico HSM goes to sleep. It waits for a command and it is awaken by the driver. The Led is almost off all the time. It goes on for 500 milliseconds every second.

![Idle mode](https://user-images.githubusercontent.com/55573252/162008980-d5a5caad-072e-400c-98e3-2c606b4b2af9.gif)

### Active mode
In active mode, the Pico HSM is awaken and ready to receive a command. It blinks four times in a second.

![Active](https://user-images.githubusercontent.com/55573252/162008997-1ea8cd7e-5384-4893-9dcb-b473153fc375.gif)

### Processing
While processing, the Pico HSM is busy and cannot receive additional commands until the current is processed. In this state, the Led blinks 20 times in a second.

![Processing](https://user-images.githubusercontent.com/55573252/162009007-df45111e-2473-4a92-97c5-15c3cd19babd.gif)

## Driver

The Pico HSM uses either the `sc-hsm` driver from [OpenSC](https://github.com/OpenSC/OpenSC/) or the `sc-hsm-embedded` driver from [CardContact](https://github.com/CardContact/sc-hsm-embedded/) to interface with external applications. These drivers employ the standardized PKCS#11 interface, making it compatible with various cryptographic engines that support PKCS#11, such as OpenSSL, P11 library, or pkcs11-tool.

Internally, the Pico HSM organizes and manages its data using the PKCS#15 structure, which includes elements like PINs, private keys, and certificates. Commands can be issued to interact with these stored elements using tools such as `pkcs15-tool`. For example, `pkcs15-tool -D` lists all elements stored within the Pico HSM.

Communication with the Pico HSM follows the same protocols and methods used with other smart cards, such as OpenPGP cards or similar devices.

For advanced usage scenarios, refer to the documentation and examples provided. Additionally, the Pico HSM supports the SCS3 tool for more sophisticated operations and includes features like multiple key domains. For detailed information on SCS3 usage, refer to [SCS3 documentation](/doc/scs3.md).

## License and Commercial Use

This project is available under two editions:

**Community Edition (FOSS)**
- Released under the GNU Affero General Public License v3 (AGPLv3).
- You are free to study, modify, and run the code, including for internal evaluation.
- If you distribute modified binaries/firmware, OR if you run a modified version of this project as a network-accessible service, you must provide the corresponding source code to the users of that binary or service, as required by AGPLv3.
- No warranty. No SLA. No guaranteed support.

**Enterprise / Commercial Edition**
- Proprietary license for organizations that want to:
  - run this in production with multiple users/devices,
  - integrate it into their own product/appliance,
  - enforce corporate policies (PIN policy, admin/user roles, revocation),
  - deploy it as an internal virtualized / cloud-style service,
  - and *not* be required to publish derivative source code.
- Base package includes:
  - commercial license (no AGPLv3 disclosure obligation for your modifications / integration)
  - onboarding call
  - access to officially signed builds
- Optional / on-demand enterprise components that can be added case-by-case:
  - ability to operate in multi-user / multi-device environments
  - device inventory, traceability and secure revocation/offboarding
  - custom attestation, per-organization device identity / anti-cloning
  - virtualization / internal "HSM or auth backend" service for multiple teams or tenants
  - post-quantum (PQC) key material handling and secure PQC credential storage
  - hierarchical deterministic key derivation (HD wallet–style key trees for per-user / per-tenant keys, firmware signing trees, etc.)
  - cryptographically signed audit trail / tamper-evident logging
  - dual-control / two-person approval for high-risk operations
  - secure key escrow / disaster recovery strategy
  - release-signing / supply-chain hardening toolchain
  - policy-locked hardened mode ("FIPS-style profile")
  - priority security-response SLA
  - white-label demo / pre-sales bundle

Typical licensing models:
- Internal use (single legal entity, including internal private cloud / virtualized deployments).
- OEM / Redistribution / Service (ship in your product OR offer it as a service to third parties).

These options are scoped and priced individually depending on which components you actually need.

For commercial licensing and enterprise features, email pol@henarejos.me
Subject: `ENTERPRISE LICENSE <your company name>`

See `ENTERPRISE.md` for details.

## Credits
Pico HSM uses the following libraries or portion of code:
- mbedTLS for cryptographic operations.
- TinyUSB for low level USB procedures.
