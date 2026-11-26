#
# This file is part of the Pico HSM distribution (https://github.com/polhenarejos/pico-hsm).
# Copyright (c) 2022 Pol Henarejos.
#
# This program is free software: you can redistribute it and/or modify
# it under the terms of the GNU General Public License as published by
# the Free Software Foundation, version 3.
#
# This program is distributed in the hope that it will be useful, but
# WITHOUT ANY WARRANTY; without even the implied warranty of
# MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE. See the GNU
# General Public License for more details.
#
# You should have received a copy of the GNU General Public License
# along with this program. If not, see <http://www.gnu.org/licenses/>.
#

cmake_minimum_required(VERSION 3.13)

# Board profiles. -DHSM_BOARD=<name> loads boards/<name>.cmake; a path to a
# .cmake file outside the tree also works. A profile only fills in values
# that are not already set, so any -D on the command line still wins. It is
# loaded before the Pico SDK because PICO_BOARD must be known at SDK init.
set(HSM_BOARD "" CACHE STRING "Board profile: boards/<name>.cmake or a path to one")

function(board_default var value)
    if(NOT DEFINED ${var})
        set(${var} "${value}" PARENT_SCOPE)
    endif()
endfunction()

if(HSM_BOARD)
    if(EXISTS "${CMAKE_CURRENT_LIST_DIR}/boards/${HSM_BOARD}.cmake")
        set(HSM_BOARD_FILE "${CMAKE_CURRENT_LIST_DIR}/boards/${HSM_BOARD}.cmake")
    elseif(EXISTS "${HSM_BOARD}" AND NOT IS_DIRECTORY "${HSM_BOARD}")
        get_filename_component(HSM_BOARD_FILE "${HSM_BOARD}" ABSOLUTE)
    else()
        file(GLOB _hsm_boards RELATIVE "${CMAKE_CURRENT_LIST_DIR}/boards"
             "${CMAKE_CURRENT_LIST_DIR}/boards/*.cmake")
        string(REPLACE ".cmake" "" _hsm_boards "${_hsm_boards}")
        string(REPLACE ";" ", " _hsm_boards "${_hsm_boards}")
        message(FATAL_ERROR "Unknown HSM_BOARD '${HSM_BOARD}'. Available: ${_hsm_boards}")
    endif()
    message(STATUS "Board profile:\t\t ${HSM_BOARD_FILE}")
    include("${HSM_BOARD_FILE}")
endif()

set(USB_VID 0x2E8A)
set(USB_PID 0x10FD)

if(ESP_PLATFORM)
    set(EXTRA_COMPONENT_DIRS pico-keys-sdk/config/esp32/components src/hsm)
    include($ENV{IDF_PATH}/tools/cmake/project.cmake)
else()
    if(NOT ENABLE_EMULATION)
        set(PICO_USE_FASTEST_SUPPORTED_CLOCK 1)
        include(pico_sdk_import.cmake)
    endif()

    project(pico_hsm C CXX ASM)

    set(CMAKE_C_STANDARD 11)
    set(CMAKE_CXX_STANDARD 17)

    if(NOT DEFINED __FOR_CI)
        set(__FOR_CI 0)
    endif()
    if(__FOR_CI)
        add_compile_definitions(__FOR_CI)
    endif()

    add_executable(pico_hsm)
endif()
set(USB_ITF_CCID 1)
set(USB_ITF_WCID 1)
set(ENABLE_LIBCVC 1)
include(pico-keys-sdk/picokeys_sdk_import.cmake)
SET_BUILD_NUMBER("${CMAKE_CURRENT_LIST_DIR}")
if(NOT ESP_PLATFORM)
    set(SOURCES ${PICOKEYS_SOURCES})
endif()
set(SOURCES ${SOURCES}
    ${CMAKE_CURRENT_LIST_DIR}/src/hsm/sc_hsm.c
    ${CMAKE_CURRENT_LIST_DIR}/src/hsm/cmd_select.c
    ${CMAKE_CURRENT_LIST_DIR}/src/hsm/cmd_list_keys.c
    ${CMAKE_CURRENT_LIST_DIR}/src/hsm/cmd_read_binary.c
    ${CMAKE_CURRENT_LIST_DIR}/src/hsm/cmd_verify.c
    ${CMAKE_CURRENT_LIST_DIR}/src/hsm/cmd_reset_retry.c
    ${CMAKE_CURRENT_LIST_DIR}/src/hsm/cmd_challenge.c
    ${CMAKE_CURRENT_LIST_DIR}/src/hsm/cmd_external_authenticate.c
    ${CMAKE_CURRENT_LIST_DIR}/src/hsm/cmd_mse.c
    ${CMAKE_CURRENT_LIST_DIR}/src/hsm/cmd_initialize.c
    ${CMAKE_CURRENT_LIST_DIR}/src/hsm/cmd_key_domain.c
    ${CMAKE_CURRENT_LIST_DIR}/src/hsm/cmd_key_wrap.c
    ${CMAKE_CURRENT_LIST_DIR}/src/hsm/cmd_keypair_gen.c
    ${CMAKE_CURRENT_LIST_DIR}/src/hsm/cmd_update_ef.c
    ${CMAKE_CURRENT_LIST_DIR}/src/hsm/cmd_delete_file.c
    ${CMAKE_CURRENT_LIST_DIR}/src/hsm/cmd_change_pin.c
    ${CMAKE_CURRENT_LIST_DIR}/src/hsm/cmd_key_gen.c
    ${CMAKE_CURRENT_LIST_DIR}/src/hsm/cmd_signature.c
    ${CMAKE_CURRENT_LIST_DIR}/src/hsm/cmd_key_unwrap.c
    ${CMAKE_CURRENT_LIST_DIR}/src/hsm/cmd_decrypt_asym.c
    ${CMAKE_CURRENT_LIST_DIR}/src/hsm/cmd_cipher_sym.c
    ${CMAKE_CURRENT_LIST_DIR}/src/hsm/cmd_derive_asym.c
    ${CMAKE_CURRENT_LIST_DIR}/src/hsm/cmd_extras.c
    ${CMAKE_CURRENT_LIST_DIR}/src/hsm/cmd_general_authenticate.c
    ${CMAKE_CURRENT_LIST_DIR}/src/hsm/cmd_puk_auth.c
    ${CMAKE_CURRENT_LIST_DIR}/src/hsm/cmd_pso.c
${CMAKE_CURRENT_LIST_DIR}/src/hsm/cmd_benchmark.c
    ${CMAKE_CURRENT_LIST_DIR}/src/hsm/cmd_bip_slip.c
    ${CMAKE_CURRENT_LIST_DIR}/src/hsm/cvc.c
    ${CMAKE_CURRENT_LIST_DIR}/src/hsm/files.c
    ${CMAKE_CURRENT_LIST_DIR}/src/hsm/kek.c
    ${CMAKE_CURRENT_LIST_DIR}/src/hsm/key_container.c
    ${CMAKE_CURRENT_LIST_DIR}/src/hsm/object_authorization.c
    ${CMAKE_CURRENT_LIST_DIR}/src/hsm/object_provider.c
)

SET_VERSION(ver_major ver_minor "${CMAKE_CURRENT_LIST_DIR}/src/hsm/version.h")

if(ESP_PLATFORM)
    project(pico_hsm)
endif()

set(INCLUDES ${INCLUDES}
    ${CMAKE_CURRENT_LIST_DIR}/src/hsm
)
if(NOT ESP_PLATFORM)
    target_sources(pico_hsm PUBLIC ${SOURCES})
    target_include_directories(pico_hsm PUBLIC ${INCLUDES})

    set(COMMON_COMPILE_OPTIONS
        -Wall
    )
    target_compile_options(pico_hsm PRIVATE ${COMMON_COMPILE_OPTIONS})

    if(DEFINED WS2812_PIN)
        message(STATUS "WS2812 LED pin:\t\t GP${WS2812_PIN}")
        target_compile_definitions(pico_hsm PRIVATE PICO_DEFAULT_WS2812_PIN=${WS2812_PIN})
    endif()

    # Build-time default; a LED order stored in EF_PHY still takes precedence.
    if(DEFINED LED_ORDER AND NOT "${LED_ORDER}" STREQUAL "")
        string(TOUPPER "${LED_ORDER}" _led_order)
        if(NOT _led_order MATCHES "^(RGB|RBG|GRB|GBR|BRG|BGR)$")
            message(FATAL_ERROR "LED_ORDER must be one of RGB RBG GRB GBR BRG BGR (got ${LED_ORDER})")
        endif()
        message(STATUS "LED colour order:\t ${_led_order}")
        target_compile_definitions(pico_hsm PRIVATE PICOKEYS_DEFAULT_LED_ORDER=PHY_LED_ORDER_${_led_order})
    else()
        message(STATUS "LED colour order:\t GRB (SDK default)")
    endif()

    # Shown as the USB manufacturer string and the PKCS#15 token
    # manufacturer, so a build from this tree can be told apart from stock.
    set(DEVICE_MANUFACTURER "seanlatimer/pico-hsm" CACHE STRING "USB and PKCS#15 manufacturer string (max 31 chars)")
    string(LENGTH "${DEVICE_MANUFACTURER}" _manu_len)
    if(_manu_len EQUAL 0 OR _manu_len GREATER 31 OR DEVICE_MANUFACTURER MATCHES "[\"\\]")
        message(FATAL_ERROR "DEVICE_MANUFACTURER must be 1-31 characters without quotes or backslashes")
    endif()
    message(STATUS "Manufacturer:\t\t ${DEVICE_MANUFACTURER}")
    target_compile_definitions(pico_hsm PRIVATE
        PICOKEYS_USB_MANUFACTURER="${DEVICE_MANUFACTURER}"
        HSM_TOKEN_MANUFACTURER="${DEVICE_MANUFACTURER}")

    # Upstream treats a button timeout of 0 (no PHY record and no
    # UP_BTN_TIMEOUT) as "already pressed". FORCE_BUTTON_WAIT turns that
    # into a 30 s wait. It covers the rescue applet's reboot-to-BOOTSEL,
    # secure-boot and PHY-write commands as well as the HSM's own checks.
    option(FORCE_BUTTON_WAIT "Never treat a zero button timeout as a press" ON)
    if(FORCE_BUTTON_WAIT)
        message(STATUS "Zero button timeout:\t waits 30s (FORCE_BUTTON_WAIT)")
        target_compile_definitions(pico_hsm PRIVATE FORCE_BUTTON_WAIT=1)
    else()
        message(STATUS "Zero button timeout:\t skips the press (upstream)")
    endif()

    # The rescue applet's secure-boot command writes the upstream vendor's
    # boot-key hash into OTP; afterwards only vendor-signed images boot.
    # Off here: sign with your own key (SECURE_BOOT_PKEY) and provision
    # with picotool instead.
    option(VENDOR_SECURE_BOOT "Keep the rescue command that enables secure boot with the vendor key" OFF)
    if(VENDOR_SECURE_BOOT)
        message(STATUS "Vendor secure boot:\t rescue INS_SECURE enabled")
    else()
        message(STATUS "Vendor secure boot:\t rescue INS_SECURE compiled out")
        target_compile_definitions(pico_hsm PRIVATE PICOKEYS_DISABLE_VENDOR_SECURE_BOOT=1)
    endif()

    # Emulator test builds only: replaces the BOOT button with a scripted
    # answer per request so tests/presence can exercise the presence gates.
    option(HSM_PRESENCE_TEST_HOOK "Emulator only: scripted BOOT presses for tests/presence" OFF)
    if(HSM_PRESENCE_TEST_HOOK)
        if(NOT ENABLE_EMULATION)
            message(FATAL_ERROR "HSM_PRESENCE_TEST_HOOK requires ENABLE_EMULATION")
        endif()
        message(STATUS "Presence test hook:\t enabled (emulator test build)")
        target_compile_definitions(pico_hsm PRIVATE HSM_PRESENCE_TEST_HOOK=1)
    endif()

    option(HSM_COUNTER_TEST_HOOK "Emulator only: power-cut points and a small counter log for tests/counters" OFF)
    if(HSM_COUNTER_TEST_HOOK)
        if(NOT ENABLE_EMULATION)
            message(FATAL_ERROR "HSM_COUNTER_TEST_HOOK requires ENABLE_EMULATION")
        endif()
        message(STATUS "Counter test hook:\t enabled (emulator test build)")
        # 24 events per epoch, so the tests reach a rollover quickly.
        target_compile_definitions(pico_hsm PRIVATE HSM_COUNTER_TEST_HOOK=1 COUNTER_LOG_TEST_EVENTS=24)
    endif()

    option(REQUIRE_PRESENCE "Require a button press for private-key operations unless the host opts out" ON)
    if(REQUIRE_PRESENCE)
        message(STATUS "Presence for key use:\t default ON (HSM_OPT_BOOTSEL_BUTTON opts out)")
        target_compile_definitions(pico_hsm PRIVATE PICOKEYS_PRESENCE_DEFAULT_ON=1)
    else()
        message(STATUS "Presence for key use:\t upstream (HSM_OPT_BOOTSEL_BUTTON opts in)")
    endif()

    if(DEFINED UP_BTN_TIMEOUT)
        if(UP_BTN_TIMEOUT LESS 1 OR UP_BTN_TIMEOUT GREATER 60)
            message(FATAL_ERROR "UP_BTN_TIMEOUT must be 1-60 seconds (got ${UP_BTN_TIMEOUT})")
        endif()
        message(STATUS "Button press timeout:\t ${UP_BTN_TIMEOUT}s")
        target_compile_definitions(pico_hsm PRIVATE PICOKEYS_DEFAULT_UP_BTN=${UP_BTN_TIMEOUT})
    endif()

    if(DEFINED LED_BRIGHTNESS)
        if(LED_BRIGHTNESS LESS 0 OR LED_BRIGHTNESS GREATER 15)
            message(FATAL_ERROR "LED_BRIGHTNESS must be 0-15 (got ${LED_BRIGHTNESS})")
        endif()
        message(STATUS "LED brightness:\t\t ${LED_BRIGHTNESS}/15")
        target_compile_definitions(pico_hsm PRIVATE PICOKEYS_DEFAULT_LED_BRIGHTNESS=${LED_BRIGHTNESS})
    endif()

    picokeys_apply_strict_flags(
        SOURCES ${SOURCES}
        FILTER_REGEX "/src/hsm/|/pico-keys-sdk/src/|/pico-keys-sdk/config/"
    )

    if(NOT MSVC)
        string(FIND ${CMAKE_C_COMPILER} ":" COMPILER_COLON)
        if(${COMPILER_COLON} GREATER_EQUAL 0)
            target_compile_options(pico_hsm PRIVATE
                -Wno-error=use-after-free
            )
        endif()
    endif()

    if(ENABLE_EMULATION)
        enable_testing()
        if(NOT MSVC)
            target_compile_options(pico_hsm PUBLIC
                -fdata-sections
                -ffunction-sections
            )
        endif()
        if(APPLE)
            target_link_options(pico_hsm PUBLIC
                -Wl,-dead_strip
            )
        elseif(MSVC)
            target_compile_options(pico_hsm PUBLIC
                -WX
            )

            target_link_libraries(pico_hsm PUBLIC wsock32 ws2_32 Bcrypt)
        else()
            target_link_options(pico_hsm PUBLIC
                -Wl,--gc-sections
            )
        endif(APPLE)
        set(PICO_HSM_EMU_LIBS picokeys_sdk pthread m)
        target_link_libraries(pico_hsm PRIVATE ${PICO_HSM_EMU_LIBS})

        add_executable(hsm_object_provider_test
            ${CMAKE_CURRENT_LIST_DIR}/pico-keys-sdk/src/fs/object_crypto_provider.c
            ${CMAKE_CURRENT_LIST_DIR}/src/hsm/object_provider.c
            ${CMAKE_CURRENT_LIST_DIR}/tests/hsm_object_provider_test.c
        )
        target_include_directories(hsm_object_provider_test PRIVATE ${INCLUDES})
        if(MSVC)
            target_compile_options(hsm_object_provider_test PRIVATE /W4 /WX)
        else()
            target_compile_options(hsm_object_provider_test PRIVATE -Wall -Wextra -Werror)
        endif()
        target_link_libraries(hsm_object_provider_test PRIVATE mbedtls)
        add_test(NAME hsm_object_provider_test COMMAND hsm_object_provider_test)

        add_executable(hsm_object_authorization_test
            ${CMAKE_CURRENT_LIST_DIR}/pico-keys-sdk/src/fs/object_policy.c
            ${CMAKE_CURRENT_LIST_DIR}/src/hsm/object_authorization.c
            ${CMAKE_CURRENT_LIST_DIR}/tests/hsm_object_authorization_test.c
        )
        target_include_directories(hsm_object_authorization_test PRIVATE ${INCLUDES})
        if(MSVC)
            target_compile_options(hsm_object_authorization_test PRIVATE /W4 /WX)
        else()
            target_compile_options(hsm_object_authorization_test PRIVATE -Wall -Wextra -Werror)
        endif()
        target_link_libraries(hsm_object_authorization_test PRIVATE mbedtls)
        add_test(NAME hsm_object_authorization_test COMMAND hsm_object_authorization_test)

        add_executable(hsm_key_container_test
            ${CMAKE_CURRENT_LIST_DIR}/pico-keys-sdk/src/fs/object_container.c
            ${CMAKE_CURRENT_LIST_DIR}/pico-keys-sdk/src/fs/object_container_store.c
            ${CMAKE_CURRENT_LIST_DIR}/pico-keys-sdk/src/fs/object_policy.c
            ${CMAKE_CURRENT_LIST_DIR}/pico-keys-sdk/src/fs/object_store_txn.c
            ${CMAKE_CURRENT_LIST_DIR}/src/hsm/key_container.c
            ${CMAKE_CURRENT_LIST_DIR}/tests/hsm_key_container_test.c
        )
        target_include_directories(hsm_key_container_test PRIVATE ${INCLUDES})
        if(MSVC)
            target_compile_options(hsm_key_container_test PRIVATE /W4 /WX)
        else()
            target_compile_options(hsm_key_container_test PRIVATE -Wall -Wextra -Werror)
        endif()
        target_link_libraries(hsm_key_container_test PRIVATE mbedtls)
        add_test(NAME hsm_key_container_test COMMAND hsm_key_container_test)

        add_executable(apdu_chaining_test
            ${CMAKE_CURRENT_LIST_DIR}/pico-keys-sdk/src/apdu.c
            ${CMAKE_CURRENT_LIST_DIR}/tests/apdu_chaining_test.c
        )
        target_include_directories(apdu_chaining_test PRIVATE ${INCLUDES})
        if(MSVC)
            target_compile_options(apdu_chaining_test PRIVATE /W4 /WX /Gy)
            target_link_options(apdu_chaining_test PRIVATE /OPT:REF)
        else()
            target_compile_options(apdu_chaining_test PRIVATE -Wall -Wextra -Werror -ffunction-sections -fdata-sections)
            if(APPLE)
                target_link_options(apdu_chaining_test PRIVATE -Wl,-dead_strip)
            else()
                target_link_options(apdu_chaining_test PRIVATE -Wl,--gc-sections)
            endif()
        endif()
        add_test(NAME apdu_chaining_test COMMAND apdu_chaining_test)
    else()
        pico_add_extra_outputs(${CMAKE_PROJECT_NAME})
    endif()
endif()
