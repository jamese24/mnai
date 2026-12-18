# Security Policy

## Supported Versions

`mnai` is currently in pre-`1.0.0` development. Security fixes are provided on the latest minor release line only:

| Version | Supported |
| :--- | :---: |
| `0.6.x` | Yes |
| `< 0.6.0` | No |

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
gh release verify v0.6.0 --repo jamese24/mnai
gh release verify-asset v0.6.0 ./mnai-v0.6.0-darwin-arm64 --repo jamese24/mnai
```

## Security Scope & Explicit Non-Goals

`mnai` enforces:

- **Workspace-relative path validation, Unicode normalization & OS post-open kernel verification:**
  - Cross-platform lexical Layer 1 normalization applies full Unicode case-folding (all 13 APFS Unicode-to-ASCII folds), complete Unicode NFD canonical equivalence (all 507 qualifying Unicode 17.0 scalars in `U+0080..U+10FFFF` including `U+1E9A`/`U+1E9B`), HFS+/ext4/f2fs ignorable-character stripping, workspace root admission (blocking `.git`, `.mnai-stage`, secret roots, and `.kube`/`.docker` paired-name boundaries), and rejection of path escapes, absolute paths, drive letters, NTFS ADS, DOS reserved names, and trailing dots/spaces.
  - Post-open Layer 2 kernel verification enforces `openat(..., O_NOFOLLOW)` and `O_DIRECTORY | O_NOFOLLOW` parent-chain traversal on POSIX, macOS `fcntl(fd, F_GETPATH, ...)` canonical-path verification across read, scope, `list`, `stage`/`apply`, `dirfd`-relative `mnai_publish_ex`, and `mnai hook` (with non-blocking FIFO protection), and Windows `FILE_FLAG_OPEN_REPARSE_POINT` + `GetFinalPathNameByHandleW` handle and nearest-existing-ancestor verification across read, `apply`, and `hook` (re-screening secret paths, secret-prefix filenames, internal `.git`/`.mnai-stage`, and workspace confinement).
- **Canonical 19-pattern secret-filename denylist & closed-oracle redaction:** Blocks `.env*`, `*.env`, `*.pem`, `*.key`, `*.p12`, `*.pfx`, `.npmrc`, `.netrc`, `.git-credentials`, `.pypirc`, `.docker/config.json`, `.kube/config`, `.ssh`, `.aws`, `.gnupg`, `id_rsa`, `id_ed25519`, `id_ecdsa`, and `id_dsa` (with zero-oracle per-item `DENY` in mixed `reads[]`/`queries[]`/`batch` operations; hard `-32001 DENY` on single-path or all-secret batches). Inline tokens and PEM private-key blocks are redacted before search regex execution, query filter/aggregate/sort evaluation, and compiler-text diagnostics parsing; redacted files return `"sha256": "[REDACTED]"` to prevent raw content-hash oracles.
- **Linear-time NFA regex (`<= 256` states):** Bounded Thompson NFA with a per-request step budget (`4,000,000` transitions) prevents catastrophic backtracking (ReDoS).
- **Human-gated staged writes (`apply` / `discard` strictly CLI-only):** MCP agents can stage proposals under `.mnai-stage/` (when `--allow-stage` is explicitly enabled) but can never invoke `apply` or `discard` over MCP. Operator `mnai apply` re-verifies no-follow parent directories, single hard-link count (`st_nlink == 1` on POSIX), exact `mnai.revision.v1` base SHA-256 bindings (and optional `--receipt` match), UTF-8/secret screening, and atomic temp+fsync+rename with rollback. **POSIX hardlinks on read:** Single hard-link count (`st_nlink == 1`) is enforced on `mnai apply`, whereas read-only POSIX operations do not reject pre-existing in-workspace hardlinks.
- **Honest scope of `mnai hook` (defense-in-depth vs. zero-shell isolation):** `mnai hook --claude | --agy [--guard-only | --reroute] [--compact-mcp]` provides fast (`<3 ms`) `PreToolUse` blocking of canonical secret paths, workspace escapes, and secret-bearing shell arguments. On `--agy`, it exits `0` with strict `{"decision":"allow"|"deny","reason":"..."}` JSON so denials fail closed rather than failing open. However, hook path-argument screening inspects explicit tool path/command arguments and does **not** perform recursive directory traversal inside native search tools (such as `Grep` or `grep -r` over a directory containing secrets), and lexical shell command inspection **cannot** defeat arbitrary shell obfuscation or sub-interpreters (`python3 -c ...`, base64 decoding, environment variable indirection). Strict recursive secret isolation is enforced by `mnai`'s own `workspace_search`, `workspace_read`, `workspace_query`, and `workspace_batch` tools; when hard secret-boundary enforcement is required, disable shell and native file/search tools entirely (**Zero-Shell MCP-Only mode**) and run inside an OS sandbox.

`mnai` is **not** an OS process sandbox and does not replace containers, VMs, or OS filesystem permissions. Always run `mnai` in a disposable workspace with a single writer, prefer `mcp-serve --read-only` by default, and treat prefix-based secret detection as defense-in-depth rather than a complete DLP engine.

See the [Security Boundaries and Design](https://github.com/jamese24/mnai/wiki/Security-Boundaries-and-Design) Wiki page and [`CHANGELOG.md`](CHANGELOG.md) for full technical details and security release notes.
