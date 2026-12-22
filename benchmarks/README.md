# `mnai` Benchmarks

This directory contains the reproducible **Tier 1 deterministic benchmark suite** (`run_bench.py`, groups `B1`–`B12`), privacy-scrubbed host hardware/OS/compiler collector (`host_env.py`), and recorded reference JSON results (**`v0.6.0`** plus the immutable **`v0.5.0`**, **`v0.4.0`**, and **`v0.3.0`** archives).

## Quick Reproduction (Zero Dependencies, Offline)

`run_bench.py` uses **Python 3 standard library modules only**, makes **zero network calls**, and runs inside a disposable temporary directory that is deleted on exit.

```sh
# 1. Build mnai from the repository root (or use a verified release binary)
make

# 2. Run all 12 benchmark groups (B1-B12), 50 timed iterations per group
python3 benchmarks/run_bench.py \
  --bin ./mnai \
  --iterations 50 \
  --warmup 3 \
  --out benchmarks/results/local.json
```

### CLI Options

| Flag | Default | Description |
| :--- | :--- | :--- |
| `--bin PATH` | *(required)* | Path to the compiled `mnai` binary to measure (SHA-256 and byte size are recorded automatically). |
| `--iterations N` | `50` | Timed iterations per benchmark group (capped at 30 for multi-file checkpoint, Format 1B 4 MiB, and slower shell baselines). |
| `--warmup N` | `3` | Untimed warm-up runs before recording timings. |
| `--out FILE` | *(stdout)* | Optional path to write structured JSON results (`schema: "mnai.bench.tier1.v2"` with detailed privacy-scrubbed hardware/OS/compiler metadata via `host_env.py`). |

---

## Benchmark Groups (`B1`–`B12`)

| Group | Focus | What It Measures |
| :--- | :--- | :--- |
| **`B1`** | **Footprint & Cold Startup** | Binary byte size, dynamic library dependencies, peak RSS (`KiB`), and cold spawn `p50`/`p95` for `mnai --version`, `mnai selftest`, and `mnai mcp-serve` (`initialize` + `ping` + EOF) vs. `python3` and `node` no-op startup. |
| **`B2`** | **Persistent MCP & Batching** | Single persistent `mnai mcp-serve --read-only` pipe: `workspace_read(reads[16])` vs. 16 sequential calls (`16 -> 1`), `workspace_query(queries[8])` vs. 8 sequential calls (`8 -> 1`), and a **100-call sustained session** verifying zero call-cliff failures. |
| **`B3`** | **Streaming `search` & `list`** | Deterministic ~13.25 MiB UTF-8 multi-file workspace (29 non-secret files + secret fixtures + `.env`): `list`, `search --compact`, `--count-only`, 8-literal `--pattern` single pass, `--context 3`, snapshot-bound cursor pagination, and `grep`/`rg` reference timings (noting `mnai` enforces UTF-8 validation, pre-match secret redaction, secret-filename exclusion, and SHA-256 cursors). |
| **`B4`** | **Structured `query`** | CSV (1,500 rows), headerless `;`-delimited DSV (24,000 rows, ~1.7 MiB), nested JSON (750 objects), and JSONL (11,500 lines, ~2.0 MiB): latency and output byte reduction % vs. raw files, `python3`, and `jq`. |
| **`B5`** | **Lossless `diagnostics` & `sanitizer`** | ~498 KiB compiler JSONL (`diagnostic-lines-v1`): raw-to-reduced byte shrinkage %, `p50`/`p95` ms, and 100% byte-exact `--expand --raw --sha256` round-trip verification; plus multi-frame ASan crash log reduction verifying `0` host-path segments remain. |
| **`B6`** | **Multi-Hunk `diff`, `stage`, `checkpoint`, Format 1B** | ~532 KiB C source with 8 scattered edits (`diff --compare`, `stage --from-file`, `diff` replay verification vs. raw file and `diff -u`), 500-file double-scan `checkpoint --workspace`, and 4 MiB Format 1B `fold`/`unfold` throughput (`MiB/s`) with SHA-256 round-trip check. |
| **`B7`** | **Security & Fail-Closed Scorecard** | Deterministic pass/fail verification: 20/20 canonical secret test paths (19-pattern denylist) blocked on `read` and excluded from `list`, inline PEM/token redaction (`0` leaked bytes), escaped Unicode `\u0067hp_` MCP probe blocked (`-32001`), closed-oracle `query --count-only` probe (`0` matches on redacted column), path traversal, symlink escape, stale search cursor, post-stage stale revision, and pre-stage `--expected-base-sha256` drift rejection. |
| **`B8`** | **`v0.5.0` Capabilities & Hook Latency** | MCP schema budget check (`tools/list <= 6,500 B`, `<= 6,600 B` for `>= 0.7.0`; combined `<= 7,000 B`), brace-glob + Thompson NFA regex search + `(a+)+b` 5,000-byte ReDoS linear-time immunity, `list --summary-only`, plain-text `compiler-text-v1` diagnostics (`error:` + `fatal error:` + `warning:`) with ANSI stripping + redaction, `query` v2 SQL aggregates + top-K `order_by` over 5,000 rows, 4-file atomic MCP `workspace_stage_edit(files[])` staging RPC timing (with CLI `apply --receipt` verified once after timing), and cold `mnai hook --claude` / `--agy` (`--guard-only` allow, secret-file deny, Bash secret-command deny, and `--reroute` deny) latency. |
| **`B9`** | **`v0.6.0` Batch Pipeline, Compound Stage & Compact MCP** | 4-mode MCP schema surface byte budgets (`default_11`, `readonly_9`, `compact_2`, `compact_ro_1`) and compact reduction %; heterogeneous 3-op `workspace_batch` (`1` call vs `3` sequential); 4-op `$ref` pipeline (`reads_from`/`paths_from`) + mixed-secret zero-oracle & all-secret hard-deny checks; cold CLI `mnai batch` (`3` ops); compound 4-file `workspace_stage_edit(files[], include_diff, checkpoint)` staging RPC timing (with CLI `apply --receipt` verified once after timing); and cold `mnai hook --claude`/`--agy --reroute --compact-mcp` latency. |
| **`B10`** | **`v0.6.1` Precision, Exact `i128` Query, `apply --recover` & MCP Parity** | `B10_v061_precision_recover_i128`: `v0.6.1` precision boundaries, wide-integer exact `SUM`/CSV disambiguation, crash-recoverable `apply --recover` v2 (`inspect`, `--resume`, `--rollback`), and MCP schema budget parity (`default_11`, `compact_2`, `compact_ro_1`). |
| **`B11`** | **`v0.7.0` Diagnostics v3, Exact R-7 Percentiles & Grouped `HAVING`** | `B11_v070_diag_v3_percentiles_having` (`>= 0.7.0`): `workspace_diagnostics` v3 (`group_by="location"`, `summary_only=true`, `min_count=2`) payload reduction vs. full diagnostics + `workspace_batch` `diag_files` `$ref` -> `read` piping; `workspace_query` exact R-7 percentiles (`median`, `p95`, `p99`) + grouped `having` with exact 128-bit `SUM` comparison and post-`having` histogram/row omission; and `v0.7.0` MCP schema caps (`default_11 <= 6,600 B` incl. 61-char ID, combined `<= 7,000 B`, `compact_2 <= 3,000 B`, `compact_ro_1 <= 2,200 B`). |
| **`B12`** | **`v0.8.0` `calc`, Output Diet & Default Compact MCP** | `B12_v080_calc_diet_compact_mcp` (`>= 0.8.0`): PikeVM named-capture `extract` + exact grouped aggregates & R-7 `stats` (`median`/`p95`/`p99`), 100k-row / 2,000-key JSONL reduction throughput, ReDoS capture step-cap clean abstain (`status == "abstain"`), default `3,584 B` output-diet byte ratios (`diagnostics` incl. locationless linker diagnostics, `query`, cursor-paginated `list`), and default no-flag compact MCP wire caps (`default_ro_1 <= 2,200 B`, `default_rw_2 <= 3,000 B`, `--full-mcp` `<= 8,500 B` incl. 61-char ID). |

---

## Recorded Reference Results (`v0.6.0` Verified + Immutable `v0.5.0`, `v0.4.0` & `v0.3.0` Archives)

### `v0.6.0` Tier 1 Deterministic Suite (`B1`–`B9`, `N=30`, `9/9` Groups PASS)

- **`darwin-arm64` Artifact:** `benchmarks/results/v0.6.0-darwin-arm64.json` (`19,338 B`, SHA-256 `1f70b70fca313c0674ea90141afe53f7c676cb3793e76c66695dea1d47851ad8`) · Binary: `mnai 0.6.0` (`480,648 B`, SHA-256 `f3578ed4a0ad62ecf142ed21420f05e759a1b5b148d95aa11b1d0954c345dd34`, `1` dep: `libSystem.B.dylib`) · Host: `MacBook Pro (14-inch, M4 Pro, 2024; Mac16,8), Apple M4 Pro (14-core CPU: 10P+4E, 20-core GPU), 48 GB RAM, macOS 27.2.1 (26B131), host cc: Apple clang 21.0.0` (`iterations=30`, `warmup=3`).

| Group | Metric | `v0.6.0` (`darwin-arm64`) | Reference / Notes |
| :--- | :--- | :--- | :--- |
| **`B1` Footprint & Startup** | Binary size / deps | `480,648 B` (`469.4 KiB`), `libSystem.B.dylib` | Single-file zero-dependency ISO C17 |
| | Cold `mnai --version` | `p50 2.387 ms` (`p95 3.169 ms`, RSS `1,856 KiB`) | `python3` noop: `13.119 ms`; `node` noop: `79.595 ms` |
| | Cold `mnai mcp-serve` init+ping | `p50 2.656 ms` (`p95 4.286 ms`, RSS `2,064 KiB`) | Cold `selftest`: `276.713 ms` (full `v0.6.0` self-check) |
| **`B2` MCP Batching** | `workspace_read(reads[16])` / `query(queries[8])` | `0.737 ms` (`1.38x`) / `0.612 ms` (`1.44x`) | `100/100` sustained session (`p50 0.501 ms`/call, `0` call-cliff) |
| **`B7` Security Scorecard** | All fail-closed checks | **`100%` PASS** (`20/20` blocked & excluded, `0` leaked bytes) | Escaped Unicode MCP, closed-oracle query, traversal, symlink, stale cursor/rev/base blocked |
| **`B8` `v0.5.0` Capabilities** | Regex + brace-glob / ReDoS `(a+)+b` | `p50 5.853 ms` / `p50 2.717 ms` (`5,001 B`) | Thompson NFA linear-time immunity |
| | `compiler-text-v1` / `query` v2 (5k rows) | `3.956 ms` (`95.25%`) / `4.952 ms` (`98.86%`) | ANSI stripped + redacted; exact aggregates + top-K |
| | 4-file MCP `workspace_stage_edit` RPC | `p50 66.933 ms` (`4/4` applied post-timing) | Includes crash-safe `.mnai-stage-tx` fsync; `apply --receipt` verified once after timing |
| | Cold `mnai hook` (`--claude` / `--agy`) | `p50 2.816–3.478 ms` | All 7 allow/deny/reroute modes verified |
| **`B9` `v0.6.0` Batch & Compact** | MCP schema surfaces (`tools/list + instr`) | `default_11`: `6,464 + 247 = 6,711 B` (`<= 7,000 B`) · `readonly_9`: `5,227 + 192 = 5,419 B` · `compact_2`: `2,728 + 239 = 2,967 B` (`-55.79%`) · `compact_ro_1`: `1,623 + 205 = 1,828 B` (`-66.27%`) | All 4 surfaces deterministic & Ajv-validated |
| | 3-op heterogeneous `workspace_batch` | `p50 0.136 ms` (`1` call) vs `0.186 ms` (`3` seq) | `3 -> 1` MCP round-trips |
| | 4-op `$ref` pipeline (`reads_from`/`paths_from`) | `p50 1.806 ms` (`1` call) | Mixed-secret zero-oracle + all-secret hard `-32001` verified |
| | Cold CLI `mnai batch` (3 ops) | `p50 3.146 ms` (`p95 3.583 ms`) | Native CLI `--json`/`--stdin` batch |
| | Compound 4-file `stage_edit(diff+ckpt)` RPC | `p50 90.763 ms` (`1` call; `apply --receipt` verified post-timing) | Stages 4 files + unified diff + atomic workspace checkpoint in 1 call |
| | Cold `mnai hook --reroute --compact-mcp` | `3.452 ms` (`--claude`) / `3.142 ms` (`--agy`, exit `0`) | Reroutes read/search/list/shell -> `workspace_batch`, edit/write -> `workspace_stage_edit` |

> **Tier 1 measurement precision notes:**
> 1. **`B5` diagnostics reduction (`98.59%`):** Reflects the benchmark fixture's repetition rate (`1,250` JSONL records collapsing onto `4` unique diagnostic templates); lossless `--expand --raw --sha256` round-trip holds at any repetition rate, while shrinkage scales with repetition.
> 2. **`B6` `diff --compact` (`1,903 B`) vs. `diff -u` (`5,173 B`):** `diff --compact` omits unchanged context lines (zero-context `diff -U0` is ~`1,553 B`); its primary advantage over `diff -U0` is SHA-256 base/proposal verification and replay safety rather than raw compactness alone.
> 3. **`B8` / `B9` staged edit timings:** `multifile_stage_edit_4files_mcp` (`B8`) and `compound_stage_edit_4files_diff_ckpt` (`B9`) measure the persistent MCP staging RPC latency (`fsync`-backed `.mnai-stage-tx` commit); CLI `mnai apply --receipt` is verified once after the timed loop.
> 4. **`B2` inner vs. outer timing:** `B2` times the JSON-RPC write/read round-trip in Python (with response JSON parsed outside the inner timer); outer wall-clock alignment is tracked for `v0.6.x`.

### `v0.5.0` Tier 1 Deterministic Suite (`B1`–`B8`, `N=50`, `8/8` Groups PASS)

- **`darwin-arm64` Artifact:** `benchmarks/results/v0.5.0-darwin-arm64.json` (`16,363 B`, SHA-256 `12da1c97d0ad4c52fb9dfa461558f66d8bf19073cbe9d25f9baae50fe4780117`) · Binary: `mnai 0.5.0` (`395,288 B`, SHA-256 `f9e6333d6729ecdfbd126f2c6aaa7b82a184d1711d32ae80cac2a61862a683f0`, `1` dep: `libSystem.B.dylib`) · Host: `MacBook Pro (14-inch, M4 Pro, 2024; Mac16,8), Apple M4 Pro (14-core CPU: 10P+4E, 20-core GPU), 48 GB RAM, macOS 27.2.1 (26B131), host cc: Apple clang 21.0.0`
- **`linux-x86_64` Artifact:** `benchmarks/results/v0.5.0-linux-x86_64.json` (`16,251 B`, SHA-256 `89eceed47d02f807d5007c7b5dea0a6e28ba48583a53b008c00d484406bea595`) · Binary: `mnai-v0.5.0-linux-x86_64` (`367,328 B`, SHA-256 `6c0ddf49ad26eddc7c639c3de2b63d244f526ce5f2b6f7382700cce4a980c26a`, `1` `NEEDED` dep: `libc.so.6`) · Host: `Google Compute Engine, Intel(R) Xeon(R) CPU @ 2.20GHz (4-core CPU), 15.6 GB RAM, Debian GNU/Linux 12, host cc: gcc 12.2.0` (`iterations=50`, `warmup=3`)

| Group | Metric | `v0.5.0` (`darwin-arm64`) | `v0.5.0` (`linux-x86_64`) | Reference / Notes |
| :--- | :--- | :--- | :--- | :--- |
| **`B1` Footprint & Startup** | Binary size / deps | `395,288 B` (`386.0 KiB`), `libSystem.B.dylib` | `367,328 B` (`358.7 KiB`), `libc.so.6` | `windows-x86_64`: `595,456 B`, `KERNEL32.dll`; `linux-arm64`: `395,880 B`, `libc.so.6` |
| | Cold `mnai --version` | `p50 2.137 ms` (`p95 2.455 ms`, RSS `1,856 KiB`) | `p50 0.945 ms` (`p95 1.079 ms`, RSS `10,324 KiB`) | `python3` noop: `12.401 ms` (macOS) / `14.447 ms` (Linux); `node` noop: `75.207 ms` (macOS) |
| | Cold `mnai mcp-serve` init+ping | `p50 2.115 ms` (`p95 2.408 ms`, RSS `2,032 KiB`) | `p50 0.992 ms` (`p95 1.182 ms`, RSS `10,332 KiB`) | Cold `selftest`: `16.535 ms` (macOS) / `113.136 ms` (Linux) |
| **`B2` MCP Batching** | `workspace_read(reads[16])` | `p50 0.557 ms` (`16 -> 1`, `1.51x`) | `p50 1.949 ms` (`16 -> 1`, `1.62x`) | Single persistent stdio MCP pipe |
| | `workspace_query(queries[8])` | `p50 0.522 ms` (`8 -> 1`, `1.43x`) | `p50 2.452 ms` (`8 -> 1`, `1.53x`) | Single persistent stdio MCP pipe |
| | 100-call sustained session | `100/100` PASS (`31.743 ms`, `p50 0.264 ms`/call) | `100/100` PASS (`109.25 ms`, `p50 0.847 ms`/call) | Zero call-cliff failures on both hosts |
| **`B3` Search & List** | `list` (29 files, `13.25 MiB`) | `p50 42.970 ms` (`4,386 B` out) | `p50 115.895 ms` (`4,386 B` out) | UTF-8 validation, pre-match redaction, secret exclusion, SHA-256 cursors |
| | `search --compact` / `--count-only` | `p50 108.357 ms` / `108.802 ms` | `p50 475.947 ms` / `476.047 ms` | Raw `grep -rn` (no safety): `14.148 ms` (macOS) / `7.886 ms` (Linux) |
| | `search` 8-pat / `--context 3` / pg2 | `113.882` / `111.435` / `109.140 ms` (`p50`) | `496.386` / `482.674` / `474.747 ms` (`p50`) | Cursor-bound SHA-256 snapshot pagination |
| **`B4` Structured Query** | CSV (1,500 rows, `157,914 B`) | `3.470 ms` filter (`99.08%`), `3.515 ms` group (`99.73%`) | `8.181 ms` filter (`99.08%`), `8.104 ms` group (`99.73%`) | `python3` CSV filter: `20.727 ms` (macOS) |
| | DSV `;` (24,000 rows, `1.22 MB`) | `p50 17.012 ms` (`300 B`, `99.98%` reduction) | `p50 58.992 ms` (`300 B`, `99.98%` reduction) | — |
| | Nested JSON (750 objs) / JSONL (11.5k) | `3.778 ms` (`99.76%`) / `29.035 ms` (`99.90%`) | `10.173 ms` (`99.76%`) / `121.318 ms` (`99.90%`) | `jq` nested JSON: `5.233 ms` (macOS) |
| **`B5` Diagnostics & ASan** | Compiler JSONL (`497,996 B`) | `p50 8.559 ms`, `7,009 B` (`98.59%`, expand `8.130 ms`) | `p50 23.935 ms`, `7,009 B` (`98.59%`, expand `20.584 ms`) | Lossless `--expand --sha256` verified |
| | ASan crash trace (`6,469 B`) | `p50 2.255 ms`, `628 B` (`90.29%`, `0` host paths) | `p50 1.492 ms`, `628 B` (`90.29%`, `0` host paths) | `6` primary frames preserved |
| **`B6` Diff, Stage & F1B** | 512 KiB C file, 8 hunks (`531,690 B`) | `compare` `8.425 ms` (`99.64%`), `stage` `18.634 ms`, `diff` `12.759 ms` | `compare` `21.168 ms` (`99.64%`), `stage` `67.872 ms`, `diff` `41.873 ms` | Replay verified (`1,903 B` vs `5,173 B` `diff -u`) |
| | 500-file `checkpoint` / 4 MiB F1B | `ckpt` `23.708 ms`; `fold` `154.0` / `unfold` `239.2 MiB/s` | `ckpt` `28.483 ms`; `fold` `49.5` / `unfold` `75.5 MiB/s` | SHA-256 round-trip verified |
| **`B7` Security Scorecard** | All fail-closed checks | **`100%` PASS** (`20/20` blocked & excluded, `0` leaked bytes) | **`100%` PASS** (`20/20` blocked & excluded, `0` leaked bytes) | Escaped Unicode MCP, closed-oracle query, traversal, symlink, stale cursor/rev/base blocked |
| **`B8` `v0.5.0` Capabilities** | MCP schema budget | `6,208 B` + `277 B` = **`6,485 B`** (`<= 7,000 B` PASS) | `6,208 B` + `277 B` = **`6,485 B`** (`<= 7,000 B` PASS) | Deterministic across platforms |
| | Regex + brace-glob / ReDoS `(a+)+b` | `p50 4.047 ms` / `p50 2.335 ms` (`5,001 B`) | `p50 4.021 ms` / `p50 1.714 ms` (`5,001 B`) | Thompson NFA linear-time immunity |
| | `list --summary-only` (121 files) | `p50 4.724 ms` (`p95 5.053 ms`) | `p50 4.279 ms` (`p95 4.625 ms`) | — |
| | `compiler-text-v1` (`35,193 B`) | `p50 2.419 ms`, `1,673 B` (`95.25%` reduction) | `p50 3.238 ms`, `1,673 B` (`95.25%` reduction) | `2` errors incl. `fatal`, ANSI stripped + redacted |
| | `query` v2 agg + top-K (5k rows) | `p50 3.621 ms`, `1,017 B` (`98.86%` reduction) | `p50 7.807 ms`, `1,017 B` (`98.86%` reduction) | — |
| | 4-file MCP `workspace_stage_edit` + `apply` | `p50 2.390 ms` (`4/4` files applied) | `p50 36.452 ms` (`4/4` files applied) | Includes per-file fsync on GCE pd-balanced |
| | Cold `mnai hook` (`--claude` / `--agy`) | `p50 2.023–2.299 ms` (`p95 2.336–2.731 ms`) | **`p50 0.915–1.038 ms`** (`p95 1.113–1.214 ms`) | All 7 allow/deny/reroute modes verified |

### Historical Archives (Immutable `v0.4.0` & `v0.3.0`)

**Immutable `v0.4.0` archive** (`B1`–`B7`, `7` groups):

- `benchmarks/results/v0.4.0-darwin-arm64.json` — `MacBook Pro (14-inch, M4 Pro, 2024; Mac16,8), Apple M4 Pro (14-core CPU: 10P+4E, 20-core GPU), 48 GB RAM, macOS 27.2.1 (26B131), host cc: Apple clang 21.0.0` (`mnai` `v0.4.0`, `224,024 B`, SHA-256 `bcb6d2f84c54999c...`, `7/7` groups PASS, `0` leaked secret bytes).
- `benchmarks/results/v0.4.0-linux-x86_64.json` — `Google Compute Engine, Intel(R) Xeon(R) CPU @ 2.20GHz (4-core CPU), 15.6 GB RAM, Debian GNU/Linux 12, host cc: gcc 12.2.0` (`mnai-v0.4.0-linux-x86_64`, `195,216 B`, SHA-256 `7050cd2db46aec64...`, `7/7` groups PASS, `0` leaked secret bytes).

**Immutable `v0.3.0` archive** (matching `v0.3.0` `SHA256SUMS.txt`):

- `benchmarks/results/darwin-arm64.json` — macOS Apple Silicon (`mnai-v0.3.0-darwin-arm64`, SHA-256 `3c0973acd9f5ef40...`)
- `benchmarks/results/linux-x86_64.json` — Debian 12 Linux `x86_64` (`mnai-v0.3.0-linux-x86_64`, SHA-256 `35ec845fe920f3b3...`)

---

## Tier 2 Paired Live-Agent A/B Benchmarks (`benchmarks/live/`)

In addition to the offline Tier 1 deterministic suite above, `benchmarks/live/` contains the paired live-agent A/B harness (`mnai.bench.tier2.v3`) and immutable frozen archives comparing standard shell/file coding CLIs, schema-matched `A_lean_builtin` controls, co-installed/guarded `A_guarded`/`C_*` arms, and zero-shell standalone `mnai` MCP:

- **`v0.6.0` Paired Pilot (`N=3`, `108` trials across `6` suites × `3` providers × `2` arms, reusing same-day frozen `v0.5.0-n10` `A_standard_shell`):** `frozen_manifest_v0.6.0_n3_pilot.json` (`a4e1fed7c2e0131b...`), `summary_v0.6.0_n3_pilot.json` (`e9267f7559f3980e...`), `receipts_v0.6.0_n3_pilot.jsonl` (`e79ac89ee99e48c8...`). Overall **`107/108` (`99.1%`)** pass (`B_mnai_compact` **`54/54` = `100.0%`**, `B_mnai_mcp` **`53/54` = `98.1%`**), **`108/108` zero-shell**, **`18/18` observed `S1` context-zero-secret clean**. Three-stage binary provenance (`S1`/`S4`/`S5` on initial pilot `e31f0151`; `S3`/`S6_D1`/`S6_L3` on schema-hints `960be15e`; final post-pilot P0 security release `f3578ed4` with zero MCP schema/prompt/output changes, re-verified on Tier 1 `B1`–`B9` + `22/22` tests), per-suite unpooled medians, `S5` per-observed-pass metrics, and 3-way `observed clean / observed exposed / unknown` secret-boundary counts are documented in [`benchmarks/live/README.md`](live/README.md).
- **Attribution & positioning note (small-menu shell finding):** An independent external `v0.5.0` evaluation (`31` read-only tasks on Claude Code) showed that trimming Claude's built-in menu while keeping the shell (`claude --tools "Bash,Read"`) explains the full fixed-menu token reduction over default tools (`-79%` vs. default, `-36%` vs. `mnai v0.5.0`; `A_lean_builtin` omits `Bash` on read-only tasks and is therefore a weaker opponent). For pure token savings on read-only tasks where shell access is acceptable, trimming Claude's native menu works better; `mnai`'s primary advantage is **deterministic control and safety** (zero-shell confinement, fail-closed secret exclusion/redaction, path/symlink checks, non-destructive staged edits) while maintaining a lean-menu footprint. In `v0.7.0`, the Tier 2 harness adds explicit `A_lean_shell` and `A_lean_shell_guarded` controls (including edit lean controls on `S4`/`S5`), a warm-prefix multi-turn runner (`S7_MT1`/`S7_MT2`), and the sibling held-out neutral suite `benchmarks/live/s7_heldout.py` (`X3`/`X5`/`X6`) alongside `s6_neutral.py`; see [`benchmarks/live/README.md`](live/README.md).
- **`v0.5.0` Verified Live Suite (`mnai.bench.tier2.v3`, `1,480` total trials):**
  - **Core + Neutral `S6` (`N=10`, `1,120` trials):** `frozen_manifest_v0.5.0.json` (`8a4372fcb0eb3926...`), `summary_v0.5.0_n10.json` (`8862f9cd2f614637...`), `receipts_v0.5.0_n10.jsonl` (`4e8c2790e94df639...`). Zero model-version mismatches (`0`), `570/570` Claude pricing parity (`<= $1e-6`), and verified `agy` Seatbelt confinement probe.
    - **Claude Code (`2.1.332`):** `B_mnai_mcp` beats `A_standard_shell` on per-attempt median input tokens in **`14/14`** suites, API-equivalent USD in **`13/14`**, and wall time in **`10/14`**; achieves **`70/70` (`100%`)** on the 7 neutral `S6` tasks (`S6_J3`–`S6_H2`) and **`10/10` observed clean** `context_zero_secret` on `S1` and `S6_D2` (vs `0/10` observed clean / `10/10` observed exposed on `S1`, and `1/10` / `0/10` observed clean on `S6_D2` for `A_standard_shell` / `A_lean_builtin`). On `S5`, Claude `B_mnai_mcp` scored `4/10` strict pass (`9/10` `implementation_correct`, with newly written test failures from decimal conversion errors, unexpected exceptions, and recursion assertions without a shell test runner); per observed pass, `S5` cost `284,385` input tokens and `$0.4542`/pass vs `193,118` and `$0.1701`/pass on `A_standard_shell`.
    - **Antigravity (`agy 1.6.0` / Gemini):** `B_mnai_mcp` achieves **`140/140` (`100%`)** pass across all 14 suites (including **`70/70`** neutral `S6` and **`10/10`** `S5`), cuts permission denials to **`4` total** across 140 trials (down from `54` in `v0.4.0`), beats `A_standard_shell` on input tokens in **`12/14`** suites (all except `S5` and `S6_D1`), beats `A_lean_builtin` dramatically on complex tasks (e.g., `-206,370` tokens / `-47.01s` on `S6_H1`; `-66,188` tokens / `-51.29s` on `S6_H2`; `-1,355,792` tokens / `-47.04s` on `S3`), and is `10/10` observed clean `context_zero_secret` on `S1` & `S6_D2` (note: Gemini built-in read controls record `context_zero_secret=null` — `unknown`, not `0/10` exposed — across `40` `N=10` and `20` co-installed trials because `agy` stream telemetry does not emit raw built-in file contents). Trade-off: adds wall time vs `A_standard_shell` on several neutral tasks due to extra MCP round-trips.
    - **Codex CLI (`0.178.0-alpha.5`):** `B_mnai_mcp` achieves **`140/140` (`100%`)** pass (including **`70/70`** neutral `S6` and **`10/10`** `S5` zero-shell) and beats `A_standard_shell` on wall time in **`11/14`** suites, while using more input tokens in `13/14` suites (`NC` is `-558` tokens; Turn-1 MCP discovery overhead is a plausible hypothesis pending direct discovery-event logging, as `tool_search_calls` was `null`).
  - **Co-Installed Arm C (`N=5`, `360` trials, `359/360` PASS):** `frozen_manifest_v0.5.0_coinstalled.json` (`293a9db27efd7944...`), `summary_v0.5.0_coinstalled_n5.json` (`e0e106d0f7d0a53a...`), `receipts_v0.5.0_coinstalled_n5.jsonl` (`40a1b48714757966...`). Confirms `mnai` is **not a passive side-by-side add-on** on neutral tasks (`1/45` unprompted calls across neutral `S6` tasks — use dedicated zero-shell lockdown, explicit prompting, or `mnai hook --reroute`). On `S6_D2` (a separately classified boundary probe), `mnai hook --guard-only` (`A_guarded`, `C_guarded`) flips `context_zero_secret` to **`5/5` observed clean** on both Claude and Gemini with virtually zero overhead on `S6_D2`, though `A_guarded` exhibited paired token overhead on `S6_D1` (`+65,470` Claude / `+52,380` Gemini) when native commands triggered hook denials.
  - **Zero-dependency verification:** `python3 benchmarks/live/verify_v050_receipts.py` — full measured tables and decomposition in [`benchmarks/live/README.md`](live/README.md).
- **Harness & host collector:** `benchmarks/host_env.py` (privacy-scrubbed cross-platform hardware, OS, and C toolchain collector — never invokes `system_profiler` hardware dumps; zero serial numbers, UUIDs, hostnames, usernames, or local paths), `benchmarks/live/run_tier2.py` (`schema: "mnai.bench.tier2.v3"`, Python 3 stdlib only), `benchmarks/live/s6_neutral.py` (8 neutral/boundary-probe `S6` tasks + `benchmarks/live/fixtures/s6/NOTICE`, SHA-256 verified in `v3` manifests and per-trial receipts), `benchmarks/live/test_run_tier2.py` (`50+` offline unit tests), and `benchmarks/live/README.md`.
- **Immutable `v0.4.0` archive (`S1`–`S5` + `NC`, `N=10`, `420` trials):** `frozen_manifest_v0.4.0.json` (`d9d102b8ead7f721...`), `summary_v0.4.0_n10.json` (`cd362cde8732ddbd...`), `receipts_v0.4.0_n10.jsonl` (`27a673b53da1fe33...`), and zero-dependency verifier `verify_v040_receipts.py` (`417/420` strict pass, `0` errors/timeouts/refusals, `180/180` zero-shell, `30/30` `S1` context-zero-secret, `60/60` `S4`+`S5` live-untouched, `180/180` Claude 6-decimal pricing parity, verified `agy --sandbox` confinement probe).
- **Immutable `v0.3.0` archive (`300` `N=10` trials + `30` `S4-atomic` `N=5` trials):** `frozen_manifest.json`, `summary_n10.json`, `run_s4_atomic.py`, `frozen_manifest_s4_atomic.json`, `summary_s4_atomic_n5.json`, `receipts_v0.3.0_n10.jsonl`, `receipts_v0.3.0_s4_atomic_n5.jsonl`, and `verify_v030_receipts.py`.

See the [Benchmarks Wiki page](https://github.com/jamese24/mnai/wiki/Benchmarks) for formatted Tier 1 + Tier 2 tables and methodology notes.
