#!/usr/bin/env python3
# SPDX-License-Identifier: Apache-2.0
"""Standalone zero-dependency test suite for mnai (ISO C17 CLI + Format 1B + stdio MCP)."""

import hashlib
import json
import os
import pathlib
import shutil
import struct
import subprocess
import sys
import tempfile
import time


if not __debug__:
    raise SystemExit("ERROR: run test_mnai.py without Python -O so assertions execute")


REPO_ROOT = pathlib.Path(__file__).resolve().parent.parent
STRICT_CFLAGS = "-std=c17 -Wall -Wextra -Werror -pedantic -O2"


def run_cmd(args, cwd, stdin_data=None, timeout=30, env=None):
    return subprocess.run(
        args,
        cwd=str(cwd),
        input=stdin_data,
        capture_output=True,
        timeout=timeout,
        env=env,
    )


def send_mcp(mnai_bin, workspace_dir, requests, extra_args=None, timeout=30, launch_cwd=None):
    cmd = [str(mnai_bin), "mcp-serve", "--workspace", str(workspace_dir)]
    if extra_args:
        cmd.extend(extra_args)
    payload = ("\n".join(json.dumps(r) for r in requests) + "\n").encode("utf-8")
    res = run_cmd(cmd, cwd=launch_cwd or workspace_dir, stdin_data=payload, timeout=timeout)
    by_id = {}
    raw_responses = []
    for raw_line in res.stdout.decode("utf-8", errors="replace").splitlines():
        line = raw_line.strip()
        if not line:
            continue
        obj = json.loads(line)
        raw_responses.append(obj)
        if "id" in obj and obj["id"] is not None:
            rid = obj["id"]
            assert rid not in by_id, f"duplicate JSON-RPC response id {rid}"
            by_id[rid] = obj
    assert len(raw_responses) == len(requests), (
        f"expected {len(requests)} responses, got {len(raw_responses)}"
    )
    return res, by_id, raw_responses


def parse_mcp_payload(resp):
    assert "error" not in resp, f"unexpected JSON-RPC error: {resp}"
    result = resp.get("result")
    assert isinstance(result, dict), f"missing result dict: {resp}"
    sc = result.get("structuredContent")
    content = result.get("content")
    assert isinstance(sc, dict), f"missing structuredContent dict: {resp}"
    assert isinstance(content, list) and len(content) == 1, f"missing content[0]: {resp}"
    assert content[0].get("type") == "text" and isinstance(content[0].get("text"), str), resp
    text_obj = json.loads(content[0]["text"])
    assert text_obj == sc, f"content[0].text != structuredContent: {text_obj} vs {sc}"
    return sc


def make_synthetic_pem():
    # Assembled dynamically so static secret scanners do not false-positive on test code.
    begin = "-----BE" + "GIN " + "PRIV" + "ATE KEY-----\n"
    end = "-----END " + "PRIV" + "ATE KEY-----\n"
    body = "MIIBVQIBADANBgkqhkiG9w0BAQEFAASCAT8wggE7AgEAAkEAtestfakekey0001\n"
    body += "FAKEKEYBODYLINE2NOTAREALSECRET0000000000000000000000000000000002\n"
    return begin + body + end, "FAKEKEYBODYLINE2NOTAREALSECRET"


def check_01_build_selftest_and_reserved(build_dir):
    for name in ("Makefile", "mnai.c", "mnai.h"):
        shutil.copy2(REPO_ROOT / name, build_dir / name)

    cflags = os.environ.get("MNAI_TEST_CFLAGS", STRICT_CFLAGS)
    make_res = run_cmd(["make", f"CFLAGS={cflags}"], cwd=build_dir)
    assert make_res.returncode == 0, f"make failed: {make_res.stderr.decode()}"
    built_bin = build_dir / "mnai"
    assert built_bin.is_file(), "mnai binary not produced"

    ext_bin = os.environ.get("MNAI_BIN")
    mnai_bin = pathlib.Path(ext_bin).resolve() if ext_bin else built_bin
    assert mnai_bin.is_file(), f"MNAI_BIN not found: {mnai_bin}"

    st = run_cmd([str(mnai_bin), "selftest"], cwd=build_dir)
    out = st.stdout.decode("utf-8").strip()
    assert st.returncode == 0, f"selftest failed: {out} {st.stderr.decode()}"
    assert "SELFTEST_OK" in out, out
    assert "gate_states=64/64" in out, out
    assert "ops=6/6" in out, out
    assert "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad" in out, out

    ver = run_cmd([str(mnai_bin), "--version"], cwd=build_dir)
    assert ver.returncode == 0 and ver.stdout.decode().startswith("mnai "), ver.stdout

    for reserved in ("plan", "stepback", "session", "compact-hook", "compact_hook"):
        r = run_cmd([str(mnai_bin), reserved], cwd=build_dir)
        assert r.returncode == 2, f"reserved command {reserved} exited {r.returncode}"

    shim = run_cmd([str(mnai_bin), "jail-shim"], cwd=build_dir)
    assert shim.returncode == 126, f"jail-shim exited {shim.returncode}"

    return mnai_bin, out


def check_02_format_1b_and_reference_decoder(mnai_bin, ws):
    sample_text = "alpha line\nbeta \u03bb\u03bc\u03bd line\r\ngamma line\n".encode("utf-8")
    expected_sha = hashlib.sha256(sample_text).hexdigest()
    src = ws / "sample.txt"
    packed = ws / "sample.bin"
    restored = ws / "restored.txt"
    src.write_bytes(sample_text)

    fold = run_cmd([str(mnai_bin), "fold", "sample.txt", "sample.bin"], cwd=ws)
    assert fold.returncode == 0, fold.stderr.decode()
    assert fold.stdout.decode().strip() == expected_sha

    raw = packed.read_bytes()
    assert raw[:4] == b"MN\x01\x00", "Format 1B magic mismatch"
    (plen,) = struct.unpack(">I", raw[4:8])
    assert plen == len(sample_text) and len(raw) == 40 + plen
    assert raw[8:40] == hashlib.sha256(sample_text).digest()

    # Fresh destination required for fold and unfold
    fold_dup = run_cmd([str(mnai_bin), "fold", "sample.txt", "sample.bin"], cwd=ws)
    assert fold_dup.returncode != 0, "fold must reject existing destination"

    unfold = run_cmd([str(mnai_bin), "unfold", "sample.bin", "restored.txt"], cwd=ws)
    assert unfold.returncode == 0, unfold.stderr.decode()
    assert restored.read_bytes() == sample_text

    unfold_dup = run_cmd([str(mnai_bin), "unfold", "sample.bin", "restored.txt"], cwd=ws)
    assert unfold_dup.returncode != 0, "unfold must reject existing destination"

    ref_dec = REPO_ROOT / "reference_decoder.py"
    dec_v = run_cmd([sys.executable, str(ref_dec), "--verify", str(packed)], cwd=ws)
    assert dec_v.returncode == 0 and dec_v.stdout.decode().strip() == expected_sha
    dec_r = run_cmd([sys.executable, str(ref_dec), "--render", str(packed)], cwd=ws)
    assert dec_r.returncode == 0 and dec_r.stdout == sample_text

    # Default output path for 1-arg fold must be store.bin
    f_def = run_cmd([str(mnai_bin), "fold", "sample.txt"], cwd=ws)
    assert f_def.returncode == 0 and f_def.stdout.decode().strip() == expected_sha
    assert (ws / "store.bin").is_file(), "default fold output must be store.bin"
    d_def = run_cmd([sys.executable, str(ref_dec), "--verify", str(ws / "store.bin")], cwd=ws)
    assert d_def.returncode == 0 and d_def.stdout.decode().strip() == expected_sha

    # 0-byte payload round-trip
    empty_src = ws / "empty.txt"
    empty_src.write_bytes(b"")
    empty_sha = hashlib.sha256(b"").hexdigest()
    f0 = run_cmd([str(mnai_bin), "fold", "empty.txt", "empty.bin"], cwd=ws)
    assert f0.returncode == 0 and f0.stdout.decode().strip() == empty_sha
    u0 = run_cmd([str(mnai_bin), "unfold", "empty.bin", "empty_out.txt"], cwd=ws)
    assert u0.returncode == 0 and (ws / "empty_out.txt").read_bytes() == b""
    d0 = run_cmd([sys.executable, str(ref_dec), "--verify", str(ws / "empty.bin")], cwd=ws)
    assert d0.returncode == 0 and d0.stdout.decode().strip() == empty_sha

    # Negative Format 1B containers: truncated, trailing byte, corrupted digest, invalid UTF-8
    bad_cases = {
        "trunc.bin": raw[:-1],
        "trail.bin": raw + b"\x00",
        "bad_digest.bin": raw[:8] + bytes([raw[8] ^ 0xFF]) + raw[9:],
    }
    bad_utf8 = b"\xff\xfe\xfd"
    bad_cases["bad_utf8.bin"] = (
        b"MN\x01\x00" + struct.pack(">I", len(bad_utf8)) + hashlib.sha256(bad_utf8).digest() + bad_utf8
    )
    for name, data in bad_cases.items():
        p = ws / name
        p.write_bytes(data)
        u = run_cmd([str(mnai_bin), "unfold", name], cwd=ws)
        d = run_cmd([sys.executable, str(ref_dec), "--verify", str(p)], cwd=ws)
        assert u.returncode != 0, f"mnai unfold must reject {name}"
        assert d.returncode != 0, f"reference_decoder must reject {name}"

    return f"sha256={expected_sha[:16]}... parity=exact empty_rt=ok negative_cases=4/4"


def check_03_slice_clean_and_meter(mnai_bin, ws):
    lines = [f"line-{i:02d}\n" for i in range(1, 11)]
    (ws / "slice.txt").write_text("".join(lines), encoding="utf-8")

    for cmd_name in ("code-slice", "transcript-slice"):
        r = run_cmd([str(mnai_bin), cmd_name, "slice.txt", "3", "6"], cwd=ws)
        assert r.returncode == 0
        assert r.stdout.decode("utf-8") == "".join(lines[2:6])

    oob = run_cmd([str(mnai_bin), "code-slice", "slice.txt", "8", "12"], cwd=ws)
    assert oob.returncode != 0 and oob.stdout == b"", "incomplete range must not emit partial output"

    # Output > 64 KiB must fail with no partial excerpt
    (ws / "wide.txt").write_text(("a" * 999 + "\n") * 70, encoding="utf-8")
    wide_r = run_cmd([str(mnai_bin), "code-slice", "wide.txt", "1", "70"], cwd=ws)
    assert wide_r.returncode != 0 and wide_r.stdout == b"", "slice >64 KiB must fail cleanly"

    (ws / "nul.txt").write_bytes(b"abc\x00def\n")
    nul_r = run_cmd([str(mnai_bin), "code-slice", "nul.txt", "1", "1"], cwd=ws)
    assert nul_r.returncode != 0

    (ws / "crlf.txt").write_bytes(b"one\r\ntwo\r\nthree\r\n")
    cl = run_cmd([str(mnai_bin), "clean", "crlf.txt"], cwd=ws)
    assert cl.returncode == 0 and cl.stdout == b"one\ntwo\nthree\n"

    m0 = run_cmd([str(mnai_bin), "ctx-meter", "0"], cwd=ws)
    m16 = run_cmd([str(mnai_bin), "ctx-meter", "16"], cwd=ws)
    m20 = run_cmd([str(mnai_bin), "ctx-meter", "20"], cwd=ws)
    mbad = run_cmd([str(mnai_bin), "ctx-meter", "notanumber"], cwd=ws)
    assert m0.returncode == 0 and m0.stdout.decode().strip() == "GREEN"
    assert m16.returncode == 0 and m16.stdout.decode().strip() == "WARN_SOFT_CLIFF"
    assert m20.returncode == 1 and m20.stdout.decode().strip() == "BLOCK_HARD_CAP"
    assert mbad.returncode == 2

    return "code-slice/transcript-slice/clean/ctx-meter OK"


def check_04_stage_diff_checkpoint_and_revision(mnai_bin, ws):
    target = ws / "app.txt"
    target.write_text("line1\nline2\nline3\nline4\n", encoding="utf-8")

    dry = run_cmd([str(mnai_bin), "stage", "--dry-run", "app.txt", "line1\nline2_mod\nline3\nline4\n"], cwd=ws)
    assert dry.returncode == 0, dry.stderr.decode()
    assert not (ws / ".mnai-stage").exists(), "dry-run must not write .mnai-stage"

    st = run_cmd([str(mnai_bin), "stage", "app.txt", "line1\nline2_mod\nline3\nline4\n"], cwd=ws)
    assert st.returncode == 0, st.stderr.decode()
    assert target.read_text(encoding="utf-8") == "line1\nline2\nline3\nline4\n", "stage must not modify live file"

    df = run_cmd([str(mnai_bin), "diff", "app.txt"], cwd=ws)
    assert df.returncode == 0, df.stderr.decode()
    df_obj = json.loads(df.stdout.decode("utf-8"))
    assert df_obj.get("eol_changed") is False
    assert "-line2" in df_obj.get("diff", "") and "+line2_mod" in df_obj.get("diff", "")

    cp = run_cmd([str(mnai_bin), "checkpoint", "--workspace"], cwd=ws)
    assert cp.returncode == 0, cp.stderr.decode()
    cp_obj = json.loads(cp.stdout.decode("utf-8"))
    assert len(cp_obj.get("workspace_sha256", "")) == 64

    # Post-modification delta: mutating live file invalidates base revision for diff and repeated proposal
    target.write_text("line1\nline2_changed_externally\nline3\nline4\n", encoding="utf-8")
    stale_diff = run_cmd([str(mnai_bin), "diff", "app.txt"], cwd=ws)
    assert stale_diff.returncode != 0, "diff against mutated live file must fail stale revision"
    stale_st = run_cmd([str(mnai_bin), "stage", "app.txt", "line1\nline2_mod\nline3\nline4\n"], cwd=ws)
    assert stale_st.returncode != 0, "repeating staged proposal against mutated live file must fail stale revision"

    return f"workspace_sha256={cp_obj['workspace_sha256'][:16]}... stale_revision=rejected"


def check_05_streaming_16mib_and_stale_cursor(mnai_bin, ws):
    # Generate 15.26 MiB (15,999,926 bytes, below 16 MiB cap) UTF-8 file and one >16 MiB file
    filler_line = ("x" * 63 + "\n").encode("utf-8")  # 64 bytes/line
    needle = "MNAI_STREAM_NEEDLE_2026"
    total_lines = 250000
    big_path = ws / "big_15mb.txt"
    with big_path.open("wb") as fh:
        fh.write(f"start {needle} row-1\n".encode("utf-8"))
        for _ in range(124998):
            fh.write(filler_line)
        fh.write(f"middle {needle} row-125000\n".encode("utf-8"))
        for _ in range(124999):
            fh.write(filler_line)
        fh.write(f"tail {needle} row-250000\n".encode("utf-8"))

    size_bytes = big_path.stat().st_size
    assert 15 * 1024 * 1024 <= size_bytes < 16 * 1024 * 1024, f"unexpected size {size_bytes}"

    # Oversized (>16 MiB) file should be counted as omitted, not silently dropped
    over_path = ws / "over_16mb.txt"
    with over_path.open("wb") as fh:
        chunk = filler_line * 1024  # 64 KiB
        for _ in range(260):  # 16.25 MiB
            fh.write(chunk)

    t0 = time.perf_counter()
    sr = run_cmd([str(mnai_bin), "search", needle, "big_15mb.txt"], cwd=ws)
    elapsed_ms = (time.perf_counter() - t0) * 1000.0
    assert sr.returncode == 0, sr.stderr.decode()
    sr_obj = json.loads(sr.stdout.decode("utf-8"))
    assert sr_obj["count"] == 3, sr_obj
    assert sr_obj["skipped_files"] == 0, sr_obj
    assert sr_obj["complete"] is True, sr_obj

    # Directory search accounts for >16 MiB omission explicitly
    dsr = run_cmd([str(mnai_bin), "search", needle], cwd=ws)
    assert dsr.returncode == 0
    dsr_obj = json.loads(dsr.stdout.decode("utf-8"))
    assert dsr_obj["count"] == 3 and dsr_obj["skipped_files"] >= 1, dsr_obj

    # Read tail line range of ~15.26 MiB file
    rd = run_cmd([str(mnai_bin), "read", "big_15mb.txt", "--start-line", str(total_lines - 1), "--end-line", str(total_lines)], cwd=ws)
    assert rd.returncode == 0, rd.stderr.decode()
    rd_obj = json.loads(rd.stdout.decode("utf-8"))
    assert f"tail {needle} row-250000" in rd_obj.get("content", ""), rd_obj

    # Pagination (>64 hits) + stale cursor rejection after file mutation
    many = ws / "many_hits.txt"
    many.write_text("".join(f"HIT_TOKEN_{i:03d}\n" for i in range(1, 91)), encoding="utf-8")
    p1 = run_cmd([str(mnai_bin), "search", "HIT_TOKEN_", "many_hits.txt", "--compact"], cwd=ws)
    assert p1.returncode == 0
    p1_obj = json.loads(p1.stdout.decode("utf-8"))
    assert p1_obj["count"] == 64 and p1_obj["has_more"] is True and p1_obj.get("next_cursor")

    p2 = run_cmd([str(mnai_bin), "search", "HIT_TOKEN_", "many_hits.txt", "--compact", "--cursor", p1_obj["next_cursor"]], cwd=ws)
    assert p2.returncode == 0
    p2_obj = json.loads(p2.stdout.decode("utf-8"))
    assert p2_obj["count"] == 26 and p2_obj["has_more"] is False and p2_obj["complete"] is True

    # Mutate file and replay cursor -> must fail closed
    with many.open("a", encoding="utf-8") as fh:
        fh.write("HIT_TOKEN_091\n")
    stale = run_cmd([str(mnai_bin), "search", "HIT_TOKEN_", "many_hits.txt", "--compact", "--cursor", p1_obj["next_cursor"]], cwd=ws)
    assert stale.returncode != 0, "stale search cursor must fail closed after file mutation"

    return f"size={size_bytes}B search_ms={elapsed_ms:.1f}ms pagination=64+26 stale_cursor=rejected"


def check_06_security_boundaries(mnai_bin, ws, outside_file):
    pem_text, pem_secret_marker = make_synthetic_pem()
    (ws / "test_key.pem").write_text(pem_text, encoding="utf-8")
    dotenv_secret = "MNAI_TEST_DOTENV_SENTINEL_VALUE_98765"
    (ws / ".env").write_text(f"API_SECRET={dotenv_secret}\n", encoding="utf-8")
    (ws / "clean.txt").write_text("hello world\n", encoding="utf-8")

    # Symlink pointing outside workspace
    escape_link = ws / "escape_link.txt"
    os.symlink(str(outside_file), str(escape_link))

    # PEM read must redact and leak zero raw bytes
    rd_pem = run_cmd([str(mnai_bin), "read", "test_key.pem"], cwd=ws)
    assert rd_pem.returncode == 0, rd_pem.stderr.decode()
    rd_pem_out = rd_pem.stdout.decode("utf-8")
    assert "[REDACTED]" in rd_pem_out and pem_secret_marker not in rd_pem_out

    # Guard scan on PEM vs clean
    g_pem = run_cmd([str(mnai_bin), "guard", "--json", "test_key.pem"], cwd=ws)
    assert g_pem.returncode != 0
    assert pem_secret_marker not in g_pem.stdout.decode("utf-8")
    g_pem_obj = json.loads(g_pem.stdout.decode("utf-8"))
    assert g_pem_obj.get("status") == "BLOCKED" and g_pem_obj.get("verdict") == "BLOCKED"
    assert g_pem_obj.get("clean") is False and g_pem_obj.get("reason") == "secret_detected"
    assert len(g_pem_obj.get("sha256", "")) == 64

    g_clean = run_cmd([str(mnai_bin), "guard", "--json", "clean.txt"], cwd=ws)
    assert g_clean.returncode == 0
    g_clean_obj = json.loads(g_clean.stdout.decode("utf-8"))
    assert g_clean_obj.get("status") == "ALLOW" and g_clean_obj.get("verdict") == "CLEAN"
    assert g_clean_obj.get("clean") is True and len(g_clean_obj.get("sha256", "")) == 64

    # Guard --json must redact paths that contain a secret prefix rather than echoing them
    sec_name = "gh" + "p_testtoken1234567890.txt"
    g_secpath = run_cmd([str(mnai_bin), "guard", "--json", sec_name], cwd=ws)
    assert g_secpath.returncode == 2
    g_secpath_raw = g_secpath.stdout.decode("utf-8") + g_secpath.stderr.decode("utf-8")
    assert sec_name not in g_secpath_raw, f"guard --json echoed secret path: {g_secpath_raw}"
    g_secpath_obj = json.loads(g_secpath.stdout.decode("utf-8"))
    assert g_secpath_obj.get("status") == "BLOCKED" and g_secpath_obj.get("reason") == "denied_path"
    assert g_secpath_obj.get("path") == "[REDACTED]", g_secpath_obj

    # code-slice must refuse PEM secret files
    cs_pem = run_cmd([str(mnai_bin), "code-slice", "test_key.pem", "1", "2"], cwd=ws)
    assert cs_pem.returncode == 2 and pem_secret_marker not in cs_pem.stdout.decode("utf-8")

    # .env must be denied on read, guard, search, and CLI list
    rd_env = run_cmd([str(mnai_bin), "read", ".env"], cwd=ws)
    assert rd_env.returncode != 0 and dotenv_secret not in rd_env.stdout.decode("utf-8")
    g_env = run_cmd([str(mnai_bin), "guard", ".env"], cwd=ws)
    assert g_env.returncode != 0 and dotenv_secret not in g_env.stdout.decode("utf-8")
    sr_env = run_cmd([str(mnai_bin), "search", dotenv_secret], cwd=ws)
    assert sr_env.returncode == 0 and json.loads(sr_env.stdout.decode("utf-8"))["count"] == 0
    assert dotenv_secret not in sr_env.stdout.decode("utf-8")
    ls_env = run_cmd([str(mnai_bin), "list"], cwd=ws)
    assert ls_env.returncode == 0
    ls_paths = [e["path"] for e in json.loads(ls_env.stdout.decode("utf-8"))["entries"]]
    assert ".env" not in ls_paths and "clean.txt" in ls_paths

    # Path traversal and symlink escape must be refused
    for bad_path in ("../outside.txt", "../../etc/passwd", "/etc/passwd", "escape_link.txt"):
        r = run_cmd([str(mnai_bin), "read", bad_path], cwd=ws)
        assert r.returncode != 0, f"read must reject {bad_path}"
        assert "OUTSIDE_SENTINEL" not in r.stdout.decode("utf-8")

    return "pem_redacted=true dotenv_denied=true traversal_and_symlink_blocked=true"


def check_07_mcp_serve_jsonrpc(mnai_bin, ws):
    pem_text, pem_secret_marker = make_synthetic_pem()
    (ws / "notes.txt").write_text("alpha\nbeta needle\ngamma\n", encoding="utf-8")
    (ws / "secret.pem").write_text(pem_text, encoding="utf-8")
    dotenv_secret = "MCP_DOTENV_SENTINEL_12345"
    (ws / ".env").write_text(f"SECRET={dotenv_secret}\n", encoding="utf-8")

    # 1. Read-only mode launched from a different CWD to exercise --workspace chdir
    ro_reqs = [
        {"jsonrpc": "2.0", "id": 1, "method": "initialize", "params": {"protocolVersion": "2025-11-25"}},
        {"jsonrpc": "2.0", "id": 2, "method": "tools/list", "params": {}},
        {"jsonrpc": "2.0", "id": 3, "method": "tools/call", "params": {"name": "workspace_list", "arguments": {}, "_meta": {"progressToken": "p1"}}},
        {"jsonrpc": "2.0", "id": 4, "method": "tools/call", "params": {"name": "workspace_search", "arguments": {"pattern": "needle", "compact": True}}},
        {"jsonrpc": "2.0", "id": 5, "method": "tools/call", "params": {"name": "workspace_read", "arguments": {"path": "notes.txt", "start_line": 2, "end_line": 2}}},
        {"jsonrpc": "2.0", "id": 6, "method": "tools/call", "params": {"name": "workspace_read", "arguments": {"path": "secret.pem"}}},
        {"jsonrpc": "2.0", "id": 7, "method": "tools/call", "params": {"name": "workspace_read", "arguments": {"path": ".env"}}},
        {"jsonrpc": "2.0", "id": 8, "method": "tools/call", "params": {"name": "workspace_read", "arguments": {"path": "../../etc/passwd"}}},
        {"jsonrpc": "2.0", "id": 9, "method": "tools/call", "params": {"name": "workspace_guard_scan", "arguments": {"path": "secret.pem"}}},
        {"jsonrpc": "2.0", "id": 10, "method": "tools/call", "params": {"name": "workspace_stage_edit", "arguments": {"path": "notes.txt", "content": "x\n", "dry_run": False}}},
        {"jsonrpc": "2.0", "id": 11, "method": "tools/call", "params": {"name": "workspace_checkpoint", "arguments": {}}},
        {"jsonrpc": "2.0", "id": 12, "method": "nonexistent/method", "params": {}},
    ]
    res, by_id, _ = send_mcp(mnai_bin, ws, ro_reqs, extra_args=["--read-only"], launch_cwd=ws.parent)
    assert res.returncode == 0, res.stderr.decode()
    raw_out = res.stdout.decode("utf-8")
    assert pem_secret_marker not in raw_out and dotenv_secret not in raw_out

    assert by_id[1]["result"]["serverInfo"]["name"] == "mnai"
    tool_names = [t["name"] for t in by_id[2]["result"]["tools"]]
    assert tool_names == [
        "workspace_read",
        "workspace_search",
        "workspace_list",
        "workspace_diff",
        "workspace_guard_scan",
    ], tool_names
    assert all(t["annotations"]["readOnlyHint"] is True for t in by_id[2]["result"]["tools"])

    list_obj = parse_mcp_payload(by_id[3])
    listed_paths = [e["path"] for e in list_obj["entries"]]
    assert ".env" not in listed_paths and "notes.txt" in listed_paths and "secret.pem" in listed_paths

    search_obj = parse_mcp_payload(by_id[4])
    assert search_obj["count"] == 1 and search_obj["complete"] is True

    read_obj = parse_mcp_payload(by_id[5])
    assert read_obj["content"].strip() == "beta needle"

    pem_obj = parse_mcp_payload(by_id[6])
    assert "[REDACTED]" in pem_obj["content"] and pem_secret_marker not in pem_obj["content"]

    assert "error" in by_id[7], ".env read must return JSON-RPC error"
    assert "error" in by_id[8], "path traversal must return JSON-RPC error"
    guard_obj = parse_mcp_payload(by_id[9])
    assert guard_obj["status"] == "BLOCKED" and guard_obj["reason"] == "secret_detected"
    assert "error" in by_id[10], "workspace_stage_edit must be blocked in --read-only"
    assert "error" in by_id[11], "workspace_checkpoint must be blocked in --read-only"
    assert by_id[12]["error"]["code"] == -32601

    # 2. Default mode (neither --read-only nor --allow-stage): dry_run allowed, stage write denied
    def_reqs = [
        {"jsonrpc": "2.0", "id": 1, "method": "tools/call", "params": {"name": "workspace_stage_edit", "arguments": {"path": "notes.txt", "content": "x\n", "dry_run": True}}},
        {"jsonrpc": "2.0", "id": 2, "method": "tools/call", "params": {"name": "workspace_stage_edit", "arguments": {"path": "notes.txt", "content": "x\n", "dry_run": False}}},
    ]
    res_def, by_id_def, _ = send_mcp(mnai_bin, ws, def_reqs)
    assert res_def.returncode == 0
    assert parse_mcp_payload(by_id_def[1])["dry_run"] is True
    assert by_id_def[2]["error"]["code"] == -32001

    # 3. --raw-parity mode returns raw CLI JSON result directly
    raw_reqs = [
        {"jsonrpc": "2.0", "id": 1, "method": "tools/call", "params": {"name": "workspace_read", "arguments": {"path": "notes.txt", "start_line": 1, "end_line": 1}}},
    ]
    res_raw, by_id_raw, _ = send_mcp(mnai_bin, ws, raw_reqs, extra_args=["--read-only", "--raw-parity"])
    assert res_raw.returncode == 0
    raw_res = by_id_raw[1]["result"]
    assert "structuredContent" not in raw_res and raw_res["content"].strip() == "alpha"

    # 4. --allow-stage mode: 7 tools, dry_run, stage, diff, checkpoint
    rw_reqs = [
        {"jsonrpc": "2.0", "id": 1, "method": "initialize", "params": {"protocolVersion": "2025-11-25"}},
        {"jsonrpc": "2.0", "id": 2, "method": "tools/list", "params": {}},
        {"jsonrpc": "2.0", "id": 3, "method": "tools/call", "params": {"name": "workspace_stage_edit", "arguments": {"path": "notes.txt", "content": "alpha\nbeta updated\ngamma\n", "dry_run": True}}},
        {"jsonrpc": "2.0", "id": 4, "method": "tools/call", "params": {"name": "workspace_stage_edit", "arguments": {"path": "notes.txt", "content": "alpha\nbeta updated\ngamma\n", "dry_run": False}}},
        {"jsonrpc": "2.0", "id": 5, "method": "tools/call", "params": {"name": "workspace_diff", "arguments": {"path": "notes.txt"}}},
        {"jsonrpc": "2.0", "id": 6, "method": "tools/call", "params": {"name": "workspace_checkpoint", "arguments": {}}},
    ]
    res_rw, by_id_rw, _ = send_mcp(mnai_bin, ws, rw_reqs, extra_args=["--allow-stage"])
    assert res_rw.returncode == 0, res_rw.stderr.decode()
    rw_tools = [t["name"] for t in by_id_rw[2]["result"]["tools"]]
    assert len(rw_tools) == 7, rw_tools
    assert "workspace_stage_edit" in rw_tools and "workspace_checkpoint" in rw_tools
    assert parse_mcp_payload(by_id_rw[3])["dry_run"] is True
    assert parse_mcp_payload(by_id_rw[4])["dry_run"] is False
    diff_obj = parse_mcp_payload(by_id_rw[5])
    assert "-beta needle" in diff_obj["diff"] and "+beta updated" in diff_obj["diff"]
    ckpt_obj = parse_mcp_payload(by_id_rw[6])
    assert len(ckpt_obj["workspace_sha256"]) == 64
    assert (ws / "notes.txt").read_text(encoding="utf-8") == "alpha\nbeta needle\ngamma\n"

    # 5. Frame limit (4094 accepted, 4095 rejected) and 19-call per-process cap (call 20 denied)
    base_ping = '{"jsonrpc":"2.0","id":1,"method":"ping","params":{"pad":"'
    tail_ping = '"}}'
    ok_frame = base_ping + ("a" * (4094 - len(base_ping) - len(tail_ping))) + tail_ping
    over_frame = base_ping + ("a" * (4095 - len(base_ping) - len(tail_ping))) + tail_ping
    assert len(ok_frame) == 4094 and len(over_frame) == 4095
    frame_res = run_cmd(
        [str(mnai_bin), "mcp-serve", "--workspace", str(ws), "--read-only"],
        cwd=ws.parent,
        stdin_data=(ok_frame + "\n" + over_frame + "\n").encode("utf-8"),
    )
    frame_lines = [json.loads(l) for l in frame_res.stdout.decode("utf-8").splitlines() if l.strip()]
    assert len(frame_lines) == 2
    assert frame_lines[0].get("result") == {}
    assert frame_lines[1]["error"]["code"] == -32001

    cap_reqs = [
        {"jsonrpc": "2.0", "id": i, "method": "tools/call", "params": {"name": "workspace_read", "arguments": {"path": "notes.txt", "start_line": 1, "end_line": 1}}}
        for i in range(1, 21)
    ]
    res_cap, by_id_cap, _ = send_mcp(mnai_bin, ws, cap_reqs, extra_args=["--read-only"])
    assert res_cap.returncode == 0
    assert parse_mcp_payload(by_id_cap[19])["content"].strip() == "alpha"
    assert by_id_cap[20]["error"]["code"] == -32001

    return "read_only=5_tools allow_stage=7_tools frame_4094_ok=true cap_19_ok=true zero_secret_leaks=true"


def main():
    t_start = time.perf_counter()
    with tempfile.TemporaryDirectory(prefix="mnai-test-") as tmp:
        root = pathlib.Path(tmp)
        build_dir = root / "build"
        build_dir.mkdir()
        outside_file = root / "outside.txt"
        outside_file.write_text("OUTSIDE_SENTINEL\n", encoding="utf-8")

        mnai_bin, st_out = check_01_build_selftest_and_reserved(build_dir)
        results = [("01_build_selftest_and_reserved", st_out)]

        cases = [
            ("02_format_1b_and_reference_decoder", check_02_format_1b_and_reference_decoder),
            ("03_slice_clean_and_meter", check_03_slice_clean_and_meter),
            ("04_stage_diff_checkpoint_and_revision", check_04_stage_diff_checkpoint_and_revision),
            ("05_streaming_16mib_and_stale_cursor", check_05_streaming_16mib_and_stale_cursor),
            ("06_security_boundaries", lambda b, w: check_06_security_boundaries(b, w, outside_file)),
            ("07_mcp_serve_jsonrpc", check_07_mcp_serve_jsonrpc),
        ]
        for name, fn in cases:
            ws = root / f"ws_{name}"
            ws.mkdir()
            detail = fn(mnai_bin, ws)
            results.append((name, detail))

    elapsed = time.perf_counter() - t_start
    for name, detail in results:
        print(f"[PASS] {name}: {detail}")
    print(f"MNAI_TEST_SUITE_OK {len(results)}/{len(results)} passed in {elapsed:.2f}s")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
