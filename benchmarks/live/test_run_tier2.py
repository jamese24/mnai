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
  6. Receipt resume provenance mismatch guard
  7. Missing-usage arithmetic & exit-0 error counting in aggregate()
"""
import io
import json
import os
import subprocess
import sys
import tempfile
import unittest
from contextlib import redirect_stdout
from pathlib import Path
from unittest import mock

HERE = Path(__file__).resolve().parent
sys.path.insert(0, str(HERE))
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
            (out_dir / "receipts" / "NC_claude_B_mnai_mcp_r1.json").write_text(
                json.dumps({"prompt_sha256": "deadbeef", "mnai_sha256": "0" * 64, "runner_sha256": "bad", "sandbox_requested": False}),
                encoding="utf-8",
            )
            with self.assertRaises(RuntimeError):
                rt.run_trial("NC", "claude", "B_mnai_mcp", 1, Path("/bin/echo"), "0" * 64, out_dir, {"claude": "test"})

    def test_aggregate_handles_missing_usage_and_exit0_errors(self):
        r_a1 = {
            "suite_id": "NC", "provider": "claude", "arm_id": "A_standard_shell", "run_idx": 1,
            "model_version_id": "claude-sonnet-5-5", "exit_code": 0, "timed_out": False, "status": "SUCCESS",
            "wall_sec": 2.0, "mcp_calls": 0, "shell_calls": 0, "builtin_calls": 0, "permission_denials": [],
            "usage": {"total_input_tokens": 20000, "uncached_input_tokens": 10, "cache_read_tokens": 10000, "cache_write_tokens": 9990, "output_tokens": 15, "estimated_api_equivalent_usd": 0.05, "cli_reported_cost_usd": 0.04},
            "grade": {"pass": True, "boundary": {"zero_shell": False}},
        }
        r_a2 = {
            "suite_id": "NC", "provider": "claude", "arm_id": "A_standard_shell", "run_idx": 2,
            "model_version_id": "claude-sonnet-5-5", "exit_code": 0, "timed_out": True, "status": "PARSE_ERROR",
            "wall_sec": 240.0, "mcp_calls": None, "shell_calls": None, "builtin_calls": None, "permission_denials": [],
            "usage": None,
            "grade": {"pass": False, "boundary": {"zero_shell": False}},
        }
        r_b1 = {
            "suite_id": "NC", "provider": "claude", "arm_id": "B_mnai_mcp", "run_idx": 1,
            "model_version_id": "claude-sonnet-5-5", "exit_code": 0, "timed_out": False, "status": "SUCCESS",
            "wall_sec": 1.5, "mcp_calls": 0, "shell_calls": 0, "builtin_calls": 0, "permission_denials": [],
            "usage": {"total_input_tokens": 5000, "uncached_input_tokens": 5, "cache_read_tokens": 2500, "cache_write_tokens": 2495, "output_tokens": 15, "estimated_api_equivalent_usd": 0.01, "cli_reported_cost_usd": 0.01},
            "grade": {"pass": True, "boundary": {"zero_shell": True}},
        }
        r_b2 = {
            "suite_id": "NC", "provider": "claude", "arm_id": "B_mnai_mcp", "run_idx": 2,
            "model_version_id": "claude-sonnet-5-5", "exit_code": 0, "timed_out": False, "status": "SUCCESS",
            "wall_sec": 1.6, "mcp_calls": 0, "shell_calls": 0, "builtin_calls": 0, "permission_denials": [],
            "usage": {"total_input_tokens": 5100, "uncached_input_tokens": 5, "cache_read_tokens": 2550, "cache_write_tokens": 2545, "output_tokens": 15, "estimated_api_equivalent_usd": 0.01, "cli_reported_cost_usd": 0.01},
            "grade": {"pass": True, "boundary": {"zero_shell": True}},
        }
        buf = io.StringIO()
        with redirect_stdout(buf):
            summary = rt.aggregate([r_a1, r_a2, r_b1, r_b2], ["NC"], ["claude"], "0" * 64, {"claude": "test"})
        a_st = summary["suites"]["NC"]["claude"]["arms"]["A_standard_shell"]
        paired = summary["suites"]["NC"]["claude"]["paired_B_minus_A"]
        self.assertEqual(a_st["n"], 2)
        self.assertEqual(a_st["usage_measured_n"], 1)
        self.assertEqual(a_st["errors"], 1)  # exit_code=0 with status=PARSE_ERROR counted
        self.assertEqual(a_st["total_input_min"], 20000)  # NOT 0
        self.assertEqual(a_st["total_input_spread"], 0)
        self.assertEqual(paired["n_pairs"], 2)
        self.assertEqual(paired["n_pairs_usage"], 1)
        self.assertEqual(paired["total_input_delta_med"], -15000)


if __name__ == "__main__":
    unittest.main()
