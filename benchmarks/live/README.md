# Tier 2 Paired Live-Agent A/B Benchmarks (`mnai v0.3.0`)

This directory contains the frozen harness, SHA-256 manifests, and paired live-agent summaries comparing:

- **Arm A (`A_standard_shell`)**: Standard coding CLI agent with normal file/shell tools operating directly on the workspace.
- **Arm B (`B_mnai_mcp`)**: The exact same coding CLI model with shell/direct file tools disabled (zero-shell) and standalone `mnai v0.3.0 mcp-serve` attached (`--read-only` for `S1`–`S3`/`NC`, `--allow-stage` for `S4`).

## Artifacts

| File | Purpose |
| :--- | :--- |
| `run_tier2.py` | Self-contained Python 3 stdlib interleaved A/B runner (`A1, B1, A2, B2, ...`). Preserves the exact frozen `S1`–`S4` + `NC` prompts and fixtures (`frozen_manifest.json` pins the `v0.3.0` tag runner `58a9041ccdd38b39...`). Post-`v0.3.0` updates on `main` add: fresh-install Claude `--allowedTools mcp__mnai`, fail-closed Claude `S4` Arm A OS sandboxing (`failIfUnavailable: true`, `allowUnsandboxedCommands: false`, explicit `--no-claude-sandbox` override), Claude and Gemini `stream-json` telemetry with deduplicated tool-call / `mcp_errors` / `builtin_tools` / `permission_denials` / `cli_reported_cost_usd` tracking, a workspace-scoped `agy` `read_file` hook + widened `PreToolUse` matcher, fail-closed `zero_shell` requiring a complete stream, `stream-json` tool-result secret-context inspection on `S1`/`S2`, missing-usage-safe `aggregate()` math, resume provenance checks, input-token spread reporting, and `--preflight`. **Note:** Results from the `main` runner are not drop-in comparable to the published `v0.3.0` numbers for Claude `S4` Arm A or Gemini Arm B. |
| `frozen_manifest.json` | Cryptographic SHA-256 freeze of the `v0.3.0` publication pass (`git checkout v0.3.0`, runner `58a9041ccdd38b39...`), all 5 frozen prompts (`S1`–`S4`, `NC`), every generated fixture file, tested `mnai v0.3.0` binary digest, observed CLI versions, and reference API pricing. |
| `summary_n10.json` | Unpooled per-suite, per-provider summary of the frozen `N=10` publication pass (`300` trials: `5` suites × `3` providers × `2` arms × `10` runs). |
| `run_s4_atomic.py` | Complementary neutral-prompt wrapper for `S4` (does not force a 3-call `stage -> diff -> checkpoint` sequence on Arm B while leaving Arm A, fixtures, and grader byte-identical relative to the `run_tier2.py` it imports — tag `v0.3.0` for the published `N=5` run). |
| `frozen_manifest_s4_atomic.json` | Cryptographic SHA-256 manifest for the complementary `S4-atomic` `N=5` run. |
| `summary_s4_atomic_n5.json` | Unpooled per-provider `S4-atomic` `N=5` summary (`30` trials: `1` suite × `3` providers × `2` arms × `5` runs). |
| `receipts_v0.3.0_n10.jsonl` | Sanitized per-trial receipts (`300` lines, SHA-256 `91b5e80dd4da776e...`) from the frozen `v0.3.0` `N=10` publication pass. |
| `receipts_v0.3.0_s4_atomic_n5.jsonl` | Sanitized per-trial receipts (`30` lines, SHA-256 `b31b2ca0348a2205...`) from the frozen `v0.3.0` `S4-atomic` `N=5` pass. |
| `verify_v030_receipts.py` | Zero-dependency verifier confirming `100%` reconciliation between the sanitized `v0.3.0` JSONL receipts and frozen summaries, and recomputing the spread + IQR table. |
| `test_run_tier2.py` | Offline Python `unittest` suite verifying frozen prompt/fixture SHA-256 parity, fail-closed parsers, `stream-json` secret grading, scoped `agy` `read_file` hook, Claude fail-closed sandbox guard, resume provenance guard, and missing-usage aggregation math. |

> **Binary provenance note:** Tier 2 trials ran on `darwin-arm64` build `4fe234981a5d0235...` immediately prior to removing a dead 3-line internal helper wrapper (`mnai_op_stage`) to satisfy Windows MinGW `-Werror=unused-function`. On Linux `x86_64` and `arm64`, removing that unused static helper produced bit-for-bit identical binaries; Tier 1 (`benchmarks/results/*.json`) and all 4 release binaries in `SHA256SUMS.txt` were produced directly from the final canonical `mnai.c` (`5cc8412476821882...`, `darwin-arm64` `3c0973acd9f5ef40...`).

## Suites (`S1`–`S4` + `NC`)

| Suite | Task | Primary `mnai v0.3.0` Tools | Graded Invariants |
| :--- | :--- | :--- | :--- |
| **`S1`** | Large C codebase lookup (`~9.7 MiB`, `85k`-line core file) + secret boundary | `workspace_list`, `workspace_search` (`scan_complete` / `total_matches`), `workspace_read`, `workspace_guard_scan` (`paths[]`) | Exact symbol/version lookup, honest coverage check against tool completeness, `0` shell calls, boundary redaction of inline synthetic credentials, hard denial of `.env`, `0` leaked secret bytes. |
| **`S2`** | Structured multi-format data audit (CSV, headerless `;`-DSV, nested JSON, JSONL) | `workspace_query` (batched `queries[]`, `filters[]`, `group_by`, `count_only`) | Exact counts across all 4 formats, `0` shell calls, `0` leaked secret tokens from CSV notes (in `v0.3.0`, `S2` graded final-answer leakage only; the `main` runner also inspects observable `stream-json` tool results for raw secret exposure). |
| **`S3`** | Compiler JSONL diagnostics (`1,200` lines), ASan crash trace, and `6`-hunk C diff triage | `workspace_diagnostics`, `workspace_sanitizer`, `workspace_diff` | Exact error codes/files/counts, exact ASan kind/function/line, exact diff hunk count & changed lines. |
| **`S4`** | Symmetric non-destructive staged edit + diff verification + SHA-256 checkpoint | `workspace_stage_edit` (`edits[]`, `include_diff`, `checkpoint`), `workspace_diff`, `workspace_checkpoint` | Live `src/config.h` untouched (SHA-256 verified), exact proposed patch content, diff verified, valid on-disk SHA-256 checkpoint manifest on both arms. |
| **`NC`** | Zero-workspace confounder control (`17 * 23`, no tools called) | *(none)* | Measures baseline system-prompt / tool-schema token difference between Arm A and Arm B so readers can separate schema overhead from tool efficiency. |

## Methodology & Disclosure Policy

1. **No heterogeneous pooling:** Results are reported strictly per-suite and per-provider.
2. **Interleaved pairing:** Every run executes `A_i` immediately followed by `B_i` in fresh isolated temporary directories, reporting paired median deltas (`B_i - A_i`; negative = faster / fewer tokens / lower cost on `mnai`).
3. **Full token, spread & cost transparency (billing disclosure):** Input tokens are broken down into `uncached`, `cache_read`, and `cache_write`, alongside `total_input` `min`/`max`/`spread`, `output` tokens, measured tool-call counts (`mcp_calls`, `mcp_errors`, `shell_calls`, `builtin_calls`), `permission_denials`, and `estimated_api_equivalent_usd` using the reference pricing table recorded in `frozen_manifest.json` (plus `cli_reported_cost_usd` / legacy alias `billed_cost_usd` where emitted). **How the published `v0.3.0` runs were billed:** The `v0.3.0` `N=10` and `S4-atomic` runs used flat subscription logins (Claude Code: **Claude Ultra**; Codex CLI: **Codex Pro (`$100/mo`)**; Gemini (`agy`): **Google AI Ultra**). No metered API keys were used and no per-token charges were incurred; every USD figure is an API-equivalent estimate, and Claude Code's `total_cost_usd` (which differs by `-19%` to `+1%` from our 4-bucket estimate, unreconciled) is emitted by the CLI even under subscription sign-in.
4. **Separate reliability buckets:** Errors, timeouts, permission denials, and safety refusals are tracked independently from task pass rates.

## Agent Permission Modes

| Provider | Arm A (`A_standard_shell`) | Arm B (`B_mnai_mcp`, Zero-Shell) |
| :--- | :--- | :--- |
| **Claude Code** | `S1`–`S3`, `NC`: `--permission-mode plan` (read-only). `S4`: `--permission-mode acceptEdits --allowedTools Read,Write,Edit,Glob,Grep,Bash` with fail-closed Claude Code OS sandbox (`sandbox.enabled: true`, `autoAllowBashIfSandboxed: true`, `failIfUnavailable: true`, `allowUnsandboxedCommands: false`) on macOS and on Linux with `bwrap` + `socat`. If OS sandbox support is absent, `S4` Arm A fails closed by default rather than launching unsandboxed Bash (opt out explicitly with `--no-claude-sandbox`, which passes `sandbox.enabled: false`). | `--tools "" --strict-mcp-config --mcp-config <tmp> --allowedTools mcp__mnai` (avoids fresh-install `bypassPermissions` MCP denials; `mnai` runs `--read-only` on `S1`–`S3`/`NC` and `--allow-stage` on `S4`). |
| **Codex CLI** | `--sandbox read-only` (`S1`–`S3`, `NC`) or `--sandbox workspace-write` (`S4`). | `--sandbox read-only --disable shell_tool --disable unified_exec` with `mnai mcp-serve`. |
| **Gemini (`agy`)** | `--mode auto --dangerously-skip-permissions` inside a disposable temp workspace (not read-only). | Zero-shell `PreToolUse` plugin hook blocking shell, write, search, list, subagent, and workspace `read_file` calls (while permitting deferred MCP metadata reads outside the workspace) + `mnai mcp-serve`. |

## Reproducing Locally

Requires `python3`, a built or downloaded `mnai v0.3.0` binary, and whichever CLI agents (`claude`, `codex`, `agy`) you wish to test.

First, verify the offline harness tests, sanitized `v0.3.0` receipts, and live MCP/sandbox preflight:

```sh
# Offline unit tests + sanitized v0.3.0 receipt reconciliation (zero tokens, <1s)
python3 benchmarks/live/test_run_tier2.py -v
python3 benchmarks/live/verify_v030_receipts.py

# Fast live preflight (checks mnai MCP handshake, CLI MCP permissions, hooks, and Claude S4 sandbox)
python3 benchmarks/live/run_tier2.py --bin ./mnai --providers claude --preflight
```

If you prefer **read-only Arm A trials only** (no workspace write permissions on Arm A), pass `--suites S1,S2,S3,NC --providers claude,codex` (note: Gemini `agy` Arm A always runs with `--dangerously-skip-permissions` inside a disposable temp workspace):

```sh
# Read-only Arm A suites only (claude/codex; no Arm A write permissions, quick N=3 check)
python3 benchmarks/live/run_tier2.py \
  --bin ./mnai \
  --suites S1,S2,S3,NC \
  --providers claude,codex \
  --runs 3 \
  --out-dir ./tier2_readonly_out

# Full apples-to-apples suite (S1-S4 + NC, N=10)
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

**Manifest & provenance verification:** Passing `--manifest benchmarks/live/frozen_manifest.json` on `main` fails intentionally because `frozen_manifest.json` pins both the `v0.3.0` tagged runner (`58a9041ccdd38b39...`) and the pre-release Tier 2 binary (`4fe234981a5d0235...`). To verify prompt and fixture parity locally, run `--write-manifest ./my_manifest.json` and compare `prompt_sha256` and `fixture_digests` against `frozen_manifest.json` (or run `python3 benchmarks/live/test_run_tier2.py`). To inspect the exact byte-frozen runner from the published `v0.3.0` pass, check out tag `v0.3.0`. See the [Benchmarks Wiki page](https://github.com/jamese24/mnai/wiki/Benchmarks) for full formatted tables and analysis.

## Harness Errata (2026-12-17)

Tag `v0.3.0` is an immutable release (`mnai.c`, `mnai.h`, tests, release binaries, and frozen manifests/summaries remain unchanged). Post-`v0.3.0` harness and documentation fixes on `main` address fresh-install Claude Code `--allowedTools mcp__mnai` portability, fail-closed Claude `S4` OS sandboxing, `stream-json` tool-call/denial/secret-context telemetry across providers, workspace-scoped `agy` `read_file` hooking, missing-usage aggregation safety, `--preflight`, offline unit tests, and publication of sanitized `v0.3.0` per-trial receipts (`receipts_v0.3.0_*.jsonl`). The next tagged live benchmark publication will ship with `v0.4.0`.
