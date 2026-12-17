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
            for drop_k in ("run_id", "grade", "timeout_s", "status", "stream_complete", "sandbox_evidence", "arm_order_seed"):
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
            {"grader_python_version": "3.99.0"},
            {"prompt_sha256": {"NC": "0" * 64}},
        ):
            bad_m = dict(m_obj)
            bad_m.update(mut)
            self.assertTrue(rt.verify_manifest_compatibility(bad_m, **base_kw), f"expected mismatch for {mut}")

    def test_resolve_provider_arms(self):
        self.assertEqual(rt.resolve_provider_arms("claude", "auto"), ["A_standard_shell", "A_lean_builtin", "B_mnai_mcp"])
        self.assertEqual(rt.resolve_provider_arms("codex", "auto"), ["A_standard_shell", "B_mnai_mcp"])
        self.assertEqual(rt.resolve_provider_arms("gemini", "auto"), ["A_standard_shell", "B_mnai_mcp"])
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


if __name__ == "__main__":
    unittest.main()
