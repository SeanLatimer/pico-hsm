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

int cmd_change_pin(void) {
    /* Physical presence: destructive without it. */
    if (wait_button_pressed_always() == true) { //timeout or cancelled
        return SW_SECURITY_STATUS_NOT_SATISFIED();
    }
    if (P1(apdu) == 0x0) {
        if (P2(apdu) == 0x81 || P2(apdu) == 0x88) {
            file_t *file_pin = NULL;
            if (P2(apdu) == 0x81) {
                file_pin = file_pin1;
            }
            else if (P2(apdu) == 0x88) {
                file_pin = file_sopin;
            }
            if (!file_pin) {
                return SW_FILE_NOT_FOUND();
            }
            if (!file_has_data(file_pin)) {
                return SW_REFERENCE_NOT_FOUND();
            }
            uint8_t pin_len = file_read_uint8(file_pin);
            if (apdu.nc <= pin_len || apdu.nc - pin_len > 16) {
                return SW_WRONG_LENGTH();
            }
            uint16_t new_pin_len = (uint16_t)apdu.nc - pin_len;
            int r = check_pin(file_pin, CONST_BYTE_ARRAY(apdu.data, pin_len));
            if (r != 0x9000) {
                return r;
            }
            uint8_t mkek[MKEK_SIZE];
            r = load_mkek(mkek); //loads the MKEK with old pin
            if (r != PICOKEYS_OK) {
                return SW_EXEC_ERROR();
            }
            /* Both values from the new PIN before anything is written: a
               failed derivation must not leave the MKEK wrapped under a PIN
               the verifier doesn't know. */
            const_byte_array_t new_pin = CONST_BYTE_ARRAY(apdu.data + pin_len, new_pin_len);
            uint8_t dhash[34];
            dhash[0] = (uint8_t)new_pin_len;
            dhash[1] = 1; // Format
            r = pin_derive_verifier(new_pin, dhash + 2);
            if (r == PICOKEYS_OK && P2(apdu) == 0x81) {
                r = pin_derive_session(new_pin, session_pin);
                has_session_pin = r == PICOKEYS_OK;
            }
            else if (r == PICOKEYS_OK && P2(apdu) == 0x88) {
                r = pin_derive_session(new_pin, session_sopin);
                has_session_sopin = r == PICOKEYS_OK;
            }
            if (r != PICOKEYS_OK) {
                release_mkek(mkek);
                mbedtls_platform_zeroize(dhash, sizeof(dhash));
                return SW_EXEC_ERROR();
            }
            //encrypt MKEK with new pin
            r = store_mkek(mkek);
            release_mkek(mkek);
            if (r != PICOKEYS_OK) {
                mbedtls_platform_zeroize(dhash, sizeof(dhash));
                return SW_EXEC_ERROR();
            }
            r = file_put_data(file_pin, CONST_BYTE_ARRAY(dhash, sizeof(dhash)));
            mbedtls_platform_zeroize(dhash, sizeof(dhash));
            if (r != PICOKEYS_OK) {
                return SW_MEMORY_FAILURE();
            }
            flash_commit();
            return SW_OK();
        }
    }
    return SW_WRONG_P1P2();
}
