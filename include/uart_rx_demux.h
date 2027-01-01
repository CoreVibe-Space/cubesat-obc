/**
 * @file uart_rx_demux.h
 * @brief Portable UART1 RX demultiplexer: KISS frames vs ASCII text lines.
 *
 * Issue #71 baseline: the Pico target keeps the legacy UART1 text command
 * path while enabling CSP/KISS receive on the same HC-12 link. A single RX
 * owner (the pico_usart RX task) feeds every received byte into this demux:
 *
 *  - 0xC0 (KISS FEND) starts/ends a KISS frame; every byte of the frame
 *    (including FEND and 0xDB escapes) is forwarded verbatim to the KISS
 *    callback so libcsp's csp_kiss_rx() decodes it. An empty FEND (no
 *    payload bytes forwarded yet) keeps the demuxer in KISS mode instead
 *    of leaving it half a frame out of phase with the frame decoder when
 *    a FEND byte is lost on the half-duplex radio link.
 *  - Outside a KISS frame, printable ASCII bytes form a text line terminated
 *    by CR or LF; complete lines are forwarded to the text callback.
 *  - Bytes outside printable ASCII in text mode (except CR/LF) are ignored;
 *    an unfinished text line is discarded when a KISS frame starts.
 *
 * The module is pure C with no FreeRTOS/hardware dependencies so it can be
 * unit-tested on host. Callbacks run in the caller's context (RX task).
 */

#ifndef UART_RX_DEMUX_H
#define UART_RX_DEMUX_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C"
{
#endif

#define UART_RX_DEMUX_LINE_MAX 64u /**< includes NUL terminator */
#define UART_RX_DEMUX_FEND 0xC0u

  typedef void (*uart_rx_text_line_cb)(const char *line, void *ctx);
  typedef void (*uart_rx_kiss_byte_cb)(uint8_t byte, void *ctx);

  typedef struct
  {
    uint8_t mode;             /**< 0 = text, 1 = KISS (internal state) */
    uint8_t kiss_has_payload; /**< non-FEND bytes forwarded in current KISS frame */
    char line[UART_RX_DEMUX_LINE_MAX];
    size_t line_len;
    uart_rx_text_line_cb text_cb;
    void *text_ctx;
    uart_rx_kiss_byte_cb kiss_cb;
    void *kiss_ctx;
  } uart_rx_demux_t;

  /**
   * @brief Initialise the demuxer. Either callback may be NULL to drop that
   *        stream; both contexts may be NULL.
   */
  void uart_rx_demux_init(uart_rx_demux_t *demux, uart_rx_text_line_cb text_cb, void *text_ctx,
                          uart_rx_kiss_byte_cb kiss_cb, void *kiss_ctx);

  /**
   * @brief Feed one received byte into the demuxer.
   */
  void uart_rx_demux_feed(uart_rx_demux_t *demux, uint8_t byte);

#ifdef __cplusplus
}
#endif

#endif /* UART_RX_DEMUX_H */
