/**
 * @file uart_rx_demux.c
 * @brief Portable UART1 RX demultiplexer (KISS frames vs ASCII text lines).
 *
 * See include/uart_rx_demux.h and issue #71.
 */

#include "uart_rx_demux.h"

#define DEMUX_MODE_TEXT 0u
#define DEMUX_MODE_KISS 1u

void uart_rx_demux_init(uart_rx_demux_t *demux, uart_rx_text_line_cb text_cb, void *text_ctx,
                        uart_rx_kiss_byte_cb kiss_cb, void *kiss_ctx)
{
  if (demux == NULL)
  {
    return;
  }
  demux->mode = DEMUX_MODE_TEXT;
  demux->line_len = 0u;
  demux->line[0] = '\0';
  demux->text_cb = text_cb;
  demux->text_ctx = text_ctx;
  demux->kiss_cb = kiss_cb;
  demux->kiss_ctx = kiss_ctx;
}

void uart_rx_demux_feed(uart_rx_demux_t *demux, uint8_t byte)
{
  if (demux == NULL)
  {
    return;
  }

  if (demux->mode == DEMUX_MODE_KISS)
  {
    if (demux->kiss_cb != NULL)
    {
      demux->kiss_cb(byte, demux->kiss_ctx);
    }
    if (byte == UART_RX_DEMUX_FEND)
    {
      demux->mode = DEMUX_MODE_TEXT;
    }
    return;
  }

  /* Text mode: FEND starts a KISS frame (discarding any partial text line). */
  if (byte == UART_RX_DEMUX_FEND)
  {
    demux->line_len = 0u;
    demux->line[0] = '\0';
    demux->mode = DEMUX_MODE_KISS;
    if (demux->kiss_cb != NULL)
    {
      demux->kiss_cb(byte, demux->kiss_ctx);
    }
    return;
  }

  if ((byte == '\r') || (byte == '\n'))
  {
    if (demux->line_len > 0u)
    {
      demux->line[demux->line_len] = '\0';
      if (demux->text_cb != NULL)
      {
        demux->text_cb(demux->line, demux->text_ctx);
      }
      demux->line_len = 0u;
    }
    return;
  }

  /* Keep printable ASCII only; drop control/8-bit garbage outside KISS. */
  if ((byte >= 0x20u) && (byte <= 0x7Eu) && (demux->line_len < (UART_RX_DEMUX_LINE_MAX - 1u)))
  {
    demux->line[demux->line_len] = (char)byte;
    demux->line_len++;
  }
}
