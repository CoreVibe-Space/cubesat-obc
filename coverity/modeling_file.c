/*
 * Coverity modeling file — CubeSat OBC
 *
 * This is a Coverity Scan / Coverity Analysis modeling file. It is NOT
 * compiled into the firmware or the host test build; it only describes the
 * behavior of a few functions to the Coverity analysis engine, so it can
 * override the model it would otherwise derive from the host stubs.
 *
 * Why this file exists
 * --------------------
 * Coverity analyzes the host build (PICO_ENABLED=OFF). Several host stubs and
 * mocks intentionally do not reproduce real driver behavior: they report
 * success without filling their output buffers. Coverity derives its function
 * models from those stubs and then reports false UNINIT / OVERRUN defects in
 * every caller that consumes the output. The models below state the real
 * hardware contract instead: on success, the output buffer is written.
 *
 * Modeling file rules (Coverity):
 * - A model file cannot include any header files. Only built-in primitives
 *   (int, char, void, _Bool) are available; rudimentary typedefs/structs are
 *   sufficient.
 * - Functions are matched by name and parameter types; the signatures below
 *   must match the real declarations in the project.
 * - An uninitialized local variable deliberately represents "any value".
 *
 * Usage
 * -----
 * Local / on-premise analysis (scripts/coverity_scan.sh does this):
 *   cov-make-library --output-file user_models.xmldb coverity/modeling_file.c
 *   cov-analyze --dir cov-int ... --model-file user_models.xmldb
 *
 * Coverity Scan (hosted, scan.coverity.com):
 *   A project administrator uploads this file in the project's analysis
 *   settings (Modeling file). The workflow does not reference it directly.
 *   See coverity/README.md.
 */

/* ---- Minimal built-in types (no headers allowed in modeling files) ---- */
typedef unsigned char uint8_t;
typedef unsigned int uint32_t;
typedef unsigned long size_t;
typedef _Bool bool;

typedef struct telemetry_record telemetry_record_t;

/*
 * I2C bus — src/drivers/i2c/host_i2c.c (host mock)
 *
 * The host mock fills data[0] for single-byte reads and returns 0 for
 * multi-byte reads without touching the rest of the buffer. The real driver
 * (src/drivers/i2c/pico_i2c.c) fills the whole transfer on success (0).
 * Without this model Coverity reports false UNINIT reads in callers that
 * parse the returned buffer (ds3231, bh1750, mpu6050, sht31, hmc5883l,
 * command_task, ina219).
 */
int i2c_bus_read(uint8_t addr, uint8_t *data, size_t len)
{
  int result;

  if (result == 0)
  {
    __coverity_write_buffer_bytes__((void *)data, (unsigned)len);
  }
  return result;
}

int i2c_bus_write_read(uint8_t addr, const uint8_t *tx, size_t tx_len, uint8_t *rx, size_t rx_len)
{
  int result;

  if (result == 0)
  {
    __coverity_read_buffer_bytes__((const void *)tx, (unsigned)tx_len);
    __coverity_write_buffer_bytes__((void *)rx, (unsigned)rx_len);
  }
  return result;
}

/*
 * SD card over SPI — src/drivers/payload/host_sd_spi_stubs.c (host stub)
 *
 * The host stub returns true without filling the 512-byte sector buffer; the
 * real driver (src/drivers/payload/sd_spi.c) fills it on success.
 */
bool sd_spi_read_sector(uint32_t sector, uint8_t *buffer)
{
  bool result;

  if (result)
  {
    __coverity_write_buffer_bytes__((void *)buffer, 512u);
  }
  return result;
}

/*
 * Telemetry flash storage — src/drivers/payload/telemetry_storage_stub.c
 * (host stub)
 *
 * The host stub returns true / 0 without writing the output record(s); the
 * W25Q64 implementation fills them on success. read_batch never returns more
 * than max_count records.
 */
bool telemetry_storage_read(uint32_t address, telemetry_record_t *record)
{
  bool result;

  if (result)
  {
    __coverity_writeall__(record);
  }
  return result;
}

uint32_t telemetry_storage_read_batch(uint32_t start_seq, telemetry_record_t *records,
                                      uint32_t max_count)
{
  uint32_t result;

  if (result > max_count)
  {
    __coverity_panic__();
  }
  if (result > 0u)
  {
    __coverity_write_buffer_elements__((void *)records, result);
  }
  return result;
}
