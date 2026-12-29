#ifndef PICO_USART_H
#define PICO_USART_H

/**
 * @file pico_usart.h
 * @brief Thread-safe UART1 functions for Pico OBC
 */

#ifdef PICO_BUILD
  #include <stdbool.h>
  #include <stddef.h>

/**
 * @brief Thread-safe wrapper for uart_puts to UART1 (single atomic write)
 */
void uart1_puts_safe(const char *str);
void uart1_write_buf(const uint8_t *data, size_t len);

/**
 * @brief Acquire UART1 lock for atomic multi-write operations
 * Use with uart1_write_unsafe() and uart1_release_lock()
 */
void uart1_acquire_lock(void);

/**
 * @brief Release UART1 lock
 */
void uart1_release_lock(void);

/**
 * @brief Write to UART1 WITHOUT acquiring lock (use within uart1_acquire_lock/uart1_release_lock)
 */
void uart1_write_unsafe(const char *str);

/**
 * @brief Pop one complete text command line received on UART1.
 *
 * Lines are demultiplexed from KISS/CSP frames by the single UART1 RX task
 * (see uart_rx_demux.h) and queued for CommandTask. Non-blocking.
 *
 * @param out      Destination buffer (NUL-terminated on success).
 * @param out_len  Destination size in bytes (must be > 0).
 * @return true if a line was copied, false when the queue is empty.
 */
bool uart1_text_pop(char *out, size_t out_len);

#endif  // PICO_BUILD

#endif  // PICO_USART_H
