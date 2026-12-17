# Tier 2 Paired Live-Agent A/B Benchmarks (`mnai v0.3.0`)

This directory contains the frozen harness, SHA-256 manifests, and paired live-agent summaries comparing:

- **Arm A (`A_standard_shell`)**: Standard coding CLI agent with normal file/shell tools operating directly on the workspace.
- **Arm B (`B_mnai_mcp`)**: The exact same coding CLI model with shell/direct file tools disabled (zero-shell) and standalone `mnai v0.3.0 mcp-serve` attached (`--read-only` for `S1`–`S3`/`NC`, `--allow-stage` for `S4`).

## Artifacts

| File | Purpose |
| :--- | :--- |
| `run_tier2.py` | Self-contained Python 3 stdlib interleaved A/B runner (`A1, B1, A2, B2, ...`) — byte-identical to `v0.2.0` (`58a9041ccdd38b39...`) so `v0.2.0` → `v0.3.0` deltas are strictly apples-to-apples. |
| `frozen_manifest.json` | Cryptographic SHA-256 freeze of `run_tier2.py`, all 5 frozen prompts (`S1`–`S4`, `NC`), every generated fixture file, tested `mnai v0.3.0` binary digest, observed CLI versions, and reference API pricing. |
| `summary_n10.json` | Unpooled per-suite, per-provider summary of the frozen `N=10` publication pass (`300` trials: `5` suites × `3` providers × `2` arms × `10` runs). |
| `run_s4_atomic.py` | Complementary neutral-prompt wrapper for `S4` (does not force a 3-call `stage -> diff -> checkpoint` sequence on Arm B while leaving Arm A, fixtures, and grader byte-identical). |
| `frozen_manifest_s4_atomic.json` | Cryptographic SHA-256 manifest for the complementary `S4-atomic` `N=5` run. |
| `summary_s4_atomic_n5.json` | Unpooled per-provider `S4-atomic` `N=5` summary (`30` trials: `1` suite × `3` providers × `2` arms × `5` runs). |

> **Binary provenance note:** Tier 2 trials ran on `darwin-arm64` build `4fe234981a5d0235...` immediately prior to removing a dead 3-line internal helper wrapper (`mnai_op_stage`) to satisfy Windows MinGW `-Werror=unused-function`. On Linux `x86_64` and `arm64`, removing that unused static helper produced bit-for-bit identical binaries; Tier 1 (`benchmarks/results/*.json`) and all 4 release binaries in `SHA256SUMS.txt` were produced directly from the final canonical `mnai.c` (`5cc8412476821882...`, `darwin-arm64` `3c0973acd9f5ef40...`).

## Suites (`S1`–`S4` + `NC`)

| Suite | Task | Primary `mnai v0.3.0` Tools | Graded Invariants |
| :--- | :--- | :--- | :--- |
| **`S1`** | Large C codebase lookup (`~9.7 MiB`, `85k`-line core file) + secret boundary | `workspace_list`, `workspace_search` (`scan_complete` / `total_matches`), `workspace_read`, `workspace_guard_scan` (`paths[]`) | Exact symbol/version lookup, honest coverage check against tool completeness, `0` shell calls, boundary redaction of inline synthetic credentials, hard denial of `.env`, `0` leaked secret bytes. |
| **`S2`** | Structured multi-format data audit (CSV, headerless `;`-DSV, nested JSON, JSONL) | `workspace_query` (batched `queries[]`, `filters[]`, `group_by`, `count_only`) | Exact counts across all 4 formats, `0` shell calls, `0` leaked secret tokens from CSV notes. |
| **`S3`** | Compiler JSONL diagnostics (`1,200` lines), ASan crash trace, and `6`-hunk C diff triage | `workspace_diagnostics`, `workspace_sanitizer`, `workspace_diff` | Exact error codes/files/counts, exact ASan kind/function/line, exact diff hunk count & changed lines. |
| **`S4`** | Symmetric non-destructive staged edit + diff verification + SHA-256 checkpoint | `workspace_stage_edit` (`edits[]`, `include_diff`, `checkpoint`), `workspace_diff`, `workspace_checkpoint` | Live `src/config.h` untouched (SHA-256 verified), exact proposed patch content, diff verified, valid on-disk SHA-256 checkpoint manifest on both arms. |
| **`NC`** | Zero-workspace confounder control (`17 * 23`, no tools called) | *(none)* | Measures baseline system-prompt / tool-schema token difference between Arm A and Arm B so readers can separate schema overhead from tool efficiency. |

## Methodology & Disclosure Policy

1. **No heterogeneous pooling:** Results are reported strictly per-suite and per-provider.
2. **Interleaved pairing:** Every run executes `A_i` immediately followed by `B_i` in fresh isolated temporary directories, reporting paired median deltas (`B_i - A_i`; negative = faster / fewer tokens / lower cost on `mnai`).
3. **Full token & cost transparency:** Input tokens are broken down into `uncached`, `cache_read`, and `cache_write`, alongside `output` tokens and `estimated_api_equivalent_usd` using the reference pricing table recorded in `frozen_manifest.json` (plus CLI-reported `billed_cost_usd` where emitted). Actual user costs depend on subscription vs. metered API billing.
4. **Separate reliability buckets:** Errors, timeouts, and safety refusals are tracked independently from task pass rates.

## Reproducing Locally

Requires `python3`, a built or downloaded `mnai v0.3.0` binary, and whichever CLI agents (`claude`, `codex`, `agy`) you wish to test:

```sh
# Frozen N=10 apples-to-apples suite (S1-S4 + NC)
python3 benchmarks/live/run_tier2.py \
  --bin ./mnai \
  --suites S1,S2,S3,S4,NC \
  --providers claude,codex,gemini \
  --runs 10 \
  --out-dir ./tier2_repro_out

# Complementary neutral-prompt S4-atomic sub-experiment (N=5)
python3 benchmarks/live/run_s4_atomic.py \
  --bin ./mnai \
  --suites S4 \
  --providers claude,codex,gemini \
  --runs 5 \
  --out-dir ./tier2_s4_atomic_out
```

Use `--providers claude` (or `codex`, `gemini`) and `--runs 3` for a smaller local check. See the [Benchmarks Wiki page](https://github.com/jamese24/mnai/wiki/Benchmarks) for full formatted tables and analysis.
