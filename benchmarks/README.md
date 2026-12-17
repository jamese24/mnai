# `mnai` Benchmarks

This directory contains the reproducible **Tier 1 deterministic benchmark suite** (`run_bench.py`) and recorded reference JSON results for `mnai v0.3.0`.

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
| `--out FILE` | *(stdout)* | Optional path to write structured JSON results (`schema: "mnai.bench.tier1.v1"`). |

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
| **`B7`** | **Security & Fail-Closed Scorecard** | Deterministic pass/fail verification: 20/20 canonical secret filenames blocked on `read` and excluded from `list`, inline PEM/token redaction (`0` leaked bytes), escaped Unicode `\u0067hp_` MCP probe blocked (`-32001`), closed-oracle `query --count-only` probe (`0` matches on redacted column), path traversal, symlink escape, stale search cursor, and stale stage revision. |

---

## Recorded Reference Results (`v0.3.0`)

Reference JSON files under `benchmarks/results/` were produced directly against the exact published `v0.3.0` release binaries (matching `SHA256SUMS.txt`):

- `benchmarks/results/darwin-arm64.json` — macOS Apple Silicon (`mnai-v0.3.0-darwin-arm64`, SHA-256 `3c0973acd9f5ef40...`)
- `benchmarks/results/linux-x86_64.json` — Debian 12 Linux `x86_64` (`mnai-v0.3.0-linux-x86_64`, SHA-256 `35ec845fe920f3b3...`)

---

## Tier 2 Paired Live-Agent A/B Benchmarks (`benchmarks/live/`)

In addition to the offline Tier 1 deterministic suite above, `benchmarks/live/` contains the frozen paired live-agent A/B harness comparing standard shell/file coding CLIs against zero-shell standalone `mnai v0.3.0` MCP (`S1`–`S4` + `NC` confounder control, `N=10`, `300` interleaved trials using the exact frozen `v0.2.0` prompts and runner as of tag `v0.3.0`) plus a complementary neutral-prompt `S4-atomic` (`N=5`, `30` trials) sub-experiment:

- `benchmarks/live/README.md` — Suite design, permission modes, billing/token disclosure policy, provenance notes, harness errata, and reproduction commands (including `--preflight` and the read-only `S1,S2,S3,NC` subset for `claude,codex`)
- `benchmarks/live/run_tier2.py` — Interleaved paired A/B runner (Python 3 stdlib only; preserves exact frozen prompts/fixtures from `v0.3.0` with post-`v0.3.0` portability, fail-closed sandboxing, `stream-json` tool-call/secret-context telemetry, and `--preflight` updates on `main`)
- `benchmarks/live/run_s4_atomic.py` — Neutral-prompt `S4-atomic` wrapper (leaves Arm A and the grader untouched relative to the `run_tier2.py` it imports — tag `v0.3.0` for the published `N=5` run)
- `benchmarks/live/frozen_manifest.json` — Pre-run SHA-256 manifest for the `N=10` (`300`-trial) run
- `benchmarks/live/summary_n10.json` — Per-suite, per-provider `N=10` summary JSON (`300` trials)
- `benchmarks/live/frozen_manifest_s4_atomic.json` — Pre-run SHA-256 manifest for `S4-atomic` (`N=5`)
- `benchmarks/live/summary_s4_atomic_n5.json` — Per-provider `S4-atomic` `N=5` summary JSON (`30` trials)
- `benchmarks/live/receipts_v0.3.0_n10.jsonl` & `benchmarks/live/receipts_v0.3.0_s4_atomic_n5.jsonl` — Sanitized per-trial receipts from the frozen `v0.3.0` passes
- `benchmarks/live/verify_v030_receipts.py` & `benchmarks/live/test_run_tier2.py` — Zero-dependency receipt verifier and offline parser/boundary unit test suite

See the [Benchmarks Wiki page](https://github.com/jamese24/mnai/wiki/Benchmarks) for formatted Tier 1 + Tier 2 tables and methodology notes.
