# Baseline Status — CubeSat OBC

**Last updated:** 2026-12-31 (S3 signed OTA update)  
**Repository baseline:** branch `dev` plus EPS/GS fixes backported from public `main` (through `9833f60`). Historical audit baseline: `dev` `8e4efd8d4892bcd78c5b27f628d072f51b89d0f7` (2026-07-23).  
**Basis:** technical audit and hardware verification sessions (2026-12-19 to
2026-12-22) plus bench verification 2026-12-27 (parent repository
`cubesat-project` `docs/verification_report.md`).

> This document is the authoritative as-built status summary for the current
> engineering baseline. The older ECSS document set predates this audit and
> contains known contradictions with the code; see §7.

---

## 1. Executive Summary

The repository contains a substantial FreeRTOS-based OBC prototype with a
host-testable architecture (Data Layer Abstractions, Flight Mode Manager,
Fault Manager, EPS monitor, 7-state quaternion EKF, LQR/PID, drivers,
bootloader/OTA and 82 CTest tests).

It is **not yet a flight-validated baseline**. The main gaps are:

- ADCS actuator outputs are implemented in firmware (Option A pin map,
  `actuator_output` layer, mode gating, SAFE outputs) but not yet validated
  on the bench.
- The event logger (`src/services/log/logger.c`) is initialised at startup;
  the duplicate `src/core/event_logger.c` was removed. Class-A events are
  persisted via `flash_backend` to the internal flash reserved region
  (0x103FC000–0x103FFFFF) and replayed on boot; on-target flash validation
  is pending (host tests use backend mocks).
- CSP/KISS receive is enabled on the Pico target: one UART1 RX task demuxes KISS frames (libcsp, CSP command port 20) from legacy ASCII text lines. Secure Link v1 (SL1) is implemented: when provisioned with a `key_store` PSK, telemetry/commands are encrypted+authenticated (HKDF-SHA-256 + ChaCha20-Poly1305, boot_id/seq replay state, persistent command state); without provisioning the legacy text + raw `0xAA 0x55` bench path is used (fail closed for SL1).
- Signed OTA (S3 #31, `docs/security/SIGNED_OTA_V1.md`): the bootloader and
  the upload state machine verify ECDSA secp256k1/SHA-256 signatures
  (picotool-compatible PICOBIN `IMAGE_DEF`) against a provisioned key
  fingerprint (`0x10315000`) and enforce a persisted anti-rollback counter in
  `boot_meta_t`; unsigned/tampered/wrong-key/rollback images are rejected on
  upload verify and boot (including fresh first-boot and golden restore).
  Host tests cover valid/unsigned/tampered/wrong-key/rollback images; HIL
  scenario 7 over HC-12 is pending a bench run.
- Several hardware/scope items are descoped for the current baseline (see §4).
- The existing ECSS/documents set is extensive but not aligned with the code.

---

## 2. Repository State

| Item | State |
|---|---|
| Active branch | `dev` (tracking `origin/dev`); RC branch `release/v0.37.1` |
| HEAD | `dev` at PR #89 merge (`b4a4b79`, 2026-12-29): 14 Coverity Scan fixes (deploy monitor timeout check + test hardening, compile-time pin-map assertions) |
| `main` | `v0.37.0` released (2026-12-29); `release/v0.37.1` RC PR pending |
| Tags / releases | `v0.37.0` (2026-12-29); `v0.37.1` RC prepared (2026-12-29) |
| Documented versions | `CMakeLists.txt` = CHANGELOG = RELEASE_NOTES = 0.37.1 (2026-12-29); ECSS documents still cite 0.29.0 (historical) |
| Submodules | `libcsp` (v2.1-72, local modifications), `FreeRTOS-Kernel` (V10.4.0-kernel-only-806), `pico-sdk` (2.2.0, local `hardware/irq.h` change + dirty nested submodules) |
| Reproducibility | `scripts/apply_patches.sh` covers libcsp only; `pico-sdk/irq.h` change is not captured in `patches/` |
| Licence | MIT (`LICENSE`) |

**Notes:** `main` was fast-forwarded from `dev` and tagged `v0.36.0`
(2026-12-27); this is the first Git tag/release. Earlier `v0.x` entries in the
changelog/release notes remain historical and untagged.

---

## 3. Verification Status

### 3.1 Host and target builds

| Check | Result | Evidence / limitation |
|---|---|---|
| Host build + CTest (clean build outside repo) | **72/72 tests passed** (13.56 s); **74/74** after merged logger + actuator changes (2026-12-28); **82/82** with S3 signed OTA tests (2026-12-31) | Fresh build on 2026-12-19; macOS clang; 138 project warnings (excluding third_party); 2026-12-28 removes duplicate `event_logger_test`, adds `test_pin_map`, `test_actuator_output`, `test_safety_wiring` and logger/FMM/health tests; 2026-12-31 adds `test_ota_verify`, `test_ota_key`, `test_ota_policy`, extended `test_fw_upload`/Python tool tests |
| Pico firmware build (`cubesat_obc_pico`) | **Passed** | ARM GNU 15.2.1; `.text=461176`, `.bss=429588`, `.data=9312`, `.noinit=6924` bytes (2026-12-28); S3 build `.text=481216`, `.bss=186168`, `.bin=477124` B (signed 477372 B) |
| Bootloader build (`cubesat_obc_bootloader`) | **Passed** | S3 build (with micro-ecc/SHA-256/ota_key/ota_policy): `.text=47248`, `.bss=16460`, `.bin=45204` B (fits 64 KiB; 2026-12-31) |
| Sanitizers (ASan+UBSan) | **72/72 passed** (historical artifact) | `artifacts/test_results/sanitize_tests.txt`; not re-run in audit |
| Coverage | **91 %** (1362/1487) in historical artifact | `.gcovr` only includes `src/control`, `src/core`, `src/services`; excludes drivers/tasks/bootloader |
| Static analysis | clang-format/clang-tidy/cppcheck passed (historical) | `artifacts/static_analysis.log`; not re-run locally |
| CI | host build/test/static + CodeQL + Coverity | `.github/workflows/ci.yml` does not cross-compile the Pico target |
| Hardware-in-the-loop | Documented 13 PASS / 1 PARTIAL, **not reproducible from repo** | No raw HIL logs/scripts committed; audit did not run full HIL |

### 3.2 Hardware observations (2026-12-21/22 and 2026-12-27, Pico 2W connected)

| Observation | Value |
|---|---|
| USB CDC | `/dev/cu.usbmodem111401` (Pico powered/connected); `picotool` detects RP2350 USB serial, not BOOTSEL |
| Runtime mode / flags | `mode=3 NOMINAL`, `energy=NOMINAL`, `flags=0x1F` (IMU/temp/humidity/lux/RTC valid); `STATUS` reports IMU/Temp/Mag OK |
| Telemetry | 1 Hz binary/text output; heap `39296` bytes free, `min_ever=39296` stable in observed window |
| Sensors | `temp≈27.7 °C`, `lux≈63.3`; GPS fix reported `valid=1`, `sats=6`, `alt=9.0 m`, `hdop=2.0`; actual coordinates omitted — illustrative example: `lat=-12.34567`, `lon=45.67890` |
| POST | `boot=2`, `reason=POWER_ON`, `pass=8/10` (two non-critical tests not identified) |
| INA219 0x40 | Connected to **battery load / boost bus** (not cell): `POWER_TEST` 4872 mV, 146 mA, 708 mW; voltmeter on boost/carga 4.87 V (Δ≈2 mV) |
| INA219 0x41 | Connected to **solar panel**: `SOLAR_TEST` 600–1160 mV at low light (3 mA max observed); panel near window; not charging (Vin too low for TP4056) |
| Battery | 1S LiPo measured 3.68–3.90 V; single-cell voltage must be read via ADC0/GPIO26, not INA219 0x40 |
| Battery divider | Rebuilt with R1=99.4 kΩ, R2=99.5 kΩ, C=100 nF; node with high-impedance ADC expected ≈VBATT/2; DMM (~1 MΩ) loaded node reading 1.84–1.90 V vs 1.94–2.00 V real |
| Actuators | Not yet wired/implemented; PWM/DIR mapping approved (see §4) |
| SAFE MODE | Logic host-tested; electrical behavior not yet implemented/verified |
| Post-boot | `GPSHELP` is not a command (prefix match maps it to `GPS`); `POWER_TEST`/`SOLAR_TEST` output observed as above |
| Battery ADC0 (2026-12-29) | `eps_hal.c` reads ADC0/GPIO26 with divider factor recalibrated to **2.08**, measured at rest (USB powered, charger off): VBATT+ 3.96 V, divider feed (R1 top) 3.95 V, divider node 1.88 V on a ~1 MΩ DMM (≈1.975 V unloaded), 3V3 rail 3.33 V, ADC raw 2360 (1.902 V at 3.3 V) → ADC reads ~3.7 % low, absorbed by the factor. Previous 2.12 / 2.033 factors were derived from charging-state or non-simultaneous readings. Reading inside the 2.5–4.35 V window is used, else falls back to INA219 0x40 |
| Battery telemetry (2026-12-27) | Charged 1S cell: `battery_mv` 3956..3965 mV (`vbat 3.96 V`), `obc_battery_soc` 76 %, bus 4824 mV (separate INA219), `mode=3 NOMINAL`. Low cell (2.9 V) correctly reported EMERGENCY/SAFE |
| `POWER_TEST` / `SOLAR_TEST` (2026-12-27) | `[CMD] POWER: V=4816 mV, I=154 mA, P=741 mW`; `[CMD] SOLAR: V=4340 mV, I=1 mA, P=2 mW` (GS sketch keeps `[CMD]` prefix) |
| GPS (2026-12-27) | Fix cached (`gps_valid=1`, sats 4..12, alt 24.8 m) but NEO-7M stream stops after boot (`[gps_task] GPS no data timeout`); `GPSSTATS` rx=154, chksum_err=11, fix_valid=17 — live NMEA wiring/antenna pending |
| GS MCU link (2026-12-27) | Arduino Nano CH340 9600 8N1; 20 ms binary-frame resync timeout after mid-frame resets; full stack parser success 100 % |
| `REBOOT` / watchdog (2026-12-28) | Hardware-verified on Pico 2W: `REBOOT` drops USB at ~0.5 s and returns at ~1.2 s (bootloader + app), `FAULTS: OK`, telemetry resumes 1 Hz; 35 s stable window with 1 boot, HealthMon tick every 5 s, 13798 telemetry records recovered from W25Q64 |

---

## 4. Approved Scope and Design Decisions (2026-12-21/22)

These decisions are **design/scope decisions**. The Option A pin map and the
actuator/SAFE electrical outputs were implemented on 2026-12-28 (merged into
`dev`), pending bench validation; remaining gaps are noted per subsection.

### 4.1 Scope decisions

| Item | Decision |
|---|---|
| Camera (OV2640) | Descoped from current baseline (frees GPIO2/3/14) |
| Radiation detector | Descoped (no measurement instrument) |
| RM3100 | Descoped (frees SPI CS GPIO6 / removes `MAG_DRDY` conflict) |
| Payload 5 V rail (`PAYLOAD_ENABLE`) | Descoped (frees GPIO21) |
| External watchdog TPS3431 | Not installed; descoped (frees GPIO20) |
| Reaction wheels | **Kept** (with MTQ); drivers confirmed |
| Magnetorquers | **Kept** |
| Pin expander | **Not used** (no MCP23017) |
| RF interface | UART1 HC-12: CSP/KISS + SL1 when provisioned, legacy text/raw bench fallback when not |
| Battery | 1S LiPo 3.0–4.2 V |
| Divider | R1=100 kΩ 1%, R2=100 kΩ 1%, C=100 nF (installed measurements 99.4/99.5 kΩ); formula `Vbatt_mV = adc_raw × 3300 / 4095 × 2` |
| Actuator drivers | 3× TB6612FNG (RW), 3× DRV8833 (MTQ) |

### 4.2 Pin map — Option A (approved, implemented)

| GPIO | Assignment | GPIO | Assignment |
|---|---|---|---|
| 0 / 1 | UART0 GPS TX/RX | 14 | MTQ_Z_DIR |
| 2 | MTQ_X_DIR | 15 | MTQ_Y_PWM |
| 3 | MTQ_Y_DIR | 16 | SPI0 MISO |
| 4 / 5 | I2C0 SDA/SCL | 17 | MTQ_Z_PWM |
| 6 | RW1_DIR | 18 / 19 | SPI0 SCK / MOSI |
| 7 | SPI0 CS W25Q64 | 20 | RW2_DIR |
| 8 / 9 | UART1 HC-12 TX/RX | 21 | RW3_DIR |
| 10 | RW1_PWM | 22 | MTQ_X_PWM |
| 11 | RW2_PWM | 26 | ADC0 battery divider (100k/100k + 100nF) |
| 12 | RW3_PWM | 27 | Sun X (ADC1) |
| 13 | `ACTUATOR_ENABLE` | 28 | Sun Y (ADC2) |

- Remove `GPS_PPS` (unused), `ADC_TEMP_PIN` (unused), `RAD_IRQ`, `RAD_SIGNAL_PIN`,
  `MAG_DRDY`, `WATCHDOG_PIN` and camera pins from the active map.
- **Implemented (2026-12-28):** active map in `config/pico_pins.h`; historical
  values for descoped drivers only in `config/pico_pins_legacy.h`; actuator
  output layer in `src/actuators/actuator_output.c` + `pin_hal.c`; mode gating
  and output commands in `attitude_control_task.c`; `spi_payload_init()` only
  initialises the W25Q64 flash CS; the legacy payload task is not started.
- `ACTUATOR_ENABLE` (GPIO13): active high, external pull-down; controls actuator
  5 V load switch and/or driver enables (`STBY`, `nSLEEP`).
- TB6612 (RW): `AIN1` = PWM (GPIO10/11/12), `AIN2` = DIR (GPIO6/20/21),
  `PWMA/B/C`/`STBY` tied to `ACTUATOR_ENABLE`; no extra inverter, reverse uses
  inverted duty `1-d` with brake on high phase (validate in bench).
- DRV8833 (MTQ): `IN1` = PWM (GPIO22/15/17), `IN2` = DIR (GPIO2/3/14),
  `nSLEEP` tied to `ACTUATOR_ENABLE`.

### 4.3 SAFE MODE electrical policy (approved)

- Entry: existing CRITICAL/POST/EPS/deploy timeout/command triggers.
- Immediate: `ACTUATOR_ENABLE=0`, PWM=0, all DIR=0; payload/camera inactive
  (out of baseline); mode=SAFE in DLA; update `mode_entry_tick`; log
  `LOG_EVT_SAFE_ENTRY`/`LOG_EVT_MODE_CHANGE` (logger initialised at startup).
- Active in SAFE: OBC, telemetry/UART1, GPS, I2C housekeeping sensors, W25Q64,
  internal watchdog feed, command processing.
- Exit: only ground command `MODE=DETUMBLE`/`DEPLOY` with no active CRITICAL
  fault; EPS faults auto-clear on `ENERGY_NOMINAL`; WDT/POST critical faults
  require clean `REBOOT` (or future explicit clear feature); minimum 5 s dwell;
  no automatic exit. DETUMBLE uses MTQ only; RW enabled in NOMINAL; payload off.
- Limiters/internal watchdog: keep active; external TPS3431 not installed.
- **Implementation status (2026-12-28):** `safety_outputs_apply()` runs on
  every SAFE entry (`fmm_force_safe()` and `fmm_request_transition(FM_SAFE)`)
  and drives `ACTUATOR_ENABLE=0`, PWM=0 and all DIR=0 (ISR-safe). Mode gating
  enables the MTQ group only in DETUMBLE and the RW group only in
  NOMINAL/DIAGNOSTIC (DIAGNOSTIC assumption: PID path commands RW). SAFE-entry
  logging is implemented (logger initialised at startup). The 5 s minimum SAFE
  dwell is enforced in `fmm_request_transition()` (`FMM_SAFE_MIN_DWELL_MS`,
  `FMM_ERR_SAFE_DWELL`) and restarts on every SAFE entry; ground `MODE=`/`DEPLOY`
  report the dwell refusal. No automatic SAFE exit path exists.

---

## 5. Implemented vs Pending (code-level)

| Area | State |
|---|---|
| Data Layer, FMM, Fault Manager, EPS monitor, EKF 7-state, LQR/PID | Implemented, host-tested |
| Sensor drivers (I2C/SPI) | Implemented; host stubs; some hardware observed |
| GW GPS/UART0 | Implemented; valid fix observed |
| Telemetry (binary Pico / CSP host) | Implemented; 1 Hz observed |
| Commands (UART1 text + CSP port 20) | Implemented; SL1 authenticated commands when provisioned; legacy text path only while unprovisioned |
| W25Q64 storage | Code exists; hardware write/read not yet verified |
| Bootloader dual-slot/golden/OTA | Code + host tests incl. S3 signed-image verification, anti-rollback and boot status flags (`docs/security/SIGNED_OTA_V1.md`); Pico cross-build OK (`.bin=45204` B); HIL signed OTA scenario pending bench run |
| POST | Code; 8/10 observed |
| Actuators (RW/MTQ PWM/DIR) | Option A pin map + `actuator_output` layer wired from `attitude_control_task` (mode gating, SAFE outputs); bench/HW-017 validation pending |
| Battery ADC0 read | Implemented in `eps_hal.c` (factor 2.08, 2.5–4.35 V window, INA219 fallback, `adc_init()` on first tick); host-tested conversion/selection helpers; calibrated 2026-12-29 at rest against DMM cell 3.96 V / divider feed 3.95 V / raw 2360 |
| Event logger | Single implementation (`services/log/logger.c`), initialised in `vStartupTask`; SAFE_ENTRY/MODE_CHANGE/POST/SYSTEM_BOOT events recorded; Class-A events flushed to internal-flash log region (top 16 KB, 4 round-robin sectors) and recovered on boot; host-tested, on-target flash validation pending |
| Payload/camera/radiation/RM3100 | Descoped from current baseline; legacy code remains but payload task is not started on target |
| SD/FatFs storage | Placeholder/in conflict with W25Q64 CS; not usable |
| External watchdog TPS3431 | Not installed; descoped |

**Known critical risks:** see audit §8 (R-01 actuator outputs implemented but bench-unvalidated, R-02 SRAM
usage ~429 KB BSS + 128 KB heap, R-03 logger initialised, Class-A flash persistence implemented (target validation pending), R-04 CSP/KISS RX + SL1 implemented (HW validation pending), R-05 SD/FatFs conflict, R-06 stale documents, R-07 dirty submodules,
R-10 command validation/auth, R-11 pin conflicts, R-12 stale main/no tags).

---

## 6. Build and Test (current baseline)

```bash
# Host (Linux/macOS)
cmake -S . -B build_host -DPICO_ENABLED=OFF -DCMAKE_BUILD_TYPE=Debug
cmake --build build_host -j
ctest --test-dir build_host --output-on-failure
# Expected: 82/82 tests passed

# Pico firmware (requires ARM toolchain + PICO_SDK_PATH)
cmake -S . -B build_pico -G Ninja -DPICO_ENABLED=ON \
      -DPICO_SDK_PATH=/path/to/pico-sdk
cmake --build build_pico --target cubesat_obc_pico
```

- Host tests use host stubs for hardware; they do not validate real sensors,
  actuators or storage.
- Pico build was verified with ARM GNU 15.2.1 and Pico SDK 2.2.0 in the audit,
  but no HIL run is bundled.

---

## 7. Documentation Status

- **Authoritative for current status:** this file (`docs/project/BASELINE_STATUS.md`).
- `README.md` was updated to the same baseline.
- `docs/README.md` is kept as the ECSS index, with a warning that the old ECSS
  set predates this baseline.
- Known duplicated/contradictory documents:
  - `docs/ecss/test_plans/STP-OBC-001.md` vs `docs/ecss/verification/STP-OBC-001.md`
  - `docs/ecss/design/FMEA-OBC-001.md` vs `docs/ecss/safety/FMEA-OBC-001.md`
  - `docs/README.md` previously marked FMEA-OBC-002/OPS/FRR as missing/not
    applicable although files exist.
- `docs/release/RELEASE_NOTES.md` and `CHANGELOG.md` are aligned with tag
  `v0.36.0` (2026-12-27); earlier `v0.x` entries remain historical and
  untagged.
- Full ECSS rewrite is pending; do not treat old ECSS docs as as-built truth
  until updated.

---

## 8. Hardware Verification Plan

The hardware verification plan covers HW-001..HW-018 and requires reproducible
evidence per test (configuration, instruments, conditions, results, logs and
conclusion). Current summary: HW-003/HW-005 pending direct sunlight; HW-006
voltage validated, current pending ammeter; HW-007 hardware divider validated,
ADC firmware implemented and calibrated (factor 2.08; DMM cell 3.96 V at rest
on 2026-12-29); HW-009 partial GPS fix (NEO-7M stream stops after boot);
HW-015/HW-016 pending firmware/bench; HW-017 policy approved, firmware actuator outputs implemented
(2026-12-28, bench validation pending); HW-018 pending instrumentation.

---

## 9. Immediate Next Steps

1. ~~Implement Option A pin map, actuator PWM/DIR wiring (`pwm_hal`, TB6612/DRV8833),
   `ACTUATOR_ENABLE` and `safety_outputs_apply()` for SAFE MODE.~~
   **Implemented 2026-12-28** (`config/pico_pins.h`,
   `src/actuators/actuator_output.c`, `pin_hal.c`, mode gating in
   `attitude_control_task.c`, SAFE wiring in FMM); bench validation (HW-017)
   pending. Follow-ups: 5 s SAFE dwell / exit gating.
2. ADC0 battery read is implemented (`eps_hal.c`: `V_batt = V_ADC × 2.08` when
   inside the 2.5–4.35 V 1S window, else INA219 fallback; `adc_init()` on the
   first EPS tick) and calibrated 2026-12-29 at rest; calibrate the factor
   against a DMM reading at the cell with the battery at rest (charger off)
   and check the divider feed (R1 top), not the ~1 MΩ-loaded divider node.
3. ~~Initialise one logger implementation and resolve duplicate logger code.~~
   **Implemented 2026-12-28**: canonical
   `services/log/logger.c` initialised in `vStartupTask`, duplicate
   `core/event_logger.c` removed, task-context `LOG_EVT_SAFE_ENTRY` emitted on
   SAFE entry; Class-A events persist to internal flash via `flash_backend`
   and replay on boot (SYS-F-304, host-tested; target validation pending).
   `LOG [n]` text dump implemented 2026-12-28 (newest-first recent records).
4. ~~Decide/fix UART1 comms scope~~ **CSP/KISS RX enabled 2026-12-29** (single RX task demuxes KISS vs text); SD/FatFs vs W25Q64 conflict remains.
5. Run hardware verification HWs with evidence; update SRS/SDD/ICD/RTM/STR as-built.
6. Clean repository reproducibility (capture pico-sdk `irq.h` patch/submodule state,
   update tags/version, update CI to cross-build Pico, fix `main`/publication baseline).
