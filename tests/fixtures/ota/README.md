# OTA verification fixtures (test-only)

These fixtures exercise `ota_verify` against the RP2350 `picotool seal`
format. They were generated once with `picotool v2.3.1` and two disposable
secp256k1 keys that are NOT stored in this repository:

```bash
# 1 KiB payload whose first word is a minimal RP2350 PICOBIN image block
# (marker start, IMAGE_TYPE item, LAST, next_block_rel=0, marker end)
# followed by deterministic padding bytes.
picotool seal --hash --sign payload.bin -t bin -o 0x10010000 \
    valid_r7.bin -t bin key1.pem otp.json --major 2 --minor 3 --rollback 7
picotool seal --hash --sign payload.bin -t bin -o 0x10010000 \
    valid_r9.bin -t bin key1.pem otp.json --major 2 --minor 4 --rollback 9
picotool seal --hash --sign payload.bin -t bin -o 0x10010000 \
    wrongkey_r7.bin -t bin key2.pem otp.json --major 2 --minor 3 --rollback 7
picotool seal --hash --sign payload.bin -t bin -o 0x10010000 \
    no_rollback.bin -t bin key1.pem otp.json --major 2 --minor 3
```

Trusted key fingerprints (SHA-256 of the 64-byte raw `X||Y` public key):

| Key | Fingerprint |
| --- | --- |
| key1 (`valid_r7.bin`, `valid_r9.bin`, `no_rollback.bin`) | `3a46f31569fa52d5338bc770b5631444bae71bd1744dfaa80ea5970d0414afe7` |
| key2 (`wrongkey_r7.bin`) | `f81cc9fe3f746a925211356e827b242abe65e9a25d1557cdced94e74d24c7666` |

`payload.bin` is the unsigned payload. Tampering cases are derived in
`tests/unit/test_ota_verify.c` by flipping bytes of the valid fixture.
