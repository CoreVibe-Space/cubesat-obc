/**
 * @file bootloader.c
 * @brief Dual-slot bootloader with CRC32 validation and golden restore.
 *
 * Flow:
 *   1. Read boot metadata (slot failure counters).
 *   2. CRC32 validate Slot A.
 *        ─ OK → jump to Slot A.
 *        ─ FAIL → increment counter → try Slot B.
 *   3. CRC32 validate Slot B.
 *        ─ OK → jump to Slot B.
 *        ─ FAIL → increment counter → golden restore.
 *   4. Golden restore: read golden image from W25Q64, program Slot A.
 *        ─ OK → jump to Slot A.
 *        ─ CRC FAIL → halt with POST_GOLDEN_CRC_FAIL.
 *
 * Flash writes: use Pico SDK flash_range_erase/program (SRAM-executed).
 *
 * Spec ref: Golden Image SDD, bootloader/spec.md
 */

#include "crc32.h"
#include "spi_flash.h"

#include "pico/stdlib.h"
#include "pico/bootrom.h"
#include "pico/runtime_init.h"
#include "hardware/flash.h"
#include "hardware/watchdog.h"
#include "hardware/sync.h"
#include "hardware/structs/scb.h"
#include "hardware/structs/systick.h"
#include "hardware/structs/nvic.h"
#include "hardware/regs/addressmap.h"
#include "hardware/regs/psm.h"

#include "internal_flash_layout.h"
#include "boot_info.h"
#include "boot_log.h"
#include "ota_policy.h"
#include "ota_verify.h"

#include <stdio.h>
#include <stdint.h>
#include <string.h>

/* ------------------------------------------------------------------ */
/* Flash layout constants (sourced from internal_flash_layout.h)        */
/* ------------------------------------------------------------------ */
/* SLOT_A_BASE, SLOT_A_SIZE, SLOT_B_BASE, SLOT_B_SIZE,                 */
/* GOLDEN_IMAGE_BASE, GOLDEN_IMAGE_SIZE, FMM_METADATA_BASE,            */
/* RP2350_SRAM_BASE, RP2350_SRAM_SIZE, SLOT_A_METADATA_ADDR,           */
/* SLOT_B_METADATA_ADDR defined in internal_flash_layout.h             */

/* W25Q64 offset for golden image copy */
#define W25Q64_GOLDEN_OFFSET   0x00100000u

/* Maximum image size to validate (must match actual binary size) */
#define MAX_IMAGE_SIZE         0x00080000u  /* 512 KB */



/* ------------------------------------------------------------------ */
/* Slot metadata helpers (stored in FMM metadata sector)                */
/* ------------------------------------------------------------------ */

static uint32_t slot_meta_addr(uint32_t slot_base)
{
    if (slot_base == SLOT_A_BASE)
        return SLOT_A_METADATA_ADDR;
    if (slot_base == SLOT_B_BASE)
        return SLOT_B_METADATA_ADDR;
    return 0;
}

#include "boot_meta.h"

/* Forward declarations */
static bool create_slot_metadata(uint32_t slot_base, uint32_t meta_addr,
                                  uint8_t *failures,
                                  const boot_meta_t *boot_meta, uint32_t version);

/* POST reason codes */
#define POST_BOOT_SLOT_A_OK          0
#define POST_BOOT_SLOT_B_OK          1
#define POST_BOOT_GOLDEN_OK          2
#define POST_BOOT_SLOT_A_FAIL        3
#define POST_BOOT_SLOT_B_FAIL        4
#define POST_BOOT_GOLDEN_FAIL        5
#define POST_BOOT_GOLDEN_CRC         6
#define POST_BOOT_SLOT_A_SIG_FAIL    7
#define POST_BOOT_SLOT_B_SIG_FAIL    8
#define POST_BOOT_SLOT_A_ROLLBACK    9
#define POST_BOOT_SLOT_B_ROLLBACK    10
#define POST_BOOT_GOLDEN_SIG_FAIL    11
#define POST_BOOT_GOLDEN_ROLLBACK    12

/* Result of validating a slot image (metadata + CRC + signed OTA policy). */
typedef enum
{
    SLOT_CHECK_OK = 0,
    SLOT_CHECK_METADATA,
    SLOT_CHECK_SIZE,
    SLOT_CHECK_CRC,
    SLOT_CHECK_KEY,
    SLOT_CHECK_SIGNATURE,
    SLOT_CHECK_ROLLBACK
} slot_check_t;

static uint8_t slot_fail_reason(uint8_t slot_idx, slot_check_t chk)
{
    if (chk == SLOT_CHECK_ROLLBACK)
    {
        return (slot_idx == 0u) ? POST_BOOT_SLOT_A_ROLLBACK : POST_BOOT_SLOT_B_ROLLBACK;
    }
    if ((chk == SLOT_CHECK_KEY) || (chk == SLOT_CHECK_SIGNATURE))
    {
        return (slot_idx == 0u) ? POST_BOOT_SLOT_A_SIG_FAIL : POST_BOOT_SLOT_B_SIG_FAIL;
    }
    return (slot_idx == 0u) ? POST_BOOT_SLOT_A_FAIL : POST_BOOT_SLOT_B_FAIL;
}

static uint8_t slot_fail_flags(slot_check_t chk)
{
    if (chk == SLOT_CHECK_ROLLBACK)
    {
        return (uint8_t)(BOOT_STATUS_FLAG_ROLLBACK_REJECTED | BOOT_STATUS_FLAG_SIG_OK);
    }
    if ((chk == SLOT_CHECK_KEY) || (chk == SLOT_CHECK_SIGNATURE))
    {
        return (uint8_t)BOOT_STATUS_FLAG_SIG_FAIL;
    }
    return 0u;
}

#define MAX_FAILURES            3

/* ── Boot timing base ── */
static uint32_t g_boot_start_us;

/* HardFault hook (asm vector handler branches here). Trace builds return to
 * BOOTSEL so bench markers can be read; other builds halt as before. */
void bootloader_hardfault_hook(void)
{
#ifdef BOOTLOADER_TRACE
    reset_usb_boot(0, 0);
#endif
    while (1)
    {
        __asm("wfi");
    }
}

/* ── Optional bench trace markers (BOOTLOADER_TRACE) ── */
#ifdef BOOTLOADER_TRACE
#define BOOT_TRACE_BASE 0x10317000u /* spare reserved region (4 sectors) */
#define BOOT_TRACE_SECTORS 4u
#define BOOT_TRACE_TAG 0x54524345u /* "ECRT" little-endian */
#define BOOT_TRACE_MAX (BOOT_TRACE_SECTORS * (FLASH_SECTOR_SIZE / FLASH_PAGE_SIZE))
static uint32_t s_trace_slot;
static void boot_trace_begin(void)
{
    const uint32_t ints = save_and_disable_interrupts();
    flash_range_erase(BOOT_TRACE_BASE - 0x10000000u, BOOT_TRACE_SECTORS * FLASH_SECTOR_SIZE);
    restore_interrupts(ints);
    s_trace_slot = 0u;
}
static void boot_trace(uint32_t tag, uint32_t value)
{
    if (s_trace_slot >= BOOT_TRACE_MAX)
        return;
    uint8_t page[FLASH_PAGE_SIZE];
    memset(page, 0xFF, sizeof(page));
    uint32_t rec[4] = {BOOT_TRACE_TAG, s_trace_slot, tag, value};
    memcpy(page, rec, sizeof(rec));
    const uint32_t ints = save_and_disable_interrupts();
    flash_range_program(BOOT_TRACE_BASE - 0x10000000u + s_trace_slot * FLASH_PAGE_SIZE, page,
                        FLASH_PAGE_SIZE);
    restore_interrupts(ints);
    s_trace_slot++;
}
void bootloader_trace_hook(uint32_t tag, uint32_t value)
{
    boot_trace(tag, value);
}
#else
static void boot_trace_begin(void)
{
}
static void boot_trace(uint32_t tag, uint32_t value)
{
    (void)tag;
    (void)value;
}
#endif

/* scratch[4] value left by the reset that started this bootloader run.
 * watchdog_enable() stamps scratch[4] with WATCHDOG_NON_REBOOT_MAGIC, so we
 * restore it after arming the pre-jump watchdog to let the FSW distinguish
 * a genuine watchdog timeout from a deliberate watchdog_reboot(). */
static uint32_t g_scratch4_at_entry = 0;

static void arm_boot_watchdog(void)
{
    watchdog_enable(30000, true);
    watchdog_hw->scratch[4] = g_scratch4_at_entry;
}

/* ── Boot log write helper ── */
static void write_boot_log(const boot_meta_t *meta, uint8_t image_used,
                            uint8_t crc_ok, uint8_t fallback_used)
{
    boot_log_entry_t entry;
    memset(&entry, 0, sizeof(entry));
    entry.sequence       = (uint32_t)boot_log_max_sequence() + 1u;
    entry.boot_count     = 0;  /* boot_count not tracked in meta yet */
    entry.reset_cause    = (meta != NULL) ? meta->reset_cause : 0;
    entry.image_used     = image_used;
    entry.crc_ok         = crc_ok;
    entry.fallback_used  = fallback_used;
    entry.bl_duration_ms = (time_us_32() - g_boot_start_us) / 1000u;
    entry.last_crc_computed = 0;
    entry.last_crc_expected = 0;
    boot_log_write(&entry);
}

/* ── Boot status write (replaces legacy post_code) ── */
/* Writes boot_status_t to BOOT_STATUS_ADDR so the FSW can read it.     */
/* Safe to call at any point — SRAM write, no interrupt or flash issue. */

static void boot_status_write(const boot_status_t *status)
{
    volatile boot_status_t *dst = (volatile boot_status_t *)BOOT_STATUS_ADDR;
    dst->magic             = status->magic;
    dst->boot_count        = status->boot_count;
    dst->current_slot      = status->current_slot;
    dst->boot_reason       = status->boot_reason;
    dst->golden_valid      = status->golden_valid;
    dst->flags             = status->flags;
    dst->last_crc_computed = status->last_crc_computed;
    dst->last_crc_expected = status->last_crc_expected;
    dst->reset_cause       = status->reset_cause;
    dst->slot_a_failures   = status->slot_a_failures;
    dst->slot_b_failures   = status->slot_b_failures;
    dst->_pad              = status->_pad;
}

/* Helper: build boot_status_t from current context + extras */
static void build_boot_status(boot_status_t *status,
                               const boot_meta_t *meta,
                               uint8_t reason, uint8_t slot)
{
    memset(status, 0, sizeof(*status));
    status->magic             = BOOT_STATUS_MAGIC;
    status->boot_count        = 0;
    status->current_slot      = slot;  /* 0=A, 1=B — mapped to BOOT_SLOT_A/B below */
    status->boot_reason       = reason;
    status->golden_valid      = (meta != NULL) ? (meta->last_crc_result == CRC_RESULT_PASS) ? 1u : 0u : 0u;
    status->last_crc_computed = 0;  /* computed inline in validate_slot, not persisted */
    status->last_crc_expected = 0;
    status->reset_cause       = (meta != NULL) ? meta->reset_cause : 0;
    status->slot_a_failures   = (meta != NULL) ? meta->slot_a_failures : 0;
    status->slot_b_failures   = (meta != NULL) ? meta->slot_b_failures : 0;

    /* Map bootloader slot index (0=A, 1=B) to BOOT_SLOT_A/B */
    if (slot == 0)
        status->current_slot = BOOT_SLOT_A;
    else if (slot == 1)
        status->current_slot = BOOT_SLOT_B;
    else
        status->current_slot = BOOT_SLOT_UNKNOWN;

    /* Set flags from last_crc_result */
    if (meta != NULL && meta->last_crc_result == CRC_RESULT_PASS)
        status->flags |= BOOT_STATUS_FLAG_CRC_OK;
}

/* ------------------------------------------------------------------ */
/* Boot metadata helpers                                                 */
/* ------------------------------------------------------------------ */

static bool boot_meta_read(boot_meta_t *meta)
{
    memcpy(meta, (const void *)BOOT_META_BASE, sizeof(boot_meta_t));
    if (meta->magic != BOOT_META_MAGIC)
        return false;

    /* Validate CRC */
    uint32_t stored_crc = meta->crc32;
    meta->crc32 = 0;
    uint32_t computed = crc32_compute((const uint8_t *)meta,
                                      sizeof(boot_meta_t) - 4);
    meta->crc32 = stored_crc;
    return computed == stored_crc;
}

static void boot_meta_write(const boot_meta_t *meta)
{
    boot_meta_t aligned __attribute__((aligned(4)));

    memcpy(&aligned, meta, sizeof(boot_meta_t));

    /* Compute CRC before write */
    aligned.crc32 = 0;
    aligned.crc32 = crc32_compute((const uint8_t *)&aligned,
                                   sizeof(boot_meta_t) - 4);

    uint32_t ints = save_and_disable_interrupts();
    flash_range_erase(BOOT_META_BASE - 0x10000000u, FLASH_SECTOR_SIZE);
    flash_range_program(BOOT_META_BASE - 0x10000000u,
                        (const uint8_t *)&aligned, FLASH_PAGE_SIZE);
    restore_interrupts(ints);
}

/* ------------------------------------------------------------------ */
/* Slot validation: metadata + CRC32 + signed OTA policy (S3)           */
/* ------------------------------------------------------------------ */

static slot_check_t validate_slot(uint32_t slot_base, uint32_t slot_size,
                                  uint16_t min_rollback,
                                  ota_image_info_t *info_out)
{
    (void)slot_size;

    /* Read slot metadata from FMM metadata region (not from slot_base) */
    slot_metadata_t meta;
    uint32_t meta_addr = slot_meta_addr(slot_base);
    if ((meta_addr == 0) || (info_out == NULL))
        return SLOT_CHECK_METADATA;

    memcpy(&meta, (const void *)meta_addr, sizeof(slot_metadata_t));

    if (meta.slot_status != 1)       /* 1 = valid */
        return SLOT_CHECK_METADATA;

    if (meta.image_size == 0 || meta.image_size > MAX_IMAGE_SIZE)
        return SLOT_CHECK_SIZE;

    /* CRC32 the entire image */
    uint32_t computed = crc32_compute((const uint8_t *)slot_base,
                                      meta.image_size);
    if (computed != meta.crc32)
        return SLOT_CHECK_CRC;

    /* Signed image verification (picotool-compatible) + anti-rollback. */
    ota_image_info_t info;
    memset(&info, 0, sizeof(info));
    const ota_policy_status_t pst = ota_policy_check_image(
        (const uint8_t *)(uintptr_t)slot_base, meta.image_size,
        MAX_IMAGE_SIZE, min_rollback, &info);
    switch (pst)
    {
    case OTA_POLICY_OK:
        *info_out = info;
        return SLOT_CHECK_OK;
    case OTA_POLICY_ERR_INVALID_SIZE:
        return SLOT_CHECK_SIZE;
    case OTA_POLICY_ERR_KEY_UNAVAILABLE:
        return SLOT_CHECK_KEY;
    case OTA_POLICY_ERR_ROLLBACK:
        return SLOT_CHECK_ROLLBACK;
    case OTA_POLICY_ERR_VERIFY:
    default:
        return SLOT_CHECK_SIGNATURE;
    }
}

/* Detect actual image size of a freshly flashed slot.
 * Flash beyond the image is erased (0xFF) and UF2 blocks are padded with
 * 0x00 by the Pico SDK tooling, so trim both padding bytes. A signed image
 * always ends with the PICOBIN block end marker (0xAB123579). */
static bool detect_image_size(uint32_t slot_base, uint32_t *size_out)
{
    const uint8_t *base = (const uint8_t *)(uintptr_t)slot_base;
    uint32_t image_size = MAX_IMAGE_SIZE;
    while ((image_size > 0u) &&
           ((base[image_size - 1u] == 0xFFu) || (base[image_size - 1u] == 0x00u)))
    {
        image_size--;
    }
    if (image_size < 256u)
    {
        return false;
    }
    *size_out = image_size;
    return true;
}

/* ------------------------------------------------------------------ */
/* Create slot metadata on-the-fly for freshly-flashed binaries        */
/* Detects binary size by scanning backwards for linker pad (0xaa).    */
/* Writes to FMM metadata sector (preserving boot_meta).               */
/* ------------------------------------------------------------------ */

static bool create_slot_metadata(uint32_t slot_base, uint32_t meta_addr,
                                  uint8_t *failures, const boot_meta_t *boot_meta,
                                  uint32_t version)
{
    /* Detect actual binary size by scanning backwards from MAX_IMAGE_SIZE.
     * Flash beyond the binary is unprogrammed (0xFF).  The .uf2 covers
     * from __flash_binary_start to 256-byte aligned __flash_binary_end,
     * with any padding filled with 0xFF by elf2uf2.  We scan back from
     * MAX_IMAGE_SIZE to find the first non-0xFF byte, which marks the
     * actual binary end. */
    const uint8_t *base = (const uint8_t *)(uintptr_t)slot_base;
    uint32_t image_size = 0;
    if (!detect_image_size(slot_base, &image_size))
        return false;

    /* Compute CRC32 of the binary */
    uint32_t crc = crc32_compute(base, image_size);

    /* Build metadata */
    slot_metadata_t sm;
    memset(&sm, 0, sizeof(sm));
    sm.crc32 = crc;
    sm.image_size = image_size;
    sm.version = version;
    sm.slot_status = 1;              /* valid */
    sm.failure_count = (failures != NULL) ? *failures : 0;

    /* Read-modify-write the FMM sector (4 KB).
     * Must preserve boot_meta at offset 0.
     * Static so it does not consume the bootloader stack (4 KB buffer). */
    static uint8_t sector_buf[FLASH_SECTOR_SIZE] __attribute__((aligned(4)));

    memcpy(sector_buf, (const void *)FMM_METADATA_BASE, FLASH_SECTOR_SIZE);

    /* Preserve boot_meta from caller's SRAM copy */
    if (boot_meta != NULL)
    {
        memcpy(sector_buf, boot_meta, sizeof(boot_meta_t));
    }

    /* Insert slot metadata at the correct offset */
    uint32_t off_in_sector = meta_addr - FMM_METADATA_BASE;
    memcpy(sector_buf + off_in_sector, &sm, sizeof(sm));

    /* Erase and program the full sector */
    uint32_t flash_off = FMM_METADATA_BASE - XIP_BASE;
    uint32_t ints = save_and_disable_interrupts();
    flash_range_erase(flash_off, FLASH_SECTOR_SIZE);
    for (uint32_t off = 0; off < FLASH_SECTOR_SIZE; off += FLASH_PAGE_SIZE)
    {
        flash_range_program(flash_off + off, sector_buf + off, FLASH_PAGE_SIZE);
    }
    restore_interrupts(ints);

    return true;
}

/* ------------------------------------------------------------------ */
/* Golden restore: copy from W25Q64 → internal flash Slot A             */
/* ------------------------------------------------------------------ */

#define GOLDEN_COPY_SIZE        MAX_IMAGE_SIZE  /* 512 KB */
#define SRAM_BUF_SIZE           256u            /* Write in 256 B pages */

_Static_assert(SRAM_BUF_SIZE <= FLASH_PAGE_SIZE,
               "SRAM_BUF_SIZE must be ≤ FLASH_PAGE_SIZE");

static bool golden_restore(uint16_t min_rollback, ota_image_info_t *info_out)
{
    /* Read golden image from W25Q64 into SRAM, then program Slot A */
    uint8_t buf[SRAM_BUF_SIZE] __attribute__((aligned(4)));

    /* Default to fail until proven OK */
    {
        boot_status_t bs;
        build_boot_status(&bs, NULL, POST_BOOT_GOLDEN_FAIL, 0);
        boot_status_write(&bs);
    }

    if (!spi_flash_init())
    {
        boot_status_t bs;
        build_boot_status(&bs, NULL, POST_BOOT_GOLDEN_FAIL, 0);
        boot_status_write(&bs);
        return false;
    }

    /* Erase Slot A (must erase before program) */
    uint32_t flash_offs = SLOT_A_BASE - 0x10000000u;
    uint32_t ints = save_and_disable_interrupts();
    flash_range_erase(flash_offs, GOLDEN_COPY_SIZE);
    restore_interrupts(ints);

    /* Copy from W25Q64 to Slot A in 256-byte pages */
    for (uint32_t off = 0; off < GOLDEN_COPY_SIZE; off += SRAM_BUF_SIZE)
    {
        if (!spi_flash_read(W25Q64_GOLDEN_OFFSET + off, buf, SRAM_BUF_SIZE))
        {
            boot_status_t bs;
            build_boot_status(&bs, NULL, POST_BOOT_GOLDEN_FAIL, 0);
            boot_status_write(&bs);
            return false;
        }

        ints = save_and_disable_interrupts();
        flash_range_program(flash_offs + off, buf, SRAM_BUF_SIZE);
        restore_interrupts(ints);
    }

    /* Verify the restored golden image signature/metadata/rollback before
     * accepting it. Golden source must be a signed image. */
    uint32_t golden_size = 0;
    ota_image_info_t ginfo;
    memset(&ginfo, 0, sizeof(ginfo));
    ota_policy_status_t pst = OTA_POLICY_ERR_VERIFY;
    if (detect_image_size(SLOT_A_BASE, &golden_size))
    {
        pst = ota_policy_check_image((const uint8_t *)(uintptr_t)SLOT_A_BASE,
                                     golden_size, MAX_IMAGE_SIZE,
                                     min_rollback, &ginfo);
    }
    if (pst != OTA_POLICY_OK)
    {
        boot_status_t bs;
        const uint8_t reason = (pst == OTA_POLICY_ERR_ROLLBACK)
                                   ? POST_BOOT_GOLDEN_ROLLBACK
                                   : POST_BOOT_GOLDEN_SIG_FAIL;
        build_boot_status(&bs, NULL, reason, 0);
        bs.flags |= (pst == OTA_POLICY_ERR_ROLLBACK)
                        ? (uint8_t)(BOOT_STATUS_FLAG_ROLLBACK_REJECTED | BOOT_STATUS_FLAG_SIG_OK)
                        : (uint8_t)BOOT_STATUS_FLAG_SIG_FAIL;
        boot_status_write(&bs);
        return false;
    }

    /* Create slot metadata for the restored image (signed rollback version) */
    uint8_t dummy_fail = 0;
    {
        uint32_t meta_addr = slot_meta_addr(SLOT_A_BASE);
        if (meta_addr != 0)
        {
            boot_meta_t dummy_meta;
            memset(&dummy_meta, 0, sizeof(dummy_meta));
            create_slot_metadata(SLOT_A_BASE, meta_addr, &dummy_fail, &dummy_meta,
                                 ginfo.rollback);
        }
    }

    /* Re-validate metadata + CRC + signed policy on the programmed slot. */
    ota_image_info_t vinfo;
    memset(&vinfo, 0, sizeof(vinfo));
    if (validate_slot(SLOT_A_BASE, SLOT_A_SIZE, min_rollback, &vinfo) != SLOT_CHECK_OK)
    {
        boot_status_t bs;
        build_boot_status(&bs, NULL, POST_BOOT_GOLDEN_CRC, 0);
        bs.flags |= (uint8_t)BOOT_STATUS_FLAG_SIG_FAIL;
        boot_status_write(&bs);
        return false;
    }

    if (info_out != NULL)
    {
        *info_out = vinfo;
    }
    {
        boot_status_t bs;
        build_boot_status(&bs, NULL, POST_BOOT_GOLDEN_OK, 0);
        bs.flags |= (uint8_t)BOOT_STATUS_FLAG_SIG_OK;
        boot_status_write(&bs);
    }
    return true;
}

/* ------------------------------------------------------------------ */
/* Clean up system state before jumping to application                 */
/* Resets core 1, clears all pending interrupts, disables SysTick.     */
/* Without this, the application's runtime may crash due to stale      */
/* peripheral state or core 1 running from the old vector table.       */
/* ------------------------------------------------------------------ */

static void cleanup_before_jump(void)
{
    /* Disable interrupts on this core (CPSID is the portable asm form;
     * __disable_irq() is not available without CMSIS headers here)    */
    __asm volatile("cpsid i" ::: "memory");

    /* ── Stop SysTick completely ── */
    systick_hw->csr = 0;
    systick_hw->rvr = 0;
    systick_hw->cvr = 0;

    /* ── NVIC: disable and clear all pending interrupts ── */
    for (int i = 0; i < 2; i++)
    {
        nvic_hw->icer[i] = 0xFFFFFFFF;
        nvic_hw->icpr[i] = 0xFFFFFFFF;
    }

    /* ── Ensure PSM FRCE_OFF is completely clear before jumping ──
     * RP2350-E19 (silicon A2 bootrom): on every boot the bootrom sets
     * FRCE_OFF.PROC1 (only when secure-boot is enabled) and then asserts
     * that the whole PSM.FRCE_OFF register equals that value — i.e. it
     * expects FRCE_OFF == 0 when secure boot is off.  The register is not
     * cleared by a watchdog/warm reset (only by a power-on reset), so any
     * force-off bit left set here makes the NEXT reboot hang in the
     * bootrom's hardening assert (rcp_panic).  Never force core 1 off;
     * it simply stays in the bootrom holding pen (single-core app). */
    {
        io_rw_32 *frce_off = (io_rw_32 *)(PSM_BASE + PSM_FRCE_OFF_OFFSET);
        *frce_off = 0u;
        (void)*frce_off;
    }

    /* ── Clear PendSV and SysTick exception-pending bits ── */
    scb_hw->icsr = M33_ICSR_PENDSTCLR_BITS | M33_ICSR_PENDSVCLR_BITS;

    /* ── Memory barriers (Pico SDK __dsb/__isb take no arguments) ── */
    __asm volatile("dsb 0xF" ::: "memory");
    __asm volatile("isb 0xF" ::: "memory");
}

/* ------------------------------------------------------------------ */
/* Sanity-check a vector table before jumping                          */
/* SP must point into SRAM, PC must point into internal flash.         */
/* Without this guard, a stray jump to metadata (0xFF filled) or      */
/* a corrupted slot could silently execute garbage.                   */
/* ------------------------------------------------------------------ */

static bool valid_image(uint32_t addr)
{
    uint32_t sp = *(const volatile uint32_t *)addr;
    uint32_t pc = *(const volatile uint32_t *)(addr + 4);

    /* SP: must be in RP2350 SRAM range */
    if ((sp & 0xFFF00000) != RP2350_SRAM_BASE)
        return false;

    /* PC: must be in internal XIP flash range */
    if ((pc & 0xFF000000) != INTERNAL_FLASH_BASE)
        return false;

    /* PC must be within our known flash regions (bootloader excluded) */
    if (pc < SLOT_A_BASE || pc > (FMM_METADATA_BASE + FMM_METADATA_SIZE))
        return false;

    return true;
}

/* ------------------------------------------------------------------ */
/* Jump to application image at slot_base                                */
/* ------------------------------------------------------------------ */

typedef void (*entry_point_t)(void);

static void __attribute__((naked)) jump_to_image(uint32_t slot_base)
{
    /* Disable interrupts */
    __asm volatile("cpsid i");

    /* Reset peripherals — disable SysTick */
    systick_hw->csr = 0;

    /* Set vector table to new image */
    scb_hw->vtor = slot_base;

    /* Set stack pointer and jump to reset handler */
    __asm volatile(
        "ldr   r0, [%0]     \n"   /* SP from vector table */
        "msr   msp, r0      \n"
        "ldr   r0, [%0, #4] \n"   /* Reset handler from vector table */
        "bx    r0           \n"
        :
        : "r" (slot_base)
        : "r0"
    );

    /* Never reached */
    while (1);
}

/* ------------------------------------------------------------------ */
/* Main bootloader entry point                                         */
/* ------------------------------------------------------------------ */

void bootloader_main(void)
{
    /* A watchdog reset leaves the watchdog running with the previous
     * timeout; disable it immediately.  Capture scratch[4] first so the
     * FSW can still distinguish a genuine watchdog timeout from a
     * deliberate watchdog_reboot(). */
    g_scratch4_at_entry = watchdog_hw->scratch[4];
    watchdog_disable();
    boot_trace_begin();

    /* Configure clocks/ticks from a known state (same setup as the pico-sdk
     * crt0 runtime_init_clocks): gives time_us_32() a valid 1 MHz timer tick
     * and makes stdio/UART usable in the bootloader. */
    runtime_init_clocks();

    /* ── Init UART / USB serial for debug output ── */
    stdio_init_all();

    printf("[BTLDR] Bootloader started\r\n");

    /* Capture boot start time for bl_duration_ms */
    g_boot_start_us = time_us_32();

    /* ── Detect hardware reset cause ── */
    uint32_t reset_raw = watchdog_hw->reason;
    uint8_t  reset_cause;
    if (reset_raw & 1u)       /* WATCHDOG_REASON_TIMER */
        reset_cause = 2u;     /* WDT timeout */
    else if (reset_raw & 2u)  /* WATCHDOG_REASON_FORCE */
        reset_cause = 3u;     /* Software forced */
    else
        reset_cause = 1u;     /* POR or RESET pin (clean boot) */
    printf("[BTLDR] Reset cause: raw=0x%lx (%u)\r\n",
           (unsigned long)reset_raw, (unsigned)reset_cause);

    boot_meta_t meta;
    bool meta_valid = boot_meta_read(&meta);

    if (!meta_valid)
    {
        printf("[BTLDR] No valid boot meta — initialising\r\n");
        memset(&meta, 0, sizeof(meta));
        meta.magic = BOOT_META_MAGIC;
    }
    else
    {
        printf("[BTLDR] Boot meta valid: A=%u failures, B=%u failures\r\n",
               (unsigned)meta.slot_a_failures, (unsigned)meta.slot_b_failures);
    }

    /* ── fsw_confirmed: if FSW confirmed previous boot, reset failures ── */
    if (meta_valid && meta.fsw_confirmed)
    {
        printf("[BTLDR] FSW confirmed previous boot — resetting failures\r\n");
        meta.fsw_confirmed = 0;
        meta.slot_a_failures = 0;
        meta.slot_b_failures = 0;
        boot_meta_write(&meta);
    }

    /* Store reset cause in boot meta (persists across writes) */
    meta.reset_cause = reset_cause;

    /* ── Try Slot A ── */
    if (meta.slot_a_failures < MAX_FAILURES)
    {
        ota_image_info_t info;
        memset(&info, 0, sizeof(info));
        const slot_check_t chk =
            validate_slot(SLOT_A_BASE, SLOT_A_SIZE, meta.min_rollback_version, &info);
        boot_trace(1u, (uint32_t)chk);
        if (chk == SLOT_CHECK_OK)
        {
            printf("[BTLDR] Slot A VERIFIED (v%u.%u rollback=%u) → jumping\r\n",
                   (unsigned)info.major, (unsigned)info.minor, (unsigned)info.rollback);
            meta.min_rollback_version =
                ota_policy_next_min_rollback(meta.min_rollback_version, info.rollback);
            meta.current_slot = 0;
            meta.slot_a_failures = 0;
            meta.boot_reason = POST_BOOT_SLOT_A_OK;
            meta.last_jump_addr = SLOT_A_BASE;
            meta.last_crc_result = CRC_RESULT_PASS;
            boot_meta_write(&meta);
            {
                boot_status_t bs;
                build_boot_status(&bs, &meta, POST_BOOT_SLOT_A_OK, 0);
                bs.flags |= (uint8_t)BOOT_STATUS_FLAG_SIG_OK;
                boot_status_write(&bs);
            }
            write_boot_log(&meta, BOOT_LOG_SLOT_A, 1, 0);
            arm_boot_watchdog();
            cleanup_before_jump();
            jump_to_image(SLOT_A_BASE);
        }
        else
        {
            const uint8_t reason = slot_fail_reason(0u, chk);
            printf("[BTLDR] Slot A check FAIL (reason=%u, failures=%u)\r\n",
                   (unsigned)reason, (unsigned)(meta.slot_a_failures + 1));
            meta.last_crc_result = CRC_RESULT_FAIL;
            meta.slot_a_failures++;
            meta.boot_reason = reason;
            boot_meta_write(&meta);
            {
                boot_status_t bs;
                build_boot_status(&bs, &meta, reason, 0);
                bs.flags |= slot_fail_flags(chk);
                boot_status_write(&bs);
            }
        }
    }
    else
    {
        printf("[BTLDR] Slot A exhausted (%u failures)\r\n",
               (unsigned)meta.slot_a_failures);
    }

    /* ── Try Slot B ── */
    if (meta.slot_b_failures < MAX_FAILURES)
    {
        ota_image_info_t info;
        memset(&info, 0, sizeof(info));
        const slot_check_t chk =
            validate_slot(SLOT_B_BASE, SLOT_B_SIZE, meta.min_rollback_version, &info);
        boot_trace(2u, (uint32_t)chk);
        if (chk == SLOT_CHECK_OK)
        {
            printf("[BTLDR] Slot B VERIFIED (v%u.%u rollback=%u) → jumping\r\n",
                   (unsigned)info.major, (unsigned)info.minor, (unsigned)info.rollback);
            meta.min_rollback_version =
                ota_policy_next_min_rollback(meta.min_rollback_version, info.rollback);
            meta.current_slot = 1;
            meta.slot_b_failures = 0;
            meta.boot_reason = POST_BOOT_SLOT_B_OK;
            meta.last_jump_addr = SLOT_B_BASE;
            meta.last_crc_result = CRC_RESULT_PASS;
            boot_meta_write(&meta);
            {
                boot_status_t bs;
                build_boot_status(&bs, &meta, POST_BOOT_SLOT_B_OK, 1);
                bs.flags |= (uint8_t)BOOT_STATUS_FLAG_SIG_OK;
                boot_status_write(&bs);
            }
            write_boot_log(&meta, BOOT_LOG_SLOT_B, 1, 0);
            arm_boot_watchdog();
            cleanup_before_jump();
            jump_to_image(SLOT_B_BASE);
        }
        else
        {
            const uint8_t reason = slot_fail_reason(1u, chk);
            printf("[BTLDR] Slot B check FAIL (reason=%u, failures=%u)\r\n",
                   (unsigned)reason, (unsigned)(meta.slot_b_failures + 1));
            meta.last_crc_result = CRC_RESULT_FAIL;
            meta.slot_b_failures++;
            meta.boot_reason = reason;
            boot_meta_write(&meta);
            {
                boot_status_t bs;
                build_boot_status(&bs, &meta, reason, 1);
                bs.flags |= slot_fail_flags(chk);
                boot_status_write(&bs);
            }
        }
    }
    else
    {
        printf("[BTLDR] Slot B exhausted (%u failures)\r\n",
               (unsigned)meta.slot_b_failures);
    }

    /* ── Both slots metadata-invalid — check for fresh signed binary ── */
    /* First flash of a signed image has no FMM slot metadata yet. Verify  */
    /* signature + rollback policy before jumping and create metadata.     */
    for (uint8_t slot_idx = 0u; slot_idx < 2u; slot_idx++)
    {
        const uint32_t slot_base = (slot_idx == 0u) ? SLOT_A_BASE : SLOT_B_BASE;
        const uint8_t *slot_u8 = (const uint8_t *)(uintptr_t)slot_base;
        uint32_t fresh_size = 0;
        if (!detect_image_size(slot_base, &fresh_size))
        {
            boot_trace(10u + slot_idx, 0u);
            continue;
        }
        if (!valid_image(slot_base))
        {
            boot_trace(10u + slot_idx, 1u);
            continue;
        }
        boot_trace(20u + slot_idx, fresh_size);
        ota_image_info_t finfo;
        memset(&finfo, 0, sizeof(finfo));
        const ota_policy_status_t pst = ota_policy_check_image(
            slot_u8, fresh_size, MAX_IMAGE_SIZE, meta.min_rollback_version, &finfo);
        boot_trace(30u + slot_idx, (uint32_t)pst);
        if (pst == OTA_POLICY_OK)
        {
            uint8_t dummy_fail = 0;
            const uint32_t meta_addr = slot_meta_addr(slot_base);
            boot_trace(40u + slot_idx, 0u);
            if (meta_addr != 0u)
            {
                create_slot_metadata(slot_base, meta_addr, &dummy_fail, &meta,
                                     finfo.rollback);
            }
            boot_trace(50u + slot_idx, 0u);
            printf("[BTLDR] Slot %c fresh signed image (rollback=%u) → jumping\r\n",
                   (slot_idx == 0u) ? 'A' : 'B', (unsigned)finfo.rollback);
            meta.min_rollback_version =
                ota_policy_next_min_rollback(meta.min_rollback_version, finfo.rollback);
            meta.current_slot = slot_idx;
            if (slot_idx == 0u)
            {
                meta.slot_a_failures = 0;
                meta.boot_reason = POST_BOOT_SLOT_A_OK;
            }
            else
            {
                meta.slot_b_failures = 0;
                meta.boot_reason = POST_BOOT_SLOT_B_OK;
            }
            meta.last_jump_addr = slot_base;
            meta.last_crc_result = CRC_RESULT_PASS;
            boot_meta_write(&meta);
            {
                boot_status_t bs;
                build_boot_status(&bs, &meta, meta.boot_reason, slot_idx);
                bs.flags |= (uint8_t)BOOT_STATUS_FLAG_SIG_OK;
                boot_status_write(&bs);
            }
            write_boot_log(&meta, (slot_idx == 0u) ? BOOT_LOG_SLOT_A : BOOT_LOG_SLOT_B, 1, 0);
            arm_boot_watchdog();
            cleanup_before_jump();
            jump_to_image(slot_base);
        }
        slot_check_t fchk = SLOT_CHECK_SIGNATURE;
        if (pst == OTA_POLICY_ERR_ROLLBACK)
            fchk = SLOT_CHECK_ROLLBACK;
        else if (pst == OTA_POLICY_ERR_KEY_UNAVAILABLE)
            fchk = SLOT_CHECK_KEY;
        else if (pst == OTA_POLICY_ERR_INVALID_SIZE)
            fchk = SLOT_CHECK_SIZE;
        const uint8_t reason = slot_fail_reason(slot_idx, fchk);
        printf("[BTLDR] Slot %c fresh image rejected (reason=%u)\r\n",
               (slot_idx == 0u) ? 'A' : 'B', (unsigned)reason);
        meta.last_crc_result = CRC_RESULT_FAIL;
        meta.boot_reason = reason;
        boot_meta_write(&meta);
        {
            boot_status_t bs;
            build_boot_status(&bs, &meta, reason, slot_idx);
            bs.flags |= slot_fail_flags(fchk);
            boot_status_write(&bs);
        }
    }

    /* ── Golden restore ── */
    ota_image_info_t ginfo;
    memset(&ginfo, 0, sizeof(ginfo));
    boot_trace(60u, 0u);
    printf("[BTLDR] Both slots invalid — attempting golden restore\r\n");
    if (golden_restore(meta.min_rollback_version, &ginfo))
    {
        printf("[BTLDR] Golden restore OK (rollback=%u) → jumping to Slot A\r\n",
               (unsigned)ginfo.rollback);
        meta.min_rollback_version =
            ota_policy_next_min_rollback(meta.min_rollback_version, ginfo.rollback);
        meta.slot_a_failures = 0;
        meta.slot_b_failures = 0;
        meta.current_slot = 0;
        meta.boot_reason = POST_BOOT_GOLDEN_OK;
        meta.last_jump_addr = SLOT_A_BASE;
        meta.last_crc_result = CRC_RESULT_PASS;
        boot_meta_write(&meta);
        {
            boot_status_t bs;
            build_boot_status(&bs, &meta, POST_BOOT_GOLDEN_OK, 0);
            bs.flags |= (uint8_t)BOOT_STATUS_FLAG_SIG_OK;
            boot_status_write(&bs);
        }
        write_boot_log(&meta, BOOT_LOG_SLOT_A, 1, 1);
        arm_boot_watchdog();
        cleanup_before_jump();
        jump_to_image(SLOT_A_BASE);
    }

    /* ── Everything failed — halt ── */
    boot_trace(99u, 0u);
    printf("[BTLDR] All boot paths exhausted — halting\r\n");
#ifdef BOOTLOADER_TRACE
    /* Bench-debug trace build: return to BOOTSEL so markers can be read. */
    reset_usb_boot(0, 0);
#endif
    meta.last_crc_result = CRC_RESULT_FAIL;
    boot_meta_write(&meta);
    {
        boot_status_t bs;
        build_boot_status(&bs, &meta, POST_BOOT_GOLDEN_CRC, 0);
        boot_status_write(&bs);
    }
    while (1)
    {
        __asm("wfi");
    }
}
