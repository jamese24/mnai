# Machine-Native AI Toolkit (mnai)

Deterministic, zero-dependency ISO C17 workspace toolkit and stdio MCP server for AI agents. Licensed under Apache-2.0.

## Build and verify

Run `make` and `./mnai selftest` in a disposable directory. All paths are workspace-relative. The optional `reference_decoder.py` uses Python 3 and its standard library only.

- `./mnai read FILE [--start-line N --end-line M]` reads UTF-8 files (or slices files up to 16 MiB within a 64 KiB output cap) with automatic secret redaction, `secret_kinds`/`redacted_lines` metadata, and SHA-256 verification.
- `./mnai search PATTERN [PATH] [--compact] [--count-only] [--include-total-count] [--context N] [--pattern P2 ...] [--cursor VALUE]` streams UTF-8 files up to 16 MiB with exact `total_matches`/`scan_complete` reporting, explicit omission counters, multi-literal matching, and revision-bound pagination cursors.
- `./mnai list [PATH] [--cursor VALUE]` returns sorted paths, byte sizes, line counts, UTF-8 status, and SHA-256 digests.
- `./mnai query FILE [--format auto|csv|tsv|dsv|json|jsonl] [--delimiter C] [--no-header] [--headers A,B] [--array-path P] [--filter F:OP:V] [--group-by F] [--select A,B] [--count-only] [--schema-only] [--limit N] [--offset N]` deterministically queries structured UTF-8 files up to 4 MiB under a 64 KiB output cap with secret redaction and SHA-256 provenance.
- `./mnai stage [--dry-run] [--include-diff] [--checkpoint] [--expected-base-sha256 HEX|absent] PATH CONTENT` or `./mnai stage [--dry-run] [--include-diff] [--checkpoint] [--expected-base-sha256 HEX|absent] PATH --from-file FILE` stages proposed edits up to 1 MiB under `.mnai-stage/` without modifying live files, rejecting pre-stage drift (`ERR_STALE_REVISION`) when `--expected-base-sha256` does not match the live file (or `absent` for create-only staging), optionally returning a replay-verified diff + post-stage `live_untouched` check and atomically recording `.mnai-stage/checkpoint.json`; over MCP stdio, `workspace_stage_edit` also accepts `expected_base_sha256` and compact `edits[]` line-range or exact `old_text`/`new_text` patches within the 64 KiB request frame.
- `./mnai diff PATH [--max-bytes N] [--compact]` or `./mnai diff --compare BASE TARGET [--max-bytes N]` produces multi-hunk unified diffs (splitting hunks separated by more than 6 unchanged lines) or SHA-256-verified compact edit reviews up to 1 MiB.
- `./mnai diagnostics [FILE|--stdin] [--expand --sha256 HEX [--raw]]` losslessly deduplicates compiler JSONL diagnostics (`diagnostic-lines-v1`) with raw SHA-256 verification.
- `./mnai sanitizer [FILE|--stdin]` reduces AddressSanitizer/UBSan/TSan/LSan crash traces to error kind, fault operation, and compact stack frames with absolute host paths stripped.
- `./mnai guard [--json] PATH [PATH2 ...]` checks secret filenames and inline secret prefixes with SHA-256 and `secret_kinds` reporting (`--json` supports batching up to 16 paths).
- `./mnai checkpoint --workspace [--scope DIR] [--exclude NAME] [--ignore-symlinks]` records a two-scan verified SHA-256 manifest of workspace files and staged proposals.
- `./mnai code-slice FILE FIRST LAST` / `transcript-slice FILE FIRST LAST` writes exact 1-based inclusive line slices; `./mnai fold` and `./mnai unfold` pack/verify Format 1B checksummed containers (see `FORMAT_SPEC.md`); `./mnai ctx-meter N` evaluates a call count.

## Stdio MCP server (`mcp-serve`)

Start `./mnai mcp-serve [--workspace DIR] [--read-only | --allow-stage] [--max-calls N] [--raw-parity]`:

- Implements MCP `2025-11-25` JSON-RPC 2.0 over stdio (`initialize` with concise `instructions`, `notifications/*`, `ping`, `tools/list`, `tools/call`) with a 64 KiB bounded request frame.
- Read-only mode (`--read-only`) exposes 8 read-only tools (`workspace_read` with batched `reads[]`, `workspace_search` with `compact: true` default + `patterns[]` + `count_only` + `include_total_count` + `context_lines`, `workspace_list`, `workspace_query` with batched `queries[]`, `workspace_diff`, `workspace_guard_scan` with batched `paths[]`, `workspace_diagnostics`, `workspace_sanitizer`).
- Default mode adds `workspace_stage_edit` (`edits[]` line-range or exact-text patches or full `content`, optional `expected_base_sha256` optimistic concurrency guard, plus optional atomic `include_diff` and `checkpoint`; dry-run only unless `--allow-stage` is passed) and `workspace_checkpoint`.
- Sessions run without an abrupt call cliff by default; pass `--max-calls N` to enforce a strict per-process call limit.

## Security boundaries and limits

- Canonical secret-filename denylist blocks `.env*`, `*.env`, `*.pem`, `*.key`, `*.p12`, `*.pfx`, `.npmrc`, `.netrc`, `.git-credentials`, `.pypirc`, `.docker/config.json`, `.kube/config`, `.ssh`, `.aws`, `.gnupg`, `id_rsa`, `id_ed25519`, `id_ecdsa`, and `id_dsa` (case-insensitive) across all CLI and MCP operations.
- Inline secret detection redacts `sk-*`, `AIzaSy*`, `AKIA*`, 16+ char `ASIA*` AWS keys, `ghp_*`/`gho_*`/`ghs_*`/`ghu_*`/`ghr_*`/`github_pat_*`, and PEM private-key blocks (`-----BEGIN ...-----` through `-----END ...-----`) to `[REDACTED]` with non-sensitive `secret_kinds` metadata.
- Path traversal, absolute paths, drive letters, NTFS alternate data streams, Windows reserved device names, trailing dots/spaces, and symlinks/reparse points are refused.
- Reserved commands (`plan`, `stepback`, `session`, `compact-hook`) exit `2`. `mnai` enforces workspace path checks and secret redaction, not OS process sandboxing.

## Documentation, benchmarks, and security

- **Wiki:** [Getting Started](https://github.com/jamese24/mnai/wiki/Getting-Started) · [CLI Reference](https://github.com/jamese24/mnai/wiki/CLI-Reference) · [MCP Bridge Guide](https://github.com/jamese24/mnai/wiki/MCP-Bridge-Guide) · [Benchmarks](https://github.com/jamese24/mnai/wiki/Benchmarks)
- **Reproducible benchmarks:** See [`benchmarks/README.md`](benchmarks/README.md) (Tier 1 offline deterministic suite `B1`–`B7`) and [`benchmarks/live/README.md`](benchmarks/live/README.md) (Tier 2 paired live-agent A/B harness, `v0.4.0` `N=10` / `420` trials across `S1`–`S5` + `NC` + immutable `v0.3.0` archive).
- **Security disclosures & release verification:** See [`SECURITY.md`](SECURITY.md) (GitHub Private Vulnerability Reporting, `SHA256SUMS.txt`, and `gh release verify`).

## Origin and license

These files are generated deterministically from a source specification in a machine-native language. The toolkit and specification are licensed under Apache-2.0 (`FORMAT_SPEC.md` is dedicated under CC0-1.0).
