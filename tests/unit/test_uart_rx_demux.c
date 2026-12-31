/**
 * @file test_uart_rx_demux.c
 * @brief Unit tests for the portable UART1 RX demultiplexer (issue #71).
 */

#include "uart_rx_demux.h"

#include <assert.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

static int g_failures = 0;

#define CHECK(cond, msg)                                          \
  do                                                              \
  {                                                               \
    if (!(cond))                                                  \
    {                                                             \
      printf("  FAIL [%s:%d] %s\n", __func__, __LINE__, msg);     \
      g_failures++;                                               \
    }                                                             \
  } while (0)

typedef struct
{
  char lines[16][UART_RX_DEMUX_LINE_MAX];
  size_t line_count;
  uint8_t kiss[512];
  size_t kiss_len;
} capture_t;

static void on_text(const char *line, void *ctx)
{
  capture_t *c = (capture_t *)ctx;
  if (c->line_count < 16u)
  {
    snprintf(c->lines[c->line_count], sizeof(c->lines[0]), "%s", line);
    c->line_count++;
  }
}

static void on_kiss(uint8_t byte, void *ctx)
{
  capture_t *c = (capture_t *)ctx;
  if (c->kiss_len < sizeof(c->kiss))
  {
    c->kiss[c->kiss_len++] = byte;
  }
}

static void feed_bytes(uart_rx_demux_t *d, const uint8_t *data, size_t len)
{
  for (size_t i = 0; i < len; i++)
  {
    uart_rx_demux_feed(d, data[i]);
  }
}

static void feed_str(uart_rx_demux_t *d, const char *s)
{
  feed_bytes(d, (const uint8_t *)s, strlen(s));
}

static void test_text_lines(void)
{
  capture_t cap = {0};
  uart_rx_demux_t d;
  uart_rx_demux_init(&d, on_text, &cap, on_kiss, &cap);

  feed_str(&d, "STATUS\r\nMODE=3\n\nHELP\r");
  CHECK(cap.line_count == 3u, "three lines emitted");
  CHECK(strcmp(cap.lines[0], "STATUS") == 0, "CRLF line");
  CHECK(strcmp(cap.lines[1], "MODE=3") == 0, "LF line");
  CHECK(strcmp(cap.lines[2], "HELP") == 0, "CR line");
  CHECK(cap.kiss_len == 0u, "no KISS bytes for text");
}

static void test_text_fragmented_and_overflow(void)
{
  capture_t cap = {0};
  uart_rx_demux_t d;
  uart_rx_demux_init(&d, on_text, &cap, on_kiss, &cap);

  const char *cmd = "LOG 8\r\n";
  for (size_t i = 0; i < strlen(cmd); i++)
  {
    uart_rx_demux_feed(&d, (uint8_t)cmd[i]);
  }
  CHECK(cap.line_count == 1u && strcmp(cap.lines[0], "LOG 8") == 0, "fragmented line");

  /* Long line: accepted bytes are capped at LINE_MAX-1; no overflow. */
  char long_line[UART_RX_DEMUX_LINE_MAX + 16];
  memset(long_line, 'A', sizeof(long_line));
  long_line[sizeof(long_line) - 2u] = '\r';
  long_line[sizeof(long_line) - 1u] = '\0';
  feed_bytes(&d, (const uint8_t *)long_line, sizeof(long_line) - 1u);
  CHECK(cap.line_count == 2u, "long line emitted once");
  CHECK(strlen(cap.lines[1]) == UART_RX_DEMUX_LINE_MAX - 1u, "line capped at 63 chars");

  /* Non-printable garbage outside KISS is ignored. */
  feed_bytes(&d, (const uint8_t *)"\x01\x02\x7f" "OK\r", 6u);
  CHECK(cap.line_count == 3u && strcmp(cap.lines[2], "OK") == 0, "garbage ignored");
}

static void test_kiss_frame_passthrough(void)
{
  capture_t cap = {0};
  uart_rx_demux_t d;
  uart_rx_demux_init(&d, on_text, &cap, on_kiss, &cap);

  /* KISS frame: FEND, TNC_DATA(0), payload with escaped bytes, FEND. */
  const uint8_t frame[] = {0xC0, 0x00, 0x11, 0x22, 0xDB, 0xDC, 0x33, 0xC0};
  feed_bytes(&d, frame, sizeof(frame));

  CHECK(cap.kiss_len == sizeof(frame), "full KISS frame forwarded");
  CHECK(memcmp(cap.kiss, frame, sizeof(frame)) == 0, "KISS bytes verbatim");
  CHECK(cap.line_count == 0u, "no text emitted for KISS frame");

  /* Back-to-back KISS frames. */
  cap.kiss_len = 0u;
  const uint8_t frame2[] = {0xC0, 0x00, 0x44, 0xC0, 0xC0, 0x00, 0x55, 0xC0};
  feed_bytes(&d, frame2, sizeof(frame2));
  CHECK(cap.kiss_len == sizeof(frame2), "back-to-back KISS frames forwarded");
  CHECK(memcmp(cap.kiss, frame2, sizeof(frame2)) == 0, "back-to-back bytes verbatim");
}

static void test_kiss_resync_after_lost_fend(void)
{
  capture_t cap = {0};
  uart_rx_demux_t d;
  uart_rx_demux_init(&d, on_text, &cap, on_kiss, &cap);

  /* Leading FEND lost: the tail of frame 1 reaches the demuxer, so the first
   * FEND it sees is frame 1's closing FEND. The next complete frame must
   * still be forwarded verbatim instead of leaving demuxer and decoder half
   * a frame out of phase forever (bench failure: RX died after ~100 cmds). */
  const uint8_t tail[] = {0x11, 0x22, 0x33, 0xC0};
  feed_bytes(&d, tail, sizeof(tail));
  const uint8_t frame2[] = {0xC0, 0x00, 0x44, 0x55, 0xC0};
  feed_bytes(&d, frame2, sizeof(frame2));

  const uint8_t expect[] = {0xC0, 0xC0, 0x00, 0x44, 0x55, 0xC0};
  CHECK(cap.kiss_len == sizeof(expect), "resynced frame forwarded");
  CHECK(memcmp(cap.kiss, expect, sizeof(expect)) == 0, "resynced bytes verbatim");
  CHECK(cap.line_count == 0u, "no text emitted during KISS resync");

  /* Text is decoded again after the resynced frame ends. */
  feed_str(&d, "STATUS\r");
  CHECK(cap.line_count == 1u && strcmp(cap.lines[0], "STATUS") == 0,
        "text resumes after KISS resync");
}

static void test_kiss_resync_after_lost_trailing_fend(void)
{
  capture_t cap = {0};
  uart_rx_demux_t d;
  uart_rx_demux_init(&d, on_text, &cap, on_kiss, &cap);

  /* Trailing FEND lost: frame 1 runs into frame 2's opening FEND. Frame 3
   * must be delivered intact once the demuxer is back in KISS mode. */
  const uint8_t frame1[] = {0xC0, 0x00, 0xAA, 0xBB};
  feed_bytes(&d, frame1, sizeof(frame1));
  const uint8_t frame2[] = {0xC0, 0x00, 0xCC, 0xDD, 0xC0};
  feed_bytes(&d, frame2, sizeof(frame2));
  const uint8_t frame3[] = {0xC0, 0x00, 0x11, 0x22, 0xC0};
  feed_bytes(&d, frame3, sizeof(frame3));

  const uint8_t expect_tail[] = {0xC0, 0x00, 0x11, 0x22, 0xC0};
  CHECK(cap.kiss_len >= sizeof(expect_tail), "frame 3 bytes forwarded");
  CHECK(memcmp(&cap.kiss[cap.kiss_len - sizeof(expect_tail)], expect_tail,
               sizeof(expect_tail)) == 0,
        "frame 3 forwarded intact after lost trailing FEND");
}

static void test_mixed_stream_and_partial_text_discard(void)
{
  capture_t cap = {0};
  uart_rx_demux_t d;
  uart_rx_demux_init(&d, on_text, &cap, on_kiss, &cap);

  /* Partial text is discarded when a KISS frame starts. */
  feed_str(&d, "STA");
  const uint8_t kiss_frame[] = {0xC0, 0x00, 0xAA, 0x55, 0xC0};
  feed_bytes(&d, kiss_frame, sizeof(kiss_frame));
  CHECK(cap.line_count == 0u, "partial text discarded at FEND");
  CHECK(cap.kiss_len == sizeof(kiss_frame), "KISS frame received");

  /* Text after the frame is decoded again. */
  feed_str(&d, "STATUS\r");
  CHECK(cap.line_count == 1u && strcmp(cap.lines[0], "STATUS") == 0,
        "text resumes after KISS frame");
}

static void test_null_callbacks_and_args(void)
{
  uart_rx_demux_t d;
  uart_rx_demux_init(&d, NULL, NULL, NULL, NULL);
  feed_str(&d, "STATUS\r");
  const uint8_t frame[] = {0xC0, 0x00, 0x01, 0xC0};
  feed_bytes(&d, frame, sizeof(frame));
  uart_rx_demux_init(NULL, on_text, NULL, on_kiss, NULL);
  uart_rx_demux_feed(NULL, 0x41);
  CHECK(true, "NULL callbacks/args do not crash");
}

int main(void)
{
  printf("=== UART RX Demux Tests ===\n");
  test_text_lines();
  test_text_fragmented_and_overflow();
  test_kiss_frame_passthrough();
  test_kiss_resync_after_lost_fend();
  test_kiss_resync_after_lost_trailing_fend();
  test_mixed_stream_and_partial_text_discard();
  test_null_callbacks_and_args();
  printf("=== Results: %d failures ===\n", g_failures);
  return g_failures > 0 ? 1 : 0;
}
