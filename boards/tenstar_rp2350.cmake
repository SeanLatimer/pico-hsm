# TENSTAR RP2350 board, 16 MB flash.
# Build: cmake -S . -B build -DHSM_BOARD=tenstar_rp2350
#
# Each board_default() only applies when the value is not already set, so a
# -D on the command line overrides anything here. Flash size needs no entry:
# the firmware reads the chip size over JEDEC at boot.

board_default(PICO_BOARD     pico2)     # RP2350A
board_default(VIDPID         NitroHSM)  # 20A0:4230, known to stock libccid
board_default(WS2812_PIN     22)
board_default(LED_ORDER      GRB)
board_default(LED_BRIGHTNESS 2)         # 0-15
board_default(UP_BTN_TIMEOUT 15)        # seconds to wait for a BOOT press

# Partition table with the data partition grown from upstream's 3064K
# (ending at 4 MB) to 15348K, ending one sector short of 16 MB: picotool's
# RP2350-E10 workaround needs the last sector outside every partition.
# Offsets are unchanged. Choose the
# table before provisioning: the filesystem is anchored at the end of the
# data partition, so switching tables on a provisioned device orphans its
# keys (restore them from a DKEK backup).
board_default(PICOKEYS_PARTITION_TABLE "${CMAKE_CURRENT_LIST_DIR}/tenstar_rp2350.pt.json")
