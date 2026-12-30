# Boot, Watchdog & Reset Reference (RP2350 / Pico 2W)

**Last Updated**: 2026-12-28 (hardware-verified on Pico 2W, RP2350 silicon A2)
**Status**: Current as-built behaviour for firmware `dev` + `fix/bootloader-watchdog-reboot`

This document records the complete power-on and warm-reset chain, the watchdog
configuration, the data written to flash/SRAM during boot, and the rules that
caused the "`REBOOT` hangs the board" bug, so future features do not break
reset or boot behaviour.

Related docs: [FLASHING_GUIDE.md](FLASHING_GUIDE.md), [MEMORY_MAP.md](MEMORY_MAP.md),
[`docs/project/BASELINE_STATUS.md`](../project/BASELINE_STATUS.md).

---

## 1. Quick reference

| Item | Value | Source |
|---|---|---|
| Chip | RP2350A (Pico 2W), silicon **A2** bootrom | — |
| Bootloader image | `0x10000000` (64 KB, `.vectors` at base) | [`bootloader/`](../../bootloader), [`linker/memmap_bootloader.ld`](../../linker/memmap_bootloader.ld) |
| Firmware image (Slot A) | `0x10010000` (1 MB, `.vectors` at base) | [`linker/memmap_golden.ld`](../../linker/memmap_golden.ld) |
| `boot_meta_t` sector | `0x10221000` (4 KB) | [`include/boot_meta.h`](../../include/boot_meta.h) |
| Slot metadata (FMM sector) | `0x10310000` +64 (Slot A) / +128 (Slot B) | [`include/internal_flash_layout.h`](../../include/internal_flash_layout.h) |
| Boot log ring | `0x10311000` (4 KB, 128 × 32 B) | [`include/boot_log.h`](../../include/boot_log.h) |
| App flash log (Class-A events) | `0x103FC000`–`0x103FFFFF` (4 × 4 KB sectors) | [`src/core/flash_backend.c`](../../src/core/flash_backend.c) |
| `boot_status_t` (SRAM) | `0x2007FF00` (magic `0xB007B007`) | [`include/boot_info.h`](../../include/boot_info.h) |
| Bootloader watchdog (pre-jump) | `watchdog_enable(30000, true)` → clamped to **16.78 s** | [`bootloader/bootloader.c`](../../bootloader/bootloader.c) |
| App watchdog timeout | **15 000 ms** | [`src/obc_main.c`](../../src/obc_main.c) `watchdog_hal_init(15000)` |
| Watchdog tick | **1 MHz** (`watchdog_start_tick(12)`, clk_ref 12 MHz / 12) | [`src/services/watchdog/watchdog_hal_pico.c`](../../src/services/watchdog/watchdog_hal_pico.c) |
| Health-monitor feed cadence | immediately at task start, then every **5 s** | [`src/tasks/health_monitor_task.c`](../../src/tasks/health_monitor_task.c) |
| `REBOOT` mechanism | `watchdog_hal_reset()`: `cpsid i` + `watchdog_reboot(0, 0, 10)` (10 ms timer) | [`src/services/watchdog/watchdog_hal_pico.c`](../../src/services/watchdog/watchdog_hal_pico.c) |
| `REBOOT` measured latency | USB drops ≈ 0.4–0.5 s after command, returns ≈ 1.1–1.2 s | hardware 2026-12-28 |

---

## 2. Boot chain overview

```
Power-on / RUN reset (POR)                     Warm reset (watchdog timer from REBOOT,
        │                                                  or real watchdog timeout)
        ▼                                                  ▼
RP2350 bootrom (ROM @ 0x00000000)              RP2350 bootrom
  • reads flash image @ 0x10000000               • `watchdog_hw->reason != 0` → keeps BOOTRAM `always` state
  • loads SP/PC from the image's vector table    • re-configures QMI flash read mode (03h serial)
  • jumps to `_bootloader_reset`                 • same flash boot path
        │                                                  │
        ▼                                                  ▼
Bootloader @ 0x10000000
  asm `_bootloader_reset` → `bootloader_main()`
  1. capture `watchdog_hw->scratch[4]`, `watchdog_disable()`
  2. `runtime_init_clocks()` (clocks/tick = valid 1 MHz tick, time_us_32 works)
  3. `stdio_init_all()` (UART0, GPIO0/1 — GPS RX line; harmless 115200 text)
  4. read `boot_meta_t` @ 0x10221000; handle `fsw_confirmed`
  5. reset cause from `watchdog_hw->reason`
  6. slot selection: Slot A CRC → Slot B CRC → fresh vector table
     (trust-on-first-boot) → golden restore → halt
  7. write `boot_status_t` @ 0x2007FF00 + boot log entry @ 0x10311000 + boot_meta
  8. `arm_boot_watchdog()` (16.78 s) + restore `scratch[4]`
  9. `cleanup_before_jump()`: IRQs off, SysTick/NVIC off, **PSM.FRCE_OFF = 0**
 10. `jump_to_image(SLOT_A_BASE)`: `SCB->VTOR = 0x10010000`, SP/PC from app vector table
        │
        ▼
Application @ 0x10010000
  SDK crt0 reset handler → `runtime_init()` → `main()` (see §4)
```

---

## 3. Stage 1 — RP2350 bootrom (details that matter)

- **Image layout**: our images have no PICOBIN `ENTRY_POINT` item. The ROM
  defaults the vector-table address to the image base and loads `SP`/`PC` from
  the first two words at `0x10000000` (bootloader) or `0x10010000` (app).
- **`.boot2`**: the linker places `.boot2` after `.text` and the bootrom does
  **not** call it; `PICO_EMBED_XIP_SETUP` is 0, so the SDK crt0 does not run it
  either. Flash stays in the ROM's `03h` serial XIP mode (no quad/continuous
  mode set at runtime). `w25q64.c` is a different chip (external W25Q64 on
  SPI0), not the XIP flash.
- **Warm reset state**:
  - `watchdog_hw->reason` persists across soft resets (bits accumulate:
    bit0 TIMER `0x1`, bit1 FORCE `0x2`; only POR/clear resets it).
  - The ROM skips its BOOTRAM re-init and re-runs the flash scan. QMI is not
    reset by a warm reset; the ROM re-initialises the flash interface itself.
  - **RP2350-E19** (A2 bootrom): the ROM asserts `PSM.FRCE_OFF == 0` every boot
    (see §7). `PSM.FRCE_OFF` is only cleared by POR, never by a watchdog reset.
- **BOOTSEL mode**: hold BOOTSEL while plugging USB. On RP2350 the mass-storage
  volume is **`RP2350`** (`/Volumes/RP2350` on macOS), not `RPI-RP2`.
  `picotool info` / `picotool reboot` / `picotool save -r` work in this mode.

---

## 4. Stage 2 — Bootloader (`bootloader/bootloader.c`, `bootloader/bootloader_asm.S`)

### 4.1 Assembly reset handler (`_bootloader_reset`)

- Sets SP to `_boot_stack_end` (top of SCRATCH_Y `0x20081800`, per vector table).
- Releases a RESETS bitmask (`0x40|0x200|0x10000|0x1000|0x4000` = IO_BANK0,
  PADS_BANK0, PLL_SYS, plus PWM/PIO1 which are RP2040 legacy positions) and
  waits for `RESET_DONE`. This is legacy from RP2040; it works because the ROM
  already leaves peripherals out of reset, and `runtime_init_clocks()` /
  `uart_init()` reset/unreset what they need themselves. **Do not remove
  `runtime_init_clocks()`**: without it `clock_get_hz()` returns 0, so
  `uart_init()`/stdio are silent and `time_us_32()` has no tick.
- Copies `.data` (contains flash_range_* SRAM functions), clears `.bss`,
  calls `bootloader_main()`.

### 4.2 `bootloader_main()` order

1. `g_scratch4_at_entry = watchdog_hw->scratch[4]; watchdog_disable();`
   — stops a watchdog left armed across a reset and remembers the incoming
   `scratch[4]` value (see §6.3).
2. `runtime_init_clocks();` — SDK clock init (PLL/clock tree + 1 MHz tick
   generators + `configured_freq[]`). Needed for `time_us_32()` and UART.
3. `stdio_init_all();` and `printf("[BTLDR] ...")`.
4. `g_boot_start_us = time_us_32();`
5. Reset cause `reset_cause` from `watchdog_hw->reason`:
   `raw & 0x1` → `2` (WDT timeout), `raw & 0x2` → `3` (SW forced),
   otherwise `1` (POR / RESET pin).
6. `boot_meta_read()` — 24-byte `boot_meta_t` at `0x10221000`, magic `"BOOT"`
   (`0x424F4F54`), CRC32 over bytes 0..19 stored at offset 20. If valid and
   `fsw_confirmed == 1`, the flag is cleared, slot failure counters zeroed and
   metadata rewritten.
7. Slot decision (first hit wins):
   - **Slot A CRC**: `slot_metadata_t` at `0x10310040` (must have
     `slot_status == 1`, `image_size` ≤ 512 KB) + CRC32 over `image_size`
     bytes at `0x10010000`.
   - **Slot B CRC**: metadata at `0x10310080`, image at `0x10110000`.
   - **Fresh binary** (trust-on-first-boot): `valid_image(SLOT_A_BASE)` /
     `valid_image(SLOT_B_BASE)` — first word `SP` in `0x2000xxxx`, second word
     `PC` inside flash between `SLOT_A_BASE` and FMM end (Thumb bit not
     checked).
   - **Golden restore**: copy 512 KB from W25Q64 offset `0x00100000` into
     Slot A, create slot metadata, validate.
   - Otherwise halt (`wfi` loop).
   - **Current behaviour note**: `create_slot_metadata()` is only called from
     the golden-restore path, so on a freshly flashed board the slot metadata
     is `0xFF` and both CRC checks fail; boot takes the **fresh binary** path
     (`A FAIL`, `B FAIL`, `FRESH A`). `boot_meta_t.slot_b_failures` can show
     `1` after such a boot.
8. Before jumping: write `boot_status_t` to `0x2007FF00`, append a
   `boot_log_entry_t` (32 B) at `0x10311000`, rewrite `boot_meta_t`.
9. `arm_boot_watchdog()`: `watchdog_enable(30000, true)` — request is clamped
   to `WATCHDOG_LOAD_BITS` (`0x00FFFFFF` ticks = 16.78 s at 1 MHz) — then
   `watchdog_hw->scratch[4] = g_scratch4_at_entry;` restores the pre-existing
   value (see §6.3).
10. `cleanup_before_jump()`: `cpsid i`; SysTick off; NVIC disable/clear all;
    **`PSM.FRCE_OFF = 0`** (mandatory, see §7 — never force core 1 off);
    clear PendSV/SysTick pending; `dsb`/`isb`.
11. `jump_to_image(slot_base)`: `cpsid i`, SysTick off, `SCB->VTOR = slot_base`,
    load SP/PC from the application vector table, branch to its reset handler.
    Core 1 is never touched: it stays in the bootrom holding pen (effective
    single-core).

### 4.3 Persisted boot records

`boot_meta_t` (`0x10221000`, 24 B, packed):

| Offset | Field |
|---|---|
| 0 | `uint32 magic` = `0x424F4F54` ("BOOT") |
| 4 | `uint8 current_slot` (0=A, 1=B) |
| 5 | `uint8 slot_a_failures` |
| 6 | `uint8 slot_b_failures` |
| 7 | `uint8 boot_reason` (POST_BOOT_*) |
| 8 | `uint32 timestamp` |
| 12 | `uint32 last_jump_addr` |
| 16 | `uint8 last_crc_result` (0=NONE, 1=PASS, 2=FAIL, 3=NO_META) |
| 17 | `uint8 fsw_confirmed` (set by the app after startup) |
| 18 | `uint8 reset_cause` (1=POR, 2=WDT timeout, 3=SW forced) |
| 19 | `uint8 pad` |
| 20 | `uint32 crc32` (over bytes 0..19) |

`boot_log_entry_t` (ring at `0x10311000`, 128 × 32 B, erased when full;
CRC32 over bytes 0..27):

| Offset | Field |
|---|---|
| 0 | `uint32 sequence` |
| 4 | `uint32 boot_count` (currently always 0) |
| 8 | `uint32 reset_cause` (1=POR, 2=WDT timeout, 3=SW forced) |
| 12 | `uint8 image_used` (0=Slot A, 1=Slot B, 2=Golden) |
| 13 | `uint8 crc_ok` |
| 14 | `uint8 fallback_used` |
| 15 | `uint8 pad` |
| 16 | `uint32 bl_duration_ms` (from bootloader entry to log write) |
| 20 | `uint32 last_crc_computed` (0) |
| 24 | `uint32 last_crc_expected` (0) |
| 28 | `uint32 crc_entry` |

`boot_status_t` (SRAM `0x2007FF00`, 24 B): `magic` (`0xB007B007`),
`boot_count`, `current_slot` (0=unknown, 1=A, 2=B), `boot_reason`,
`golden_valid`, `flags` (bit0 CRC_OK), `last_crc_computed`,
`last_crc_expected`, `reset_cause`, `slot_a_failures`, `slot_b_failures`,
`pad`. The app reads it through `boot_info` and clears it.

`slot_metadata_t` (24 B at `0x10310040` / `0x10310080`): `crc32`,
`image_size`, `version`, `slot_status` (1=valid), `failure_count`,
`reserved[10]`.

---

## 5. Stage 3 — Application startup (`src/obc_main.c`)

1. SDK crt0 runs `runtime_init()` (early resets, clocks, 1 MHz ticks, post
   clock resets), then `main()`.
2. `main()`:
   - `stdio_init_all()` (USB CDC stdout, unbuffered).
   - waits up to **3 s** for `stdio_usb_connected()` (true only while a host
     has the CDC port open; with no terminal attached every boot waits the
     full 3 s);
   - if `watchdog_hw->scratch[0] == 0xDEAD0001`, reads task name from
     `scratch[1..3]`, clears `scratch[0]` and prints a stack-overflow warning;
   - prints `[BOOT] CubeSat OBC firmware started` + build timestamp;
   - creates `Startup` task at `configMAX_PRIORITIES - 1` (`configMAX_PRIORITIES = 5`);
   - `watchdog_hal_init(15000)` (arms the 15 s watchdog, see §6);
   - `vTaskStartScheduler()`.
3. `vStartupTask` runs at top priority and initialises subsystems in this
   order:
   `logger_init()` (replays Class-A sectors from flash log at `0x103FC000`,
   records `SYSTEM_BOOT`) → `mpu_init()` → `cyw43_arch_init()` →
   `system_state_init()` → `comm_init()` (UART1 9600 GPIO8/9, CSP KISS, router
   task prio `+3`) → `fault_manager_init()` → `eps_monitor_init()` →
   `actuator_output_init()` → `i2c_bus_init()` (I2C0 GPIO4/5, 400 kHz) →
   sensors (MPU6050, HMC5883L/QMC5883L, SHT31 @10 Hz, BH1750, DS3231,
   INA219 ×2, sun sensors) → `gps_init()` (UART0 GPIO0/1, 9600) →
   `w25q64_init()` (SPI0 GPIO16/18/19, CS GPIO7; 1 MHz ID probe then **10 MHz**)
   → `post_run()` → `wcet_profiler_init()` → create tasks (below) →
   `boot_meta_set_fsw_confirmed()` (writes `fsw_confirmed=1` to `boot_meta`,
   skipped if already 1) → lowers itself to priority `+1` and loops printing
   `[ALIVE]` every 5 s.
4. Task priorities (`tskIDLE_PRIORITY` = 0, priorities are only 0..4):

| Task | Priority | Stack |
|---|---|---|
| `Startup` (becomes alive/heartbeat loop) | 4 during startup → 1 | 8 KB |
| `SensorRead` | 4 | 8 KB |
| `AttitudeCtrl` | 3 | 8 KB |
| `CSPRouter` | 3 | 4 KB |
| `Telemetry` | 2 | 8 KB |
| `Command` | 2 | 8 KB |
| `HealthMon` | 2 | 8 KB |
| `GpsTask` | 2 | 8 KB |
| `DeployMon` | 2 | 8 KB |
| `LEDBlink` | 2 (drives CYW43 WL LED) | 8 KB |
| `Heartbeat` | 1 | 8 KB |

`configUSE_TIME_SLICING = 1`, so equal-priority tasks (e.g. `HealthMon` at +2
with `Telemetry`/`Command`) round-robin every tick.

---

## 6. Watchdog configuration

### 6.1 Tick generator (critical)

On RP2350 the watchdog tick lives in a separate `TICKS` block (`TICK_WATCHDOG`).
The SDK helper `watchdog_start_tick(cycles)` sets
`TICKS_WATCHDOG_CYCLES = cycles` (clk_ref cycles per tick; clk_ref = 12 MHz
from XOSC) and enables it.

- **`watchdog_start_tick(12)` → 1 MHz watchdog tick** (what we use).
- **`watchdog_start_tick(0)` produces no ticks** — the watchdog counter never
  decrements, the watchdog is silently **inert** and timeout-based resets never
  fire. This was the state before 2026-12-28.

If a code path needs the watchdog active (it always should), keep
`watchdog_start_tick(12)` in `watchdog_hal_init()`.

### 6.2 Timeouts and feeding

- `watchdog_hal_init(timeout_ms)` (called from `main()`): captures
  `scratch[4]`, starts the 1 MHz tick, calls
  `watchdog_enable(timeout_ms, /*pause_on_debug*/ false)` (single-core RP2350;
  `pause_on_debug=true` would pause the watchdog because core 1 is halted in
  the bootrom).
- Load register is 24-bit µs at 1 MHz: max **16 777 215 µs ≈ 16.78 s**;
  larger requests (e.g. the bootloader's 30 000 ms) are clamped to that.
- App timeout is **15 000 ms**. `HealthMon` feeds:
  - once immediately when the task starts (`watchdog_hal_feed()` before the
    loop), and
  - every 5 s in `vHealthMonitorTask_Step()` (also on CRITICAL notifications).
  So up to 3 feeds fit in one timeout; a stall of >15 s resets the board.
- The bootloader arms a 16.78 s watchdog just before jumping; the app's
  `watchdog_hal_init(15000)` re-arms it, so startup has ≥15 s of budget.

### 6.3 `scratch[4]` and WDT-vs-REBOOT discrimination

- `watchdog_enable()` stamps `watchdog_hw->scratch[4] = 0x6AB73121`
  (`WATCHDOG_NON_REBOOT_MAGIC`) so a real timeout can be distinguished from a
  deliberate reboot.
- `watchdog_reboot(0, 0, delay)` sets `scratch[4] = 0` ("regular flash boot").
- Because the **bootloader itself calls `watchdog_enable()`** before jumping,
  it captures the incoming value at entry (`g_scratch4_at_entry`) and restores
  it after arming the pre-jump watchdog (`arm_boot_watchdog()`). Without this,
  every reboot would look like a real WDT timeout.
- `watchdog_hal_init()` captures `s_scratch4_at_boot` *before* calling
  `watchdog_enable()`. `watchdog_hal_triggered()` returns true only when
  `watchdog_hw->reason != 0 && s_scratch4_at_boot == 0x6AB73121` (one-shot).
  A genuine watchdog timeout raises `FAULT_WDT_KICK_MISSED` (CRITICAL → SAFE);
  a deliberate `REBOOT` (scratch[4] = 0) does **not**.

### 6.4 `REBOOT` implementation

Both the UART1 text command `REBOOT` (`cmd_reboot` in
`src/tasks/command_task.c`) and CSP `CMD_REBOOT` call `watchdog_hal_reset()`:

```c
void watchdog_hal_reset(void)
{
  __asm volatile("cpsid i" ::: "memory");   /* no task/ISR can feed the WDT */
  watchdog_reboot(0u, 0u, 10u);             /* 10 ms timer-mode reset */
  for (;;) { __asm volatile("nop"); }
}
```

Why not other mechanisms (all tested on hardware 2026-12-28):

- `watchdog_reboot(0, 0, 0)` sets only the `WATCHDOG_CTRL.TRIGGER` bit and
  **did not reset the RP2350** in our tests; the board only reset later when
  the watchdog timeout fired (which could take up to 15 s and depended on the
  last feed).
- `rom_reboot(type, delay_ms=0, ...)` fails to reboot too (RP2350-E30; use
  delay ≥ 1). The bootrom itself uses timer mode, not TRIGGER.
- Interrupts are masked during the 10 ms window so a HealthMon tick cannot
  reload the watchdog and postpone the reset.

Verified sequence: command reply `[CMD] REBOOT OK` → `vTaskDelay(100 ms)` →
reset at ≈0.4–0.5 s → bootrom → bootloader → app → USB CDC re-enumerates at
≈1.1–1.2 s → `ECHO OK`, `FAULTS: OK`, telemetry resumes at 1 Hz.

---

## 7. RP2350-E19 (silicon A2) — the warm-reset hang rule

**Erratum**: "RP2350 reboot hangs if certain bits are set in `FRCE_OFF` when
rebooting. Affects RP2350 A2. The bootrom asserts all bits other than
`FRCE_OFF.PROC1` are clear. Fixed by A3 bootrom."

The A2 bootrom actually executes (per `pico-bootrom-rp2350` tag `A2`,
`varm_boot_path.c`):

```c
crit_secure1 = otp_critical & SECURE_BOOT_ENABLE;
...
hw_set_bits(&psm_hw->frce_off, crit_secure1 << 24);  /* PROC1 when secure boot */
...
hx_assert_equal2i(psm_hw->frce_off, crit_secure1);    /* expects 0 when non-secure! */
```

- `PSM.FRCE_OFF` is **not reset by a watchdog/warm reset** — only by POR.
- Before the fix, the bootloader's `cleanup_before_jump()` forced core 1 off
  with `hw_set_bits(&psm_hw->frce_off, PSM_FRCE_OFF_PROC1_BITS)`. Any later
  warm reset (from the app) left `FRCE_OFF = 0x01000000` in the register →
  bootrom hardening assert failed → `rcp_panic` → **board dead**: no USB, no
  telemetry, no bootloader, no BOOTSEL. Only a power cycle (POR) or
  power-cycling into BOOTSEL worked (which is why re-flashing always worked).
- **Fix (current code)**: `cleanup_before_jump()` writes
  `PSM.FRCE_OFF = 0` before jumping and never forces core 1 off. Core 1 stays
  in the bootrom holding pen (single-core firmware; no `multicore_launch_core1`).

**Rule for future code**: never leave any `PSM.FRCE_OFF` bit set when jumping to
another image or before any reset (watchdog, `watchdog_reboot`, `rom_reboot`).
If a feature needs a block powered/forced off temporarily, clear `FRCE_OFF`
before leaving or resetting. Do not force core 1 off (or use
`multicore_reset_core1()` without clearing before a reboot).

Other reset-cause caveats:

- `watchdog_hw->reason` bits are sticky/accumulating across warm resets
  (TIMER `0x1`, FORCE `0x2`); a warm reset from `REBOOT` sets TIMER and the
  bit accumulates with whatever was there. `reset_cause = 1` means
  `reason == 0` (POR/RESET pin/debugger cleared).
- `watchdog_hw->scratch[0]` is used for stack-overflow detection
  (`0xDEAD0001` + task name in `scratch[1..3]`).

---

## 8. Telemetry storage boot scan & HealthMon starvation

`telemetry_storage_init()` (telemetry task, priority +2) scans the external
W25Q64 telemetry region (`0x000000`–`0x0FFFFF`, 1 MB, 76-byte
`telemetry_record_t`, up to 13 798 records) to find the next write address. On
2026-12-28 the log was full (**13 798 records**), so the scan read ~1 MB at
every boot:

- `w25q64_read()` now transfers the data phase in 64-byte zero-tx chunks via
  `spi_write_read_blocking()` and `w25q64_init()` raises SPI0 to
  **`SPI0_BAUD_RATE_FAST` = 10 MHz** after the JEDEC ID probe (1 MHz init).
- `telemetry_storage_init()` calls `taskYIELD()` every 32 records.
- `HealthMon` runs at priority **+2** (same as telemetry/command, so
  time-sliced and never starved by them).

**Rule for future features**: any task at priority ≥ +2 that busy-loops for
seconds without blocking/yielding can starve `HealthMon` (priority +2
time-slices with peers, but +3/+4 tasks preempt everything below them). While
`HealthMon` is not scheduled, nothing feeds the watchdog → hardware reset
after 15 s. Long loops in high-priority tasks must `vTaskDelay(1)` or
`taskYIELD()` periodically, and boot-time scans must stay bounded in time.

---

## 9. Diagnostics & recovery runbook

### Interfaces

| Interface | Device | Notes |
|---|---|---|
| USB CDC stdout | `/dev/cu.usbmodem*` @ **115200** | Output only (stdio USB). Firmware prints only while a host has the port open (`stdio_usb_connected()`). No commands are accepted here. |
| HC-12 / UART1 | GPIO8 (TX) / GPIO9 (RX) @ **9600 8N1** | Text commands (`ECHO`, `STATUS`, `FAULTS`, `LOG [n]`, `MODE=<n>`, `REBOOT`, …) + binary telemetry. Ground station Arduino is `/dev/cu.usbserial-1120` @ 9600; opening it resets the Arduino (~2.5–3.5 s wait). |
| UART0 | GPIO0/1 @ 9600 (GPS) | Bootloader `stdio_init_all()` emits `[BTLDR]…` at its default 115200 baud onto GPIO0 (GPS RX line) — harmless, not a debug console. |
| BOOTSEL USB MSC | `/Volumes/RP2350` (macOS) | Flashing and metadata dumps. Unmount before `picotool save`. |

### Flashing notes

- Combined UF2 is combined with `scripts/combine_uf2.py` and keeps the
  `elf2uf2` family-id metadata block at `0x10FFFF00`. `picotool load` on the
  combined UF2 fails (`File size 0x100 starting at 0xffff00 is too big to fit
  in flash size 0x400000`). Use BOOTSEL mass-storage copy:
  `cp artifacts/cubesat_obc_combined.uf2 /Volumes/RP2350/`.
- `picotool load -x` works for the single `cubesat_obc_bootloader.uf2` /
  firmware UF2 if needed.
- Flashing from BOOTSEL always reboots from a POR-cleared state, so it works
  even after a warm-reset hang.

### Dumping boot metadata after a failure (in BOOTSEL mode)

```bash
diskutil unmount /Volumes/RP2350
picotool save -r 0x10221000 0x10222000 boot_meta.bin        # boot_meta_t
picotool save -r 0x10310000 0x10312000 fmm_bootlog.bin      # slot meta (+0x40/+0x80), boot log at +0x1000
```

Parse `boot_meta_t` per §4.3. Boot log entries:
`struct.unpack('<III4BIIII', entry)` with
(sequence, boot_count, reset_cause, image_used, crc_ok, fallback_used, pad,
bl_duration_ms, last_crc_computed, last_crc_expected, crc_entry); validate
`crc_entry == zlib.crc32(entry[:28]) & 0xffffffff`. Entries are filled from
index 0; erased slots read `0xFF`.

### Symptom → cause table

| Symptom | Likely cause | Where to look |
|---|---|---|
| After `REBOOT`: board completely dead (no USB, no telemetry, no BOOTSEL volume) until power cycle; BOOTSEL re-flash works | Any `PSM.FRCE_OFF` bit left set before reset (RP2350-E19) | `cleanup_before_jump()` in `bootloader/bootloader.c` (must write `FRCE_OFF = 0`, never force core 1 off) |
| Board resets every ~15–16 s, USB drops and re-enumerates | `HealthMon` starved (no watchdog feed) or tick not running | CDC log: presence of `[health_monitor_task] Started` / `Health check` every 5 s; long busy loops in ≥+2 tasks; `watchdog_start_tick(12)` |
| `FAULTS: CRITICAL` / `FAULT_WDT_KICK_MISSED` right after a deliberate `REBOOT` | Bootloader clobbered `scratch[4]` with `watchdog_enable()`'s magic | `arm_boot_watchdog()` restore of `g_scratch4_at_entry`; `watchdog_hal_triggered()` logic |
| `REBOOT` takes ~15 s instead of ~1 s | Reset mechanism didn't fire immediately (e.g. TRIGGER-only or `delay_ms=0`) and watchdog timeout eventually fired | `watchdog_hal_reset()` (10 ms timer + IRQs masked) |
| Boot hangs before any bootloader/app message | Bootrom-level issue (e.g. E19), or watchdog reset during bootloader before UART init | ERRATA §7; check `boot_log` reset_cause entries and `boot_meta.reset_cause` |
| Telemetry line delayed after boot; boot slow | W25Q64 telemetry scan over many records (currently up to ~1 s at 10 MHz) | `telemetry_storage_init()`; `w25q64_init()` fast clock; bare flash erase state |
| `picotool load` fails on combined UF2 | family-id metadata block at `0x10FFFF00` | Copy UF2 to `/Volumes/RP2350` instead |
| LEDs on GPIO20/21 light in NOMINAL, GPIO22 rarely | These are actuator output lines: GPIO20=`RW2_DIR`, GPIO21=`RW3_DIR`, GPIO22=`MTQ_X_PWM` (pin→R→LED→GND). DIR goes high on reverse commands; MTQ only enabled in DETUMBLE | `config/pico_pins.h`, `src/actuators/actuator_output.c` |

### Healthy boot log (CDC, stdout)

```
[BOOT] CubeSat OBC firmware started
[BOOT] Build: ...
[BOOT] starting scheduler...
[STARTUP] Subsystem init begin
  logger_init...            Logger: OK
  MPU enabled: flash=RO, SRAM=RW, peri=priv
  ...
  w25q64: Initialized (M=EF T=40 C=17)      Flash: OK
[STARTUP] POST OK (boot=N reason=POWER_ON)
  creating tasks...
  [OK]    created: HealthMon
[STARTUP] done — heap=...
[telemetry_task] Started
telemetry_storage: Initialized at 0x..., N records stored
[command_task] Started listening on port 20 (CSP) and UART1 (text)
[health_monitor_task] Started
[telemetry] Tx mode=3 ...
[health_monitor_task] Health check          (every 5 s)
[ALIVE] heap=...                            (every 5 s)
```

---

## 10. Checklist for future boot/reboot/watchdog changes

1. **Never leave `PSM.FRCE_OFF` non-zero** across a jump or before any reset
   (E19). Currently enforced by `cleanup_before_jump()`.
2. Keep `runtime_init_clocks()` in `bootloader_main()`; don't call
   `uart_init`/`time_us_32` before it (they rely on `configured_freq[]`).
3. Keep `watchdog_start_tick(12)` before `watchdog_enable()`; `cycles = 0`
   makes the watchdog inert.
4. Keep the `scratch[4]` save/restore in the bootloader (`arm_boot_watchdog()`)
   and the `s_scratch4_at_boot` capture in `watchdog_hal_init()`.
5. Use `watchdog_hal_reset()` for any software reboot (text or CSP); do not
   use `watchdog_reboot(0,0,0)`/`rom_reboot(…, 0, …)`.
6. Watchdog timeout (15 s) must stay comfortably larger than the HealthMon
   feed period (5 s) plus boot-to-first-feed time; if you raise one, raise the
   other.
7. Any long busy loop or scan at priority ≥ +2 must yield (`vTaskDelay(1)` /
   `taskYIELD()`); `HealthMon` runs at +2 and must be able to feed.
8. Don't change `HealthMon` priority below +2 or shorten its feed cadence
   without checking the starvation cases above.
9. Flash writes in the bootloader/application use `flash_range_erase()` +
   `flash_range_program()` while interrupts are disabled; keep flash-write
   windows short (< a few ms) and out of ISRs. (Note: `boot_meta_write()` and
   `boot_meta_set_fsw_confirmed()` program a 256-byte page from a 24-byte
   struct; the trailing bytes are padding in a dedicated sector — harmless,
   but don't copy the pattern into shared sectors.)
10. If you add flash regions, update `include/internal_flash_layout.h` static
    assertions, this table (§1), and `docs/dev/MEMORY_MAP.md`.
11. When testing a reboot change on hardware: verify (a) `REBOOT` returns to
    app in ~1 s (USB drop ~0.5 s, return ~1.2 s), (b) `ECHO OK` / telemetry /
    `FAULTS: OK` after reboot, (c) >35 s stability with a HealthMon `Health
    check` every 5 s and no extra boots, (d) `boot_log`/`boot_meta` dumps show
    expected reset causes, (e) LEDs 20/21/22 are actuator lines, not status
    LEDs.

### File ownership map

| File | Role |
|---|---|
| `bootloader/bootloader_asm.S` | Bootloader reset handler/vector table, `.data`/`.bss` init |
| `bootloader/bootloader.c` | Slot validation, golden restore, boot records, watchdog arm, cleanup, jump |
| `src/services/watchdog/watchdog_hal_pico.c` | Watchdog init/feed/triggered/reset on RP2350 |
| `src/services/watchdog/watchdog_hal.h` / `_host.c` | HAL contract + host stub |
| `src/obc_main.c` | `main()` startup order, `watchdog_hal_init(15000)`, task creation/priorities |
| `src/tasks/health_monitor_task.c` | Watchdog feed (start + 5 s), WDT fault latch |
| `src/tasks/command_task.c` | `REBOOT` text command + CSP `CMD_REBOOT` → `watchdog_hal_reset()` |
| `src/tasks/telemetry_task.c`, `src/drivers/payload/telemetry_storage.c`, `src/drivers/payload/w25q64.c` | External flash telemetry scan at boot, SPI speed |
| `include/boot_meta.h`, `include/boot_info.h`, `include/boot_log.h`, `include/internal_flash_layout.h` | Boot record layouts and flash map |
| `docs/dev/FLASHING_GUIDE.md`, `docs/dev/MEMORY_MAP.md` | Flashing procedure, memory map |
