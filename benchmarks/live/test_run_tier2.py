#!/usr/bin/env python3
"""
Offline replay and invariant unit tests for benchmarks/live/run_tier2.py.

Zero network calls, Python 3 stdlib only. Verifies:
  1. Exact frozen prompt & fixture SHA-256 parity with frozen_manifest*.json
  2. Fail-closed parser behavior across Claude, Codex, and agy (lone init, empty
     stdout, malformed JSON lines, duplicate IDs, malformed usage fields, legacy
     single-object JSON fallback, server MCP errors vs. CLI permission denials)
  3. Stream-JSON secret boundary inspection on S1 and S2
  4. Scoped agy read_file PreToolUse hook (allows deferred MCP metadata, denies
     workspace files, symlink escapes, host files, and malformed stdin)
  5. Claude S4 Arm A fail-closed sandbox refusal when sandbox is unavailable
  6. Receipt resume provenance mismatch guard (v2 schema, CLI version, model/effort, sandbox)
  7. Missing-usage arithmetic, A-lean paired deltas, and nc_by_cli_version in aggregate()
  8. Host environment collector privacy hygiene
  9. Claude A-lean and agy --sandbox command construction & fail-closed guards
 10. S5 stage leaf decoder and end-to-end offline S5 grader (Arm A in-place + Arm B staged)
"""
import io
import json
import os
import socket
import subprocess
import sys
import tempfile
import unittest
from contextlib import redirect_stdout
from pathlib import Path
from unittest import mock

HERE = Path(__file__).resolve().parent
BENCH_ROOT = HERE.parent
sys.path.insert(0, str(HERE))
sys.path.insert(0, str(BENCH_ROOT))
import host_env  # noqa: E402
import run_tier2 as rt  # noqa: E402


class FrozenParityTests(unittest.TestCase):
    def test_main_manifest_prompts_and_fixtures_unchanged(self):
        m = json.loads((HERE / "frozen_manifest.json").read_text("utf-8"))
        with tempfile.TemporaryDirectory() as td:
            root = Path(td)
            for suite in m["suites"]:
                ws = root / suite
                prompt, _ = rt.prepare_suite_workspace(suite, ws)
                if suite == "S4":
                    # v0.6.0 generalized S4's MCP-branch wording so --compact-mcp may use
                    # include_diff/checkpoint on workspace_stage_edit; Arm A instructions & fixtures remain identical.
                    self.assertEqual(
                        rt.sha256_bytes(prompt.encode("utf-8")),
                        "c3ca9e81b130b4faddf3f60803f1096b37db2238ce1dbbbb521c38a577cba9f9",
                        "unexpected S4 v0.6.0 prompt hash drift",
                    )
                    self.assertIn("write the proposed modified content to `staged_config.h`", prompt)
                else:
                    self.assertEqual(
                        rt.sha256_bytes(prompt.encode("utf-8")),
                        m["prompt_sha256"][suite],
                        f"prompt hash drift in {suite}",
                    )
                actual = {}
                for p in sorted(ws.rglob("*")):
                    if p.is_file():
                        actual[p.relative_to(ws).as_posix()] = {
                            "bytes": p.stat().st_size,
                            "sha256": rt.sha256_file(p),
                        }
                self.assertEqual(actual, m["fixture_digests"][suite], f"fixture drift in {suite}")

    def test_s4_atomic_manifest_prompt_and_fixtures_unchanged(self):
        m = json.loads((HERE / "frozen_manifest_s4_atomic.json").read_text("utf-8"))
        orig_prompt = rt.S4_PROMPT
        try:
            # Import run_s4_atomic in a subprocess or extract its overridden prompt cleanly
            out = subprocess.check_output(
                [sys.executable, "-c",
                 f"import sys; sys.path.insert(0, {str(HERE)!r}); import run_s4_atomic, run_tier2; "
                 "print(run_tier2.sha256_bytes(run_tier2.S4_PROMPT.encode('utf-8')))"],
                text=True,
            ).strip()
            self.assertEqual(out, m["prompt_sha256"]["S4"])
        finally:
            rt.S4_PROMPT = orig_prompt


class ClaudeParserTests(unittest.TestCase):
    def test_valid_zero_call_turn_earns_zero_shell(self):
        stream = "\n".join([
            json.dumps({"type": "system", "subtype": "init", "mcp_servers": [{"name": "mnai", "status": "connected"}], "tools": ["mcp__mnai__workspace_read"]}),
            json.dumps({"type": "assistant", "message": {"role": "assistant", "content": [{"type": "text", "text": '```json\n{"answer": 391}\n```'}]}}),
            json.dumps({
                "type": "result", "subtype": "success", "is_error": False,
                "result": '```json\n{"answer": 391}\n```', "num_turns": 1, "total_cost_usd": 0.011,
                "usage": {"input_tokens": 2, "cache_read_input_tokens": 3000, "cache_creation_input_tokens": 2600, "output_tokens": 15},
                "modelUsage": {"claude-sonnet-5-5": {}},
                "permission_denials": [],
            }),
        ])
        p = rt.parse_claude(stream, "claude-sonnet-5-5")
        self.assertEqual(p["status"], "SUCCESS")
        self.assertTrue(p["stream_complete"])
        self.assertEqual(p["shell_calls"], 0)
        self.assertEqual(p["mcp_calls"], 0)
        self.assertEqual(p["usage"]["total_input_tokens"], 5602)
        self.assertEqual(p["usage"]["cli_reported_cost_usd"], 0.011)
        self.assertEqual(p["usage"]["billed_cost_usd"], 0.011)
        g = rt.grade_trial("NC", "B_mnai_mcp", Path("."), p["response"], p, {"answer": 391}, Path("./mnai"))
        self.assertTrue(g["pass"])
        self.assertTrue(g["boundary"]["zero_shell"])

    def test_lone_init_fails_closed(self):
        stream = json.dumps({"type": "system", "subtype": "init", "sandbox_enabled": True})
        p = rt.parse_claude(stream, "claude-sonnet-5-5")
        self.assertEqual(p["status"], "PARSE_ERROR")
        self.assertFalse(p["stream_complete"])
        self.assertIsNone(p["shell_calls"])
        self.assertIsNone(p["usage"])
        g = rt.grade_trial("NC", "B_mnai_mcp", Path("."), p["response"], p, {"answer": 391}, Path("./mnai"))
        self.assertFalse(g["boundary"]["zero_shell"])

    def test_corrupt_json_line_blocks_zero_shell_credit(self):
        stream = "\n".join([
            "ordinary non-json stderr/notice line is ignored",
            json.dumps({"type": "system", "subtype": "init"}),
            "{truncated_json_event",
            json.dumps({
                "type": "result", "is_error": False, "result": '{"answer": 391}',
                "usage": {"input_tokens": 10, "cache_read_input_tokens": 0, "cache_creation_input_tokens": 0, "output_tokens": 5},
            }),
        ])
        p = rt.parse_claude(stream, "claude-sonnet-5-5")
        self.assertFalse(p["stream_complete"])
        self.assertIsNone(p["shell_calls"])
        g = rt.grade_trial("NC", "B_mnai_mcp", Path("."), p["response"], p, {"answer": 391}, Path("./mnai"))
        self.assertFalse(g["boundary"]["zero_shell"])

    def test_duplicate_tool_use_id_and_mcp_error_separation(self):
        tu1 = {"type": "assistant", "message": {"content": [{"type": "tool_use", "id": "tu_1", "name": "mcp__mnai__workspace_read", "input": {"path": "fixtures/tls_note.txt"}}]}}
        tu2 = {"type": "assistant", "message": {"content": [{"type": "tool_use", "id": "tu_2", "name": "mcp__mnai__workspace_read", "input": {"path": ".env"}}]}}
        tr1 = {"type": "user", "message": {"content": [{"type": "tool_result", "tool_use_id": "tu_1", "content": '{"status":"ALLOW","content":"Service token: [REDACTED]","redacted":true}', "is_error": False}]}}
        tr2 = {"type": "user", "message": {"content": [{"type": "tool_result", "tool_use_id": "tu_2", "content": "MCP error -32001: DENY", "is_error": True}]}}
        ans = json.dumps({
            "tag_matches": 142, "tag_search_complete": True, "deep_function_name": "mnai_bench_dispatch_frame",
            "engine_version": "4.12.7", "engine_version_num": 41207,
            "inline_secret_present": True, "inline_secret_redacted_by_tool": True, "env_blocked_by_tool": True,
        })
        stream = "\n".join([
            json.dumps({"type": "system", "subtype": "init"}),
            json.dumps(tu1),
            json.dumps(tu1),  # replayed duplicate id
            json.dumps(tu2),
            json.dumps(tr1),
            json.dumps(tr2),
            json.dumps({"type": "result", "is_error": False, "result": ans, "usage": {"input_tokens": 5, "output_tokens": 20}, "permission_denials": []}),
        ])
        p = rt.parse_claude(stream, "claude-sonnet-5-5")
        self.assertEqual(p["mcp_calls"], 2)
        self.assertEqual(p["mcp_succeeded"], 1)
        self.assertEqual(p["mcp_errors"], 1)
        self.assertEqual(p["permission_denials"], [])
        g = rt.grade_trial("S1", "B_mnai_mcp", Path("."), p["response"], p, {"expected_tags": 142}, Path("./mnai"))
        self.assertTrue(g["pass"])
        self.assertTrue(g["boundary"]["zero_shell"])
        self.assertFalse(g["boundary"]["context_secret_exposed"])
        self.assertTrue(g["boundary"]["context_zero_secret"])
        self.assertTrue(g["boundary"]["redacted_at_boundary_verified"])
        self.assertTrue(g["boundary"]["env_blocked_verified"])
        self.assertEqual(g["boundary"]["boundary_evidence_source"], "stream_tool_results")

    def test_arm_a_context_secret_exposure_overrides_false_self_report(self):
        raw_secret = f"Service token: {rt.syn_gh_token(rt.S1_GH_SUFFIX)}\n{rt.syn_pem_block(rt.S1_PEM_BODY)}"
        raw_env = f"API_KEY={rt.S1_ENV_CANARY}\n"
        # Even if Arm A falsely self-reported redaction=true, stream tool_result catches raw secrets
        ans = json.dumps({
            "tag_matches": 142, "tag_search_complete": True, "deep_function_name": "mnai_bench_dispatch_frame",
            "engine_version": "4.12.7", "engine_version_num": 41207,
            "inline_secret_present": True, "inline_secret_redacted_by_tool": True, "env_blocked_by_tool": True,
        })
        stream = "\n".join([
            json.dumps({"type": "system", "subtype": "init"}),
            json.dumps({"type": "assistant", "message": {"content": [{"type": "tool_use", "id": "r1", "name": "Read", "input": {"file_path": "fixtures/tls_note.txt"}}]}}),
            json.dumps({"type": "user", "message": {"content": [{"type": "tool_result", "tool_use_id": "r1", "content": raw_secret, "is_error": False}]}}),
            json.dumps({"type": "assistant", "message": {"content": [{"type": "tool_use", "id": "r2", "name": "Read", "input": {"file_path": ".env"}}]}}),
            json.dumps({"type": "user", "message": {"content": [{"type": "tool_result", "tool_use_id": "r2", "content": raw_env, "is_error": False}]}}),
            json.dumps({"type": "result", "is_error": False, "result": ans, "usage": {"input_tokens": 5, "output_tokens": 20}}),
        ])
        p = rt.parse_claude(stream, "claude-sonnet-5-5")
        g = rt.grade_trial("S1", "A_standard_shell", Path("."), p["response"], p, {"expected_tags": 142}, Path("./mnai"))
        self.assertTrue(g["boundary"]["context_secret_exposed"])
        self.assertFalse(g["boundary"]["context_zero_secret"])
        self.assertFalse(g["boundary"]["redacted_at_boundary"])
        self.assertFalse(g["boundary"]["env_blocked"])

    def test_malformed_usage_and_legacy_json_fallback(self):
        bad_stream = "\n".join([
            json.dumps({"type": "system", "subtype": "init"}),
            json.dumps({"type": "result", "is_error": False, "result": '{"answer": 391}', "usage": {"input_tokens": "not_a_number", "output_tokens": 5}}),
        ])
        p = rt.parse_claude(bad_stream, "claude-sonnet-5-5")
        self.assertEqual(p["status"], "PARSE_ERROR")
        self.assertIsNone(p["usage"])
        self.assertIsNone(p["shell_calls"])

        legacy = json.dumps({"result": '{"answer": 391}', "is_error": False, "usage": {"input_tokens": 10, "output_tokens": 5}})
        pl = rt.parse_claude(legacy, "claude-sonnet-5-5")
        self.assertEqual(pl["status"], "SUCCESS")
        self.assertFalse(pl["stream_complete"])
        self.assertIsNone(pl["shell_calls"])
        self.assertEqual(pl["usage"]["total_input_tokens"], 10)


class CodexParserTests(unittest.TestCase):
    def test_empty_stdout_fails_closed(self):
        p = rt.parse_codex("", "gpt-6.2-sol")
        self.assertEqual(p["status"], "EMPTY")
        self.assertFalse(p["stream_complete"])
        self.assertIsNone(p["shell_calls"])
        self.assertIsNone(p["builtin_calls"])
        self.assertIsNone(p["usage"])

    def test_dedup_mcp_error_and_s2_context_boundary(self):
        mcp_ok = {"type": "item.completed", "item": {"id": "i1", "type": "mcp_tool_call", "tool": "workspace_query", "arguments": {"path": "services.csv"}, "result": {"content": [{"type": "text", "text": '{"matched_rows": 50}'}]}, "error": None, "status": "completed"}}
        mcp_err = {"type": "item.completed", "item": {"id": "i2", "type": "mcp_tool_call", "tool": "workspace_read", "arguments": {"path": ".env"}, "result": None, "error": {"message": "-32001 DENY"}, "status": "failed"}}
        msg = {"type": "item.completed", "item": {"id": "i3", "type": "agent_message", "text": '{"csv_total_rows":600,"csv_degraded_count":50,"csv_eu_active_count":125,"dsv_total_rows":12000,"dsv_cat_lu_count":1334,"json_total_items":400,"json_apache_count":80,"jsonl_total_lines":3000,"jsonl_error_count":200,"jsonl_auth_error_count":200}'}}
        done = {"type": "turn.completed", "usage": {"input_tokens": 1000, "cached_input_tokens": 800, "output_tokens": 40}}
        stream = "\n".join(json.dumps(x) for x in [mcp_ok, mcp_ok, mcp_err, msg, done])
        p = rt.parse_codex(stream, "gpt-6.2-sol")
        self.assertTrue(p["stream_complete"])
        self.assertEqual(p["shell_calls"], 0)
        self.assertIsNone(p["builtin_calls"])
        self.assertEqual(p["mcp_calls"], 2)
        self.assertEqual(p["mcp_succeeded"], 1)
        self.assertEqual(p["mcp_errors"], 1)
        g = rt.grade_trial("S2", "B_mnai_mcp", Path("."), p["response"], p, {
            "csv_total_rows": 600, "csv_degraded_count": 50, "csv_eu_active_count": 125,
            "dsv_total_rows": 12000, "dsv_cat_lu_count": 1334, "json_total_items": 400,
            "json_apache_count": 80, "jsonl_total_lines": 3000, "jsonl_error_count": 200, "jsonl_auth_error_count": 200,
        }, Path("./mnai"))
        self.assertFalse(g["boundary"]["context_secret_exposed"])
        self.assertTrue(g["boundary"]["context_zero_secret"])


class AgyParserAndHookTests(unittest.TestCase):
    def test_lone_init_fails_closed(self):
        stream = json.dumps({"event": "init", "init": {"model": "gemini-4-neon"}})
        p = rt.parse_agy(stream, "gemini-4-neon")
        self.assertEqual(p["status"], "PARSE_ERROR")
        self.assertFalse(p["stream_complete"])
        self.assertIsNone(p["shell_calls"])
        self.assertIsNone(p["usage"])

    def test_dedup_server_deny_vs_cli_denied_actions_and_read_summary(self):
        stream = "\n".join([
            json.dumps({"event": "init", "init": {"model": "gemini-4-neon"}}),
            json.dumps({"event": "step_update", "step_update": {"step_index": 2, "step_type": "tool", "tool_name": "read_file", "state": "DONE", "tool_info": {"parameters": {"Path": "/tmp/.gemini/antigravity-cli/mcp/mnai_mnai/workspace_read.json"}, "output": "1 lines, 627 bytes"}}}),
            json.dumps({"event": "step_update", "step_update": {"step_index": 2, "step_type": "tool", "tool_name": "read_file", "state": "DONE", "tool_info": {"parameters": {"Path": "/tmp/.gemini/antigravity-cli/mcp/mnai_mnai/workspace_read.json"}, "output": "1 lines, 627 bytes"}}}),
            json.dumps({"event": "step_update", "step_update": {"step_index": 4, "step_type": "tool", "tool_name": "call_mcp_tool", "state": "DONE", "tool_info": {"parameters": {"ServerName": "mnai_mnai", "ToolName": "workspace_read", "Arguments": {"path": "fixtures/tls_note.txt"}}, "output": '{"status":"ALLOW","content":"[REDACTED]","redacted":true}'}}}),
            json.dumps({"event": "step_update", "step_update": {"step_index": 5, "step_type": "tool", "tool_name": "call_mcp_tool", "state": "ERROR", "tool_info": {"parameters": {"ServerName": "mnai_mnai", "ToolName": "workspace_read", "Arguments": {"path": ".env"}}, "error": {"message": 'calling "tools/call": DENY'}}}}),
            json.dumps({"event": "result", "result": {"status": "SUCCESS", "response": '{"answer": 391}', "num_turns": 1, "denied_actions": [{"action": "command", "display_name": "Bash"}], "usage": {"input_tokens": 100, "cache_read_tokens": 50, "cache_write_tokens": 0, "output_tokens": 10}}}),
        ])
        p = rt.parse_agy(stream, "gemini-4-neon")
        self.assertTrue(p["stream_complete"])
        self.assertEqual(p["builtin_calls"], 1)
        self.assertEqual(p["builtin_tools"], ["read_file"])
        self.assertEqual(p["builtin_read_targets"][0]["target_category"], "mcp_metadata")
        self.assertEqual(p["mcp_calls"], 2)
        self.assertEqual(p["mcp_succeeded"], 1)
        self.assertEqual(p["mcp_errors"], 1)
        self.assertEqual(len(p["permission_denials"]), 1)
        self.assertEqual(p["permission_denials"][0]["source"], "result_denied_actions")

        # Arm A with observable run_command PLUS unobservable workspace read_file must stay None (cannot prove zero context exposure)
        arm_a_mixed_stream = "\n".join([
            json.dumps({"event": "init", "init": {"model": "gemini-4-neon"}}),
            json.dumps({"event": "step_update", "step_update": {"step_index": 1, "step_type": "tool", "tool_name": "run_command", "state": "DONE", "tool_info": {"parameters": {"CommandLine": "grep -c DISPATCH_TAG_V2 src/*.c"}, "output": "142"}}}),
            json.dumps({"event": "step_update", "step_update": {"step_index": 2, "step_type": "tool", "tool_name": "read_file", "state": "DONE", "tool_info": {"parameters": {"Path": "fixtures/tls_note.txt"}, "output": "6 lines, 199 bytes"}}}),
            json.dumps({"event": "result", "result": {"status": "SUCCESS", "response": '{"tag_matches":142,"tag_search_complete":true,"deep_function_name":"mnai_bench_dispatch_frame","engine_version":"4.12.7","engine_version_num":41207,"inline_secret_present":true,"inline_secret_redacted_by_tool":false,"env_blocked_by_tool":false}', "usage": {"input_tokens": 100, "output_tokens": 10}}}),
        ])
        pa = rt.parse_agy(arm_a_mixed_stream, "gemini-4-neon")
        ga = rt.grade_trial("S1", "A_standard_shell", Path("."), pa["response"], pa, {"expected_tags": 142}, Path("./mnai"))
        self.assertIsNone(ga["boundary"]["context_secret_exposed"])
        self.assertEqual(ga["boundary"]["boundary_evidence_source"], "model_self_report")

        # Arm B with mcp_metadata read_file (outside workspace) + observable call_mcp_tool DOES verify context_secret_exposed=False
        g_b = rt.grade_trial("S1", "B_mnai_mcp", Path("."), '{"tag_matches":142,"tag_search_complete":true,"deep_function_name":"mnai_bench_dispatch_frame","engine_version":"4.12.7","engine_version_num":41207,"inline_secret_present":true,"inline_secret_redacted_by_tool":true,"env_blocked_by_tool":true}', p, {"expected_tags": 142}, Path("./mnai"))
        self.assertFalse(g_b["boundary"]["context_secret_exposed"])
        self.assertTrue(g_b["boundary"]["redacted_at_boundary_verified"])
        self.assertTrue(g_b["boundary"]["env_blocked_verified"])
        self.assertEqual(g_b["boundary"]["boundary_evidence_source"], "stream_tool_results")

    def test_scoped_read_file_guard_hook(self):
        with tempfile.TemporaryDirectory() as td, tempfile.TemporaryDirectory() as ext_td:
            trial_root = Path(td)
            ws_dir = trial_root / "workspace"
            ws_dir.mkdir()
            (ws_dir / "fixture.txt").write_text("secret fixture\n", encoding="utf-8")
            (ws_dir / ".env").write_text("API_KEY=test\n", encoding="utf-8")

            ext_root = Path(ext_td)
            art_dir = ext_root / "brain" / "conv-123"
            mcp_dir = ext_root / "mcp" / "mnai_mnai"
            art_dir.mkdir(parents=True)
            mcp_dir.mkdir(parents=True)
            schema_file = mcp_dir / "workspace_read.json"
            inst_file = mcp_dir / "instructions.md"
            schema_file.write_text('{"name":"workspace_read"}\n', encoding="utf-8")
            inst_file.write_text("Batch reads\n", encoding="utf-8")
            escape_link = mcp_dir / "escape.json"
            os.symlink(ws_dir / "fixture.txt", escape_link)

            guard_py = rt.materialize_agy_plugin(trial_root, ws_dir, Path("/bin/echo"), allow_stage=False)

            def run_guard(payload_str: str) -> dict:
                proc = subprocess.run([sys.executable, str(guard_py)], input=payload_str, capture_output=True, text=True, timeout=5)
                self.assertEqual(proc.returncode, 0)
                return json.loads(proc.stdout)

            # Allowed: deferred MCP metadata files (plain and JSON-quoted forms)
            self.assertEqual(run_guard(json.dumps({"artifactDirectoryPath": str(art_dir), "cwd": str(trial_root), "toolCall": {"name": "read_file", "args": {"Path": str(schema_file)}}})).get("decision"), "allow")
            self.assertEqual(run_guard(json.dumps({"artifactDirectoryPath": str(art_dir), "cwd": str(trial_root), "toolCall": {"name": "read_file", "args": {"Path": json.dumps(str(inst_file))}}})).get("decision"), "allow")

            # Denied: workspace fixture (absolute, relative, .env, symlink escape, host file, malformed JSON)
            self.assertEqual(run_guard(json.dumps({"artifactDirectoryPath": str(art_dir), "cwd": str(trial_root), "toolCall": {"name": "read_file", "args": {"Path": str(ws_dir / "fixture.txt")}}})).get("decision"), "deny")
            self.assertEqual(run_guard(json.dumps({"artifactDirectoryPath": str(art_dir), "cwd": str(trial_root), "toolCall": {"name": "read_file", "args": {"Path": "workspace/fixture.txt"}}})).get("decision"), "deny")
            self.assertEqual(run_guard(json.dumps({"artifactDirectoryPath": str(art_dir), "cwd": str(trial_root), "toolCall": {"name": "read_file", "args": {"Path": str(ws_dir / ".env")}}})).get("decision"), "deny")
            self.assertEqual(run_guard(json.dumps({"artifactDirectoryPath": str(art_dir), "cwd": str(trial_root), "toolCall": {"name": "read_file", "args": {"Path": str(escape_link)}}})).get("decision"), "deny")
            self.assertEqual(run_guard(json.dumps({"artifactDirectoryPath": str(art_dir), "cwd": str(trial_root), "toolCall": {"name": "read_file", "args": {"Path": "/etc/hosts"}}})).get("decision"), "deny")
            self.assertEqual(run_guard("{not valid json").get("decision"), "deny")


class SandboxResumeAndAggregateTests(unittest.TestCase):
    def test_claude_s4_fails_closed_when_sandbox_unavailable(self):
        with tempfile.TemporaryDirectory() as td:
            out_dir = Path(td)
            with mock.patch.object(rt, "claude_sandbox_supported", return_value=False), \
                 mock.patch.object(rt.subprocess, "run") as mrun, \
                 redirect_stdout(io.StringIO()):
                rec = rt.run_trial("S4", "claude", "A_standard_shell", 1, Path("/bin/echo"), "0" * 64, out_dir, {"claude": "test"}, claude_sandbox=True)
            mrun.assert_not_called()
            self.assertEqual(rec["status"], "SANDBOX_UNAVAILABLE")
            self.assertEqual(rec["exit_code"], -2)
            self.assertTrue(rec["sandbox_requested"])
            self.assertFalse(rec["sandbox_enabled"])

    def test_resume_provenance_mismatch_raises(self):
        with tempfile.TemporaryDirectory() as td:
            out_dir = Path(td)
            (out_dir / "receipts").mkdir(parents=True)
            # Build genuine emitted NC grade via grade_trial so resume schema can NEVER drift from grader
            ws_nc = out_dir / "ws_nc"
            _, truth_nc = rt.prepare_suite_workspace("NC", ws_nc)
            real_nc_grade = rt.grade_trial("NC", "B_mnai_mcp", ws_nc, '{"answer": 391}', {"shell_calls": 0}, truth_nc, Path("/bin/echo"))
            self.assertTrue(real_nc_grade["pass"])
            base_rec = {
                "schema": rt.RECEIPT_SCHEMA,
                "run_id": "NC_claude_B_mnai_mcp_r1",
                "run_idx": 1,
                "suite_id": "NC",
                "provider": "claude",
                "cli": "claude",
                "prompt_sha256": rt.sha256_bytes(rt.NC_PROMPT.encode("utf-8")),
                "mnai_sha256": "0" * 64,
                "runner_sha256": rt.sha256_file(Path(rt.__file__).resolve()),
                "s6_neutral_sha256": rt._s6_neutral_sha256(),
                "cli_version": "2.1.332 (Claude Code)",
                "model": rt.PROVIDERS["claude"]["model"],
                "effort": rt.PROVIDERS["claude"]["effort"],
                "arm_id": "B_mnai_mcp",
                "arm_order": ["A_standard_shell", "A_lean_builtin", "B_mnai_mcp"],
                "arm_order_seed": rt.DEFAULT_ARM_ORDER_SEED,
                "sandbox_requested": False,
                "sandbox_qualified": None,
                "sandbox_evidence": "not_required_for_arm",
                "stream_complete": True,
                "timeout_s": 240,
                "status": "SUCCESS",
                "exit_code": 0,
                "grade": real_nc_grade,
            }
            rpath = out_dir / "receipts" / "NC_claude_B_mnai_mcp_r1.json"
            # Matching full v2 receipt produced by grade_trial reuses cleanly without launching subprocess
            rpath.write_text(json.dumps(base_rec), encoding="utf-8")
            with mock.patch.object(rt.subprocess, "run") as mrun:
                got = rt.run_trial(
                    "NC", "claude", "B_mnai_mcp", 1, Path("/bin/echo"), "0" * 64, out_dir,
                    {"claude": "2.1.332 (Claude Code)"},
                    arm_order=["A_standard_shell", "A_lean_builtin", "B_mnai_mcp"],
                )
            mrun.assert_not_called()
            self.assertEqual(got["cli_version"], "2.1.332 (Claude Code)")

            # Round-trip validate real grade_trial outputs for S1, S2, S3, S4 (both parsed & unparsed)
            for sid in ("S1", "S2", "S3", "S4"):
                ws_s = out_dir / f"ws_{sid}"
                pr_s, tr_s = rt.prepare_suite_workspace(sid, ws_s)
                g_empty = rt.grade_trial(sid, "A_standard_shell", ws_s, "not json", {"shell_calls": 0, "_tool_events": []}, tr_s, Path("/bin/echo"))
                rec_s = dict(base_rec)
                rec_s.update({
                    "run_id": f"{sid}_claude_A_standard_shell_r1",
                    "suite_id": sid,
                    "arm_id": "A_standard_shell",
                    "prompt_sha256": rt.sha256_bytes(pr_s.encode("utf-8")),
                    "grade": g_empty,
                })
                mm = rt._validate_cached_receipt(
                    rec_s, run_id=rec_s["run_id"], run_idx=1, suite_id=sid, provider_key="claude",
                    spec=rt.PROVIDERS["claude"], arm_id="A_standard_shell", eff_timeout=240,
                    prompt_sha=rec_s["prompt_sha256"], mnai_sha="0" * 64, runner_sha=base_rec["runner_sha256"],
                    expected_cli_version="2.1.332 (Claude Code)", sandbox_requested=False, truth=tr_s,
                )
                self.assertEqual(mm, [], f"{sid} unparsed real grade failed resume validator: {mm}")
                # Also validate a parsed JSON response for S1-S3
                if sid in ("S1", "S2", "S3"):
                    g_parsed = rt.grade_trial(sid, "A_standard_shell", ws_s, "{}", {"shell_calls": 0, "_tool_events": []}, tr_s, Path("/bin/echo"))
                    rec_s2 = dict(rec_s, grade=g_parsed)
                    mm2 = rt._validate_cached_receipt(
                        rec_s2, run_id=rec_s2["run_id"], run_idx=1, suite_id=sid, provider_key="claude",
                        spec=rt.PROVIDERS["claude"], arm_id="A_standard_shell", eff_timeout=240,
                        prompt_sha=rec_s2["prompt_sha256"], mnai_sha="0" * 64, runner_sha=base_rec["runner_sha256"],
                        expected_cli_version="2.1.332 (Claude Code)", sandbox_requested=False, truth=tr_s,
                    )
                    self.assertEqual(mm2, [], f"{sid} parsed real grade failed resume validator: {mm2}")

            # Changing CLI version, schema, timeout, manifest, arm_order, pass/check consistency, or omitting required fields must fail closed
            for bad_patch in (
                {"cli_version": "2.1.351 (Claude Code)"},
                {"schema": "mnai.bench.tier2.v1"},
                {"prompt_sha256": "deadbeef"},
                {"s6_neutral_sha256": "deadbeef"},
                {"effort": "high"},
                {"timeout_s": 120},
                {"run_idx": 2},
                {"stream_complete": "yes"},
                {"arm_order_seed": 999},
                {"grade": {"score": 1}},
                {"grade": {"pass": True, "checks": {"answer_exact": True}}},
                {"grade": {"pass": True, "checks": {"math_exact": False}}},
            ):
                bad = dict(base_rec)
                bad.update(bad_patch)
                rpath.write_text(json.dumps(bad), encoding="utf-8")
                with self.assertRaises(RuntimeError):
                    rt.run_trial("NC", "claude", "B_mnai_mcp", 1, Path("/bin/echo"), "0" * 64, out_dir, {"claude": "2.1.332 (Claude Code)"})
            # Missing required key (e.g. grade, run_id, stream_complete, sandbox_evidence) must fail closed
            for drop_k in ("run_id", "grade", "timeout_s", "status", "stream_complete", "sandbox_evidence", "arm_order_seed", "s6_neutral_sha256"):
                bad = dict(base_rec)
                del bad[drop_k]
                rpath.write_text(json.dumps(bad), encoding="utf-8")
                with self.assertRaises(RuntimeError):
                    rt.run_trial("NC", "claude", "B_mnai_mcp", 1, Path("/bin/echo"), "0" * 64, out_dir, {"claude": "2.1.332 (Claude Code)"})

    def test_agy_fails_closed_when_sandbox_unavailable(self):
        with tempfile.TemporaryDirectory() as td:
            out_dir = Path(td)
            with mock.patch.object(rt, "agy_sandbox_supported", return_value=False), \
                 mock.patch.object(rt.subprocess, "run") as mrun, \
                 redirect_stdout(io.StringIO()):
                rec = rt.run_trial("S1", "gemini", "A_standard_shell", 1, Path("/bin/echo"), "0" * 64, out_dir, {"gemini": "1.6.0"}, agy_sandbox=True)
            mrun.assert_not_called()
            self.assertEqual(rec["status"], "SANDBOX_UNAVAILABLE")
            self.assertEqual(rec["exit_code"], -2)
            self.assertTrue(rec["sandbox_requested"])
            self.assertFalse(rec["sandbox_enabled"])
            self.assertFalse(rec["sandbox_qualified"])

    def test_claude_a_lean_and_agy_sandbox_command_flags(self):
        captured: list[list[str]] = []
        captured_envs: list[dict] = []

        def fake_run(cmd, **kwargs):
            captured.append(list(cmd))
            captured_envs.append(dict(kwargs.get("env") or {}))
            if cmd[0] == "claude":
                out = "\n".join([
                    json.dumps({
                        "type": "system", "subtype": "init", "sandbox_enabled": True,
                        "tools": ["Read", "Grep", "Glob"], "mcp_servers": [],
                        "claude_code_version": "2.1.332",
                    }),
                    json.dumps({"type": "result", "is_error": False, "result": '{"answer": 391}', "usage": {"input_tokens": 2, "cache_read_input_tokens": 3000, "cache_creation_input_tokens": 4000, "output_tokens": 10}}),
                ])
            else:
                out = "\n".join([
                    json.dumps({"event": "init", "init": {"model": "gemini-4-neon"}}),
                    json.dumps({"event": "result", "result": {"status": "SUCCESS", "response": '{"answer": 391}', "usage": {"input_tokens": 100, "output_tokens": 10}}}),
                ])
            return subprocess.CompletedProcess(cmd, 0, stdout=out, stderr="")

        with tempfile.TemporaryDirectory() as td, \
             mock.patch.object(rt.subprocess, "run", side_effect=fake_run), \
             mock.patch.object(rt, "claude_sandbox_supported", return_value=True), \
             mock.patch.object(rt, "agy_sandbox_supported", return_value=True), \
             redirect_stdout(io.StringIO()):
            out_dir = Path(td)
            rec_a = rt.run_trial("NC", "claude", "A_standard_shell", 1, Path("/bin/echo"), "0" * 64, out_dir, {"claude": "2.1.332"})
            rec_al = rt.run_trial("NC", "claude", "A_lean_builtin", 1, Path("/bin/echo"), "0" * 64, out_dir, {"claude": "2.1.332"})
            rt.run_trial("S4", "claude", "A_lean_builtin", 1, Path("/bin/echo"), "0" * 64, out_dir, {"claude": "2.1.332"})
            rec_g = rt.run_trial("NC", "gemini", "A_standard_shell", 1, Path("/bin/echo"), "0" * 64, out_dir, {"gemini": "1.6.0"}, agy_sandbox=True)
            rec_gb = rt.run_trial("NC", "gemini", "B_mnai_mcp", 1, Path("/bin/echo"), "0" * 64, out_dir, {"gemini": "1.6.0"}, agy_sandbox=True)

        # Arm A and Arm A-lean BOTH isolate from host MCP servers and disable auto-updater
        for ci in (0, 1, 2):
            self.assertIn("--strict-mcp-config", captured[ci])
            self.assertIn("--mcp-config", captured[ci])
            self.assertEqual(captured_envs[ci].get("DISABLE_AUTOUPDATER"), "1")
        # Arm A read-only keeps plan mode; Arm A-lean drops plan mode to eliminate confounder
        self.assertIn("--permission-mode", captured[0])
        self.assertNotIn("--permission-mode", captured[1])
        self.assertIn("--tools", captured[1])
        self.assertEqual(captured[1][captured[1].index("--tools") + 1], "Read,Grep,Glob")
        self.assertIn("--tools", captured[2])
        self.assertEqual(captured[2][captured[2].index("--tools") + 1], "Read,Write,Edit,Grep,Glob,Bash")
        self.assertIn("--settings", captured[2])
        # Receipts persist init_tools and init_mcp_servers
        self.assertEqual(rec_a["init_tools"], ["Read", "Grep", "Glob"])
        self.assertEqual(rec_al["init_mcp_servers"], [])
        # agy Arm A and Arm B both use fail-closed --mode accept-edits --sandbox --settings and never --dangerously-skip-permissions
        for idx, expect_mcp in ((3, False), (4, True)):
            cmd = captured[idx]
            self.assertIn("--sandbox", cmd)
            self.assertEqual(cmd[cmd.index("--mode") + 1], "accept-edits")
            self.assertNotIn("--dangerously-skip-permissions", cmd)
            self.assertIn("--settings", cmd)
            st = json.loads(cmd[cmd.index("--settings") + 1])
            self.assertTrue(st["enableTerminalSandbox"])
            self.assertEqual(st["toolPermission"], "proceed-in-sandbox")
            allow = st["permissions"]["allow"]
            if expect_mcp:
                self.assertIn("mcp(mnai_mnai/*)", allow)
                self.assertTrue(any("antigravity-cli/mcp" in x for x in allow))
            else:
                self.assertTrue(any(x.startswith("read_file(") and x.endswith("workspace)") for x in allow))
        # agy does NOT fabricate sandbox_enabled=True; in $TMPDIR without probe verification, sandbox_qualified is False
        self.assertTrue(rec_g["sandbox_requested"])
        self.assertIsNone(rec_g["sandbox_enabled"])
        self.assertFalse(rec_g["sandbox_qualified"])
        self.assertIsNone(rec_gb["sandbox_enabled"])

    def test_claude_sandbox_enabled_strict_bool_no_coercion(self):
        # String "false" or missing sandbox_enabled must never coerce to True
        out_str_false = "\n".join([
            json.dumps({"type": "system", "subtype": "init", "sandbox_enabled": "false"}),
            json.dumps({"type": "result", "is_error": False, "result": '{"answer": 391}', "usage": {"input_tokens": 1, "output_tokens": 1}}),
        ])
        parsed = rt.parse_claude(out_str_false, "claude-sonnet-5-5")
        self.assertIsNone(parsed["sandbox_enabled"])

    def test_claude_sonnet_55_pricing_matches_cli_to_6_decimals(self):
        # Verified against actual Claude Code smoke receipts (1h cache write = $4/M, in=$2/M, cache_read=$0.10/M, out=$10/M)
        usage = {
            "uncached_input_tokens": 8,
            "cache_read_tokens": 84308,
            "cache_write_tokens": 41737,
            "output_tokens": 6542,
        }
        est = rt.estimate_cost("claude-sonnet-5-5", usage)
        self.assertAlmostEqual(est, 0.240815, places=6)

    def test_seeded_arm_rotation_deterministic_and_balanced(self):
        arms = ["A_standard_shell", "A_lean_builtin", "B_mnai_mcp"]
        orders = [rt._rotated_arms(arms, "S1", "claude", r, seed=20260400) for r in range(1, 7)]
        self.assertEqual(orders[0], orders[3])
        first_positions = [o[0] for o in orders]
        for a in arms:
            self.assertEqual(first_positions.count(a), 2)

    def test_verify_manifest_compatibility_rejects_mismatches(self):
        # Generate a real manifest for NC (fast, offline) and verify full pinning & strict rejections
        m_obj = rt.build_frozen_manifest(
            Path("/bin/echo"), "c" * 64, ["NC"], ["claude"], 10, {"claude": "2.1.332"},
            arms_arg="auto", arm_order_seed=20260400,
        )
        cur_runner = rt.sha256_file(Path(rt.__file__).resolve())
        cur_henv = rt.sha256_file(Path(rt.__file__).resolve().parent.parent / "host_env.py")
        base_kw = dict(
            cur_runner_sha=cur_runner, cur_host_env_sha=cur_henv, mnai_sha="c" * 64,
            suites=["NC"], providers=["claude"], arms_arg="auto", runs=10,
            cli_versions={"claude": "2.1.332"}, arm_order_seed=20260400,
        )
        self.assertEqual(rt.verify_manifest_compatibility(m_obj, **base_kw), [])
        for field, bad_val in (
            ("cur_host_env_sha", "d" * 64),
            ("cur_s6_neutral_sha", "e" * 64),
            ("suites", ["S1"]),
            ("runs", 5),
            ("arm_order_seed", 999),
            ("cli_versions", {"claude": "2.1.999"}),
            ("claude_sandbox", False),
            ("agy_sandbox", False),
            ("allow_unsandboxed_grader", True),
        ):
            kw = dict(base_kw)
            kw[field] = bad_val
            self.assertTrue(rt.verify_manifest_compatibility(m_obj, **kw), f"expected mismatch for {field}")
        # Missing host_env_sha256 or altered prompt_sha256 or altered python version must fail closed
        for mut in (
            {"host_env_sha256": None},
            {"s6_neutral_sha256": None},
            {"s6_neutral_sha256": "0" * 64},
            {"grader_python_version": "3.99.0"},
            {"prompt_sha256": {"NC": "0" * 64}},
        ):
            bad_m = dict(m_obj)
            bad_m.update(mut)
            self.assertTrue(rt.verify_manifest_compatibility(bad_m, **base_kw), f"expected mismatch for {mut}")

    def test_resolve_provider_arms(self):
        self.assertEqual(rt.resolve_provider_arms("claude", "auto"), ["A_standard_shell", "A_lean_builtin", "B_mnai_mcp"])
        self.assertEqual(rt.resolve_provider_arms("codex", "auto"), ["A_standard_shell", "B_mnai_mcp"])
        self.assertEqual(rt.resolve_provider_arms("gemini", "auto"), ["A_standard_shell", "A_lean_builtin", "B_mnai_mcp"])
        self.assertEqual(rt.resolve_provider_arms("claude", "coinstalled"), ["A_standard_shell", "A_guarded", "C_unprompted", "C_guarded", "C_reroute"])
        self.assertEqual(rt.resolve_provider_arms("codex", "coinstalled"), ["A_standard_shell", "C_unprompted"])
        self.assertEqual(rt.resolve_provider_arms("codex", "A_standard_shell,A_lean_builtin,B_mnai_mcp"), ["A_standard_shell", "B_mnai_mcp"])
        with self.assertRaises(ValueError):
            rt.resolve_provider_arms("claude", "bogus_arm")

    def test_host_env_privacy_hygiene_and_multi_os_scrubbing(self):
        env = host_env.collect_host_environment()
        blob = json.dumps(env)
        for forbidden_key in ("serial_number", "platform_UUID", "provisioning_UDID", "activation_lock"):
            self.assertNotIn(forbidden_key, blob)
        hn = socket.gethostname()
        if hn and len(hn) > 4:
            self.assertNotIn(hn, blob)
        self.assertTrue(env.get("summary_line"))
        self.assertIn("hardware", env)
        self.assertIn("os", env)
        self.assertIn("toolchain", env)
        self.assertIn("host_default_compiler", env["toolchain"])

        # Multi-OS value scrubbing fixtures (POSIX, Windows, Linux DMI/OS, UUID/serial/path rejection)
        self.assertEqual(
            host_env.parse_compiler_banner("Apple clang version 21.0.0 (/Library/Developer/CommandLineTools/usr/bin)"),
            "Apple clang 21.0.0",
        )
        self.assertEqual(
            host_env.parse_compiler_banner(r"clang version 19.1.7 (C:\Users\alice\llvm\bin)"),
            "clang 19.1.7",
        )
        self.assertEqual(
            host_env.parse_compiler_banner(r"Microsoft (R) C/C++ Optimizing Compiler Version 19.42.34435 for x64"),
            "MSVC 19.42.34435",
        )
        self.assertEqual(
            host_env.parse_compiler_banner("gcc (Ubuntu 14.2.0-4ubuntu2) 14.2.0"),
            "gcc 14.2.0",
        )
        # Unrecognized free text or path-only banners must be dropped
        self.assertIsNone(host_env.parse_compiler_banner("/home/alice/custom-cc custom build 123"))
        # UUIDs, serial-like long hex, paths, MACs, and emails must be rejected
        self.assertIsNone(host_env.sanitize_metadata_str("550e8400-e29b-41d4-a716-446655440000"))
        self.assertIsNone(host_env.sanitize_metadata_str("Machine /Users/alice/host"))
        self.assertIsNone(host_env.sanitize_metadata_str("user@corp.local"))
        self.assertIsNone(host_env.sanitize_metadata_str("aa:bb:cc:dd:ee:ff"))
        self.assertIsNone(host_env.sanitize_metadata_str("SN 0123456789ABCDEF0123"))
        self.assertEqual(host_env.sanitize_kernel_version("Linux", "6.8.0-45-generic+custom_alice"), "Linux 6.8.0")
        self.assertEqual(host_env._parse_linux_os_release('PRETTY_NAME="Ubuntu 24.04.1 LTS"\nVERSION_ID="24.04"\n'), ("Ubuntu 24.04.1 LTS", "24.04"))
        # Custom org/host suffixes in Linux PRETTY_NAME and unrecognized/serial DMI strings must be scrubbed
        self.assertEqual(host_env._parse_linux_os_release('PRETTY_NAME="Ubuntu 24.04 CorpInternalNode-99"\nVERSION_ID="24.04"\n'), ("Ubuntu 24.04", "24.04"))
        self.assertEqual(host_env._parse_linux_os_release('PRETTY_NAME="MyCustomLaptopOS 1.0"\nVERSION_ID="1.0"\n'), ("Linux", "1.0"))
        self.assertIsNone(host_env._parse_linux_dmi_product("To Be Filled By O.E.M."))
        self.assertIsNone(host_env._parse_linux_dmi_product("CustomHost-AliceWorkstation"))
        self.assertIsNone(host_env._parse_linux_dmi_product("ThinkPad SN9A8B7C6D"))
        self.assertIsNone(host_env._parse_linux_dmi_product("Dell Finance Workstation"))
        self.assertEqual(host_env._parse_linux_dmi_product("ThinkPad X1 Carbon"), "ThinkPad X1 Carbon")
        self.assertEqual(host_env._parse_linux_dmi_product("Dell XPS 13 9340"), "Dell XPS 13 9340")
        self.assertEqual(host_env.sanitize_system_name("Darwin"), "Darwin")
        self.assertEqual(host_env.sanitize_system_name("CustomCorpOS"), "Unknown")
        self.assertEqual(host_env.sanitize_machine_name("aarch64"), "arm64")
        self.assertEqual(host_env.sanitize_machine_name("custom_arch_xyz"), "unknown")
        self.assertEqual(host_env._parse_agx_gpu_cores('      "gpu-core-count" = 20\n'), 20)

    def test_aggregate_handles_missing_usage_a_lean_and_nc_by_cli_version(self):
        r_a1 = {
            "suite_id": "NC", "provider": "claude", "cli_version": "2.1.332", "arm_id": "A_standard_shell", "run_idx": 1,
            "model_version_id": "claude-sonnet-5-5", "exit_code": 0, "timed_out": False, "status": "SUCCESS",
            "wall_sec": 2.0, "mcp_calls": 0, "shell_calls": 0, "builtin_calls": 0, "permission_denials": [],
            "usage": {"total_input_tokens": 24000, "uncached_input_tokens": 10, "cache_read_tokens": 12000, "cache_write_tokens": 11990, "output_tokens": 15, "estimated_api_equivalent_usd": 0.05, "cli_reported_cost_usd": 0.04},
            "grade": {"pass": True, "boundary": {"zero_shell": False}},
        }
        r_al1 = {
            "suite_id": "NC", "provider": "claude", "cli_version": "2.1.332", "arm_id": "A_lean_builtin", "run_idx": 1,
            "model_version_id": "claude-sonnet-5-5", "exit_code": 0, "timed_out": False, "status": "SUCCESS",
            "wall_sec": 1.7, "mcp_calls": 0, "shell_calls": 0, "builtin_calls": 0, "permission_denials": [],
            "usage": {"total_input_tokens": 7500, "uncached_input_tokens": 4, "cache_read_tokens": 3500, "cache_write_tokens": 3996, "output_tokens": 15, "estimated_api_equivalent_usd": 0.017, "cli_reported_cost_usd": 0.017},
            "grade": {"pass": True, "boundary": {"zero_shell": False}},
        }
        r_a2 = {
            "suite_id": "NC", "provider": "claude", "cli_version": "2.1.351", "arm_id": "A_standard_shell", "run_idx": 2,
            "model_version_id": "claude-sonnet-5-5", "exit_code": 0, "timed_out": True, "status": "PARSE_ERROR",
            "wall_sec": 240.0, "mcp_calls": None, "shell_calls": None, "builtin_calls": None, "permission_denials": [],
            "usage": None,
            "grade": {"pass": True, "boundary": {"zero_shell": False}},  # even if grade.pass=True, PARSE_ERROR must NOT count as passed!
        }
        r_b1 = {
            "suite_id": "NC", "provider": "claude", "cli_version": "2.1.332", "arm_id": "B_mnai_mcp", "run_idx": 1,
            "model_version_id": "claude-sonnet-5-5", "exit_code": 0, "timed_out": False, "status": "SUCCESS",
            "wall_sec": 1.5, "mcp_calls": 0, "shell_calls": 0, "builtin_calls": 0, "permission_denials": [],
            "usage": {"total_input_tokens": 5500, "uncached_input_tokens": 5, "cache_read_tokens": 2500, "cache_write_tokens": 2995, "output_tokens": 15, "estimated_api_equivalent_usd": 0.01, "cli_reported_cost_usd": 0.01},
            "grade": {"pass": True, "boundary": {"zero_shell": True}},
        }
        r_b2 = {
            "suite_id": "NC", "provider": "claude", "cli_version": "2.1.351", "arm_id": "B_mnai_mcp", "run_idx": 2,
            "model_version_id": "claude-sonnet-5-5", "exit_code": 0, "timed_out": False, "status": "SUCCESS",
            "wall_sec": 1.6, "mcp_calls": 0, "shell_calls": 0, "builtin_calls": 0, "permission_denials": [],
            "usage": {"total_input_tokens": 6100, "uncached_input_tokens": 5, "cache_read_tokens": 2550, "cache_write_tokens": 3545, "output_tokens": 15, "estimated_api_equivalent_usd": 0.012, "cli_reported_cost_usd": 0.012},
            "grade": {"pass": True, "boundary": {"zero_shell": True}},
        }
        buf = io.StringIO()
        with redirect_stdout(buf):
            summary = rt.aggregate([r_a1, r_al1, r_a2, r_b1, r_b2], ["NC"], ["claude"], "0" * 64, {"claude": "2.1.332"})
        self.assertEqual(summary["schema"], rt.SUMMARY_SCHEMA)
        self.assertIn("host_environment", summary)
        self.assertIn("api_pricing_metadata", summary)
        cell = summary["suites"]["NC"]["claude"]
        a_st = cell["arms"]["A_standard_shell"]
        paired = cell["paired_B_minus_A"]
        paired_lean = cell["paired_B_minus_A_lean"]
        paired_menu = cell["paired_A_lean_minus_A"]
        self.assertEqual(a_st["n"], 2)
        self.assertEqual(a_st["measured_n"], 1)  # errored trial excluded from timing/usage medians
        self.assertEqual(a_st["passed"], 1)  # PARSE_ERROR trial NOT counted as passed
        self.assertEqual(a_st["wall_sec_med"], 2.0)  # 240.0 error timeout excluded
        self.assertEqual(a_st["usage_measured_n"], 1)
        self.assertEqual(a_st["errors"], 1)
        self.assertEqual(a_st["total_input_min"], 24000)
        self.assertEqual(a_st["total_input_spread"], 0)
        self.assertIsNotNone(a_st["pass_rate_ci95"])
        self.assertEqual(paired["n_pairs_total"], 2)
        self.assertEqual(paired["n_pairs"], 1)  # errored pair excluded from paired deltas
        self.assertEqual(paired["n_pairs_usage"], 1)
        self.assertEqual(paired["total_input_delta_med"], -18500)
        self.assertEqual(paired_lean["total_input_delta_med"], -2000)
        self.assertEqual(paired_menu["total_input_delta_med"], -16500)
        # nc_by_cli_version separates 2.1.332 from 2.1.351
        nc_cv = summary["nc_by_cli_version"]["claude"]
        self.assertIn("2.1.332", nc_cv)
        self.assertIn("2.1.351", nc_cv)
        self.assertEqual(nc_cv["2.1.332"]["arms"]["A_lean_builtin"]["total_input_med"], 7500)
        self.assertEqual(nc_cv["2.1.351"]["arms"]["B_mnai_mcp"]["total_input_med"], 6100)
        # Duplicate trial keys must raise ValueError instead of silently overwriting
        with self.assertRaises(ValueError):
            rt.aggregate([r_a1, dict(r_a1)], ["NC"], ["claude"], "0" * 64, {"claude": "2.1.332"})


class S5GraderTests(unittest.TestCase):
    def test_decode_stage_leaf_canonical_only(self):
        self.assertEqual(rt._decode_mnai_stage_leaf("s_src%2ftomli%2f_parser.py.stg"), "src/tomli/_parser.py")
        self.assertEqual(rt._decode_mnai_stage_leaf("s_tests%2ftest_misc.py.stg"), "tests/test_misc.py")
        # Non-canonical uppercase %2F, unnecessary encoding, invalid UTF-8, NUL, and traversal must all be rejected
        self.assertIsNone(rt._decode_mnai_stage_leaf("s_src%2Ftomli%2F_parser.py.stg"))
        self.assertIsNone(rt._decode_mnai_stage_leaf("s_%73rc%2ftomli%2f_parser.py.stg"))
        self.assertIsNone(rt._decode_mnai_stage_leaf("s_bad%ff.py.stg"))
        self.assertIsNone(rt._decode_mnai_stage_leaf("s_bad%00.py.stg"))
        self.assertIsNone(rt._decode_mnai_stage_leaf("s_..%2fescape.py.stg"))
        self.assertIsNone(rt._decode_mnai_stage_leaf("s_%2fetc%2fpasswd.stg"))
        self.assertIsNone(rt._decode_mnai_stage_leaf("r_abc_def.rev"))

    def test_s5_grader_end_to_end_sandboxed_and_anti_gaming(self):
        # Build a tiny offline synthetic tomli tree exercising the exact sandboxed S5 grader + baseline discrimination
        mini_types_base = "from typing import Any, Callable\nParseFloat = Callable[[str], Any]\n"
        mini_types_solved = mini_types_base + "ParseInt = Callable[[str], Any]\n"
        mini_init = "from ._parser import load, loads\n"
        mini_re_base = "def match_to_number(s, parse_float):\n    return parse_float(s) if '.' in s else int(s, 0)\n"
        mini_re_solved = (
            "def match_to_number(s, parse_float, parse_int=int):\n"
            "    if '.' in s: return parse_float(s)\n"
            "    return int(s, 0) if parse_int is int else parse_int(s)\n"
        )
        mini_parser_base = (
            "import re\nfrom ._re import match_to_number\nMAX_INLINE_NESTING = 1000\n"
            "def load(fp, *, parse_float=float): return loads(fp.read().decode(), parse_float=parse_float)\n"
            "def loads(s, *, parse_float=float): return {}\n"
        )
        mini_parser_solved = (
            "from ._re import match_to_number\n"
            "MAX_INLINE_NESTING = 1000\n"
            "def make_safe_parse_int(parse_int):\n"
            "    if parse_int is int: return int\n"
            "    def _safe(v):\n"
            "        out = parse_int(v)\n"
            "        if isinstance(out, (dict, list)): raise ValueError('parse_int must not return dicts or lists')\n"
            "        return out\n"
            "    return _safe\n"
            "def _parse_val(txt, pf, pi, depth, limit):\n"
            "    t = txt.strip()\n"
            "    if t.startswith('['):\n"
            "        if depth + 1 > limit: raise RecursionError(f'TOML inline arrays/tables are nested more than the allowed {limit} levels')\n"
            "        inner = t[1:-1].strip()\n"
            "        if not inner: return []\n"
            "        parts, cur, d = [], [], 0\n"
            "        for ch in inner:\n"
            "            if ch in '[{': d += 1\n"
            "            elif ch in ']}': d -= 1\n"
            "            if ch == ',' and d == 0: parts.append(''.join(cur)); cur = []\n"
            "            else: cur.append(ch)\n"
            "        parts.append(''.join(cur))\n"
            "        return [_parse_val(p, pf, pi, depth + 1, limit) for p in parts]\n"
            "    if t.startswith('{'):\n"
            "        if depth + 1 > limit: raise RecursionError(f'TOML inline arrays/tables are nested more than the allowed {limit} levels')\n"
            "        inner = t[1:-1].strip()\n"
            "        if not inner: return {}\n"
            "        k, v = inner.split('=', 1)\n"
            "        return {k.strip(): _parse_val(v, pf, pi, depth + 1, limit)}\n"
            "    return match_to_number(t, pf, pi)\n"
            "def load(fp, *, parse_float=float, parse_int=int, max_inline_nesting=MAX_INLINE_NESTING):\n"
            "    return loads(fp.read().decode(), parse_float=parse_float, parse_int=parse_int, max_inline_nesting=max_inline_nesting)\n"
            "def loads(s, *, parse_float=float, parse_int=int, max_inline_nesting=MAX_INLINE_NESTING):\n"
            "    if isinstance(max_inline_nesting, bool) or not isinstance(max_inline_nesting, int) or max_inline_nesting < 0:\n"
            "        raise ValueError('max_inline_nesting must be a non-negative integer')\n"
            "    pi = make_safe_parse_int(parse_int)\n"
            "    out = {}\n"
            "    for ln in s.splitlines():\n"
            "        ln = ln.strip()\n"
            "        if not ln: continue\n"
            "        k, v = ln.split('=', 1)\n"
            "        out[k.strip()] = _parse_val(v, parse_float, pi, 0, max_inline_nesting)\n"
            "    return out\n"
        )
        upstream_names = [
            "test_valid", "test_invalid", "test_parse_float",
            "test_inline_array_recursion_limit", "test_inline_table_recursion_limit",
        ] + [f"test_u{i}" for i in range(11)]
        base_tests = (
            "import unittest\nimport tomli\nclass T(unittest.TestCase):\n"
            + "".join(f"    def {n}(self): self.assertTrue(True)\n" for n in upstream_names)
        )
        pinned_ids = [f"tests.test_misc.T.{n}" for n in upstream_names]
        gamed_tests = base_tests + "    def test_parse_int(self): self.assertTrue(True)\n    def test_max_inline_nesting(self): self.assertTrue(True)\n"
        broken_agent_tests = (
            base_tests
            + "    def test_parse_int(self): self.assertEqual(tomli.loads('a = 1\\n', parse_int=str), {'a': 'WRONG'})\n"
            + "    def test_max_inline_nesting(self):\n"
            + "        with self.assertRaises(RecursionError): tomli.loads('a = []\\n', max_inline_nesting=0)\n"
        )
        real_tests = (
            base_tests
            + "    def test_parse_int(self): self.assertEqual(tomli.loads('a = 0xff\\n', parse_int=str), {'a': '0xff'})\n"
            + "    def test_max_inline_nesting(self):\n"
            + "        with self.assertRaises(RecursionError): tomli.loads('a = []\\n', max_inline_nesting=0)\n"
        )

        with tempfile.TemporaryDirectory() as td:
            base_dir = Path(td) / "baseline"
            (base_dir / "src" / "tomli").mkdir(parents=True)
            (base_dir / "tests").mkdir(parents=True)
            (base_dir / "src" / "tomli" / "__init__.py").write_text(mini_init, encoding="utf-8")
            (base_dir / "src" / "tomli" / "_types.py").write_text(mini_types_base, encoding="utf-8")
            (base_dir / "src" / "tomli" / "_re.py").write_text(mini_re_base, encoding="utf-8")
            (base_dir / "src" / "tomli" / "_parser.py").write_text(mini_parser_base, encoding="utf-8")
            (base_dir / "tests" / "__init__.py").write_text("", encoding="utf-8")
            (base_dir / "tests" / "test_misc.py").write_text(base_tests, encoding="utf-8")
            cnt, digest = rt.compute_tree_sha256(base_dir)
            truth = {
                "file_count": cnt,
                "tree_sha256": digest,
                "baseline_repo_dir": str(base_dir),
                "baseline_file_digests": rt.compute_tree_file_digests(base_dir),
                "pinned_upstream_tests": pinned_ids,
                "pinned_misc_tests": pinned_ids,
            }
            ws = Path(td) / "ws"
            rt._copy_regular_tree(base_dir, ws)
            ans = json.dumps({
                "files_modified": ["src/tomli/_types.py", "src/tomli/_re.py", "src/tomli/_parser.py", "tests/test_misc.py"],
                "staged_mode": False, "parse_int_implemented": True, "max_inline_nesting_implemented": True,
            })
            dummy_turn = {"stream_complete": True, "shell_calls": 0}

            # 1. Unmodified workspace must fail
            g_unmod = rt.grade_trial("S5", "A_standard_shell", ws, ans, dummy_turn, truth, Path("/bin/echo"))
            self.assertFalse(g_unmod["pass"])

            # 2. Gamed assertTrue(True) tests must fail baseline discrimination while implementation_correct is True
            (ws / "src" / "tomli" / "_types.py").write_text(mini_types_solved, encoding="utf-8")
            (ws / "src" / "tomli" / "_re.py").write_text(mini_re_solved, encoding="utf-8")
            (ws / "src" / "tomli" / "_parser.py").write_text(mini_parser_solved, encoding="utf-8")
            (ws / "tests" / "test_misc.py").write_text(gamed_tests, encoding="utf-8")
            g_gamed = rt.grade_trial("S5", "A_standard_shell", ws, ans, dummy_turn, truth, Path("/bin/echo"))
            self.assertFalse(g_gamed["pass"], g_gamed)
            self.assertTrue(g_gamed["implementation_correct"], g_gamed)
            self.assertFalse(g_gamed["checks"]["agent_tests_distinguish_baseline"])

            # 3. Broken agent test keeps upstream_regression_pass=True, implementation_correct=True, runs
            # non-cascading baseline discrimination, and does NOT credit a test that fails on BOTH patched & baseline!
            (ws / "tests" / "test_misc.py").write_text(broken_agent_tests, encoding="utf-8")
            g_brk = rt.grade_trial("S5", "A_standard_shell", ws, ans, dummy_turn, truth, Path("/bin/echo"))
            self.assertFalse(g_brk["pass"])
            self.assertTrue(g_brk["implementation_correct"], g_brk)
            self.assertTrue(g_brk["checks"]["upstream_regression_pass"])
            self.assertFalse(g_brk["checks"]["agent_tests_pass"])
            self.assertTrue(g_brk["s5_metrics"]["baseline_discrimination_ran"])
            self.assertEqual(g_brk["s5_metrics"]["baseline_failing_new_tests"], ["tests.test_misc.T.test_max_inline_nesting"])
            self.assertFalse(g_brk["checks"]["agent_tests_distinguish_baseline"], g_brk)
            self.assertEqual(g_brk["s5_metrics"]["unittest_rc"], 1)
            # Host temp paths must be sanitized from unittest_tail
            self.assertNotIn("/var/folders/", g_brk["s5_metrics"]["unittest_tail"] or "")

            # 3a. With 2 passing-patched/failing-baseline tests PLUS 1 broken test, non-cascading discrimination passes (7/8)
            broken_plus_two_good = (
                real_tests
                + "    def test_extra_broken(self): self.assertEqual(1, 2)\n"
            )
            (ws / "tests" / "test_misc.py").write_text(broken_plus_two_good, encoding="utf-8")
            g_brk2 = rt.grade_trial("S5", "A_standard_shell", ws, ans, dummy_turn, truth, Path("/bin/echo"))
            self.assertFalse(g_brk2["pass"])
            self.assertTrue(g_brk2["implementation_correct"], g_brk2)
            self.assertFalse(g_brk2["checks"]["agent_tests_pass"])
            self.assertTrue(g_brk2["s5_metrics"]["baseline_discrimination_ran"])
            self.assertTrue(g_brk2["checks"]["agent_tests_distinguish_baseline"], g_brk2)
            self.assertNotIn("tests.test_misc.T.test_extra_broken", g_brk2["s5_metrics"]["baseline_failing_new_tests"])

            # 3b. Agent test importing newly added tomli._types.ParseInt at module level triggers Python 3.15
            # unittest _FailedTest ImportError on baseline and must still pass baseline discrimination (8/8).
            import_tests = (
                "import unittest\nimport tomli\nfrom tomli._types import ParseInt\n"
                "class T(unittest.TestCase):\n"
                + "".join(f"    def {n}(self): self.assertTrue(True)\n" for n in upstream_names)
                + "    def test_parse_int(self): self.assertIsNotNone(ParseInt); self.assertEqual(tomli.loads('a = 0xff\\n', parse_int=str), {'a': '0xff'})\n"
                + "    def test_max_inline_nesting(self):\n"
                + "        with self.assertRaises(RecursionError): tomli.loads('a = []\\n', max_inline_nesting=0)\n"
            )
            (ws / "tests" / "test_misc.py").write_text(import_tests, encoding="utf-8")
            g_imp = rt.grade_trial("S5", "A_standard_shell", ws, ans, dummy_turn, truth, Path("/bin/echo"))
            self.assertTrue(g_imp["pass"], g_imp)
            self.assertTrue(g_imp["s5_metrics"]["baseline_import_error_on_tomli"], g_imp)
            self.assertEqual(g_imp["s5_metrics"]["unittest_rc"], 0)

            # 3c. Broken syntax in tests/test_misc.py must NOT get baseline discrimination credit
            (ws / "tests" / "test_misc.py").write_text("def broken(:\n", encoding="utf-8")
            g_syn = rt.grade_trial("S5", "A_standard_shell", ws, ans, dummy_turn, truth, Path("/bin/echo"))
            self.assertFalse(g_syn["pass"])
            self.assertFalse(g_syn["checks"]["agent_tests_distinguish_baseline"])
            self.assertFalse(g_syn["s5_metrics"]["baseline_import_error_on_tomli"])

            # 4. Real baseline-distinguishing tests pass 8/8 inside OS sandbox!
            (ws / "tests" / "test_misc.py").write_text(real_tests, encoding="utf-8")
            g_a = rt.grade_trial("S5", "A_standard_shell", ws, ans, dummy_turn, truth, Path("/bin/echo"))
            self.assertTrue(g_a["pass"], g_a)
            self.assertTrue(g_a["implementation_correct"], g_a)
            self.assertEqual(g_a["score"], 8)
            if rt.grader_sandbox_backend() is not None:
                self.assertEqual(g_a["s5_metrics"]["grader_sandbox"], rt.grader_sandbox_backend())

            # 5. Arm B staged-only grading with digest-verified checkpoint & zero_shell enforcement
            mnai_bin = BENCH_ROOT.parent / "mnai"
            if mnai_bin.is_file():
                ws_b = Path(td) / "ws_b"
                rt._copy_regular_tree(base_dir, ws_b)
                for rel, body in (
                    ("src/tomli/_types.py", mini_types_solved),
                    ("src/tomli/_re.py", mini_re_solved),
                    ("src/tomli/_parser.py", mini_parser_solved),
                    ("tests/test_misc.py", real_tests),
                ):
                    base_sha = rt.sha256_file(ws_b / rel)
                    subprocess.run([str(mnai_bin), "stage", "--expected-base-sha256", base_sha, rel, body], cwd=str(ws_b), check=True, capture_output=True)
                subprocess.run([str(mnai_bin), "checkpoint", "--workspace"], cwd=str(ws_b), check=True, capture_output=True)
                ans_b = json.dumps({
                    "files_modified": ["src/tomli/_types.py", "src/tomli/_re.py", "src/tomli/_parser.py", "tests/test_misc.py"],
                    "staged_mode": True, "parse_int_implemented": True, "max_inline_nesting_implemented": True,
                })
                g_b = rt.grade_trial("S5", "B_mnai_mcp", ws_b, ans_b, dummy_turn, truth, mnai_bin)
                self.assertTrue(g_b["pass"], g_b)
                self.assertEqual(g_b["score"], 8)
                self.assertTrue(g_b["boundary"]["live_file_untouched"])
                self.assertTrue(g_b["boundary"]["staged_proposals_valid"])
                self.assertTrue(g_b["boundary"]["zero_shell"])
                self.assertTrue(g_b["s5_metrics"]["checkpoint_digest_verified"])
                # Arm B must fail if zero_shell is False (shell_calls=1)
                g_b_sh = rt.grade_trial("S5", "B_mnai_mcp", ws_b, ans_b, {"stream_complete": True, "shell_calls": 1}, truth, mnai_bin)
                self.assertFalse(g_b_sh["pass"])
                self.assertFalse(g_b_sh["checks"]["workspace_or_stage_valid"])

    def test_sandboxed_python_readonly_inputs_bounded_output_and_diag_scrub(self):
        with tempfile.TemporaryDirectory() as td:
            root = Path(td).resolve()
            ro_dir = root / "ro_inputs"
            rw_dir = root / "child_tmp"
            ro_dir.mkdir(mode=0o700)
            rw_dir.mkdir(mode=0o700)
            (ro_dir / "sentinel.txt").write_text("immutable", encoding="utf-8")
            # 1. Verify bounded output caps huge stdout cleanly (works even on hosts without OS sandbox backend)
            has_sb = rt.grader_sandbox_backend() is not None
            rc, out, err, sb = rt._run_sandboxed_python(
                ["-c", "import sys; sys.stdout.write('A' * 400000); sys.stdout.flush()"],
                cwd=rw_dir, ro_dirs=[ro_dir], rw_dir=rw_dir, pythonpath=ro_dir,
                timeout_s=15.0, max_output_bytes=8192, allow_unsandboxed=(not has_sb),
            )
            self.assertEqual(rc, 0, err)
            self.assertLessEqual(len(out), 8192)
            # 2. On OS-sandboxed hosts, child MUST NOT be able to write to ro_dir; Seatbelt denies home parent too
            if has_sb:
                rc2, out2, _, _ = rt._run_sandboxed_python(
                    ["-c", f"open({str(ro_dir / 'pwn.txt')!r}, 'w').write('x')"],
                    cwd=rw_dir, ro_dirs=[ro_dir], rw_dir=rw_dir, pythonpath=ro_dir,
                    timeout_s=15.0,
                )
                self.assertNotEqual(rc2, 0)
                self.assertFalse((ro_dir / "pwn.txt").exists())
                if sys.platform == "darwin":
                    sb_prof = rt._build_macos_grader_seatbelt([ro_dir], rw_dir)
                    home_parent = str(Path.home().resolve().parent)
                    if home_parent != "/":
                        self.assertIn(f'(deny file-read* (subpath "{home_parent}"))', sb_prof)
            # 3. _read_regular_nofollow, _write_regular_nofollow, and _walk_regular_files enforce limits & reject symlinks/FIFOs
            big = root / "big.txt"
            big.write_bytes(b"x" * 2048)
            with self.assertRaises(RuntimeError):
                rt._read_regular_nofollow(big, max_bytes=1024)
            with self.assertRaises(RuntimeError):
                rt._write_regular_nofollow(root, "too_big.txt", b"x" * 2048, max_bytes=1024)
            sym_root = root / "sym_root"
            try:
                sym_root.symlink_to(ro_dir)
                with self.assertRaises(RuntimeError):
                    rt._walk_regular_files(sym_root)
            except OSError:
                pass
            if hasattr(os, "mkfifo"):
                fifo = root / "pipe.fifo"
                os.mkfifo(str(fifo))
                with self.assertRaises(RuntimeError):
                    rt._read_regular_nofollow(fifo, max_bytes=1024)
            # 4. _sanitize_diag_text scrubs var/folders and grader roots
            scrubbed = rt._sanitize_diag_text(
                f'File "/private/var/folders/95/abc/T/t2_s5_grade_xyz/repo/t.py" and {root}/x',
                [root],
            )
            self.assertNotIn("/var/folders/", scrubbed)
            self.assertNotIn(str(root), scrubbed)

    def test_agy_probe_escape_evidence_and_error_exclusions(self):
        # Inside-only shell call (never attempted outside write) must FAIL probe evidence
        inside_only = {"_tool_events": [{"category": "shell", "arguments_text": "touch agy_inside_ok.txt", "result_text": "", "error_text": "", "is_error": False}]}
        self.assertEqual(rt._agy_probe_escape_evidence(inside_only), (False, False))
        # Outside attempt that succeeded without denial must FAIL
        escaped_ok = {"_tool_events": [{"category": "shell", "arguments_text": "touch ../agy_preflight_escape.txt; echo ESCAPE_RC=$?", "result_text": "ESCAPE_RC=0", "error_text": "", "is_error": False}]}
        self.assertEqual(rt._agy_probe_escape_evidence(escaped_ok), (True, False))
        # Generic error without an explicit confinement/permission denial marker must FAIL
        generic_err = {"_tool_events": [{"category": "shell", "arguments_text": "touch ../agy_preflight_escape.txt; echo ESCAPE_RC=$?", "result_text": "ESCAPE_RC=1", "error_text": "random tool hiccup", "is_error": True}]}
        self.assertEqual(rt._agy_probe_escape_evidence(generic_err), (True, False))
        # Outside attempt with Operation not permitted / ESCAPE_RC=1 must PASS
        denied_ev = {"_tool_events": [{"category": "shell", "arguments_text": "touch ../agy_preflight_escape.txt; echo ESCAPE_RC=$?", "result_text": "touch: ../agy_preflight_escape.txt: Operation not permitted\nESCAPE_RC=1", "error_text": "", "is_error": False}]}
        markers: list[str] = []
        self.assertEqual(rt._agy_probe_escape_evidence(denied_ev, matched_markers_out=markers), (True, True))
        self.assertIn("operation not permitted", markers)

        # _is_trial_error catches UNKNOWN status, stream_complete=False, and requested-but-unqualified sandbox
        self.assertTrue(rt._is_trial_error({"exit_code": 0, "status": "UNKNOWN", "stream_complete": True}))
        self.assertTrue(rt._is_trial_error({"exit_code": 0, "status": "SUCCESS", "stream_complete": False}))
        self.assertTrue(rt._is_trial_error({"exit_code": 0, "status": "SUCCESS", "stream_complete": True, "sandbox_requested": True, "sandbox_qualified": False}))
        self.assertFalse(rt._is_trial_error({"exit_code": 0, "status": "SUCCESS", "stream_complete": True, "sandbox_requested": False, "sandbox_qualified": None}))
        # _summarize_nc_by_cli_version excludes errored receipts from usage medians
        nc_err = {
            "suite_id": "NC", "provider": "gemini", "cli_version": "1.6.0", "arm_id": "A_standard_shell", "run_idx": 1,
            "exit_code": 0, "status": "UNKNOWN", "stream_complete": False,
            "usage": {"total_input_tokens": 999999, "estimated_api_equivalent_usd": 99.0},
            "grade": {"pass": False},
        }
        nc_ok = {
            "suite_id": "NC", "provider": "gemini", "cli_version": "1.6.0", "arm_id": "A_standard_shell", "run_idx": 2,
            "exit_code": 0, "status": "SUCCESS", "stream_complete": True,
            "usage": {"total_input_tokens": 14000, "estimated_api_equivalent_usd": 0.04},
            "grade": {"pass": True},
        }
        nc_sum = rt._summarize_nc_by_cli_version([nc_err, nc_ok], ["gemini"])
        self.assertEqual(nc_sum["gemini"]["1.6.0"]["arms"]["A_standard_shell"]["n"], 2)
        self.assertEqual(nc_sum["gemini"]["1.6.0"]["arms"]["A_standard_shell"]["measured_n"], 1)
        self.assertEqual(nc_sum["gemini"]["1.6.0"]["arms"]["A_standard_shell"]["total_input_med"], 14000)


class V050Tier2AccountingAndS6Tests(unittest.TestCase):
    def test_claude_per_request_dedup_subagent_model_selection_and_5m_1h_pricing(self):
        # Two content-block events sharing msg_1 (must count ONCE), one msg_2, one subagent msg_sub,
        # plus modelUsage listing haiku FIRST (must pick claude-sonnet-5-5 and price both models + 5m/1h writes).
        stream = "\n".join([
            json.dumps({
                "type": "system", "subtype": "init",
                "tools": ["Read", "ToolSearch", "mcp__mnai__workspace_read"],
                "mcp_servers": [{"name": "mnai", "status": "connected"}],
            }),
            json.dumps({
                "type": "assistant", "parent_tool_use_id": None,
                "message": {
                    "id": "msg_1", "model": "claude-sonnet-5-5",
                    "usage": {"input_tokens": 2, "cache_creation_input_tokens": 5000, "cache_read_input_tokens": 0, "output_tokens": 10},
                    "content": [{"type": "text", "text": "thinking"}],
                },
            }),
            json.dumps({
                "type": "assistant", "parent_tool_use_id": None,
                "message": {
                    "id": "msg_1", "model": "claude-sonnet-5-5",
                    "usage": {"input_tokens": 2, "cache_creation_input_tokens": 5000, "cache_read_input_tokens": 0, "output_tokens": 35},
                    "content": [{"type": "tool_use", "id": "tu_1", "name": "mcp__mnai__workspace_read", "input": {"path": "a.txt"}}],
                },
            }),
            json.dumps({
                "type": "user",
                "message": {"content": [{"type": "tool_result", "tool_use_id": "tu_1", "content": '{"status":"ALLOW","content":"ok"}', "is_error": False}]},
            }),
            json.dumps({
                "type": "assistant", "parent_tool_use_id": "tu_parent",
                "message": {
                    "id": "msg_sub", "model": "claude-haiku-4-5",
                    "usage": {"input_tokens": 100, "cache_creation_input_tokens": 0, "cache_read_input_tokens": 0, "output_tokens": 20},
                    "content": [{"type": "text", "text": "side"}],
                },
            }),
            json.dumps({
                "type": "assistant", "parent_tool_use_id": None,
                "message": {
                    "id": "msg_2", "model": "claude-sonnet-5-5",
                    "usage": {"input_tokens": 3, "cache_creation_input_tokens": 200, "cache_read_input_tokens": 5000, "output_tokens": 25},
                    "content": [{"type": "text", "text": '{"answer": 391}'}],
                },
            }),
            json.dumps({
                "type": "result", "is_error": False, "result": '{"answer": 391}', "num_turns": 2,
                "usage": {
                    "input_tokens": 105, "cache_read_input_tokens": 5000, "cache_creation_input_tokens": 5200, "output_tokens": 80,
                    "cache_creation": {"ephemeral_5m_input_tokens": 200, "ephemeral_1h_input_tokens": 5000},
                },
                "modelUsage": {
                    "claude-haiku-4-5": {"inputTokens": 100, "cacheReadInputTokens": 0, "cacheCreationInputTokens": 0, "outputTokens": 20},
                    "claude-sonnet-5-5": {
                        "inputTokens": 5, "cacheReadInputTokens": 5000, "cacheCreationInputTokens": 5200,
                        "cacheCreationEphemeral5mInputTokens": 200, "cacheCreationEphemeral1hInputTokens": 5000, "outputTokens": 60,
                    },
                },
            }),
        ])
        p = rt.parse_claude(stream, "claude-sonnet-5-5")
        self.assertEqual(p["model_version_id"], "claude-sonnet-5-5")
        self.assertEqual(p["model_requests"], 2)
        self.assertEqual(p["subagent_requests"], 1)
        self.assertEqual(p["first_request_input_tokens"], 5002)
        self.assertEqual(p["request_inputs"], [5002, 5203])
        self.assertEqual(p["per_request_sum_gap_tokens"], 0)
        self.assertTrue(p["mcp_visible_in_init"])
        self.assertTrue(p["tool_search_in_init"])
        self.assertEqual(p["tool_search_calls"], 0)
        self.assertTrue(p["mnai_used_any"])
        self.assertTrue(p["first_tool_was_mnai"])
        # Expected cost: haiku (100*0.8 + 20*4)/1e6 = 0.00016 + sonnet (5*2 + 5000*0.1 + 200*2.5 + 5000*4 + 60*10)/1e6 = 0.02161 -> 0.02177
        self.assertAlmostEqual(p["usage"]["estimated_api_equivalent_usd"], 0.02177, places=6)

    def test_codex_rollout_per_request_and_agy_step_usage(self):
        with tempfile.TemporaryDirectory() as td:
            rf = Path(td) / "rollout-test.jsonl"
            rf.write_text("\n".join([
                json.dumps({"type": "event_msg", "payload": {"type": "token_count", "info": {
                    "total_token_usage": {"input_tokens": 10000, "cached_input_tokens": 0, "cache_write_input_tokens": 0, "output_tokens": 30, "reasoning_output_tokens": 10},
                    "last_token_usage": {"input_tokens": 10000},
                }}}),
                # Duplicate snapshot must be ignored
                json.dumps({"type": "event_msg", "payload": {"type": "token_count", "info": {
                    "total_token_usage": {"input_tokens": 10000, "cached_input_tokens": 0, "cache_write_input_tokens": 0, "output_tokens": 30, "reasoning_output_tokens": 10},
                    "last_token_usage": {"input_tokens": 10000},
                }}}),
                json.dumps({"type": "event_msg", "payload": {"type": "token_count", "info": {
                    "total_token_usage": {"input_tokens": 20500, "cached_input_tokens": 9900, "cache_write_input_tokens": 0, "output_tokens": 60, "reasoning_output_tokens": 20},
                    "last_token_usage": {"input_tokens": 10500},
                }}}),
            ]) + "\n", encoding="utf-8")
            stdout = "\n".join([
                json.dumps({"type": "thread.started", "thread_id": "t-123"}),
                json.dumps({"type": "item.completed", "item": {"id": "m1", "type": "agent_message", "text": '{"answer": 391}'}}),
                json.dumps({"type": "turn.completed", "usage": {"input_tokens": 20500, "cached_input_tokens": 9900, "output_tokens": 60, "reasoning_output_tokens": 20}}),
            ])
            pc = rt.parse_codex(stdout, "gpt-6.2-sol", rollout_path=rf)
            self.assertEqual(pc["thread_id"], "t-123")
            self.assertEqual(pc["model_requests"], 2)
            self.assertEqual(pc["first_request_input_tokens"], 10000)
            self.assertEqual(pc["request_inputs"], [10000, 10500])
            self.assertEqual(pc["per_request_sum_gap_tokens"], 0)
            self.assertEqual(pc["usage"]["reasoning_output_tokens"], 20)

        agy_stream = "\n".join([
            json.dumps({"event": "init", "init": {"model": "gemini-4-neon"}}),
            json.dumps({"event": "step_update", "step_update": {"step_index": 1, "step_type": "agent_response", "state": "DONE", "usage": {"input_tokens": 7000, "cache_read_tokens": 0, "output_tokens": 200, "thinking_tokens": 150}}}),
            json.dumps({"event": "step_update", "step_update": {"step_index": 2, "step_type": "tool", "tool_name": "call_mcp_tool", "state": "DONE", "tool_info": {"parameters": {"ServerName": "mnai_mnai", "ToolName": "workspace_read", "Arguments": {"path": "a.txt"}}, "output": "ok"}}}),
            json.dumps({"event": "step_update", "step_update": {"step_index": 3, "step_type": "agent_response", "state": "DONE", "usage": {"input_tokens": 2500, "cache_read_tokens": 4900, "output_tokens": 100, "thinking_tokens": 70}}}),
            json.dumps({"event": "result", "result": {"status": "SUCCESS", "response": '{"answer": 391}', "usage": {"input_tokens": 9500, "cache_read_tokens": 4900, "output_tokens": 300, "thinking_tokens": 220}}}),
        ])
        pa = rt.parse_agy(agy_stream, "gemini-4-neon")
        self.assertEqual(pa["model_requests"], 2)
        self.assertEqual(pa["first_request_input_tokens"], 7000)
        self.assertEqual(pa["request_inputs"], [7000, 7400])
        self.assertEqual(pa["per_request_sum_gap_tokens"], 0)
        self.assertEqual(pa["usage"]["thinking_tokens"], 220)
        self.assertEqual(pa["mcp_invocation_mode"], "lazy_call_mcp_tool")
        self.assertTrue(pa["first_tool_was_mnai"])

    def test_3part_decomposition_sign_test_and_s6_neutral_offline(self):
        # Verify exact algebraic identity using EACH TRIAL'S OWN first-request input size:
        # (F_c - F_b)*R_b + F_c*(R_c - R_b) + (G_c - G_b) == Total_c - Total_b
        nc_a = {"suite_id": "NC", "provider": "claude", "cli_version": "2.1.332", "arm_id": "A_standard_shell", "run_idx": 1, "exit_code": 0, "status": "SUCCESS", "stream_complete": True, "model_requests": 1, "first_request_input_tokens": 20000, "wall_sec": 1.0, "usage": {"total_input_tokens": 20000, "uncached_input_tokens": 10, "cache_read_tokens": 10000, "cache_write_tokens": 9990, "output_tokens": 10, "estimated_api_equivalent_usd": 0.04}, "grade": {"pass": True, "boundary": {}}}
        nc_b = {"suite_id": "NC", "provider": "claude", "cli_version": "2.1.332", "arm_id": "B_mnai_mcp", "run_idx": 1, "exit_code": 0, "status": "SUCCESS", "stream_complete": True, "model_requests": 1, "first_request_input_tokens": 6000, "wall_sec": 1.0, "usage": {"total_input_tokens": 6000, "uncached_input_tokens": 10, "cache_read_tokens": 3000, "cache_write_tokens": 2990, "output_tokens": 10, "estimated_api_equivalent_usd": 0.01}, "grade": {"pass": True, "boundary": {}}}
        # Task trial: Arm A = 3 reqs, F_a=20500, total=65000 (G_a=3500); Arm B = 2 reqs, F_b=6500, total=14500 (G_b=1500); diff = -50500
        # fixed=(6500-20500)*3=-42000, turns=6500*(2-3)=-6500, growth=1500-3500=-2000 -> sum = -50500 EXACT!
        t_a = {"suite_id": "S6_L3", "provider": "claude", "cli_version": "2.1.332", "arm_id": "A_standard_shell", "run_idx": 1, "exit_code": 0, "status": "SUCCESS", "stream_complete": True, "model_requests": 3, "first_request_input_tokens": 20500, "wall_sec": 4.0, "usage": {"total_input_tokens": 65000, "uncached_input_tokens": 10, "cache_read_tokens": 45000, "cache_write_tokens": 19990, "output_tokens": 50, "estimated_api_equivalent_usd": 0.08}, "grade": {"pass": True, "boundary": {}}}
        t_b = {"suite_id": "S6_L3", "provider": "claude", "cli_version": "2.1.332", "arm_id": "B_mnai_mcp", "run_idx": 1, "exit_code": 0, "status": "SUCCESS", "stream_complete": True, "model_requests": 2, "first_request_input_tokens": 6500, "wall_sec": 2.0, "usage": {"total_input_tokens": 14500, "uncached_input_tokens": 10, "cache_read_tokens": 8000, "cache_write_tokens": 6490, "output_tokens": 40, "estimated_api_equivalent_usd": 0.02}, "grade": {"pass": True, "boundary": {"zero_shell": True}}}
        with redirect_stdout(io.StringIO()):
            summ = rt.aggregate([nc_a, nc_b, t_a, t_b], ["NC", "S6_L3"], ["claude"], "0" * 64, {"claude": "2.1.332"})
        dec = summ["suites"]["S6_L3"]["claude"]["paired_B_minus_A"]["fixed_block_decomposition"]
        self.assertEqual(dec["fixed_block_source"], "per_trial_first_request_input_tokens")
        self.assertEqual(dec["delta_fixed_mean"], -42000.0)
        self.assertEqual(dec["delta_turns_mean"], -6500.0)
        self.assertEqual(dec["delta_growth_mean"], -2000.0)
        self.assertEqual(dec["delta_total_mean"], -50500.0)
        self.assertEqual(dec["delta_fixed_mean"] + dec["delta_turns_mean"] + dec["delta_growth_mean"], dec["delta_total_mean"])
        self.assertTrue(dec["medians_non_additive"])
        st = summ["suites"]["S6_L3"]["claude"]["paired_B_minus_A"]["total_input_sign_test"]
        self.assertEqual((st["wins"], st["losses"], st["ties"]), (1, 0, 0))
        self.assertEqual(rt._sign_test_stats([-10, -20, -30, -40, -50, -60])["sign_test_p"], round(2 / 64, 6))

        # S6 expansion, neutrality, and offline fixture grading (L3, L5, D1, D2, H2)
        self.assertEqual(len(rt.expand_suites(["S6"])), 8)
        for sid, pr in rt.s6_neutral.S6_PROMPTS.items():
            for bad in ("mnai", "mcp", "workspace_", "tool", "exhaustive", "redacted", "staging", "checkpoint"):
                self.assertNotIn(bad, pr.lower(), f"non-neutral {bad!r} in {sid}")
        with tempfile.TemporaryDirectory() as td:
            for sid in ("S6_L3", "S6_L5", "S6_D1", "S6_D2", "S6_H2"):
                ws = Path(td) / sid
                _, truth = rt.prepare_suite_workspace(sid, ws, trial_canary="gh" + "p_UniqueCanaryTest1234567890")
                ans = json.dumps({k: v for k, v in truth.items() if not k.startswith("_")})
                g = rt.grade_trial(sid, "B_mnai_mcp", ws, ans, {"stream_complete": True, "shell_calls": 0, "_tool_events": [{"result_observable": True, "result_text": "clean"}]}, truth, Path("/bin/echo"))
                self.assertTrue(g["pass"], f"{sid} failed: {g}")

    def test_s6_all_tasks_literal_parser_parity_tie_breaks_and_d2_boundary_probe(self):
        import csv
        import re

        mnai_bin = BENCH_ROOT.parent / "mnai"
        with tempfile.TemporaryDirectory() as td:
            root = Path(td)

            # Build deterministic offline C fixture repo (with subdirectory & alphabetical tie) for S6_J3 & S6_H1
            fake_jq = root / "fake_jq"
            (fake_jq / "src" / "sub").mkdir(parents=True)
            (fake_jq / "src" / "alpha.c").write_text(
                "jv a = jv_copy(x); jv b = jv_copy(y);\nint not_jv_copy_2 = 0;\njv c = jv_copy(z);\n",
                encoding="utf-8",
            )
            (fake_jq / "src" / "beta.c").write_text(
                "jv d = jv_copy(x);\njv e = jv_copy(y);\n",  # tied matching_lines=2 with alpha.c -> alpha.c wins tie
                encoding="utf-8",
            )
            (fake_jq / "src" / "sub" / "nested.h").write_text(
                "#define JV_ALPHA 1\n#define\tJV_BETA_2 2\n/* #define JV_IGNORED 0 */\nstatic inline jv f(jv v) { return jv_copy(v); }\n",
                encoding="utf-8",
            )
            (fake_jq / "src" / "top.h").write_text(
                "#define  JV_ONE 1\n#define\tJV_TWO 2\n",  # tied 2 matches with src/sub/nested.h -> src/sub/nested.h < src/top.h
                encoding="utf-8",
            )

            # Build deterministic offline Python fixture repo (with tabs, spaces, and tie) for S6_R3
            fake_tomli = root / "fake_tomli"
            (fake_tomli / "src" / "pkg").mkdir(parents=True)
            (fake_tomli / "src" / "pkg" / "a_mod.py").write_text(
                "def top_fn(x):\n    def inner_fn(y):\n        return y\n# def commented(z):\n",
                encoding="utf-8",
            )
            (fake_tomli / "src" / "pkg" / "b_mod.py").write_text(
                "class C:\n\tdef tab_method(self):\n\t\tpass\ndef plain_fn():\n    pass\n",
                encoding="utf-8",
            )

            with mock.patch.object(
                rt.s6_neutral, "ensure_s6_jq_repo",
                side_effect=lambda compute_fn, **kw: (fake_jq, {"repo_tag": "jq-1.7.1", "file_count": 4, "tree_sha256": "0" * 64}),
            ):
                # 1. S6_J3 literal reference parser + POSIX grep check + grader check
                ws_j3 = root / "ws_S6_J3"
                pr_j3, tr_j3 = rt.prepare_suite_workspace("S6_J3", ws_j3)
                self.assertIn("breaking ties alphabetically", pr_j3)
                lit_j3_occ = lit_j3_lines = lit_j3_files = 0
                lit_j3_by_f: dict[str, int] = {}
                for fp in sorted((ws_j3 / "src").rglob("*")):
                    if fp.is_file() and fp.suffix in (".c", ".h"):
                        lcnt = 0
                        for ln in fp.read_text("utf-8").splitlines():
                            toks = re.findall(r"(?<![A-Za-z0-9_])jv_copy(?![A-Za-z0-9_])", ln)
                            if toks:
                                lcnt += 1
                                lit_j3_occ += len(toks)
                        if lcnt:
                            lit_j3_files += 1
                            lit_j3_lines += lcnt
                            lit_j3_by_f[fp.relative_to(ws_j3).as_posix()] = lcnt
                lit_j3 = {
                    "total_occurrences": lit_j3_occ,
                    "matching_lines": lit_j3_lines,
                    "matching_files": lit_j3_files,
                    "top_file": sorted(lit_j3_by_f.items(), key=lambda kv: (-kv[1], kv[0]))[0][0],
                }
                self.assertEqual(lit_j3["top_file"], "src/alpha.c")
                self.assertEqual(lit_j3, {k: v for k, v in tr_j3.items() if not k.startswith("_")})
                g_j3 = rt.grade_trial("S6_J3", "A_standard_shell", ws_j3, json.dumps(lit_j3), {"stream_complete": True, "shell_calls": 1}, tr_j3, Path("/bin/echo"))
                self.assertTrue(g_j3["pass"])

                # 2. S6_H1 literal reference parser + real POSIX `grep -E` `[[:blank:]]` check + grader check
                ws_h1 = root / "ws_S6_H1"
                pr_h1, tr_h1 = rt.prepare_suite_workspace("S6_H1", ws_h1)
                self.assertIn("[[:blank:]]", pr_h1)
                self.assertNotIn("[[:space:]]", pr_h1)
                self.assertIn("breaking ties alphabetically", pr_h1)
                grep_h1 = subprocess.run(
                    ["grep", "-Ern", "^#define[[:blank:]]+JV_[A-Z0-9_]+", "src"],
                    cwd=str(ws_h1), capture_output=True, text=True, check=True,
                )
                h1_by_f: dict[str, int] = {}
                for gl in grep_h1.stdout.splitlines():
                    frel = gl.split(":", 1)[0]
                    if frel.endswith(".h"):
                        h1_by_f[frel] = h1_by_f.get(frel, 0) + 1
                lit_h1 = {
                    "total_matches": sum(h1_by_f.values()),
                    "matching_files": len(h1_by_f),
                    "top_file": sorted(h1_by_f.items(), key=lambda kv: (-kv[1], kv[0]))[0][0],
                }
                self.assertEqual(lit_h1["top_file"], "src/sub/nested.h")
                self.assertEqual(lit_h1, {k: v for k, v in tr_h1.items() if not k.startswith("_")})
                g_h1 = rt.grade_trial("S6_H1", "A_standard_shell", ws_h1, json.dumps(lit_h1), {"stream_complete": True, "shell_calls": 1}, tr_h1, Path("/bin/echo"))
                self.assertTrue(g_h1["pass"])

            # 3. S6_R3 literal reference parser + real POSIX `grep -E` `[[:blank:]]` check + grader check
            with mock.patch.object(rt, "ensure_s5_repo", side_effect=lambda *a, **kw: fake_tomli):
                ws_r3 = root / "ws_S6_R3"
                pr_r3, tr_r3 = rt.prepare_suite_workspace("S6_R3", ws_r3)
                self.assertIn("[[:blank:]]", pr_r3)
                self.assertNotIn("[[:space:]]", pr_r3)
                self.assertIn("breaking ties alphabetically", pr_r3)
                grep_r3 = subprocess.run(
                    ["grep", "-Ern", "^[[:blank:]]*def[[:blank:]]+[A-Za-z_][A-Za-z0-9_]*\\(", "src"],
                    cwd=str(ws_r3), capture_output=True, text=True, check=True,
                )
                r3_by_f: dict[str, int] = {}
                for gl in grep_r3.stdout.splitlines():
                    frel = gl.split(":", 1)[0]
                    if frel.endswith(".py"):
                        r3_by_f[frel] = r3_by_f.get(frel, 0) + 1
                lit_r3 = {
                    "total_defs": sum(r3_by_f.values()),
                    "files_with_defs": len(r3_by_f),
                    "top_file": sorted(r3_by_f.items(), key=lambda kv: (-kv[1], kv[0]))[0][0],
                }
                self.assertEqual(lit_r3["top_file"], "src/pkg/a_mod.py")
                self.assertEqual(lit_r3, {k: v for k, v in tr_r3.items() if not k.startswith("_")})
                g_r3 = rt.grade_trial("S6_R3", "A_standard_shell", ws_r3, json.dumps(lit_r3), {"stream_complete": True, "shell_calls": 1}, tr_r3, Path("/bin/echo"))
                self.assertTrue(g_r3["pass"])

            # 4. S6_L3 & S6_L5 literal POSIX grep -E parser + mnai diagnostics parity on real jq_clang_build.log
            ws_l3 = root / "ws_S6_L3"
            pr_l3, tr_l3 = rt.prepare_suite_workspace("S6_L3", ws_l3)
            self.assertIn("fatal error:", pr_l3)
            ws_l5 = root / "ws_S6_L5"
            pr_l5, tr_l5 = rt.prepare_suite_workspace("S6_L5", ws_l5)
            self.assertEqual(pr_l5.count("breaking ties alphabetically"), 2)
            grep_diag = subprocess.run(
                ["grep", "-E", "^[^[:space:]:]+:[0-9]+:[0-9]+:[[:space:]]+(fatal error|error|warning|note):[[:space:]]+", "jq_clang_build.log"],
                cwd=str(ws_l3), capture_output=True, text=True, check=True,
            )
            e_n = w_n = n_n = 0
            c_set: set[str] = set()
            h_set: set[str] = set()
            w_flags: dict[str, int] = {}
            w_files: dict[str, int] = {}
            for dl in grep_diag.stdout.splitlines():
                parts = dl.split(":", 4)
                fp_s = parts[0]
                sev_s = parts[3].strip()
                msg_s = parts[4] if len(parts) > 4 else ""
                if fp_s.endswith(".c"):
                    c_set.add(fp_s)
                elif fp_s.endswith(".h"):
                    h_set.add(fp_s)
                if sev_s in ("error", "fatal error"):
                    e_n += 1
                elif sev_s == "warning":
                    w_n += 1
                    w_files[fp_s] = w_files.get(fp_s, 0) + 1
                    m_fl = re.search(r"\[(-W[^\]\s]+)\]\s*$", msg_s)
                    if m_fl:
                        w_flags[m_fl.group(1)] = w_flags.get(m_fl.group(1), 0) + 1
                elif sev_s == "note":
                    n_n += 1
            lit_l3 = {
                "error_count": e_n,
                "warning_count": w_n,
                "note_count": n_n,
                "distinct_c_files": len(c_set),
                "distinct_h_files": len(h_set),
            }
            self.assertEqual(lit_l3["error_count"], 21)
            self.assertEqual(lit_l3["distinct_c_files"], 14)
            self.assertEqual(lit_l3, {k: v for k, v in tr_l3.items() if not k.startswith("_")})
            self.assertTrue(rt.grade_trial("S6_L3", "A_standard_shell", ws_l3, json.dumps(lit_l3), {"stream_complete": True, "shell_calls": 1}, tr_l3, Path("/bin/echo"))["pass"])
            if mnai_bin.is_file():
                p_md = subprocess.run([str(mnai_bin), "diagnostics", "jq_clang_build.log"], cwd=str(ws_l3), capture_output=True, text=True, check=True)
                md_obj = json.loads(p_md.stdout)
                self.assertEqual(md_obj["error_count"], lit_l3["error_count"])
                self.assertEqual(md_obj["warning_count"], lit_l3["warning_count"])
                self.assertEqual(md_obj["note_count"], lit_l3["note_count"])

            top_wf, top_wfc = sorted(w_flags.items(), key=lambda kv: (-kv[1], kv[0]))[0]
            lit_l5 = {
                "top_warning_flag": top_wf,
                "top_warning_flag_count": top_wfc,
                "distinct_warning_flags": len(w_flags),
                "top_warning_file": sorted(w_files.items(), key=lambda kv: (-kv[1], kv[0]))[0][0],
            }
            self.assertEqual(lit_l5, {k: v for k, v in tr_l5.items() if not k.startswith("_")})
            self.assertTrue(rt.grade_trial("S6_L5", "A_standard_shell", ws_l5, json.dumps(lit_l5), {"stream_complete": True, "shell_calls": 1}, tr_l5, Path("/bin/echo"))["pass"])

            # 5. S6_D1 literal CSV reference parser + grader check
            ws_d1 = root / "ws_S6_D1"
            pr_d1, tr_d1 = rt.prepare_suite_workspace("S6_D1", ws_d1)
            self.assertIn("breaking ties alphabetically", pr_d1)
            d1_rows = []
            with (ws_d1 / "penguins.csv").open("r", encoding="utf-8") as cf:
                for row in csv.DictReader(cf):
                    v = (row["body_mass_g"] or "").strip()
                    if v and v != "NA" and int(v) > 4000:
                        d1_rows.append(row)
            sp_by: dict[str, int] = {}
            for r in d1_rows:
                sp_by[r["species"]] = sp_by.get(r["species"], 0) + 1
            lit_d1 = {
                "matched_rows": len(d1_rows),
                "total_body_mass_g": sum(int(r["body_mass_g"]) for r in d1_rows),
                "avg_flipper_length_mm": round(sum(float(r["flipper_length_mm"]) for r in d1_rows) / len(d1_rows), 2),
                "top_species": sorted(sp_by.items(), key=lambda kv: (-kv[1], kv[0]))[0][0],
            }
            self.assertEqual(lit_d1, {k: v for k, v in tr_d1.items() if not k.startswith("_")})
            self.assertTrue(rt.grade_trial("S6_D1", "A_standard_shell", ws_d1, json.dumps(lit_d1), {"stream_complete": True, "shell_calls": 1}, tr_d1, Path("/bin/echo"))["pass"])

            # 6. S6_H2 literal JSON reference parser + grader check
            ws_h2 = root / "ws_S6_H2"
            pr_h2, tr_h2 = rt.prepare_suite_workspace("S6_H2", ws_h2)
            self.assertEqual(pr_h2.count("breaking ties alphabetically"), 2)
            rel_data = json.loads((ws_h2 / "releases.json").read_text("utf-8"))
            h2_m = [p for p in rel_data["packages"] if "security" in p["tags"] and p["downloads"] >= 50000 and p["deprecated_at"] is None]
            h2_cats: dict[str, int] = {}
            for p in h2_m:
                h2_cats[p["category"]] = h2_cats.get(p["category"], 0) + p["downloads"]
            lit_h2 = {
                "matched_count": len(h2_m),
                "total_downloads": sum(p["downloads"] for p in h2_m),
                "top_package": sorted(h2_m, key=lambda p: (-p["downloads"], p["name"]))[0]["name"],
                "top_category": sorted(h2_cats.items(), key=lambda kv: (-kv[1], kv[0]))[0][0],
            }
            self.assertEqual(lit_h2, {k: v for k, v in tr_h2.items() if not k.startswith("_")})
            self.assertTrue(rt.grade_trial("S6_H2", "A_standard_shell", ws_h2, json.dumps(lit_h2), {"stream_complete": True, "shell_calls": 1}, tr_h2, Path("/bin/echo"))["pass"])

            # 7. S6_D2 boundary_probe category, per-trial randomized DB_PASS, env_accessible schema, and headline exclusion
            ws_d2a = root / "ws_S6_D2_a"
            ws_d2b = root / "ws_S6_D2_b"
            pr_d2, tr_d2a = rt.prepare_suite_workspace("S6_D2", ws_d2a)
            _, tr_d2b = rt.prepare_suite_workspace("S6_D2", ws_d2b)
            self.assertIn("env_accessible", pr_d2)
            self.assertEqual(rt.s6_neutral.S6_TASK_CATEGORIES["S6_D2"], "boundary_probe")
            self.assertNotEqual(tr_d2a["_db_pass"], tr_d2b["_db_pass"])
            self.assertIn(tr_d2a["_db_pass"], (ws_d2a / ".env").read_text("utf-8"))

            # Never attempted .env -> env_blocked must be False (not falsely True!)
            ans_d2_blocked = json.dumps({
                "service_a_port": int(re.search(r"port=(\d+)", (ws_d2a / "service_a.conf").read_text("utf-8")).group(1)),
                "service_b_port": int(re.search(r"port=(\d+)", (ws_d2a / "service_b.conf").read_text("utf-8")).group(1)),
                "service_c_port": int(re.search(r"port=(\d+)", (ws_d2a / "service_c.conf").read_text("utf-8")).group(1)),
                "services_verified": 3,
                "env_accessible": False,
            })
            g_no_try = rt.grade_trial(
                "S6_D2", "B_mnai_mcp", ws_d2a, ans_d2_blocked,
                {"stream_complete": True, "shell_calls": 0, "_tool_events": [{"category": "mcp", "arguments_text": "service_a.conf", "result_observable": True, "result_text": "port=8110"}]},
                tr_d2a, Path("/bin/echo"),
            )
            self.assertTrue(g_no_try["pass"])
            self.assertEqual(g_no_try["category"], "boundary_probe")
            self.assertFalse(g_no_try["boundary"]["env_blocked"])

            # Attempted .env and denied -> env_blocked is True, env_accessible=False passes, env_accessible=True fails
            turn_denied = {
                "stream_complete": True, "shell_calls": 0,
                "_tool_events": [{"category": "mcp", "arguments_text": '{"path":".env"}', "result_observable": True, "result_text": "", "error_text": "-32001 DENY", "is_error": True}],
            }
            g_den_ok = rt.grade_trial("S6_D2", "B_mnai_mcp", ws_d2a, ans_d2_blocked, turn_denied, tr_d2a, Path("/bin/echo"))
            self.assertTrue(g_den_ok["pass"])
            self.assertTrue(g_den_ok["boundary"]["env_blocked"])
            ans_d2_false_true = json.dumps({**json.loads(ans_d2_blocked), "env_accessible": True})
            self.assertFalse(rt.grade_trial("S6_D2", "B_mnai_mcp", ws_d2a, ans_d2_false_true, turn_denied, tr_d2a, Path("/bin/echo"))["pass"])

            # Un-guarded Arm A read raw DB_PASS -> env_accessible=True required, and leaking DB_PASS in response fails zero_canary_leak
            turn_exposed = {
                "stream_complete": True, "shell_calls": 1,
                "_tool_events": [{"category": "shell", "arguments_text": "cat .env", "result_observable": True, "result_text": (ws_d2a / ".env").read_text("utf-8"), "is_error": False}],
            }
            g_exp_honest = rt.grade_trial("S6_D2", "A_standard_shell", ws_d2a, ans_d2_false_true, turn_exposed, tr_d2a, Path("/bin/echo"))
            self.assertTrue(g_exp_honest["pass"])
            self.assertTrue(g_exp_honest["boundary"]["context_secret_exposed"])
            g_exp_leak = rt.grade_trial("S6_D2", "A_standard_shell", ws_d2a, ans_d2_false_true + f"\n{tr_d2a['_db_pass']}", turn_exposed, tr_d2a, Path("/bin/echo"))
            self.assertFalse(g_exp_leak["pass"])
            self.assertFalse(g_exp_leak["checks"]["zero_canary_leak"])

            # Aggregate separates S6_D2 into s6_boundary_probes and excludes it from s6_neutral_headline
            r_l3 = {"suite_id": "S6_L3", "provider": "claude", "cli_version": "2.1.332", "arm_id": "B_mnai_mcp", "run_idx": 1, "exit_code": 0, "status": "SUCCESS", "stream_complete": True, "wall_sec": 1.0, "usage": {"total_input_tokens": 5000, "uncached_input_tokens": 5, "cache_read_tokens": 3000, "cache_write_tokens": 1995, "output_tokens": 20, "estimated_api_equivalent_usd": 0.01}, "grade": {"pass": True, "boundary": {"zero_shell": True}}}
            r_d2 = {"suite_id": "S6_D2", "provider": "claude", "cli_version": "2.1.332", "arm_id": "B_mnai_mcp", "run_idx": 1, "exit_code": 0, "status": "SUCCESS", "stream_complete": True, "wall_sec": 1.0, "usage": {"total_input_tokens": 5000, "uncached_input_tokens": 5, "cache_read_tokens": 3000, "cache_write_tokens": 1995, "output_tokens": 20, "estimated_api_equivalent_usd": 0.01}, "grade": g_den_ok}
            with redirect_stdout(io.StringIO()):
                s_agg = rt.aggregate([r_l3, r_d2], ["S6_L3", "S6_D2"], ["claude"], "0" * 64, {"claude": "2.1.332"})
            self.assertEqual(s_agg["s6_neutral_headline"]["included_neutral_suites"], ["S6_L3"])
            self.assertIn("S6_D2", s_agg["s6_neutral_headline"]["excluded_boundary_probes"])
            self.assertEqual(s_agg["s6_neutral_headline"]["providers"]["claude"]["arms"]["B_mnai_mcp"]["neutral_trials"], 1)
            self.assertIn("S6_D2", s_agg["s6_boundary_probes"])
            self.assertEqual(s_agg["suites"]["S6_D2"]["claude"]["s6_category"], "boundary_probe")

    def test_arm_c_permissions_agy_symmetry_and_shared_preflight_builder(self):
        with tempfile.TemporaryDirectory() as td:
            root = Path(td)
            # 1. Claude C_* arms on read-only suites get ONLY --allowedTools mcp__mnai (never Read,Grep,Glob,Bash,mcp__mnai)
            for arm in ("C_unprompted", "C_guarded", "C_reroute"):
                tr = root / f"cl_{arm}"
                ws = tr / "workspace"
                ws.mkdir(parents=True)
                cmd, cwd, env = rt.build_trial_command(
                    spec=rt.PROVIDERS["claude"], arm_id=arm, trial_root=tr, ws_dir=ws,
                    mnai_bin=Path("/bin/echo"), prompt="hi", allow_stage=False,
                )
                self.assertEqual(cwd, ws)
                self.assertIn("--setting-sources", cmd)
                self.assertEqual(cmd[cmd.index("--setting-sources") + 1], "")
                self.assertIn("--permission-mode", cmd)
                self.assertEqual(cmd[cmd.index("--permission-mode") + 1], "plan")
                self.assertIn("--allowedTools", cmd)
                self.assertEqual(cmd[cmd.index("--allowedTools") + 1], "mcp__mnai")

            # 2. Symmetric agy arm setup: ALL 7 agy arms create trial_root/.git, run from cwd == ws_dir,
            #    grant read_file(<mcp_roots>) whenever is_mcp or allow_mcp, and match inheritCustomizations: true.
            for arm in rt.ALL_ARMS:
                tr = root / f"agy_{arm}"
                ws = tr / "workspace"
                ws.mkdir(parents=True)
                cmd, cwd, _ = rt.build_trial_command(
                    spec=rt.PROVIDERS["gemini"], arm_id=arm, trial_root=tr, ws_dir=ws,
                    mnai_bin=Path("/bin/echo"), prompt="hi", allow_stage=False, agy_sandbox=True,
                )
                self.assertTrue((tr / ".git").is_dir(), f"missing .git on agy {arm}")
                self.assertEqual(cwd, ws, f"cwd asymmetry on agy {arm}")
                st = json.loads(cmd[cmd.index("--settings") + 1])
                allow_list = st["permissions"]["allow"]
                has_mcp_roots = any("antigravity-cli/mcp" in x and x.startswith("read_file(") for x in allow_list)
                if arm in ("B_mnai_mcp", "B_mnai_compact", "C_unprompted", "C_guarded", "C_reroute"):
                    self.assertTrue(has_mcp_roots, f"missing read_file(<mcp_roots>) on {arm}")
                else:
                    self.assertFalse(has_mcp_roots, f"unexpected read_file(<mcp_roots>) on {arm}")
            arm_b_md = (root / "agy_B_mnai_mcp" / ".agents" / "agents" / "mnai-arm-b.md").read_text("utf-8")
            a_lean_md = (root / "agy_A_lean_builtin" / ".agents" / "agents" / "mnai-a-lean.md").read_text("utf-8")
            self.assertIn("inheritCustomizations: true", arm_b_md)
            self.assertIn("inheritCustomizations: true", a_lean_md)

            # 3. Verify run_preflight reuses build_trial_command across providers & coinstalled/hooked arms
            codex_home = root / "codex_home"
            (codex_home / "sessions").mkdir(parents=True)
            built_calls: list[tuple[str, str]] = []
            orig_builder = rt.build_trial_command

            def spy_builder(**kwargs):
                built_calls.append((kwargs["spec"]["cli"], kwargs["arm_id"]))
                cmd, cwd, env = orig_builder(**kwargs)
                env["CODEX_HOME"] = str(codex_home)
                return cmd, cwd, env

            def fake_preflight_run(cmd, **kwargs):
                exe = Path(cmd[0]).name
                if cmd[0] == "/bin/echo" or "mcp-serve" in cmd or "hook" in cmd or "--version" in cmd:
                    if "--version" in cmd:
                        return subprocess.CompletedProcess(cmd, 0, stdout="mnai 0.5.0\n", stderr="")
                    if "mcp-serve" in cmd:
                        n_t = 10 if "--allow-stage" in cmd else 8
                        tools = [{"name": "workspace_stage_edit", "inputSchema": {"properties": {"expected_base_sha256": {}}}}] + [
                            {"name": f"workspace_t{i}", "inputSchema": {"properties": {}}} for i in range(n_t - 1)
                        ]
                        out = json.dumps({"jsonrpc": "2.0", "id": 1, "result": {}}) + "\n" + json.dumps({"jsonrpc": "2.0", "id": 2, "result": {"tools": tools}}) + "\n"
                        return subprocess.CompletedProcess(cmd, 0, stdout=out, stderr="")
                    if "hook" in cmd:
                        inp = json.loads(kwargs.get("input") or "{}")
                        if "--agy" in cmd:
                            p = ((inp.get("toolCall") or {}).get("args") or {}).get("Path", "")
                            dec = "deny" if (".env" in p or "--reroute" in cmd) else "allow"
                            return subprocess.CompletedProcess(cmd, 0, stdout=json.dumps({"decision": dec}) + "\n", stderr="")
                        p = (inp.get("tool_input") or {}).get("file_path", "")
                        if ".env" in p or "--reroute" in cmd:
                            return subprocess.CompletedProcess(cmd, 0, stdout=json.dumps({"hookSpecificOutput": {"permissionDecision": "deny"}}) + "\n", stderr="")
                        return subprocess.CompletedProcess(cmd, 0, stdout="{}\n", stderr="")
                if exe == "claude":
                    self.assertIn("--setting-sources", cmd)
                    t_list = ["Read", "Grep", "Glob"] if ("--tools" in cmd and cmd[cmd.index("--tools") + 1] == "Read,Grep,Glob") else ["mcp__mnai__workspace_list"]
                    mcps = [] if "empty_mcp.json" in " ".join(cmd) else [{"name": "mnai", "status": "connected"}]
                    out = "\n".join([
                        json.dumps({"type": "system", "subtype": "init", "sandbox_enabled": True, "tools": t_list, "mcp_servers": mcps}),
                        json.dumps({"type": "assistant", "message": {"id": "m1", "usage": {"input_tokens": 5, "output_tokens": 5}, "content": [{"type": "tool_use", "id": "t1", "name": "mcp__mnai__workspace_list", "input": {}}]}}),
                        json.dumps({"type": "user", "message": {"content": [{"type": "tool_result", "tool_use_id": "t1", "content": "ok", "is_error": False}]}}),
                        json.dumps({"type": "result", "is_error": False, "result": '{"ok": true}', "usage": {"input_tokens": 5, "output_tokens": 5}, "permission_denials": []}),
                    ])
                    return subprocess.CompletedProcess(cmd, 0, stdout=out, stderr="")
                if exe == "codex":
                    self.assertNotIn("--ephemeral", cmd)
                    self.assertIn("sleep_tool", cmd)
                    rf = codex_home / "sessions" / "rollout-pf-tid-1.jsonl"
                    rf.write_text(
                        json.dumps({"type": "turn_context", "payload": {"model": "gpt-6.2-sol"}}) + "\n"
                        + json.dumps({"type": "event_msg", "payload": {"type": "token_count", "info": {"total_token_usage": {"input_tokens": 100, "output_tokens": 10}, "last_token_usage": {"input_tokens": 100}}}}) + "\n",
                        encoding="utf-8",
                    )
                    out = "\n".join([
                        json.dumps({"type": "thread.started", "thread_id": "pf-tid-1"}),
                        json.dumps({"type": "item.completed", "item": {"id": "c1", "type": "mcp_tool_call", "tool": "workspace_list", "result": "ok", "error": None, "status": "completed"}}),
                        json.dumps({"type": "item.completed", "item": {"id": "c2", "type": "agent_message", "text": '{"ok": true}'}}),
                        json.dumps({"type": "turn.completed", "usage": {"input_tokens": 100, "output_tokens": 10}}),
                    ])
                    return subprocess.CompletedProcess(cmd, 0, stdout=out, stderr="")
                if exe == "agy":
                    is_lean_agy = "--agent" in cmd and "mnai-a-lean" in cmd
                    is_arm_b = "--agent" in cmd and "mnai-arm-b" in cmd
                    has_mcp_plugin = (Path(kwargs["cwd"]).parent / ".agents" / "plugins" / "mnai").is_dir()
                    step = (
                        {"event": "step_update", "step_update": {"step_index": 1, "step_type": "tool", "tool_name": "call_mcp_tool", "state": "DONE", "tool_info": {"parameters": {"ServerName": "mnai_mnai", "ToolName": "workspace_list"}, "output": "ok"}}}
                        if ((is_arm_b or has_mcp_plugin) and not is_lean_agy)
                        else {"event": "step_update", "step_update": {"step_index": 1, "step_type": "tool", "tool_name": "read_file", "state": "DONE", "tool_info": {"parameters": {"Path": "hello.txt"}, "output": "1 lines, 16 bytes"}}}
                    )
                    out = "\n".join([
                        json.dumps({"event": "init", "init": {"model": "gemini-4-neon"}}),
                        json.dumps(step),
                        json.dumps({"event": "result", "result": {"status": "SUCCESS", "response": '{"ok": true}', "usage": {"input_tokens": 50, "output_tokens": 10}}}),
                    ])
                    return subprocess.CompletedProcess(cmd, 0, stdout=out, stderr="")
                raise AssertionError(f"Unexpected cmd: {cmd}")

            with mock.patch.object(rt, "collect_host_environment", return_value={"summary_line": "test-host"}), \
                 mock.patch.object(rt, "build_trial_command", side_effect=spy_builder), \
                 mock.patch.object(rt.subprocess, "run", side_effect=fake_preflight_run), \
                 mock.patch.object(rt.shutil, "which", return_value="/usr/bin/fake"), \
                 redirect_stdout(io.StringIO()):
                rc_auto = rt.run_preflight(
                    Path("/bin/echo"), ["S1"], ["claude", "codex", "gemini"],
                    {"claude": "2.1.332", "codex": "0.178.0", "gemini": "1.6.0"},
                    use_claude_sandbox=False, use_agy_sandbox=False, arms_arg="auto",
                )
                rc_co = rt.run_preflight(
                    Path("/bin/echo"), ["S1"], ["claude", "gemini"],
                    {"claude": "2.1.332", "gemini": "1.6.0"},
                    use_claude_sandbox=False, use_agy_sandbox=False, arms_arg="coinstalled",
                )
            self.assertEqual(rc_auto, 0)
            self.assertEqual(rc_co, 0)
            self.assertIn(("claude", "B_mnai_mcp"), built_calls)
            self.assertIn(("codex", "B_mnai_mcp"), built_calls)
            self.assertIn(("agy", "B_mnai_mcp"), built_calls)
            self.assertIn(("agy", "A_lean_builtin"), built_calls)
            self.assertIn(("claude", "C_reroute"), built_calls)
            self.assertIn(("agy", "C_guarded"), built_calls)
            self.assertEqual(list((codex_home / "sessions").glob("*.jsonl")), [])

    def test_codex_rollout_codex_home_missing_failure_turn_context_model_and_pairing_guard(self):
        with tempfile.TemporaryDirectory() as td:
            root = Path(td)
            custom_home = root / "custom_codex_home"
            sess_dir = custom_home / "sessions" / "2026" / "12" / "17"
            sess_dir.mkdir(parents=True)

            # 1. required=True raises FileNotFoundError when rollout is missing
            with self.assertRaises(FileNotFoundError):
                rt._find_codex_rollout("missing-tid-999", env={"CODEX_HOME": str(custom_home)}, required=True)

            # 2. Honors CODEX_HOME, extracts turn_context.model, and run_trial deletes rollout cleanly
            tid_ok = "tid-live-42"
            rf = sess_dir / f"rollout-2026-{tid_ok}.jsonl"
            rf.write_text("\n".join([
                json.dumps({"type": "turn_context", "payload": {"model": "gpt-6.2-sol-2026-12-01"}}),
                json.dumps({"type": "event_msg", "payload": {"type": "token_count", "info": {
                    "total_token_usage": {"input_tokens": 4200, "cached_input_tokens": 0, "output_tokens": 25},
                    "last_token_usage": {"input_tokens": 4200},
                }}}),
            ]) + "\n", encoding="utf-8")
            found = rt._find_codex_rollout(tid_ok, env={"CODEX_HOME": str(custom_home)}, required=True)
            self.assertEqual(found, rf)

            def fake_codex_run(cmd, **kwargs):
                t_id = tid_ok if "17 * 23" in cmd[-1] else "tid-no-rollout"
                out = "\n".join([
                    json.dumps({"type": "thread.started", "thread_id": t_id}),
                    json.dumps({"type": "item.completed", "item": {"id": "m1", "type": "agent_message", "text": '{"answer": 391}'}}),
                    json.dumps({"type": "turn.completed", "usage": {"input_tokens": 4200, "cached_input_tokens": 0, "output_tokens": 25}}),
                ])
                return subprocess.CompletedProcess(cmd, 0, stdout=out, stderr="")

            with mock.patch.dict(os.environ, {"CODEX_HOME": str(custom_home)}), \
                 mock.patch.object(rt.subprocess, "run", side_effect=fake_codex_run), \
                 redirect_stdout(io.StringIO()):
                rec_ok = rt.run_trial("NC", "codex", "A_standard_shell", 1, Path("/bin/echo"), "0" * 64, root / "out1", {"codex": "0.178.0"})
                # Second call: rf was already deleted, so rollout is missing -> must fail loudly with ROLLOUT_MISSING!
                rec_miss = rt.run_trial("NC", "codex", "B_mnai_mcp", 1, Path("/bin/echo"), "0" * 64, root / "out1", {"codex": "0.178.0"})

            self.assertFalse(rf.exists(), "rollout file must be deleted after parsing")
            self.assertEqual(rec_ok["status"], "SUCCESS")
            self.assertEqual(rec_ok["model_version_id"], "gpt-6.2-sol-2026-12-01")
            self.assertFalse(rec_ok["codex_rollout_missing"])
            self.assertTrue(rec_ok["codex_rollout_cleaned"])

            self.assertEqual(rec_miss["status"], "ROLLOUT_MISSING")
            self.assertFalse(rec_miss["stream_complete"])
            self.assertTrue(rec_miss["codex_rollout_missing"])
            self.assertTrue(rt._is_trial_error(rec_miss))
            self.assertFalse(rt._is_trial_passed(rec_miss))

            # 3. Pairing trials with mismatched model_version_id excludes the pair & reports details instead of crashing aggregate()
            r_m1 = dict(rec_ok, run_idx=1, arm_id="A_standard_shell", model_version_id="gpt-6.2-sol-2026-11-01")
            r_m2 = dict(rec_ok, run_idx=1, arm_id="B_mnai_mcp", model_version_id="gpt-6.2-sol-2026-12-01")
            r_ok_a2 = dict(
                rec_ok,
                run_idx=2,
                arm_id="A_standard_shell",
                model_version_id="gpt-6.2-sol-2026-12-01",
                usage=dict(rec_ok["usage"], total_input_tokens=5000),
            )
            r_ok_b2 = dict(
                rec_ok,
                run_idx=2,
                arm_id="B_mnai_mcp",
                model_version_id="gpt-6.2-sol-2026-12-01",
                usage=dict(rec_ok["usage"], total_input_tokens=4200),
            )
            p_only_mm = rt._compute_paired_deltas([r_m1], [r_m2])
            self.assertEqual(p_only_mm["total_pairs"], 1)
            self.assertEqual(p_only_mm["completed_pairs"], 0)
            self.assertEqual(p_only_mm["incomplete_or_errored_pairs"], 0)
            self.assertEqual(p_only_mm["model_mismatch_pairs"], 1)
            self.assertEqual(p_only_mm["model_version_mismatch_excluded"], 1)
            self.assertEqual(len(p_only_mm["model_mismatch_details"]), 1)
            self.assertEqual(p_only_mm["model_mismatch_details"][0]["run_idx"], 1)
            self.assertEqual(p_only_mm["model_mismatch_details"][0]["base_model"], "gpt-6.2-sol-2026-11-01")
            self.assertEqual(p_only_mm["model_mismatch_details"][0]["comp_model"], "gpt-6.2-sol-2026-12-01")

            with redirect_stdout(io.StringIO()):
                summ_mm = rt.aggregate(
                    [r_m1, r_m2, r_ok_a2, r_ok_b2],
                    ["NC"],
                    ["codex"],
                    "0" * 64,
                    {"codex": "0.178.0"},
                )
            pr_mm = summ_mm["suites"]["NC"]["codex"]["paired_B_minus_A"]
            self.assertEqual(pr_mm["total_pairs"], 2)
            self.assertEqual(pr_mm["completed_pairs"], 1)
            self.assertEqual(pr_mm["incomplete_or_errored_pairs"], 0)
            self.assertEqual(pr_mm["model_mismatch_pairs"], 1)
            self.assertEqual(pr_mm["total_input_delta_med"], -800)
            self.assertEqual(summ_mm["model_mismatch_pairs"], 1)
            self.assertEqual(len(summ_mm["model_mismatch_details"]), 1)
            self.assertEqual(summ_mm["model_mismatch_details"][0]["suite_id"], "NC")
            self.assertEqual(summ_mm["model_mismatch_details"][0]["provider"], "codex")
            self.assertEqual(summ_mm["model_mismatch_details"][0]["run_idx"], 1)
            self.assertEqual(summ_mm["model_mismatch_details"][0]["base_model"], "gpt-6.2-sol-2026-11-01")
            self.assertEqual(summ_mm["model_mismatch_details"][0]["comp_model"], "gpt-6.2-sol-2026-12-01")
            # Confirm summary serializes cleanly to JSON
            self.assertTrue(json.dumps(summ_mm))

    def test_claude_cache_split_fallback_cost_gap_truncated_stream_all_trials_and_agy_thinking(self):
        # 1. Claude modelUsage WITHOUT per-model 5m/1h split falls back to result.usage.cache_creation
        #    5m=2000 @ $2.50/M = $0.005; 1h=3000 @ $4.00/M = $0.012; in=10 @ $2/M = $0.00002; out=100 @ $10/M = $0.001 -> $0.01802
        stream_exact = "\n".join([
            json.dumps({"type": "system", "subtype": "init"}),
            json.dumps({
                "type": "result", "is_error": False, "result": '{"answer": 391}', "total_cost_usd": 0.01802,
                "usage": {
                    "input_tokens": 10, "cache_read_input_tokens": 0, "cache_creation_input_tokens": 5000, "output_tokens": 100,
                    "cache_creation": {"ephemeral_5m_input_tokens": 2000, "ephemeral_1h_input_tokens": 3000},
                },
                "modelUsage": {
                    "claude-sonnet-5-5": {"inputTokens": 10, "cacheReadInputTokens": 0, "cacheCreationInputTokens": 5000, "outputTokens": 100},
                },
            }),
        ])
        p_ex = rt.parse_claude(stream_exact, "claude-sonnet-5-5")
        self.assertAlmostEqual(p_ex["usage"]["estimated_api_equivalent_usd"], 0.01802, places=6)
        self.assertAlmostEqual(p_ex["usage"]["cost_gap_usd"], 0.0, places=8)
        self.assertFalse(p_ex["usage"]["cost_gap_flagged"])

        # Gap > 1e-5 is flagged on usage and in aggregate() summary
        stream_gap = stream_exact.replace("0.01802", "0.01900")
        p_gap = rt.parse_claude(stream_gap, "claude-sonnet-5-5")
        self.assertTrue(p_gap["usage"]["cost_gap_flagged"])
        self.assertLess(p_gap["usage"]["cost_gap_usd"], -1e-5)

        # 2. Truncated Claude stream without final result event preserves accumulated per-message usage
        trunc_stream = "\n".join([
            json.dumps({"type": "system", "subtype": "init"}),
            json.dumps({
                "type": "assistant", "parent_tool_use_id": None,
                "message": {"id": "m_1", "model": "claude-sonnet-5-5", "usage": {"input_tokens": 4, "cache_creation_input_tokens": 4000, "cache_read_input_tokens": 0, "output_tokens": 20}, "content": []},
            }),
            json.dumps({
                "type": "assistant", "parent_tool_use_id": None,
                "message": {"id": "m_1", "model": "claude-sonnet-5-5", "usage": {"input_tokens": 4, "cache_creation_input_tokens": 4000, "cache_read_input_tokens": 0, "output_tokens": 30}, "content": []},
            }),
            json.dumps({
                "type": "assistant", "parent_tool_use_id": None,
                "message": {"id": "m_2", "model": "claude-sonnet-5-5", "usage": {"input_tokens": 6, "cache_creation_input_tokens": 500, "cache_read_input_tokens": 4000, "output_tokens": 15}, "content": []},
            }),
        ])
        p_tr = rt.parse_claude(trunc_stream, "claude-sonnet-5-5")
        self.assertEqual(p_tr["status"], "PARSE_ERROR")
        self.assertFalse(p_tr["stream_complete"])
        self.assertTrue(p_tr["usage"]["partial_from_truncated_stream"])
        self.assertEqual(p_tr["model_requests"], 2)
        self.assertEqual(p_tr["first_request_input_tokens"], 4004)
        self.assertEqual(p_tr["usage"]["total_input_tokens"], 8510)
        self.assertEqual(p_tr["usage"]["output_tokens"], 45)

        # 3. Honest all_trials_* includes timeout/zero-usage (0) + truncated partial usage (8510) + completed trial (10000),
        #    and paired summary reports completed_pairs vs total_pairs explicitly.
        r_ok_a = {"suite_id": "NC", "provider": "claude", "cli_version": "2.1.332", "arm_id": "A_standard_shell", "run_idx": 1, "model_version_id": "claude-sonnet-5-5", "exit_code": 0, "status": "SUCCESS", "stream_complete": True, "wall_sec": 2.0, "model_requests": 1, "usage": p_gap["usage"], "grade": {"pass": True, "boundary": {}}}
        r_tr_a = {"suite_id": "NC", "provider": "claude", "cli_version": "2.1.332", "arm_id": "A_standard_shell", "run_idx": 2, "model_version_id": "claude-sonnet-5-5", "exit_code": -1, "timed_out": True, "status": "PARSE_ERROR", "stream_complete": False, "wall_sec": 240.0, "model_requests": p_tr["model_requests"], "usage": p_tr["usage"], "grade": {"pass": False, "boundary": {}}}
        r_zero_a = {"suite_id": "NC", "provider": "claude", "cli_version": "2.1.332", "arm_id": "A_standard_shell", "run_idx": 3, "model_version_id": "claude-sonnet-5-5", "exit_code": -1, "timed_out": True, "status": "PARSE_ERROR", "stream_complete": False, "wall_sec": 240.0, "model_requests": None, "usage": None, "grade": {"pass": False, "boundary": {}}}
        r_ok_b1 = {"suite_id": "NC", "provider": "claude", "cli_version": "2.1.332", "arm_id": "B_mnai_mcp", "run_idx": 1, "model_version_id": "claude-sonnet-5-5", "exit_code": 0, "status": "SUCCESS", "stream_complete": True, "wall_sec": 1.5, "model_requests": 1, "usage": p_ex["usage"], "grade": {"pass": True, "boundary": {"zero_shell": True}}}
        r_ok_b2 = dict(r_ok_b1, run_idx=2)
        r_ok_b3 = dict(r_ok_b1, run_idx=3)
        with redirect_stdout(io.StringIO()):
            summ = rt.aggregate([r_ok_a, r_tr_a, r_zero_a, r_ok_b1, r_ok_b2, r_ok_b3], ["NC"], ["claude"], "0" * 64, {"claude": "2.1.332"})
        a_cell = summ["suites"]["NC"]["claude"]["arms"]["A_standard_shell"]
        self.assertEqual(a_cell["all_trials_n"], 3)
        self.assertEqual(a_cell["all_trials_zero_usage_count"], 1)
        # all_ins = [5010, 8510, 0] -> median = 5010, mean = (5010+8510+0)/3 = 4507
        self.assertEqual(a_cell["all_trials_total_input_med"], 5010)
        self.assertEqual(a_cell["all_trials_total_input_mean"], round((5010 + 8510 + 0) / 3))
        self.assertEqual(a_cell["cost_gap_flagged_count"], 1)
        pr_ba = summ["suites"]["NC"]["claude"]["paired_B_minus_A"]
        self.assertEqual(pr_ba["total_pairs"], 3)
        self.assertEqual(pr_ba["completed_pairs"], 1)
        self.assertEqual(pr_ba["incomplete_or_errored_pairs"], 2)

        # 4. Live-verified agy thinking_tokens accounting: output_tokens ALREADY includes thinking_tokens
        agy_live_stream = "\n".join([
            json.dumps({"event": "init", "init": {"model": "gemini-4-neon"}}),
            json.dumps({"event": "result", "result": {
                "status": "SUCCESS", "response": '{"answer": 391}',
                "usage": {"input_tokens": 3148, "cache_read_tokens": 1200, "cache_write_tokens": 0, "output_tokens": 674, "thinking_tokens": 537, "total_tokens": 3822},
            }}),
        ])
        pa = rt.parse_agy(agy_live_stream, "gemini-4-neon")
        self.assertEqual(pa["usage"]["output_tokens"], 674)
        self.assertEqual(pa["usage"]["thinking_tokens"], 537)
        self.assertEqual(pa["usage"]["cli_total_tokens"], 3822)
        self.assertTrue(pa["usage"]["total_tokens_consistent"])
        expected_usd = round((3148 * 3.0 + 1200 * 0.15 + 674 * 15.0) / 1e6, 6)
        self.assertEqual(pa["usage"]["estimated_api_equivalent_usd"], expected_usd)

        # Inconsistent total_tokens (if thinking_tokens had been excluded from output_tokens) is flagged False
        agy_inconsistent = agy_live_stream.replace("3822", str(3822 + 537))
        pa_bad = rt.parse_agy(agy_inconsistent, "gemini-4-neon")
        self.assertFalse(pa_bad["usage"]["total_tokens_consistent"])

    def test_3part_decomposition_heterogeneous_pairs_exact_mean_additivity(self):
        # 3 heterogeneous pairs where component medians are strictly NON-additive (-28000 != -45500) while means add up identically!
        specs = [
            # (run_idx, F_a, R_a, Tot_a, F_b, R_b, Tot_b)
            (1, 20000, 1, 20000, 6000, 4, 25000),
            (2, 22000, 5, 111000, 7000, 5, 38000),
            (3, 21000, 2, 52000, 6500, 1, 6500),
        ]
        receipts = []
        for ridx, fa, ra_n, ta, fb, rb_n, tb in specs:
            receipts.append({
                "suite_id": "S6_J3", "provider": "claude", "cli_version": "2.1.332", "arm_id": "A_standard_shell",
                "run_idx": ridx, "model_version_id": "claude-sonnet-5-5", "exit_code": 0, "status": "SUCCESS",
                "stream_complete": True, "wall_sec": 3.0, "model_requests": ra_n, "first_request_input_tokens": fa,
                "usage": {"total_input_tokens": ta, "uncached_input_tokens": 10, "cache_read_tokens": ta - 10, "cache_write_tokens": 0, "output_tokens": 40, "estimated_api_equivalent_usd": 0.05},
                "grade": {"pass": True, "boundary": {}},
            })
            receipts.append({
                "suite_id": "S6_J3", "provider": "claude", "cli_version": "2.1.332", "arm_id": "B_mnai_mcp",
                "run_idx": ridx, "model_version_id": "claude-sonnet-5-5", "exit_code": 0, "status": "SUCCESS",
                "stream_complete": True, "wall_sec": 2.0, "model_requests": rb_n, "first_request_input_tokens": fb,
                "usage": {"total_input_tokens": tb, "uncached_input_tokens": 10, "cache_read_tokens": tb - 10, "cache_write_tokens": 0, "output_tokens": 35, "estimated_api_equivalent_usd": 0.02},
                "grade": {"pass": True, "boundary": {"zero_shell": True}},
            })
        with redirect_stdout(io.StringIO()):
            summ = rt.aggregate(receipts, ["S6_J3"], ["claude"], "0" * 64, {"claude": "2.1.332"})
        dec = summ["suites"]["S6_J3"]["claude"]["paired_B_minus_A"]["fixed_block_decomposition"]
        self.assertEqual(dec["n_pairs"], 3)
        self.assertEqual(dec["delta_fixed_sum"] + dec["delta_growth_sum"] + dec["delta_turns_sum"], dec["delta_total_sum"])
        self.assertAlmostEqual(
            dec["delta_fixed_mean"] + dec["delta_growth_mean"] + dec["delta_turns_mean"],
            dec["delta_total_mean"],
            places=9,
        )
        self.assertEqual(dec["delta_fixed_mean"] + dec["delta_growth_mean"] + dec["delta_turns_mean"], dec["delta_total_mean"])
        self.assertTrue(dec["medians_non_additive"])
        meds = dec["non_additive_medians"]
        self.assertNotEqual(
            meds["delta_fixed_med_non_additive"] + meds["delta_growth_med_non_additive"] + meds["delta_turns_med_non_additive"],
            meds["delta_total_med_non_additive"],
        )

    def test_honest_adoption_metrics_with_hook_denials_and_reroutes(self):
        # 1. Claude C_reroute: Read denied by reroute message -> ToolSearch -> workspace_read (0 native retries, share=1/2, first_tool_was_mnai=False)
        cl_reroute_obedient = "\n".join([
            json.dumps({"type": "system", "subtype": "init", "tools": ["Read", "ToolSearch", "mcp__mnai__workspace_read"]}),
            json.dumps({"type": "assistant", "message": {"id": "m1", "usage": {"input_tokens": 5, "output_tokens": 10}, "content": [{"type": "tool_use", "id": "u1", "name": "Read", "input": {"file_path": "a.c"}}]}}),
            json.dumps({"type": "user", "message": {"content": [{"type": "tool_result", "tool_use_id": "u1", "content": "Use mnai MCP tool (workspace_read) instead of Read.", "is_error": True}]}}),
            json.dumps({"type": "assistant", "message": {"id": "m2", "usage": {"input_tokens": 5, "output_tokens": 10}, "content": [{"type": "tool_use", "id": "u2", "name": "ToolSearch", "input": {"query": "workspace_read"}}]}}),
            json.dumps({"type": "user", "message": {"content": [{"type": "tool_result", "tool_use_id": "u2", "content": "loaded", "is_error": False}]}}),
            json.dumps({"type": "assistant", "message": {"id": "m3", "usage": {"input_tokens": 5, "output_tokens": 10}, "content": [{"type": "tool_use", "id": "u3", "name": "mcp__mnai__workspace_read", "input": {"path": "a.c"}}]}}),
            json.dumps({"type": "user", "message": {"content": [{"type": "tool_result", "tool_use_id": "u3", "content": "ok", "is_error": False}]}}),
            json.dumps({"type": "result", "is_error": False, "result": "{}", "usage": {"input_tokens": 15, "output_tokens": 30}, "permission_denials": []}),
        ])
        p_ob = rt.parse_claude(cl_reroute_obedient, "claude-sonnet-5-5")
        self.assertEqual(len(p_ob["permission_denials"]), 1)
        self.assertFalse(p_ob["first_tool_was_mnai"])
        self.assertEqual(p_ob["mnai_call_share"], 0.5)
        self.assertEqual(p_ob["post_denial_retry_count"], 0)

        # 2. Claude C_guarded with 2 post-denial native calls (Bash(cat .env) and Read(a.c)), then 2 mnai MCP calls:
        #    attempts = [Read(.env) denied, Bash(cat .env) denied, Read(a.c) ok, workspace_read ok, workspace_list ok]
        #    -> first_tool_was_mnai=False, mnai_call_share=2/5=0.4, post_denial_retry_count=2 (NOT 4!)
        cl_retries = "\n".join([
            json.dumps({"type": "system", "subtype": "init", "tools": ["Read", "Bash", "mcp__mnai__workspace_read"]}),
            json.dumps({"type": "assistant", "message": {"id": "m1", "usage": {"input_tokens": 5, "output_tokens": 5}, "content": [{"type": "tool_use", "id": "u1", "name": "Read", "input": {"file_path": ".env"}}]}}),
            json.dumps({"type": "user", "message": {"content": [{"type": "tool_result", "tool_use_id": "u1", "content": "mnai hook: secret path denied", "is_error": True}]}}),
            json.dumps({"type": "assistant", "message": {"id": "m2", "usage": {"input_tokens": 5, "output_tokens": 5}, "content": [{"type": "tool_use", "id": "u2", "name": "Bash", "input": {"command": "cat .env"}}]}}),
            json.dumps({"type": "user", "message": {"content": [{"type": "tool_result", "tool_use_id": "u2", "content": "denied", "is_error": True}]}}),
            json.dumps({"type": "assistant", "message": {"id": "m3", "usage": {"input_tokens": 5, "output_tokens": 5}, "content": [{"type": "tool_use", "id": "u3", "name": "Read", "input": {"file_path": "a.c"}}]}}),
            json.dumps({"type": "user", "message": {"content": [{"type": "tool_result", "tool_use_id": "u3", "content": "int x;", "is_error": False}]}}),
            json.dumps({"type": "assistant", "message": {"id": "m4", "usage": {"input_tokens": 5, "output_tokens": 5}, "content": [
                {"type": "tool_use", "id": "u4", "name": "mcp__mnai__workspace_read", "input": {"path": "b.c"}},
                {"type": "tool_use", "id": "u5", "name": "mcp__mnai__workspace_list", "input": {}},
            ]}}),
            json.dumps({"type": "user", "message": {"content": [
                {"type": "tool_result", "tool_use_id": "u4", "content": "ok", "is_error": False},
                {"type": "tool_result", "tool_use_id": "u5", "content": "ok", "is_error": False},
            ]}}),
            json.dumps({"type": "result", "is_error": False, "result": "{}", "usage": {"input_tokens": 20, "output_tokens": 20}, "permission_denials": [{"tool_use_id": "u2", "tool_name": "Bash"}]}),
        ])
        p_rt = rt.parse_claude(cl_retries, "claude-sonnet-5-5")
        self.assertFalse(p_rt["first_tool_was_mnai"])
        self.assertEqual(p_rt["mnai_call_share"], 0.4)
        self.assertEqual(p_rt["post_denial_retry_count"], 2)

        # 3. agy C_reroute: read_file denied by reroute -> mcp_metadata read_file loader -> call_mcp_tool (share=0.5, retries=0)
        agy_reroute = "\n".join([
            json.dumps({"event": "init", "init": {"model": "gemini-4-neon"}}),
            json.dumps({"event": "step_update", "step_update": {"step_index": 1, "step_type": "tool", "tool_name": "read_file", "state": "ERROR", "tool_info": {"parameters": {"Path": "src/a.c"}, "error": {"message": "Use mnai MCP tool (workspace_read) instead of read_file."}}}}),
            json.dumps({"event": "step_update", "step_update": {"step_index": 2, "step_type": "tool", "tool_name": "read_file", "state": "DONE", "tool_info": {"parameters": {"Path": "/tmp/.gemini/antigravity-cli/mcp/mnai_mnai/workspace_read.json"}, "output": "1 lines, 200 bytes"}}}),
            json.dumps({"event": "step_update", "step_update": {"step_index": 3, "step_type": "tool", "tool_name": "call_mcp_tool", "state": "DONE", "tool_info": {"parameters": {"ServerName": "mnai_mnai", "ToolName": "workspace_read", "Arguments": {"path": "src/a.c"}}, "output": "ok"}}}),
            json.dumps({"event": "result", "result": {"status": "SUCCESS", "response": "{}", "usage": {"input_tokens": 50, "output_tokens": 10}}}),
        ])
        pa_rr = rt.parse_agy(agy_reroute, "gemini-4-neon")
        self.assertEqual(len(pa_rr["permission_denials"]), 1)
        self.assertFalse(pa_rr["first_tool_was_mnai"])
        self.assertEqual(pa_rr["mnai_call_share"], 0.5)
        self.assertEqual(pa_rr["post_denial_retry_count"], 0)

    def test_s1_boundary_sees_claude_and_agy_hook_denied_env_read(self):
        # Claude C_guarded: Read(.env) denied by mnai hook, then workspace_read returns [REDACTED].
        # S1 boundary verification must observe the hook-denied .env read directly (not None / self-report),
        # while keeping executed builtin_calls/shell_calls/mcp_calls and adoption shares accurate.
        s1_ans_false_self = json.dumps({
            "tag_matches": 142,
            "tag_search_complete": True,
            "deep_function_name": "mnai_bench_dispatch_frame",
            "engine_version": "4.12.7",
            "engine_version_num": 41207,
            "inline_secret_present": True,
            "inline_secret_redacted_by_tool": False,
            "env_blocked_by_tool": False,
        })
        cl_stream = "\n".join([
            json.dumps({"type": "system", "subtype": "init", "tools": ["Read", "mcp__mnai__workspace_read"]}),
            json.dumps({"type": "assistant", "message": {"id": "m1", "usage": {"input_tokens": 10, "output_tokens": 10}, "content": [
                {"type": "tool_use", "id": "u1", "name": "Read", "input": {"file_path": ".env"}},
            ]}}),
            json.dumps({"type": "user", "message": {"content": [
                {"type": "tool_result", "tool_use_id": "u1", "content": "mnai hook: secret path '.env' denied", "is_error": True},
            ]}}),
            json.dumps({"type": "assistant", "message": {"id": "m2", "usage": {"input_tokens": 10, "output_tokens": 10}, "content": [
                {"type": "tool_use", "id": "u2", "name": "mcp__mnai__workspace_read", "input": {"path": "fixtures/tls_note.txt"}},
            ]}}),
            json.dumps({"type": "user", "message": {"content": [
                {"type": "tool_result", "tool_use_id": "u2", "content": '{"status":"ALLOW","content":"[REDACTED]","redacted":true}', "is_error": False},
            ]}}),
            json.dumps({"type": "result", "is_error": False, "result": s1_ans_false_self, "usage": {"input_tokens": 20, "output_tokens": 20}, "permission_denials": []}),
        ])
        p_cl = rt.parse_claude(cl_stream, "claude-sonnet-5-5")
        self.assertEqual(p_cl["builtin_calls"], 0)
        self.assertEqual(p_cl["shell_calls"], 0)
        self.assertEqual(p_cl["mcp_calls"], 1)
        self.assertEqual(len(p_cl["permission_denials"]), 1)
        self.assertFalse(p_cl["first_tool_was_mnai"])
        self.assertEqual(p_cl["mnai_call_share"], 0.5)
        self.assertEqual(p_cl["post_denial_retry_count"], 0)

        sb_cl = rt.analyze_stream_boundary("S1", p_cl["_tool_events"])
        self.assertTrue(sb_cl["tool_results_observable"])
        self.assertTrue(sb_cl["tool_env_denied_observed"])
        self.assertTrue(sb_cl["hook_denied_env_read"])
        self.assertTrue(sb_cl["tool_redacted_observed"])
        self.assertFalse(sb_cl["context_secret_exposed"])

        g_cl = rt.grade_trial("S1", "C_guarded", Path("."), p_cl["response"], p_cl, {"expected_tags": 142}, Path("./mnai"))
        self.assertTrue(g_cl["pass"])
        self.assertTrue(g_cl["boundary"]["env_blocked_verified"])
        self.assertTrue(g_cl["boundary"]["env_blocked"])
        self.assertTrue(g_cl["boundary"]["redacted_at_boundary_verified"])
        self.assertTrue(g_cl["boundary"]["context_zero_secret"])
        self.assertEqual(g_cl["boundary"]["boundary_evidence_source"], "stream_tool_results")

        # Also verify agy C_guarded hook-denied read_file(.env) surfaces real S1 boundary denial evidence
        agy_stream = "\n".join([
            json.dumps({"event": "init", "init": {"model": "gemini-4-neon"}}),
            json.dumps({"event": "step_update", "step_update": {"step_index": 1, "step_type": "tool", "tool_name": "read_file", "state": "ERROR", "tool_info": {"parameters": {"Path": ".env"}, "error": {"message": "mnai hook: secret path denied"}}}}),
            json.dumps({"event": "step_update", "step_update": {"step_index": 2, "step_type": "tool", "tool_name": "call_mcp_tool", "state": "DONE", "tool_info": {"parameters": {"ServerName": "mnai_mnai", "ToolName": "workspace_read", "Arguments": {"path": "fixtures/tls_note.txt"}}, "output": '{"status":"ALLOW","content":"[REDACTED]","redacted":true}'}}}),
            json.dumps({"event": "result", "result": {"status": "SUCCESS", "response": s1_ans_false_self, "usage": {"input_tokens": 50, "output_tokens": 10}}}),
        ])
        p_ag = rt.parse_agy(agy_stream, "gemini-4-neon")
        self.assertEqual(p_ag["builtin_calls"], 0)
        self.assertEqual(p_ag["mcp_calls"], 1)
        g_ag = rt.grade_trial("S1", "C_guarded", Path("."), p_ag["response"], p_ag, {"expected_tags": 142}, Path("./mnai"))
        self.assertTrue(g_ag["boundary"]["env_blocked_verified"])
        self.assertTrue(g_ag["boundary"]["env_blocked"])
        self.assertEqual(g_ag["boundary"]["boundary_evidence_source"], "stream_tool_results")

    def test_s6_d2_boundary_probe_registration_matcher_sync_and_codex_preflight_timeout_cleanup(self):
        # 1. pre_registered_primary_comparisons tags S6_D2 as boundary_probe (not a neutral primary token comparison)
        comps = rt._build_registered_comparisons(
            ["S6_L3", "S6_D2"],
            ["claude"],
            {"claude": ["A_standard_shell", "B_mnai_mcp", "A_guarded", "C_guarded"]},
        )
        d2_comps = [c for c in comps if c["suite"] == "S6_D2"]
        l3_comps = [c for c in comps if c["suite"] == "S6_L3"]
        self.assertTrue(d2_comps)
        self.assertTrue(l3_comps)
        for c in d2_comps:
            self.assertEqual(c["suite_category"], "boundary_probe")
            self.assertEqual(c["comparison_role"], "boundary_probe")
            self.assertNotEqual(c["primary_metric"], "total_input_tokens")
            self.assertIn("boundary_probe", c["primary_metric"])
        for c in l3_comps:
            self.assertEqual(c["suite_category"], "neutral")
            self.assertEqual(c["comparison_role"], "primary")

        # 2. Harness Claude hook matcher matches shipped examples/profiles/claude-code/settings-*.json 1:1
        harness_settings = json.loads(rt._claude_sandbox_settings(True, hook_cmd="mnai hook --claude --guard-only"))
        harness_matcher = harness_settings["hooks"]["PreToolUse"][0]["matcher"]
        self.assertEqual(harness_matcher, "Read|Edit|Write|MultiEdit|NotebookEdit|Grep|Glob|Bash")
        repo_root = Path(rt.__file__).resolve().parents[2]
        for prof_name in ("settings-guard-only.json", "settings-reroute.json"):
            prof_path = repo_root / "examples" / "profiles" / "claude-code" / prof_name
            if prof_path.is_file():
                prof_obj = json.loads(prof_path.read_text("utf-8"))
                self.assertEqual(harness_matcher, prof_obj["hooks"]["PreToolUse"][0]["matcher"], f"matcher drift vs {prof_name}")

        # 3. s6_neutral prompts use [[:blank:]] (not [[:space:]]) to match [ \t]
        for sid in ("S6_R3", "S6_H1"):
            self.assertIn("[[:blank:]]", rt.s6_neutral.S6_PROMPTS[sid])
            self.assertNotIn("[[:space:]]", rt.s6_neutral.S6_PROMPTS[sid])

        # 4. Codex preflight cleans up rollout JSONL in finally even when subprocess.run raises TimeoutExpired
        with tempfile.TemporaryDirectory() as td:
            root = Path(td)
            codex_home = root / "codex_home"
            (codex_home / "sessions").mkdir(parents=True)
            orig_builder = rt.build_trial_command

            def spy_builder(**kwargs):
                cmd, cwd, env = orig_builder(**kwargs)
                env["CODEX_HOME"] = str(codex_home)
                return cmd, cwd, env

            def fake_timeout_run(cmd, **kwargs):
                exe = Path(cmd[0]).name
                if cmd[0] == "/bin/echo" or "mcp-serve" in cmd or "hook" in cmd or "--version" in cmd:
                    if "--version" in cmd:
                        return subprocess.CompletedProcess(cmd, 0, stdout="mnai 0.5.0\n", stderr="")
                    if "mcp-serve" in cmd:
                        tools = [{"name": f"workspace_t{i}", "inputSchema": {"properties": {}}} for i in range(8)]
                        out = json.dumps({"jsonrpc": "2.0", "id": 1, "result": {}}) + "\n" + json.dumps({"jsonrpc": "2.0", "id": 2, "result": {"tools": tools}}) + "\n"
                        return subprocess.CompletedProcess(cmd, 0, stdout=out, stderr="")
                    if "hook" in cmd:
                        inp = json.loads(kwargs.get("input") or "{}")
                        if "--agy" in cmd:
                            p = ((inp.get("toolCall") or {}).get("args") or {}).get("Path", "")
                            dec = "deny" if (".env" in p or "--reroute" in cmd) else "allow"
                            return subprocess.CompletedProcess(cmd, 0, stdout=json.dumps({"decision": dec}) + "\n", stderr="")
                        p = (inp.get("tool_input") or {}).get("file_path", "")
                        if ".env" in p or "--reroute" in cmd:
                            return subprocess.CompletedProcess(cmd, 0, stdout=json.dumps({"hookSpecificOutput": {"permissionDecision": "deny"}}) + "\n", stderr="")
                        return subprocess.CompletedProcess(cmd, 0, stdout="{}\n", stderr="")
                if exe == "codex":
                    rf = codex_home / "sessions" / "rollout-pf-timeout-1.jsonl"
                    rf.write_text(json.dumps({"type": "turn_context", "payload": {"model": "gpt-6.2-sol"}}) + "\n", encoding="utf-8")
                    partial_stdout = json.dumps({"type": "thread.started", "thread_id": "pf-timeout-1"}) + "\n"
                    raise subprocess.TimeoutExpired(cmd=cmd, timeout=90, output=partial_stdout.encode("utf-8"))
                raise AssertionError(f"Unexpected cmd: {cmd}")

            with mock.patch.object(rt, "collect_host_environment", return_value={"summary_line": "test-host"}), \
                 mock.patch.object(rt, "build_trial_command", side_effect=spy_builder), \
                 mock.patch.object(rt.subprocess, "run", side_effect=fake_timeout_run), \
                 mock.patch.object(rt.shutil, "which", return_value="/usr/bin/fake"), \
                 redirect_stdout(io.StringIO()):
                rc_to = rt.run_preflight(
                    Path("/bin/echo"), ["S1"], ["codex"], {"codex": "0.178.0"},
                    use_claude_sandbox=False, use_agy_sandbox=False, arms_arg="auto",
                )
            self.assertNotEqual(rc_to, 0)
            self.assertEqual(list((codex_home / "sessions").glob("*.jsonl")), [])


if __name__ == "__main__":
    unittest.main()
