/*
 * This file is part of the Pico HSM distribution (https://github.com/polhenarejos/pico-hsm).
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

/*
 * BENCHMARK (INS 0xBE). Only in builds with -DPICOKEYS_BENCHMARK=ON.
 *
 *   P1=00        info: wire version, platform (device/emulator), cycle
 *                counter present, clk_sys, probe count
 *   P1=01 P2=n   probe records, page n
 *   P1=02        clear the probe table
 *   P1=03        heap and stack figures
 *   P1=10 P2=t   run synthetic test t (see bench_test_t), then read P1=01
 *
 * The synthetic tests use throwaway keys and random data made here and
 * freed before returning. Nothing stored on the device is read, and the
 * responses carry timings and sizes only. No PIN is needed.
 */

#ifdef PICOKEYS_BENCHMARK

#include "sc_hsm.h"
#include "random.h"
#include "mbedtls/aes.h"
#include "mbedtls/gcm.h"
#include "mbedtls/sha256.h"
#include "mbedtls/sha512.h"
#include "mbedtls/rsa.h"
#include "mbedtls/ecdsa.h"
#include "mbedtls/ecdh.h"
#include "mbedtls/platform_util.h"
#if defined(PICO_PLATFORM)
#include "pico/rand.h"
#endif

typedef enum {
    BENCH_TEST_SHA = 0x01,
    BENCH_TEST_AES = 0x02,
    BENCH_TEST_RNG = 0x03,
    BENCH_TEST_EC = 0x04,
    BENCH_TEST_RSA2048 = 0x05,
    BENCH_TEST_RSA3072 = 0x06,
    BENCH_TEST_RSA4096 = 0x07,
    BENCH_TEST_RSA2048_SPLIT = 0x08,
} bench_test_t;

#define BENCH_ITER 8
#define BENCH_BUF 2048

static uint8_t bench_buf[BENCH_BUF];
static uint8_t bench_out[BENCH_BUF];

static int test_sha(void) {
    static const uint16_t sizes[] = { 64, 1024, 2048 };
    uint8_t md[64];
    random_fill_buffer(BYTE_ARRAY(bench_buf, sizeof(bench_buf)));
    for (size_t s = 0; s < sizeof(sizes) / sizeof(sizes[0]); s++) {
        for (int i = 0; i < BENCH_ITER; i++) {
            bench_t t = bench_begin();
            mbedtls_sha256(bench_buf, sizes[s], md, 0);
            bench_end(BENCH_SHA256, sizes[s], t);
            t = bench_begin();
            mbedtls_sha512(bench_buf, sizes[s], md, 0);
            bench_end(BENCH_SHA512, sizes[s], t);
        }
    }
    return 0;
}

#ifdef MBEDTLS_SHA256_ALT
/* Checks the RP2350 hardware SHA-256 shim (sha256_alt.c) where it can go
   wrong: abandoned hashes, starting again without finishing, SHA-224 reuse,
   clones and contexts never started. Returns one bit per failed check.
   `skip_restart` leaves out check 2, which hangs on the old shim. */
static uint8_t test_sha256_hw(bool skip_restart) {
    static const uint8_t abc256[32] = {
        0xba, 0x78, 0x16, 0xbf, 0x8f, 0x01, 0xcf, 0xea, 0x41, 0x41, 0x40, 0xde, 0x5d, 0xae, 0x22, 0x23,
        0xb0, 0x03, 0x61, 0xa3, 0x96, 0x17, 0x7a, 0x9c, 0xb4, 0x10, 0xff, 0x61, 0xf2, 0x00, 0x15, 0xad
    };
    static const uint8_t abc224[28] = {
        0x23, 0x09, 0x7d, 0x22, 0x34, 0x05, 0xd8, 0x22, 0x86, 0x42, 0xa4, 0x77, 0xbd, 0xa2, 0x55, 0xb3,
        0x2a, 0xad, 0xbc, 0xe4, 0xbd, 0xa0, 0xb3, 0xf7, 0xe3, 0x6c, 0x9d, 0xa7
    };
    static const uint8_t abc[3] = { 'a', 'b', 'c' };
    uint8_t md[32];
    uint8_t failed = 0;
    mbedtls_sha256_context a, b;

    /* 0: a plain hash */
    if (mbedtls_sha256(abc, 3, md, 0) != 0 || memcmp(md, abc256, 32) != 0) {
        failed |= 1u << 0;
    }
    /* 1: 20 hashes abandoned, then a plain one (each used to keep a DMA
       channel; after about 16 starting failed) */
    for (int i = 0; i < 20; i++) {
        mbedtls_sha256_init(&a);
        mbedtls_sha256_starts(&a, 0);
        mbedtls_sha256_update(&a, abc, 3);
        mbedtls_sha256_free(&a);
    }
    if (mbedtls_sha256(abc, 3, md, 0) != 0 || memcmp(md, abc256, 32) != 0) {
        failed |= 1u << 1;
    }
    /* 2: starting again without finishing (used to wait forever) */
    int r = 0;
    if (!skip_restart) {
        mbedtls_sha256_init(&a);
        r = mbedtls_sha256_starts(&a, 0);
        r |= mbedtls_sha256_update(&a, md, sizeof(md));
        r |= mbedtls_sha256_starts(&a, 0);
        r |= mbedtls_sha256_update(&a, abc, 3);
        r |= mbedtls_sha256_finish(&a, md);
        mbedtls_sha256_free(&a);
        if (r != 0 || memcmp(md, abc256, 32) != 0) {
            failed |= 1u << 2;
        }
    }
    /* 3: SHA-224 twice on one context (finishing used to free it, and the
       second round then went to the hardware) */
    mbedtls_sha256_init(&a);
    for (int i = 0; i < 2; i++) {
        memset(md, 0, sizeof(md));
        if (mbedtls_sha256_starts(&a, 1) != 0 || mbedtls_sha256_update(&a, abc, 3) != 0 ||
            mbedtls_sha256_finish(&a, md) != 0 || memcmp(md, abc224, 28) != 0) {
            failed |= 1u << 3;
        }
    }
    mbedtls_sha256_free(&a);
    /* 4: a clone of a started SHA-256 can't be used, and freeing it
       leaves the original working */
    mbedtls_sha256_init(&a);
    mbedtls_sha256_init(&b);
    r = mbedtls_sha256_starts(&a, 0);
    r |= mbedtls_sha256_update(&a, abc, 2);
    mbedtls_sha256_clone(&b, &a);
    if (mbedtls_sha256_update(&b, abc, 1) == 0) {
        failed |= 1u << 4;
    }
    mbedtls_sha256_free(&b);
    r |= mbedtls_sha256_update(&a, abc + 2, 1);
    r |= mbedtls_sha256_finish(&a, md);
    mbedtls_sha256_free(&a);
    if (r != 0 || memcmp(md, abc256, 32) != 0) {
        failed |= 1u << 4;
    }
    /* 5: a context never started fails, and a plain hash still works */
    mbedtls_sha256_init(&a);
    if (mbedtls_sha256_update(&a, abc, 3) == 0 || mbedtls_sha256_finish(&a, md) == 0) {
        failed |= 1u << 5;
    }
    mbedtls_sha256_free(&a);
    if (mbedtls_sha256(abc, 3, md, 0) != 0 || memcmp(md, abc256, 32) != 0) {
        failed |= 1u << 5;
    }
    return failed;
}
#endif

#ifdef PICO_RP2350
#include "hardware/structs/trng.h"
#include "hardware/sync.h"

/* TRNG measurements, for choosing the health-test settings: the hardware
   checks (von Neumann with its 32-same-bits test, CRNGT, autocorrelation)
   that pico_rand turns off, per chain length and sample spacing. Each block
   is taken under pico_rand's spinlock and sets the TRNG up itself, since
   pico_rand reprograms it on every refill (and so also undoes ours). */

static const uint32_t trng_sample_cnts[] = { 0, 4, 8, 16, 32, 64, 128, 256, 512, 1024, 4096, 0xffff };

#define TRNG_ERRS (TRNG_RNG_ISR_VN_ERR_BITS | TRNG_RNG_ISR_CRNGT_ERR_BITS | TRNG_RNG_ISR_AUTOCORR_ERR_BITS)

typedef struct {
    uint32_t blocks, timeouts, vn, crngt, autocorr, resets;
    uint32_t total_us, max_us;
} trng_stats_t;

/* One 192-bit block with the given setup. Returns the RNG_ISR bits seen
   (EHR_VALID set on success), and the block in `out` when valid. */
static uint32_t trng_block(uint32_t chain, uint32_t cnt, uint32_t debug, uint32_t out[6], uint32_t *took_us) {
    spin_lock_t *lock = spin_lock_instance(PICO_SPINLOCK_ID_RAND);
    uint32_t save = spin_lock_blocking(lock);
    trng_hw->rnd_source_enable = 0;
    trng_hw->trng_config = chain;
    trng_hw->sample_cnt1 = cnt;
    trng_hw->trng_debug_control = debug;
    trng_hw->rng_icr = -1u;
    trng_hw->rst_bits_counter = 1;
    trng_hw->rnd_source_enable = 1;
    uint64_t t0 = time_us_64(), deadline = t0 + 50000;
    uint32_t seen = 0;
    while (true) {
        uint32_t isr = trng_hw->rng_isr;
        seen |= isr;
        if (isr & TRNG_ERRS) {
            trng_hw->rng_icr = isr & TRNG_ERRS;
        }
        if (isr & (TRNG_RNG_ISR_EHR_VALID_BITS | TRNG_RNG_ISR_AUTOCORR_ERR_BITS)) {
            break;      /* the TRNG stops after an autocorrelation failure */
        }
        if (time_us_64() > deadline) {
            break;
        }
    }
    *took_us = (uint32_t)(time_us_64() - t0);
    if (seen & TRNG_RNG_ISR_EHR_VALID_BITS) {
        for (int i = 0; i < 6; i++) {
            out[i] = trng_hw->ehr_data[i];
        }
    }
    trng_hw->rng_icr = -1u;
    if (seen & TRNG_RNG_ISR_AUTOCORR_ERR_BITS) {
        trng_hw->trng_sw_reset = 1;
    }
    trng_hw->trng_debug_control = -1u;      /* as pico_rand leaves it */
    spin_unlock(lock, save);
    return seen;
}

static uint16_t trng_health(uint8_t p2, uint8_t *out) {
    uint32_t chain = p2 & 3, idx = p2 >> 2;
    if (idx >= count_of(trng_sample_cnts)) {
        return 0;
    }
    trng_stats_t s = { 0 };
    uint32_t block[6];
    int n = trng_sample_cnts[idx] <= 256 ? 2000 : 200;     /* wide spacings are slow */
    for (int i = 0; i < n; i++) {
        uint32_t took;
        uint32_t seen = trng_block(chain, trng_sample_cnts[idx], 0, block, &took);
        s.blocks++;
        s.total_us += took;
        if (took > s.max_us) {
            s.max_us = took;
        }
        s.vn += !!(seen & TRNG_RNG_ISR_VN_ERR_BITS);
        s.crngt += !!(seen & TRNG_RNG_ISR_CRNGT_ERR_BITS);
        s.autocorr += !!(seen & TRNG_RNG_ISR_AUTOCORR_ERR_BITS);
        s.resets += !!(seen & TRNG_RNG_ISR_AUTOCORR_ERR_BITS);
        s.timeouts += !(seen & (TRNG_RNG_ISR_EHR_VALID_BITS | TRNG_RNG_ISR_AUTOCORR_ERR_BITS));
    }
    mbedtls_platform_zeroize(block, sizeof(block));
    uint32_t v[] = { trng_sample_cnts[idx], chain, s.blocks, s.timeouts, s.vn, s.crngt, s.autocorr, s.total_us, s.max_us };
    for (size_t i = 0; i < count_of(v); i++) {
        put_uint32_be(v[i], out + 4 * i);
    }
    return (uint16_t)(4 * count_of(v));
}

/* Blocks with every check bypassed (what pico_rand reads today), or with
   the checks on (`debug` 0); blocks that fail a check are left out. */
static uint16_t trng_dump(uint8_t p2, uint32_t debug, uint8_t *out, uint16_t max) {
    uint32_t chain = p2 & 3, idx = p2 >> 2;
    if (idx >= count_of(trng_sample_cnts)) {
        return 0;
    }
    uint16_t n = 0;
    uint32_t block[6], took;
    while (n + 24 <= max) {
        uint32_t seen = trng_block(chain, trng_sample_cnts[idx], debug, block, &took);
        if (!(seen & TRNG_RNG_ISR_EHR_VALID_BITS)) {
            break;
        }
        if (seen & TRNG_ERRS) {
            continue;
        }
        memcpy(out + n, block, 24);
        n += 24;
    }
    mbedtls_platform_zeroize(block, sizeof(block));
    return n;
}
#endif

static int test_aes(void) {
    static const uint16_t bits[] = { 128, 256 };
    uint8_t key[32], iv[16], tag[16];
    int r = 0;
    random_fill_buffer(BYTE_ARRAY(bench_buf, 1024));
    for (size_t k = 0; k < 2 && r == 0; k++) {
        random_fill_buffer(BYTE_ARRAY(key, sizeof(key)));
        mbedtls_aes_context aes;
        mbedtls_aes_init(&aes);
        for (int i = 0; i < BENCH_ITER && r == 0; i++) {
            memset(iv, 0, sizeof(iv));
            bench_t t = bench_begin();
            r = mbedtls_aes_setkey_enc(&aes, key, bits[k]);
            if (r == 0) {
                r = mbedtls_aes_crypt_cbc(&aes, MBEDTLS_AES_ENCRYPT, 1024, iv, bench_buf, bench_out);
            }
            bench_end(BENCH_AES_CBC_ENC, bits[k], t);
            memset(iv, 0, sizeof(iv));
            t = bench_begin();
            if (r == 0) {
                r = mbedtls_aes_setkey_dec(&aes, key, bits[k]);
            }
            if (r == 0) {
                r = mbedtls_aes_crypt_cbc(&aes, MBEDTLS_AES_DECRYPT, 1024, iv, bench_out, bench_out + 1024);
            }
            bench_end(BENCH_AES_CBC_DEC, bits[k], t);
        }
        mbedtls_aes_free(&aes);

        mbedtls_gcm_context gcm;
        mbedtls_gcm_init(&gcm);
        r = r ? r : mbedtls_gcm_setkey(&gcm, MBEDTLS_CIPHER_ID_AES, key, bits[k]);
        for (int i = 0; i < BENCH_ITER && r == 0; i++) {
            random_fill_buffer(BYTE_ARRAY(iv, 12));
            bench_t t = bench_begin();
            r = mbedtls_gcm_crypt_and_tag(&gcm, MBEDTLS_GCM_ENCRYPT, 1024, iv, 12, NULL, 0, bench_buf, bench_out, sizeof(tag), tag);
            bench_end(BENCH_AES_GCM_ENC, bits[k], t);
        }
        mbedtls_gcm_free(&gcm);
    }
    mbedtls_platform_zeroize(key, sizeof(key));
    return r;
}

static int test_rng(void) {
    static const uint16_t sizes[] = { 32, 256, 1024 };
    for (size_t s = 0; s < sizeof(sizes) / sizeof(sizes[0]); s++) {
        for (int i = 0; i < BENCH_ITER; i++) {
            /* random_fill_iterator records BENCH_RNG_FILL itself */
            random_fill_buffer(BYTE_ARRAY(bench_buf, sizes[s]));
        }
    }
#if defined(PICO_PLATFORM)
    for (int i = 0; i < 64; i++) {
        bench_t t = bench_begin();
        volatile uint64_t v = get_rand_64();
        (void)v;
        bench_end(BENCH_RNG_HW64, 0, t);
    }
#endif
    mbedtls_platform_zeroize(bench_buf, sizeof(bench_buf));
    return 0;
}

static int test_ec(void) {
    static const mbedtls_ecp_group_id curves[] = { MBEDTLS_ECP_DP_SECP256R1, MBEDTLS_ECP_DP_SECP384R1, MBEDTLS_ECP_DP_SECP521R1, MBEDTLS_ECP_DP_SECP256K1 };
    uint8_t hash[32], sig[MBEDTLS_ECDSA_MAX_LEN], secret[MBEDTLS_ECP_MAX_BYTES];
    int r = 0;
    random_fill_buffer(BYTE_ARRAY(hash, sizeof(hash)));
    for (size_t c = 0; c < sizeof(curves) / sizeof(curves[0]) && r == 0; c++) {
        mbedtls_ecdsa_context a, b;
        mbedtls_ecdsa_init(&a);
        mbedtls_ecdsa_init(&b);
        bench_t t = bench_begin();
        r = mbedtls_ecdsa_genkey(&a, curves[c], random_fill_iterator, NULL);
        bench_end(BENCH_EC_KEYGEN, curves[c], t);
        if (r == 0) {
            r = mbedtls_ecdsa_genkey(&b, curves[c], random_fill_iterator, NULL);
        }
        for (int i = 0; i < 4 && r == 0; i++) {
            size_t olen = 0;
            t = bench_begin();
            r = mbedtls_ecdsa_write_signature(&a, MBEDTLS_MD_SHA256, hash, sizeof(hash), sig, sizeof(sig), &olen, random_fill_iterator, NULL);
            bench_end(BENCH_ECDSA_SIGN, curves[c], t);
            if (r == 0) {
                t = bench_begin();
                r = mbedtls_ecdsa_read_signature(&a, hash, sizeof(hash), sig, olen);
                bench_end(BENCH_ECDSA_VERIFY, curves[c], t);
            }
            if (r == 0) {
                mbedtls_mpi z;
                mbedtls_mpi_init(&z);
                t = bench_begin();
                r = mbedtls_ecdh_compute_shared(&a.MBEDTLS_PRIVATE(grp), &z, &b.MBEDTLS_PRIVATE(Q), &a.MBEDTLS_PRIVATE(d), random_fill_iterator, NULL);
                bench_end(BENCH_ECDH, curves[c], t);
                if (r == 0) {
                    r = mbedtls_mpi_write_binary(&z, secret, mbedtls_mpi_size(&z));
                }
                mbedtls_mpi_free(&z);
            }
        }
        mbedtls_ecdsa_free(&a);
        mbedtls_ecdsa_free(&b);
    }
    mbedtls_platform_zeroize(secret, sizeof(secret));
    return r;
}

/* Key generation, then what the HSM does for each private-key command:
 * load the stored key into a fresh context (rsa_key_decode, the same
 * function load_private_key_rsa uses, on the format store_keys writes),
 * then sign or decrypt. Each operation gets its own fresh context, as in
 * the firmware, so both include mbedtls's first-use blinding setup. */
static int test_rsa(unsigned int bits) {
    mbedtls_rsa_context key, ctx;
    uint8_t hash[32];
    static uint8_t blob[RSA_KEY_MAX_ENCODED];
    uint16_t blob_len = 0;
    size_t len = bits / 8;
    int r;

    mbedtls_rsa_init(&key);
    mbedtls_rsa_init(&ctx);
    random_fill_buffer(BYTE_ARRAY(hash, sizeof(hash)));

    bench_t t = bench_begin();
    r = mbedtls_rsa_gen_key(&key, random_fill_iterator, NULL, bits, 65537);
    bench_end(BENCH_RSA_KEYGEN, bits, t);
    if (r == 0 && rsa_key_encode(&key, blob, sizeof(blob), &blob_len) != PICOKEYS_OK) {
        r = -1;
    }

    for (int i = 0; i < 4 && r == 0; i++) {
        mbedtls_rsa_free(&ctx);
        mbedtls_rsa_init(&ctx);
        t = bench_begin();
        r = rsa_key_decode(&ctx, blob, blob_len) == PICOKEYS_OK ? 0 : -1;
        bench_end(BENCH_RSA_RECONSTRUCT, bits, t);

        if (r == 0) {
            t = bench_begin();
            r = mbedtls_rsa_pkcs1_sign(&ctx, random_fill_iterator, NULL, MBEDTLS_MD_SHA256, sizeof(hash), hash, bench_out);
            bench_end(BENCH_RSA_SIGN, bits, t);
        }
        if (r == 0) {
            t = bench_begin();
            r = mbedtls_rsa_pkcs1_verify(&ctx, MBEDTLS_MD_SHA256, sizeof(hash), hash, bench_out);
            bench_end(BENCH_RSA_VERIFY, bits, t);
        }
        if (r == 0) {
            /* Raw private operation on a value below N, as DECIPHER does,
               on its own freshly loaded context. */
            mbedtls_rsa_free(&ctx);
            mbedtls_rsa_init(&ctx);
            r = rsa_key_decode(&ctx, blob, blob_len) == PICOKEYS_OK ? 0 : -1;
            random_fill_buffer(BYTE_ARRAY(bench_buf, len));
            bench_buf[0] = 0;
            t = bench_begin();
            if (r == 0) {
                r = mbedtls_rsa_private(&ctx, random_fill_iterator, NULL, bench_buf, bench_out);
            }
            bench_end(BENCH_RSA_DECRYPT, bits, t);
        }
    }

    mbedtls_rsa_free(&key);
    mbedtls_rsa_free(&ctx);
    mbedtls_platform_zeroize(blob, sizeof(blob));
    mbedtls_platform_zeroize(bench_buf, sizeof(bench_buf));
    mbedtls_platform_zeroize(bench_out, sizeof(bench_out));
    return r;
}

/* Where the first private operation on a freshly loaded key spends its
 * time: the Montgomery constants (RN, RP, RQ, which depend only on the
 * key and could be stored with it) or the blinding values (random for
 * each context, so they cannot). Per round, on one generated key:
 *   cold: fresh context, nothing prepared
 *   mont: fresh context given the constants of a warm one
 *   warm: the same context's next operation (constants and blinding ready)
 * cold - mont is what storing the constants would save; mont - warm is
 * the blinding setup. */
static int test_rsa_split(unsigned int bits) {
    mbedtls_rsa_context key, warm, ctx;
    static uint8_t blob[RSA_KEY_MAX_ENCODED];
    uint16_t blob_len = 0;
    size_t len = bits / 8;
    int r;

    mbedtls_rsa_init(&key);
    mbedtls_rsa_init(&warm);
    mbedtls_rsa_init(&ctx);
    bench_t t = bench_begin();
    r = mbedtls_rsa_gen_key(&key, random_fill_iterator, NULL, bits, 65537);
    bench_end(BENCH_RSA_KEYGEN, bits, t);
    if (r == 0 && rsa_key_encode(&key, blob, sizeof(blob), &blob_len) != PICOKEYS_OK) {
        r = -1;
    }
    random_fill_buffer(BYTE_ARRAY(bench_buf, len));
    bench_buf[0] = 0;

    for (int i = 0; i < 4 && r == 0; i++) {
        mbedtls_rsa_free(&warm);
        mbedtls_rsa_init(&warm);
        r = rsa_key_decode(&warm, blob, blob_len) == PICOKEYS_OK ? 0 : -1;
        if (r == 0) {
            t = bench_begin();
            r = mbedtls_rsa_private(&warm, random_fill_iterator, NULL, bench_buf, bench_out);
            bench_end(BENCH_RSA_PRIV_COLD, bits, t);
        }
        if (r == 0) {
            t = bench_begin();
            r = mbedtls_rsa_private(&warm, random_fill_iterator, NULL, bench_buf, bench_out);
            bench_end(BENCH_RSA_PRIV_WARM, bits, t);
        }
        if (r == 0) {
            mbedtls_rsa_free(&ctx);
            mbedtls_rsa_init(&ctx);
            r = rsa_key_decode(&ctx, blob, blob_len) == PICOKEYS_OK ? 0 : -1;
        }
        if (r == 0) {
            r = mbedtls_mpi_copy(&ctx.MBEDTLS_PRIVATE(RN), &warm.MBEDTLS_PRIVATE(RN));
        }
        if (r == 0) {
            r = mbedtls_mpi_copy(&ctx.MBEDTLS_PRIVATE(RP), &warm.MBEDTLS_PRIVATE(RP));
        }
        if (r == 0) {
            r = mbedtls_mpi_copy(&ctx.MBEDTLS_PRIVATE(RQ), &warm.MBEDTLS_PRIVATE(RQ));
        }
        if (r == 0) {
            t = bench_begin();
            r = mbedtls_rsa_private(&ctx, random_fill_iterator, NULL, bench_buf, bench_out);
            bench_end(BENCH_RSA_PRIV_MONT, bits, t);
        }
    }

    mbedtls_rsa_free(&key);
    mbedtls_rsa_free(&warm);
    mbedtls_rsa_free(&ctx);
    mbedtls_platform_zeroize(blob, sizeof(blob));
    mbedtls_platform_zeroize(bench_buf, sizeof(bench_buf));
    mbedtls_platform_zeroize(bench_out, sizeof(bench_out));
    return r;
}

int cmd_benchmark(void) {
    uint8_t p1 = P1(apdu), p2 = P2(apdu);
    int r = 0;
    switch (p1) {
        case 0x00:
            res_APDU_size = (uint16_t)bench_write_info(res_APDU, 64);
            return SW_OK();
        case 0x01:
            res_APDU_size = (uint16_t)bench_write_probes(res_APDU, 250, p2);
            return SW_OK();
        case 0x02:
            bench_reset();
            return SW_OK();
        case 0x03:
            res_APDU_size = (uint16_t)bench_write_memory(res_APDU, 64);
            return SW_OK();
#ifdef MBEDTLS_SHA256_ALT
        case 0x04:      /* hardware SHA-256 checks: one byte, a bit per failure */
            res_APDU[0] = test_sha256_hw(p2 & 1);
            res_APDU_size = 1;
            return SW_OK();
#endif
#ifdef PICO_RP2350
        case 0x05:      /* TRNG health checks on: P2 = sample-spacing index << 2 | chain */
            res_APDU_size = trng_health(p2, res_APDU);
            return res_APDU_size ? SW_OK() : SW_INCORRECT_P1P2();
        case 0x06:      /* raw TRNG blocks, checks off; same P2 */
            res_APDU_size = trng_dump(p2, -1u, res_APDU, 1920);
            return res_APDU_size ? SW_OK() : SW_INCORRECT_P1P2();
        case 0x07:      /* TRNG blocks with the checks on; same P2 */
            res_APDU_size = trng_dump(p2, 0, res_APDU, 1920);
            return res_APDU_size ? SW_OK() : SW_INCORRECT_P1P2();
#endif
        case 0x10:
            switch (p2) {
                case BENCH_TEST_SHA: r = test_sha(); break;
                case BENCH_TEST_AES: r = test_aes(); break;
                case BENCH_TEST_RNG: r = test_rng(); break;
                case BENCH_TEST_EC: r = test_ec(); break;
                case BENCH_TEST_RSA2048: r = test_rsa(2048); break;
                case BENCH_TEST_RSA3072: r = test_rsa(3072); break;
                case BENCH_TEST_RSA4096: r = test_rsa(4096); break;
                case BENCH_TEST_RSA2048_SPLIT: r = test_rsa_split(2048); break;
                default: return SW_INCORRECT_P1P2();
            }
            return r == 0 ? SW_OK() : SW_EXEC_ERROR();
        default:
            return SW_INCORRECT_P1P2();
    }
}

#endif
