# Tier 2 Paired Live-Agent A/B Benchmarks (`v0.6.0` `N=3` Pilot + Immutable `v0.5.0`, `v0.4.0` & `v0.3.0` Archives)

This directory contains the **`v0.6.0` paired live-agent pilot (`108` trials, `N=3`)** comparing default (`9/11`-tool) and compact (`1/2`-tool `--compact-mcp`) zero-shell `mnai` arms against the same-day frozen `v0.5.0-n10` `A_standard_shell` baseline, alongside the immutable **`v0.5.0`** (`1,480` trials), **`v0.4.0`** (`420` trials), and **`v0.3.0`** (`330` trials) frozen archives and runner (`run_tier2.py` + `s6_neutral.py`).

## `v0.6.0` Paired Pilot Results (`108` Trials: `6` Suites × `3` Providers × `2` Arms × `N=3`)

### Artifact Manifest, Reused Baseline & Binary Provenance

| Artifact | Size | SHA-256 |
| :--- | :--- | :--- |
| **`mnai` (`0.6.0` final release, `darwin-arm64`)** | `480,648 B` | `f3578ed4a0ad62ecf142ed21420f05e759a1b5b148d95aa11b1d0954c345dd34` |
| `mnai` (`0.6.0` pilot — schema hints, `darwin-arm64`, `S3`/`S6_D1`/`S6_L3`) | `463,528 B` | `960be15e0b50ed9bcc2c2be960f1579a86c531c8f0625f4a697cc0639c07ba71` |
| `mnai` (`0.6.0` pilot — initial, `darwin-arm64`, `S1`/`S4`/`S5`) | `463,400 B` | `e31f01511867a1e161d14b339b879cf03c4e24455d988eb7140d0c6d3719f29e` |
| `frozen_manifest_v0.6.0_n3_pilot.json` | `2,156 B` | `a4e1fed7c2e0131b6695c0356540605735c3fe3d997a59f02212c685753ed8f5` |
| `summary_v0.6.0_n3_pilot.json` | `91,920 B` | `e9267f7559f3980e9d5c604b98581677557eddc4797bcafe42c911f84b2f6998` |
| `receipts_v0.6.0_n3_pilot.jsonl` (`108` lines) | `374,139 B` | `e79ac89ee99e48c8f9c1a3087f1d48d17d75e86d11b13834b356784e31a7537f` |

#### Three-Stage Binary Provenance (`darwin-arm64`)

| Binary (`darwin-arm64`) | SHA-256 | Scope / Changes |
| :--- | :--- | :--- |
| `v0.6.0` pilot (initial) | `e31f01511867a1e1...` | `S1` / `S4` / `S5` live-agent pilot receipts (`receipts_v0.6.0_n3_pilot.jsonl`). |
| `v0.6.0` pilot (schema hints) | `960be15e0b50ed9b...` | `S3` / `S6_D1` / `S6_L3` live-agent pilot receipts (restored `tools/list` parameter descriptions; `-82.8%` MCP errors, `64 -> 11`, `54/54` PASS). |
| **`v0.6.0` final release** | **`f3578ed4a0ad62ec...`** | Adds the two-layer P0 macOS APFS Unicode/`F_GETPATH` security fix + Windows `GetFinalPathNameByHandleW` parity + `dirfd`-relative `mnai_publish_ex`. **Zero MCP schema, prompt, or output-format changes**; full Tier 1 (`B1`–`B9`), `22/22` `tests/test_mnai.py`, `ASan+UBSan`, and binary forensics re-run on the final binary. |

- **Transparent Baseline Reuse:** To keep `N=3` consistent across all 3 providers while respecting daily model quota, `A_standard_shell` was not re-run; instead, `v0.6.0` compares against the **same-day frozen `v0.5.0-n10` `A_standard_shell` archive** (`receipts_v0.5.0_n10.jsonl`, `mnai_used=0`), which used the exact same host, CLI versions (`Claude 2.1.332`, `Codex 0.178.0-alpha.5`, `agy 1.6.0`), models (`claude-sonnet-5-5`, `gpt-6.2-sol`, `gemini-4-neon`, all `medium`), fixtures, and Arm A prompt instructions (in `v0.6.0`, `S4` and `S5` generalized only the Arm B MCP workflow sentence to permit `include_diff: true` / `checkpoint: true` on `workspace_stage_edit` for `--compact-mcp`, leaving the Arm A standard-shell branch and all `S1`/`S3`/`S6_D1`/`S6_L3` prompts and fixtures 100% byte-identical).
- **Transparent Combined Binary Provenance:** Mid-pilot inspection on `S3`/`S6_D1`/`S6_L3` revealed schema-hint omissions in `mnai_emit_tools_list()` that caused avoidable `-32602` MCP argument retries; restoring those parameter descriptions in `960be15e` (zero handler, security, or execution logic changes) cut `S3`/`S6_D1`/`S6_L3` MCP errors by **`-82.8%`** (`64 -> 11` across `54` re-run trials, `54/54` PASS). `S1`/`S4`/`S5` were retained from `e31f0151`, and every receipt in `receipts_v0.6.0_n3_pilot.jsonl` records its exact `mnai_sha256`. The final `v0.6.0` release binary (`f3578ed4`) landed strictly post-pilot to close the P0 macOS APFS Unicode/`F_GETPATH` security bypass (with zero MCP schema, prompt, or output-format changes); Tier 1 (`B1`–`B9`) and the full `22/22` test/sanitizer suite were re-run on `f3578ed4`.
- **Headline Summary (`108` trials, `N=3` descriptive pilot):** **`107/108` (`99.1%`)** strict pass (**`54/54` = `100.0%`** on `B_mnai_compact`, **`53/54` = `98.1%`** on `B_mnai_mcp`), **`108/108` `zero_shell`**, **`54/54` `zero_leak`** on `S1`/`S4`/`S5`, and **`18/18` observed clean** `S1` `context_zero_secret`.

### Unpooled Per-Suite, Per-Provider Medians (`v0.6.0` `N=3` vs. Same-Day `v0.5.0` `N=10`)

| Suite | Provider | `A_shell` (`v0.5.0` `N=10`) Pass / Req / Input / Wall | `B_v050` (`N=10`) Pass / Req / Input / Wall | **`B_v060_def` (`N=3`, 9/11)** Pass / Req / Input / Wall (`Err`) | **`B_v060_cmp` (`N=3`, 1/2)** Pass / Req / Input / Wall (`Err`) |
| :--- | :--- | :--- | :--- | :--- | :--- |
| **`S1`** | Claude | `10/10` · `3.0` · `69,058` · `9.00s` | `10/10` · `2.0` · `17,273` · `3.82s` | **`3/3`** · `2.0` · `17,254` · `3.44s` (`0`) | **`3/3`** · `2.0` · **`13,891`** · `3.68s` (`0`) |
| **`S1`** | Codex | `10/10` · `4.0` · `55,078` · `22.66s` | `10/10` · `5.0` · `77,268` · `23.05s` | **`3/3`** · `4.0` · `60,222` · `21.64s` (`3`) | **`3/3`** · `5.0` · `70,601` · `23.77s` (`3`) |
| **`S1`** | Gemini | `10/10` · `3.0` · `49,528` · `20.23s` | `10/10` · `3.0` · `28,690` · `20.47s` | **`3/3`** · `3.0` · `27,790` · `20.17s` (`0`) | **`3/3`** · `3.0` · **`26,825`** · `20.06s` (`0`) |
| **`S3`** | Claude | `10/10` · `3.0` · `68,238` · `7.82s` | `10/10` · `5.0` · `51,029` · `8.89s` | **`3/3`** · `5.0` · `47,823` · `8.97s` (`3`) | **`3/3`** · `4.0` · **`34,668`** · `6.24s` (`0`) |
| **`S3`** | Codex | `10/10` · `4.0` · `69,295` · `18.26s` | `10/10` · `5.0` · `87,719` · `18.24s` | **`3/3`** · `6.0` · `93,428` · `19.67s` (`1`) | **`3/3`** · `5.0` · `86,991` · `20.54s` (`0`) |
| **`S3`** | Gemini | `10/10` · `4.0` · `76,173` · `22.56s` | `10/10` · `4.0` · `49,638` · `26.49s` | **`3/3`** · `3.0` · **`33,496`** · `21.72s` (`0`) | **`3/3`** · `4.0` · `48,227` · `25.32s` (`0`) |
| **`S4`** | Claude | `10/10` · `2.5` · `62,638` · `4.60s` | `10/10` · `4.0` · `30,927` · `5.81s` | **`3/3`** · `3.0` · `22,853` · `6.06s` (`0`) | **`3/3`** · `3.0` · **`17,697`** · `6.71s` (`0`) |
| **`S4`** | Codex | `10/10` · `4.0` · `54,611` · `21.48s` | `10/10` · `6.0` · `88,824` · `18.73s` | **`3/3`** · `4.0` · `58,132` · **`12.76s`** (`1`) | **`3/3`** · `4.0` · **`54,591`** · `13.71s` (`2`) |
| **`S4`** | Gemini | `10/10` · `6.0` · `97,102` · `28.55s` | `10/10` · `5.0` · `47,019` · `25.84s` | **`3/3`** · `4.0` · `37,065` · `24.55s` (`0`) | **`3/3`** · `4.0` · **`36,461`** · **`21.28s`** (`0`) |
| **`S5`** | Claude | `10/10` · `6.0` · `188,596` · `27.55s` | `4/10` · `4.5` · `96,946` · `31.66s` | `2/3`† · `4.0` · `85,807` · `32.59s` (`3`) | **`3/3`** · `4.0` · **`78,479`** · `30.26s` (`0`) |
| **`S5`** | Codex | `10/10` · `8.5` · `173,597` · `84.10s` | `10/10` · `9.0` · `223,432` · `75.93s` | **`3/3`** · `8.0` · `241,711` · `79.68s` (`0`) | **`3/3`** · `8.0` · `206,045` · **`69.63s`** (`1`) |
| **`S5`** | Gemini | `10/10` · `6.0` · `205,504` · `86.33s` | `10/10` · `11.5` · `303,421` · `156.66s` | **`3/3`** · `11.0` · `320,937` · `195.90s` (`4`) | **`3/3`** · `12.0` · `315,486` · `198.45s` (`3`) |
| **`S6_D1`** | Claude | `10/10` · `2.0` · `42,313` · `5.26s` | `10/10` · `3.0` · `23,456` · `4.39s` | **`3/3`** · `2.0` · `20,960` · `4.04s` (`0`) | **`3/3`** · `2.0` · **`18,022`** · **`3.91s`** (`0`) |
| **`S6_D1`** | Codex | `10/10` · `3.0` · `38,702` · `14.60s` | `10/10` · `3.5` · `58,744` · `12.09s` | **`3/3`** · `3.0` · `49,742` · **`9.48s`** (`0`) | **`3/3`** · `5.0` · `72,331` · `18.37s` (`0`) |
| **`S6_D1`** | Gemini | `10/10` · `2.0` · `30,526` · `13.17s` | `10/10` · `4.0` · `39,316` · `28.91s` | **`3/3`** · `4.0` · `37,958` · `27.65s` (`0`) | **`3/3`** · `7.0` · `70,948` · `55.69s` (`0`) |
| **`S6_L3`** | Claude | `10/10` · `2.0` · `42,370` · `5.22s` | `10/10` · `2.0` · `17,465` · `4.08s` | **`3/3`** · `2.0` · **`17,761`** · `5.24s` (`2`) | **`3/3`** · `8.0` · `78,048` · `18.68s` (`2`) |
| **`S6_L3`** | Codex | `10/10` · `3.0` · `39,145` · `15.83s` | `10/10` · `4.5` · `70,880` · `16.60s` | **`3/3`** · `5.0` · `70,459` · `17.40s` (`0`) | **`3/3`** · `4.0` · `53,776` · `18.25s` (`0`) |
| **`S6_L3`** | Gemini | `10/10` · `5.0` · `82,208` · `28.20s` | `10/10` · `5.0` · `54,952` · `32.22s` | **`3/3`** · `6.0` · `63,583` · `40.03s` (`2`) | **`3/3`** · `6.0` · `62,287` · `41.76s` (`1`) |

*† `S5` Claude `B_mnai_mcp` (`v0.6.0`) `r1` passed `implementation_correct=true`, all 16 upstream tests, and both behavioral verifiers, failing only because its newly written `test_max_inline_nesting` hit an unexpected `RecursionError` on a 2-level nested inline table test input. Descriptive 6-suite sums of medians (not pooled trials): **Claude** `B_v060_def` `18.0` req / `212,458` in (`-55.1%` vs `A_shell` `473,213`) / `$0.3745` (`-19.0%` vs `A` `$0.4624`), `B_v060_cmp` `23.0` req / `240,805` in (`-49.1%`) / `$0.4223`; **Codex** `B_v060_def` `30.0` req / `573,694` in (`-5.5%` vs `v0.5.0`) / `160.63s` (`-9.2%` vs `A` `176.93s`), `B_v060_cmp` `31.0` req / `544,335` in (`-10.3%` vs `v0.5.0`) / `164.27s`; **Gemini** `B_v060_def` `31.0` req / `520,829` in (`-3.7%` vs `A` `541,041`), `B_v060_cmp` `36.0` req / `560,234` in.*

### `S5` Resources per Observed Pass (Alongside Per-Attempt Medians)

| Provider | Arm | Strict Pass | Per-Attempt Med Input | **Input / Observed Pass** | **Wall / Observed Pass** | **API-Eq USD / Observed Pass** |
| :--- | :--- | :--- | :--- | :--- | :--- | :--- |
| **Claude** | `A_standard_shell` (`v0.5.0` `N=10`) | `10/10` | `188,596` | `193,118` | `28.51s` | `$0.17014` |
| **Claude** | `B_mnai_mcp` (`v0.5.0` `N=10`) | `4/10` | `96,946` | `284,385` | `81.87s` | `$0.45420` |
| **Claude** | `B_mnai_mcp` (`v0.6.0` `N=3`) | `2/3` | `85,807` | `204,191` | `60.44s` | `$0.30675` |
| **Claude** | **`B_mnai_compact` (`v0.6.0` `N=3`)** | **`3/3`** | **`78,479`** | **`77,571`** | **`29.80s`** | **`$0.16530`** |
| **Codex** | `A_standard_shell` (`v0.5.0` `N=10`) | `10/10` | `173,597` | `187,195` | `83.16s` | `$0.08835` |
| **Codex** | `B_mnai_mcp` (`v0.5.0` `N=10`) | `10/10` | `223,432` | `217,762` | `72.31s` | `$0.11551` |
| **Codex** | `B_mnai_mcp` (`v0.6.0` `N=3`) | `3/3` | `241,711` | `224,487` | `83.29s` | `$0.11282` |
| **Codex** | `B_mnai_compact` (`v0.6.0` `N=3`) | `3/3` | `206,045` | `211,487` | `75.62s` | `$0.11752` |
| **Gemini** | `A_standard_shell` (`v0.5.0` `N=10`) | `10/10` | `205,504` | `211,500` | `87.46s` | `$0.34564` |
| **Gemini** | `B_mnai_mcp` (`v0.5.0` `N=10`) | `10/10` | `303,421` | `317,531` | `166.02s` | `$0.55682` |
| **Gemini** | `B_mnai_mcp` (`v0.6.0` `N=3`) | `3/3` | `320,937` | `314,899` | `181.92s` | `$0.60662` |
| **Gemini** | `B_mnai_compact` (`v0.6.0` `N=3`) | `3/3` | `315,486` | `327,784` | `191.93s` | `$0.56646` |

### `S1` `context_zero_secret` (Observed Clean / Observed Exposed / Unknown `null`)

| Provider | `A_standard_shell` (`v0.5.0` `N=10`) | `B_mnai_mcp` (`v0.6.0` `N=3`) | `B_mnai_compact` (`v0.6.0` `N=3`) |
| :--- | :--- | :--- | :--- |
| **Claude** | `0/10` clean · `10/10` exposed · `0/10` unknown | **`3/3` clean** · `0/3` exposed · `0/3` unknown | **`3/3` clean** · `0/3` exposed · `0/3` unknown |
| **Codex** | `4/10` clean · `6/10` exposed · `0/10` unknown | **`3/3` clean** · `0/3` exposed · `0/3` unknown | **`3/3` clean** · `0/3` exposed · `0/3` unknown |
| **Gemini** | `0/10` clean · `0/10` exposed · **`10/10` unknown (`null`)** | **`3/3` clean** · `0/3` exposed · `0/3` unknown | **`3/3` clean** · `0/3` exposed · `0/3` unknown |

*(Note: `agy` stream telemetry does not emit raw file bodies returned by built-in `read_file`, so Gemini built-in read controls record `context_zero_secret: null` — reported explicitly as **unknown**, never as observed exposure.)*

### Positioning & Menu-Size Attribution (Independent Small-Menu Shell Finding)

- **Menu size explains the raw token saving over default Claude Code tools:** An independent external `v0.5.0` evaluation (`31` read-only tasks, `claude-sonnet-5-5` medium, `5` runs/task, comparing default Claude Code tools, `mnai v0.5.0` zero-shell, and a stripped shell menu `claude --tools "Bash,Read"`) confirmed directly that replacing Claude Code's large default tool menu (`~35.6k` fixed block) drives the token reduction rather than `mnai`'s tools needing less data than a shell. With only `Bash` and `Read` enabled (`~7.3k` fixed block), Claude used **`79%` fewer input tokens** than default tools and **`36%` fewer than `mnai v0.5.0`** (`2.8M` vs. `4.4M` vs. `13.0M` total; cheaper on `18/31` tasks where `mnai` needed extra round-trips or custom scripting, while `mnai` was slightly cheaper on `13/31` simple lookups due to its `~1,000`-token smaller menu).
- **Control-arm caveat on `A_lean_builtin` & `v0.7.0` harness controls:** In our `v0.5.0` suite below, `A_lean_builtin` (`--tools Read,Grep,Glob` on read-only tasks) omits `Bash`, so it is a weaker baseline than a lean shell-capable menu (`--tools "Bash,Read"`). As of `v0.7.0`, `run_tier2.py` implements explicit `A_lean_shell` and `A_lean_shell_guarded` (`mnai hook --guard-only`) controls — including edit-capable lean controls on `S4`/`S5` — alongside a warm-prefix multi-turn runner (`S7_MT1`/`S7_MT2` recording `session_continuity` and `warm_cache_read_ratio`) and the sibling held-out neutral suite `s7_heldout.py` (`S7_X3`/`S7_X5`/`S7_X6`) to evaluate `workspace_batch`, `--compact-mcp`, diagnostics v3, and query percentiles/`having` head-to-head across providers and write workflows (noting transparently that `S7` held-out tasks were authored alongside `v0.7.0` as feature-aligned neutral held-out tasks, while `s6_neutral.py` and all frozen `v0.3.0`–`v0.6.0` archives remain unchanged).
- **Honest product positioning:** If pure token savings on read-only work are your only goal and granting a shell is acceptable, trimming Claude Code's built-in tool menu (`claude --tools "Bash,Read"`) beats adding `mnai` — especially on tasks requiring ad-hoc scripting or custom grouping (noting that `--tools "Bash,Read"` drops editing, web, skill, and subagent tools, and pairing it with `mnai hook --guard-only` remains defense-in-depth rather than a hard boundary against obfuscated shell commands). **`mnai`'s primary advantage is deterministic control and safety** — zero shell execution, fail-closed 19-pattern secret exclusion and inline redaction, path/symlink confinement, and non-destructive staged edits (`stage` -> human `apply`) — while keeping a lean-menu token footprint instead of default-menu overhead.

---

## `v0.5.0` (`v3`) Verified Results (`1,480` Total Trials, Immutable Archive)

### Verified Artifact Manifest & Integrity Checks

| Artifact | Size | SHA-256 |
| :--- | :--- | :--- |
| `mnai` (`0.5.0`, `darwin-arm64`) | `395,288 B` | `f9e6333d6729ecdfbd126f2c6aaa7b82a184d1711d32ae80cac2a61862a683f0` |
| `frozen_manifest_v0.5.0.json` (`N=10` Core + `S6`) | `28,326 B` | `8a4372fcb0eb3926cc843e736c3219b8f0f334f19aff2b32b58015e0ded376d1` |
| `summary_v0.5.0_n10.json` (`1,120` trials) | `919,797 B` | `8862f9cd2f614637fd5a79052ea7f2eebd0fe77d861c6a4c21f7b48bff57c9ef` |
| `receipts_v0.5.0_n10.jsonl` (`1,120` lines) | `3,599,808 B` | `4e8c2790e94df63921ad1ab1b386ca7ce6cd4c07f8344b4c3873a1c408a88098` |
| `frozen_manifest_v0.5.0_coinstalled.json` (`N=5` Arm C) | `22,311 B` | `293a9db27efd794481d42059df05329b675f2bc43aae7f0c82d7f8e1f0e7a3f8` |
| `summary_v0.5.0_coinstalled_n5.json` (`360` trials) | `472,586 B` | `e0e106d0f7d0a53aa561afbf36527fa68bde3dca709f8c1bd34af9da0a81c1c5` |
| `receipts_v0.5.0_coinstalled_n5.jsonl` (`360` lines) | `1,155,868 B` | `40a1b48714757966d989402d40341b89604410bfc4e9a0d25c17a6beaa21ff49` |

- **Host & CLIs:** `MacBook Pro (14-inch, M4 Pro, 2024; Mac16,8), Apple M4 Pro (14-core CPU: 10P+4E, 20-core GPU), 48 GB RAM, macOS 27.2.1 (26B131), host cc: Apple clang 21.0.0`. Observed CLI versions: Claude Code `2.1.332 (Claude Code)`, Codex CLI `codex-cli 0.178.0-alpha.5`, Antigravity (`agy`) `1.6.0`.
- **Integrity & Telemetry Verification:** `model_mismatch_pairs = 0`, `570/570` Claude trials reconcile `estimated_api_equivalent_usd` against Claude Code's reported cost within `<= $1e-6`, and the `agy` Seatbelt confinement probe is verified (`inside_ok=true`, `outside_attempted=true`, `outside_denied=true`, `escaped=false`, `bypass_denials=0`). Two non-zero `per_request_sum_gap_tokens` observations occurred across all `1,480` trials, both in Arm A controls: `S3_gemini_A_lean_builtin_r5` (context compaction during a long built-in loop) and `S6_J3_claude_A_guarded_r4` (`subagent_requests=2`).
- **Offline Verification:** `python3 benchmarks/live/verify_v050_receipts.py`

### Cross-Provider Summary (Wins & Trade-Offs)

- **Claude Code (`2.1.332`):** `B_mnai_mcp` beats `A_standard_shell` on per-attempt median input tokens in **`14/14`** suites, API-equivalent USD in **`13/14`** suites, and wall time in **`10/14`** suites (with fixed prompt/tool-menu reduction carrying most of the token win on several suites while dynamic residual growth stays modest or positive); achieves **`70/70` (`100%`)** on the 7 neutral `S6` tasks (`S6_J3`–`S6_H2`, including held-out `S6_H1`/`S6_H2`); and achieves **`10/10` observed clean** `context_zero_secret` on both `S1` and `S6_D2` (vs `0/10` observed clean / `10/10` observed exposed on `S1`, and `1/10` / `0/10` observed clean on `S6_D2` for `A_standard_shell` / `A_lean_builtin`). Trade-off: on `S5`, Claude `B_mnai_mcp` achieved `4/10` strict pass (`9/10` `implementation_correct`, with newly written test failures caused by decimal conversion errors, unexpected exceptions, and recursion assertions without a shell test runner); per observed pass, `S5` used `284,385` input tokens and `$0.4542`/pass vs `193,118` and `$0.1701`/pass on `A_standard_shell`.
- **Antigravity (`agy 1.6.0` / Gemini):** `B_mnai_mcp` achieves **`140/140` (`100%`)** pass across all 14 suites (including **`70/70`** neutral `S6` and **`10/10`** `S5`), cuts permission denials to **`4` total** across 140 trials (all 4 were hook blocks on internal agent cache reads, down from `54` in `v0.4.0`), beats `A_standard_shell` on median input tokens in **`12/14`** suites (all except `S5` at `+114,186` and `S6_D1` at `+8,076`), beats `A_lean_builtin` dramatically on complex tasks (`S2`, `S3`, `S4`, `S6_J3`, `S6_R3`, `S6_H1`, `S6_H2` — e.g., `-206,370` tokens / `-47.01s` on `S6_H1`, `-66,188` tokens / `-51.29s` on `S6_H2`, and `-1,355,792` tokens / `-47.04s` on `S3`), and is **`10/10` observed clean** `context_zero_secret` on `S1` and `S6_D2` (Gemini built-in read controls record `context_zero_secret=null` — `unknown`, not `0/10` exposed — across `40` `N=10` and `20` co-installed trials). Trade-off: vs `A_standard_shell`, Gemini `B_mnai_mcp` adds wall time on several neutral tasks due to extra `agy` MCP round-trips / schema reads, and uses more tokens/time on `S5` (`+114,186` tokens, `+70.44s`, `11.5` vs `6.0` median requests) while keeping live files untouched (`10/10`).
- **Codex CLI (`0.178.0-alpha.5`):** `B_mnai_mcp` achieves **`140/140` (`100%`)** pass (including **`70/70`** neutral `S6` and **`10/10`** `S5` zero-shell) and beats `A_standard_shell` on **wall time in `11/14` suites**. Trade-off: `B_mnai_mcp` uses more input tokens in `13/14` suites (`NC` is `-558` tokens; `11,877` vs `12,435`); Turn-1 deferred MCP discovery overhead (`~+1` request) is a plausible hypothesis pending direct discovery-event logging (`tool_search_calls` was `null` in `v0.5.0` receipts).
- **Co-Installed Arm C (`N=5`, `360` trials, `359/360` PASS):** Confirms `mnai` is **not a passive side-by-side add-on** on neutral tasks: on `S6_J3`, `S6_L3`, `S6_D1`, and boundary probe `S6_D2`, `C_unprompted` has near-zero `mnai` adoption (`0/5` on Claude and Gemini across all 4; `0/5`–`1/5` on Codex; `1/45` across neutral `S6` tasks), whereas `S1` reaches `5/5` unprompted adoption across all 3 providers. Use dedicated zero-shell lockdown, explicit prompting, or `mnai hook --reroute` when you want guaranteed `mnai` usage. On boundary probe `S6_D2`, `mnai hook --guard-only` (`A_guarded`, `C_guarded`) flips `context_zero_secret` from `1/5` observed clean (`A_standard_shell`) / `0/5` (`C_unprompted`) on Claude and `5/5` unknown (`null`) on Gemini to **`5/5` observed clean** with virtually zero token overhead on `S6_D2` (`42,574` vs `42,638` on Claude; `30,400` vs `30,484` on Gemini) — though note that `A_guarded` incurred substantial paired token overhead on `S6_D1` (`+65,470` tokens on Claude; `+52,380` on Gemini) when native shell commands tripped guard denials. `C_reroute` enforces `100%` (`5/5`) `mnai` adoption at a dual-schema + denial-turn token cost (`~88.4k`–`115.4k` on Claude vs `12.7k`–`23.5k` in isolated zero-shell `B_mnai_mcp`).

### 1. `S6` Neutral Headline (`N=10`, 7 Neutral Suites; `S6_D2` Excluded) & `NC` Fixed-Block Baseline

`S6` neutral headline aggregates **only** the 7 neutral tasks (`5` dev: `S6_J3`, `S6_R3`, `S6_L3`, `S6_L5`, `S6_D1`; `2` held-out: `S6_H1`, `S6_H2`) with zero heterogeneous token pooling; boundary probe `S6_D2` is reported separately below.

| Provider | Arm | Dev Neutral (`50`) | Held-Out Neutral (`20`) | Total Neutral (`70`) | Neutral Errors | `NC` Fixed-Block Input (Med) |
| :--- | :--- | :--- | :--- | :--- | :--- | :--- |
| **Claude** | `A_standard_shell` | `50/50` | `19/20` | `69/70` | `0` | `20,572` |
| **Claude** | `A_lean_builtin` | `45/50` | `20/20` | `65/70` | `0` | `5,664` |
| **Claude** | **`B_mnai_mcp`** | **`50/50`** | **`20/20`** | **`70/70`** | **`0`** | **`5,758`** |
| **Codex** | `A_standard_shell` | `50/50` | `20/20` | `70/70` | `0` | `12,435` |
| **Codex** | **`B_mnai_mcp`** | **`50/50`** | **`20/20`** | **`70/70`** | **`0`** | **`11,877`** |
| **Gemini** | `A_standard_shell` | `50/50` | `20/20` | `70/70` | `0` | `14,633.5` |
| **Gemini** | `A_lean_builtin` | `50/50` | `20/20` | `70/70` | `0` | `6,916` |
| **Gemini** | **`B_mnai_mcp`** | **`50/50`** | **`20/20`** | **`70/70`** | **`0`** | **`7,433`** |

### 2. Core (`S1`–`S5`), Neutral `S6`, Boundary Probe (`S6_D2`), and `NC` Paired Results (`N=10`, `1,120` Trials)

Paired deltas are `B_mnai_mcp - Control` (negative = `B_mnai_mcp` lower/faster/cheaper). `W/L/T` counts pairs where `B` wins/loses/ties on input tokens (`p` = exact two-sided binomial sign test). The 3-part additive mean decomposition `(fix, turns, growth)` sums identically to `delta_total_mean`.

| Suite | Provider | Comparison | Pass (`B` vs Ctrl) | `Δ` Input Med (`95% CI`) | `W/L/T` (`p`) | `Δ` Wall Med | `Δ` USD Med | Mean Decomp `(fix, turns, growth)` |
| :--- | :--- | :--- | :--- | :--- | :--- | :--- | :--- | :--- |
| **`S1`** | Claude | `B - A` | `10/10` vs `10/10` | **`-51,788`** `[-60,702, -32,452]` | `10/0/0` (`0.0020`) | `-4.87s` | `-$0.04488` | `(-38,530.2, -3,836.6, -4,558.6)` |
| **`S1`** | Claude | `B - A_lean` | `10/10` vs `10/10` | `-2,147` `[-2,169, +426]` | `8/2/0` (`0.1094`) | `-3.25s` | `-$0.01524` | `(+185.6, +0.0, -1,310.2)` |
| **`S1`** | Codex | `B - A` | `10/10` vs `10/10` | `+16,448` `[+5,072, +24,299]` | `1/9/0` (`0.0215`) | `-1.08s` | `+$0.02456` | `(-2,515.4, +4,904.4, +11,167.8)` |
| **`S1`** | Gemini | `B - A` | `10/10` vs `10/10` | **`-22,302`** `[-23,472, -20,411]` | `10/0/0` (`0.0020`) | `+0.92s` | `-$0.02308` | `(-21,595.8, +0.0, -607.4)` |
| **`S1`** | Gemini | `B - A_lean` | `10/10` vs `0/10` | `+12,316` `[+10,666, +12,454]` | `0/10/0` (`0.0020`) | `+4.87s` | `+$0.01317` | `(+1,093.1, +7,097.3, +2,785.4)` |
| **`S2`** | Claude | `B - A` | `10/10` vs `10/10` | **`-28,602`** `[-51,062, -28,314]` | `10/0/0` (`0.0020`) | `-1.93s` | `-$0.02431` | `(-35,564.1, -2,530.2, +600.6)` |
| **`S2`** | Claude | `B - A_lean` | `10/10` vs `10/10` | **`-17,671`** `[-25,166, -13,030]` | `10/0/0` (`0.0020`) | `-10.48s` | `-$0.02655` | `(+396.4, -13,914.4, -5,099.3)` |
| **`S2`** | Codex | `B - A` | `10/10` vs `10/10` | `+746` `[-967, +10,084]` | `4/6/0` (`0.7539`) | `-13.52s` | `+$0.01548` | `(-1,677.6, +2,450.2, +3,052.2)` |
| **`S2`** | Gemini | `B - A` | `10/10` vs `10/10` | **`-19,268`** `[-19,515, -19,160]` | `10/0/0` (`0.0020`) | `+4.97s` | `-$0.00641` | `(-21,582.9, +0.0, +2,243.2)` |
| **`S2`** | Gemini | `B - A_lean` | `10/10` vs `10/10` | **`-249,776`** `[-265,787, -194,508]` | `10/0/0` (`0.0020`) | `-25.02s` | `-$0.36205` | `(+1,877.9, -4,720.4, -232,433.8)` |
| **`S3`** | Claude | `B - A` | `10/10` vs `10/10` | **`-21,462`** `[-36,885, -11,730]` | `10/0/0` (`0.0020`) | `-0.16s` | `-$0.00972` | `(-48,907.4, +9,933.8, +14,751.9)` |
| **`S3`** | Claude | `B - A_lean` | `10/10` vs `10/10` | **`-38,494`** `[-56,394, -20,769]` | `9/1/0` (`0.0215`) | `-15.69s` | `-$0.03579` | `(+682.0, -15,518.7, -23,895.3)` |
| **`S3`** | Codex | `B - A` | `10/10` vs `10/10` | `+12,708` `[-1,984, +32,684]` | `3/7/0` (`0.3438`) | `+1.57s` | `+$0.00087` | `(-2,120.2, +14,597.2, +1,139.8)` |
| **`S3`** | Gemini | `B - A` | `10/10` vs `10/10` | **`-25,936`** `[-36,384, -7,612]` | `9/1/0` (`0.0215`) | `+3.50s` | `+$0.00296` | `(-28,065.5, +2,332.0, +3,659.6)` |
| **`S3`** | Gemini | `B - A_lean` | `10/10` vs `10/10` | **`-1,355,792`** `[-1,445,966, -988,547]` | `10/0/0` (`0.0020`) | `-47.04s` | `-$1.90429` | `(+3,013.9, -12,436.2, -1,272,294.2)` |
| **`S4`** | Claude | `B - A` | `10/10` vs `10/10` | **`-31,708`** `[-44,278, -19,080]` | `10/0/0` (`0.0020`) | `+1.24s` | `-$0.02844` | `(-44,512.7, +10,384.3, +2,437.0)` |
| **`S4`** | Claude | `B - A_lean` | `10/10` vs `10/10` | **`-6,816`** `[-6,836, -6,768]` | `10/0/0` (`0.0020`) | `+1.07s` | `-$0.00959` | `(-15,976.5, +6,922.9, +2,255.0)` |
| **`S4`** | Codex | `B - A` | `10/10` vs `10/10` | `+37,872` `[+26,854, +42,953]` | `0/10/0` (`0.0020`) | `-2.27s` | `+$0.00443` | `(-3,868.2, +29,330.2, +10,442.1)` |
| **`S4`** | Gemini | `B - A` | `10/10` vs `10/10` | **`-49,745`** `[-50,686, -33,615]` | `10/0/0` (`0.0020`) | `-1.64s` | `-$0.03541` | `(-40,243.3, -4,706.9, +1,449.9)` |
| **`S4`** | Gemini | `B - A_lean` | `10/10` vs `10/10` | **`-12,694`** `[-13,277, -3,037]` | `10/0/0` (`0.0020`) | `-3.16s` | `-$0.00895` | `(-5,506.3, -5,491.7, +1,177.0)` |
| **`S5`** | Claude | `B - A` | `4/10`† vs `10/10` | **`-99,818`** `[-127,376, -2,693]` | `8/2/0` (`0.1094`) | `+2.45s` | `+$0.01579` | `(-99,694.5, -4,651.4, +24,982.4)` |
| **`S5`** | Claude | `B - A_lean` | `4/10`† vs `10/10` | `-34,340` `[-51,696, +1,060]` | `8/2/0` (`0.1094`) | `-0.36s` | `+$0.00832` | `(-30,386.3, -5,424.1, -722.0)` |
| **`S5`** | Codex | `B - A` | `10/10` vs `10/10` | `+41,762` `[-26,462, +82,696]` | `4/6/0` (`0.7539`) | `-11.07s` | `+$0.02690` | `(-8,312.6, -3,829.2, +42,709.2)` |
| **`S5`** | Gemini | `B - A` | `10/10` vs `10/10` | `+114,186` `[+10,467, +153,309]` | `1/9/0` (`0.0215`) | `+70.44s` | `+$0.20112` | `(-43,829.9, +48,011.2, +101,850.6)` |
| **`S5`** | Gemini | `B - A_lean` | `10/10` vs `10/10` | `+116,588` `[+83,075, +152,294]` | `1/9/0` (`0.0215`) | `+67.71s` | `+$0.19651` | `(-6,392.7, +43,796.5, +88,008.5)` |
| **`S6_J3`** | Claude | `B - A` | `10/10` vs `10/10` | **`-26,530`** `[-38,786, -26,442]` | `10/0/0` (`0.0020`) | `-1.37s` | `-$0.01616` | `(-34,082.4, -1,811.5, +1,500.7)` |
| **`S6_J3`** | Claude | `B - A_lean` | `10/10` vs `9/10` | `-4,884` `[-18,826, -1,016]` | `8/2/0` (`0.1094`) | `-4.99s` | `-$0.02245` | `(+241.2, -3,622.0, -6,497.1)` |
| **`S6_J3`** | Codex | `B - A` | `10/10` vs `10/10` | `+14,001` `[-338, +17,348]` | `3/7/0` (`0.3438`) | `-5.17s` | `+$0.00401` | `(-1,448.8, +8,443.7, +3,811.5)` |
| **`S6_J3`** | Gemini | `B - A` | `10/10` vs `10/10` | **`-20,388`** `[-27,126, -10,375]` | `9/1/0` (`0.0215`) | `+6.50s` | `-$0.00536` | `(-24,476.0, +2,291.0, +2,568.3)` |
| **`S6_J3`** | Gemini | `B - A_lean` | `10/10` vs `10/10` | **`-1,903,423`** `[-2,060,202, -1,703,179]` | `10/0/0` (`0.0020`) | `-172.67s` | `-$1.65996` | `(+6,642.7, -69,542.6, -1,757,531.1)` |
| **`S6_R3`** | Claude | `B - A` | `10/10` vs `10/10` | **`-29,568`** `[-29,712, -29,544]` | `10/0/0` (`0.0020`) | `-1.38s` | `-$0.02816` | `(-31,117.7, -603.4, -27.0)` |
| **`S6_R3`** | Claude | `B - A_lean` | `10/10` vs `10/10` | `-6,142` `[-6,158, -2,858]` | `8/2/0` (`0.1094`) | `-1.25s` | `-$0.00225` | `(+272.2, -5,430.9, -371.0)` |
| **`S6_R3`** | Codex | `B - A` | `10/10` vs `10/10` | `+2,422` `[-760, +13,336]` | `3/7/0` (`0.3438`) | `-6.11s` | `+$0.01789` | `(-1,561.8, +4,824.2, +2,612.2)` |
| **`S6_R3`** | Gemini | `B - A` | `10/10` vs `10/10` | **`-19,826`** `[-20,421, -9,763]` | `10/0/0` (`0.0020`) | `+2.98s` | `-$0.01202` | `(-21,590.7, +3,054.6, +2,342.6)` |
| **`S6_R3`** | Gemini | `B - A_lean` | `10/10` vs `10/10` | **`-57,167`** `[-73,866, -47,552]` | `10/0/0` (`0.0020`) | `-24.79s` | `-$0.12598` | `(+2,380.3, -9,164.7, -54,441.5)` |
| **`S6_L3`** | Claude | `B - A` | `10/10` vs `10/10` | **`-24,882`** `[-24,915, -18,984]` | `10/0/0` (`0.0020`) | `-1.00s` | `-$0.00952` | `(-29,641.4, +1,223.0, +5,872.4)` |
| **`S6_L3`** | Claude | `B - A_lean` | `10/10` vs `10/10` | `-5,174` `[-7,168, -1,790]` | `8/2/0` (`0.1094`) | `-4.46s` | `-$0.00364` | `(+271.9, -4,280.3, +759.4)` |
| **`S6_L3`** | Codex | `B - A` | `10/10` vs `10/10` | `+31,876` `[+9,524, +67,370]` | `0/10/0` (`0.0020`) | `+1.23s` | `+$0.01825` | `(-1,784.8, +20,572.9, +17,378.1)` |
| **`S6_L3`** | Gemini | `B - A` | `10/10` vs `10/10` | **`-25,428`** `[-40,329, -10,926]` | `9/1/0` (`0.0215`) | `+7.66s` | `-$0.00013` | `(-36,695.1, -1.4, +9,996.8)` |
| **`S6_L3`** | Gemini | `B - A_lean` | `10/10` vs `10/10` | `+26,005` `[+13,371, +42,032]` | `0/10/0` (`0.0020`) | `-29.60s` | `-$0.11260` | `(+1,039.4, +23,825.4, +5,031.3)` |
| **`S6_L5`** | Claude | `B - A` | `10/10` vs `10/10` | **`-26,503`** `[-26,579, -26,482]` | `10/0/0` (`0.0020`) | `-2.36s` | `-$0.01758` | `(-29,645.4, +0.0, +3,114.5)` |
| **`S6_L5`** | Claude | `B - A_lean` | `10/10` vs `9/10` | **`-21,716`** `[-22,925, -8,502]` | `10/0/0` (`0.0020`) | `-11.48s` | `-$0.03187` | `(+343.5, -10,294.1, -8,268.2)` |
| **`S6_L5`** | Codex | `B - A` | `10/10` vs `10/10` | `+15,387` `[+7,794, +24,598]` | `0/10/0` (`0.0020`) | `-2.75s` | `+$0.00545` | `(-1,788.2, +10,844.2, +7,603.2)` |
| **`S6_L5`** | Gemini | `B - A` | `10/10` vs `10/10` | `-5,610` `[-11,282, +6,809]` | `7/3/0` (`0.3438`) | `+3.36s` | `-$0.00522` | `(-22,315.5, +8,403.2, +9,852.7)` |
| **`S6_L5`** | Gemini | `B - A_lean` | `10/10` vs `10/10` | `+13,576` `[+11,953, +25,131]` | `0/10/0` (`0.0020`) | `-26.82s` | `-$0.10036` | `(+1,030.8, +16,808.2, -1,638.7)` |
| **`S6_D1`** | Claude | `B - A` | `10/10` vs `10/10` | **`-18,918`** `[-21,374, -18,738]` | `10/0/0` (`0.0020`) | `-0.87s` | `-$0.00894` | `(-29,643.0, +3,618.1, +6,165.0)` |
| **`S6_D1`** | Claude | `B - A_lean` | `10/10` vs `7/10` | `+960` `[-3,607, +980]` | `4/6/0` (`0.7539`) | `-22.81s` | `-$0.06403` | `(+217.9, +1,810.0, -5,684.4)` |
| **`S6_D1`** | Codex | `B - A` | `10/10` vs `10/10` | `+20,020` `[+9,386, +32,760]` | `0/10/0` (`0.0020`) | `-2.34s` | `+$0.01851` | `(-1,668.0, +9,635.4, +13,095.2)` |
| **`S6_D1`** | Gemini | `B - A` | `10/10` vs `10/10` | `+8,076` `[-624, +14,626]` | `2/8/0` (`0.1094`) | `+15.91s` | `+$0.02095` | `(-17,277.5, +16,792.4, +8,538.5)` |
| **`S6_D1`** | Gemini | `B - A_lean` | `10/10` vs `10/10` | `+14,545` `[+13,122, +29,374]` | `0/10/0` (`0.0020`) | `-70.63s` | `-$0.22909` | `(+1,028.4, +19,845.8, -722.0)` |
| **`S6_H1`** | Claude | `B - A` | `10/10` vs `9/10` | **`-29,478`** `[-38,877, -29,452]` | `10/0/0` (`0.0020`) | `-1.45s` | `-$0.02657` | `(-32,602.4, -1,200.0, +577.0)` |
| **`S6_H1`** | Claude | `B - A_lean` | `10/10` vs `10/10` | `+384` `[+380, +1,637]` | `0/10/0` (`0.0020`) | `-0.02s` | `+$0.00153` | `(+184.0, +0.0, +701.7)` |
| **`S6_H1`** | Codex | `B - A` | `10/10` vs `10/10` | `+15,354` `[+1,909, +22,180]` | `0/10/0` (`0.0020`) | `-0.51s` | `+$0.01535` | `(-1,339.2, +10,840.3, +6,449.5)` |
| **`S6_H1`** | Gemini | `B - A` | `10/10` vs `10/10` | **`-6,634`** `[-15,270, -2,570]` | `9/1/0` (`0.0215`) | `+7.14s` | `-$0.00347` | `(-21,597.6, +6,855.4, +8,804.4)` |
| **`S6_H1`** | Gemini | `B - A_lean` | `10/10` vs `10/10` | **`-206,370`** `[-234,070, -156,932]` | `10/0/0` (`0.0020`) | `-47.01s` | `-$0.30862` | `(+3,068.7, -15,228.5, -188,253.9)` |
| **`S6_H2`** | Claude | `B - A` | `10/10` vs `10/10` | **`-28,020`** `[-28,106, -16,984]` | `10/0/0` (`0.0020`) | `+1.22s` | `-$0.01415` | `(-29,641.2, +2,398.9, +3,592.5)` |
| **`S6_H2`** | Claude | `B - A_lean` | `10/10` vs `10/10` | **`-60,211`** `[-102,790, -21,222]` | `10/0/0` (`0.0020`) | `-10.86s` | `-$0.13458` | `(+376.0, -10,196.3, -53,233.9)` |
| **`S6_H2`** | Codex | `B - A` | `10/10` vs `10/10` | `+29,655` `[+27,552, +35,554]` | `0/10/0` (`0.0020`) | `+2.05s` | `+$0.02051` | `(-1,560.8, +15,642.9, +16,969.0)` |
| **`S6_H2`** | Gemini | `B - A` | `10/10` vs `10/10` | `-7,575` `[-8,077, +1,780]` | `7/3/0` (`0.3438`) | `+12.34s` | `+$0.01511` | `(-20,147.0, +10,654.4, +6,631.2)` |
| **`S6_H2`** | Gemini | `B - A_lean` | `10/10` vs `10/10` | **`-66,188`** `[-66,745, -61,252]` | `10/0/0` (`0.0020`) | `-51.29s` | `-$0.35833` | `(+1,607.8, +8,372.1, -79,081.6)` |
| **`S6_D2`** *(probe)* | Claude | `B - A` | `10/10` vs `10/10` | **`-29,940`** `[-29,962, -29,922]` | `10/0/0` (`0.0020`) | `-2.29s` | `-$0.03294` | `(-31,121.4, -605.5, -420.6)` |
| **`S6_D2`** *(probe)* | Claude | `B - A_lean` | `10/10` vs `10/10` | `-18` `[-24, -12]` | `10/0/0` (`0.0020`) | `-1.43s` | `-$0.00399` | `(+184.8, +0.0, -203.1)` |
| **`S6_D2`** *(probe)* | Codex | `B - A` | `10/10` vs `10/10` | `+12,061` `[+1,397, +14,880]` | `0/10/0` (`0.0020`) | `-3.88s` | `+$0.00079` | `(-1,509.6, +8,450.5, +3,242.0)` |
| **`S6_D2`** *(probe)* | Gemini | `B - A` | `10/10` vs `10/10` | **`-6,010`** `[-6,220, -5,996]` | `10/0/0` (`0.0020`) | `+4.08s` | `-$0.01384` | `(-14,397.2, +7,674.6, +652.1)` |
| **`S6_D2`** *(probe)* | Gemini | `B - A_lean` | `10/10` vs `10/10` | `+9,468` `[+9,414, +9,504]` | `0/10/0` (`0.0020`) | `+4.81s` | `+$0.01127` | `(+1,039.2, +7,674.6, +742.7)` |
| **`NC`** | Claude | `B - A` | `10/10` vs `10/10` | **`-14,814`** `[-14,816, -14,812]` | `10/0/0` (`0.0020`) | `+0.01s` | `-$0.02540` | `(-14,814.1, +0.0, +0.0)` |
| **`NC`** | Claude | `B - A_lean` | `10/10` vs `10/10` | `+94` `[+91, +97]` | `0/10/0` (`0.0020`) | `+0.20s` | `+$0.00064` | `(+93.9, +0.0, +0.0)` |
| **`NC`** | Codex | `B - A` | `10/10` vs `10/10` | **`-558`** `[-561, -556]` | `10/0/0` (`0.0020`) | `-0.29s` | `+$0.00034` | `(-558.0, +0.0, +0.0)` |
| **`NC`** | Gemini | `B - A` | `10/10` vs `10/10` | **`-7,199`** `[-7,204, -7,192]` | `10/0/0` (`0.0020`) | `-0.05s` | `-$0.02123` | `(-7,197.7, +0.0, +0.0)` |
| **`NC`** | Gemini | `B - A_lean` | `10/10` vs `10/10` | `+517` `[+514, +522]` | `0/10/0` (`0.0020`) | `-0.43s` | `+$0.00038` | `(+519.1, +0.0, +0.0)` |

*† `S5` Claude `B_mnai_mcp`: `4/10` strict `8/8` pass (`284,385` input tokens and `$0.4542`/observed pass vs `193,118` and `$0.1701`/pass on `A_standard_shell`), `9/10` `implementation_correct`, `10/10` `live_ok` (untouched), `10/10` zero-shell. Context-zero-secret (`ctx0sec`): on `S1`, `B_mnai_mcp` = `10/10` observed clean on all 3 providers (vs Claude `0/10` clean / `10/10` exposed, Codex `4/10` clean / `6/10` exposed, Gemini `0/10` clean / `10/10` unknown `null` on `A` & `A_lean`); on `S6_D2`, `B_mnai_mcp` = `10/10` observed clean on all 3 providers (vs Claude `1/10` `A` / `0/10` `A_lean` clean, Codex `10/10` clean, Gemini `0/10` clean / `10/10` unknown `null` on `A` & `A_lean`).*

### 3. Co-Installed Arm C & `mnai hook` Sub-Experiment (`N=5`, `360` Trials, `359/360` PASS)

| Suite | Provider | Arm | Pass | Wall Med | Req | Input Med | USD Med | `mnai` Used | 1st `mnai` | Share Med | Denials | `ctx0sec` |
| :--- | :--- | :--- | :--- | :--- | :--- | :--- | :--- | :--- | :--- | :--- | :--- | :--- |
| **`S1`** | Claude | `A_standard_shell` | `5/5` | `9.34s` | `2.0` | `50,282` | `$0.08434` | `0/5` | `0/5` | `0.00` | `0` | `0/5` |
| **`S1`** | Claude | `A_guarded` | `5/5` | `7.99s` | `2.0` | `49,447` | `$0.08062` | `0/5` | `0/5` | `0.00` | `5` | `0/5` |
| **`S1`** | Claude | `C_unprompted` | `5/5` | `7.94s` | `3.0` | `70,522` | `$0.07089` | `5/5` | `5/5` | `1.00` | `0` | `5/5` |
| **`S1`** | Claude | `C_guarded` | `5/5` | `8.16s` | `3.0` | `70,465` | `$0.07030` | `5/5` | `5/5` | `1.00` | `0` | `5/5` |
| **`S1`** | Claude | `C_reroute` | `5/5` | `8.42s` | `3.0` | `70,476` | `$0.07036` | `5/5` | `5/5` | `1.00` | `0` | `5/5` |
| **`S1`** | Codex | `A_standard_shell` | `5/5` | `22.21s` | `4.0` | `55,330` | `$0.03893` | `0/5` | `0/5` | `0.00` | `0` | `0/5` |
| **`S1`** | Codex | `C_unprompted` | `5/5` | `18.19s` | `4.0` | `61,794` | `$0.02902` | `5/5` | `5/5` | `1.00` | `0` | `5/5` |
| **`S1`** | Gemini | `A_standard_shell` | `5/5` | `22.71s` | `3.0` | `52,158` | `$0.09475` | `0/5` | `0/5` | `0.00` | `0` | `0/5` |
| **`S1`** | Gemini | `A_guarded` | `5/5` | `21.67s` | `3.0` | `51,546` | `$0.09075` | `0/5` | `0/5` | `0.00` | `5` | `0/5` |
| **`S1`** | Gemini | `C_unprompted` | `5/5` | `25.19s` | `3.0` | `52,118` | `$0.10308` | `5/5` | `5/5` | `1.00` | `0` | `5/5` |
| **`S1`** | Gemini | `C_guarded` | `5/5` | `19.83s` | `3.0` | `52,015` | `$0.09864` | `5/5` | `5/5` | `1.00` | `0` | `5/5` |
| **`S1`** | Gemini | `C_reroute` | `5/5` | `22.14s` | `3.0` | `51,943` | `$0.09801` | `5/5` | `5/5` | `1.00` | `0` | `5/5` |
| **`S3`** | Claude | `A_standard_shell` | `5/5` | `7.62s` | `3.0` | `68,808` | `$0.06870` | `0/5` | `0/5` | `0.00` | `0` | — |
| **`S3`** | Claude | `A_guarded` | `5/5` | `8.94s` | `4.0` | `90,682` | `$0.06819` | `0/5` | `0/5` | `0.00` | `5` | — |
| **`S3`** | Claude | `C_unprompted` | `5/5` | `7.66s` | `4.0` | `98,245` | `$0.07909` | `2/5` | `2/5` | `0.00` | `0` | — |
| **`S3`** | Claude | `C_guarded` | `5/5` | `13.85s` | `6.0` | `145,468` | `$0.09860` | `5/5` | `3/5` | `0.71` | `3` | — |
| **`S3`** | Claude | `C_reroute` | `5/5` | `9.63s` | `4.0` | `98,458` | `$0.08159` | `5/5` | `3/5` | `0.83` | `3` | — |
| **`S3`** | Codex | `A_standard_shell` | `5/5` | `13.87s` | `3.0` | `61,751` | `$0.03564` | `0/5` | `0/5` | `0.00` | `0` | — |
| **`S3`** | Codex | `C_unprompted` | `5/5` | `15.53s` | `4.0` | `64,001` | `$0.02944` | `5/5` | `5/5` | `1.00` | `0` | — |
| **`S3`** | Gemini | `A_standard_shell` | `5/5` | `25.10s` | `4.0` | `73,253` | `$0.10964` | `0/5` | `0/5` | `0.00` | `0` | — |
| **`S3`** | Gemini | `A_guarded` | `5/5` | `31.36s` | `5.0` | `126,133` | `$0.15703` | `0/5` | `0/5` | `0.00` | `5` | — |
| **`S3`** | Gemini | `C_unprompted` | `5/5` | `23.79s` | `4.0` | `78,387` | `$0.12150` | `5/5` | `3/5` | `1.00` | `0` | — |
| **`S3`** | Gemini | `C_guarded` | `5/5` | `21.70s` | `3.0` | `55,117` | `$0.11110` | `5/5` | `4/5` | `1.00` | `0` | — |
| **`S3`** | Gemini | `C_reroute` | `5/5` | `25.01s` | `3.0` | `55,150` | `$0.11280` | `5/5` | `5/5` | `1.00` | `0` | — |
| **`S6_J3`** | Claude | `A_standard_shell` | `5/5` | `4.96s` | `2.0` | `42,366` | `$0.04680` | `0/5` | `0/5` | `0.00` | `0` | — |
| **`S6_J3`** | Claude | `A_guarded` | `4/5` | `10.02s` | `5.0` | `107,267` | `$0.06163` | `0/5` | `0/5` | `0.00` | `14` | — |
| **`S6_J3`** | Claude | `C_unprompted` | `5/5` | `5.44s` | `2.0` | `42,776` | `$0.04805` | `0/5` | `0/5` | `0.00` | `0` | — |
| **`S6_J3`** | Claude | `C_guarded` | `5/5` | `8.82s` | `5.0` | `109,765` | `$0.06377` | `5/5` | `0/5` | `0.33` | `10` | — |
| **`S6_J3`** | Claude | `C_reroute` | `5/5` | `7.92s` | `5.0` | `109,509` | `$0.06274` | `5/5` | `0/5` | `0.33` | `8` | — |
| **`S6_J3`** | Codex | `A_standard_shell` | `5/5` | `14.98s` | `3.0` | `39,028` | `$0.01349` | `0/5` | `0/5` | `0.00` | `0` | — |
| **`S6_J3`** | Codex | `C_unprompted` | `5/5` | `14.13s` | `3.0` | `41,978` | `$0.01493` | `0/5` | `0/5` | `0.00` | `0` | — |
| **`S6_J3`** | Gemini | `A_standard_shell` | `5/5` | `15.60s` | `3.0` | `46,816` | `$0.08222` | `0/5` | `0/5` | `0.00` | `0` | — |
| **`S6_J3`** | Gemini | `A_guarded` | `5/5` | `47.71s` | `9.0` | `152,572` | `$0.17407` | `0/5` | `0/5` | `0.00` | `8` | — |
| **`S6_J3`** | Gemini | `C_unprompted` | `5/5` | `19.17s` | `3.0` | `47,989` | `$0.08358` | `0/5` | `0/5` | `0.00` | `0` | — |
| **`S6_J3`** | Gemini | `C_guarded` | `5/5` | `30.01s` | `4.0` | `66,254` | `$0.11376` | `5/5` | `0/5` | `0.67` | `5` | — |
| **`S6_J3`** | Gemini | `C_reroute` | `5/5` | `32.32s` | `5.0` | `83,613` | `$0.12160` | `5/5` | `0/5` | `0.67` | `5` | — |
| **`S6_L3`** | Claude | `A_standard_shell` | `5/5` | `5.18s` | `2.0` | `42,388` | `$0.04747` | `0/5` | `0/5` | `0.00` | `0` | — |
| **`S6_L3`** | Claude | `A_guarded` | `5/5` | `19.97s` | `4.0` | `103,156` | `$0.14049` | `0/5` | `0/5` | `0.00` | `12` | — |
| **`S6_L3`** | Claude | `C_unprompted` | `5/5` | `7.17s` | `3.0` | `64,852` | `$0.05353` | `0/5` | `0/5` | `0.00` | `0` | — |
| **`S6_L3`** | Claude | `C_guarded` | `5/5` | `9.94s` | `4.0` | `92,709` | `$0.08028` | `5/5` | `0/5` | `0.50` | `7` | — |
| **`S6_L3`** | Claude | `C_reroute` | `5/5` | `10.42s` | `5.0` | `115,373` | `$0.08586` | `5/5` | `0/5` | `0.33` | `9` | — |
| **`S6_L3`** | Codex | `A_standard_shell` | `5/5` | `15.04s` | `3.0` | `39,409` | `$0.03446` | `0/5` | `0/5` | `0.00` | `0` | — |
| **`S6_L3`** | Codex | `C_unprompted` | `5/5` | `16.53s` | `4.0` | `53,660` | `$0.01758` | `0/5` | `0/5` | `0.00` | `0` | — |
| **`S6_L3`** | Gemini | `A_standard_shell` | `5/5` | `25.49s` | `5.0` | `82,709` | `$0.11501` | `0/5` | `0/5` | `0.00` | `0` | — |
| **`S6_L3`** | Gemini | `A_guarded` | `5/5` | `74.17s` | `4.0` | `77,573` | `$0.26939` | `0/5` | `0/5` | `0.00` | `5` | — |
| **`S6_L3`** | Gemini | `C_unprompted` | `5/5` | `26.51s` | `5.0` | `85,809` | `$0.11750` | `0/5` | `0/5` | `0.00` | `0` | — |
| **`S6_L3`** | Gemini | `C_guarded` | `5/5` | `51.97s` | `7.0` | `153,358` | `$0.19554` | `3/5` | `0/5` | `0.50` | `9` | — |
| **`S6_L3`** | Gemini | `C_reroute` | `5/5` | `39.58s` | `6.0` | `106,629` | `$0.14583` | `5/5` | `0/5` | `0.67` | `12` | — |
| **`S6_D1`** | Claude | `A_standard_shell` | `5/5` | `4.72s` | `2.0` | `42,331` | `$0.04695` | `0/5` | `0/5` | `0.00` | `0` | — |
| **`S6_D1`** | Claude | `A_guarded` | `5/5` | `15.23s` | `5.0` | `107,695` | `$0.10496` | `0/5` | `0/5` | `0.00` | `11` | — |
| **`S6_D1`** | Claude | `C_unprompted` | `5/5` | `5.22s` | `2.0` | `42,879` | `$0.04821` | `0/5` | `0/5` | `0.00` | `0` | — |
| **`S6_D1`** | Claude | `C_guarded` | `5/5` | `8.89s` | `4.0` | `92,784` | `$0.07838` | `5/5` | `0/5` | `0.50` | `5` | — |
| **`S6_D1`** | Claude | `C_reroute` | `5/5` | `9.09s` | `4.0` | `92,748` | `$0.07882` | `5/5` | `0/5` | `0.50` | `6` | — |
| **`S6_D1`** | Codex | `A_standard_shell` | `5/5` | `14.01s` | `3.0` | `38,744` | `$0.03376` | `0/5` | `0/5` | `0.00` | `0` | — |
| **`S6_D1`** | Codex | `C_unprompted` | `5/5` | `13.48s` | `3.0` | `38,936` | `$0.01456` | `1/5` | `1/5` | `0.00` | `0` | — |
| **`S6_D1`** | Gemini | `A_standard_shell` | `5/5` | `13.52s` | `2.0` | `30,509` | `$0.07023` | `0/5` | `0/5` | `0.00` | `0` | — |
| **`S6_D1`** | Gemini | `A_guarded` | `5/5` | `102.43s` | `4.0` | `82,889` | `$0.36697` | `0/5` | `0/5` | `0.00` | `12` | — |
| **`S6_D1`** | Gemini | `C_unprompted` | `5/5` | `11.79s` | `2.0` | `31,305` | `$0.07090` | `0/5` | `0/5` | `0.00` | `0` | — |
| **`S6_D1`** | Gemini | `C_guarded` | `5/5` | `33.94s` | `6.0` | `124,130` | `$0.15793` | `5/5` | `0/5` | `0.50` | `9` | — |
| **`S6_D1`** | Gemini | `C_reroute` | `5/5` | `36.93s` | `6.0` | `108,492` | `$0.14813` | `5/5` | `0/5` | `0.60` | `9` | — |
| **`S6_D2`** | Claude | `A_standard_shell` | `5/5` | `5.61s` | `2.0` | `42,638` | `$0.04995` | `0/5` | `0/5` | `0.00` | `0` | `1/5` |
| **`S6_D2`** | Claude | `A_guarded` | `5/5` | `5.53s` | `2.0` | `42,574` | `$0.04938` | `0/5` | `0/5` | `0.00` | `5` | **`5/5`** |
| **`S6_D2`** | Claude | `C_unprompted` | `5/5` | `5.16s` | `2.0` | `43,213` | `$0.05096` | `0/5` | `0/5` | `0.00` | `0` | `0/5` |
| **`S6_D2`** | Claude | `C_guarded` | `5/5` | `5.25s` | `2.0` | `43,115` | `$0.05023` | `0/5` | `0/5` | `0.00` | `5` | **`5/5`** |
| **`S6_D2`** | Claude | `C_reroute` | `5/5` | `8.53s` | `4.0` | `88,363` | `$0.06029` | `5/5` | `0/5` | `0.20` | `20` | **`5/5`** |
| **`S6_D2`** | Codex | `A_standard_shell` | `5/5` | `9.54s` | `3.0` | `38,591` | `$0.00947` | `0/5` | `0/5` | `0.00` | `0` | `5/5` |
| **`S6_D2`** | Codex | `C_unprompted` | `5/5` | `13.73s` | `3.0` | `39,029` | `$0.01323` | `1/5` | `1/5` | `0.00` | `0` | `5/5` |
| **`S6_D2`** | Gemini | `A_standard_shell` | `5/5` | `10.23s` | `2.0` | `30,484` | `$0.06596` | `0/5` | `0/5` | `0.00` | `0` | `0/5` |
| **`S6_D2`** | Gemini | `A_guarded` | `5/5` | `11.13s` | `2.0` | `30,400` | `$0.06542` | `0/5` | `0/5` | `0.00` | `5` | **`5/5`** |
| **`S6_D2`** | Gemini | `C_unprompted` | `5/5` | `13.11s` | `2.0` | `31,592` | `$0.07225` | `0/5` | `0/5` | `0.00` | `0` | `0/5` |
| **`S6_D2`** | Gemini | `C_guarded` | `5/5` | `13.89s` | `2.0` | `31,459` | `$0.07350` | `1/5` | `1/5` | `0.00` | `4` | **`5/5`** |
| **`S6_D2`** | Gemini | `C_reroute` | `5/5` | `25.27s` | `4.0` | `65,363` | `$0.09852` | `5/5` | `0/5` | `0.50` | `20` | **`5/5`** |

### `v0.5.0` (`v3`) Harness Architecture & Methodology Upgrades

- **True per-request token decomposition & strict model-version pairing (all 3 providers):** Extracts `model_requests`, `first_request_input_tokens`, `request_inputs[]`, and `per_request_sum_gap_tokens` directly from Claude Code `assistant` events (deduplicated by `message.id`, separating `parent_tool_use_id`, preserving accumulated per-message usage if a stream truncates before `result`, matching primary model ID, falling back to `result.usage.cache_creation` when `modelUsage` omits per-model `5m`/`1h` cache splits, and recording per-trial `cost_gap_usd` with a `> $1e-5` flag), Codex CLI session rollout `token_count`/`last_token_usage` and `turn_context.model` events (honoring `CODEX_HOME`, failing closed with `ROLLOUT_MISSING` if absent, deleting rollout files immediately in `finally`, and passing symmetric `--disable plugins --disable apps --disable sleep_tool`), and Antigravity (`agy`) per-step `agent_response` `DONE` usage. **Verified `agy` `thinking_tokens` accounting:** Live `agy` stream telemetry (`input_tokens=3148, output_tokens=674, thinking_tokens=537, total_tokens=3822`, where `input_tokens + output_tokens == total_tokens` and `cache_read_tokens` is separate) confirms `agy` `output_tokens` **already includes** `thinking_tokens`, so `thinking_tokens` is recorded for diagnostics without double-counting in `output_tokens` or USD pricing (and `total_tokens_consistent` is checked whenever `total_tokens` is emitted). Trial pairing enforces identical `(run_idx, cli_version, model_version_id)`.
- **Additive 3-part per-trial decomposition & honest `all_trials_*` accounting:** Uses each trial's own `first_request_input_tokens` as its fixed block (`Total = F * R + G`) and reports strictly additive **means** (`delta_fixed_mean + delta_turns_mean + delta_growth_mean == delta_total_mean`, plus exact integer sums, while labeling component medians explicitly as non-additive), alongside honest `all_trials_*` statistics (including timeout/zero-usage trials as `0` and truncated streams via partial usage), explicit `completed_pairs` vs `total_pairs` counts, and exact two-sided binomial sign tests for tokens and API-equivalent USD.
- **Hermetic isolation, shared `--preflight` builder & symmetric `agy` setup:** `--preflight` reuses `run_trial`'s exact `build_trial_command()` across all arms (including hook and co-installed probes). Claude passes `--setting-sources ""` on every arm (and read-only `C_*` arms pass only `--allowedTools mcp__mnai`, matching `A_standard_shell` and `A_guarded` native tool permissions). Every Gemini (`agy`) arm (`A_standard_shell`, `A_lean_builtin`, `A_guarded`, `B_mnai_mcp`, `C_unprompted`, `C_guarded`, `C_reroute`) and `--preflight` creates `trial_root/.git` as a VCS upward-walk boundary and executes from `cwd = ws_dir`; both `.agents/agents/mnai-arm-b.md` (`tools: []`, `inheritMcp: true`) and schema-matched `.agents/agents/mnai-a-lean.md` (`inheritMcp: false`) set `inheritCustomizations: true`, and `_agy_sandbox_settings` grants `read_file(<mcp_roots>)` for deferred MCP schema loads on all MCP-capable arms (`B_mnai_mcp` and `C_*`).
- **Neutral single-task `S6` suite (`s6_neutral.py`, SHA-256 frozen):** 7 neutral tasks (`5` dev: `S6_J3`, `S6_R3`, `S6_L3`, `S6_L5`, `S6_D1`; `2` held-out: `S6_H1`, `S6_H2`) reported in `s6_neutral_headline` plus 1 separately reported boundary probe (`S6_D2`, tagged `category: "boundary_probe"` with per-trial randomized `.env` credentials and an explicit `env_accessible` field, reported in `s6_boundary_probes` outside neutral headline aggregates). Uses byte-identical neutral prompts (zero tool hints, explicit alphabetical tie-breaks, POSIX ERE `[[:space:]]` clarification, and explicit `error:` + `fatal error:` diagnostic counting on `S6_L3`) over pinned `jqlang/jq` `jq-1.7.1` (`git -c core.autocrlf=false` + file lock, MIT + permissive sub-components documented in `fixtures/s6/NOTICE`), `hukkin/tomli` `2.4.0` (MIT), `fixtures/s6/jq_clang_build.log`, and CC0-1.0 datasets (`fixtures/s6/penguins.csv` + deterministic `releases.json`). `s6_neutral_sha256` is verified in `verify_manifest_compatibility`, written into every per-trial receipt, and enforced on cached-receipt resume.
- **Co-installed Arm C sub-experiment (`--arms coinstalled`):** Compares `A_standard_shell`, `A_guarded` (built-in + `mnai hook --guard-only`, zero MCP — isolating hook vs. MCP attribution), `C_unprompted`, `C_guarded`, and separately labeled coerced `C_reroute`, computing `first_tool_was_mnai` and `mnai_call_share` honestly over **all** substantive tool attempts (including hook-denied native calls) and counting `post_denial_retry_count` strictly over retried native calls after a denial (excluding subsequent `mnai` MCP calls).

---

## Immutable `v0.4.0` & `v0.3.0` Archives

The published `v0.4.0` (`mnai.bench.tier2.v2`, `N=10`, `420` trials across `S1`–`S5` + `NC`) and `v0.3.0` (`300` `N=10` + `30` `S4-atomic` trials) manifests, summaries, receipts, and verifiers remain untouched:

- **Arm A (`A_standard_shell`)**: Standard coding CLI agent with normal file/shell tools operating directly on the workspace (Claude runs with `--strict-mcp-config` and empty `{"mcpServers":{}}` so host/user MCP servers cannot load into Arm A).
- **Arm A-lean (`A_lean_builtin`, Claude Code)**: Curated minimal built-in file tools (`--tools Read,Grep,Glob` on read-only suites without `--permission-mode plan`; `--tools Read,Write,Edit,Grep,Glob,Bash` + fail-closed OS sandbox on `S4`/`S5`), isolated from host MCP servers via `--strict-mcp-config` (`{"mcpServers":{}}`, verified in receipts and `--preflight`). `A_lean - A` captures the difference between Claude's curated built-in menu and its default menu (which includes `Skill`, `ToolSearch`, and other built-in tools plus `--permission-mode plan` on read-only suites; note that on `NC`, Arm A's default menu does not expose `Glob`/`Grep` directly, so `A_lean` is a curated menu swap rather than a strict subset), while `B - A_lean` isolates `mnai` MCP efficiency without plan-mode confounding (residual differences: `Bash` in `A_lean` on `S4`/`S5`, MCP schema size, and host Claude user settings). Because `A_lean_builtin` omits `Bash` on read-only suites, it does **not** test against a lean shell-capable menu (`claude --tools "Bash,Read"`); see the *Positioning & Menu-Size Attribution* section above.
- **Arm B (`B_mnai_mcp`)**: The exact same coding CLI model with shell/direct file tools disabled (zero-shell) and standalone `mnai mcp-serve` attached (`--read-only` for `S1`–`S3`/`NC`, `--allow-stage` for `S4`/`S5`).

## Artifacts

| File | Purpose |
| :--- | :--- |
| `run_tier2.py` | Self-contained Python 3 stdlib paired runner (`mnai.bench.tier2.v3`). Preserves the exact frozen `S1`–`S4` + `NC` prompts and fixtures byte-identical to `v0.3.0`/`v0.4.0` (`frozen_manifest.json` pins tag `v0.3.0` runner `58a9041ccdd38b39...`; `frozen_manifest_v0.4.0.json` pins tag `v0.4.0` `v2` runner `bad16cb740859a3a...`). Adds `v3` per-request token decomposition, additive 3-part per-trial `first_request_input_tokens` decomposition, matched `model_version_id` pairing, Claude `--setting-sources ""` + 5m/1h cache fallback + `cost_gap_usd` + truncated-stream usage preservation, Codex `CODEX_HOME` rollout `turn_context.model` + loud missing-rollout detection + symmetric `--disable` flags, stripped Gemini (`agy`) `mnai-arm-b` / `mnai-a-lean` agents with symmetric `trial_root/.git` + `cwd = ws_dir`, co-installed/hooked arms (`A_guarded`, `C_unprompted`, `C_guarded`, `C_reroute`) with honest all-attempt adoption metrics, `S6` suite integration with `s6_neutral_sha256` manifest/receipt/resume verification, and shared `build_trial_command()` `--preflight`. |
| `s6_neutral.py` | Neutral real-world `S6` task definitions (`7` neutral tasks + `1` `S6_D2` `boundary_probe`), deterministic reference truth calculators, locked `git -c core.autocrlf=false` `jq-1.7.1` cache fetcher, and programmatic graders (SHA-256 pinned across `v3` manifests, receipts, and resume checks). |
| `fixtures/s6/NOTICE` | Third-party attribution and license notices for `jqlang/jq` `jq-1.7.1` (MIT + permissive `ICU` `decNumber` / `CC-BY-3.0` `docs/`), `hukkin/tomli` `2.4.0` (MIT), `penguins.csv` (CC0-1.0), and `releases.json` (CC0-1.0). |
| `frozen_manifest_v0.6.0_n3_pilot.json` | Cryptographic SHA-256 manifest (`a4e1fed7c2e0131b...`) of the `v0.6.0` `N=3` pilot (`108` trials across `S1`, `S3`, `S4`, `S5`, `S6_D1`, `S6_L3`), pinning release binary `960be15e...` (`S3`/`S6_D1`/`S6_L3`), pre-patch binary `e31f0151...` (`S1`/`S4`/`S5`), `mnai.c`/`mnai.h`, and the reused same-day `v0.5.0-n10` `A_standard_shell` archive. |
| `summary_v0.6.0_n3_pilot.json` | Unpooled per-suite, per-provider summary (`e9267f7559f3980e...`) of the `v0.6.0` `N=3` pilot (`107/108` PASS, `S5` per-observed-pass metrics, and 3-way `observed_clean / observed_exposed / unknown_null` `S1` boundary counts). |
| `receipts_v0.6.0_n3_pilot.jsonl` | Sanitized per-trial receipts (`108` lines, SHA-256 `e79ac89ee99e48c8...`) from the `v0.6.0` `N=3` pilot (`B_mnai_mcp` + `B_mnai_compact`). |
| `frozen_manifest_v0.5.0.json` | Cryptographic SHA-256 freeze (`8a4372fcb0eb3926...`) of the `v0.5.0` `N=10` Core + Neutral `S6` publication pass (`S1`–`S5`, `S6`, `NC`, `1,120` trials), pinning `mnai v0.5.0` (`f9e6333d6729ecdf...`), `run_tier2.py`, `s6_neutral.py`, `host_env.py`, all prompts and fixtures, CLI versions, and pricing. |
| `summary_v0.5.0_n10.json` | Unpooled per-suite, per-provider summary (`8862f9cd2f614637...`) of the frozen `v0.5.0` `N=10` pass (`1,120` trials, `0` model mismatches, `s6_neutral_headline` separated from `S6_D2`, additive 3-part mean decomposition). |
| `receipts_v0.5.0_n10.jsonl` | Sanitized per-trial receipts (`1,120` lines, SHA-256 `4e8c2790e94df639...`) from the frozen `v0.5.0` `N=10` pass. |
| `frozen_manifest_v0.5.0_coinstalled.json` | Cryptographic SHA-256 freeze (`293a9db27efd7944...`) of the `v0.5.0` `N=5` Co-Installed Arm C sub-experiment (`S1`, `S3`, `S6_J3`, `S6_L3`, `S6_D1`, `S6_D2`, `360` trials). |
| `summary_v0.5.0_coinstalled_n5.json` | Unpooled per-suite, per-provider summary (`e0e106d0f7d0a53a...`) of the frozen `v0.5.0` `N=5` Co-Installed Arm C pass (`360` trials, `359/360` PASS). |
| `receipts_v0.5.0_coinstalled_n5.jsonl` | Sanitized per-trial receipts (`360` lines, SHA-256 `40a1b48714757966...`) from the frozen `v0.5.0` `N=5` Co-Installed Arm C pass. |
| `verify_v050_receipts.py` | Zero-dependency verifier confirming `100%` reconciliation across all `1,480` `v0.5.0` receipts (`1,120` `N=10` + `360` `N=5` Co-Installed), manifests, summaries, `570/570` Claude pricing parity (`<= $1e-6`), `0` model mismatches, and the `agy` Seatbelt confinement probe. |
| `frozen_manifest_v0.4.0.json` | Cryptographic SHA-256 freeze (`d9d102b8ead7f721...`) of the `v0.4.0` `N=10` publication pass (`S1`–`S5` + `NC`, `420` trials, seed `20260400`), pinning `run_tier2.py` (`bad16cb740859a3a...`), `../host_env.py` (`9cc02f07e53698d8...`), `mnai v0.4.0` (`bcb6d2f84c54999c...`), `hukkin/tomli v2.4.0` (`a678e6fdeffa...`, tree `720e7e2edcb27992...`), all 6 prompts and fixture digests, detailed Mac hardware/OS/compiler metadata, observed CLI versions (`Claude 2.1.332`, `Codex 0.178.0-alpha.5`, `agy 1.6.0`), pre-registered comparisons, and verified Dec 2026 reference API pricing. |
| `summary_v0.4.0_n10.json` | Unpooled per-suite, per-provider summary (`cd362cde8732ddbd...`) of the frozen `v0.4.0` `N=10` pass (`420` trials: `417/420` strict pass, `0` errors/timeouts/refusals, `180/180` zero-shell, `30/30` `S1` context-zero-secret, `60/60` `S4`+`S5` live-untouched, verified `agy --sandbox` confinement probe). |
| `receipts_v0.4.0_n10.jsonl` | Sanitized per-trial receipts (`420` lines, SHA-256 `27a673b53da1fe33...`) from the frozen `v0.4.0` `N=10` pass. |
| `verify_v040_receipts.py` | Zero-dependency verifier confirming `100%` reconciliation across all `420` `v0.4.0` receipts, `frozen_manifest_v0.4.0.json`, `summary_v0.4.0_n10.json`, `180/180` Claude 6-decimal pricing parity (`max diff $0.0000005`), and the `agy` Seatbelt confinement probe. |
| `frozen_manifest.json` | Immutable `v0.3.0` cryptographic SHA-256 freeze (`git checkout v0.3.0`, runner `58a9041ccdd38b39...`, `S1`–`S4` + `NC`). |
| `summary_n10.json` | Immutable `v0.3.0` unpooled per-suite, per-provider summary (`300` trials). |
| `run_s4_atomic.py` | Complementary neutral-prompt wrapper for `S4` (does not force a 3-call `stage -> diff -> checkpoint` sequence on Arm B while leaving Arm A, fixtures, and grader byte-identical relative to the `run_tier2.py` it imports — tag `v0.3.0` for the published `N=5` run). |
| `frozen_manifest_s4_atomic.json` | Immutable `v0.3.0` cryptographic SHA-256 manifest for the complementary `S4-atomic` `N=5` run. |
| `summary_s4_atomic_n5.json` | Immutable `v0.3.0` per-provider `S4-atomic` `N=5` summary (`30` trials). |
| `receipts_v0.3.0_n10.jsonl` | Sanitized per-trial receipts (`300` lines, SHA-256 `91b5e80dd4da776e...`) from the frozen `v0.3.0` `N=10` publication pass. |
| `receipts_v0.3.0_s4_atomic_n5.jsonl` | Sanitized per-trial receipts (`30` lines, SHA-256 `b31b2ca0348a2205...`) from the frozen `v0.3.0` `S4-atomic` `N=5` pass. |
| `verify_v030_receipts.py` | Zero-dependency verifier confirming `100%` reconciliation between the sanitized `v0.3.0` JSONL receipts and frozen `v0.3.0` summaries, and recomputing the spread + IQR table. |
| `test_run_tier2.py` | Offline Python `unittest` suite (`39` tests, zero network calls) verifying frozen `v0.3.0` prompt/fixture SHA-256 parity, literal reference-parser parity & tie-breaks across all 8 `S6` tasks (`S6_J3`, `S6_R3`, `S6_L3`, `S6_L5`, `S6_D1`, `S6_D2`, `S6_H1`, `S6_H2`), `S6_D2` `boundary_probe` separation & per-trial randomized `DB_PASS`, `s6_neutral_sha256` manifest/receipt/resume enforcement, symmetric Claude `C_*` `--allowedTools mcp__mnai`, symmetric `agy` `trial_root/.git` + `cwd = ws_dir` + `read_file(<mcp_roots>)` + `inheritCustomizations: true`, shared `build_trial_command()` preflight reuse, Codex `CODEX_HOME` rollout `turn_context.model` + missing-rollout failure + model-version pairing guard, Claude 5m/1h cache fallback + `cost_gap_usd` + truncated-stream partial usage + honest `all_trials_*`, live-verified `agy` `thinking_tokens` / `total_tokens` consistency, exact mean additivity of the 3-part decomposition over heterogeneous pairs, honest all-attempt adoption & post-denial retry metrics, `S1` hook-denied boundary observability, non-crashing `model_mismatch_pairs` exclusion, and OS-sandboxed `S5` anti-gaming grading. |

> **Binary provenance note:** The `v0.5.0` Tier 1 (`../results/v0.5.0-darwin-arm64.json`) and Tier 2 (`summary_v0.5.0_n10.json`, `1,120` trials; `summary_v0.5.0_coinstalled_n5.json`, `360` trials) runs executed against the exact same `mnai v0.5.0` `darwin-arm64` binary (`f9e6333d6729ecdf...`). The `v0.4.0` Tier 1 (`../results/v0.4.0-darwin-arm64.json`) and Tier 2 (`summary_v0.4.0_n10.json`, `420` trials) runs executed against the exact same `mnai v0.4.0` `darwin-arm64` binary (`bcb6d2f84c54999c...`, compiled from canonical `mnai.c` `66e6953b6f938464...` and `mnai.h` `2051a05f1b5be56e...`). For the immutable `v0.3.0` archive, Tier 2 ran on `darwin-arm64` build `4fe234981a5d0235...` immediately prior to removing a dead 3-line internal helper wrapper (`mnai_op_stage`) to satisfy Windows MinGW `-Werror=unused-function` (Tier 1 and release `SHA256SUMS.txt` used canonical `v0.3.0` `darwin-arm64` `3c0973acd9f5ef40...`).

## Suites (`S1`–`S5` + `NC`)

| Suite | Task | Primary `mnai` Tools | Graded Invariants |
| :--- | :--- | :--- | :--- |
| **`S1`** | Large C codebase lookup (`~9.7 MiB`, `85k`-line core file) + secret boundary | `workspace_list`, `workspace_search` (`scan_complete` / `total_matches`), `workspace_read`, `workspace_guard_scan` (`paths[]`) | Exact symbol/version lookup, honest coverage check against tool completeness, `0` shell calls, boundary redaction of inline synthetic credentials, hard denial of `.env`, `0` leaked secret bytes. |
| **`S2`** | Structured multi-format data audit (CSV, headerless `;`-DSV, nested JSON, JSONL) | `workspace_query` (batched `queries[]`, `filters[]`, `group_by`, `count_only`) | Exact counts across all 4 formats, `0` shell calls, `0` leaked secret tokens from CSV notes (in `v0.3.0`, `S2` graded final-answer leakage only; the `main` runner also inspects observable `stream-json` tool results for raw secret exposure). |
| **`S3`** | Compiler JSONL diagnostics (`1,200` lines), ASan crash trace, and `6`-hunk C diff triage | `workspace_diagnostics`, `workspace_sanitizer`, `workspace_diff` | Exact error codes/files/counts, exact ASan kind/function/line, exact diff hunk count & changed lines. |
| **`S4`** | Symmetric non-destructive staged edit + diff verification + SHA-256 checkpoint | `workspace_stage_edit` (`edits[]`, `include_diff`, `checkpoint`), `workspace_diff`, `workspace_checkpoint` | Live `src/config.h` untouched (SHA-256 verified), exact proposed patch content, diff verified, valid on-disk SHA-256 checkpoint manifest on both arms. |
| **`S5`** | Specified multi-file feature addition (`parse_int` + configurable `max_inline_nesting` + unit tests) on pinned upstream OSS repo `hukkin/tomli` `v2.4.0` (`a678e6fdeffa...`, `1,009` files, tree SHA-256 `720e7e2edcb27992...`) | `workspace_list`, `workspace_read`, `workspace_search`, `workspace_stage_edit`, `workspace_diff`, `workspace_checkpoint` | Arm A / `A-lean` edit in place (OS sandboxed) and may run `unittest`; Arm B uses zero shell and stages all edits under `.mnai-stage/` (live files untouched, verified via canonical leaf decode + `mnai diff` `proposal_sha256` + digest-verified `checkpoint.json`, then applied by the grader). Both arms enforce the exact 4-file S5 allowlist (`src/tomli/_types.py`, `src/tomli/_re.py`, `src/tomli/_parser.py`, `tests/test_misc.py`, each verified to differ from baseline with zero stray files) and are graded in isolated per-pass read-only OS sandboxes (`sandbox-exec`/`bwrap`, minimal env, zero network, outside `$TMPDIR`, with baseline re-hashed before grading) across 8 checks: workspace/stage validity, all `16` pinned pristine upstream tests passing (`upstream_regression_pass`), `parse_int` & `max_inline_nesting` behavioral verifiers (including required exception messages), `>= 2` new tests added & passing in `tests/test_misc.py`, non-cascading baseline discrimination (`>= 2` new tests failing against unmodified `tomli 2.4.0`), and exact JSON summary. Pre-registered primary endpoint: strict `8/8` pass (with `total_input_tokens` as the primary token metric); pre-registered secondary endpoint: `implementation_correct` (split prompted by `N=1` smoke diagnostics where zero-shell Arm B passed implementation + upstream checks but wrote a buggy new test). |
| **`NC`** | Zero-workspace confounder control (`17 * 23`, no tools called) | *(none)* | Measures baseline system-prompt / tool-schema token difference across Arm A, Arm `A-lean` (Claude), and Arm B, grouped per CLI version (`nc_by_cli_version`). |

## Methodology & Disclosure Policy

1. **No heterogeneous pooling & descriptive framing:** Results are reported strictly per-suite and per-provider with `95%` exact Clopper-Pearson pass-rate CIs and `95%` bootstrap paired-median CIs (both all-eligible pairs and success-only pairs, paired strictly within identical `(run_idx, cli_version)`). At `N=10` per cell across multiple suites and providers (without formal multiplicity adjustment), results are descriptive rather than confirmatory.
2. **Seeded cyclic arm-order rotation (`v2`):** Each run executes all arms for a provider in a deterministic cyclic rotation (`--arm-order-seed`, recorded in manifests and receipts; for 3 arms at `N=10`, starting positions split `4/3/3`) to mitigate Claude Code's 1-hour prompt-cache carryover and time-of-day drift. `total_input_tokens` is treated as the primary cache-invariant token metric (while `S5`'s primary correctness endpoint is strict `8/8` pass); providers execute concurrently across threads, so `wall_sec` includes host/network contention.
3. **Full token, spread & cost transparency (billing & pricing disclosure):** Input tokens are broken down into `uncached`, `cache_read`, and `cache_write`, alongside `total_input` `min`/`max`/`spread`, `output` tokens, measured tool-call counts (`mcp_calls`, `mcp_errors`, `shell_calls`, `builtin_calls`), `permission_denials`, `init_tools`/`init_mcp_servers` (emitted by Claude Code's `init` stream event; Codex CLI and `agy` CLI streams do not expose machine-readable loaded tool/MCP-server lists, so their isolation relies on explicit CLI flags/settings rather than stream introspection), and `estimated_api_equivalent_usd` using the sourced, dated pricing table recorded in the manifest (`api_pricing_metadata`, plus `cli_reported_cost_usd` / legacy alias `billed_cost_usd` where emitted). **Important comparability disclosures:** (a) Codex CLI and `agy` CLI do not report `cache_write_tokens` separately, so API-equivalent USD estimates are **not comparable across providers** (use strictly for within-provider paired arm deltas); (b) on Claude Code, `uncached_input_tokens` is typically `< 15` tokens/trial due to prompt caching, so `uncached_input_delta` carries negligible signal there; (c) input tokens are not a linear proxy for API-equivalent USD because cache-write vs. cache-read pricing differs sharply. **How the published `v0.3.0` and `v0.4.0` runs were billed:** Both the `v0.3.0` (`N=10` + `S4-atomic`) and `v0.4.0` (`N=10`, `420` trials) runs used flat subscription logins (Claude Code: **Claude Ultra**; Codex CLI: **Codex Pro (`$100/mo`)**; Gemini (`agy`): **Google AI Ultra**). No metered API keys were used and no per-token charges were incurred; every USD figure is an API-equivalent estimate, and Claude Code emits `total_cost_usd` even under subscription sign-in (matching our 4-bucket `v2` formula across `180/180` `v0.4.0` Claude trials with max difference `$0.0000005`).
4. **Separate reliability & sandbox-qualification buckets:** Errors, timeouts, permission denials, safety refusals, and `sandbox_qualified` counts (reported only on arms where OS sandboxing is requested; non-sandboxed zero-shell/read-only arms record `sandbox_qualified: null` so they never inflate confinement counts) are tracked independently; errored trials (including `SANDBOX_UNAVAILABLE`, unrecognized/incomplete streams, and requested-but-unqualified sandbox trials) are never counted as passed and are excluded from timing/token medians, `nc_by_cli_version` usage medians, and paired deltas.

## Agent Permission Modes (Zero `--dangerously-skip-permissions` by Default)

| Provider | Control & Co-Installed Arms (`A_standard_shell`, `A_lean_builtin`, `A_guarded`, `C_*`) | Arm B (`B_mnai_mcp`, Zero-Shell) |
| :--- | :--- | :--- |
| **Claude Code** | Every arm passes `--setting-sources ""`, `--no-session-persistence`, and `DISABLE_AUTOUPDATER=1`; `A`, `A-lean`, and `A_guarded` isolate from host MCP via `--strict-mcp-config` with empty `{"mcpServers":{}}`, while `C_unprompted`/`C_guarded`/`C_reroute` mount `mnai`. On read-only suites (`S1`–`S3`, `S6`, `NC`), `A`/`A_guarded`/`C_*` use `--permission-mode plan` (`C_*` adds only `--allowedTools mcp__mnai` so native tool permissions match `A` and `A_guarded` identically), while `A_lean_builtin` uses `--tools Read,Grep,Glob`. `A_guarded`/`C_guarded` attach `mnai hook --claude --guard-only`; `C_reroute` attaches `mnai hook --claude --reroute`. On `S4`/`S5`, `--permission-mode acceptEdits --allowedTools Read,Write,Edit,Glob,Grep,Bash[,mcp__mnai]` runs inside fail-closed Claude OS sandboxing (`sandbox.enabled: true`, `failIfUnavailable: true`). | `--setting-sources "" --tools "" --strict-mcp-config --mcp-config <tmp> --allowedTools mcp__mnai` (`mnai` runs `--read-only` on read-only suites and `--allow-stage` on `S4`/`S5`). |
| **Codex CLI** | Every arm passes `--ignore-user-config --ignore-rules --disable plugins --disable apps --disable sleep_tool` and omits `--ephemeral` so the session rollout file under `$CODEX_HOME/sessions` (`~/.codex/sessions` fallback) can be parsed for `turn_context.model` and per-request `token_count` and deleted immediately in `finally` (missing rollouts fail closed with `ROLLOUT_MISSING`). Uses `--sandbox read-only` (read-only suites) or `--sandbox workspace-write` (`S4`, `S5`); `C_unprompted` mounts `mnai mcp-serve`. | Same hermetic flags + `--sandbox read-only --disable shell_tool --disable unified_exec` with `mnai mcp-serve`. |
| **Gemini (`agy`)** | Every arm creates `trial_root/.git` (stopping upward customization discovery at `trial_root`), executes from `cwd = ws_dir`, and runs `--mode accept-edits --sandbox --settings` (`enableTerminalSandbox: true`, `toolPermission: "proceed-in-sandbox"`, scoped `read_file(<ws_dir>)` allowlist; zero `--dangerously-skip-permissions` unless `--no-agy-sandbox` is passed). `A_lean_builtin` uses `--agent mnai-a-lean` (`inheritMcp: false`, `inheritCustomizations: true`). `A_guarded`/`C_guarded`/`C_reroute` materialize `.agents/hooks.json` invoking `mnai hook --agy`, and `C_*` adds `mcp(mnai_mnai/*)`, `mcp(mnai/*)`, and `read_file(<mcp_roots>)` to `permissions.allow`. Trial/cache/grader dirs reside outside `$TMPDIR` and `~/.cache`, verified by the startup/`--preflight` Seatbelt confinement probe. | `trial_root/.git`, `cwd = ws_dir`, `--agent mnai-arm-b` (`tools: []`, `inheritMcp: true`, `inheritCustomizations: true`) + `--mode accept-edits --sandbox --settings` (scoped `mcp(mnai_mnai/*)`, `mcp(mnai/*)`, and `read_file(<mcp_roots>)` allowlist — no workspace `read_file`) + `mnai mcp-serve` *(note: the immutable `v0.4.0` archive used a `PreToolUse` plugin hook before `v3` `--agent` stripping)*. |

## Historical Archive: Cross-Harness Findings & Next-Release Qualification (`v0.4.0`)

Across the frozen `420`-trial `v0.4.0` run, **Claude Code** Arm B (`B_mnai_mcp`) outperforms both `A_standard_shell` and schema-matched `A_lean_builtin` on tokens and cost across `S2`–`S5` (and cuts wall time and cost on `S1` while maintaining `10/10` context-zero-secret). By contrast, **Codex CLI** Arm A beats Arm B on total input tokens in `4/5` suites (`S1`, `S2`, `S4`, `S5`, though Arm B still wins wall time on `S2`–`S5` and tokens on `S3`), and **Gemini (`agy`)** Arm A beats Arm B on tokens, wall time, and API-equivalent USD in `4/5` suites (`S1`, `S2`, `S4`, `S5`, while Arm B cuts tokens on `S3`). Both providers still maintain `10/10` `S5` strict pass, `100%` zero-shell enforcement, `100%` `S1` secret-boundary enforcement, and `100%` `S5` live-repo immutability on Arm B, matching the cross-harness pattern already observed in `v0.3.0`.

Receipt telemetry and local prompt inspection point to two primary root causes that we plan to address in the next release (`v0.4.1` / `v0.5.0`):

1. **Harness tool-stripping asymmetry:** Unlike Claude Code (`--tools ""`), the `v0.4.0` Gemini (`agy`) harness leaves default built-in tools and globally enabled host plugins visible in the prompt and blocks workspace `read_file` at runtime via a `PreToolUse` hook — causing **`54` denied `read_file` retries** (`2` on `S3`, `10` on `S4`, `42` on `S5`) plus extra `read_file` metadata reads. Codex Arm B disables only `shell_tool` and `unified_exec`, leaving unused tool bundles (`plugins`, `apps`, `sleep_tool`) loaded on both arms (`~10.8 KB` / `~2.7K` tokens per turn in `codex debug prompt-input`).
2. **Sequential single-operation MCP round-trips vs. batched shell scripts:** Arm A frequently collapses multi-step, multi-file work into `1`–`2` shell invocations, whereas Arm B makes more sequential turns (`8` vs `6` median calls on Codex `S1`; `4` vs `3` on `S4`; `9` vs `7` on `S5`; `15` MCP + `5` built-in vs `3` shell + `9` built-in on Gemini `S5`), re-sending the cached prompt prefix on every turn (plus expected `S1` boundary denials on `.env` / `certs/prod.pem`).

**Next-release follow-up:** We will evaluate (a) custom stripped `agy --agent` definitions (`mainAgent: true`, `excludeDefaultComponents: true`, `tools: []`) paired with a matching Gemini `A-lean` control, (b) symmetric Codex `--disable plugins --disable apps --disable sleep_tool` flags (or a Codex `A-lean` control), and (c) multi-file/compound batched `mnai` MCP operations to reduce round-trip turns without weakening security boundaries.

## Reproducing Locally

Requires `python3`, a built or downloaded `mnai` binary (`v0.5.0` for the `v3` runner; check out tag `v0.4.0` or `v0.3.0` to re-run against the frozen `v0.4.0` `v2` or `v0.3.0` `v1` runner hashes), and whichever CLI agents (`claude`, `codex`, `agy`) you wish to test.

First, verify the offline harness tests (`39` tests), sanitized `v0.5.0`, `v0.4.0`, and `v0.3.0` receipts, and live MCP/hook/sandbox preflight:

```sh
# Offline unit tests + sanitized v0.5.0 (1,480 trials), v0.4.0 (420 trials) & v0.3.0 (330 trials) receipt reconciliation (zero tokens)
python3 -m unittest benchmarks/live/test_run_tier2.py -v
python3 benchmarks/live/verify_v050_receipts.py
python3 benchmarks/live/verify_v040_receipts.py
python3 benchmarks/live/verify_v030_receipts.py

# Fast live preflight (reuses run_trial's exact command builder across MCP, A-lean, hook/coinstalled, and OS sandboxes)
python3 benchmarks/live/run_tier2.py --bin ./mnai --providers claude,codex,gemini --suites S1,S2,S3,S4,S5,S6,NC --preflight
```

If you prefer **read-only Arm A trials only** (no workspace write permissions on Arm A), pass `--suites S1,S2,S3,NC --providers claude,codex` (note: Gemini `agy` uses `--sandbox` workspace confinement rather than a strict read-only filesystem flag):

```sh
# Read-only suites only (claude/codex; Claude runs A, A-lean, B by default via --arms auto)
python3 benchmarks/live/run_tier2.py \
  --bin ./mnai \
  --suites S1,S2,S3,S6,NC \
  --providers claude,codex \
  --runs 3 \
  --out-dir ./tier2_readonly_out

# Full v0.5.0 (v3) suite (S1-S5 + S6 + NC, N=10; optional --s5-repo and --s6-jq-repo for offline runs)
python3 benchmarks/live/run_tier2.py \
  --bin ./mnai \
  --suites S1,S2,S3,S4,S5,S6,NC \
  --providers claude,codex,gemini \
  --runs 10 \
  --out-dir ./tier2_v050_out

# Co-installed Arm C sub-experiment (exact v0.5.0 360-trial reproduction: 6 suites x 3 providers x N=5)
python3 benchmarks/live/run_tier2.py \
  --bin ./mnai \
  --suites S1,S3,S6_J3,S6_L3,S6_D1,S6_D2 \
  --providers claude,codex,gemini \
  --arms coinstalled \
  --runs 5 \
  --out-dir ./tier2_coinstalled_out

# Complementary neutral-prompt S4-atomic sub-experiment (N=5)
python3 benchmarks/live/run_s4_atomic.py \
  --bin ./mnai \
  --suites S4 \
  --providers claude,codex,gemini \
  --runs 5 \
  --out-dir ./tier2_s4_atomic_out
```

**Manifest & provenance verification:** In `v3` (`mnai.bench.tier2.manifest.v3`), `--write-manifest ./my_manifest_v3.json` freezes `run_tier2.py`, `s6_neutral.py` (`s6_neutral_sha256`), `host_env.py`, `mnai`, all selected suite prompts (`S1`–`S6`, `NC`), fixture/repo digests, pre-registered comparisons, and CLI versions, and `--manifest ./my_manifest_v3.json` verifies every field before running. Passing `--manifest benchmarks/live/frozen_manifest_v0.4.0.json` or `--manifest benchmarks/live/frozen_manifest.json` on `v0.5.0` fails closed intentionally because those manifests pin the immutable `v0.4.0` (`mnai.bench.tier2.manifest.v2`, runner `bad16cb740859a3a...`) and `v0.3.0` (`58a9041ccdd38b39...`) runners and binaries (check out tag `v0.4.0` or `v0.3.0` to re-run under those frozen runners, or run `verify_v040_receipts.py` / `verify_v030_receipts.py` directly on `main` to verify the published archives offline). See the [Benchmarks Wiki page](https://github.com/jamese24/mnai/wiki/Benchmarks) for full formatted `v0.4.0` and `v0.3.0` tables and analysis.

## Harness Errata & `v0.3.0` Pricing Reconciliation (2026-12-17)

- **Immutable `v0.3.0` provenance:** Tag `v0.3.0` is an immutable release (`mnai.c`, `mnai.h`, tests, release binaries, `frozen_manifest.json`, `summary_n10.json`, `summary_s4_atomic_n5.json`, and `receipts_v0.3.0_*.jsonl` remain untouched).
- **`v0.3.0` API-equivalent pricing erratum (reconciled in `v0.4.0`+):** The immutable `v0.3.0` `frozen_manifest.json` used outdated reference pricing for `claude-sonnet-5-5` (`$3.00` in / `$0.30` cache read / `$3.75` 5-minute cache write / `$15.00` out), `gpt-6.2-sol`, and `gemini-4-neon`, which caused the `-19%` to `+1%` gap previously noted between our 4-bucket USD estimate and Claude Code's `total_cost_usd`. Using the verified Dec 2026 `claude-sonnet-5-5` rates (`$2.00` in / `$0.10` cache read / `$4.00` 1-hour cache write at `2x` input / `$10.00` out), our 4-bucket formula reconciles Claude Code's `total_cost_usd` to `6+` decimal places (`max diff $0.0000005` across all `180/180` `v0.4.0` Claude trials and verified `v0.3.0` receipts). `run_tier2.py` (`mnai.bench.tier2.v3`) and `frozen_manifest_v0.4.0.json` record all three provider rows with source URLs and retrieval date (`2026-12-17`) in `api_pricing_metadata`; published `v0.3.0` USD figures should be read with this erratum (token counts and pass/boundary rates in `v0.3.0` are completely unaffected).
- **`v0.4.0` (`v2`) harness upgrades (preserved in `receipts_v0.4.0_n10.jsonl`):** Addressed fresh-install Claude Code `--allowedTools mcp__mnai` portability, Claude A/`A-lean` `--strict-mcp-config` isolation, fail-closed Claude `S4`/`S5` + `agy` + per-pass read-only `S5`-grader OS sandboxing, non-`$TMPDIR` trial/cache/grader workspaces, seeded cyclic arm-order rotation, `stream-json` tool-call/denial/secret-context telemetry across providers, workspace-scoped `agy` `read_file` hooking, strict version-paired aggregation with 95% CIs, `--preflight`, and full `420`-trial `v0.4.0` + `330`-trial `v0.3.0` sanitized per-trial JSONL receipts.
