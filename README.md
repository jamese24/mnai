# Machine-Native AI Toolkit (mnai)

Development preview. Interfaces can change. The CLI builds with a C17 compiler and has no runtime dependencies. Code is licensed under Apache-2.0.

## Try it

Run `make` and `./mnai selftest` in a disposable directory. Use workspace-relative paths. The optional reference decoder uses Python 3 and its standard library.

- `./mnai code-slice example.c 3 8` writes lines 3 through 8 exactly. `transcript-slice` has the same syntax. Both require UTF-8 text without NUL bytes. Lines end in LF or CRLF and the last newline is optional. Inputs over 16 MiB, outputs over 64 KiB and incomplete ranges fail without a partial excerpt.
- `./mnai fold example.c sample.bin` writes a checksummed container. `./mnai unfold sample.bin` restores the content. See FORMAT_SPEC.md.
- `./mnai ctx-meter 16` evaluates a call count. It does not measure provider tokens.

## Limits

The plan, stepback, session and compact-hook commands are reserved and exit 2. The experimental stdio bridge does not establish protocol conformance or process isolation. Use test data. Do not rely on path checks as a sandbox.

## Origin and review

These files are generated deterministically with a template-based emitter that validates a machine-native specification. The compiler and specification will be published under Apache-2.0. This project uses AI assistance. Release policy requires human review for anything that cannot be tested.

## Workspace operations

Use a disposable workspace with a single writer. File outputs of fold, unfold, text checkpoint and resume require fresh destinations. Use checkpoint --workspace for a workspace digest. It compares two scans and refuses an incomplete or changing manifest. This covers regular files and raw staged proposals. It excludes Git directories, dotenv files and internal metadata. It cannot provide an atomic filesystem snapshot.

Use stage --dry-run PATH CONTENT to preview and stage PATH CONTENT to propose. Bridge stage calls require a Boolean dry_run. Start mcp-serve with --allow-stage to permit proposals. This authorizes that process, so the caller must obtain any per-edit consent externally. The workspace checkpoint tool can write its internal receipt even without this flag. Start mcp-serve with --read-only to restrict the bridge to zero-write tools. Pass --workspace DIR to mcp-serve to set the workspace root directory when the host launches the bridge from another directory. By default mcp-serve emits MCP 2025-11-25 CallToolResult frames (content plus structuredContent) with readOnlyHint annotations and _meta tolerance; pass --raw-parity for raw CLI JSON results. Optional 1-based start_line/end_line on read and workspace_read slice UTF-8 files up to 16 MiB within the 64 KiB output cap. The bridge accepts up to 4094 bytes per frame including JSON metadata. Use forward slashes in relative paths. Proposals are limited to 64 KiB of UTF-8 text. The original file can contain up to 1 MiB. Diff compares bytes before redaction. It shows one hunk with three context lines at each end where possible. Only byte-identical outer lines can be omitted. The printed lines normalize line endings. Check eol_changed and the revision hashes before approval. The base revision is fixed per path and proposal, so repeating the same edit against changed content can return a stale revision error. Legacy proposals without revision evidence require a fresh review. Keep revision metadata private.

Search returns up to 64 matching lines per page in redacted UTF-8 text. Pass the returned next_cursor using search PATTERN [DIR] --cursor VALUE or the cursor field on the bridge. Reuse the same query and directory. The cursor is bound to the scanned revisions. Follow has_more and check complete on the last page. Limits are 16 directory levels, 4096 files and 16 MiB per file (stream-scanned line by line, supporting directory or single-file path targets). Use list [DIR] [--cursor VALUE] or workspace_list for sorted paths, byte sizes, line counts, and SHA-256 digests. Omissions are counted separately. Missing hits outside that scope establish nothing. Use guard --json PATH to include the digest of scanned bytes.
