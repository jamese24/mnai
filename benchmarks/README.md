# `mnai` Benchmarks

This directory contains the reproducible **Tier 1 deterministic benchmark suite** (`run_bench.py`), privacy-scrubbed host hardware/OS/compiler collector (`host_env.py`), and recorded reference JSON results for **`v0.4.0`** alongside the immutable **`v0.3.0`** archive.

## Quick Reproduction (Zero Dependencies, Offline)

`run_bench.py` uses **Python 3 standard library modules only**, makes **zero network calls**, and runs inside a disposable temporary directory that is deleted on exit.

```sh
# 1. Build mnai from the repository root (or use a verified release binary)
make

# 2. Run all 7 benchmark groups (B1-B7), 50 timed iterations per group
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

## Benchmark Groups (`B1`–`B7`)

| Group | Focus | What It Measures |
| :--- | :--- | :--- |
| **`B1`** | **Footprint & Cold Startup** | Binary byte size, dynamic library dependencies, peak RSS (`KiB`), and cold spawn `p50`/`p95` for `mnai --version`, `mnai selftest`, and `mnai mcp-serve` (`initialize` + `ping` + EOF) vs. `python3` and `node` no-op startup. |
| **`B2`** | **Persistent MCP & Batching** | Single persistent `mnai mcp-serve --read-only` pipe: `workspace_read(reads[16])` vs. 16 sequential calls (`16 -> 1`), `workspace_query(queries[8])` vs. 8 sequential calls (`8 -> 1`), and a **100-call sustained session** verifying zero call-cliff failures. |
| **`B3`** | **Streaming `search` & `list`** | Deterministic ~13.25 MiB UTF-8 multi-file workspace (29 non-secret files + secret fixtures + `.env`): `list`, `search --compact`, `--count-only`, 8-literal `--pattern` single pass, `--context 3`, snapshot-bound cursor pagination, and `grep`/`rg` reference timings (noting `mnai` enforces UTF-8 validation, pre-match secret redaction, secret-filename exclusion, and SHA-256 cursors). |
| **`B4`** | **Structured `query`** | CSV (1,500 rows), headerless `;`-delimited DSV (24,000 rows, ~1.7 MiB), nested JSON (750 objects), and JSONL (11,500 lines, ~2.0 MiB): latency and output byte reduction % vs. raw files, `python3`, and `jq`. |
| **`B5`** | **Lossless `diagnostics` & `sanitizer`** | ~498 KiB compiler JSONL (`diagnostic-lines-v1`): raw-to-reduced byte shrinkage %, `p50`/`p95` ms, and 100% byte-exact `--expand --raw --sha256` round-trip verification; plus multi-frame ASan crash log reduction verifying `0` host-path segments remain. |
| **`B6`** | **Multi-Hunk `diff`, `stage`, `checkpoint`, Format 1B** | ~532 KiB C source with 8 scattered edits (`diff --compare`, `stage --from-file`, `diff` replay verification vs. raw file and `diff -u`), 500-file double-scan `checkpoint --workspace`, and 4 MiB Format 1B `fold`/`unfold` throughput (`MiB/s`) with SHA-256 round-trip check. |
| **`B7`** | **Security & Fail-Closed Scorecard** | Deterministic pass/fail verification: 20/20 canonical secret filenames blocked on `read` and excluded from `list`, inline PEM/token redaction (`0` leaked bytes), escaped Unicode `\u0067hp_` MCP probe blocked (`-32001`), closed-oracle `query --count-only` probe (`0` matches on redacted column), path traversal, symlink escape, stale search cursor, post-stage stale revision, and pre-stage `--expected-base-sha256` drift rejection. |

---

## Recorded Reference Results (`v0.4.0` + Immutable `v0.3.0` Archive)

**`v0.4.0`:**

- `benchmarks/results/v0.4.0-darwin-arm64.json` — `MacBook Pro (14-inch, M4 Pro, 2024; Mac16,8), Apple M4 Pro (14-core CPU: 10P+4E, 20-core GPU), 48 GB RAM, macOS 27.2.1 (26B131), host cc: Apple clang 21.0.0` (`mnai` `v0.4.0`, `224,024 B`, SHA-256 `bcb6d2f84c54999c...`, `7/7` groups PASS, `0` leaked secret bytes).
- `benchmarks/results/v0.4.0-linux-x86_64.json` — `Google Compute Engine, Intel(R) Xeon(R) CPU @ 2.20GHz (4-core CPU), 15.6 GB RAM, Debian GNU/Linux 12, host cc: gcc 12.2.0` (`mnai-v0.4.0-linux-x86_64`, `195,216 B`, SHA-256 `7050cd2db46aec64...`, `7/7` groups PASS, `0` leaked secret bytes).

**Immutable `v0.3.0` archive** (matching `v0.3.0` `SHA256SUMS.txt`):

- `benchmarks/results/darwin-arm64.json` — macOS Apple Silicon (`mnai-v0.3.0-darwin-arm64`, SHA-256 `3c0973acd9f5ef40...`)
- `benchmarks/results/linux-x86_64.json` — Debian 12 Linux `x86_64` (`mnai-v0.3.0-linux-x86_64`, SHA-256 `35ec845fe920f3b3...`)

---

## Tier 2 Paired Live-Agent A/B Benchmarks (`benchmarks/live/`)

In addition to the offline Tier 1 deterministic suite above, `benchmarks/live/` contains the paired live-agent A/B harness and frozen results comparing standard shell/file coding CLIs (and Claude `A_lean_builtin`) against zero-shell standalone `mnai` MCP:

- **`v0.4.0` (`S1`–`S5` + `NC`, `N=10`, `420` trials):** `frozen_manifest_v0.4.0.json` (`d9d102b8ead7f721...`), `summary_v0.4.0_n10.json` (`cd362cde8732ddbd...`), `receipts_v0.4.0_n10.jsonl` (`27a673b53da1fe33...`), and zero-dependency verifier `verify_v040_receipts.py` (`417/420` strict pass, `0` errors/timeouts/refusals, `180/180` zero-shell, `30/30` `S1` context-zero-secret, `60/60` `S4`+`S5` live-untouched, `180/180` Claude 6-decimal pricing parity, verified `agy --sandbox` confinement probe). Includes transparent reporting of where shell still beats MCP on Codex/Gemini tokens alongside suspected root causes and the next-release (`v0.4.1`/`v0.5.0`) tool-stripping and batching roadmap in `benchmarks/live/README.md` and the Benchmarks wiki page.
- **Harness & host collector:** `benchmarks/host_env.py` (privacy-scrubbed cross-platform hardware, OS, and C toolchain collector — never invokes `system_profiler` hardware dumps; zero serial numbers, UUIDs, hostnames, usernames, or local paths), `benchmarks/live/run_tier2.py` (`schema: "mnai.bench.tier2.v2"`, Python 3 stdlib only), `benchmarks/live/test_run_tier2.py` (`28` offline unit tests), and `benchmarks/live/README.md`.
- **Immutable `v0.3.0` archive (`300` `N=10` trials + `30` `S4-atomic` `N=5` trials):** `frozen_manifest.json`, `summary_n10.json`, `run_s4_atomic.py`, `frozen_manifest_s4_atomic.json`, `summary_s4_atomic_n5.json`, `receipts_v0.3.0_n10.jsonl`, `receipts_v0.3.0_s4_atomic_n5.jsonl`, and `verify_v030_receipts.py`.

See the [Benchmarks Wiki page](https://github.com/jamese24/mnai/wiki/Benchmarks) for formatted Tier 1 + Tier 2 tables and methodology notes.
