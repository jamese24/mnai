# Contributing to `mnai`

Thank you for your interest in contributing to `mnai`!

## Project Invariants

Changes to `mnai` should preserve its core architectural and security invariants:

- **Single-file strict ISO C17 (`mnai.c` + `mnai.h`):** Must compile cleanly with `-std=c17 -Wall -Wextra -Werror -pedantic -O2` on GCC, Apple Clang, LLVM Clang, and MinGW-w64 GCC.
- **Zero third-party runtime dependencies:** Link only against the platform C/OS runtime (`libc.so.6` / dynamic linker on Linux, `libSystem.B.dylib` on macOS, `KERNEL32.dll` / standard Windows runtime via `-static` on Windows).
- **Deterministic, fail-closed security boundaries:** Never regress workspace confinement, canonical secret-filename blocking, Unicode/OS post-open path verification, closed-oracle redaction, or linear-time NFA regex budgets.
- **Human-gated staged writes:** MCP agents may stage proposals under `.mnai-stage/` only when `--allow-stage` is explicitly enabled; `apply` and `discard` must remain strictly CLI-only.
- **Synthetic fixtures only:** Tests, issues, and PRs must never contain real credentials, API keys, private keys, or personal host paths.

## Quick Local Build & Verification

```sh
# Build strict ISO C17 release binary
make

# Built-in self-test (64/64 checks)
./mnai selftest

# Full integration & security test suite (22/22 checks)
python3 tests/test_mnai.py

# AddressSanitizer + UndefinedBehaviorSanitizer build (for any C changes)
cc -std=c17 -Wall -Wextra -Werror -pedantic -O1 -g -fsanitize=address,undefined -fno-omit-frame-pointer mnai.c -o mnai_asan
./mnai_asan selftest
MNAI_BIN="./mnai_asan" python3 tests/test_mnai.py
rm -f mnai_asan

# Tier 2 harness unit tests and frozen receipt verifiers
python3 benchmarks/live/test_run_tier2.py
python3 benchmarks/live/verify_v050_receipts.py
python3 benchmarks/live/verify_v040_receipts.py
python3 benchmarks/live/verify_v030_receipts.py
```

On Windows (MinGW-w64 GCC):

```sh
gcc -std=c17 -Wall -Wextra -Werror -pedantic -O2 -static mnai.c -o mnai.exe
./mnai.exe selftest
MNAI_BIN="./mnai.exe" python tests/test_mnai.py
```

## Reporting Security Issues

Please **do not** open public issues or pull requests for unpatched security vulnerabilities. Follow [`SECURITY.md`](SECURITY.md) and submit reports privately via [GitHub Private Vulnerability Reporting](https://github.com/jamese24/mnai/security/advisories/new).

## Licensing

`mnai` is licensed under the [Apache License, Version 2.0](LICENSE). Under Section 5 of the Apache License 2.0, any contribution intentionally submitted for inclusion in this repository is licensed under Apache-2.0 with no additional terms or separate CLA.

Please also follow our [Code of Conduct](CODE_OF_CONDUCT.md) in all project interactions.
