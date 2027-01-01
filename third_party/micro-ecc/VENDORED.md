# micro-ecc (vendored)

- Upstream: https://github.com/kmackay/micro-ecc
- Version: v1.2 (commit 541b3a780264, 2024-11-14)
- License: BSD-2-Clause (see `LICENSE.txt`)
- Files copied unmodified: `uECC.c`, `uECC.h`, `uECC_vli.h`, `types.h`,
  `platform-specific.inc`, `curve-specific.inc`, `README.md`, `LICENSE.txt`.

Used by `ota_verify` for ECDSA secp256k1 signature verification on the
bootloader, OBC firmware and host tests. The CMake target `micro_ecc`
selects portable C only (`uECC_PLATFORM=0`, `uECC_SUPPORTS_secp256k1=1`,
all other curves disabled).
