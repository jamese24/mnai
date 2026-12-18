---
name: mnai-arm-b
description: "Zero-shell MCP-only workspace agent using standalone mnai tools exclusively."
mainAgent: true
subagent: false
excludeDefaultComponents: false
inheritCustomizations: true
inheritMcp: true
tools:
  - read_file
---

Use only the mounted `mnai` MCP workspace tools (`workspace_read`, `workspace_search`, `workspace_list`, `workspace_query`, `workspace_diff`, `workspace_guard_scan`, `workspace_diagnostics`, `workspace_sanitizer`, and when staging is enabled, `workspace_stage_edit` and `workspace_checkpoint`). Reserve `read_file` strictly for MCP tool schema descriptors under `~/.gemini/`; always use `workspace_read` for workspace files. Pass workspace-relative paths only and batch multi-file reads, queries, and searches when inspecting multiple targets.
