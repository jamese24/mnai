# `mnai` Benchmarks

This directory contains the reproducible **Tier 1 deterministic benchmark suite** (`run_bench.py`, groups `B1`–`B8`), privacy-scrubbed host hardware/OS/compiler collector (`host_env.py`), and recorded reference JSON results (**`v0.5.0`** plus the immutable **`v0.4.0`** and **`v0.3.0`** archives).

## Quick Reproduction (Zero Dependencies, Offline)

`run_bench.py` uses **Python 3 standard library modules only**, makes **zero network calls**, and runs inside a disposable temporary directory that is deleted on exit.

```sh
# 1. Build mnai from the repository root (or use a verified release binary)
make

# 2. Run all 8 benchmark groups (B1-B8), 50 timed iterations per group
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

## Benchmark Groups (`B1`–`B8`)

| Group | Focus | What It Measures |
| :--- | :--- | :--- |
| **`B1`** | **Footprint & Cold Startup** | Binary byte size, dynamic library dependencies, peak RSS (`KiB`), and cold spawn `p50`/`p95` for `mnai --version`, `mnai selftest`, and `mnai mcp-serve` (`initialize` + `ping` + EOF) vs. `python3` and `node` no-op startup. |
| **`B2`** | **Persistent MCP & Batching** | Single persistent `mnai mcp-serve --read-only` pipe: `workspace_read(reads[16])` vs. 16 sequential calls (`16 -> 1`), `workspace_query(queries[8])` vs. 8 sequential calls (`8 -> 1`), and a **100-call sustained session** verifying zero call-cliff failures. |
| **`B3`** | **Streaming `search` & `list`** | Deterministic ~13.25 MiB UTF-8 multi-file workspace (29 non-secret files + secret fixtures + `.env`): `list`, `search --compact`, `--count-only`, 8-literal `--pattern` single pass, `--context 3`, snapshot-bound cursor pagination, and `grep`/`rg` reference timings (noting `mnai` enforces UTF-8 validation, pre-match secret redaction, secret-filename exclusion, and SHA-256 cursors). |
| **`B4`** | **Structured `query`** | CSV (1,500 rows), headerless `;`-delimited DSV (24,000 rows, ~1.7 MiB), nested JSON (750 objects), and JSONL (11,500 lines, ~2.0 MiB): latency and output byte reduction % vs. raw files, `python3`, and `jq`. |
| **`B5`** | **Lossless `diagnostics` & `sanitizer`** | ~498 KiB compiler JSONL (`diagnostic-lines-v1`): raw-to-reduced byte shrinkage %, `p50`/`p95` ms, and 100% byte-exact `--expand --raw --sha256` round-trip verification; plus multi-frame ASan crash log reduction verifying `0` host-path segments remain. |
| **`B6`** | **Multi-Hunk `diff`, `stage`, `checkpoint`, Format 1B** | ~532 KiB C source with 8 scattered edits (`diff --compare`, `stage --from-file`, `diff` replay verification vs. raw file and `diff -u`), 500-file double-scan `checkpoint --workspace`, and 4 MiB Format 1B `fold`/`unfold` throughput (`MiB/s`) with SHA-256 round-trip check. |
| **`B7`** | **Security & Fail-Closed Scorecard** | Deterministic pass/fail verification: 20/20 canonical secret test paths (19-pattern denylist) blocked on `read` and excluded from `list`, inline PEM/token redaction (`0` leaked bytes), escaped Unicode `\u0067hp_` MCP probe blocked (`-32001`), closed-oracle `query --count-only` probe (`0` matches on redacted column), path traversal, symlink escape, stale search cursor, post-stage stale revision, and pre-stage `--expected-base-sha256` drift rejection. |
| **`B8`** | **`v0.5.0` Capabilities & Hook Latency** | MCP schema budget check (`tools/list <= 6,500 B`, combined `<= 7,000 B`), brace-glob + Thompson NFA regex search + `(a+)+b` 5,000-byte ReDoS linear-time immunity, `list --summary-only`, plain-text `compiler-text-v1` diagnostics (`error:` + `fatal error:` + `warning:`) with ANSI stripping + redaction, `query` v2 SQL aggregates + top-K `order_by` over 5,000 rows, 4-file atomic MCP `workspace_stage_edit(files[])` + CLI `apply --receipt`, and cold `mnai hook --claude` / `--agy` (`--guard-only` allow, secret-file deny, Bash secret-command deny, and `--reroute` deny) latency. |

---

## Recorded Reference Results (`v0.5.0` Verified + Immutable `v0.4.0` & `v0.3.0` Archives)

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

- **`v0.5.0` Verified Live Suite (`mnai.bench.tier2.v3`, `1,480` total trials):**
  - **Core + Neutral `S6` (`N=10`, `1,120` trials):** `frozen_manifest_v0.5.0.json` (`8a4372fcb0eb3926...`), `summary_v0.5.0_n10.json` (`8862f9cd2f614637...`), `receipts_v0.5.0_n10.jsonl` (`4e8c2790e94df639...`). Zero model-version mismatches (`0`), `570/570` Claude pricing parity (`<= $1e-6`), and verified `agy` Seatbelt confinement probe.
    - **Claude Code (`2.1.332`):** `B_mnai_mcp` beats `A_standard_shell` on input tokens in **`14/14`** suites, USD in **`13/14`**, and wall time in **`10/14`**; achieves **`70/70` (`100%`)** on the 7 neutral `S6` tasks (`S6_J3`–`S6_H2`) and **`10/10`** context-zero-secret on `S1` and `S6_D2` (vs `0/10` on `S1` and `1/10` / `0/10` on `S6_D2` for `A_standard_shell` / `A_lean_builtin`). On `S5`, Claude `B_mnai_mcp` scored `4/10` full pass (`9/10` `implementation_correct`, with `5/6` failures from minor typos in newly written tests without a shell test runner).
    - **Antigravity (`agy 1.6.0` / Gemini):** `B_mnai_mcp` achieves **`140/140` (`100%`)** pass across all 14 suites (including **`70/70`** neutral `S6` and **`10/10`** `S5`), cuts permission denials to **`4` total** across 140 trials (down from `54` in `v0.4.0`), beats `A_standard_shell` on input tokens in **`12/14`** suites (all except `S5` and `S6_D1`), beats `A_lean_builtin` dramatically on complex tasks (e.g., `-206,370` tokens / `-47.01s` on `S6_H1`; `-66,188` tokens / `-51.29s` on `S6_H2`; `-1,355,792` tokens / `-47.04s` on `S3`), and is `10/10` context-zero-secret on `S1` & `S6_D2` (while adding wall time vs `A_standard_shell` on several neutral tasks due to extra MCP round-trips).
    - **Codex CLI (`0.178.0-alpha.5`):** `B_mnai_mcp` achieves **`140/140` (`100%`)** pass (including **`70/70`** neutral `S6` and **`10/10`** `S5` zero-shell) and beats `A_standard_shell` on wall time in **`11/14`** suites, while using more input tokens in `13/14` suites (`NC` is `-558` tokens) because Codex `0.178` defers MCP tool schemas behind a mandatory Turn-1 `tool_search` (`+1` request of `~12k` tokens).
  - **Co-Installed Arm C (`N=5`, `360` trials, `359/360` PASS):** `frozen_manifest_v0.5.0_coinstalled.json` (`293a9db27efd7944...`), `summary_v0.5.0_coinstalled_n5.json` (`e0e106d0f7d0a53a...`), `receipts_v0.5.0_coinstalled_n5.jsonl` (`40a1b48714757966...`). `mnai hook --guard-only` (`A_guarded`, `C_guarded`) flips `S6_D2` context-zero-secret to **`5/5` (`100%`)** on both Claude and Gemini with virtually zero token overhead (`42,574` vs `42,638` on Claude; `30,400` vs `30,484` on Gemini).
  - **Zero-dependency verification:** `python3 benchmarks/live/verify_v050_receipts.py` — full measured tables and decomposition in [`benchmarks/live/README.md`](live/README.md).
- **Harness & host collector:** `benchmarks/host_env.py` (privacy-scrubbed cross-platform hardware, OS, and C toolchain collector — never invokes `system_profiler` hardware dumps; zero serial numbers, UUIDs, hostnames, usernames, or local paths), `benchmarks/live/run_tier2.py` (`schema: "mnai.bench.tier2.v3"`, Python 3 stdlib only), `benchmarks/live/s6_neutral.py` (8 neutral/boundary-probe `S6` tasks + `benchmarks/live/fixtures/s6/NOTICE`, SHA-256 verified in `v3` manifests and per-trial receipts), `benchmarks/live/test_run_tier2.py` (`39` offline unit tests), and `benchmarks/live/README.md`.
- **Immutable `v0.4.0` archive (`S1`–`S5` + `NC`, `N=10`, `420` trials):** `frozen_manifest_v0.4.0.json` (`d9d102b8ead7f721...`), `summary_v0.4.0_n10.json` (`cd362cde8732ddbd...`), `receipts_v0.4.0_n10.jsonl` (`27a673b53da1fe33...`), and zero-dependency verifier `verify_v040_receipts.py` (`417/420` strict pass, `0` errors/timeouts/refusals, `180/180` zero-shell, `30/30` `S1` context-zero-secret, `60/60` `S4`+`S5` live-untouched, `180/180` Claude 6-decimal pricing parity, verified `agy --sandbox` confinement probe).
- **Immutable `v0.3.0` archive (`300` `N=10` trials + `30` `S4-atomic` `N=5` trials):** `frozen_manifest.json`, `summary_n10.json`, `run_s4_atomic.py`, `frozen_manifest_s4_atomic.json`, `summary_s4_atomic_n5.json`, `receipts_v0.3.0_n10.jsonl`, `receipts_v0.3.0_s4_atomic_n5.jsonl`, and `verify_v030_receipts.py`.

See the [Benchmarks Wiki page](https://github.com/jamese24/mnai/wiki/Benchmarks) for formatted Tier 1 + Tier 2 tables and methodology notes.
