# Machine-Native AI Toolkit (mnai)

Deterministic, zero-dependency ISO C17 workspace toolkit and stdio MCP server for AI agents. Licensed under Apache-2.0.

## Build and verify

Run `make` and `./mnai selftest` in a disposable directory. All paths are workspace-relative. The optional `reference_decoder.py` uses Python 3 and its standard library only.

- `./mnai read FILE [--start-line N --end-line M]` reads UTF-8 files (or slices files up to 16 MiB within a 64 KiB output cap) with automatic secret redaction, `secret_kinds`/`redacted_lines` metadata, and SHA-256 verification. Over MCP, `workspace_read(reads[])` batches up to 16 files and returns zero-oracle per-item `DENY` on mixed secret batches (while returning hard `-32001 DENY` on all-secret batches, single-path secrets, escapes, or symlinks).
- `./mnai search PATTERN [PATH] [--glob GLOB] [--exclude-glob GLOB] [--ext EXT] [-E|--regex] [-i|--ignore-case] [-w|--whole-word] [--group-matches] [--compact] [--count-only] [--include-total-count] [--context N] [--pattern P2 ...] [--cursor VALUE]` streams UTF-8 files up to 16 MiB with bounded linear-time Thompson NFA regex (`<= 256` states, post-redaction only), brace globs (`**/*.{c,h}`), exact `total_matches`/`total_occurrences`/`scan_complete` on page 1, automatic per-file `file_counts` on paginated results, zero-match `regex_suspected` hints, and MCP `searches[]` batching (up to 8).
- `./mnai list [PATH] [--glob GLOB] [--ext EXT] [--summary-only] [--cursor VALUE]` returns sorted paths, byte sizes, line counts, UTF-8 status, and SHA-256 digests — or compact `summary_only` extension and top-level directory totals in one call.
- `./mnai query FILE [--format auto|csv|tsv|dsv|json|jsonl|ndjson] [--delimiter C] [--no-header] [--headers A,B] [--array-path P] [--filter F:OP:V] [--group-by F] [--agg SPEC] [--order-by SPEC] [--select A,B] [--count-only] [--schema-only] [--limit N] [--offset N]` deterministically queries structured UTF-8 files up to 4 MiB under a 64 KiB output cap with typed numeric/null/length/array operators (`gt`/`gte`/`lt`/`lte`/`num_eq`/`num_ne`/`is_null`/`not_null`/`len_*`/`array_contains`), exact 64-bit integer precision, SQL-style `aggregates` (`count(*)`, `sum`, `avg`, `min`, `max`, `count_distinct`), bounded top-K `order_by`, `column_types` + redacted `sample_row` in `schema_only`, and closed-oracle redaction (including within-row PEM state).
- `./mnai stage [--dry-run] [--include-diff] [--checkpoint] [--expected-base-sha256 HEX|absent] PATH CONTENT` (or `--from-file FILE`) stages proposed edits up to 1 MiB under `.mnai-stage/` without modifying live files, rejecting pre-stage drift (`ERR_STALE_REVISION`) when `--expected-base-sha256` does not match. Over MCP stdio, `workspace_stage_edit` supports single-file `edits[]` patches OR transactional multi-file `files[]` (1–16 files with two-phase atomic commit/rollback, pre-formatted diffs, single checkpoint, and deterministic `stage_receipt`).
- **Operator-only CLI commands (strictly outside MCP):**
  - `./mnai stage-status [--json]` lists staged proposals, live drift status (`CLEAN`, `STALE_LIVE_DRIFT`, `CREATE_NEW`), and the current `stage_receipt`.
  - `./mnai apply [--dry-run] [--force] [--receipt SHA256] (--all | PATH ...)` verifies `O_DIRECTORY | O_NOFOLLOW`, single-link (`st_nlink == 1`), exact base SHA-256 revision bindings, UTF-8/secret safety, and atomically publishes staged files to live disk (with rollback on error).
  - `./mnai discard (--all | PATH ...)` safely removes staged proposals without modifying live files.
  - `./mnai hook --claude | --agy [--guard-only | --reroute]` runs a `<3 ms` zero-dependency C17 `PreToolUse` JSON handler blocking canonical secret paths, workspace escapes, and secret-bearing shell arguments (or rerouting built-in tools to `mnai` MCP).
- `./mnai diff PATH [--max-bytes N] [--compact]` / `--compare BASE TARGET` (and MCP `workspace_diff(paths[])` batching) produces multi-hunk unified diffs or SHA-256-verified compact edit reviews up to 1 MiB.
- `./mnai diagnostics [FILE|--stdin] [--format auto|jsonl|compiler_text] [--severity ...] [--code ...] [--glob ...] [--limit N]` auto-detects lossless compiler JSONL (`diagnostic-lines-v1`, byte-exact `--expand --raw --sha256`) vs. plain-text compiler logs (`compiler-text-v1`: GCC/Clang/MSVC/rustc/Go/tsc/ruff) with ANSI stripping before redaction, `by_code`, `by_file`, `distinct_files_by_extension`, and grouped locations.
- `./mnai sanitizer [FILE|--stdin]` reduces AddressSanitizer/UBSan/TSan/LSan crash traces to error kind, fault operation, and compact stack frames with absolute host paths stripped.
- `./mnai guard [--json] PATH [PATH2 ...]` checks secret filenames and inline secret prefixes with SHA-256 and `secret_kinds` reporting (`--json` supports batching up to 16 paths).
- `./mnai checkpoint --workspace [--scope DIR] [--exclude NAME] [--ignore-symlinks]` records a two-scan verified SHA-256 manifest of workspace files and staged proposals.
- `./mnai code-slice FILE FIRST LAST` / `transcript-slice FILE FIRST LAST`, `./mnai fold` / `./mnai unfold` (Format 1B checksummed containers, see `FORMAT_SPEC.md`), and `./mnai ctx-meter N`.

## Stdio MCP server (`mcp-serve`)

Start `./mnai mcp-serve [--workspace DIR] [--read-only | --allow-stage] [--max-calls N] [--raw-parity]`:

- Implements MCP `2025-11-25` JSON-RPC 2.0 over stdio (`initialize` with compact `instructions`, `notifications/*`, `ping`, `tools/list`, `tools/call`) with a 64 KiB bounded request frame, compact schema budget (`tools/list` `<= 6,500 B`, combined `<= 7,000 B`), silent synonym normalization, and repairable `-32602` unknown-argument hints (`data.unknown_arg` + `data.valid`).
- Read-only mode (`--read-only`) exposes 8 read-only tools (`workspace_read`, `workspace_search`, `workspace_list`, `workspace_query`, `workspace_diff`, `workspace_guard_scan`, `workspace_diagnostics`, `workspace_sanitizer`).
- Default mode adds `workspace_stage_edit` (dry-run only unless `--allow-stage` is passed) and `workspace_checkpoint`. `stage-status`, `apply`, `discard`, and `hook` are **never** exposed over MCP.
- See [`examples/profiles/`](examples/profiles/README.md) for turnkey Claude Code, Antigravity (`agy`), and Codex CLI profiles.

## Security boundaries and limits

- Canonical 19-pattern secret-filename denylist blocks `.env*`, `*.env`, `*.pem`, `*.key`, `*.p12`, `*.pfx`, `.npmrc`, `.netrc`, `.git-credentials`, `.pypirc`, `.docker/config.json`, `.kube/config`, `.ssh`, `.aws`, `.gnupg`, `id_rsa`, `id_ed25519`, `id_ecdsa`, and `id_dsa` (case-insensitive) across all CLI and MCP operations.
- Inline secret detection redacts `sk-*`, `AIzaSy*`, `AKIA*`, 16+ char `ASIA*` AWS keys, `ghp_*`/`gho_*`/`ghs_*`/`ghu_*`/`ghr_*`/`github_pat_*`, and PEM private-key blocks (`-----BEGIN ...-----` through `-----END ...-----`) to `[REDACTED]` with non-sensitive `secret_kinds` metadata; redacted files suppress raw `sha256` (`"[REDACTED]"`) to close content-hash oracles.
- Path traversal, absolute paths, drive letters, NTFS alternate data streams, Windows reserved device names, trailing dots/spaces, and symlinks/reparse points are refused.
- Reserved commands (`plan`, `stepback`, `session`, `compact-hook`) exit `2`. `mnai` enforces workspace path checks and secret redaction, not OS process sandboxing.

## Documentation, benchmarks, and security

- **Turnkey client profiles:** [`examples/profiles/README.md`](examples/profiles/README.md) (Claude Code, Antigravity `agy`, Codex CLI).
- **Wiki:** [Getting Started](https://github.com/jamese24/mnai/wiki/Getting-Started) · [CLI Reference](https://github.com/jamese24/mnai/wiki/CLI-Reference) · [MCP Bridge Guide](https://github.com/jamese24/mnai/wiki/MCP-Bridge-Guide) · [Benchmarks](https://github.com/jamese24/mnai/wiki/Benchmarks)
- **Reproducible benchmarks:** See [`benchmarks/README.md`](benchmarks/README.md) (Tier 1 offline deterministic suite `B1`–`B8`) and [`benchmarks/live/README.md`](benchmarks/live/README.md) (Tier 2 paired live-agent A/B harness with per-request token decomposition, neutral `S6` tasks, co-installed Arm C sub-experiment, and immutable `v0.4.0`/`v0.3.0` archives).
- **Security disclosures & release verification:** See [`SECURITY.md`](SECURITY.md) (GitHub Private Vulnerability Reporting, `SHA256SUMS.txt`, and `gh release verify`).

## Origin and license

These files are generated deterministically from a source specification in a machine-native language. The toolkit and specification are licensed under Apache-2.0 (`FORMAT_SPEC.md` is dedicated under CC0-1.0).
