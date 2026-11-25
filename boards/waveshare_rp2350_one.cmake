# Waveshare RP2350-One (RP2350A, 4 MB W25Q32JV flash, USB-A plug).
# Build: cmake -S . -B build -DHSM_BOARD=waveshare_rp2350_one
#
# From Waveshare's schematic (RP2350_One_Schematic.pdf): the RGB LED is a
# WS2812B-0807 whose net label reads GPIO29, the only GPIO not brought out
# to the headers. The schematic's text was read, not the drawing, so the pin
# and the colour order (GRB is the WS2812B default) still need checking on a
# board. If the colours are swapped, try -DLED_ORDER=RGB.
#
# Each board_default() only applies when the value is not already set, so a
# -D on the command line overrides anything here. Flash size needs no entry:
# the firmware reads the chip size over JEDEC at boot, and upstream's
# partition table ends at 4 MB, which matches this chip.

board_default(PICO_BOARD     pico2)     # RP2350A
board_default(VIDPID         NitroHSM)  # 20A0:4230, known to stock libccid
board_default(WS2812_PIN     29)
board_default(LED_ORDER      GRB)
board_default(LED_BRIGHTNESS 2)         # 0-15
board_default(UP_BTN_TIMEOUT 15)        # seconds to wait for a BOOT press
