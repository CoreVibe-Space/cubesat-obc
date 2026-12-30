# Coverity modeling file

`coverity/modeling_file.c` is a Coverity **modeling file**: it tells the
Coverity analysis engine how to treat a few functions whose real behavior it
cannot infer from the host build, which reduces false positives (Coverity's
documentation notes most false positives come from a small number of
functions).

It is **not compiled** by CMake and is not part of the firmware or the host
test binary. It only exists for static analysis.

## What is modeled and why

Coverity analyzes the host build (`PICO_ENABLED=OFF`). Some host stubs and
mocks report success without filling their output buffers, so Coverity derives
a model that treats the output as uninitialized and reports false `UNINIT` /
`OVERRUN` defects at callers. The models state the real hardware contract: on
success, the output buffer is written.

| Function | Host source | Modeled behavior |
|---|---|---|
| `i2c_bus_read` | `src/drivers/i2c/host_i2c.c` | on success (`0`), writes `len` bytes to `data` |
| `i2c_bus_write_read` | `src/drivers/i2c/host_i2c.c` | on success (`0`), reads `tx_len` bytes and writes `rx_len` bytes to `rx` |
| `sd_spi_read_sector` | `src/drivers/payload/host_sd_spi_stubs.c` | on `true`, writes the 512-byte sector buffer |
| `telemetry_storage_read` | `src/drivers/payload/telemetry_storage_stub.c` | on `true`, writes the whole `telemetry_record_t` |
| `telemetry_storage_read_batch` | `src/drivers/payload/telemetry_storage_stub.c` | writes `result` elements; result never exceeds `max_count` |

The file follows Coverity modeling rules: no `#include`s, only primitive
types, and uninitialized locals stand for "any value".

## Using it locally (`scripts/coverity_scan.sh`)

The local analysis script builds the model library automatically when
`cov-make-library` is available and passes it to `cov-analyze`:

```bash
cov-make-library --output-file artifacts/coverity/user_models.xmldb coverity/modeling_file.c
cov-analyze --dir artifacts/coverity/cov-int ... --model-file artifacts/coverity/user_models.xmldb
```

Note: the free Coverity Scan download (`cov-analysis` for `cov-build`) may not
include `cov-make-library`/`cov-analyze`; in that case the script logs that
modeling is unavailable and continues, and the hosted service uses the file
uploaded to the project (next section).

## Using it with Coverity Scan (hosted)

The GitHub Actions workflow uploads a build capture (`cov-int`) and Coverity
Scan runs `cov-analyze` on the server; the workflow cannot pass a model file.
A **project administrator** must upload `coverity/modeling_file.c` once in the
Coverity Scan project settings (Analysis settings → Modeling file):

<https://scan.coverity.com/projects/cubesat-obc>

After uploading, the next submitted build uses the models. Coverity Scan does
not pick up repository changes automatically: re-upload the file whenever it
changes.

## References

- Coverity documentation: "Models and primitives" /
  "Using custom models to improve analysis results"
- `cov-make-library --output-file <file> <model.c>`
- `cov-analyze --model-file <file>` (or legacy `--user-model-file`)
