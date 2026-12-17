# Security Policy

## Supported Versions

`mnai` is currently in pre-`1.0.0` development. Security fixes are provided on the latest minor release line only:

| Version | Supported |
| :--- | :---: |
| `0.3.x` | Yes |
| `< 0.3.0` | No |

## Reporting a Vulnerability

Please report suspected security issues privately using **[GitHub Private Vulnerability Reporting](https://github.com/jamese24/mnai/security/advisories/new)** on this repository.

When submitting a report:

- **Do not** open a public issue for unpatched security vulnerabilities.
- **Do not** include live secrets, credentials, private keys, or production data — use minimal synthetic reproducers (e.g., dummy tokens or temporary workspaces).
- Include the `mnai --version` output, platform/toolchain, minimal command or JSON-RPC frame to reproduce, and observed vs. expected behavior.

## Verifying Releases

Starting with `v0.3.0`, GitHub **Immutable Releases** are enabled on `jamese24/mnai`, locking both the Git tag and every published release asset after publication and publishing cryptographic release attestations.

Verify downloaded binaries with `SHA256SUMS.txt` and (optionally) GitHub CLI release attestation verification:

```sh
# Checksum verification
shasum -a 256 -c --ignore-missing SHA256SUMS.txt   # macOS
sha256sum -c --ignore-missing SHA256SUMS.txt       # Linux

# Optional cryptographic release attestation verification (GitHub CLI)
gh release verify v0.3.0 --repo jamese24/mnai
gh release verify-asset v0.3.0 ./mnai-v0.3.0-darwin-arm64 --repo jamese24/mnai
```

## Security Scope & Explicit Non-Goals

`mnai` enforces workspace-relative path validation, OS no-follow opens (`openat(..., O_NOFOLLOW)` on POSIX; `FILE_FLAG_OPEN_REPARSE_POINT` + `GetFinalPathNameByHandleW` on Windows), a 20-name canonical secret-filename denylist, and lightweight prefix/PEM content redaction.

`mnai` is **not** an OS process sandbox and does not replace containers, VMs, or OS filesystem permissions. Always run `mnai` in a disposable workspace with a single writer, prefer `mcp-serve --read-only` by default, and treat prefix-based secret detection as defense-in-depth rather than a complete DLP engine.

See the [Security Boundaries and Design](https://github.com/jamese24/mnai/wiki/Security-Boundaries-and-Design) Wiki page for full technical details.
