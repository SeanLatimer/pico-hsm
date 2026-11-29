/*
 * Flash stress test for the PIN counter design.
 *
 * The counter log programs each byte of a 256-byte page twice between
 * erases (first 0xN7, then 0xN3), and a page up to 512 times. The W25Q32JV
 * datasheet allows partial page programs but states no limit on how often
 * a page may be programmed between erases. This program checks it on the
 * actual chip, on the lowest two adjacent blank sectors of the data
 * partition: the sectors the log itself uses on a fresh device, or the next
 * free pair on one already in use (the chip behaves the same anywhere).
 *
 * It refuses to run without a partition table, and only touches sectors
 * that are blank (all FF). It leaves them blank. Results go to USB serial;
 * open the port to start the test.
 */
#include <stdio.h>
#include <string.h>

#include "pico/stdlib.h"
#include "pico/flash.h"
#include "pico/bootrom.h"
#include "boot/picobin.h"
#include "hardware/flash.h"

#define SECTOR_SIZE  4096u
#define PAGE_SIZE    256u
#define SECTORS      2u
#define CYCLES       3u      /* full program-and-erase cycles */
#define READ_PASSES  1000u   /* re-reads of the whole region after programming */

static uint32_t region_offset;   /* flash offset of the first sector */

/* ---- flash operations, run through flash_safe_execute ---- */

typedef struct {
    uint32_t offset;
    const uint8_t *data;
    uint64_t took_us;
} flash_op_t;

static void do_erase(void *param) {
    flash_op_t *op = param;
    uint64_t t = time_us_64();
    flash_range_erase(op->offset, SECTOR_SIZE);
    op->took_us = time_us_64() - t;
}

static void do_program(void *param) {
    flash_op_t *op = param;
    uint64_t t = time_us_64();
    flash_range_program(op->offset, op->data, PAGE_SIZE);
    op->took_us = time_us_64() - t;
}

static uint8_t jedec[4];

static void do_jedec(void *param) {
    (void)param;
    uint8_t tx[4] = { 0x9F, 0, 0, 0 };
    flash_do_cmd(tx, jedec, sizeof(tx));
}

static bool run(void (*fn)(void *), void *param) {
    int rc = flash_safe_execute(fn, param, 1000);
    if (rc != PICO_OK) {
        printf("FAIL: flash_safe_execute returned %d\n", rc);
        return false;
    }
    return true;
}

/* Reads bypass the XIP cache: the 8 KB region would otherwise fit in it,
   and the re-reads would test the cache rather than the flash. */
static const uint8_t *flash_ptr(uint32_t offset) {
    return (const uint8_t *)(XIP_NOCACHE_NOALLOC_BASE + offset);
}

static bool sectors_blank(uint32_t offset, uint32_t count) {
    const uint8_t *p = flash_ptr(offset);
    for (uint32_t i = 0; i < count * SECTOR_SIZE; i++) {
        if (p[i] != 0xFF) {
            return false;
        }
    }
    return true;
}

/* ---- the test region, in the data partition low_flash_init() uses ---- */

static bool find_region(void) {
    static __attribute__((aligned(4))) uint32_t workarea[1024];
    if (rom_load_partition_table((uint8_t *)workarea, sizeof(workarea), false) != 0) {
        printf("FAIL: no partition table loaded\n");
        return false;
    }
    int rc = rom_get_partition_table_info(workarea, 8,
        PT_INFO_PARTITION_LOCATION_AND_FLAGS | PT_INFO_SINGLE_PARTITION | (1u << 24));
    if (rc != 3) {
        printf("FAIL: partition 1 (data) not found (rc %d); not guessing a region\n", rc);
        return false;
    }
    uint32_t first = (workarea[1] & PICOBIN_PARTITION_LOCATION_FIRST_SECTOR_BITS) >> PICOBIN_PARTITION_LOCATION_FIRST_SECTOR_LSB;
    uint32_t last = (workarea[1] & PICOBIN_PARTITION_LOCATION_LAST_SECTOR_BITS) >> PICOBIN_PARTITION_LOCATION_LAST_SECTOR_LSB;
    uint32_t start = first * SECTOR_SIZE, end = (last + 1) * SECTOR_SIZE;
    uint32_t chip = jedec[3] >= 16 && jedec[3] < 32 ? (1u << jedec[3]) : 0;
    if (chip && end > chip) {
        end = chip;
    }
    /* The bottom of the data partition. Not the top: every RP2350 UF2
       carries an "absolute" block of 0xEF at 0x10FFFF00 (the SDK's RP2350-E10
       workaround), which on a 4 MB chip wraps to the last page of flash, so
       each firmware update rewrites the last sector. The file system grows
       down from the top, so the bottom is the last place it reaches. The
       counter log's own sectors are there; on a device in use they hold
       data, so the lowest blank pair above them is used instead. */
    printf("data partition: 0x%06lx-0x%06lx\n", (unsigned long)start, (unsigned long)end);
    for (uint32_t off = start; off + SECTORS * SECTOR_SIZE < end; off += SECTOR_SIZE) {
        if (sectors_blank(off, SECTORS)) {
            region_offset = off;
            printf("test region: 0x%06lx-0x%06lx%s\n", (unsigned long)off,
                   (unsigned long)(off + SECTORS * SECTOR_SIZE),
                   off == start ? " (the counter log's sectors)" : "");
            return true;
        }
    }
    printf("FAIL: no two adjacent blank sectors in the data partition\n");
    return false;
}

/* ---- checks ---- */

static bool region_blank(void) {
    const uint8_t *p = flash_ptr(region_offset);
    for (uint32_t i = 0; i < SECTORS * SECTOR_SIZE; i++) {
        if (p[i] != 0xFF) {
            printf("region not blank: byte 0x%06lx is %02x\n", (unsigned long)(region_offset + i), p[i]);
            return false;
        }
    }
    return true;
}

/* Prints every 16-byte line of the region that is not all FF (read only). */
static void dump_region(void) {
    const uint8_t *p = flash_ptr(region_offset);
    uint32_t lines = 0;
    for (uint32_t off = 0; off < SECTORS * SECTOR_SIZE; off += 16) {
        bool blank = true;
        for (uint32_t i = 0; i < 16; i++) {
            blank &= p[off + i] == 0xFF;
        }
        if (blank) {
            continue;
        }
        if (++lines > 64) {
            printf("  (more lines not shown)\n");
            return;
        }
        printf("  %06lx:", (unsigned long)(region_offset + off));
        for (uint32_t i = 0; i < 16; i++) {
            printf(" %02x", p[off + i]);
        }
        printf("  |");
        for (uint32_t i = 0; i < 16; i++) {
            uint8_t c = p[off + i];
            putchar(c >= 0x20 && c < 0x7f ? c : '.');
        }
        printf("|\n");
    }
}

/* The two values a log byte takes, from a 4-bit id and two cleared bits. */
static uint8_t first_value(uint32_t i) { return (uint8_t)(((i % 15u) << 4) | 0x7); }
static uint8_t second_value(uint32_t i) { return (uint8_t)(((i % 15u) << 4) | 0x3); }

/* Bytes before `upto` in this page hold their second value; the rest are FF. */
static uint32_t check_page(uint32_t page_offset, uint32_t page_base_index, uint32_t upto) {
    const uint8_t *p = flash_ptr(page_offset);
    uint32_t bad = 0;
    for (uint32_t b = 0; b < PAGE_SIZE; b++) {
        uint8_t want = b < upto ? second_value(page_base_index + b) : 0xFF;
        if (p[b] != want) {
            if (bad < 5) {
                printf("  mismatch at 0x%06lx: %02x, expected %02x\n",
                       (unsigned long)(page_offset + b), p[b], want);
            }
            bad++;
        }
    }
    return bad;
}

typedef struct {
    uint64_t min, max, total;
    uint32_t count;
} stats_t;

static void stat_add(stats_t *s, uint64_t v) {
    if (s->count == 0 || v < s->min) s->min = v;
    if (v > s->max) s->max = v;
    s->total += v;
    s->count++;
}

static void stat_print(const char *name, const stats_t *s) {
    if (s->count) {
        printf("  %s: %lu ops, min %lu us, avg %lu us, max %lu us\n", name, (unsigned long)s->count,
               (unsigned long)s->min, (unsigned long)(s->total / s->count), (unsigned long)s->max);
    }
}

static bool cycle(uint32_t n, stats_t *prog, stats_t *erase) {
    static uint8_t page[PAGE_SIZE];
    uint32_t bad = 0;
    printf("cycle %lu: programming every byte twice\n", (unsigned long)n);
    for (uint32_t s = 0; s < SECTORS; s++) {
        for (uint32_t pg = 0; pg < SECTOR_SIZE / PAGE_SIZE; pg++) {
            uint32_t page_offset = region_offset + s * SECTOR_SIZE + pg * PAGE_SIZE;
            uint32_t base = s * SECTOR_SIZE + pg * PAGE_SIZE;
            for (uint32_t b = 0; b < PAGE_SIZE; b++) {
                for (int step = 0; step < 2; step++) {
                    memset(page, 0xFF, sizeof(page));
                    page[b] = step == 0 ? first_value(base + b) : second_value(base + b);
                    flash_op_t op = { .offset = page_offset, .data = page };
                    if (!run(do_program, &op)) {
                        return false;
                    }
                    stat_add(prog, op.took_us);
                }
                bad += check_page(page_offset, base, b + 1);
            }
        }
        printf("  sector %lu done\n", (unsigned long)s);
    }
    printf("  re-reading the region %u times\n", READ_PASSES);
    for (uint32_t r = 0; r < READ_PASSES; r++) {
        for (uint32_t pg = 0; pg < SECTORS * SECTOR_SIZE / PAGE_SIZE; pg++) {
            bad += check_page(region_offset + pg * PAGE_SIZE, pg * PAGE_SIZE, PAGE_SIZE);
        }
    }
    for (uint32_t s = 0; s < SECTORS; s++) {
        flash_op_t op = { .offset = region_offset + s * SECTOR_SIZE };
        if (!run(do_erase, &op)) {
            return false;
        }
        stat_add(erase, op.took_us);
    }
    if (!region_blank()) {
        bad++;
    }
    printf("cycle %lu: %lu bad reads\n", (unsigned long)n, (unsigned long)bad);
    return bad == 0;
}

int main(void) {
    stdio_init_all();
    while (!stdio_usb_connected()) {
        sleep_ms(100);
    }
    sleep_ms(1000);
    printf("\nflash-stress: repeated partial page programs (pin-counter design)\n");

    if (!run(do_jedec, NULL)) {
        goto done;
    }
    printf("JEDEC ID: %02x %02x %02x (manufacturer, type, capacity)\n", jedec[1], jedec[2], jedec[3]);
    if (!find_region()) {
        printf("RESULT: NOT RUN\n");
        goto done;
    }
    if (!region_blank()) {
        dump_region();
        printf("RESULT: NOT RUN (the counter sectors are not blank; leaving them alone)\n");
        goto done;
    }

    stats_t prog = { 0 }, erase = { 0 };
    bool ok = true;
    for (uint32_t n = 1; n <= CYCLES && ok; n++) {
        ok = cycle(n, &prog, &erase);
    }
    printf("timings:\n");
    stat_print("page program", &prog);
    stat_print("sector erase", &erase);
    printf("RESULT: %s\n", ok ? "PASS" : "FAIL");

done:
    printf("done; reflash Pico HSM to restore the board\n");
    while (true) {
        sleep_ms(1000);
    }
}
