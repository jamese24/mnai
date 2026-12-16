# Machine-Native Compact Store Specification (Format 1B)

SPDX-License-Identifier: CC0-1.0

- Magic (`0..3`): `4D 4E 01 00` (`"MN\x01\x00"`)
- Payload Length (`4..7`): big-endian `uint32` byte length `N`
- Payload Digest (`8..39`): 32-byte raw SHA-256 of `payload`
- Payload (`40..40+N-1`): strict UTF-8 bytes. A decoder must reject truncated input, trailing bytes, invalid UTF-8 and digest mismatches.
