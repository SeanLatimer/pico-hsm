/*
 * This file is part of the Pico HSM distribution (https://github.com/polhenarejos/pico-hsm).
 * Copyright (c) 2022 Pol Henarejos.
 *
 * This program is free software: you can redistribute it and/or modify
 * it under the terms of the GNU Affero General Public License as published by
 * the Free Software Foundation, version 3.
 *
 * This program is distributed in the hope that it will be useful, but
 * WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE. See the GNU
 * Affero General Public License for more details.
 *
 * You should have received a copy of the GNU Affero General Public License
 * along with this program. If not, see <https://www.gnu.org/licenses/>.
 */

#include "crypto_utils.h"
#include "sc_hsm.h"
#include "kek.h"
#include "files.h"
#include "object_authorization.h"

int cmd_reset_retry(void) {
    /* Physical presence: destructive without it. */
    if (wait_button_pressed_always() == true) { //timeout or cancelled
        return SW_SECURITY_STATUS_NOT_SATISFIED();
    }
    if (P2(apdu) != 0x81) {
        return SW_REFERENCE_NOT_FOUND();
    }
    if (!file_sopin || !file_pin1) {
        return SW_FILE_NOT_FOUND();
    }
    if (!file_has_data(file_sopin)) {
        return SW_REFERENCE_NOT_FOUND();
    }
    uint16_t opts = get_device_options();
    if (!(opts & HSM_OPT_RRC)) {
        return SW_COMMAND_NOT_ALLOWED();
    }
    if (P1(apdu) == 0x0 || P1(apdu) == 0x2) {
        uint8_t newpin_len = 0;
        if (P1(apdu) == 0x0) {
            uint8_t so_pin_len = file_read_uint8(file_sopin);
            if ((uint16_t)apdu.nc <= so_pin_len + 1) {
                return SW_WRONG_LENGTH();
            }
            uint16_t r = check_pin(file_sopin, CONST_BYTE_ARRAY(apdu.data, so_pin_len));
            if (r != 0x9000) {
                return r;
            }
            newpin_len = (uint8_t)apdu.nc - so_pin_len;
        }
        else if (P1(apdu) == 0x2) {
            if (!has_session_sopin) {
                return SW_CONDITIONS_NOT_SATISFIED();
            }
            if (apdu.nc > 16) {
                return SW_WRONG_LENGTH();
            }
            newpin_len = (uint8_t)apdu.nc;
        }
        if (pin_reset_retries(file_pin1, true) != PICOKEYS_OK) {
            return SW_MEMORY_FAILURE();
        }
        uint8_t mkek[MKEK_SIZE];
        int r = load_mkek(mkek); //loads the MKEK with SO pin
        if (r != PICOKEYS_OK) {
            return SW_EXEC_ERROR();
        }
        hsm_object_authorization_session_invalidate();
        /* both values from the new PIN before anything is written */
        const_byte_array_t new_pin = CONST_BYTE_ARRAY(apdu.data + (apdu.nc - newpin_len), newpin_len);
        uint8_t dhash[34];
        dhash[0] = newpin_len;
        dhash[1] = 1; // Format
        r = pin_derive_verifier(new_pin, dhash + 2);
        if (r == PICOKEYS_OK) {
            r = pin_derive_session(new_pin, session_pin);
        }
        has_session_pin = r == PICOKEYS_OK;
        if (r != PICOKEYS_OK) {
            release_mkek(mkek);
            mbedtls_platform_zeroize(dhash, sizeof(dhash));
            return SW_EXEC_ERROR();
        }
        r = store_mkek(mkek);
        release_mkek(mkek);
        if (r != PICOKEYS_OK) {
            mbedtls_platform_zeroize(dhash, sizeof(dhash));
            return SW_EXEC_ERROR();
        }
        r = file_put_data(file_pin1, CONST_BYTE_ARRAY(dhash, sizeof(dhash)));
        mbedtls_platform_zeroize(dhash, sizeof(dhash));
        if (r != PICOKEYS_OK) {
            return SW_MEMORY_FAILURE();
        }
        flash_commit();
        return SW_OK();
    }
    else if (P1(apdu) == 0x1 || P1(apdu) == 0x3) {
        if (!(opts & HSM_OPT_RRC_RESET_ONLY)) {
            return SW_COMMAND_NOT_ALLOWED();
        }
        if (P1(apdu) == 0x1) {
            uint8_t so_pin_len = file_read_uint8(file_sopin);
            if (apdu.nc != so_pin_len) {
                return SW_WRONG_LENGTH();
            }
            uint16_t r = check_pin(file_sopin, CONST_BYTE_ARRAY(apdu.data, so_pin_len));
            if (r != 0x9000) {
                return r;
            }
        }
        else if (P1(apdu) == 0x3) {
            if (!has_session_sopin) {
                return SW_CONDITIONS_NOT_SATISFIED();
            }
            if (apdu.nc != 0) {
                return SW_WRONG_LENGTH();
            }
        }
        if (pin_reset_retries(file_pin1, true) != PICOKEYS_OK) {
            return SW_MEMORY_FAILURE();
        }
        return SW_OK();
    }
    return SW_INCORRECT_P1P2();
}
