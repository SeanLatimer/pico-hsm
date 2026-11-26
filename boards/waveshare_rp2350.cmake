# Waveshare RP2350 board, 2 MB or 4 MB flash.
# Build: cmake -S . -B build -DHSM_BOARD=waveshare_rp2350
#
# Matches the Waveshare RP2350-One schematic (RP2350_One_Schematic.pdf):
# RP2350A, 4 MB W25Q32JV flash, 12 MHz crystal, WS2812B-0807 with DIN on
# GPIO16, and the BOOT key wired through 1K to QSPI_SS_N (standard BOOTSEL,
# so the firmware can read it). The schematic does not give the LED colour
# order. RGB was checked on an RP2350-One (stepping A2) on 2026-11-26: the
# "connected" state blinks green, as it should. Other Waveshare RP2350
# boards may differ; if the colours are wrong, set -DLED_ORDER.
#
# Each board_default() only applies when the value is not already set, so a
# -D on the command line overrides anything here. Flash size needs no entry:
# the firmware reads the chip size over JEDEC at boot.

board_default(PICO_BOARD     pico2)     # RP2350A
board_default(VIDPID         NitroHSM)  # 20A0:4230, known to stock libccid
board_default(WS2812_PIN     16)
board_default(LED_ORDER      RGB)
board_default(LED_BRIGHTNESS 2)         # 0-15
board_default(UP_BTN_TIMEOUT 15)        # seconds to wait for a BOOT press
