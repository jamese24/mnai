# Changelog

All notable changes to `mnai` are documented in this file.

The format follows [Keep a Changelog](https://keepachangelog.com/en/1.1.0/), and this project adheres to [Semantic Versioning](https://semver.org/spec/v2.0.0.html) (pre-`1.0.0` minor releases may refine schemas and flags; security fixes are provided on the latest minor line).

---

## [0.8.0] - 2026-12-22

### Added

- **Native In-Process Declarative `calc` Engine (`mnai calc`, MCP `workspace_calc`, `workspace_batch` `op: "calc"`):**
  - Extended the zero-dependency Thompson NFA to a bounded linear-time PikeVM (`MNAI_MAX_REGEX_STATES = 384`, up to 8 capture groups) supporting named captures (`(?P<name>...)` and `(?<name>...)`) and positional captures with zero exponential backtracking.
  - Added a pure, non-Turing-complete expression evaluator (29 allowlisted functions, string method sugar, exact 384-bit integer precision including `*`, `//`, and `%`, strict rejection of dunders/`import`/unknown calls, zero `-lm` dependency) and composable pipeline steps: `grep`, `extract`, `parse_json`, `split`, `where`, `derive`, `set`, `map`, `select`, `distinct`, single/composite multi-key `group` (with exact `mnai` aggregates and `expr as alias`), `sort`, `top`, `limit`, `offset`, `count`, and terminal scalar reductions (`sum`, `avg`, `min`, `max`, `median`, `p1`..`p99`, `percentile`, and `stats` emitting `median`, `p95`, and `p99` with exact integral R-7 endpoints).
  - Enforces strict post-redaction execution (all `lines` and CSV/TSV/DSV/JSON/JSONL `rows` are ANSI-stripped and redacted before any step executes), canonical 19-pattern secret/symlink path denial, zero subprocesses (`proc=none`), zero network (`net=none`), and fail-closed budgets (`100,000` records, `16,384` groups, `2,000,000` expression ops, `8,000,000` regex steps).
- **`workspace_diagnostics` Precision Upgrades:**
  - Added `group_by: "file_line"` (groups by `path:line` without column numbers), `fatal_error` / `non_fatal_error` per-group severity classification and counts (plus `severity: "fatal_error"` and `"non_fatal_error"` filters), locationless linker/driver error parsing, `message_contains` (case-insensitive substring filter), opt-in `include_breakdowns`, and `args.max_bytes` soft capping.
- **Opt-In `--full-mcp` Flag & Tier 1 `B12` Benchmark Group:**
  - Added `--full-mcp` across `mcp-serve`, `mcp-tools`, and `hook --reroute` to opt into the full individual tool surface (`10` read-only / `12` read-write tools including `workspace_calc`), while keeping `--compact-mcp` accepted as a backwards-compatible explicit flag (mutually exclusive with `--full-mcp`).
  - Expanded `tests/test_mnai.py` to `26/26` automated checks and Tier 1 deterministic benchmarks to `B1`–`B12` (`B12_v080_calc_diet_compact_mcp`), covering PikeVM capture + exact group-by + R-7 `stats` (`median`/`p95`/`p99`), 100k-row high-cardinality JSONL reduction, ReDoS capture step-cap clean abstain, output-diet byte ratios (including individual linker diagnostic verification), and default no-flag compact MCP wire budgets.

### Changed

- **Compact `1`/`2`-Tool MCP Surface by Default:**
  - `mcp-serve`, `mcp-tools`, and `hook --reroute` now default to compact mode (`workspace_batch` under `--read-only`, `workspace_batch` + `workspace_stage_edit` under default/`--allow-stage`; wire budgets `<= 2,200 B` RO, `<= 3,000 B` RW, and `<= 8,500 B` `--full-mcp` combined `tools/list` + `instructions`), advertising `calc` first in `initialize.instructions` and `workspace_batch` descriptions.
- **Operation-Aware `3,584 B` Default Soft Output Caps & Output Diet:**
  - `search`, `list`, `diagnostics`, `query` (emitted rows), and `calc` now soft-cap default responses at `3,584 B` (overridable via `args.max_bytes` `256..65536`), with `next_cursor` -> `args.cursor` pagination on `list` and `search` (plus steering hints toward `calc` / `count_only`), and narrowing-pipeline or higher-`max_bytes` guidance on `calc` (and `diagnostics`/`query`), while preserving generous `16–64 KiB` defaults and `sha256` on ranged `read`, `diff`, and `stage_edit`.
  - `workspace_query`: omits raw `rows` whenever `aggregates` or `group_by` are requested (opt-in `include_rows: true`), omits duplicate `histograms` when `groups_sorted` is emitted, omits `sha256`/`columns` outside `schema_only` (opt-in `include_meta: true`), and upgrades internal integer comparisons/accumulations to exact 384-bit precision.
  - `workspace_diagnostics`: makes `summary_only: true` genuinely compact (~350 bytes) and omits unsolicited `by_code`, `by_file`, `distinct_files_by_extension`, and `sha256` unless `include_breakdowns: true`.
  - `workspace_search` & `workspace_list`: omit `snapshot_sha256`, per-entry/hit `sha256`, `"utf8":true`, and zero omission counters by default (opt-in `verbose: true`), and support arbitrary byte-capped cursor offsets (`next_cursor` -> `args.cursor`) on `list`.

---

## [0.7.0] - 2026-12-19

### Added

- **`workspace_diagnostics` v3 (`summary_only`, `group_by`, `min_count`):**
  - Added `--summary-only` / `summary_only` (omits per-group entries while retaining `by_code`, `by_file`, counts, and `unique_groups`/`filtered_out_groups`), `--group-by code|file|location` / `group_by`, and `--min-count N` / `min_count` filtering across CLI, MCP, and `workspace_batch`.
  - Unified MCP, batch, and CLI argument validation with repairable `-32602` / `ERR_ARGS` responses.
  - Preserved `diag_files` `$ref` capture in `workspace_batch` under `summary_only=true` + `min_count`, piping only qualifying files into downstream `read`/`guard_scan` steps.
- **`workspace_query` R-7 Percentiles & Grouped `having`:**
  - Added percentile aggregates (`median(field)` and `p1(field)`..`p99(field)`) using R-7 linear interpolation (exact for integer/exact-integer endpoints; IEEE-754 double interpolation otherwise), finite nonzero subnormal support, shared per-field sorted sample populations, and a bounded `1,048,576`-sample per-aggregate cap.
  - Added grouped `having` filters (`--having F:OP:V` / `having[]`, up to 4 conditions) with exact 128-bit `SUM` and wide integer-vs-double comparisons, omitting pre-filter `histograms` and `rows` so `groups_sorted` reflects post-`having` state consistently.
- **Tier 1 & Tier 2 Verification Expansion:**
  - Expanded `tests/test_mnai.py` to `24/24` checks (`check_24`) and Tier 1 benchmarks to `B1`–`B11` (`B11_v070_diag_v3_percentiles_having`).
  - Extended Tier 2 live benchmarks with lean shell controls (`A_lean_shell`, `A_lean_shell_guarded`), edit lean controls on `S4`/`S5`, warm-prefix multi-turn sessions (`S7_MT1`/`S7_MT2`), and the sibling held-out neutral suite `benchmarks/live/s7_heldout.py` (`X3`/`X5`/`X6`), leaving `s6_neutral.py` and all immutable `v0.3.0`–`v0.6.0` archives untouched.

### Changed

- **Query & Diagnostics Input-Handling Precision:**
  - Finite nonzero subnormal floats are now accepted in query numeric parsing; empty `in: []` filter/having arrays match nothing instead of empty strings; `workspace_diagnostics` requires strictly one of `path` or `source`; and invalid `glob`/`expected_sha256` inputs return repairable `-32602` / `ERR_ARGS` errors.
- **MCP Schema Budget Rebalance:**
  - Rebalanced MCP schema budgets to accommodate `diagnostics` v3, `having`, and `aggregates` object-form (`oneOf: string | object`) schema advertising while preserving strict caps: `default_11 <= 6,600 B` (including 61-char string JSON-RPC IDs), combined (`tools/list` + `initialize.instructions`) `<= 7,000 B`, `compact_2 <= 3,000 B`, and `compact_ro_1 <= 2,200 B`.

---

## [0.6.1] - 2026-12-19

### Security

- **Secret-Boundary & Redaction Precision:**
  - Added Stripe key prefixes (`sk_live_`, `sk_test_`, `rk_live_`, `rk_test_`) across screening and redaction.
  - Narrowed false positives with boundary-safe exceptions for standalone `AKIA`/`sk-`/`sk-XX`, `locales/sk-SK.json`, and handle-verified real `.environments/` directories while preserving strict denial of symlinks, regular files named `.environments`, dotenv files, and `slovAKIA.txt`.
  - Suppressed raw `live_sha256` on hardlinked targets in `stage-status`.
  - Denied secret live files even under `apply --force`.

### Added

- **Crash-Recoverable Multi-File `apply` (`INCOMPLETE_APPLY_TX`):**
  - Upgraded `.mnai-stage/.mnai-tx` to versioned, SHA-256-checksummed `mnai.apply.tx.v2` recording file/artifact identities and exact revision hashes.
  - Added per-target `apply_recovery` classification (`before` / `after` / `conflict` / `ambiguous`) to `stage-status --json`.
  - Added CLI-only `mnai apply --recover` (read-only inspect by default) and explicit `--rollback` / `--resume` with pre-mutation direction persistence, zero-TOCTOU swap/quarantine verification, terminal `COMMITTED`/`ROLLED_BACK` seals preserving post-seal edits on cleanup retry, and fail-closed rejection of legacy v1 journals, tampered journals, concurrent stage transactions, and conflicts.
- **Exact Wide-Integer `SUM()` & CSV/Aggregate Alias Disambiguation:**
  - Replaced 64-bit integer sum fallback with portable unsigned-limb C17 exact integer accumulation (zero `__int128`, zero `-lm`, permutation-independent across all parseable integer tokens, exact canonical decimal JSON output across `[-2^127, 2^127-1]`, and single-rounding IEEE-754 `AVG`).
  - Added deterministic post-redaction CSV duplicate-header disambiguation (`x,x,x__2` -> `x,x__3,x__2`).
  - Enforced strict aggregate alias uniqueness and unambiguous `order_by` resolution.

### Changed

- **MCP Diagnostics Wording & Test/Benchmark Coverage:**
  - Clarified `workspace_diagnostics` description (`by_code,by_file,groups`) while preserving `v0.6.0` schema byte caps.
  - Expanded `tests/test_mnai.py` to `23/23` checks and Tier 1 benchmarks to `B1`–`B10`.

---

## [0.6.0] - 2026-12-18

### Added

- **Heterogeneous `workspace_batch` & CLI `mnai batch` (`1`–`16` ops per call):** Execute mixed read-only workflows (`list`, `search`, `read`, `query`, `diagnostics`, `sanitizer`, `diff`, `guard_scan`) in a single MCP round-trip or CLI invocation (`./mnai batch --json SPEC | --stdin`) with bounded DAG-only `$ref` piping (`reads_from` / `paths_from` over `<id>.files`, `<id>.match_paths`, `<id>.match_ranges`, `<id>.diag_files`, `max_items <= 32`), a shared `4M`-step Thompson NFA regex budget, a `max_bytes >= 256` floor (`<= 256 B` abstains cleanly), and zero-oracle per-op `DENY` on mixed secret batches (hard `-32001 DENY` on all-secret batches, escapes, or symlinks).
  - *Why:* Reduce multi-turn MCP round-trips observed in `v0.5.0` live-agent benchmarks (where `search` -> `read` -> `diff` / `query` sequences inflated turn counts and wall time).
- **Compound transactional `workspace_stage_edit`:** Stage single-file `edits[]` patches or transactional multi-file `files[]` (`1`–`16` files) with inline `include_diff`, atomic `checkpoint` under the same exclusive lock (returning matching top-level and nested `workspace_sha256`), `max_bytes` abstinence (`<= 256 B` leaves `.mnai-stage/` untouched), and a canonical full-stage `stage_receipt` matching `stage-status` and `apply --receipt`.
  - *Why:* Collapse separate `stage` -> `diff` -> `checkpoint` MCP calls into one atomic transaction on edit workflows (`S4`/`S5`).
- **Opt-in `--compact-mcp` (`1`/`2`-tool surface) & `mnai hook --reroute --compact-mcp`:** Expose and permit strictly **1** tool (`workspace_batch`) under `--read-only` (`1,828 B` combined with `instructions`, `-66.27%` vs. `readonly_9`) or **2** tools (`workspace_batch` + `workspace_stage_edit`) under default/`--allow-stage` (`2,967 B` combined, `-55.79%` vs. `default_11`), failing closed with `-32001 DENY` on all unadvertised tools. Updated turnkey profiles in `examples/profiles/` cover Claude Code, Antigravity (`agy`), and Codex CLI.
  - *Why:* Minimize per-request tool-schema overhead while preserving strict fail-closed MCP enforcement.
- **Public Multi-Platform GitHub Actions CI & Community Health Profile (`.github/workflows/ci.yml`, `CONTRIBUTING.md`, `CODE_OF_CONDUCT.md`, `.github/ISSUE_TEMPLATE/`, `.github/PULL_REQUEST_TEMPLATE.md`):** Automated native build, dependency verification, `selftest`, full `22/22` `tests/test_mnai.py`, `ASan+UBSan`, Clang C17/C2x, Tier 2 offline unit tests (`39/39`), and immutable receipt verifiers across `linux-x86_64`, `linux-arm64`, `macos-arm64`, and `windows-x86_64`, plus contributor guidelines, Contributor Covenant v2.1, structured synthetic-only bug report template, PR checklist, and private security advisory redirect.
  - *Why:* Provide public, independently verifiable cross-platform build provenance and complete open-source contributor/security guardrails for every commit and release.

### Security

- **Fixed P0 macOS APFS Unicode case-folding / NFD / HFS+ ignorable secret-path and `.mnai-stage` denylist bypass** *(identified during external security review of `v0.5.0` and patched prior to `v0.6.0` publication)*:
  - On macOS APFS/HFS+ case-insensitive volumes, non-ASCII Unicode spellings that fold to ASCII (such as Latin small letter long s `U+017F` `ſ` -> `s`, Kelvin sign `U+212A` `K` -> `k`, Latin ligatures `U+FB01` `ﬁ` -> `fi` / `U+FB05` `ﬅ` -> `st`, NFC/NFD decomposed characters, and HFS+ ignorable code points such as `U+200B` or `U+00AD`) could resolve on disk to denied secret paths (e.g., `.\u017fsh/config` -> `.ssh/config`) or internal directories (`.mnai-\u017ftage/`) while evading ASCII-only lexical screening.
  - **Two-layer defense-in-depth closure:**
    1. **Cross-platform Layer 1 normalization:** Full folding of all 13 APFS Unicode-to-ASCII case-fold/NFD mappings, a complete `O(1)` 495-entry Unicode NFD ASCII-lead canonical equivalence table plus `U+1E9A`/`U+1E9B` casefold-NFD mappings (verified complete across all 507 qualifying Unicode 17.0 scalars in `U+0080..U+10FFFF`), HFS+/ext4/f2fs ignorable-character stripping, monotonic preservation of raw-segment `id_rsa` denials, alias-invariant path secret-prefix screening (with left-alpha boundary preservation to avoid false positives on ordinary names like `slovakia.txt` or `/srv/nakia/proj`), `.kube//config` & `.kube/./config` normalization, normalized workspace-root paired-name closure (including `.kube/.` and `.docker/sub/..`), and workspace root admission across CLI, MCP, and hook entry points.
    2. **Post-open Layer 2 kernel ground truth:** On macOS (`#ifdef __APPLE__`), post-open `fcntl(fd, F_GETPATH, ...)` verification across file reads, scope normalization, `list`, `stage`/`apply`, `dirfd`-relative `mnai_publish_ex` (`openat`/`renameat`/`linkat`/`unlinkat` eliminating pathname TOCTOU), and `mnai hook` (using `O_EVTONLY | O_NOFOLLOW | O_NONBLOCK` on regular files/directories to prevent FIFO hangs). On Windows (`#ifdef _WIN32`), `GetFinalPathNameByHandleW` handle and nearest-existing-ancestor verification across file reads, `apply`, and `hook`.
  - Expanded regression coverage to **`22/22`** tests (`check_22_v060_unicode_casefold_and_apple_fgetpath`, verified on Python 3.9 and 3.15, `-O2` and `ASan+UBSan`, plus non-Apple POSIX `-Werror` and C2x syntax checks).

### Changed & Methodology

- **Transparent `v0.6.0` benchmark & binary provenance:**
  - Tier 2 `v0.6.0` pilot (`108` trials, `N=3` across `6` suites × `3` providers × `2` zero-shell arms) reused the same-day frozen `v0.5.0-n10` `A_standard_shell` control baseline (`mnai_used=0`, identical host, CLI versions, models, prompts, and fixtures) to keep `N=3` consistent across all providers.
  - Documented the complete 3-stage `darwin-arm64` binary provenance across `RELEASE_NOTES_v0.6.0.md` and `benchmarks/live/README.md`: `e31f0151` (`S1`/`S4`/`S5` pilot) -> `960be15e` (`S3`/`S6_D1`/`S6_L3` pilot after restoring `tools/list` parameter descriptions, cutting MCP errors by `-82.8%`) -> `f3578ed4` (final release adding the two-layer P0 security fix with zero MCP schema, prompt, or output-format changes; full Tier 1 `B1`–`B9`, `22/22` tests, `ASan+UBSan`, and binary forensics re-run on the final binary).
  - Added `S5` resources per observed pass alongside per-attempt medians, explicit 3-way `context_zero_secret` accounting (`observed clean / observed exposed / unknown (null)`), and honest product positioning acknowledging an independent external `v0.5.0` evaluation showing that trimming Claude Code's native tool menu (`claude --tools "Bash,Read"`) explains the raw token saving over default tools whereas `mnai`'s primary advantage is deterministic control and safety.
- **Recovery documentation clarity:** Clarified in `README.md` that `./mnai apply` publishes each staged file via atomic replacement with rollback on handled errors, while an interrupted multi-file apply leaves `INCOMPLETE_APPLY_TX` and fails closed with `ERR_STALE_REVISION` until inspected with `./mnai stage-status --json`.
- **Errata (`v0.5.0` archive note, recorded 2026-12-18):** The `v0.5.0` GitHub release asset `mnai-v0.5.0-darwin-arm64` is `395,304 B`, whereas the binary measured in the immutable `v0.5.0` Tier 1/Tier 2 benchmark archives (`benchmarks/results/v0.5.0-darwin-arm64.json` and `benchmarks/live/README.md`) is `395,288 B` (a 16-byte Mach-O rebuild difference). Frozen `v0.5.0` archives are intentionally left unmodified; this errata is recorded here for audit traceability.

### Known Limitations & Deferred (`v0.6.1` / `v0.7.0`)

- **Inline secret-prefix precision:** Prefix-based scanning (`AKIA`, `sk-`, and path-segment heuristics such as `.environments/`) can still produce false positives on non-secret filenames or strings (e.g., `locales/sk-SK.json`); body-length / entropy and path-boundary refinements are scheduled for `v0.6.1`.
- **Crash-recoverable multi-file `apply`:** An interrupted multi-file `apply` (`INCOMPLETE_APPLY_TX`) fails closed for manual inspection rather than offering hash-verified automated recovery (planned for `v0.6.1`).
- **POSIX hardlinks on read:** Single hard-link count (`st_nlink == 1`) is enforced on `mnai apply`, whereas read-only POSIX operations do not reject pre-existing in-workspace hardlinks.
- **`workspace_query` numeric/header edge cases:** Order-independent 128-bit exact integer sums (preventing permutation-dependent overflow fallback to `double`) and duplicate CSV header / aggregate-alias disambiguation are tracked for `v0.6.1`.
- **Extended benchmark controls:** Explicit `A_lean_shell` / `A_lean_shell_guarded` controls, warm-prefix cache controls, and multi-turn session benchmarks are planned for `v0.7.0`.

---

## [0.5.0] - 2026-12-18

### Added

- **Search v2, Query v2 & Diagnostics v2:** Linear-time bounded Thompson NFA regex (`<= 256` states, `4M`-step budget), brace globs (`**/*.{c,h}`), `list --summary-only`, plain-text `compiler-text-v1` diagnostics (GCC/Clang/MSVC/rustc/Go/tsc/ruff with ANSI stripping prior to redaction), and SQL-style `workspace_query` aggregates (`count(*)`, `sum`, `avg`, `min`, `max`, `count_distinct`) with exact 64-bit integer comparisons and bounded top-K `order_by`.
- **Multi-file transactional `workspace_stage_edit` (`files[]`), operator `apply`/`discard`/`stage-status`:** Crash-safe `.mnai-stage-tx` + `.prev/` rollback, canonical `stage_receipt` verification, and strict CLI-only isolation of `stage-status`/`apply`/`discard`/`hook`.
- **Fast CLI `mnai hook` (`--claude | --agy`, `--guard-only | --reroute`):** `<3 ms` zero-dependency `PreToolUse` JSON guard with fail-closed exit-`0` JSON responses for Antigravity (`agy`).
- **Tier 1 `B8` & Tier 2 `v3` Live Benchmarks (`1,480` trials):** `1,120`-trial `N=10` core + neutral `S6` benchmark suite and `360`-trial `N=5` co-installed Arm C sub-experiment across Claude Code, Codex CLI, and Antigravity (`agy`).

---

## [0.4.0] - 2026-12-17

### Added

- **Optimistic concurrency staging (`--expected-base-sha256`):** Rejects pre-stage drift (`ERR_STALE_REVISION`) and hardens `O_NOFOLLOW` / `st_nlink == 1` checks and closed-oracle redaction (`"sha256": "[REDACTED]"`).
- **Tier 2 `N=10` (`420`-trial) paired live benchmarks** (`S1`–`S5` + `NC`) and Linux `x86_64` Tier 1 results (`B1`–`B7`), plus Windows GCC/Clang POSIX guard portability fix.

---

## [0.3.0] - 2026-12-17

### Added

- **Atomic staged edits & batched tools:** `stage` / `diff` / `checkpoint`, batched `guard --json`, page-1 `search` totals (`total_matches`, `total_occurrences`, `scan_complete`), and `SECURITY.md` with GitHub Immutable Releases verification instructions.
- **Reproducible benchmarks:** Tier 1 deterministic suite (`B1`–`B7`) and frozen Tier 2 `N=10` (`300`-trial + `30`-trial `S4-atomic`) paired live-agent archives.

---

## [0.2.0] - 2026-12-16

### Added

- **Structured `query`, lossless `diagnostics`, and `sanitizer` engines:** Deterministic CSV/TSV/DSV/JSON/JSONL querying, byte-exact `diagnostic-lines-v1` reduction/expansion, and ASan/UBSan/TSan/LSan stack-trace reduction.
- **Hardened stdio MCP server (`mcp-serve`):** JSON-RPC 2.0 `2025-11-25` framing (`64 KiB` cap), streaming 16 MiB workspace operations, and 4-platform ISO C17 release builds (`darwin-arm64`, `linux-arm64`, `linux-x86_64`, `windows-x86_64`).

---

## [0.1.0] - 2026-12-16

### Added

- Initial single-file zero-dependency ISO C17 CLI (`mnai`), Format 1B checksummed container specification (`FORMAT_SPEC.md`, CC0-1.0) and Python 3 reference decoder (`reference_decoder.py`), secret-path guard, and automated test suite (`tests/test_mnai.py`).
