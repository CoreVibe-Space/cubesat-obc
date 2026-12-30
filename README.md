# CubeSat OBC — RP2350 / Pico 2W Flight Software

FreeRTOS-based On-Board Computer (OBC) prototype for a CubeSat, targeting the
Raspberry Pi Pico 2W (RP2350). The project includes attitude estimation and
control (7-state quaternion EKF, LQR/PID), flight-mode and fault management,
telemetry/commands, sensor drivers, storage, a dual-slot bootloader and a
host-testable test suite.

> **Status (2026-12-29): engineering prototype — not flight-validated.**
> The authoritative current baseline is
> [docs/project/BASELINE_STATUS.md](docs/project/BASELINE_STATUS.md).
> Many legacy ECSS documents predate the current technical audit and contain
> known contradictions with the code; see [docs/README.md](docs/README.md).
>
> Active development branch: `dev`. Latest tagged release `v0.37.0` (2026-12-29);
> release candidate `v0.37.1` (2026-12-29) is prepared from `dev` on
> `release/v0.37.1` for merge into `main`.

**License:** MIT — see [LICENSE](LICENSE).  
**Target:** Raspberry Pi Pico 2W / RP2350 (Cortex-M33).  
**Host development:** Linux or macOS.

---

## What is implemented (code level)

- **Attitude determination:** 7-state quaternion EKF
  `x = [q0, q1, q2, q3, bx, by, bz]` with accelerometer update and
  tilt-compensated magnetometer yaw update.
- **Control:** LQR full-state controller with mode-scheduled gains and PID
  fallback; detumble/momentum-dump control law.
- **Flight software services:** Data Layer Abstraction (DLA), Flight Mode
  Manager (BOOT/SAFE/DETUMBLE/NOMINAL/DIAGNOSTIC/PAYLOAD), Fault Manager
  (32-entry table, WARNING/ERROR/CRITICAL), EPS monitor with hysteresis,
  POST and event logger API.
- **Tasks:** SensorRead, AttitudeCtrl, Telemetry, Command, HealthMon, GPS,
  DeployMon plus Pico-only Startup/CSPRouter/LED/Heartbeat. PayloadTask is
  compiled for host tests but not started in the active baseline (descoped).
- **Sensors/drivers:** MPU-6050/6500, HMC5883L/QMC5883L, SHT31, BH1750,
  DS3231, INA219 (two instances), GPS NEO-6M/7M, W25Q64, RM3100 and OV2640
  driver code (see current scope decisions below for what is in the baseline).
- **Bootloader/OTA:** dual-slot boot with CRC32 validation, golden restore from
  W25Q64, `fsw_confirmed`, reset-cause detection and boot-log ring buffer;
  CSP firmware upload state machine (host-tested, not hardware-validated).
- **Host tests:** 74 CTest tests (69 unit + 5 integration) using host stubs for
  hardware.

## Current scope decisions (2026-12-21/22)

The following are approved scope/design decisions, **partially implemented**
(pin map, actuator output layer and SAFE electrical outputs are implemented,
pending bench validation):

- Stop using the camera, radiation detector, RM3100, payload 5 V rail and
  external TPS3431 watchdog in the current baseline; free their GPIOs. The
  legacy payload task is no longer started in firmware.
- Keep reaction wheels and magnetorquers: 3× TB6612FNG (RW) and 3× DRV8833
  (MTQ), without an I/O expander, using the approved Option A pin map in
  [BASELINE_STATUS.md](docs/project/BASELINE_STATUS.md) §4.2 (implemented in
  `config/pico_pins.h`; descoped legacy pins kept in
  `config/pico_pins_legacy.h`).
- TB6612 wiring: `AIN1=PWM`, `AIN2=DIR` (plus `PWMA`/`STBY` tied to
  `ACTUATOR_ENABLE`); reverse uses inverted duty (`1-d`), no extra inverter.
  Implemented in `src/actuators/actuator_output.c` (`actuator_output_*`).
- SAFE MODE electrical policy (see
  [BASELINE_STATUS.md](docs/project/BASELINE_STATUS.md) §4.3): SAFE entry
  calls `safety_outputs_apply()` (`ACTUATOR_ENABLE=0`, PWM=0, DIR=0) and emits
  `LOG_EVT_SAFE_ENTRY`; DETUMBLE enables MTQ only, NOMINAL/DIAGNOSTIC enable RW
  only; telemetry, commands, GPS, housekeeping sensors and internal watchdog
  remain active; exit only by `MODE=DETUMBLE`/`DEPLOY` with no active CRITICAL
  fault; WDT/POST critical latches require clean `REBOOT`; minimum 5 s dwell
  enforced in `fmm_request_transition()` (`FMM_ERR_SAFE_DWELL`); no automatic
  exit.
- Radio baseline: UART1 text commands plus CSP/KISS receive on the same HC-12
  link (single RX owner demultiplexes KISS frames and text lines). With SL1
  provisioned, telemetry and command responses are encrypted/authenticated
  over CSP/KISS (port 10/20), commands require the SL1 envelope and legacy
  text is ignored; unprovisioned units fall back to legacy text + raw frames
  for bench bring-up.

## Known limitations / pending work

- **ADCS actuators wired in firmware, bench validation pending**: the actuator
  output layer drives TB6612/DRV8833 PWM/DIR and `ACTUATOR_ENABLE` from
  `attitude_control_task` (torque → RW in NOMINAL/DIAGNOSTIC, dipole → MTQ in
  DETUMBLE); hardware-in-the-loop validation (HW-017) has not been run yet.
- **Event logger** is initialised at startup (`src/services/log/logger.c`,
  single implementation); Class-A events are persisted via `flash_backend`
  to the internal flash reserved region (top 16 KB) and replayed on boot
  (SYS-F-304; host-tested with backend mocks, target flash validation
  pending). The `LOG [n]` text command dumps recent records over UART1.
- **CSP/KISS and Secure Link v1 (SL1) on the Pico target**: a single UART1 RX
  task demultiplexes KISS frames (to libcsp, CSP command port 20) and legacy
  ASCII text lines. When provisioned (`key_store` PSK + boot_id), SL1 uses
  HKDF-SHA-256 + ChaCha20-Poly1305 envelopes for telemetry (port 10),
  command responses and uplink commands with persistent replay state; without
  provisioning the legacy raw `0xAA 0x55` telemetry + text command bench path
  remains active (fail closed for SL1).
- **SRAM usage is high**: `.bss ≈ 429 KB` plus 128 KB FreeRTOS heap on a
  520 KB device; two 128 KB static payload image buffers are the main
  contributors (payload/camera descoped from current baseline).
- **Battery voltage** is read from the GPIO26/ADC0 divider (`100k/100k +
  100nF`, field-calibrated factor 2.08, 2026-12-29) when the reading falls
  inside the 2.5–4.35 V 1S window, with fallback to the INA219 0x40
  system-bus voltage otherwise (`eps_hal.c`; `adc_init()` runs on the first
  EPS tick). Calibrated with the battery at rest (USB powered, charger off)
  against a DMM at the cell (3.96 V, divider feed 3.95 V, raw 2360).
- **SD/FatFs storage path** is a placeholder and shares the W25Q64 chip-select;
  use W25Q64 storage directly.
- **External watchdog TPS3431** is not installed; only the RP2350 internal
  watchdog is used.
- **Hardware verification** is partial; see
  [BASELINE_STATUS.md](docs/project/BASELINE_STATUS.md) §3 and §8.

---

## Prerequisites

### Host build and tests

- Git
- CMake ≥ 3.13
- C compiler (GCC or Clang) with C11 support
- `ninja` optional (recommended)
- `gcovr` optional (coverage)
- `clang-format`, `clang-tidy`, `cppcheck` optional (static analysis)

### Pico 2W cross-build

- ARM GNU Toolchain (`arm-none-eabi-gcc`; tested with 15.2.1)
- Pico SDK 2.2.0 (can use the submodule in `third_party/pico-sdk` or an
  external checkout)
- `picotool` optional for flashing/loading UF2
- `python3` optional for combining bootloader + firmware UF2

---

## Getting started

### 1. Clone and initialise submodules

```bash
git clone <repository-url> cubesat-obc
cd cubesat-obc
git submodule update --init --recursive
```

Apply the third-party compatibility patches (safe to re-run; currently applies
to `third_party/libcsp`):

```bash
bash scripts/apply_patches.sh
```

> **Reproducibility note:** the local Pico SDK tree currently has a small
> `hardware/irq.h` change required for RP2350 compatibility that is not yet
> captured as a patch in `patches/` (see `BASELINE_STATUS.md`). A clean clone
> for Pico builds may need that change applied; see the baseline status before
> reporting a Pico build issue.

### 2. Host build and tests (Linux / macOS)

```bash
cmake -S . -B build_host \
      -DPICO_ENABLED=OFF \
      -DCMAKE_BUILD_TYPE=Debug
cmake --build build_host --parallel
ctest --test-dir build_host --output-on-failure
```

Expected result: **74/74 tests passed**. The host build produces libraries and
test executables only; there is no host firmware binary (the `obc_main.c`
executable is built only for `PICO_ENABLED=ON`).

Run a single test:

```bash
ctest --test-dir build_host -R test_pid --output-on-failure
```

Optional sanitizer build (ASan + UBSan):

```bash
cmake -S . -B build_sanitize -DPICO_ENABLED=OFF \
      -DCMAKE_BUILD_TYPE=Debug -DSANITIZE=ON
cmake --build build_sanitize --parallel
ctest --test-dir build_sanitize --output-on-failure
```

Static analysis (clang-format / clang-tidy / cppcheck):

```bash
bash scripts/static_analysis.sh
```

Coverage (gcovr is configured through `.gcovr`; host builds enable coverage
by default when `SANITIZE=OFF`):

```bash
gcovr --root .
```

### 3. Dev Container / Docker (optional)

- **VS Code Dev Container:** open the repository in VS Code and choose
  **Reopen in Container**. The post-create script initialises submodules and
  configures the host build. Then apply patches and build:
  ```bash
  bash scripts/apply_patches.sh
  cmake --build build --parallel
  ctest --test-dir build --output-on-failure
  ```
- **Docker wrapper:** see [`run_linux.sh`](run_linux.sh):
  ```bash
  bash run_linux.sh build
  bash run_linux.sh test
  bash run_linux.sh coverage
  ```

### 4. Pico 2W cross-build

```bash
export PICO_SDK_PATH="$PWD/third_party/pico-sdk"
# or: export PICO_SDK_PATH=/path/to/pico-sdk

cmake -S . -B build_pico -G Ninja \
      -DPICO_ENABLED=ON \
      -DPICO_SDK_PATH="$PICO_SDK_PATH" \
      -DCMAKE_BUILD_TYPE=Release
cmake --build build_pico --target cubesat_obc_pico
cmake --build build_pico --target cubesat_obc_bootloader
```

Expected outputs:

- Firmware: `build_pico/src/cubesat_obc_pico.uf2` (and `.bin`, `.elf`, `.hex`)
- Bootloader: `build_pico/bootloader/cubesat_obc_bootloader.uf2`
- Combined image:
  ```bash
  python3 scripts/combine_uf2.py \
      build_pico/bootloader/cubesat_obc_bootloader.uf2 \
      build_pico/src/cubesat_obc_pico.uf2 \
      build_pico/cubesat_obc_combined.uf2
  ```

### 5. Flash and run on Pico 2W

1. Connect the Pico 2W over USB. For flashing a UF2, hold **BOOTSEL** while
   connecting (or use SWD/picotool as described in
   [`docs/dev/FLASHING_GUIDE.md`](docs/dev/FLASHING_GUIDE.md)).
2. Copy/drag the `.uf2` (combined image or firmware) to the `RPI-RP2` drive,
   or use `picotool load -x <filename>.uf2`.
3. Connect a USB serial terminal to the Pico USB CDC port
   (`/dev/cu.usbmodem*` on macOS, `/dev/ttyACM*` on Linux; baud rate is not
   significant for USB CDC). Example:
   ```bash
   minicom -D /dev/cu.usbmodem111401
   ```
4. The firmware starts at **FM_BOOT** and progresses through POST/tasks; the
   1 Hz telemetry frame is sent on UART1 (HC-12, 9600 baud) as
   `0xAA 0x55` + 64-byte packet, and text command responses are also sent on
   UART1.
5. Text commands can be sent over UART1 (for example from the Arduino ground
   station in
   [`examples/arduino_ground_station/ground_station/ground_station.ino`](examples/arduino_ground_station/ground_station/ground_station.ino)):
   - `STATUS` — mode, energy, sensor validity, GPS/POST summary
   - `HELP` — command list
   - `POWER_TEST` — INA219 load/bus voltage/current/power (`[CMD] POWER: V=… mV, I=… mA, P=… mW`)
   - `SOLAR_TEST` — INA219 solar panel reading (`[CMD] SOLAR: V=… mV, I=… mA, P=… mW`)
   - `GPS` / `GPSSTATS` — last fix/statistics
   - `MODE=0..5` — request flight mode
   - `REBOOT` — restart

> **Note:** CSP/KISS RX is enabled on the Pico target on the same UART1/HC-12
> link. With SL1 provisioned (`scripts/provision.py`), telemetry and commands
> are encrypted/authenticated (see `docs/protocol/SECURE_LINK_V1.md`); without
> provisioning the legacy text + raw `0xAA 0x55` bench path remains.

---

## Repository layout

```text
src/            Firmware sources (core, control, drivers, services, tasks, actuators, dynamics)
include/        Public headers and host stubs
tests/          Unit tests (tests/unit) and integration tests (tests/integration)
bootloader/     Dual-slot bootloader + OTA helpers
config/         FreeRTOSConfig.h, pico_pins.h, build helpers
docs/           Project/ECSS documentation (see docs/project/BASELINE_STATUS.md)
scripts/        Build, test, static-analysis and CI scripts
patches/        Third-party submodule patches
linker/         RP2350 linker scripts
examples/       Ground station and diagnostic sketches
mechanical/     Enclosure/scad sources
```

## Documentation

- **Current as-built status:** [docs/project/BASELINE_STATUS.md](docs/project/BASELINE_STATUS.md)
- **Documentation index (legacy ECSS + guides):** [docs/README.md](docs/README.md)
- **Build guide:** [docs/dev/BUILD_GUIDE.md](docs/dev/BUILD_GUIDE.md) (historical; see caveats)
- **Flashing guide:** [docs/dev/FLASHING_GUIDE.md](docs/dev/FLASHING_GUIDE.md)
- **Telemetry protocol:** [docs/telemetry/PROTOCOL.md](docs/telemetry/PROTOCOL.md)
- **Contributing:** [CONTRIBUTING.md](CONTRIBUTING.md)
- **Code of conduct:** [CODE_OF_CONDUCT.md](CODE_OF_CONDUCT.md)
- **Changelog:** [CHANGELOG.md](CHANGELOG.md) (releases tagged from v0.36.0; earlier entries are historical)
- **License:** [LICENSE](LICENSE) (MIT)

## Contributing

Please read [CONTRIBUTING.md](CONTRIBUTING.md). Keep build/test evidence with
your change, and distinguish host tests, Pico cross-builds and hardware tests
in every report. Do not claim hardware validation from host-only tests.

## License

MIT — see [LICENSE](LICENSE).
