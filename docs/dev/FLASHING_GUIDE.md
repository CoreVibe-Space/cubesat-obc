# Flashing Guide — Combined UF2 (Bootloader + Firmware)

> **S3 signed OTA (2026-12-31):** the bootloader now requires a signed image.
> Flash the combined UF2 built from `cubesat_obc_pico.signed.uf2` (see
> [SIGNED_OTA_V1.md](../security/SIGNED_OTA_V1.md)) together with the
> provisioning UF2 that carries the matching OTA key fingerprint
> (`scripts/provision.py image --ota-fingerprint ...`). Unsigned images are
> rejected (fail closed).

## Overview

The **combined UF2** (`cubesat_obc_combined.uf2`) contains both the bootloader
(at `0x10000000`) and the Slot A firmware (at `0x10010000`) in a single flash
operation. This is the recommended deployment artifact.

See [MEMORY_MAP.md](MEMORY_MAP.md) for the full flash layout.

---

## Build the Combined UF2

### Via CI pipeline

```bash
bash scripts/pico_ci.sh pico-build       # cubesat_obc_pico.uf2
bash scripts/pico_ci.sh bootloader-build # bootloader + combined UF2
```

Output goes to `artifacts/`:

```
artifacts/cubesat_obc_combined.uf2   ← Flash this
```

### Manual build

```bash
# 1. Configure (once)
cmake -B build_pico -G Ninja -DCMAKE_BUILD_TYPE=Release \
      -DPICO_ENABLED=ON -DPICO_SDK_PATH=$PICO_SDK_PATH -DPICO_BOARD=pico2_w

# 2. Build firmware + bootloader
cmake --build build_pico --target cubesat_obc_pico -j$(nproc)
cmake --build build_pico --target cubesat_obc_bootloader -j$(nproc)

# 3. Combine into single UF2
python3 scripts/combine_uf2.py \
  build_pico/bootloader/cubesat_obc_bootloader.uf2 \
  build_pico/src/cubesat_obc_pico.uf2 \
  cubesat_obc_combined.uf2
```

---

## Flashing to Pico 2W

### Method A: USB Drag-and-Drop (Easiest)

1. **Hold BOOTSEL button** on Pico 2W
2. **Connect Pico 2W to USB** (while holding BOOTSEL)
   - Pico will appear as **RP2350** mass storage (RP2350 boards; `RPI-RP2` was RP2040)
   - macOS mounts it at `/Volumes/RP2350`, Linux at `/media/$USER/RP2350`
3. **Copy the combined UF2**:
   ```bash
   cp cubesat_obc_combined.uf2 /Volumes/RP2350/     # macOS
   # cp cubesat_obc_combined.uf2 /media/$USER/RP2350/  # Linux
   ```
4. **Pico reboots automatically** ✅
   - Bootloader runs CRC32 validation on Slot A
   - If Slot A is valid → jumps to firmware
   - First boot uses **trust-on-first-boot** (valid ARM vector table → jump)

### Method B: picotool

```bash
# single images only (bootloader or firmware UF2)
picotool load -x build_pico/bootloader/cubesat_obc_bootloader.uf2
picotool load -x build_pico/src/cubesat_obc_pico.uf2
```

> The **combined** UF2 keeps the `elf2uf2` family-id metadata block at
> `0x10FFFF00`, and `picotool load` rejects it
> (`File size 0x100 starting at 0xffff00 is too big to fit in flash size 0x400000`).
> For the combined image use Method A (copy the file to `/Volumes/RP2350`).

### Method C: Flash only the bootloader

```bash
picotool load -x build_pico/bootloader/cubesat_obc_bootloader.uf2
```

> Use this when updating the bootloader independently. The bootloader will
> detect the existing firmware in Slot A via its vector table check.

---

## Verifying the Boot Flow

### Serial console

USB CDC (`/dev/cu.usbmodem*` on macOS, `/dev/ttyACM0` on Linux) at **115200**:
stdout only, prints only while a host has the port open. Commands are accepted
only on **UART1 (HC-12, 9600)** through the ground station.
Once the firmware starts, you should see FreeRTOS startup messages:

```bash
minicom -D /dev/cu.usbmodem111401 -b 115200
# or
screen /dev/cu.usbmodem111401 115200
```

### Boot metadata / boot diagnostics

The bootloader writes `boot_status_t` to SRAM (`0x2007FF00`, magic
`0xB007B007`) and a `boot_log_entry_t` (32 B) ring to flash at `0x10311000`;
`boot_meta_t` lives at `0x10221000`. After a failure (or in BOOTSEL mode) dump
them with `picotool save -r`:

```bash
diskutil unmount /Volumes/RP2350
picotool save -r 0x10221000 0x10222000 boot_meta.bin       # boot_meta_t sector
picotool save -r 0x10310000 0x10312000 fmm_bootlog.bin     # slot meta (+0x40/+0x80) + boot log (+0x1000)
```

Field layouts, reset-cause decoding, the RP2350-E19 warm-reset rule and a
symptom/cause table are documented in
[BOOT_AND_RESET.md](BOOT_AND_RESET.md).

---

## Troubleshooting

### Board does not boot (no serial output)

1. Re-flash the combined UF2 via BOOTSEL mode
2. If it still fails, flash the bootloader alone, then the firmware alone
3. Read POST code from `0x20040000` (see above)

### Bootloader not running

- Ensure you flashed the **combined UF2**, not just the firmware UF2
- The firmware alone at `0x10010000` has no bootloader — the chip would try to
  boot from `0x10000000` (unprogrammed = garbage)
- Check that the combined UF2 covers `0x10000000` – `0x1000FFFF` (bootloader region)

### "No USB serial device" (`/dev/ttyACM*` not appearing)

- Ensure USB stdio is enabled in the firmware build
- Try a different USB cable (some are charge-only)
- Check `dmesg | tail` for USB enumeration messages

---

## Related Documentation

- [BOOT_AND_RESET.md](BOOT_AND_RESET.md) — Boot chain, warm reset / REBOOT, watchdog config, diagnostics
- [BUILD_GUIDE.md](BUILD_GUIDE.md) — Build instructions (CI pipeline, individual targets)
- [MEMORY_MAP.md](MEMORY_MAP.md) — Complete flash and SRAM layout
- [`bootloader/bootloader.c`](../../bootloader/bootloader.c) — Boot flow source
- [`scripts/combine_uf2.py`](../../scripts/combine_uf2.py) — UF2 combiner tool

---

**Last Updated**: 2026-12-28  
**Status**: Ready for flashing ✅
