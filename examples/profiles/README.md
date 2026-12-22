# Turnkey Client Profiles for `mnai`

Drop-in configuration templates for **Claude Code**, **Antigravity CLI (`agy`)**, and **Codex CLI**.

Each client supports two deployment modes:

1. **Zero-shell MCP-only mode (strongest isolation):** Built-in shell and direct file tools are stripped from the agent's tool menu so every workspace read, search, query, and staged edit passes through `mnai mcp-serve` (with OS no-follow path checks, 19-pattern canonical secret denylist, inline redaction, and live-file immutability under `.mnai-stage/` until an explicit operator `mnai apply`).
2. **Co-installed guarded mode (defense-in-depth):** Built-in tools remain available alongside `mnai` MCP, guarded by the CLI-only `mnai hook` `PreToolUse` handler (`--guard-only` blocks secret filenames, workspace escapes, and shell commands referencing secret paths/tokens; `--reroute` redirects built-in file/search/shell tools to `mnai` MCP tools).

Starting in `v0.8.0`, `mnai mcp-serve` and `mnai hook ... --reroute` **default to compact `1`/`2`-tool mode**, exposing and permitting strictly **1** tool (`workspace_batch`, which supports all 9 read-only ops including `calc`) under `--read-only` or **2** tools (`workspace_batch` + `workspace_stage_edit`) under default/`--allow-stage`, failing closed (`-32001 DENY`) on all unadvertised tools while minimizing per-turn schema overhead. The legacy `-compact` templates remain supported as explicit backwards-compatible aliases (`--compact-mcp`), and operators who prefer the individual 10/12-tool menu can pass `--full-mcp` to `mcp-serve` and `hook --reroute`. Note: the default read-only templates use `--read-only` (1 tool: `workspace_batch`), so operators pairing them with `mnai hook --reroute` for staged edits should replace `--read-only` with `--allow-stage` to expose `workspace_stage_edit`.

> **Honest security note on `mnai hook`:** `--guard-only` and `--reroute` are fast (`<3 ms`) defense-in-depth `PreToolUse` checks. Hook path-argument screening inspects explicit tool path/command arguments and does **not** perform recursive directory traversal inside native search tools (such as `Grep` or `grep -r` over a directory containing secrets), and lexical shell command inspection (`Bash` / `run_command`) cannot defeat obfuscation, dynamic indirection, or sub-interpreters (`python3 -c ...`). Strict recursive secret isolation is enforced by `mnai`'s own `workspace_search`, `workspace_read`, and `workspace_query` tools — when you need hard secret-boundary enforcement and zero-shell guarantees, use **Zero-shell MCP-only mode** paired with an OS sandbox.
>
> **Choosing between `mnai` and trimming built-in tools:** If your only goal is reducing Claude Code token usage on read-only tasks and shell access is acceptable, trimming Claude's built-in tool menu (for example, `claude --tools "Bash,Read"`) removes default tool-menu overhead directly and can use fewer tokens than `mnai` on tasks that benefit from ad-hoc shell scripting (optionally paired with `mnai hook --claude --guard-only` as a lightweight safety net, subject to the lexical-hook limits above). Choose **`mnai` Zero-shell MCP-only mode** when you want hard secret-boundary enforcement, zero shell execution, path/symlink confinement, and non-destructive staged edits (`stage` -> human `apply`) without paying default-menu token overhead.

## Claude Code (`claude-code/`)

- **Zero-shell MCP-only:** Copy `.mcp.json` into your workspace (replace `--read-only` with `--allow-stage` if you want staged edits) and run:
  ```sh
  claude --tools "" --mcp-config .mcp.json --strict-mcp-config --allowedTools mcp__mnai
  ```
- **Co-installed guarded (`--guard-only`):** Copy `settings-guard-only.json` to `.claude/settings.json` (and `.mcp.json` to your workspace root).
- **Co-installed reroute (`--reroute`):** Copy `settings-reroute.json` to `.claude/settings.json` (and `.mcp.json` to your workspace root).
- **Compact `1`/`2`-tool (`--compact-mcp`):** Use `.mcp-compact.json` (in place of `.mcp.json`) for zero-shell MCP-only, and pair it with `settings-reroute-compact.json` copied to `.claude/settings.json` (`mnai hook --claude --reroute --compact-mcp`) for co-installed reroute.

## Antigravity CLI (`antigravity/`)

- **Zero-shell MCP-only:** Copy `plugins/mnai/` into `.agents/plugins/mnai/`, `agents/mnai-arm-b.md` into `.agents/agents/mnai-arm-b.md`, and `hooks-reroute.json` into `.agents/hooks.json`, then run:
  ```sh
  agy --agent mnai-arm-b --sandbox
  ```
  (`mnai-arm-b` retains only `read_file` so Antigravity's lazy MCP loader can inspect `mnai` tool descriptors under `~/.gemini/`, while `mnai hook --agy --reroute` denies and reroutes any workspace `read_file` call to `workspace_read`.)
- **Co-installed guarded / reroute:** Copy `plugins/mnai/` into `.agents/plugins/mnai/` and copy either `hooks-guard-only.json` or `hooks-reroute.json` to `.agents/hooks.json`. Note that `mnai hook --agy` exits `0` with strict `{"decision":"allow"|"deny","reason":"..."}` JSON so `agy` enforces denials fail-closed (non-zero exits in workspace hooks fail open in `agy`).
- **Compact `1`/`2`-tool (`--compact-mcp`):** Copy `plugins/mnai/mcp_config-compact.json` as `.agents/plugins/mnai/mcp_config.json` and copy `hooks-reroute-compact.json` as `.agents/hooks.json` (`mnai hook --agy --reroute --compact-mcp`, redirecting workspace file/search/list/shell tools to `workspace_batch` and edit/write tools to `workspace_stage_edit`).
- **`PATH` / binary-path requirement:** Because Antigravity (`agy`) executes `.agents/hooks.json` with OS CWD set to `.agents/`, using `"command": "mnai ..."` in `hooks-guard-only.json`, `hooks-reroute.json`, `hooks-reroute-compact.json`, `plugins/mnai/mcp_config.json`, and `plugins/mnai/mcp_config-compact.json` requires `mnai` to be installed on `PATH` (or replaced with an absolute binary path).

## Codex CLI (`codex/`)

- Copy `config.toml` into `.codex/config.toml` (disables `plugins`, `apps`, and `sleep_tool` to reduce per-request fixed schema overhead), or copy `config-compact.toml` into `.codex/config.toml` for opt-in `1`/`2`-tool `--compact-mcp` mode.
- **Zero-shell MCP-only:** Launch Codex with:
  ```sh
  codex exec --sandbox read-only \
    --disable shell_tool --disable unified_exec \
    --disable plugins --disable apps --disable sleep_tool \
    "<prompt>"
  ```
