# Third-Party Notices

This repository incorporates the following third-party components. Their
licence texts are present in their respective directories (submodules are
initialised via `git submodule update --init --recursive`).

| Component | Location | Licence |
| --- | --- | --- |
| micro-ecc v1.2 | `third_party/micro-ecc/` | BSD-2-Clause (`third_party/micro-ecc/LICENSE.txt`) |
| libcsp | `third_party/libcsp/` | MIT (`third_party/libcsp/LICENSE`) |
| FreeRTOS Kernel | `third_party/FreeRTOS-Kernel/` | MIT (`third_party/FreeRTOS-Kernel/LICENSE.md`) |
| Raspberry Pi Pico SDK | `third_party/pico-sdk/` | BSD-3-Clause (`third_party/pico-sdk/LICENSE.TXT`) |

micro-ecc is vendored in-tree (not as a submodule) and used only for ECDSA
secp256k1 verification in OTA signature checks (`ota_verify`). See
`third_party/micro-ecc/VENDORED.md` for the pinned version and selection.
