/**
 * @file flash_backend.h
 * @brief Flash-backed log storage interface.
 *
 * Provides the flush/recover hooks used by the event logger: every Class-A
 * (CRITICAL) log record is flushed as a packed log_event_t batch (40 B), and
 * valid sectors are replayed on boot via flash_backend_recover().  On host
 * builds the stub appends raw records to /tmp/obc_log.bin and recovery is a
 * no-op.  On Pico builds the real implementation calls flash_range_erase() +
 * flash_range_program() with interrupt protection, writing to the top 16 KB
 * of the 4 MB internal XIP flash (0x103FC000–0x103FFFFF, reserved region).
 *
 * Tests may supply strong-symbol overrides to intercept flush/recover calls.
 *
 * Spec ref: SYS-F-304 (SyRS-OBC-001); SRR-OBC-001 ACT-16
 */

#ifndef FLASH_BACKEND_H
#define FLASH_BACKEND_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C"
{
#endif

  /**
   * @brief Write @p len bytes from @p buf to persistent log storage.
   *
   * The caller (logger) passes packed @ref log_event_t records and a
   * non-zero length that is a multiple of sizeof(log_event_t).
   *
   * This function must complete synchronously with respect to its caller.
   * It is NOT ISR-safe and must NOT be called from interrupt context.
   *
   * On Pico builds: disables interrupts, erases a 4 KB flash sector, and
   * programs the header + payload.  Sectors are used round-robin.
   * On host builds: appends raw bytes to /tmp/obc_log.bin.
   *
   * @param buf  Pointer to the data to persist (read-only).
   * @param len  Number of bytes to write.
   */
  void flash_backend_flush(const uint8_t *buf, size_t len);

  /**
   * @brief Scan flash log sectors on boot and replay valid records.
   *
   * For each sector with a valid magic + CRC32 header, invokes @p cb
   * with a pointer to the raw payload and its length.  The logger
   * replays Class-A records into the live ring without re-persisting.
   *
   * Pico builds read the XIP log region directly; the host stub is a
   * no-op (tests override it with a strong symbol).
   *
   * @param cb  Recovery callback — must not be NULL.
   */
  void flash_backend_recover(void (*cb)(const uint8_t *payload, uint32_t len));

#ifdef __cplusplus
}
#endif

#endif /* FLASH_BACKEND_H */
