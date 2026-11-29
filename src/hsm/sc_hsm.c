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

#include <stdio.h>
#include "picokeys.h"
#include "serial.h"
#include "sc_hsm.h"
#include "files.h"
#include "version.h"
#include "crypto_utils.h"
#include "kek.h"
#include "key_container.h"
#include "eac.h"
#include "cvc.h"
#include "tlv.h"
#include "usb.h"
#include "button.h"
#include "random.h"
#include "object_authorization.h"
#include "version.h"
#include "counter_log.h"
#include "mbedtls/constant_time.h"

const uint8_t sc_hsm_aid[] = {
    11,
    0xE8, 0x2B, 0x06, 0x01, 0x04, 0x01, 0x81, 0xC3, 0x1F, 0x02, 0x01
};

const uint8_t atr_sc_hsm[] = {
    24,
    0x3B, 0xFE, 0x18, 0x00, 0x00, 0x81, 0x31, 0xFE, 0x45, 0x80, 0x31, 0x81, 0x54, 0x48, 0x53, 0x4D,
    0x31, 0x73, 0x80, 0x21, 0x40, 0x81, 0x07, 0xFA
};

uint8_t session_pin[32], session_sopin[32];
bool has_session_pin = false, has_session_sopin = false;
const uint8_t *dev_name = NULL;
uint16_t dev_name_len = 0;

uint8_t PICO_PRODUCT = 1;
uint8_t PICO_VERSION_MAJOR = HSM_VERSION_MAJOR;
uint8_t PICO_VERSION_MINOR = HSM_VERSION_MINOR;

static int sc_hsm_process_apdu(void);

static void init_sc_hsm(void);
static int sc_hsm_unload(void);

extern const uint8_t *ccid_atr;
extern mbedtls_ecp_keypair hd_context;
extern uint8_t hd_keytype;
extern file_t *ef_puk_aut;

static int sc_hsm_select_aid(app_t *a, uint8_t force) {
    (void) force;
    a->process_apdu = sc_hsm_process_apdu;
    a->unload = sc_hsm_unload;
    a->supports_secure_messaging = true;
    init_sc_hsm();
    return PICOKEYS_OK;
}

int set_atr(void) {
    ccid_atr = atr_sc_hsm;
    return 0;
}

INITIALIZER( sc_hsm_ctor ) {
    printf("INITIALIZER\n");
    register_app(sc_hsm_select_aid, sc_hsm_aid);
}

static void scan_files(void) {
    file_pin1 = file_search(EF_PIN1);
    if (file_pin1) {
        if (!file_pin1->data) {
            printf("PIN1 is empty. Initializing with default password\n");
            const uint8_t empty[33] = { 0 };
            file_put_data(file_pin1, CONST_BYTE_ARRAY(empty, sizeof(empty)));
        }
    }
    else {
        printf("FATAL ERROR: PIN1 not found in memory!\n");
    }
    file_sopin = file_search(EF_SOPIN);
    if (file_sopin) {
        if (!file_sopin->data) {
            printf("SOPIN is empty. Initializing with default password\n");
            const uint8_t empty[33] = { 0 };
            file_put_data(file_sopin, CONST_BYTE_ARRAY(empty, sizeof(empty)));
        }
    }
    else {
        printf("FATAL ERROR: SOPIN not found in memory!\n");
    }
    file_retries_pin1 = file_search(EF_PIN1_RETRIES);
    if (file_retries_pin1) {
        if (!file_retries_pin1->data) {
            printf("Retries PIN1 is empty. Initializing with default retriesr\n");
            const uint8_t retries = 3;
            file_put_data(file_retries_pin1, CONST_BYTE_ARRAY(&retries, sizeof(uint8_t)));
        }
    }
    else {
        printf("FATAL ERROR: Retries PIN1 not found in memory!\n");
    }
    file_retries_sopin = file_search(EF_SOPIN_RETRIES);
    if (file_retries_sopin) {
        if (!file_retries_sopin->data) {
            printf("Retries SOPIN is empty. Initializing with default retries\n");
            const uint8_t retries = 15;
            file_put_data(file_retries_sopin, CONST_BYTE_ARRAY(&retries, sizeof(uint8_t)));
        }
    }
    else {
        printf("FATAL ERROR: Retries SOPIN not found in memory!\n");
    }
    file_t *tf = NULL;

    tf = file_search(EF_PIN1_MAX_RETRIES);
    if (tf) {
        if (!tf->data) {
            printf("Max retries PIN1 is empty. Initializing with default max retriesr\n");
            const uint8_t retries = 3;
            file_put_data(tf, CONST_BYTE_ARRAY(&retries, sizeof(uint8_t)));
        }
    }
    else {
        printf("FATAL ERROR: Max Retries PIN1 not found in memory!\n");
    }
    tf = file_search(EF_SOPIN_MAX_RETRIES);
    if (tf) {
        if (!tf->data) {
            printf("Max Retries SOPIN is empty. Initializing with default max retries\n");
            const uint8_t retries = 15;
            file_put_data(tf, CONST_BYTE_ARRAY(&retries, sizeof(uint8_t)));
        }
    }
    else {
        printf("FATAL ERROR: Retries SOPIN not found in memory!\n");
    }
    flash_commit();
}

void scan_all(void) {
    file_store_set_classifier(hsm_store_kind);
    file_scan_flash();
    scan_files();
}

PUK puk_store[MAX_PUK_STORE_ENTRIES];
int puk_store_entries = 0;
PUK *current_puk = NULL;
uint8_t puk_status[MAX_PUK];

int add_cert_puk_store(const_byte_array_t data, bool copy) {
    if (data.data == NULL || data.len == 0 || data.len > UINT16_MAX) {
        return PICOKEYS_ERR_NULL_PARAM;
    }
    if (puk_store_entries == MAX_PUK_STORE_ENTRIES) {
        return PICOKEYS_ERR_MEMORY_FATAL;
    }

    puk_store[puk_store_entries].copied = copy;
    if (copy == true) {
        uint8_t *tmp = (uint8_t *) calloc(data.len, sizeof(uint8_t));
        memcpy(tmp, data.data, data.len);
        puk_store[puk_store_entries].cvcert = tmp;
    }
    else {
        puk_store[puk_store_entries].cvcert = data.data;
    }
    puk_store[puk_store_entries].cvcert_len = (uint16_t)data.len;
    puk_store[puk_store_entries].chr = cvc_get_chr(puk_store[puk_store_entries].cvcert,
                                                   (uint16_t)data.len,
                                                   &puk_store[puk_store_entries].chr_len);
    puk_store[puk_store_entries].car = cvc_get_car(puk_store[puk_store_entries].cvcert,
                                                   (uint16_t)data.len,
                                                   &puk_store[puk_store_entries].car_len);
    puk_store[puk_store_entries].puk = cvc_get_pub(puk_store[puk_store_entries].cvcert,
                                                   (uint16_t)data.len,
                                                   &puk_store[puk_store_entries].puk_len);

    puk_store_entries++;
    return PICOKEYS_OK;
}

int puk_store_select_chr(const uint8_t *chr) {
    for (int i = 0; i < puk_store_entries; i++) {
        if (memcmp(puk_store[i].chr, chr, puk_store[i].chr_len) == 0) {
            current_puk = &puk_store[i];
            return PICOKEYS_OK;
        }
    }
    return PICOKEYS_ERR_FILE_NOT_FOUND;
}

void reset_puk_store(void) {
    if (puk_store_entries > 0) { /* From previous session */
        for (int i = 0; i < puk_store_entries; i++) {
            if (puk_store[i].copied == true) {
                free((uint8_t *) puk_store[i].cvcert);
            }
        }
    }
    memset(puk_store, 0, sizeof(puk_store));
    puk_store_entries = 0;
    file_t *fterm = file_search(EF_TERMCA);
    if (fterm) {
        uint8_t *p = NULL, *fterm_data = file_get_data(fterm), *pq = fterm_data;
        uint16_t fterm_data_len = file_get_size(fterm);
        tlv_ctx_t ctxi;
        tlv_item_t item;
        tlv_ctx_init(BYTE_ARRAY(fterm_data, fterm_data_len), &ctxi);
        while (tlv_walk(&ctxi, &p, &item)) {
            add_cert_puk_store(CONST_BYTE_ARRAY(pq, (uint16_t)(p - pq)), false);
            pq = p;
        }
    }
    for (int i = 0; i < 0xfe; i++) {
        file_t *ef = file_search((CA_CERTIFICATE_PREFIX << 8) | (uint8_t)i);
        if (ef && file_get_size(ef) > 0) {
            add_cert_puk_store(CONST_BYTE_ARRAY(file_get_data(ef), file_get_size(ef)), false);
        }
    }
    if (fterm && file_has_data(fterm)) {
        dev_name = cvc_get_chr(file_get_data(fterm), file_get_size(fterm), &dev_name_len);
    }
    if (!dev_name) {
        dev_name = (const uint8_t *) "ESPICOHSMTR00001";
        dev_name_len = (uint16_t)(strlen((const char *)dev_name));
    }
    memset(puk_status, 0, sizeof(puk_status));
}

void init_sc_hsm(void) {
    scan_all();
    presence_scope_reset();
    hsm_object_authorization_session_invalidate();
    has_session_pin = has_session_sopin = false;
    isUserAuthenticated = false;
    mbedtls_ecp_keypair_free(&hd_context);
    hd_keytype = 0;
    mbedtls_platform_zeroize(mkek_mask, sizeof(mkek_mask));
    has_mkek_mask = false;
    clear_pka_challenge();
    current_puk = NULL;
    ef_puk_aut = NULL;
    cmd_select();
    reset_puk_store();
}

int sc_hsm_unload(void) {
    presence_scope_reset();
    hsm_object_authorization_session_invalidate();
    has_session_pin = has_session_sopin = false;
    isUserAuthenticated = false;
    mbedtls_ecp_keypair_free(&hd_context);
    hd_keytype = 0;
    mbedtls_platform_zeroize(mkek_mask, sizeof(mkek_mask));
    has_mkek_mask = false;
    clear_pka_challenge();
    current_puk = NULL;
    ef_puk_aut = NULL;
    return PICOKEYS_OK;
}

uint16_t get_device_options(void) {
    file_t *ef = file_search(EF_DEVOPS);
    if (file_has_data(ef)) {
        return get_uint16_be(file_get_data(ef));
    }
    return 0x0;
}

#if defined(HSM_PRESENCE_TEST_HOOK) && !defined(ENABLE_EMULATION)
#error "HSM_PRESENCE_TEST_HOOK is for emulator test builds only"
#endif

#ifndef ENABLE_EMULATION
#define HSM_PRESENCE_ACTIVE 1
/* Asks core 0 for a BOOT press and blocks for the outcome. Returns true
   unless the button was pressed (timeout or cancel both refuse).

   The timeout comes from button_timeout_seconds(), which applies the
   build-time floor PICOKEYS_DEFAULT_UP_BTN. Passing it explicitly matters:
   a bare EV_PRESS_BUTTON carries a timeout of 0, and button_wait_start
   reports a press for a 0 timeout without waiting unless force_button_wait
   is set. `force` sets it for the duration of this request. */
static bool request_button_press(bool force) {
    uint32_t val = EV_PRESS_BUTTON_WITH_TIMEOUT(button_timeout_seconds());
    bool previous_force_button_wait = force_button_wait;
    if (force) {
        force_button_wait = true;
    }
    queue_try_add(&card_to_usb_q, &val);
    do{
        queue_remove_blocking(&usb_to_card_q, &val);
    } while (val != EV_BUTTON_PRESSED && val != EV_BUTTON_TIMEOUT && val != EV_BUTTON_CANCELLED);
    force_button_wait = previous_force_button_wait;
    return val != EV_BUTTON_PRESSED;
}
#elif defined(HSM_PRESENCE_TEST_HOOK)
#define HSM_PRESENCE_ACTIVE 1
#include <stdlib.h>
/* Emulator test builds only: stands in for the BOOT button so tests can
   drive the gating logic above through real APDUs. Inactive unless
   PICO_HSM_PRESENCE_CTRL is set, so other emulator tests behave as before.

   Each request reads one answer ("press", "timeout" or "cancel") from the
   file named by PICO_HSM_PRESENCE_CTRL and deletes the file, so an answer
   is used exactly once. A missing file means "timeout": nothing answered,
   nothing allowed. Every request is appended to PICO_HSM_PRESENCE_LOG.
   This does not exercise the core 0 button state machine. */
static bool request_button_press(bool force) {
    const char *ctrl = getenv("PICO_HSM_PRESENCE_CTRL");
    if (!ctrl) {
        return false;
    }
    char answer[16] = "timeout";
    FILE *f = fopen(ctrl, "r");
    if (f) {
        if (fscanf(f, "%15s", answer) != 1) {
            strcpy(answer, "timeout");
        }
        fclose(f);
        remove(ctrl);
    }
    bool pressed = strcmp(answer, "press") == 0;
    const char *log = getenv("PICO_HSM_PRESENCE_LOG");
    if (log && (f = fopen(log, "a")) != NULL) {
        fprintf(f, "ins=%02X p1=%02X force=%d timeout=%u answer=%s\n", INS(apdu), P1(apdu),
                force ? 1 : 0, (unsigned)button_timeout_seconds(), pressed ? "press" : answer);
        fclose(f);
    }
    return !pressed;
}
#endif

/* Presence check for private- and secret-key use. Returns true to refuse. */
bool wait_button_pressed(void) {
#ifdef HSM_PRESENCE_ACTIVE
    uint16_t opts = get_device_options();
#ifdef PICOKEYS_PRESENCE_DEFAULT_ON
    /* Inverted relative to upstream: presence is required unless the host
       explicitly opts out by setting HSM_OPT_BOOTSEL_BUTTON. A device that
       has never been told otherwise therefore demands a press for every
       private-key operation, rather than demanding one only if somebody
       remembered to ask. */
    if (!(opts & HSM_OPT_BOOTSEL_BUTTON)) {
        return request_button_press(true);
    }
#else
    if (opts & HSM_OPT_BOOTSEL_BUTTON) {
#ifdef FORCE_BUTTON_WAIT
        return request_button_press(true);
#else
        return request_button_press(false);
#endif
    }
#endif
#endif
    return false;
}

/* Physical-presence check that cannot be turned off by the host.
   wait_button_pressed() honours HSM_OPT_BOOTSEL_BUTTON in EF_DEVOPS, but
   INITIALIZE rewrites EF_DEVOPS from APDU tag 0x80 - so any caller could
   clear the bit and then wipe the device. This variant ignores device
   options, and forces a real wait even when no timeout is configured, so
   the requirement is a property of the firmware. Returns true to refuse. */
bool wait_button_pressed_always(void) {
#ifdef HSM_PRESENCE_ACTIVE
    return request_button_press(true);
#else
    return false;
#endif
}

/* Presence approvals for the current session.

   OpenSC never edits a file in place: generating a key sends KEYPAIR_GEN,
   then deletes and rewrites the key's certificate file in pieces, then
   writes its description; importing a certificate deletes the old file and
   writes the new one in 200-odd-byte pieces. Gating every command made one
   action cost one press per command (9 for a key, about 33 for a 4 KB
   certificate). A press now approves what the action is about:

   - a press for a key (KEYPAIR_GEN, KEY_GEN, UNWRAP), or for deleting or
     overwriting one of a key's files, approves that key's files: the key
     itself, its description (PRKD), its certificate and certificate
     description. Key 0, the device key, is never approved as a set;
   - a press for any other existing file approves that file;
   - a file created in this session may be written without a press.
     Creating a file approves only that file, never the key's set, so a
     host can't create a key's certificate and then delete the key unasked.

   Approvals end with the session: applet select or unload, and INITIALIZE.
   Commands outside this scheme (INITIALIZE, KEY_DOMAIN deletes, PIN
   changes) still ask every time. */
#define PRESENCE_APPROVED_FILES 16
static uint8_t presence_keys[256 / 8];
static uint16_t presence_files[PRESENCE_APPROVED_FILES];
static uint8_t presence_files_next = 0;

void presence_scope_reset(void) {
    memset(presence_keys, 0, sizeof(presence_keys));
    memset(presence_files, 0, sizeof(presence_files));
    presence_files_next = 0;
}

/* The key a file belongs to, or -1 for a file that isn't part of a key. */
static int presence_key_of(uint16_t fid) {
    uint8_t prefix = (uint8_t)(fid >> 8), id = (uint8_t)fid;
    if (id == 0) {
        return -1;
    }
    if (prefix == KEY_PREFIX || prefix == PRKD_PREFIX || prefix == CD_PREFIX || prefix == EE_CERTIFICATE_PREFIX) {
        return id;
    }
    return -1;
}

static bool presence_key_approved(uint8_t key_id) {
    return key_id != 0 && (presence_keys[key_id >> 3] & (1u << (key_id & 7))) != 0;
}

static void presence_approve_key(uint8_t key_id) {
    if (key_id != 0) {
        presence_keys[key_id >> 3] |= (uint8_t)(1u << (key_id & 7));
    }
}

static void presence_approve_file(uint16_t fid) {
    if (fid == 0) {
        return;
    }
    for (size_t i = 0; i < PRESENCE_APPROVED_FILES; i++) {
        if (presence_files[i] == fid) {
            return;
        }
    }
    /* When full, the oldest approval goes: at worst one more press. */
    presence_files[presence_files_next] = fid;
    presence_files_next = (uint8_t)((presence_files_next + 1) % PRESENCE_APPROVED_FILES);
}

static bool presence_file_approved(uint16_t fid) {
    int key = presence_key_of(fid);
    if (key >= 0 && presence_key_approved((uint8_t)key)) {
        return true;
    }
    for (size_t i = 0; fid != 0 && i < PRESENCE_APPROVED_FILES; i++) {
        if (presence_files[i] == fid) {
            return true;
        }
    }
    return false;
}

/* Presence for creating or replacing key `key_id`. Returns true to refuse. */
bool presence_for_key(uint8_t key_id) {
    if (presence_key_approved(key_id)) {
        return false;
    }
    bool refuse = wait_button_pressed_always();
    if (!refuse) {
        presence_approve_key(key_id);
    }
    return refuse;
}

/* Presence for deleting or overwriting the existing file `fid`. Returns
   true to refuse. */
bool presence_for_file(uint16_t fid) {
    if (presence_file_approved(fid)) {
        return false;
    }
    bool refuse = wait_button_pressed_always();
    if (!refuse) {
        int key = presence_key_of(fid);
        if (key >= 0) {
            presence_approve_key((uint8_t)key);
        }
        else {
            presence_approve_file(fid);
        }
    }
    return refuse;
}

/* Whether `fid` is a PKCS#15 object file that may be created without a
   press: descriptions, certificates and data objects. The firmware's own
   files (options, PINs, PHY and so on) always ask, even when empty. */
bool presence_creation_free(uint16_t fid) {
    switch (fid >> 8) {
        case PRKD_PREFIX:
        case CD_PREFIX:
        case DCOD_PREFIX:
        case CA_CERTIFICATE_PREFIX:
        case EE_CERTIFICATE_PREFIX:
        case DATA_PREFIX:
        case PROT_DATA_PREFIX:
            return (fid & 0xff) != 0;
        default:
            return false;
    }
}

/* Records a file this session created, so later pieces of it need no press. */
void presence_note_created(uint16_t fid) {
    presence_approve_file(fid);
}

#ifndef HSM_TOKEN_MANUFACTURER
#define HSM_TOKEN_MANUFACTURER "Pol Henarejos"
#endif

int parse_token_info(const file_t *f, int mode) {
    (void)f;
#ifdef __FOR_CI
    const char *label = "SmartCard-HSM";
#else
    const char *label = "Pico-HSM";
#endif
    const char *manu = HSM_TOKEN_MANUFACTURER;
    if (mode == 1) {
        uint8_t *p = res_APDU;
        *p++ = 0x30;
        *p++ = 0; //set later
        *p++ = 0x2; *p++ = 1; *p++ = HSM_VERSION_MAJOR;
#ifndef ENABLE_EMULATION
        *p++ = 0x4; *p++ = 8; memcpy(p, pico_serial.id, 8); p += 8;
#else
        *p++ = 0x4; *p++ = 8; memset(p, 0, 8); p += 8;
#endif
        *p++ = 0xC; *p++ = (uint8_t)strlen(manu); strcpy((char *) p, manu); p += strlen(manu);
        *p++ = 0x80; *p++ = (uint8_t)strlen(label); strcpy((char *) p, label); p += strlen(label);
        *p++ = 0x3; *p++ = 2; *p++ = 4; *p++ = 0x30;
        res_APDU_size = (uint16_t)(p - res_APDU);
        res_APDU[1] = (uint8_t)res_APDU_size - 2;
    }
    return (int)(2 + (2 + 1) + (2 + 8) + (2 + strlen(manu)) + (2 + strlen(label)) + (2 + 2));
}

int parse_ef_dir(const file_t *f, int mode) {
    (void)f;
#ifdef __FOR_CI
    const char *label = "SmartCard-HSM";
#else
    const char *label = "Pico-HSM";
#endif
    if (mode == 1) {
        uint8_t *p = res_APDU;
        *p++ = 0x61;
        *p++ = 0; //set later
        *p++ = 0x4F; *p++ = sc_hsm_aid[0]; memcpy(p, sc_hsm_aid + 1, sc_hsm_aid[0]); p += sc_hsm_aid[0];
        *p++ = 0x50; *p++ = (uint8_t)strlen(label); strcpy((char *) p, label); p += strlen(label);
        res_APDU_size = (uint16_t)(p - res_APDU);
        res_APDU[1] = (uint8_t)res_APDU_size - 2;
    }
    return (int)(2 + (2 + sc_hsm_aid[0]) + (2 + strlen(label)));
}

/* Retry counters. Where the SDK's counter log is available (counter_log.c),
   it holds them: an attempt is in flash before the PIN is compared, and a
   login erases nothing. The EF_*_RETRIES files remain the fallback (ESP32,
   or a device whose first data sectors the file system already uses) and
   the source of the counts when a device first moves to the log. The limits
   stay in the files at fid + 1. */
#define PIN_COUNTER_USER 0
#define PIN_COUNTER_SO   1

static int pin_counter_id(const file_t *pin) {
    if (pin && pin == file_pin1) {
        return PIN_COUNTER_USER;
    }
    if (pin && pin == file_sopin) {
        return PIN_COUNTER_SO;
    }
    return -1;
}

static uint8_t pin_file_byte(uint16_t fid) {
    file_t *f = file_search(fid);
    return file_has_data(f) ? file_read_uint8(f) : 0;
}

static uint8_t pin_max_retries(const file_t *pin) {
    return pin_file_byte(pin->fid + 1);
}

/* Failures recorded in the old files, for migration. */
static uint8_t pin_file_failures(uint16_t pin_fid) {
    uint8_t max = pin_file_byte(pin_fid + 1), act = pin_file_byte(pin_fid + 2);
    return act < max ? (uint8_t)(max - act) : 0;
}

static bool pin_log_ready(void) {
    if (!counter_log_active()) {
        return false;
    }
    uint8_t carry[COUNTER_LOG_IDS] = { 0 };
    carry[PIN_COUNTER_USER] = pin_file_failures(EF_PIN1);
    carry[PIN_COUNTER_SO] = pin_file_failures(EF_SOPIN);
    return counter_log_open(carry) == PICOKEYS_OK;
}

/* Tries left before `pin` blocks; 0 means blocked. */
int pin_tries_left(const file_t *pin) {
    int id = pin_counter_id(pin);
    if (id >= 0 && pin_log_ready()) {
        int failures = counter_log_failures((uint8_t)id);
        int max = pin_max_retries(pin);
        if (failures < 0) {
            return 0;
        }
        return failures >= max ? 0 : max - failures;
    }
    return pin ? pin_file_byte(pin->fid + 2) : 0;
}

#if defined(HSM_COUNTER_TEST_HOOK)
#if !defined(ENABLE_EMULATION)
#error "HSM_COUNTER_TEST_HOOK is for emulator test builds only"
#endif
#include <stdlib.h>
#include <unistd.h>
/* Emulator test builds only: stops the process at a named point, as a power
   cut would, when PICO_HSM_CUT_AT names it. */
static void counter_test_cut(const char *point) {
    const char *cut = getenv("PICO_HSM_CUT_AT");
    if (cut && strcmp(cut, point) == 0) {
        fflush(stdout);
        _exit(3);
    }
}
#else
#define counter_test_cut(point) ((void)0)
#endif

int pin_reset_retries(const file_t *pin, bool force) {
    if (!pin) {
        return PICOKEYS_ERR_NULL_PARAM;
    }
    int id = pin_counter_id(pin);
    if (id >= 0 && pin_log_ready()) {
        if (!force && pin_tries_left(pin) == 0) {
            return PICOKEYS_ERR_BLOCKED;
        }
        if (counter_log_failures((uint8_t)id) == 0) {
            return PICOKEYS_OK;
        }
        return counter_log_reset((uint8_t)id);
    }
    const file_t *max = file_search(pin->fid + 1);
    const file_t *act = file_search(pin->fid + 2);
    if (!max || !act) {
        return PICOKEYS_ERR_FILE_NOT_FOUND;
    }
    uint8_t retries = file_read_uint8(act);
    if (retries == 0 && force == false) { // blocked
        return PICOKEYS_ERR_BLOCKED;
    }
    uint8_t max_retries = file_read_uint8(max);
    /* Most successful verifications find the counter already full. Writing
     * it anyway costs a flash commit, which erases the journal's redo sector
     * and the counter's sector, on every login. */
    if (retries == max_retries) {
        return PICOKEYS_OK;
    }
    retries = max_retries;
    int r = file_put_data((file_t *)act, CONST_BYTE_ARRAY(&retries, sizeof(retries)));
    flash_commit();
    return r;
}

int pin_wrong_retry(const file_t *pin) {
    if (!pin) {
        return PICOKEYS_ERR_NULL_PARAM;
    }
    const file_t *act = file_search(pin->fid + 2);
    if (!act) {
        return PICOKEYS_ERR_FILE_NOT_FOUND;
    }
    uint8_t retries = file_read_uint8(act);
    if (retries > 0) {
        retries -= 1;
        int r = file_put_data((file_t *)act, CONST_BYTE_ARRAY(&retries, sizeof(retries)));
        if (r != PICOKEYS_OK) {
            return r;
        }
        flash_commit();
        if (retries == 0) {
            return PICOKEYS_ERR_BLOCKED;
        }
        return retries;
    }
    return PICOKEYS_ERR_BLOCKED;
}

bool pka_enabled(void) {
    file_t *ef_puk = file_search(EF_PUKAUT);
    return file_has_data(ef_puk) && file_read_uint8(ef_puk) > 0;
}

static bool pka_quorum_met(void) {
    file_t *ef_puk = file_search(EF_PUKAUT);
    if (!file_has_data(ef_puk)) {
        return false;
    }
    const uint8_t *puk_data = file_get_data(ef_puk);
    uint8_t auts = 0;
    for (uint8_t i = 0; i < puk_data[0] && i < MAX_PUK; i++) {
        auts += puk_status[i];
    }
    return auts >= puk_data[2];
}

/* Grant or revoke user access under public key authentication.
 *
 * Either half of the pair can complete last -- the quorum may be reached
 * before the PIN is verified, or after it -- so both EXTERNAL AUTHENTICATE
 * and check_pin() call this rather than setting the flag themselves.
 *
 * HSM_OPT_COMBINED_AUTH (bit 0x10, what OpenSC sets for
 * --require-pka-and-pin) makes a verified user PIN necessary in addition to
 * the quorum. Without honouring it the option is stored and reported back as
 * "Public Key Authentication and PIN verification enforced" while access is
 * granted on the quorum alone.
 */
void hsm_update_user_auth(void) {
    bool granted;

    if (!pka_enabled()) {
        return;                 /* the PIN alone governs access */
    }
    granted = pka_quorum_met();
    if (granted && (get_device_options() & HSM_OPT_COMBINED_AUTH)) {
        granted = has_session_pin;
    }
    if (granted && !isUserAuthenticated) {
        hsm_object_authorization_session_invalidate();
    }
    isUserAuthenticated = granted;
}

uint16_t check_pin(const file_t *pin, const_byte_array_t data) {
    if (!file_has_data((file_t *) pin)) {
        return SW_REFERENCE_NOT_FOUND();
    }
    hsm_object_authorization_session_invalidate();
    if (pka_enabled() == false) {
        isUserAuthenticated = false;
    }
    has_session_pin = has_session_sopin = false;
    uint8_t dhash[32], off = 2;
    if (sizeof(dhash) == file_get_size(pin) - 1) { // Old style
        off = 1;
        double_hash_pin(data, dhash);
    }
    else if (sizeof(dhash) == file_get_size(pin) - 2) {
        /* before the attempt is counted: a failure here isn't a wrong PIN */
        if (pin_derive_verifier(data, dhash) != PICOKEYS_OK) {
            return SW_EXEC_ERROR();
        }
    }
    else {
        return SW_WRONG_DATA();
    }
    /* With the counter log: refuse a blocked PIN without writing, and put
       the attempt in flash before comparing, so a power cut at any later
       point costs the try. */
    int counter = pin_counter_id(pin);
    bool use_log = counter >= 0 && pin_log_ready();
    if (use_log) {
        if (pin_tries_left(pin) == 0) {
            mbedtls_platform_zeroize(dhash, sizeof(dhash));
            return SW_PIN_BLOCKED();
        }
        if (counter_log_attempt((uint8_t)counter) != PICOKEYS_OK) {
            mbedtls_platform_zeroize(dhash, sizeof(dhash));
            return SW_MEMORY_FAILURE();
        }
        counter_test_cut("after-attempt");
    }
    bool match = mbedtls_ct_memcmp(file_get_data(pin) + off, dhash, sizeof(dhash)) == 0;
    mbedtls_platform_zeroize(dhash, sizeof(dhash));
    if (!match) {
        if (use_log) {
            int left = pin_tries_left(pin);
            return left == 0 ? SW_PIN_BLOCKED() : set_res_sw(0x63, 0xc0 | (uint8_t)left);
        }
        int retries;
        if ((retries = pin_wrong_retry(pin)) < PICOKEYS_OK) {
            return SW_PIN_BLOCKED();
        }
        return set_res_sw(0x63, 0xc0 | (uint8_t)retries);
    }
    int r;
    if (use_log) {
        counter_test_cut("before-succeed");
        r = counter_log_succeed((uint8_t)counter);
    }
    else {
        r = pin_reset_retries(pin, false);
    }
    if (r == PICOKEYS_ERR_BLOCKED) {
        return SW_PIN_BLOCKED();
    }
    if (r != PICOKEYS_OK) {
        return SW_MEMORY_FAILURE();
    }
    if (off == 1) { // Upgrade PIN format
        if (r != PICOKEYS_OK) {
            return SW_MEMORY_FAILURE();
        }
        if (pin == file_pin1) {
            hash_multi(data, session_pin);
            has_session_pin = true;
        }
        else if (pin == file_sopin) {
            hash_multi(data, session_sopin);
            has_session_sopin = true;
        }
        uint8_t mkek[MKEK_SIZE_OLD]; // Old MKEK size, as it is encrypted with old PIN format
        r = load_mkek(mkek); //loads the MKEK with old format
        if (r != PICOKEYS_OK) {
            return SW_MEMORY_FAILURE();
        }
        if (pin == file_pin1) {
            r = pin_derive_session(data, session_pin);
        }
        else if (pin == file_sopin) {
            r = pin_derive_session(data, session_sopin);
        }
        if (r != PICOKEYS_OK) {
            mbedtls_platform_zeroize(mkek, sizeof(mkek));
            has_session_pin = has_session_sopin = false;
            return SW_EXEC_ERROR();
        }
        r = store_mkek(mkek); //stores the MKEK with new format
        mbedtls_platform_zeroize(mkek, sizeof(mkek));
        if (r != PICOKEYS_OK) {
            return SW_MEMORY_FAILURE();
        }

        uint8_t pin_data[34];
        pin_data[0] = (uint8_t)data.len;
        pin_data[1] = 1; // new format indicator
        r = pin_derive_verifier(data, pin_data + 2);
        if (r != PICOKEYS_OK) {
            return SW_EXEC_ERROR();
        }
        r = file_put_data((file_t *) pin, CONST_BYTE_ARRAY(pin_data, sizeof(pin_data)));
        if (r != PICOKEYS_OK) {
            return SW_MEMORY_FAILURE();
        }
        flash_commit();
    }
    if (pin == file_pin1) {
        if (pin_derive_session(data, session_pin) != PICOKEYS_OK) {
            return SW_EXEC_ERROR();
        }
        has_session_pin = true;
    }
    else if (pin == file_sopin) {
        if (pin_derive_session(data, session_sopin) != PICOKEYS_OK) {
            return SW_EXEC_ERROR();
        }
        has_session_sopin = true;
    }
    if (pka_enabled() == false) {
        isUserAuthenticated = true;
    }
    hsm_update_user_auth();
    if (pending_save_dkek != 0xff) {
        save_dkek_key(pending_save_dkek, NULL);
        pending_save_dkek = 0xff;
    }
    return SW_OK();
}

static uint8_t *hsm_key_metadata_cache;
static uint32_t hsm_key_metadata_cache_size;

static byte_array_t hsm_key_metadata_find(file_t *ef) {
    uint16_t logical_fid = hsm_key_logical_fid(ef);
    file_t *marker = file_search((HSM_OBJECT_PREFIX << 8) | (logical_fid & 0xff));
    if ((logical_fid >> 8) != KEY_PREFIX || !hsm_key_container_is_marker(marker)) {
        return meta_find(logical_fid);
    }

    uint32_t meta_size = 0;
    if (hsm_key_container_object_size((uint8_t)logical_fid, HSM_KEY_OBJECT_METADATA, true, &meta_size) != PICOKEYS_OK || meta_size == 0 || meta_size > UINT16_MAX) {
        return BYTE_ARRAY(NULL, 0);
    }
    if (meta_size > hsm_key_metadata_cache_size) {
        uint8_t *cache = (uint8_t *)realloc(hsm_key_metadata_cache, meta_size);
        if (!cache) {
            return BYTE_ARRAY(NULL, 0);
        }
        hsm_key_metadata_cache = cache;
        hsm_key_metadata_cache_size = meta_size;
    }
    byte_buffer_t metadata = BYTE_BUFFER(hsm_key_metadata_cache, meta_size);
    if (hsm_key_container_read((uint8_t)logical_fid, HSM_KEY_OBJECT_METADATA, FILE_OBJECT_OPERATION_READ, true, &metadata) != PICOKEYS_OK || metadata.len != meta_size) {
        return BYTE_ARRAY(NULL, 0);
    }
    return BYTE_ARRAY(hsm_key_metadata_cache, meta_size);
}

const_byte_array_t get_meta_tag(file_t *ef, uint16_t meta_tag) {
    if (ef == NULL) {
        return CONST_BYTE_ARRAY(NULL, 0);
    }
    byte_array_t metadata = hsm_key_metadata_find(ef);
    if (metadata.len > 0 && metadata.data != NULL) {
        uint8_t *p = NULL;
        tlv_item_t item;
        tlv_ctx_t ctxi;
        tlv_ctx_init(metadata, &ctxi);
        while (tlv_walk(&ctxi, &p, &item)) {
            if (item.tag == meta_tag) {
                return item.value;
            }
        }
    }
    return CONST_BYTE_ARRAY(NULL, 0);
}

void hsm_key_append_fci_metadata(uint8_t key_id) {
    if (meta_find((KEY_PREFIX << 8) | key_id).len > 0) {
        return;
    }
    file_t *marker = file_search((HSM_OBJECT_PREFIX << 8) | key_id);
    byte_array_t metadata = hsm_key_metadata_find(marker);
    if (metadata.len == 0 || metadata.len > UINT8_MAX || res_APDU_size > MAX_APDU_DATA - metadata.len - 3u) {
        return;
    }
    res_APDU[res_APDU_size++] = 0xa5;
    res_APDU[res_APDU_size++] = 0x81;
    res_APDU[res_APDU_size++] = (uint8_t)metadata.len;
    memcpy(res_APDU + res_APDU_size, metadata.data, metadata.len);
    res_APDU_size += metadata.len;
    res_APDU[1] = (uint8_t)res_APDU_size - 2u;
}

uint32_t get_key_counter(file_t *fkey) {
    const_byte_array_t meta_tag = get_meta_tag(fkey, 0x90);
    if (meta_tag.data) {
        return get_uint32_be(meta_tag.data);
    }
    return 0xffffffff;
}

bool key_has_purpose(file_t *ef, uint8_t purpose) {
    const_byte_array_t meta_tag = get_meta_tag(ef, 0x91);
    if (meta_tag.data) {
        for (size_t i = 0; i < meta_tag.len; i++) {
            if (meta_tag.data[i] == purpose) {
                return true;
            }
        }
        return false;
    }
    return true;
}

int decrement_key_counter(file_t *fkey) {
    if (!fkey) {
        return PICOKEYS_ERR_NULL_PARAM;
    }
    uint16_t logical_fid = hsm_key_logical_fid(fkey);
    byte_array_t metadata = hsm_key_metadata_find(fkey);
    if (metadata.len > 0 && metadata.data != NULL) {
        uint8_t *p = NULL;
        tlv_item_t item;
        uint8_t *cmeta = (uint8_t *)calloc(1, metadata.len);
        if (!cmeta) {
            return PICOKEYS_ERR_NO_MEMORY;
        }
        /* We cannot modify meta_data, as it comes from flash memory. It must be cpied to an aux buffer */
        memcpy(cmeta, metadata.data, metadata.len);
        tlv_ctx_t ctxi;
        tlv_ctx_init(metadata, &ctxi);
        while (tlv_walk(&ctxi, &p, &item)) {
            if (item.tag == 0x90) { // ofset tag
                uint32_t val = get_uint32_be(item.value.data);
                val--;
                put_uint32_be(val, cmeta + (item.value.data - metadata.data));
                file_t *marker = file_search((HSM_OBJECT_PREFIX << 8) | (logical_fid & 0xff));
                int r = hsm_key_container_is_marker(marker) ? hsm_key_container_store_object((uint8_t)logical_fid, HSM_KEY_OBJECT_METADATA, CONST_BYTE_ARRAY(cmeta, metadata.len)) : meta_add(logical_fid, CONST_BYTE_ARRAY(cmeta, metadata.len));
                free(cmeta);
                if (r != 0) {
                    return PICOKEYS_EXEC_ERROR;
                }
                flash_commit();
                return PICOKEYS_OK;
            }
        }
        free(cmeta);
    }
    return PICOKEYS_OK;     /* no counter */
}

// Resolves logical key identifiers across legacy and v1 physical records.
file_t *hsm_key_search(uint8_t key_id) {
    file_t *legacy = file_search((KEY_PREFIX << 8) | key_id);
    file_t *object = file_search((HSM_OBJECT_PREFIX << 8) | key_id);
    bool legacy_present = file_has_data(legacy);
    bool object_present = file_has_data(object);

    if (legacy_present && object_present) {
        return NULL;
    }
    if (object_present) {
        return object;
    }
    return legacy;
}

file_t *hsm_key_open_or_create(uint8_t key_id) {
    file_t *legacy = file_search((KEY_PREFIX << 8) | key_id);
    file_t *object = file_search((HSM_OBJECT_PREFIX << 8) | key_id);
    bool legacy_present = file_has_data(legacy);
    bool object_present = file_has_data(object);

    if (legacy_present && object_present) {
        return NULL;
    }
    if (legacy_present) {
        return legacy;
    }
    if (object_present) {
        return object;
    }
    // EF_KEY_DEV is a static persistent file and must survive HSM initialization.
    if (legacy) {
        return legacy;
    }
    if (object) {
        return object;
    }
    return file_new((HSM_OBJECT_PREFIX << 8) | key_id);
}

uint16_t hsm_key_logical_fid(const file_t *file) {
    if (file && (file->fid >> 8) == HSM_OBJECT_PREFIX) {
        return (KEY_PREFIX << 8) | (file->fid & 0xff);
    }
    return file ? file->fid : 0;
}

// Stores the private and public keys in flash
int store_keys(void *key_ctx, int type, uint8_t key_id) {
    int r = 0;
    uint16_t key_size = 0;
    uint16_t key_bits_bytes = 0;   /* modulus or key length, for the PRKD */
    uint8_t key_data[RSA_KEY_MAX_ENCODED] = { 0 }; // worst case
    if (type & PICOKEYS_KEY_RSA) {
        mbedtls_rsa_context *rsa = (mbedtls_rsa_context *) key_ctx;
        key_bits_bytes = (uint16_t)mbedtls_rsa_get_len(rsa);
        /* Format 2 (the full key, see rsa_key_encode), so loading need not
           rebuild it. Fall back to format 1 for an unbalanced key that does
           not split into equal halves. */
        if (rsa_key_encode(rsa, key_data, sizeof(key_data), &key_size) != PICOKEYS_OK) {
            key_size = (uint16_t)mbedtls_mpi_size(&rsa->P) + (uint16_t)mbedtls_mpi_size(&rsa->Q);
            mbedtls_mpi_write_binary(&rsa->P, key_data, key_size / 2);
            mbedtls_mpi_write_binary(&rsa->Q, key_data + key_size / 2, key_size / 2);
            key_bits_bytes = key_size;
        }
    }
    else if (type & PICOKEYS_KEY_EC) {
        mbedtls_ecdsa_context *ecdsa = (mbedtls_ecdsa_context *) key_ctx;
        size_t olen = 0;
        key_data[0] = ecdsa->grp.id & 0xff;
        mbedtls_ecp_write_key_ext(ecdsa, &olen, key_data + 1, sizeof(key_data) - 1);
        key_size = olen + 1;
    }
    else if (type & PICOKEYS_KEY_AES) {
        if (type == PICOKEYS_KEY_AES_128) {
            key_size = 16;
        }
        else if (type == PICOKEYS_KEY_AES_192) {
            key_size = 24;
        }
        else if (type == PICOKEYS_KEY_AES_256) {
            key_size = 32;
        }
        else if (type == PICOKEYS_KEY_AES_512) {
            key_size = 64;
        }
        memcpy(key_data, key_ctx, key_size);
    }
    else {
        return PICOKEYS_WRONG_DATA;
    }
    char key_id_str[4] = {0};
    sprintf(key_id_str, "%u", key_id);
    uint16_t private_key_size = key_size;
    uint16_t public_key_size = (type & PICOKEYS_KEY_RSA) ? key_bits_bytes : (type & PICOKEYS_KEY_EC) ? key_size - 1 : key_size;
    uint8_t prkd_data[4096 / 8];
    byte_buffer_t prkd = BYTE_BUFFER(prkd_data, sizeof(prkd_data));
    if (asn1_build_prkd_generic(CONST_BYTE_ARRAY(NULL, 0), CONST_BYTE_ARRAY((uint8_t *)key_id_str, (uint16_t)strlen(key_id_str)), public_key_size * 8, type, &prkd) == 0) {
        mbedtls_platform_zeroize(key_data, sizeof(key_data));
        return PICOKEYS_WRONG_DATA;
    }
    file_t *legacy = file_search((KEY_PREFIX << 8) | key_id);
    file_t *object = file_search((HSM_OBJECT_PREFIX << 8) | key_id);
    if (file_has_data(legacy) && file_has_data(object)) {
        mbedtls_platform_zeroize(key_data, sizeof(key_data));
        return PICOKEYS_WRONG_DATA;
    }
    file_t *existing = hsm_key_search(key_id);
    bool use_container = key_id != 0 && (hsm_key_container_is_marker(existing) || hsm_key_container_can_resume(key_id) || (!file_has_data(existing) && hsm_key_container_can_create(key_id)));
    if (use_container) {
        const_byte_array_t policy = hsm_object_authorization_key_policy();
        uint8_t key_domain = existing ? get_key_domain(existing) : 0;
        if (key_domain == UINT8_MAX) {
            key_domain = 0;
        }
        const hsm_key_container_write_t writes[] = {
            {
                .object_type = HSM_KEY_OBJECT_PRIVATE,
                .data = CONST_BYTE_ARRAY(key_data, private_key_size),
                .policy_id = HSM_OBJECT_KEY_POLICY_ID,
                .key_domain = key_domain,
                .protection = FILE_OBJECT_PROTECTION_AEAD_SECRET,
                .flags = FILE_OBJECT_FLAG_NON_EXPORTABLE
            },
            {
                .object_type = HSM_KEY_OBJECT_PRKD,
                .data = CONST_BYTE_ARRAY(prkd_data, prkd.len),
                .policy_id = HSM_KEY_INTERNAL_POLICY_ID,
                .protection = FILE_OBJECT_PROTECTION_AUTHENTICATED_PUBLIC,
                .flags = FILE_OBJECT_FLAG_GENERIC_READABLE
            },
            {
                .object_type = HSM_KEY_OBJECT_POLICY,
                .data = policy,
                .policy_id = HSM_KEY_INTERNAL_POLICY_ID,
                .protection = FILE_OBJECT_PROTECTION_AUTHENTICATED_PUBLIC
            }
        };
        r = hsm_key_container_update(key_id, writes, sizeof(writes) / sizeof(writes[0]));
    }
    else {
        file_t *fpk = hsm_key_open_or_create(key_id);
        if (!fpk) {
            mbedtls_platform_zeroize(key_data, sizeof(key_data));
            return PICOKEYS_ERR_MEMORY_FATAL;
        }
        r = mkek_store_file(fpk, CONST_BYTE_ARRAY(key_data, private_key_size));
    }
    if (r != PICOKEYS_OK) {
        mbedtls_platform_zeroize(key_data, sizeof(key_data));
        return r;
    }
    if (!use_container) {
        file_t *fpk = file_new((PRKD_PREFIX << 8) | key_id);
        r = file_put_data(fpk, CONST_BYTE_ARRAY(prkd_data, prkd.len));
        if (r != PICOKEYS_OK) {
            mbedtls_platform_zeroize(key_data, sizeof(key_data));
            return PICOKEYS_EXEC_ERROR;
        }
    }
    mbedtls_platform_zeroize(key_data, sizeof(key_data));
    flash_commit();
    return PICOKEYS_OK;
}

int find_and_store_meta_key(uint8_t key_id) {
    uint16_t meta_size = 0;
    uint8_t t90[4] = { 0xFF, 0xFF, 0xFF, 0xFE };
    tlv_ctx_t ctxi, ctxo[4] = { 0 };
    tlv_ctx_init(BYTE_ARRAY(apdu.data, (uint16_t)apdu.nc), &ctxi);
    for (uint16_t t = 0; t < 4; t++) {
        if (tlv_find_tag(&ctxi, 0x90 + t, &ctxo[t]) && tlv_len(&ctxo[t]) > 0) {
            meta_size += tlv_len_tag(0x90 + t, ctxo[t].len);
        }
    }
    if (tlv_len(&ctxo[0]) == 0) {
        uint16_t opts = get_device_options();
        if (opts & HSM_OPT_KEY_COUNTER_ALL) {
            ctxo[0].len = 4;
            ctxo[0].data = t90;
            meta_size += 6;
        }
    }
    if (meta_size) {
        uint8_t *meta = (uint8_t *) calloc(1, meta_size), *m = meta;
        for (uint8_t t = 0; t < 4; t++) {
            if (tlv_len(&ctxo[t]) > 0) {
                *m++ = 0x90 + t;
                m += tlv_format_len(ctxo[t].len, m);
                memcpy(m, ctxo[t].data, ctxo[t].len);
                m += ctxo[t].len;
            }
        }
        file_t *marker = file_search((HSM_OBJECT_PREFIX << 8) | key_id);
        int r = hsm_key_container_is_marker(marker) ? hsm_key_container_store_object(key_id, HSM_KEY_OBJECT_METADATA, CONST_BYTE_ARRAY(meta, meta_size)) : meta_add((KEY_PREFIX << 8) | key_id, CONST_BYTE_ARRAY(meta, (uint16_t)meta_size));
        free(meta);
        if (r != 0) {
            return PICOKEYS_EXEC_ERROR;
        }
    }
    return PICOKEYS_OK;
}

/* Presence for loading a private key. With presence on by default, the
   firmware's own use of the device key (key 0: signing the CVCs that
   INITIALIZE and KEYPAIR_GEN return, checking it during INITIALIZE, and
   secure-messaging key agreement) does not ask again. Those commands are
   either gated already or are protocol steps, and an extra unanswered
   request would make INITIALIZE fail or silently regenerate the device
   key. With REQUIRE_PRESENCE=OFF this is upstream's behaviour. */
static bool key_use_refused(bool internal_firmware) {
#ifdef PICOKEYS_PRESENCE_DEFAULT_ON
    if (internal_firmware) {
        return false;
    }
#else
    (void)internal_firmware;
#endif
    return wait_button_pressed();
}

/* RSA private keys inside key files.

   Format 1, the original: P || Q, each half the modulus length. Loading
   rebuilds the rest (modulus, private exponent, CRT values) and checks the
   key on every use: about 185 ms for RSA-2048 on the RP2350.

   Format 2: 0x02, E (4 bytes, big-endian), then P, Q (h bytes each), D
   (2h), DP, DQ, QP (h each), where h is half the modulus length. Loading
   only parses; mbedtls_rsa_complete() then just multiplies P and Q. Key
   files are AEAD-protected, and mbedtls checks every private-key result
   against glitches, so the per-load check is not repeated.

   Format 1 is always even in length and format 2 always odd (5 + 7h, with
   h even), so the length tells them apart; the leading byte confirms it.
   Format 1 files keep working and are not rewritten. */
#define RSA_KEY_FORMAT_FULL 0x02

int rsa_key_encode(mbedtls_rsa_context *rsa, uint8_t *out, size_t capacity, uint16_t *len) {
    size_t n = mbedtls_rsa_get_len(rsa), h = n / 2;
    if (!out || !len || n == 0 || (n & 1) || 5 + 7 * h > capacity) {
        return PICOKEYS_WRONG_DATA;
    }
    uint8_t *p = out;
    *p++ = RSA_KEY_FORMAT_FULL;
    if (mbedtls_mpi_write_binary(&rsa->E, p, 4) != 0) {
        return PICOKEYS_WRONG_DATA;
    }
    p += 4;
    const mbedtls_mpi *parts[] = { &rsa->P, &rsa->Q, &rsa->D, &rsa->DP, &rsa->DQ, &rsa->QP };
    const size_t sizes[] = { h, h, 2 * h, h, h, h };
    for (size_t i = 0; i < sizeof(sizes) / sizeof(sizes[0]); i++) {
        if (mbedtls_mpi_write_binary(parts[i], p, sizes[i]) != 0) {
            mbedtls_platform_zeroize(out, capacity);
            return PICOKEYS_WRONG_DATA;
        }
        p += sizes[i];
    }
    *len = (uint16_t)(p - out);
    return PICOKEYS_OK;
}

int rsa_key_decode(mbedtls_rsa_context *ctx, const uint8_t *data, uint16_t len) {
    if (!ctx || !data || len == 0) {
        return PICOKEYS_WRONG_DATA;
    }
    if ((len & 1) && len > 5 && data[0] == RSA_KEY_FORMAT_FULL && (len - 5) % 7 == 0) {
        size_t h = (size_t)(len - 5) / 7;
        const uint8_t *p = data + 5;
        mbedtls_mpi *parts[] = { &ctx->P, &ctx->Q, &ctx->D, &ctx->DP, &ctx->DQ, &ctx->QP };
        const size_t sizes[] = { h, h, 2 * h, h, h, h };
        if (mbedtls_mpi_read_binary(&ctx->E, data + 1, 4) != 0) {
            return PICOKEYS_WRONG_DATA;
        }
        for (size_t i = 0; i < sizeof(sizes) / sizeof(sizes[0]); i++) {
            if (mbedtls_mpi_read_binary(parts[i], p, sizes[i]) != 0) {
                return PICOKEYS_WRONG_DATA;
            }
            p += sizes[i];
        }
        /* With P, Q, D, E and the CRT values present, this only computes
           N = P * Q and checks the context's shape. */
        return mbedtls_rsa_complete(ctx) == 0 ? PICOKEYS_OK : PICOKEYS_WRONG_DATA;
    }
    if (len & 1) {
        return PICOKEYS_WRONG_DATA;
    }
    /* Format 1: P || Q with E = 65537; rebuild and check. */
    if (mbedtls_mpi_read_binary(&ctx->P, data, len / 2) != 0 ||
        mbedtls_mpi_read_binary(&ctx->Q, data + len / 2, len / 2) != 0 ||
        mbedtls_mpi_lset(&ctx->E, 0x10001) != 0) {
        return PICOKEYS_WRONG_DATA;
    }
    if (mbedtls_rsa_import(ctx, NULL, &ctx->P, &ctx->Q, NULL, &ctx->E) != 0 ||
        mbedtls_rsa_complete(ctx) != 0 ||
        mbedtls_rsa_check_privkey(ctx) != 0) {
        return PICOKEYS_WRONG_DATA;
    }
    return PICOKEYS_OK;
}

int load_private_key_rsa(mbedtls_rsa_context *ctx, file_t *fkey, uint16_t operation, bool internal_firmware) {
    if (key_use_refused(internal_firmware)) { // timeout or cancelled
        return PICOKEYS_VERIFICATION_FAILED;
    }

    uint8_t kdata[RSA_KEY_MAX_ENCODED];
    byte_buffer_t key = BYTE_BUFFER(kdata, sizeof(kdata));
    bench_t bench = bench_begin();
    int unwrap = mkek_load_key_file(fkey, &key, operation, internal_firmware);
    bench_end(BENCH_RSA_UNWRAP, (uint32_t)key.len * 8, bench);
    if (unwrap != PICOKEYS_OK || key.len == 0 || key.len > sizeof(kdata)) {
        mbedtls_platform_zeroize(kdata, sizeof(kdata));
        return PICOKEYS_WRONG_DATA;
    }
    bench = bench_begin();
    int r = rsa_key_decode(ctx, kdata, (uint16_t)key.len);
    bench_end(BENCH_RSA_RECONSTRUCT, (uint32_t)mbedtls_rsa_get_len(ctx) * 8, bench);
    mbedtls_platform_zeroize(kdata, sizeof(kdata));
    if (r != PICOKEYS_OK) {
        mbedtls_rsa_free(ctx);
    }
    return r;
}

int load_private_key_ec(mbedtls_ecp_keypair *ctx, file_t *fkey, uint16_t operation, bool internal_firmware) {
    if (key_use_refused(internal_firmware)) { // timeout or cancelled
        return PICOKEYS_VERIFICATION_FAILED;
    }

    uint8_t kdata[67]; // Worst case, 521 bit + 1byte
    byte_buffer_t key = BYTE_BUFFER(kdata, sizeof(kdata));
    bench_t bench = bench_begin();
    int unwrap = mkek_load_key_file(fkey, &key, operation, internal_firmware);
    if (unwrap != PICOKEYS_OK || key.len < 2 || key.len > sizeof(kdata)) {
        return PICOKEYS_WRONG_DATA;
    }
    bench_end(BENCH_EC_UNWRAP, kdata[0], bench);
    uint16_t key_size = (uint16_t)key.len;
    mbedtls_ecp_group_id gid = kdata[0];
    int r = mbedtls_ecp_read_key(gid, ctx, kdata + 1, key_size - 1);
    if (r != 0) {
        mbedtls_platform_zeroize(kdata, sizeof(kdata));
        mbedtls_ecp_keypair_free(ctx);
        return PICOKEYS_EXEC_ERROR;
    }
    mbedtls_platform_zeroize(kdata, sizeof(kdata));
    r = mbedtls_ecp_keypair_calc_public(ctx, random_fill_iterator, NULL);
    if (r != 0) {
        mbedtls_ecp_keypair_free(ctx);
        return PICOKEYS_EXEC_ERROR;
    }
    return PICOKEYS_OK;
}
int load_private_key_ecdh(mbedtls_ecp_keypair *ctx, file_t *fkey, uint16_t operation, bool internal_firmware) {
    return load_private_key_ec(ctx, fkey, operation, internal_firmware);
}

#define INS_VERIFY                  0x20
#define INS_MSE                     0x22
#define INS_CHANGE_PIN              0x24
#define INS_PSO                     0x2A
#define INS_RESET_RETRY             0x2C
#define INS_KEYPAIR_GEN             0x46
#define INS_KEY_GEN                 0x48
#define INS_BIP_SLIP                0x4A
#define INS_INITIALIZE              0x50
#define INS_KEY_DOMAIN              0x52
#define INS_PUK_AUTH                0x54
#define INS_LIST_KEYS               0x58
#define INS_DECRYPT_ASYM            0x62
#define INS_EXTRAS                  0x64
#define INS_SIGNATURE               0x68
#define INS_WRAP                    0x72
#define INS_UNWRAP                  0x74
#define INS_DERIVE_ASYM             0x76
#define INS_CIPHER_SYM              0x78
#define INS_EXTERNAL_AUTHENTICATE   0x82
#define INS_CHALLENGE               0x84
#define INS_GENERAL_AUTHENTICATE    0x86
#define INS_SELECT_FILE             0xA4
#define INS_READ_BINARY             0xB0
#define INS_READ_BINARY_ODD         0xB1
#define INS_UPDATE_EF               0xD7
#define INS_DELETE_FILE             0xE4
#define INS_BENCHMARK               0xBE

static const cmd_t cmds[] = {
    { INS_SELECT_FILE, cmd_select },
    { INS_LIST_KEYS, cmd_list_keys },
    { INS_READ_BINARY, cmd_read_binary },
    { INS_READ_BINARY_ODD, cmd_read_binary },
    { INS_VERIFY, cmd_verify },
    { INS_RESET_RETRY, cmd_reset_retry },
    { INS_CHALLENGE, cmd_challenge },
    { INS_INITIALIZE, cmd_initialize },
    { INS_KEY_DOMAIN, cmd_key_domain },
    { INS_KEYPAIR_GEN, cmd_keypair_gen },
    { INS_UPDATE_EF, cmd_update_ef },
    { INS_DELETE_FILE, cmd_delete_file },
    { INS_CHANGE_PIN, cmd_change_pin },
    { INS_KEY_GEN, cmd_key_gen },
    { INS_SIGNATURE, cmd_signature },
    { INS_WRAP, cmd_key_wrap },
    { INS_UNWRAP, cmd_key_unwrap },
    { INS_DECRYPT_ASYM, cmd_decrypt_asym },
    { INS_CIPHER_SYM, cmd_cipher_sym },
    { INS_DERIVE_ASYM, cmd_derive_asym },
    { INS_EXTRAS, cmd_extras },
    { INS_MSE, cmd_mse },
    { INS_GENERAL_AUTHENTICATE, cmd_general_authenticate },
    { INS_PUK_AUTH, cmd_puk_auth },
    { INS_PSO, cmd_pso },
    { INS_EXTERNAL_AUTHENTICATE, cmd_external_authenticate },
    { INS_BIP_SLIP, cmd_bip_slip },
#ifdef PICOKEYS_BENCHMARK
    { INS_BENCHMARK, cmd_benchmark },
#endif
    { 0x00, 0x0 }
};

int sc_hsm_process_apdu(void) {
    uint32_t ne = apdu.ne;
    hsm_object_authorization_command_set_secure_messaging(false);
    int r = sm_unwrap();
    if (r != PICOKEYS_OK) {
        return SW_DATA_INVALID();
    }
    hsm_object_authorization_command_set_secure_messaging(((CLA(apdu) >> 2) & 0x3) != 0);
    for (const cmd_t *cmd = cmds; cmd->ins != 0x00; cmd++) {
        if (cmd->ins == INS(apdu)) {
            bench_t bench = bench_begin();
            int res = cmd->cmd_handler();
            bench_end(BENCH_APDU, cmd->ins, bench);
            hsm_object_authorization_command_set_secure_messaging(false);
            if (sm_wrap() != PICOKEYS_OK) {
                return SW_WRONG_LENGTH();
            }
            if ((CLA(apdu) >> 2) & 0x3) {
                apdu.ne = ne;
            }
            return res;
        }
    }
    hsm_object_authorization_command_set_secure_messaging(false);
    return SW_INS_NOT_SUPPORTED();
}
