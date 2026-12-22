#!/usr/bin/env python3
# SPDX-License-Identifier: Apache-2.0
"""Standalone zero-dependency test suite for mnai v0.7.0 (ISO C17 CLI + Format 1B + stdio MCP)."""

import hashlib
import json
import os
import pathlib
import re
import shutil
import stat
import struct
import subprocess
import sys
import tempfile
import threading
import time


if not __debug__:
    raise SystemExit("ERROR: run test_mnai.py without Python -O so assertions execute")

if os.name == "nt":
    # Ensure test fixtures write canonical LF ("\n") rather than Windows CRLF so
    # byte-exact slice, diff, revision-hash, and query assertions match mnai's binary I/O.
    _orig_write_text = pathlib.Path.write_text

    def _write_text_lf(self, data, encoding=None, errors=None, newline=None):
        return _orig_write_text(
            self, data, encoding=encoding, errors=errors,
            newline="\n" if newline is None else newline,
        )

    pathlib.Path.write_text = _write_text_lf


REPO_ROOT = pathlib.Path(__file__).resolve().parent.parent
STRICT_CFLAGS = "-std=c17 -Wall -Wextra -Werror -pedantic -O2"


def run_cmd(args, cwd, stdin_data=None, timeout=60, env=None):
    return subprocess.run(
        args,
        cwd=str(cwd),
        input=stdin_data,
        capture_output=True,
        timeout=timeout,
        env=env,
    )


def send_mcp(mnai_bin, workspace_dir, requests, extra_args=None, timeout=60, launch_cwd=None):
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
    expected = sum(
        1 for r in requests
        if not ("id" not in r and str(r.get("method", "")).startswith("notifications/"))
    )
    assert len(raw_responses) == expected, (
        f"expected {expected} responses, got {len(raw_responses)}"
    )
    return res, by_id, raw_responses


def send_mcp_full(mnai_bin, workspace_dir, requests, extra_args=None, timeout=60, launch_cwd=None):
    ea = list(extra_args or [])
    if "--full-mcp" not in ea and "--compact-mcp" not in ea:
        ea.append("--full-mcp")
    return send_mcp(mnai_bin, workspace_dir, requests, extra_args=ea, timeout=timeout, launch_cwd=launch_cwd)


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

    ext_bin = os.environ.get("MNAI_BIN")
    if ext_bin:
        mnai_bin = pathlib.Path(ext_bin).resolve()
    else:
        cflags = os.environ.get("MNAI_TEST_CFLAGS", STRICT_CFLAGS)
        if os.name == "nt":
            cc = os.environ.get("CC", "gcc")
            make_res = run_cmd([cc] + cflags.split() + ["mnai.c", "-o", "mnai.exe"], cwd=build_dir)
            assert make_res.returncode == 0, f"build failed: {make_res.stderr.decode()}"
            mnai_bin = build_dir / "mnai.exe"
        else:
            make_res = run_cmd(["make", f"CFLAGS={cflags}"], cwd=build_dir)
            assert make_res.returncode == 0, f"make failed: {make_res.stderr.decode()}"
            mnai_bin = build_dir / "mnai"
    assert mnai_bin.is_file(), f"mnai binary not found: {mnai_bin}"

    st = run_cmd([str(mnai_bin), "selftest"], cwd=build_dir)
    out = st.stdout.decode("utf-8").strip()
    assert st.returncode == 0, f"selftest failed: {out} {st.stderr.decode()}"
    assert "SELFTEST_OK" in out, out
    assert "gate_states=64/64" in out, out
    assert ("ops=skipped" in out) if os.name == "nt" else ("ops=6/6" in out), out
    assert "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad" in out, out

    ver = run_cmd([str(mnai_bin), "--version"], cwd=build_dir)
    assert ver.returncode == 0 and ver.stdout.decode().strip() == "mnai 0.8.0", ver.stdout

    # v0.8.0: compact 1/2-tool surface is the default; --full-mcp opts into 10/12 tools (incl. workspace_calc)
    mt_def = run_cmd([str(mnai_bin), "mcp-tools"], cwd=build_dir)
    assert mt_def.returncode == 0, mt_def.stderr.decode()
    assert json.loads(mt_def.stdout.decode("utf-8"))["tools"] == ["workspace_batch", "workspace_stage_edit"]

    mt_def_ro = run_cmd([str(mnai_bin), "mcp-tools", "--read-only"], cwd=build_dir)
    assert mt_def_ro.returncode == 0, mt_def_ro.stderr.decode()
    assert json.loads(mt_def_ro.stdout.decode("utf-8"))["tools"] == ["workspace_batch"]

    mt_all = run_cmd([str(mnai_bin), "mcp-tools", "--full-mcp"], cwd=build_dir)
    assert mt_all.returncode == 0, mt_all.stderr.decode()
    mt_all_tools = json.loads(mt_all.stdout.decode("utf-8"))["tools"]
    assert len(mt_all_tools) == 12 and "workspace_batch" in mt_all_tools and "workspace_calc" in mt_all_tools, mt_all_tools

    mt_ro = run_cmd([str(mnai_bin), "mcp-tools", "--full-mcp", "--read-only"], cwd=build_dir)
    assert mt_ro.returncode == 0, mt_ro.stderr.decode()
    mt_ro_tools = json.loads(mt_ro.stdout.decode("utf-8"))["tools"]
    assert len(mt_ro_tools) == 10 and "workspace_batch" in mt_ro_tools and "workspace_calc" in mt_ro_tools, mt_ro_tools
    assert "workspace_stage_edit" not in mt_ro_tools and "workspace_checkpoint" not in mt_ro_tools

    mt_cmp = run_cmd([str(mnai_bin), "mcp-tools", "--compact-mcp"], cwd=build_dir)
    assert mt_cmp.returncode == 0, mt_cmp.stderr.decode()
    assert json.loads(mt_cmp.stdout.decode("utf-8"))["tools"] == ["workspace_batch", "workspace_stage_edit"]

    mt_cmpro = run_cmd([str(mnai_bin), "mcp-tools", "--compact-mcp", "--read-only"], cwd=build_dir)
    assert mt_cmpro.returncode == 0, mt_cmpro.stderr.decode()
    assert json.loads(mt_cmpro.stdout.decode("utf-8"))["tools"] == ["workspace_batch"]

    mt_conflict = run_cmd([str(mnai_bin), "mcp-tools", "--compact-mcp", "--full-mcp"], cwd=build_dir)
    assert mt_conflict.returncode == 2

    bad_mc = run_cmd([str(mnai_bin), "mcp-serve", "--max-calls", "0"], cwd=build_dir)
    assert bad_mc.returncode == 2, f"--max-calls 0 must exit 2, got {bad_mc.returncode}"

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

    f_def = run_cmd([str(mnai_bin), "fold", "sample.txt"], cwd=ws)
    assert f_def.returncode == 0 and f_def.stdout.decode().strip() == expected_sha
    assert (ws / "store.bin").is_file(), "default fold output must be store.bin"
    d_def = run_cmd([sys.executable, str(ref_dec), "--verify", str(ws / "store.bin")], cwd=ws)
    assert d_def.returncode == 0 and d_def.stdout.decode().strip() == expected_sha

    empty_src = ws / "empty.txt"
    empty_src.write_bytes(b"")
    empty_sha = hashlib.sha256(b"").hexdigest()
    f0 = run_cmd([str(mnai_bin), "fold", "empty.txt", "empty.bin"], cwd=ws)
    assert f0.returncode == 0 and f0.stdout.decode().strip() == empty_sha
    u0 = run_cmd([str(mnai_bin), "unfold", "empty.bin", "empty_out.txt"], cwd=ws)
    assert u0.returncode == 0 and (ws / "empty_out.txt").read_bytes() == b""
    d0 = run_cmd([sys.executable, str(ref_dec), "--verify", str(ws / "empty.bin")], cwd=ws)
    assert d0.returncode == 0 and d0.stdout.decode().strip() == empty_sha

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

    sec_pay = ("tok=" + "gh" + "p_unfoldblock12345\n").encode("utf-8")
    sec_bin = ws / "sec_pay.bin"
    sec_bin.write_bytes(b"MN\x01\x00" + struct.pack(">I", len(sec_pay)) + hashlib.sha256(sec_pay).digest() + sec_pay)
    u_sec = run_cmd([str(mnai_bin), "unfold", "sec_pay.bin"], cwd=ws)
    assert u_sec.returncode == 2 and b"unfoldblock" not in u_sec.stdout, "unfold must block secret payload"

    return f"sha256={expected_sha[:16]}... parity=exact empty_rt=ok negative_cases=5/5"


def check_03_slice_clean_and_meter(mnai_bin, ws):
    lines = [f"line-{i:02d}\n" for i in range(1, 11)]
    (ws / "slice.txt").write_text("".join(lines), encoding="utf-8")

    for cmd_name in ("code-slice", "transcript-slice"):
        r = run_cmd([str(mnai_bin), cmd_name, "slice.txt", "3", "6"], cwd=ws)
        assert r.returncode == 0
        assert r.stdout.decode("utf-8") == "".join(lines[2:6])

    oob = run_cmd([str(mnai_bin), "code-slice", "slice.txt", "8", "12"], cwd=ws)
    assert oob.returncode != 0 and oob.stdout == b"", "incomplete range must not emit partial output"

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


def check_04_stage_multihunk_diff_and_checkpoint(mnai_bin, ws):
    target = ws / "app.txt"
    target.write_text("line1\nline2\nline3\nline4\n", encoding="utf-8")
    app_orig_sha = hashlib.sha256(target.read_bytes()).hexdigest()

    dry = run_cmd([str(mnai_bin), "stage", "--dry-run", "--expected-base-sha256", app_orig_sha, "app.txt", "line1\nline2_mod\nline3\nline4\n"], cwd=ws)
    assert dry.returncode == 0, dry.stderr.decode()
    dry_obj = json.loads(dry.stdout.decode("utf-8"))
    assert dry_obj.get("expected_base_checked") is True and dry_obj.get("base_sha256") == app_orig_sha
    assert not (ws / ".mnai-stage").exists(), "dry-run must not write .mnai-stage"

    # Create-only optimistic guard: absent succeeds for non-existent file, fails closed for existing file
    dry_new = run_cmd([str(mnai_bin), "stage", "--dry-run", "--expected-base-sha256", "absent", "new_only.txt", "hello\n"], cwd=ws)
    assert dry_new.returncode == 0, dry_new.stderr.decode()
    dry_new_obj = json.loads(dry_new.stdout.decode("utf-8"))
    assert dry_new_obj.get("base_present") is False and dry_new_obj.get("expected_base_checked") is True
    bad_abs = run_cmd([str(mnai_bin), "stage", "--dry-run", "--expected-base-sha256", "absent", "app.txt", "x\n"], cwd=ws)
    assert bad_abs.returncode == 2 and "ERR_STALE_REVISION" in bad_abs.stderr.decode("utf-8")

    # Malformed expected_base_sha256 rejected with ERR_ARGS; denied path returns DENY (zero oracle)
    for bad_hex in ("BAD", app_orig_sha.upper(), ""):
        bad_arg = run_cmd([str(mnai_bin), "stage", "--dry-run", "--expected-base-sha256", bad_hex, "app.txt", "x\n"], cwd=ws)
        assert bad_arg.returncode == 2 and "ERR_ARGS" in bad_arg.stderr.decode("utf-8"), bad_arg.stderr
    (ws / ".env").write_text("SECRET=1\n", encoding="utf-8")
    env_probe = run_cmd([str(mnai_bin), "stage", "--dry-run", "--expected-base-sha256", app_orig_sha, ".env", "x\n"], cwd=ws)
    assert env_probe.returncode == 2 and env_probe.stderr.decode("utf-8").strip() == "DENY", env_probe.stderr
    (ws / ".env").unlink()

    # Inline-secret live file must return DENY before expected_base_sha256 check (blocks base-hash oracle)
    inline_tok = "tok=" + "gh" + "p_0123456789abcdef0123456789abcdef\n"
    (ws / "inline_probe.txt").write_text(inline_tok, encoding="utf-8")
    inline_sha = hashlib.sha256((ws / "inline_probe.txt").read_bytes()).hexdigest()
    for probe_sha in ("0" * 64, inline_sha):
        in_probe = run_cmd([str(mnai_bin), "stage", "--dry-run", "--expected-base-sha256", probe_sha, "inline_probe.txt", "clean\n"], cwd=ws)
        assert in_probe.returncode == 2 and in_probe.stderr.decode("utf-8").strip() == "DENY", in_probe.stderr
        assert inline_sha not in in_probe.stdout.decode("utf-8", "replace")
    (ws / "inline_probe.txt").unlink()

    st = run_cmd([str(mnai_bin), "stage", "--expected-base-sha256", app_orig_sha, "app.txt", "line1\nline2_mod\nline3\nline4\n"], cwd=ws)
    assert st.returncode == 0, st.stderr.decode()
    assert json.loads(st.stdout.decode("utf-8")).get("expected_base_checked") is True
    assert target.read_text(encoding="utf-8") == "line1\nline2\nline3\nline4\n"

    df = run_cmd([str(mnai_bin), "diff", "app.txt"], cwd=ws)
    assert df.returncode == 0, df.stderr.decode()
    df_obj = json.loads(df.stdout.decode("utf-8"))
    assert df_obj.get("eol_changed") is False and df_obj.get("hunk_count") == 1 and df_obj.get("verified_replay") is True
    assert "-line2" in df_obj.get("diff", "") and "+line2_mod" in df_obj.get("diff", "")

    # Multi-hunk edit (>6 unchanged lines between hunks) on ~410 KiB source
    base_lines = [f"int fn_{i:04d}(void) {{ return {i}; }}\n" for i in range(12000)]
    new_lines = list(base_lines)
    new_lines[5] = "int fn_0005(void) { return 5555; }\n"
    new_lines[5000] = "int fn_5000(void) { return 50005000; }\n"
    new_lines[11990] = "int fn_11990(void) { return 9911990; }\n"
    (ws / "big.c").write_text("".join(base_lines), encoding="utf-8")
    (ws / "big_new.c").write_text("".join(new_lines), encoding="utf-8")

    st_big = run_cmd([str(mnai_bin), "stage", "big.c", "--from-file", "big_new.c"], cwd=ws)
    assert st_big.returncode == 0, st_big.stderr.decode()
    df_big = json.loads(run_cmd([str(mnai_bin), "diff", "big.c", "--max-bytes", "4096"], cwd=ws).stdout.decode("utf-8"))
    assert df_big["status"] == "ALLOW" and df_big["hunk_count"] == 3 and df_big["verified_replay"] is True
    assert df_big["diff"].count("@@ -") == 3

    df_bad64 = run_cmd([str(mnai_bin), "diff", "big.c", "--max-bytes", "64"], cwd=ws)
    assert df_bad64.returncode == 2 and "ERR_ARGS: max_bytes must be >= 256" in df_bad64.stderr.decode("utf-8"), df_bad64.stderr
    assert df_bad64.stdout == b"", df_bad64.stdout
    df_ab_res = run_cmd([str(mnai_bin), "diff", "big.c", "--max-bytes", "256"], cwd=ws)
    assert df_ab_res.returncode == 0, df_ab_res.stderr.decode()
    df_ab_raw = df_ab_res.stdout.rstrip(b"\r\n")
    assert len(df_ab_raw) <= 256, f"abstain envelope {len(df_ab_raw)}B exceeded 256B: {df_ab_raw!r}"
    df_ab = json.loads(df_ab_raw.decode("utf-8"))
    assert df_ab["status"] == "abstain" and df_ab["doNotRetryShell"] is True

    df_cmp = json.loads(run_cmd([str(mnai_bin), "diff", "big.c", "--compact", "--max-bytes", "4096"], cwd=ws).stdout.decode("utf-8"))
    assert df_cmp["status"] == "verified" and df_cmp["hunk_count"] == 3 and len(df_cmp["edits"]) == 3

    (ws / "over1m_a.txt").write_bytes(b"a\n" * 600000)
    (ws / "over1m_b.txt").write_bytes(b"b\n" * 600000)
    ov = json.loads(run_cmd([str(mnai_bin), "diff", "--compare", "over1m_a.txt", "over1m_b.txt"], cwd=ws).stdout.decode("utf-8"))
    assert ov["status"] == "abstain" and ov["doNotRetryShell"] is True

    cp = run_cmd([str(mnai_bin), "checkpoint", "--workspace"], cwd=ws)
    assert cp.returncode == 0, cp.stderr.decode()
    cp_obj = json.loads(cp.stdout.decode("utf-8"))
    assert len(cp_obj.get("workspace_sha256", "")) == 64

    target.write_text("line1\nline2_changed_externally\nline3\nline4\n", encoding="utf-8")
    assert run_cmd([str(mnai_bin), "diff", "app.txt"], cwd=ws).returncode != 0
    assert run_cmd([str(mnai_bin), "stage", "app.txt", "line1\nline2_mod\nline3\nline4\n"], cwd=ws).returncode != 0
    # Pre-stage drift with NEW proposal bytes is caught immediately when --expected-base-sha256 is supplied,
    # and the prior staged proposal bytes remain untouched.
    app_stg_leaf = ws / ".mnai-stage" / "s_app.txt.stg"
    prior_app_stg = app_stg_leaf.read_bytes()
    pre_drift = run_cmd([str(mnai_bin), "stage", "--expected-base-sha256", app_orig_sha, "app.txt", "line1\nbrand_new_proposal\nline3\nline4\n"], cwd=ws)
    assert pre_drift.returncode == 2 and "ERR_STALE_REVISION" in pre_drift.stderr.decode("utf-8"), pre_drift.stderr
    assert app_stg_leaf.read_bytes() == prior_app_stg, "rejected stale stage must preserve prior proposal bytes"

    # Post-publish atomic rollback verification: injected checkpoint failure (workspace symlink)
    # occurs AFTER publishing the new stage leaf inside the transaction lock and must restore prior stage or unlink new leaf.
    rb_file = ws / "rb.txt"
    rb_file.write_bytes(b"v0\n")
    assert run_cmd([str(mnai_bin), "stage", "rb.txt", "v1\n"], cwd=ws).returncode == 0
    rb_leaf = ws / ".mnai-stage" / "s_rb.txt.stg"
    assert rb_leaf.read_bytes() == b"v1\n"
    rb_new = ws / "rb_new.txt"
    rb_new.write_bytes(b"n0\n")
    sym_p = ws / "rollback_trigger_sym"
    try:
        os.symlink("rb.txt", sym_p)
        sym_created = True
    except OSError:
        sym_created = False
    if sym_created:
        try:
            rb_fail_existing = run_cmd([str(mnai_bin), "stage", "--checkpoint", "rb.txt", "v2_should_rollback\n"], cwd=ws)
            assert rb_fail_existing.returncode != 0, "stage --checkpoint must fail when workspace contains symlink"
            assert rb_leaf.read_bytes() == b"v1\n", f"failed checkpoint transaction must restore prior proposal, got {rb_leaf.read_bytes()!r}"
            rb_fail_new = run_cmd([str(mnai_bin), "stage", "--checkpoint", "rb_new.txt", "n1_should_unlink\n"], cwd=ws)
            assert rb_fail_new.returncode != 0
            assert not (ws / ".mnai-stage" / "s_rb_new.txt.stg").exists(), "failed first-time stage --checkpoint must unlink newly published leaf"
        finally:
            sym_p.unlink(missing_ok=True)

    return f"workspace_sha256={cp_obj['workspace_sha256'][:16]}... multihunk=3_verified stale_revision=rejected expected_base=verified rollback=verified"


def check_05_streaming_16mib_and_search_modes(mnai_bin, ws):
    filler_line = ("x" * 63 + "\n").encode("utf-8")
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
    assert 15 * 1024 * 1024 <= size_bytes < 16 * 1024 * 1024

    over_path = ws / "over_16mb.txt"
    with over_path.open("wb") as fh:
        chunk = filler_line * 1024
        for _ in range(260):
            fh.write(chunk)

    t0 = time.perf_counter()
    sr = run_cmd([str(mnai_bin), "search", needle, "big_15mb.txt"], cwd=ws)
    elapsed_ms = (time.perf_counter() - t0) * 1000.0
    assert sr.returncode == 0, sr.stderr.decode()
    sr_obj = json.loads(sr.stdout.decode("utf-8"))
    assert sr_obj["count"] == 3 and "skipped_files" not in sr_obj and sr_obj["complete"] is True

    dsr = run_cmd([str(mnai_bin), "search", needle], cwd=ws)
    assert dsr.returncode == 0
    dsr_obj = json.loads(dsr.stdout.decode("utf-8"))
    assert dsr_obj["count"] == 3 and dsr_obj["skipped_files"] >= 1 and dsr_obj.get("hint")

    rd = run_cmd([str(mnai_bin), "read", "big_15mb.txt", "--start-line", str(total_lines - 1), "--end-line", str(total_lines)], cwd=ws)
    assert rd.returncode == 0
    assert f"tail {needle} row-250000" in json.loads(rd.stdout.decode("utf-8")).get("content", "")

    many = ws / "many_hits.txt"
    many.write_text("".join(f"HIT_TOKEN_{i:03d}\n" for i in range(1, 91)), encoding="utf-8")
    p1 = run_cmd([str(mnai_bin), "search", "HIT_TOKEN_", "many_hits.txt", "--compact", "--include-total-count", "--max-bytes", "65536", "--verbose"], cwd=ws)
    p1_obj = json.loads(p1.stdout.decode("utf-8"))
    assert p1_obj["count"] == 64 and p1_obj["total_matches"] == 90 and p1_obj["matched_files"] == 1
    assert p1_obj["scan_complete"] is True and p1_obj["complete"] is False and p1_obj["has_more"] is True
    assert p1_obj["file_counts"] == [{"path": "many_hits.txt", "matches": 90}]
    assert p1_obj.get("next_cursor") and "total_matches" in p1_obj.get("hint", "")

    p2 = run_cmd([str(mnai_bin), "search", "HIT_TOKEN_", "many_hits.txt", "--compact", "--max-bytes", "65536", "--cursor", p1_obj["next_cursor"]], cwd=ws)
    p2_obj = json.loads(p2.stdout.decode("utf-8"))
    assert p2_obj["count"] == 26 and p2_obj["has_more"] is False and p2_obj["complete"] is True

    # count-only, multi-pattern, and context-lines
    co = json.loads(run_cmd([str(mnai_bin), "search", "--pattern", "HIT_TOKEN_001", "--pattern", "HIT_TOKEN_090", "many_hits.txt", "--count-only"], cwd=ws).stdout.decode("utf-8"))
    assert co["count_only"] is True and co["total_matches"] == 2 and co["pattern_counts"] == {"HIT_TOKEN_001": 1, "HIT_TOKEN_090": 1}
    ctx = json.loads(run_cmd([str(mnai_bin), "search", "HIT_TOKEN_005", "many_hits.txt", "--compact", "--context", "2"], cwd=ws).stdout.decode("utf-8"))
    h0 = ctx["files"][0]["hits"][0]
    assert h0["before"] == ["HIT_TOKEN_003", "HIT_TOKEN_004"] and h0["after"] == ["HIT_TOKEN_006", "HIT_TOKEN_007"]

    with many.open("a", encoding="utf-8") as fh:
        fh.write("HIT_TOKEN_091\n")
    stale = run_cmd([str(mnai_bin), "search", "HIT_TOKEN_", "many_hits.txt", "--compact", "--cursor", p1_obj["next_cursor"]], cwd=ws)
    assert stale.returncode != 0

    # CRLF zero-copy search must not match stripped CR, and byte-capped pagination works with non-multiple-of-64 skip
    (ws / "crlf_search.txt").write_bytes(b"alpha\r\nbeta\r\n")
    cr_sr = json.loads(run_cmd([str(mnai_bin), "search", "alpha\r", "crlf_search.txt"], cwd=ws).stdout.decode("utf-8"))
    assert cr_sr["count"] == 0, f"CRLF search matched CR: {cr_sr}"

    big_hits = ws / "bytecap_hits.txt"
    big_hits.write_text("".join(f"BCAP_{i:03d} " + ("z" * 170) + "\n" for i in range(40)), encoding="utf-8")
    bp1 = json.loads(run_cmd([str(mnai_bin), "search", "BCAP_", "bytecap_hits.txt", "--compact", "--context", "5"], cwd=ws).stdout.decode("utf-8"))
    assert bp1["has_more"] is True and bp1["count"] < 40 and bp1.get("next_cursor"), bp1
    bp2 = json.loads(run_cmd([str(mnai_bin), "search", "BCAP_", "bytecap_hits.txt", "--compact", "--context", "5", "--cursor", bp1["next_cursor"]], cwd=ws).stdout.decode("utf-8"))
    assert bp2["count"] > 0 and (bp1["count"] + bp2["count"]) <= 40, bp2

    return f"size={size_bytes}B search_ms={elapsed_ms:.1f}ms pagination=64+26+bytecap patterns/count_only/context=ok"


def check_06_security_boundaries(mnai_bin, ws, outside_file):
    pem_text, pem_secret_marker = make_synthetic_pem()
    gh_tok = "gh" + "p_testtoken1234567890"
    (ws / "inline_secret.txt").write_text("ok line\n" + pem_text + "tok=" + gh_tok + "\n", encoding="utf-8")
    (ws / "clean.txt").write_text("hello world\n", encoding="utf-8")

    # Canonical secret-filename denylist (20 patterns) + allow non-secret valid_dsa.txt
    dotenv_secret = "MNAI_TEST_SECRET_FILE_SENTINEL_98765"
    secret_paths = [
        ".env", ".env.local", "prod.env", "test_key.pem", "tls.KEY", "cert.p12", "bundle.pfx",
        ".npmrc", ".netrc", ".git-credentials", ".pypirc", ".docker/config.json", ".kube/config",
        ".SSH/config", ".AWS/credentials", ".GNUPG/secring", "keys/id_rsa", "keys/id_ed25519",
        "keys/id_ecdsa", "keys/id_dsa",
    ]
    for sp in secret_paths:
        fp = ws / sp
        fp.parent.mkdir(parents=True, exist_ok=True)
        fp.write_text(f"SECRET={dotenv_secret}\n", encoding="utf-8")
        assert run_cmd([str(mnai_bin), "read", sp], cwd=ws).returncode != 0, f"read allowed {sp}"
        assert run_cmd([str(mnai_bin), "query", sp], cwd=ws).returncode != 0, f"query allowed {sp}"
        g = run_cmd([str(mnai_bin), "guard", "--json", sp], cwd=ws)
        assert g.returncode == 2 and json.loads(g.stdout.decode("utf-8"))["reason"] == "denied_path", sp

    (ws / "valid_dsa.txt").write_text("benign ASIA text\n", encoding="utf-8")
    vdsa = json.loads(run_cmd([str(mnai_bin), "read", "valid_dsa.txt"], cwd=ws).stdout.decode("utf-8"))
    assert vdsa["redacted"] is False and "ASIA" in vdsa["content"], vdsa

    # Trailing dot/space, Windows DOS devices, secret workspace root, embedded NUL, and multi-PEM/chunk boundary
    for bad_seg in (".env.", "clean.txt ", "NUL", "con.txt", "COM1", "lpt9.log"):
        assert run_cmd([str(mnai_bin), "read", bad_seg], cwd=ws).returncode != 0, f"read allowed {bad_seg}"
    ws_aws = run_cmd([str(mnai_bin), "mcp-serve", "--workspace", str(ws / ".AWS"), "--read-only"], cwd=ws)
    assert ws_aws.returncode == 2, f"mcp-serve allowed .AWS workspace: {ws_aws.returncode}"

    (ws / "has_nul.txt").write_bytes(b"abc\x00def\n")
    assert run_cmd([str(mnai_bin), "read", "has_nul.txt"], cwd=ws).returncode != 0, "full read allowed NUL"

    same_line_pem = "-----BE" + "GIN PRIV" + "ATE KEY-----\nbody1\n-----END PRIV" + "ATE KEY----- -----BE" + "GIN PRIV" + "ATE KEY-----\nSECOND_PEM_BODY_SECRET\n-----END PRIV" + "ATE KEY-----\n"
    (ws / "double_pem.txt").write_text(same_line_pem, encoding="utf-8")
    dp = json.loads(run_cmd([str(mnai_bin), "read", "double_pem.txt"], cwd=ws).stdout.decode("utf-8"))
    assert "SECOND_PEM_BODY_SECRET" not in dp["content"], dp

    asia_tok = "AS" + "IA0123456789ABCDEF"
    gho_tok = "gh" + "o_testtoken9999"
    (ws / "more_tokens.txt").write_text(f"region=ASIA\naws={asia_tok}\ngit={gho_tok}\n", encoding="utf-8")
    mt = json.loads(run_cmd([str(mnai_bin), "read", "more_tokens.txt"], cwd=ws).stdout.decode("utf-8"))
    assert "region=ASIA" in mt["content"] and asia_tok not in mt["content"] and gho_tok not in mt["content"], mt

    # Streaming guard detects secret straddling 64 KiB boundary in single-line 70 KiB file
    (ws / "straddle.txt").write_text(("x" * 65532) + ("gh" + "p_boundarysecret") + ("y" * 4096), encoding="utf-8")
    g_strad = run_cmd([str(mnai_bin), "guard", "--json", "straddle.txt"], cwd=ws)
    assert g_strad.returncode == 2 and "github_token" in g_strad.stdout.decode("utf-8"), g_strad.stdout.decode()

    escape_link = ws / "escape_link.txt"
    try:
        os.symlink(str(outside_file), str(escape_link))
    except OSError:
        pass

    # Inline PEM + token in regular file must redact + emit secret_kinds/redacted_lines
    rd_in = run_cmd([str(mnai_bin), "read", "inline_secret.txt"], cwd=ws)
    assert rd_in.returncode == 0, rd_in.stderr.decode()
    rd_obj = json.loads(rd_in.stdout.decode("utf-8"))
    assert rd_obj["redacted"] is True and "[REDACTED]" in rd_obj["content"] and rd_obj["sha256"] == "[REDACTED]"
    assert pem_secret_marker not in rd_in.stdout.decode("utf-8") and gh_tok not in rd_in.stdout.decode("utf-8")
    assert rd_obj["secret_kinds"] == ["github_token", "pem_private_key"], rd_obj
    assert rd_obj["redacted_lines"] == [2, 3, 4, 5, 6], rd_obj

    g_in = run_cmd([str(mnai_bin), "guard", "--json", "inline_secret.txt"], cwd=ws)
    assert g_in.returncode == 2
    g_obj = json.loads(g_in.stdout.decode("utf-8"))
    assert g_obj["status"] == "BLOCKED" and g_obj["reason"] == "secret_detected"
    assert g_obj["secret_kinds"] == ["github_token", "pem_private_key"]

    g_clean = run_cmd([str(mnai_bin), "guard", "--json", "clean.txt"], cwd=ws)
    assert g_clean.returncode == 0 and json.loads(g_clean.stdout.decode("utf-8"))["clean"] is True

    sec_name = gh_tok + ".txt"
    g_secpath = run_cmd([str(mnai_bin), "guard", "--json", sec_name], cwd=ws)
    assert g_secpath.returncode == 2 and sec_name not in g_secpath.stdout.decode("utf-8")
    assert json.loads(g_secpath.stdout.decode("utf-8"))["path"] == "[REDACTED]"

    cs_in = run_cmd([str(mnai_bin), "code-slice", "inline_secret.txt", "1", "2"], cwd=ws)
    assert cs_in.returncode == 2 and pem_secret_marker not in cs_in.stdout.decode("utf-8")

    sr_env = run_cmd([str(mnai_bin), "search", dotenv_secret], cwd=ws)
    assert sr_env.returncode == 0 and json.loads(sr_env.stdout.decode("utf-8"))["count"] == 0
    assert dotenv_secret not in sr_env.stdout.decode("utf-8")

    ls_env = run_cmd([str(mnai_bin), "list"], cwd=ws)
    ls_paths = [e["path"] for e in json.loads(ls_env.stdout.decode("utf-8"))["entries"]]
    assert ".env" not in ls_paths and "keys/id_ecdsa" not in ls_paths and ".kube/config" not in ls_paths
    assert "clean.txt" in ls_paths and "valid_dsa.txt" in ls_paths, ls_paths

    for bad_path in ("../outside.txt", "../../etc/passwd", "/etc/passwd", "escape_link.txt"):
        r = run_cmd([str(mnai_bin), "read", bad_path], cwd=ws)
        assert r.returncode != 0 and "OUTSIDE_SENTINEL" not in r.stdout.decode("utf-8")

    return "secret_filenames=20_denied dos_trailing_ws_root=blocked streaming_guard=ok symlink_blocked=true"


def check_07_structured_query_engine(mnai_bin, ws):
    gh_tok = "gh" + "p_querysecret99999"
    (ws / "codes.csv").write_text(
        f"Code,Status,Note\n200,OK,normal\n421,Misdirected,tok={gh_tok}\n422,Unassigned,empty\n",
        encoding="utf-8",
    )
    (ws / "semi.dsv").write_text("03BB;GREEK SMALL LETTER LAMDA;Ll\n0041;LATIN CAPITAL LETTER A;Lu\n", encoding="utf-8")
    (ws / "items.json").write_text(
        json.dumps({"version": "1.0", "records": [{"id": "a", "meta": {"tag": "core"}}, {"id": "b", "meta": {"tag": "opt"}}]}),
        encoding="utf-8",
    )
    (ws / "events.jsonl").write_text('{"k":"x","v":1}\n{"k":"y","v":2}\n{"k":"x","v":3}\n', encoding="utf-8")

    q_csv = json.loads(run_cmd([str(mnai_bin), "query", "codes.csv", "--filter", "Code:in:200,421", "--select", "Code,Note", "--include-meta"], cwd=ws).stdout.decode("utf-8"))
    assert q_csv["status"] == "ok" and q_csv["matched_rows"] == 2 and q_csv["redacted"] is True and q_csv["sha256"] == "[REDACTED]"
    assert gh_tok not in json.dumps(q_csv) and q_csv["rows"][1]["Note"] == "[REDACTED]"

    q_dsv = json.loads(run_cmd([str(mnai_bin), "query", "semi.dsv", "--delimiter", ";", "--no-header", "--filter", "col1:contains:lamda", "--select", "col0,col2"], cwd=ws).stdout.decode("utf-8"))
    assert q_dsv["status"] == "ok" and q_dsv["rows"] == [{"col0": "03BB", "col2": "Ll"}], q_dsv

    q_json = json.loads(run_cmd([str(mnai_bin), "query", "items.json", "--filter", "meta.tag:eq:core", "--group-by", "meta.tag"], cwd=ws).stdout.decode("utf-8"))
    assert q_json["resolved_array_path"] == "records" and q_json["root_metadata"] == {"version": "1.0"}
    assert q_json["matched_rows"] == 1 and q_json["histograms"] == {"meta.tag": {"core": 1}}

    q_jsonl = json.loads(run_cmd([str(mnai_bin), "query", "events.jsonl", "--group-by", "k", "--count-only"], cwd=ws).stdout.decode("utf-8"))
    assert q_jsonl["total_rows"] == 3 and q_jsonl["histograms"] == {"k": {"x": 2, "y": 1}} and "rows" not in q_jsonl

    q_sch = json.loads(run_cmd([str(mnai_bin), "query", "codes.csv", "--schema-only"], cwd=ws).stdout.decode("utf-8"))
    assert q_sch["schema_only"] is True and q_sch["columns"] == ["Code", "Status", "Note"] and "rows" not in q_sch

    # Pre-filter secret oracle must be closed (cannot probe redacted secret values with count-only)
    q_oracle = json.loads(run_cmd([str(mnai_bin), "query", "codes.csv", "--filter", "Note:contains:querysecret", "--count-only"], cwd=ws).stdout.decode("utf-8"))
    assert q_oracle["matched_rows"] == 0, f"secret filter oracle leaked: {q_oracle}"
    q_red_flt = json.loads(run_cmd([str(mnai_bin), "query", "codes.csv", "--filter", "Note:eq:[REDACTED]", "--count-only"], cwd=ws).stdout.decode("utf-8"))
    assert q_red_flt["matched_rows"] == 1, q_red_flt

    # Secret headers/keys & multi-row PEM must be redacted across CSV & JSONL
    (ws / "sec_hdr.csv").write_text(f"id,{gh_tok}\n1,ok\n", encoding="utf-8")
    q_sh = json.loads(run_cmd([str(mnai_bin), "query", "sec_hdr.csv", "--include-meta"], cwd=ws).stdout.decode("utf-8"))
    assert gh_tok not in json.dumps(q_sh) and q_sh["columns"] == ["id", "[REDACTED]"], q_sh

    (ws / "sec_key.json").write_text(json.dumps({gh_tok: "meta_val", "rows": [{gh_tok: "v1"}]}), encoding="utf-8")
    q_sk = json.loads(run_cmd([str(mnai_bin), "query", "sec_key.json"], cwd=ws).stdout.decode("utf-8"))
    assert gh_tok not in json.dumps(q_sk), q_sk

    pem_rows = (
        '{"ln":"-----BE' + 'GIN PRIV' + 'ATE KEY-----"}\n'
        '{"ln":"MULTI_ROW_PEM_BODY_SECRET_LINE"}\n'
        '{"ln":"-----END PRIV' + 'ATE KEY-----"}\n'
        '{"ln":"after_pem_ok"}\n'
    )
    (ws / "pem.jsonl").write_text(pem_rows, encoding="utf-8")
    q_pem = json.loads(run_cmd([str(mnai_bin), "query", "pem.jsonl"], cwd=ws).stdout.decode("utf-8"))
    assert "MULTI_ROW_PEM_BODY_SECRET_LINE" not in json.dumps(q_pem) and q_pem["rows"][3]["ln"] == "after_pem_ok", q_pem
    q_pem_oracle = json.loads(run_cmd([str(mnai_bin), "query", "pem.jsonl", "--filter", "ln:contains:MULTI_ROW_PEM_BODY", "--count-only"], cwd=ws).stdout.decode("utf-8"))
    assert q_pem_oracle["matched_rows"] == 0, q_pem_oracle

    return "csv/dsv_noheader/json_dotpath/jsonl/oracle_closed/pem_multirow/schema_only OK"


def check_08_diagnostics_and_sanitizer_reducers(mnai_bin, ws):
    dlines = [
        '{"level":"error","code":"E0308","msg":"mismatched types"}',
        '{"level":"warning","code":"W0001","msg":"unused var"}',
    ] * 25
    raw_diag = ("\n".join(dlines) + "\n").encode("utf-8")
    raw_sha = hashlib.sha256(raw_diag).hexdigest()
    (ws / "build.jsonl").write_bytes(raw_diag)

    ds = json.loads(run_cmd([str(mnai_bin), "diagnostics", "build.jsonl"], cwd=ws).stdout.decode("utf-8"))
    assert ds["status"] == "ALLOW" and ds["mode"] == "grouped" and ds["count"] == 50 and ds["unique"] == 2
    assert ds["error_groups"] == 1 and ds["warning_groups"] == 1 and ds["sha256"] == raw_sha
    assert ds["reduced_bytes"] < len(raw_diag)

    ex = run_cmd([str(mnai_bin), "diagnostics", "--stdin", "--expand", "--raw", "--sha256", raw_sha], cwd=ws, stdin_data=ds["after"].encode("utf-8"))
    assert ex.returncode == 0 and ex.stdout == raw_diag

    bad_sha = ("0" if raw_sha[0] != "0" else "1") + raw_sha[1:]
    ex_bad = run_cmd([str(mnai_bin), "diagnostics", "--stdin", "--expand", "--sha256", bad_sha], cwd=ws, stdin_data=ds["after"].encode("utf-8"))
    assert ex_bad.returncode != 0

    # JSON-escaped secret inside diagnostics JSONL must be rejected
    esc_sec_diag = '{"level":"error","msg":"\\u0067hp_escapedsecret123"}\n'.encode("utf-8")
    assert run_cmd([str(mnai_bin), "diagnostics", "--stdin"], cwd=ws, stdin_data=esc_sec_diag).returncode == 2

    # Single-line raw diagnostic JSON containing "format" key must expand cleanly
    one_fmt = b'{"format":"rustc","level":"error","msg":"e"}\n'
    one_sha = hashlib.sha256(one_fmt).hexdigest()
    ex1 = run_cmd([str(mnai_bin), "diagnostics", "--stdin", "--expand", "--raw", "--sha256", one_sha], cwd=ws, stdin_data=one_fmt)
    assert ex1.returncode == 0 and ex1.stdout == one_fmt

    asan = (
        "=================================================================\n"
        "==99==ERROR: AddressSanitizer: heap-use-after-free on address 0x6020\n"
        "READ of size 4 at 0x6020 thread T0\n"
        "    #0 0x401234 in use_item /abs/ci/repo/src/item.c:91:7\n"
        "freed by thread T0 here:\n"
        "    #0 0x401100 in drop_item /abs/ci/repo/src/item.c:40:3\n"
        "Shadow bytes around the buggy address:\n"
        "  0x0c047fff8000: fa fa fd fd\n"
        "SUMMARY: AddressSanitizer: heap-use-after-free /abs/ci/repo/src/item.c:91 in use_item\n"
    )
    (ws / "crash.log").write_text(asan, encoding="utf-8")
    sr = json.loads(run_cmd([str(mnai_bin), "sanitizer", "crash.log"], cwd=ws).stdout.decode("utf-8"))
    assert sr["sanitizer"] == "AddressSanitizer" and sr["error_kind"] == "heap-use-after-free"
    assert sr["primary_frames"] == ["#0 use_item item.c:91:7"]
    assert sr["freed_by_frames"] == ["#0 drop_item item.c:40:3"]
    assert "/abs/ci/" not in json.dumps(sr)

    ubsan = (
        "C:/ci/work/repo/src/math.c:12:5: runtime error: signed integer overflow\n"
        "SUMMARY: UndefinedBehaviorSanitizer: undefined-behavior \\\\srv\\share\\src\\math.c:12:5\n"
    )
    ub = json.loads(run_cmd([str(mnai_bin), "sanitizer", "--stdin"], cwd=ws, stdin_data=ubsan.encode("utf-8")).stdout.decode("utf-8"))
    ub_s = json.dumps(ub)
    assert "ci/work" not in ub_s and "srv" not in ub_s and "math.c:12:5" in ub["error_kind"], ub

    return "diagnostic-lines-v1_lossless=EXACT escaped_secret=blocked sanitizer_paths_stripped=OK"


def check_09_mcp_serve_jsonrpc(mnai_bin, ws):
    pem_text, pem_secret_marker = make_synthetic_pem()
    (ws / "notes.txt").write_text("alpha\nbeta needle\ngamma\n", encoding="utf-8")
    (ws / "inline.txt").write_text("ok\n" + pem_text, encoding="utf-8")
    (ws / "data.csv").write_text("k,v\na,1\nb,2\n", encoding="utf-8")
    (ws / "diag.jsonl").write_text('{"level":"error","m":"x"}\n{"level":"error","m":"x"}\n', encoding="utf-8")
    (ws / "asan.log").write_text(
        "==1==ERROR: AddressSanitizer: stack-buffer-overflow on address 0x10\n"
        "WRITE of size 1 at 0x10 thread T0\n"
        "    #0 0x401000 in f /tmp/x/a.c:5:1\n"
        "SUMMARY: AddressSanitizer: stack-buffer-overflow a.c:5 in f\n",
        encoding="utf-8",
    )
    dotenv_secret = "MCP_DOTENV_SENTINEL_12345"
    (ws / ".env").write_text(f"SECRET={dotenv_secret}\n", encoding="utf-8")
    (ws / "key.pem").write_text(pem_text, encoding="utf-8")

    # 1. Read-only mode: 8 tools, notifications, compact default, reads[], queries[], diagnostics, sanitizer
    ro_reqs = [
        {"jsonrpc": "2.0", "id": 1, "method": "initialize", "params": {"protocolVersion": "2025-11-25"}},
        {"jsonrpc": "2.0", "method": "notifications/initialized"},
        {"jsonrpc": "2.0", "id": 2, "method": "tools/list", "params": {}},
        {"jsonrpc": "2.0", "id": 3, "method": "tools/call", "params": {"name": "workspace_list", "arguments": {}, "_meta": {"progressToken": "p1"}}},
        {"jsonrpc": "2.0", "id": 4, "method": "tools/call", "params": {"name": "workspace_search", "arguments": {"pattern": "needle"}}},
        {"jsonrpc": "2.0", "id": 5, "method": "tools/call", "params": {"name": "workspace_read", "arguments": {"reads": [
            {"id": "n", "path": "notes.txt", "start_line": 2, "end_line": 2},
            {"id": "i", "path": "inline.txt"}
        ]}}},
        {"jsonrpc": "2.0", "id": 6, "method": "tools/call", "params": {"name": "workspace_read", "arguments": {"path": "key.pem"}}},
        {"jsonrpc": "2.0", "id": 7, "method": "tools/call", "params": {"name": "workspace_read", "arguments": {"path": ".env"}}},
        {"jsonrpc": "2.0", "id": 8, "method": "tools/call", "params": {"name": "workspace_read", "arguments": {"path": "../../etc/passwd"}}},
        {"jsonrpc": "2.0", "id": 9, "method": "tools/call", "params": {"name": "workspace_guard_scan", "arguments": {"path": "inline.txt"}}},
        {"jsonrpc": "2.0", "id": 10, "method": "tools/call", "params": {"name": "workspace_query", "arguments": {"queries": [
            {"id": "q1", "path": "data.csv", "filters": [{"field": "k", "op": "eq", "value": "b"}]}
        ]}}},
        {"jsonrpc": "2.0", "id": 11, "method": "tools/call", "params": {"name": "workspace_diagnostics", "arguments": {"path": "diag.jsonl"}}},
        {"jsonrpc": "2.0", "id": 12, "method": "tools/call", "params": {"name": "workspace_sanitizer", "arguments": {"path": "asan.log"}}},
        {"jsonrpc": "2.0", "id": 13, "method": "tools/call", "params": {"name": "workspace_stage_edit", "arguments": {"path": "notes.txt", "content": "x\n", "dry_run": False}}},
        {"jsonrpc": "2.0", "id": 14, "method": "tools/call", "params": {"name": "workspace_checkpoint", "arguments": {}}},
        {"jsonrpc": "2.0", "id": 15, "method": "nonexistent/method", "params": {}},
        {"jsonrpc": "2.0", "id": 16, "method": "tools/call", "params": {"name": "workspace_diagnostics", "arguments": {"path": "diag.jsonl", "action": "bogus"}}},
        {"jsonrpc": "2.0", "id": 17, "method": "tools/call", "params": {"name": "workspace_query", "arguments": {"path": "data.csv", "queries": [{"id": f"q{i}"} for i in range(17)]}}},
    ]
    res, by_id, _ = send_mcp_full(mnai_bin, ws, ro_reqs, extra_args=["--read-only"], launch_cwd=ws.parent)
    assert res.returncode == 0
    raw_out = res.stdout.decode("utf-8")
    assert pem_secret_marker not in raw_out and dotenv_secret not in raw_out

    assert by_id[1]["result"]["serverInfo"]["version"] == "0.8.0"
    assert by_id[1]["result"]["supportedVersions"] == ["2025-11-25"]
    assert len(by_id[1]["result"].get("instructions", "")) <= 400
    ro_names = [t["name"] for t in by_id[2]["result"]["tools"]]
    assert ro_names == [
        "workspace_read", "workspace_search", "workspace_list", "workspace_query",
        "workspace_calc", "workspace_diff", "workspace_guard_scan", "workspace_diagnostics",
        "workspace_sanitizer", "workspace_batch",
    ], ro_names
    assert all(t["annotations"]["readOnlyHint"] is True for t in by_id[2]["result"]["tools"])

    listed_paths = [e["path"] for e in parse_mcp_payload(by_id[3])["entries"]]
    assert ".env" not in listed_paths and "key.pem" not in listed_paths and "notes.txt" in listed_paths

    s_obj = parse_mcp_payload(by_id[4])
    assert s_obj["compact"] is True and s_obj["count"] == 1

    r_obj = parse_mcp_payload(by_id[5])
    assert r_obj["batch"] is True and r_obj["ok_count"] == 2
    assert r_obj["results"][0]["content"].strip() == "beta needle"
    assert r_obj["results"][1]["secret_kinds"] == ["pem_private_key"]

    assert by_id[6]["error"]["code"] == -32001, "key.pem must be denied"
    assert by_id[7]["error"]["code"] == -32001, ".env must be denied"
    assert by_id[8]["error"]["code"] == -32001, "traversal must be denied"
    assert parse_mcp_payload(by_id[9])["secret_kinds"] == ["pem_private_key"]
    assert parse_mcp_payload(by_id[10])["results"][0]["rows"] == [{"k": "b", "v": "2"}]
    assert parse_mcp_payload(by_id[11])["unique"] == 1
    assert parse_mcp_payload(by_id[12])["error_kind"] == "stack-buffer-overflow"
    assert by_id[13]["error"]["code"] == -32001 and by_id[14]["error"]["code"] == -32001
    assert by_id[15]["error"]["code"] == -32601
    assert by_id[16]["error"]["code"] == -32602, by_id[16]
    assert "exceeds maximum of 16" in parse_mcp_payload(by_id[17])["reason"]

    # JSON-escaped secret inside MCP request frame must be blocked (-32001)
    esc_req = '{"jsonrpc":"2.0","id":1,"method":"tools/call","params":{"name":"workspace_search","arguments":{"pattern":"\\u0067hp_secret123"}}}\n'
    esc_res = run_cmd([str(mnai_bin), "mcp-serve", "--workspace", str(ws), "--read-only"], cwd=ws.parent, stdin_data=esc_req.encode("utf-8"))
    assert json.loads(esc_res.stdout.decode("utf-8").strip())["error"]["code"] == -32001

    # 2. Default mode: dry_run allowed, stage write denied; 25 consecutive calls succeed (no 19-call cliff)
    long_reqs = [
        {"jsonrpc": "2.0", "id": i, "method": "tools/call", "params": {"name": "workspace_read", "arguments": {"path": "notes.txt", "start_line": 1, "end_line": 1}}}
        for i in range(1, 26)
    ] + [
        {"jsonrpc": "2.0", "id": 26, "method": "tools/call", "params": {"name": "workspace_stage_edit", "arguments": {"path": "notes.txt", "content": "x\n", "dry_run": True}}},
        {"jsonrpc": "2.0", "id": 27, "method": "tools/call", "params": {"name": "workspace_stage_edit", "arguments": {"path": "notes.txt", "content": "x\n", "dry_run": False}}},
    ]
    _, by_id_def, _ = send_mcp_full(mnai_bin, ws, long_reqs)
    assert parse_mcp_payload(by_id_def[25])["content"].strip() == "alpha"
    assert parse_mcp_payload(by_id_def[26])["dry_run"] is True
    assert by_id_def[27]["error"]["code"] == -32001

    # 3. Opt-in --max-calls 5 denies call 6
    cap_reqs = [
        {"jsonrpc": "2.0", "id": i, "method": "tools/call", "params": {"name": "workspace_read", "arguments": {"path": "notes.txt", "start_line": 1, "end_line": 1}}}
        for i in range(1, 7)
    ]
    _, by_id_cap, _ = send_mcp_full(mnai_bin, ws, cap_reqs, extra_args=["--read-only", "--max-calls", "5"])
    assert parse_mcp_payload(by_id_cap[5])["content"].strip() == "alpha"
    assert by_id_cap[6]["error"]["code"] == -32001

    # 4. --raw-parity mode
    _, by_id_raw, _ = send_mcp_full(mnai_bin, ws, [
        {"jsonrpc": "2.0", "id": 1, "method": "tools/call", "params": {"name": "workspace_read", "arguments": {"path": "notes.txt", "start_line": 1, "end_line": 1}}}
    ], extra_args=["--read-only", "--raw-parity"])
    assert "structuredContent" not in by_id_raw[1]["result"] and by_id_raw[1]["result"]["content"].strip() == "alpha"

    # 5. --allow-stage mode: 11 tools + stage/diff/checkpoint + v0.3.0 atomic stage/edits[]/guard paths[]/search include_total_count
    (ws / "cfg.h").write_text("#define MAX_RETRIES 3\n#define KEEP_ME 1\n#define TIMEOUT_MS 5000\n", encoding="utf-8")
    orig_cfg_sha = hashlib.sha256((ws / "cfg.h").read_bytes()).hexdigest()
    (ws / "boundary.txt").write_text("prefix=ghXX\n", encoding="utf-8")
    inline_actual_sha = hashlib.sha256((ws / "inline.txt").read_bytes()).hexdigest()
    rw_reqs = [
        {"jsonrpc": "2.0", "id": 1, "method": "tools/list", "params": {}},
        {"jsonrpc": "2.0", "id": 2, "method": "tools/call", "params": {"name": "workspace_stage_edit", "arguments": {"path": "notes.txt", "content": "alpha\nbeta updated\ngamma\n", "dry_run": False}}},
        {"jsonrpc": "2.0", "id": 3, "method": "tools/call", "params": {"name": "workspace_diff", "arguments": {"path": "notes.txt"}}},
        {"jsonrpc": "2.0", "id": 4, "method": "tools/call", "params": {"name": "workspace_checkpoint", "arguments": {}}},
        # v0.3.0: dry_run + edits[] (unsorted line-range) + include_diff + checkpoint (zero writes to checkpoint)
        {"jsonrpc": "2.0", "id": 5, "method": "tools/call", "params": {"name": "workspace_stage_edit", "arguments": {
            "path": "cfg.h", "dry_run": True, "include_diff": True, "checkpoint": True,
            "edits": [
                {"start_line": 3, "end_line": 3, "replacement": "#define TIMEOUT_MS 8000"},
                {"start_line": 1, "end_line": 1, "replacement": "#define MAX_RETRIES 5"},
            ],
        }}},
        # v0.3.0: atomic stage via exact old_text/new_text + include_diff + checkpoint + v0.4.0 expected_base_sha256
        {"jsonrpc": "2.0", "id": 6, "method": "tools/call", "params": {"name": "workspace_stage_edit", "arguments": {
            "path": "cfg.h", "dry_run": False, "include_diff": True, "checkpoint": True,
            "expected_base_sha256": orig_cfg_sha,
            "edits": [
                {"old_text": "#define MAX_RETRIES 3", "new_text": "#define MAX_RETRIES 5"},
                {"old_text": "#define TIMEOUT_MS 5000", "new_text": "#define TIMEOUT_MS 8000"},
            ],
        }}},
        # Negative edits[] cases: overlap, ambiguous/missing old_text, mixed mode, both content+edits, secret file oracle block
        {"jsonrpc": "2.0", "id": 7, "method": "tools/call", "params": {"name": "workspace_stage_edit", "arguments": {
            "path": "cfg.h", "dry_run": True,
            "edits": [{"start_line": 1, "end_line": 2, "replacement": "a"}, {"start_line": 2, "end_line": 3, "replacement": "b"}],
        }}},
        {"jsonrpc": "2.0", "id": 8, "method": "tools/call", "params": {"name": "workspace_stage_edit", "arguments": {
            "path": "cfg.h", "dry_run": True,
            "edits": [{"old_text": "#define ", "new_text": "#define X_"}],
        }}},
        {"jsonrpc": "2.0", "id": 9, "method": "tools/call", "params": {"name": "workspace_stage_edit", "arguments": {
            "path": "cfg.h", "dry_run": True,
            "edits": [{"start_line": 1, "end_line": 1, "replacement": "x"}, {"old_text": "KEEP", "new_text": "K"}],
        }}},
        {"jsonrpc": "2.0", "id": 10, "method": "tools/call", "params": {"name": "workspace_stage_edit", "arguments": {
            "path": "cfg.h", "dry_run": True, "content": "x\n", "edits": [{"old_text": "KEEP", "new_text": "K"}],
        }}},
        {"jsonrpc": "2.0", "id": 11, "method": "tools/call", "params": {"name": "workspace_stage_edit", "arguments": {
            "path": "inline.txt", "dry_run": True, "edits": [{"old_text": "before", "new_text": "after"}],
        }}},
        # v0.3.0: workspace_guard_scan batch paths[] + traversal denial
        {"jsonrpc": "2.0", "id": 12, "method": "tools/call", "params": {"name": "workspace_guard_scan", "arguments": {
            "paths": ["notes.txt", "inline.txt", ".env", "missing.txt"],
        }}},
        {"jsonrpc": "2.0", "id": 13, "method": "tools/call", "params": {"name": "workspace_guard_scan", "arguments": {
            "paths": ["notes.txt", "../../etc/passwd"],
        }}},
        # v0.3.0: workspace_search include_total_count
        {"jsonrpc": "2.0", "id": 14, "method": "tools/call", "params": {"name": "workspace_search", "arguments": {
            "pattern": "#define", "path": "cfg.h", "include_total_count": True,
        }}},
        # v0.4.0: expected_base_sha256 optimistic concurrency (positive + negative + oracle-free)
        {"jsonrpc": "2.0", "id": 15, "method": "tools/call", "params": {"name": "workspace_stage_edit", "arguments": {
            "path": "cfg.h", "dry_run": True,
            "expected_base_sha256": "0" * 64,
            "edits": [{"old_text": "#define MAX_RETRIES 3", "new_text": "#define MAX_RETRIES 9"}],
        }}},
        {"jsonrpc": "2.0", "id": 16, "method": "tools/call", "params": {"name": "workspace_stage_edit", "arguments": {
            "path": "cfg.h", "dry_run": True, "content": "new\n",
            "expected_base_sha256": "absent",
        }}},
        {"jsonrpc": "2.0", "id": 17, "method": "tools/call", "params": {"name": "workspace_stage_edit", "arguments": {
            "path": "created_once.txt", "dry_run": True, "content": "fresh\n",
            "expected_base_sha256": "absent",
        }}},
        {"jsonrpc": "2.0", "id": 18, "method": "tools/call", "params": {"name": "workspace_stage_edit", "arguments": {
            "path": "missing_gone.txt", "dry_run": True,
            "expected_base_sha256": orig_cfg_sha,
            "edits": [{"old_text": "a", "new_text": "b"}],
        }}},
        {"jsonrpc": "2.0", "id": 19, "method": "tools/call", "params": {"name": "workspace_stage_edit", "arguments": {
            "path": "cfg.h", "dry_run": True, "content": "x\n",
            "expected_base_sha256": orig_cfg_sha.upper(),
        }}},
        {"jsonrpc": "2.0", "id": 20, "method": "tools/call", "params": {"name": "workspace_stage_edit", "arguments": {
            "path": ".env", "dry_run": True, "content": "x\n",
            "expected_base_sha256": orig_cfg_sha,
        }}},
        {"jsonrpc": "2.0", "id": 21, "method": "tools/call", "params": {"name": "workspace_stage_edit", "arguments": {
            "path": "inline.txt", "dry_run": True,
            "expected_base_sha256": orig_cfg_sha,
            "edits": [{"old_text": "before", "new_text": "after"}],
        }}},
        {"jsonrpc": "2.0", "id": 22, "method": "tools/call", "params": {"name": "workspace_stage_edit", "arguments": {
            "path": "inline.txt", "dry_run": True, "content": "clean\n",
            "expected_base_sha256": orig_cfg_sha,
        }}},
        {"jsonrpc": "2.0", "id": 23, "method": "tools/call", "params": {"name": "workspace_stage_edit", "arguments": {
            "path": "inline.txt", "dry_run": True, "content": "clean\n",
            "expected_base_sha256": inline_actual_sha,
        }}},
        {"jsonrpc": "2.0", "id": 24, "method": "tools/call", "params": {"name": "workspace_stage_edit", "arguments": {
            "path": "boundary.txt", "dry_run": True,
            "expected_base_sha256": "0" * 64,
            "edits": [{"old_text": "XX", "new_text": "p_1234567890abcdef"}],
        }}},
    ]
    rw_res, by_id_rw, _ = send_mcp_full(mnai_bin, ws, rw_reqs, extra_args=["--allow-stage"])
    rw_names = [t["name"] for t in by_id_rw[1]["result"]["tools"]]
    assert len(rw_names) == 12
    tools_list_line = [ln for ln in rw_res.stdout.decode("utf-8").splitlines() if '"tools":[' in ln][0]
    assert len(tools_list_line.encode("utf-8")) <= 8200, f"tools/list too large: {len(tools_list_line.encode('utf-8'))} B"
    assert parse_mcp_payload(by_id_rw[2])["staged"] is True
    assert "+beta updated" in parse_mcp_payload(by_id_rw[3])["diff"]
    assert len(parse_mcp_payload(by_id_rw[4])["workspace_sha256"]) == 64

    # Verify strict JSON (no duplicate keys) on dry_run and live atomic stage
    def parse_no_dup_keys(raw_txt: str):
        def _hook(pairs):
            d = {}
            for k, v in pairs:
                assert k not in d, f"Duplicate JSON key: {k}"
                d[k] = v
            return d
        return json.loads(raw_txt, object_pairs_hook=_hook)

    dry_atomic = parse_no_dup_keys(by_id_rw[5]["result"]["content"][0]["text"])
    assert dry_atomic["dry_run"] is True and dry_atomic["staged"] is False and dry_atomic["checkpoint_recorded"] is False
    assert dry_atomic["live_untouched"] is True and dry_atomic["diff"]["hunk_count"] == 2 and dry_atomic["diff"]["verified_replay"] is True

    live_atomic = parse_no_dup_keys(by_id_rw[6]["result"]["content"][0]["text"])
    assert live_atomic["staged"] is True and live_atomic["live_untouched"] is True and live_atomic["expected_base_checked"] is True
    assert live_atomic["live_sha256"] == orig_cfg_sha and hashlib.sha256((ws / "cfg.h").read_bytes()).hexdigest() == orig_cfg_sha
    assert live_atomic["diff"]["changed"] is True and live_atomic["diff"]["hunk_count"] == 2 and live_atomic["diff"]["verified_replay"] is True
    assert live_atomic["checkpoint_recorded"] is True and live_atomic["staged_count"] == 2
    assert live_atomic["checkpoint_sha256"] == hashlib.sha256((ws / ".mnai-stage" / "checkpoint.json").read_bytes()).hexdigest()

    assert by_id_rw[7]["error"]["code"] == -32001, "overlapping line ranges must fail"
    assert by_id_rw[8]["error"]["code"] == -32001, "ambiguous multi-match old_text must fail"
    assert by_id_rw[9]["error"]["code"] == -32602, "mixed edit modes must fail"
    assert by_id_rw[10]["error"]["code"] == -32602, "both content and edits must fail"
    assert by_id_rw[11]["error"]["code"] == -32001, "edits[] on secret-bearing live file must be denied"

    gb_obj = parse_mcp_payload(by_id_rw[12])
    assert gb_obj["batch"] is True and gb_obj["count"] == 4 and gb_obj["clean_count"] == 1 and gb_obj["blocked_count"] == 2 and gb_obj["error_count"] == 1
    assert by_id_rw[13]["error"]["code"] == -32001, "guard batch traversal must be denied"

    s_itc = parse_mcp_payload(by_id_rw[14])
    assert s_itc["total_matches"] == 3 and s_itc["matched_files"] == 1 and s_itc["complete"] is True
    assert s_itc["file_counts"] == [{"path": "cfg.h", "matches": 3}]

    # v0.4.0 expected_base_sha256 assertions
    assert by_id_rw[15]["error"] == {"code": -32001, "message": "ERR_STALE_REVISION"}
    assert by_id_rw[16]["error"] == {"code": -32001, "message": "ERR_STALE_REVISION"}
    cr_once = parse_no_dup_keys(by_id_rw[17]["result"]["content"][0]["text"])
    assert cr_once["base_present"] is False and cr_once["expected_base_checked"] is True and cr_once["dry_run"] is True
    assert by_id_rw[18]["error"] == {"code": -32001, "message": "ERR_STALE_REVISION"}
    assert by_id_rw[19]["error"] == {"code": -32602, "message": "INVALID_ARGUMENTS"}
    assert by_id_rw[20]["error"] == {"code": -32001, "message": "DENY"}
    assert by_id_rw[21]["error"] == {"code": -32001, "message": "DENY"}
    assert by_id_rw[22]["error"] == {"code": -32001, "message": "DENY"}
    assert by_id_rw[23]["error"] == {"code": -32001, "message": "DENY"}
    assert by_id_rw[24]["error"] == {"code": -32001, "message": "DENY"}

    # CLI parity for stage --include-diff --checkpoint and guard --json batch
    cli_st = run_cmd([str(mnai_bin), "stage", "--include-diff", "--checkpoint", "notes.txt", "alpha\nbeta cli\ngamma\n"], cwd=ws)
    assert cli_st.returncode == 0, cli_st.stderr
    cli_st_obj = parse_no_dup_keys(cli_st.stdout.decode("utf-8"))
    assert cli_st_obj["live_untouched"] is True and cli_st_obj["diff"]["verified_replay"] is True and cli_st_obj["checkpoint_recorded"] is True

    cli_gb = run_cmd([str(mnai_bin), "guard", "--json", "notes.txt", "inline.txt", ".env"], cwd=ws)
    assert cli_gb.returncode == 2
    cli_gb_obj = json.loads(cli_gb.stdout.decode("utf-8"))
    assert cli_gb_obj["batch"] is True and cli_gb_obj["clean_count"] == 1 and cli_gb_obj["blocked_count"] == 2

    # 6. Frame limit (65536 accepted, 65537 rejected)
    base_ping = '{"jsonrpc":"2.0","id":1,"method":"ping","params":{"pad":"'
    tail_ping = '"}}'
    ok_frame = base_ping + ("a" * (65536 - len(base_ping) - len(tail_ping))) + tail_ping
    over_frame = base_ping + ("a" * (65537 - len(base_ping) - len(tail_ping))) + tail_ping
    frame_res = run_cmd(
        [str(mnai_bin), "mcp-serve", "--workspace", str(ws), "--read-only"],
        cwd=ws.parent,
        stdin_data=(ok_frame + "\n" + over_frame + "\n").encode("utf-8"),
    )
    frame_lines = [json.loads(l) for l in frame_res.stdout.decode("utf-8").splitlines() if l.strip()]
    assert len(frame_lines) == 2 and frame_lines[0].get("result") == {} and frame_lines[1]["error"]["code"] == -32001

    return f"read_only={len(ro_names)}_tools allow_stage={len(rw_names)}_tools long_session_25=ok max_calls=ok frame_65536=ok"


def check_10_v050_mixed_batch_deny_and_zero_oracle(mnai_bin, ws):
    (ws / "ok.txt").write_text("public alpha\n", encoding="utf-8")
    (ws / "data.csv").write_text("k,v\na,1\nb,2\n", encoding="utf-8")
    (ws / ".env").write_text("API_KEY=real_secret\n", encoding="utf-8")
    pem_hdr = "-----BE" + "GIN PRIV" + "ATE KEY-----"
    pem_ftr = "-----END PRIV" + "ATE KEY-----"
    (ws / "key.pem").write_text(f"{pem_hdr}\nSECRET\n{pem_ftr}\n", encoding="utf-8")
    if os.name != "nt":
        os.symlink("ok.txt", ws / "sym.env")

    reqs = [
        # Mixed read batch: existing .env, nonexistent missing.env, and symlink sym.env -> identical DENY item
        {"jsonrpc": "2.0", "id": 1, "method": "tools/call", "params": {"name": "workspace_read", "arguments": {
            "reads": [
                {"id": "ok", "path": "ok.txt"},
                {"id": "e1", "path": ".env"},
                {"id": "e2", "path": "missing.env"},
                {"id": "e3", "path": "sym.env"},
            ],
        }}},
        # All-secret read batch -> hard -32001 DENY
        {"jsonrpc": "2.0", "id": 2, "method": "tools/call", "params": {"name": "workspace_read", "arguments": {
            "reads": [{"path": ".env"}, {"path": "key.pem"}],
        }}},
        # Traversal in mixed read batch -> hard -32001 DENY
        {"jsonrpc": "2.0", "id": 3, "method": "tools/call", "params": {"name": "workspace_read", "arguments": {
            "reads": [{"path": "ok.txt"}, {"path": "../outside.txt"}],
        }}},
        # Mixed query batch -> data.csv succeeds, .env gets per-item DENY
        {"jsonrpc": "2.0", "id": 4, "method": "tools/call", "params": {"name": "workspace_query", "arguments": {
            "queries": [
                {"id": "q1", "path": "data.csv", "count_only": True},
                {"id": "q2", "path": ".env", "count_only": True},
                {"id": "q3", "path": "missing.env", "count_only": True},
            ],
        }}},
        # All-secret query batch -> hard -32001 DENY
        {"jsonrpc": "2.0", "id": 5, "method": "tools/call", "params": {"name": "workspace_query", "arguments": {
            "queries": [{"path": ".env", "count_only": True}],
        }}},
    ]
    _, by_id, _ = send_mcp_full(mnai_bin, ws, reqs, extra_args=["--read-only"])
    rb = parse_mcp_payload(by_id[1])
    assert rb["ok_count"] == 1 and rb["denied_count"] == 3, rb
    assert rb["results"][0]["content"].strip() == "public alpha"
    d1, d2, d3 = rb["results"][1], rb["results"][2], rb["results"][3]
    assert d1["status"] == d2["status"] == d3["status"] == "DENY"
    assert d1["reason"] == d2["reason"] == d3["reason"] == "secret_path_denied"
    assert set(d1.keys()) == set(d2.keys()) == set(d3.keys())
    assert by_id[2]["error"]["code"] == -32001
    assert by_id[3]["error"]["code"] == -32001

    qb = parse_mcp_payload(by_id[4])
    assert qb["ok_count"] == 1 and qb["denied_count"] == 2, qb
    assert qb["results"][0]["matched_rows"] == 2
    assert qb["results"][1]["status"] == "DENY" and qb["results"][1]["reason"] == "secret_path_denied"
    assert qb["results"][2]["status"] == "DENY" and qb["results"][2]["reason"] == "secret_path_denied"
    assert by_id[5]["error"]["code"] == -32001
    return "mixed_read/query_per_item_deny=ok zero_oracle=ok all_secret_hard_deny=-32001"


def check_11_v050_search_v2_regex_glob_list_and_diag_text(mnai_bin, ws):
    (ws / "src").mkdir()
    (ws / "docs").mkdir()
    gh_tok = "gh" + "p_regexsecret123456"
    (ws / "src" / "foo.c").write_text(
        "int FooBar = 1;\nint foobar_two = 2; /* FooBar FooBar */\n"
        f"// tok={gh_tok}\n"
        "int a_run = 0; // " + ("a" * 120) + "c\n"
        "char *s = \"alpha1beta alpha2beta\";\n",
        encoding="utf-8",
    )
    (ws / "src" / "xfoo.c").write_text("int xfoo = 1;\n", encoding="utf-8")
    (ws / "src" / "defs.h").write_text("#define DEF_ONE 1\n#define DEF_TWO 2\n", encoding="utf-8")
    (ws / "docs" / "readme.txt").write_text("FooBar in docs\n", encoding="utf-8")

    # Brace glob + globstar boundary + ignore_case + whole_word + total_occurrences
    reqs = [
        {"jsonrpc": "2.0", "id": 1, "method": "tools/call", "params": {"name": "workspace_search", "arguments": {
            "pattern": "foobar", "glob": "**/*.{c,h}", "ignore_case": True, "whole_word": True,
        }}},
        # Globstar **/foo.c must NOT match src/xfoo.c
        {"jsonrpc": "2.0", "id": 2, "method": "tools/call", "params": {"name": "workspace_search", "arguments": {
            "pattern": "int", "glob": "**/foo.c",
        }}},
        # Regex: group_by:"match", lazy quantifier, and a{0,0} epsilon check
        {"jsonrpc": "2.0", "id": 3, "method": "tools/call", "params": {"name": "workspace_search", "arguments": {
            "pattern": "alpha[0-9].*?beta", "regex": True, "group_by": "match", "glob": "src/*.c",
        }}},
        # Regex ReDoS resistance: (a+)+b against 120 'a's must finish linearly in ms
        {"jsonrpc": "2.0", "id": 4, "method": "tools/call", "params": {"name": "workspace_search", "arguments": {
            "pattern": "(a+)+b", "regex": True, "path": "src/foo.c",
        }}},
        # Regex post-redaction closure: cannot match redacted secret plaintext
        {"jsonrpc": "2.0", "id": 5, "method": "tools/call", "params": {"name": "workspace_search", "arguments": {
            "pattern": "regexsecret[0-9]+", "regex": True, "path": "src/foo.c",
        }}},
        # Zero-match regex_suspected hint when literal pattern has regex metachars
        {"jsonrpc": "2.0", "id": 6, "method": "tools/call", "params": {"name": "workspace_search", "arguments": {
            "pattern": "DEF_ONE|DEF_TWO", "path": "src/defs.h",
        }}},
        # Batched searches[]
        {"jsonrpc": "2.0", "id": 7, "method": "tools/call", "params": {"name": "workspace_search", "arguments": {
            "searches": [
                {"id": "s1", "pattern": "DEF_[A-Z]+", "regex": True, "glob": "*.h"},
                {"id": "s2", "pattern": "z{0,0}xfoo", "regex": True, "glob": "*.c"},
            ],
        }}},
        # workspace_list v2: glob + summary_only
        {"jsonrpc": "2.0", "id": 8, "method": "tools/call", "params": {"name": "workspace_list", "arguments": {
            "glob": "**/*.{c,h}", "summary_only": True,
        }}},
    ]
    t0 = time.perf_counter()
    _, by_id, _ = send_mcp_full(mnai_bin, ws, reqs, extra_args=["--read-only"])
    dt_ms = (time.perf_counter() - t0) * 1000.0
    assert dt_ms < 2000.0, f"ReDoS or slow regex search: {dt_ms:.1f}ms"

    r1 = parse_mcp_payload(by_id[1])
    assert r1["total_matches"] == 2 and r1["total_occurrences"] == 3 and r1["matched_files"] == 1, r1
    r2 = parse_mcp_payload(by_id[2])
    assert r2["matched_files"] == 1 and r2["files"][0]["path"] == "src/foo.c", r2
    r3 = parse_mcp_payload(by_id[3])
    assert r3["distinct_matches"] == 2 and {g["match"] for g in r3["match_groups"]} == {"alpha1beta", "alpha2beta"}, r3
    r4 = parse_mcp_payload(by_id[4])
    assert r4["total_matches"] == 0 and r4["complete"] is True, r4
    r5 = parse_mcp_payload(by_id[5])
    assert r5["total_matches"] == 0, f"regex matched redacted secret: {r5}"
    r6 = parse_mcp_payload(by_id[6])
    assert r6["total_matches"] == 0 and r6.get("regex_suspected") is True, r6
    r7 = parse_mcp_payload(by_id[7])
    assert r7["batch"] is True and r7["results"][0]["total_matches"] == 2 and r7["results"][1]["total_matches"] == 1, r7
    r8 = parse_mcp_payload(by_id[8])
    assert r8["summary_only"] is True and r8["total_files"] == 3 and r8["by_extension"] == {".c": 2, ".h": 1}, r8

    # Plain-text compiler diagnostics (ANSI-split secret must be redacted BEFORE parsing!)
    split_sec = "gh\x1b[0mp_ansisplit99999"
    clog = (
        f"\x1b[1m/abs/ci/repo/src/a.c:10:5: warning: unused variable 'x' [-Wunused-variable]\x1b[0m\n"
        f"/abs/ci/repo/src/a.c:20:3: warning: unused variable 'x' [-Wunused-variable]\n"
        f"/abs/ci/repo/src/b.h:5:1: error: bad token {split_sec} [-Werror=syntax]\n"
        f"/abs/ci/repo/src/a.c:30:1: note: declared here\n"
        f"src/app.ts(12,4): error TS2322: Type 'string' is not assignable to type 'number'.\n"
    )
    (ws / "build.log").write_text(clog, encoding="utf-8")
    (ws / "d.jsonl").write_text('{"level":"error","msg":"e1"}\n', encoding="utf-8")
    dreqs = [
        {"jsonrpc": "2.0", "id": 1, "method": "tools/call", "params": {"name": "workspace_diagnostics", "arguments": {"path": "build.log", "include_breakdowns": True}}},
        {"jsonrpc": "2.0", "id": 2, "method": "tools/call", "params": {"name": "workspace_diagnostics", "arguments": {
            "path": "build.log", "severity": "warnings", "glob": "*.c",
        }}},
        {"jsonrpc": "2.0", "id": 3, "method": "tools/call", "params": {"name": "workspace_diagnostics", "arguments": {
            "path": "d.jsonl", "severity": "error",
        }}},
    ]
    _, dby, _ = send_mcp_full(mnai_bin, ws, dreqs, extra_args=["--read-only"])
    d1 = parse_mcp_payload(dby[1])
    assert d1["format"] == "compiler-text-v1" and d1["complete"] is True and d1["redacted"] is True, d1
    assert d1["sha256"] == "[REDACTED]" and "ansisplit99999" not in json.dumps(d1), d1
    assert "/abs/ci/" not in json.dumps(d1)
    assert d1["error_count"] == 2 and d1["warning_count"] == 2 and d1["note_count"] == 1
    assert d1["distinct_files"] == 3 and d1["distinct_files_by_extension"] == {".c": 1, ".h": 1, ".ts": 1}, d1
    d2 = parse_mcp_payload(dby[2])
    assert d2["matched_diagnostics"] == 2 and d2["error_count"] == 0 and d2["warning_count"] == 2, d2
    d3 = parse_mcp_payload(dby[3])
    assert d3["status"] == "abstain", d3

    return f"search_v2/regex_redos={dt_ms:.1f}ms/list_v2/compiler_text_ansi_redact=ok"


def check_12_v050_query_v2_typed_aggs_order_and_paired_oracle(mnai_bin, ws):
    (ws / "sales.csv").write_text(
        "cat,price,big,note\n"
        "books,10.5,9007199254740993,ok\n"
        "books,20.5,9007199254740992,hi\n"
        "games,50,100,\n"
        "games,30,100,café\n",
        encoding="utf-8",
    )
    (ws / "items.json").write_text(
        json.dumps([
            {"id": 1, "tags": ["c", "h"], "val": 10},
            {"id": 2, "tags": ["py"], "val": None},
            {"id": 3, "tags": ["c", "rs", "go"], "val": 40},
        ]),
        encoding="utf-8",
    )
    # Within-row PEM redaction (CSV and JSON)
    pem_open = "-----BE" + "GIN PRIV" + "ATE KEY-----"
    pem_close = "-----END PRIV" + "ATE KEY-----"
    (ws / "same_row_pem.csv").write_text(
        f"a,b,c\n{pem_open},SAME_ROW_PEM_SECRET,{pem_close}\nok1,ok2,ok3\n",
        encoding="utf-8",
    )
    (ws / "same_row_pem.json").write_text(
        json.dumps([
            {"a": pem_open, "b": "SAME_ROW_JSON_SECRET", "c": pem_close, "d": "safe_after"},
        ]),
        encoding="utf-8",
    )

    reqs = [
        # Numeric gt + 64-bit integer precision > 2^53 + aggregates + group_by + order_by
        {"jsonrpc": "2.0", "id": 1, "method": "tools/call", "params": {"name": "workspace_query", "arguments": {
            "path": "sales.csv",
            "filters": [{"field": "big", "op": "num_eq", "value": 9007199254740993}],
        }}},
        {"jsonrpc": "2.0", "id": 2, "method": "tools/call", "params": {"name": "workspace_query", "arguments": {
            "path": "sales.csv",
            "group_by": ["cat"],
            "aggregates": ["count(*)", "sum(price)", "avg(price)", "min(price)", "max(price)", "count_distinct(big)"],
            "order_by": "sum(price) desc",
            "count_only": True,
        }}},
        # Top-K row ordering + UTF-8 scalar codepoint length ('café' = 4 codepoints, 5 UTF-8 bytes)
        {"jsonrpc": "2.0", "id": 3, "method": "tools/call", "params": {"name": "workspace_query", "arguments": {
            "path": "sales.csv",
            "filters": [{"field": "note", "op": "len_eq", "value": 4}],
        }}},
        {"jsonrpc": "2.0", "id": 4, "method": "tools/call", "params": {"name": "workspace_query", "arguments": {
            "path": "sales.csv", "sort_by": "-price", "limit": 2, "select": ["cat", "price"],
        }}},
        # JSON array_contains, is_null, not_null, len_gt, schema_only
        {"jsonrpc": "2.0", "id": 5, "method": "tools/call", "params": {"name": "workspace_query", "arguments": {
            "path": "items.json",
            "filters": [{"field": "tags", "op": "array_contains", "value": "c"}, {"field": "tags", "op": "len_gt", "value": 2}],
        }}},
        {"jsonrpc": "2.0", "id": 6, "method": "tools/call", "params": {"name": "workspace_query", "arguments": {
            "path": "items.json", "filters": [{"field": "val", "op": "is_null"}],
        }}},
        {"jsonrpc": "2.0", "id": 7, "method": "tools/call", "params": {"name": "workspace_query", "arguments": {
            "path": "sales.csv", "schema_only": True,
        }}},
        # Same-row PEM CSV & JSON must mask sibling cells/fields
        {"jsonrpc": "2.0", "id": 8, "method": "tools/call", "params": {"name": "workspace_query", "arguments": {"path": "same_row_pem.csv", "include_meta": True}}},
        {"jsonrpc": "2.0", "id": 9, "method": "tools/call", "params": {"name": "workspace_query", "arguments": {"path": "same_row_pem.json", "include_meta": True}}},
    ]
    _, by_id, _ = send_mcp_full(mnai_bin, ws, reqs, extra_args=["--read-only"])
    q1 = parse_mcp_payload(by_id[1])
    assert q1["matched_rows"] == 1 and q1["rows"][0]["big"] == "9007199254740993", q1
    q2 = parse_mcp_payload(by_id[2])
    assert q2["aggregates"]["sum(price)"] == 111 and q2["aggregates"]["count_distinct(big)"] == 3, q2
    gs = q2["groups_sorted"]["cat"]
    assert gs[0]["key"] == "games" and gs[0]["sum(price)"] == 80 and gs[1]["key"] == "books" and gs[1]["sum(price)"] == 31, gs
    q3 = parse_mcp_payload(by_id[3])
    assert q3["matched_rows"] == 1 and q3["rows"][0]["note"] == "café", q3
    q4 = parse_mcp_payload(by_id[4])
    assert [r["price"] for r in q4["rows"]] == ["50", "30"], q4
    q5 = parse_mcp_payload(by_id[5])
    assert q5["matched_rows"] == 1 and q5["rows"][0]["id"] == 3, q5
    q6 = parse_mcp_payload(by_id[6])
    assert q6["matched_rows"] == 1 and q6["rows"][0]["id"] == 2, q6
    q7 = parse_mcp_payload(by_id[7])
    assert q7["schema_only"] is True and "rows" not in q7 and q7["column_types"]["price"] == "number" and q7["sample_row"]["cat"] == "books", q7
    q8 = parse_mcp_payload(by_id[8])
    assert (
        "SAME_ROW_PEM_SECRET" not in json.dumps(q8)
        and q8["sha256"] == "[REDACTED]"
        and q8["rows"][0]["b"] == "[REDACTED]"
        and q8["rows"][1]["a"] == "ok1"
    ), q8
    q9 = parse_mcp_payload(by_id[9])
    assert (
        "SAME_ROW_JSON_SECRET" not in json.dumps(q9)
        and q9["sha256"] == "[REDACTED]"
        and q9["rows"][0] == {"a": "[REDACTED]", "[REDACTED]": "[REDACTED]", "d": "safe_after"}
    ), q9

    # Paired-output zero-oracle regression: vary ONLY masked secret content, assert byte-identical output!
    tok_a = "gh" + "p_aaa111"
    tok_b = "gh" + "p_zzzzzzzzzzzz999999999999"
    (ws / "pair_a.json").write_text(json.dumps([
        {"id": 1, "val": 10, "sec": tok_a, "arr": [tok_a, "pub_tag"]},
        {"id": 2, "val": 20, "sec": "public", "arr": ["x"]},
    ]), encoding="utf-8")
    (ws / "pair_b.json").write_text(json.dumps([
        {"id": 1, "val": 10, "sec": tok_b, "arr": [tok_b, "pub_tag"]},
        {"id": 2, "val": 20, "sec": "public", "arr": ["x"]},
    ]), encoding="utf-8")
    probe_templates = [
        {"filters": [{"field": "sec", "op": "len_gt", "value": 10}]},
        {"filters": [{"field": "sec", "op": "not_null"}]},
        {"filters": [{"field": "sec", "op": "is_null"}]},
        {"filters": [{"field": "sec", "op": "num_ne", "value": 0}]},
        {"filters": [{"field": "arr", "op": "array_contains", "value": "pub_tag"}]},
        {"order_by": "sec asc", "aggregates": ["count(*)", "count_distinct(sec)"]},
        {"schema_only": True},
    ]
    preqs = []
    for idx, tpl in enumerate(probe_templates):
        a_arg = dict(tpl, path="pair_a.json", include_meta=True)
        b_arg = dict(tpl, path="pair_b.json", include_meta=True)
        preqs.append({"jsonrpc": "2.0", "id": idx * 2 + 1, "method": "tools/call", "params": {"name": "workspace_query", "arguments": a_arg}})
        preqs.append({"jsonrpc": "2.0", "id": idx * 2 + 2, "method": "tools/call", "params": {"name": "workspace_query", "arguments": b_arg}})
    _, pby, _ = send_mcp_full(mnai_bin, ws, preqs, extra_args=["--read-only"])
    for idx in range(len(probe_templates)):
        oa = parse_mcp_payload(pby[idx * 2 + 1])
        ob = parse_mcp_payload(pby[idx * 2 + 2])
        assert oa["sha256"] == "[REDACTED]" and ob["sha256"] == "[REDACTED]"
        oa["path"] = ob["path"] = "NORM"
        assert oa == ob, f"paired oracle mismatch on probe {idx}: {oa} vs {ob}"

    return "query_v2/i64_gt_2p53/aggs/topk/same_row_pem/paired_oracle_identical=7/7"


def check_13_v050_multifile_stage_batch_diff_apply_discard(mnai_bin, ws):
    (ws / "f1.txt").write_text("one\ntwo\n", encoding="utf-8")
    (ws / "f2.txt").write_text("red\nblue\n", encoding="utf-8")
    sha1 = hashlib.sha256((ws / "f1.txt").read_bytes()).hexdigest()
    sha2 = hashlib.sha256((ws / "f2.txt").read_bytes()).hexdigest()

    # 1. Rollback check: file 1 valid, file 2 stale expected_base_sha256 -> neither staged!
    rb_reqs = [
        {"jsonrpc": "2.0", "id": 1, "method": "tools/call", "params": {"name": "workspace_stage_edit", "arguments": {
            "dry_run": False, "include_diff": True, "checkpoint": True,
            "files": [
                {"path": "f1.txt", "expected_base_sha256": sha1, "edits": [{"old_text": "two", "new_text": "TWO"}]},
                {"path": "f2.txt", "expected_base_sha256": "0" * 64, "edits": [{"old_text": "blue", "new_text": "BLUE"}]},
            ],
        }}},
    ]
    _, rb_by, _ = send_mcp_full(mnai_bin, ws, rb_reqs, extra_args=["--allow-stage"])
    assert rb_by[1]["error"]["code"] == -32001 and rb_by[1]["error"]["message"] == "ERR_STALE_REVISION"
    st0 = json.loads(run_cmd([str(mnai_bin), "stage-status", "--json"], cwd=ws).stdout.decode("utf-8"))
    assert st0["staged_count"] == 0, st0

    # 2. Valid atomic 2-file stage + batch diff
    ok_reqs = [
        {"jsonrpc": "2.0", "id": 1, "method": "tools/call", "params": {"name": "workspace_stage_edit", "arguments": {
            "dry_run": False, "include_diff": True, "checkpoint": True,
            "files": [
                {"path": "f1.txt", "expected_base_sha256": sha1, "edits": [{"old_text": "two", "new_text": "TWO"}]},
                {"path": "f2.txt", "expected_base_sha256": sha2, "edits": [{"old_text": "blue", "new_text": "BLUE"}]},
            ],
        }}},
        {"jsonrpc": "2.0", "id": 2, "method": "tools/call", "params": {"name": "workspace_diff", "arguments": {
            "paths": ["f1.txt", "f2.txt"],
        }}},
        # Ensure apply/discard/stage-status/hook are STRICTLY rejected over MCP
        {"jsonrpc": "2.0", "id": 3, "method": "tools/call", "params": {"name": "apply", "arguments": {}}},
        {"jsonrpc": "2.0", "id": 4, "method": "tools/call", "params": {"name": "discard", "arguments": {}}},
    ]
    _, ok_by, _ = send_mcp_full(mnai_bin, ws, ok_reqs, extra_args=["--allow-stage"])
    st_ok = parse_mcp_payload(ok_by[1])
    assert st_ok["batch"] is True and st_ok["file_count"] == 2 and st_ok["live_untouched"] is True and len(st_ok["stage_receipt"]) == 64, st_ok
    receipt = st_ok["stage_receipt"]
    bd = parse_mcp_payload(ok_by[2])
    assert bd["batch"] is True and bd["diff_count"] == 2 and "+TWO" in bd["results"][0]["diff"] and "+BLUE" in bd["results"][1]["diff"], bd
    assert ok_by[3]["error"]["code"] == -32602 and ok_by[4]["error"]["code"] == -32602
    assert (ws / "f1.txt").read_text(encoding="utf-8") == "one\ntwo\n"

    # 3. CLI stage-status, apply --dry-run, bad receipt reject, good receipt apply
    st1 = json.loads(run_cmd([str(mnai_bin), "stage-status", "--json"], cwd=ws).stdout.decode("utf-8"))
    assert st1["staged_count"] == 2 and st1["clean_count"] == 2 and st1["stage_receipt"] == receipt, st1
    adry = json.loads(run_cmd([str(mnai_bin), "apply", "--dry-run", "--receipt", receipt, "--all"], cwd=ws).stdout.decode("utf-8"))
    assert adry["dry_run"] is True and adry["applied"] is False and adry["applied_count"] == 2
    assert (ws / "f1.txt").read_text(encoding="utf-8") == "one\ntwo\n"
    abad = run_cmd([str(mnai_bin), "apply", "--receipt", "0" * 64, "--all"], cwd=ws)
    assert abad.returncode != 0
    agood = json.loads(run_cmd([str(mnai_bin), "apply", "--receipt", receipt, "--all"], cwd=ws).stdout.decode("utf-8"))
    assert agood["applied"] is True and agood["applied_count"] == 2
    assert (ws / "f1.txt").read_text(encoding="utf-8") == "one\nTWO\n"
    assert (ws / "f2.txt").read_text(encoding="utf-8") == "red\nBLUE\n"
    st2 = json.loads(run_cmd([str(mnai_bin), "stage-status", "--json"], cwd=ws).stdout.decode("utf-8"))
    assert st2["staged_count"] == 0, st2

    # 4. Live drift conflict detection + discard leaves live untouched
    assert run_cmd([str(mnai_bin), "stage", "f1.txt", "one\nTHREE\n"], cwd=ws).returncode == 0
    (ws / "f1.txt").write_text("external live edit\n", encoding="utf-8")
    st_drift = json.loads(run_cmd([str(mnai_bin), "stage-status", "--json"], cwd=ws).stdout.decode("utf-8"))
    assert st_drift["files"][0]["state"] == "STALE_LIVE_DRIFT", st_drift
    assert run_cmd([str(mnai_bin), "apply", "f1.txt"], cwd=ws).returncode != 0
    disc = json.loads(run_cmd([str(mnai_bin), "discard", "--all"], cwd=ws).stdout.decode("utf-8"))
    assert disc["discarded_count"] == 1 and disc["live_untouched"] is True
    assert (ws / "f1.txt").read_text(encoding="utf-8") == "external live edit\n"

    return "multifile_stage_rollback/batch_diff/apply_receipt/drift_reject/discard=ok"


def check_14_v050_cli_hook_claude_agy_and_repairable_errors(mnai_bin, ws):
    ws_s = str(ws)
    # 1. --agy hooks MUST ALWAYS exit 0 (non-zero fails open in agy!)
    agy_cases = [
        (["--agy", "--guard-only"], {"cwd": ws_s, "toolCall": {"name": "read_file", "args": {"Path": f"{ws_s}/ok.c"}}}, "allow"),
        (["--agy", "--guard-only"], {"cwd": ws_s, "toolCall": {"name": "read_file", "args": {"Path": f"{ws_s}/.env"}}}, "deny"),
        (["--agy", "--guard-only"], {"cwd": ws_s, "toolCall": {"name": "read_file", "args": {"Path": "/etc/passwd"}}}, "deny"),
        (["--agy", "--guard-only"], {"cwd": ws_s, "toolCall": {"name": "run_command", "args": {"CommandLine": 'cat ".env"'}}}, "deny"),
        (["--agy", "--reroute"], {"cwd": ws_s, "toolCall": {"name": "read_file", "args": {"Path": f"{ws_s}/ok.c"}}}, "deny"),
        (["--agy", "--reroute"], {"cwd": ws_s, "toolCall": {"name": "mcp__mnai__workspace_read", "args": {"path": "ok.c"}}}, "allow"),
    ]
    for flags, payload, expect in agy_cases:
        r = run_cmd([str(mnai_bin), "hook", *flags], cwd=ws, stdin_data=json.dumps(payload).encode("utf-8"))
        assert r.returncode == 0, f"agy hook exited non-zero (fail-open hazard!): {flags} {r.returncode}"
        obj = json.loads(r.stdout.decode("utf-8"))
        assert obj["decision"] == expect, f"expected {expect}, got {obj}"
        assert set(obj.keys()) <= {"decision", "reason"}
    # Malformed JSON -> fail-closed deny with exit 0!
    r_bad = run_cmd([str(mnai_bin), "hook", "--agy", "--guard-only"], cwd=ws, stdin_data=b"{bad json")
    assert r_bad.returncode == 0 and json.loads(r_bad.stdout.decode("utf-8"))["decision"] == "deny"

    # 2. --claude hooks
    r_cl_ok = run_cmd([str(mnai_bin), "hook", "--claude", "--guard-only"], cwd=ws,
                      stdin_data=json.dumps({"cwd": ws_s, "tool_name": "Read", "tool_input": {"file_path": f"{ws_s}/ok.c"}}).encode("utf-8"))
    assert r_cl_ok.returncode == 0 and json.loads(r_cl_ok.stdout.decode("utf-8")) == {}
    r_cl_env = run_cmd([str(mnai_bin), "hook", "--claude", "--guard-only"], cwd=ws,
                       stdin_data=json.dumps({"cwd": ws_s, "tool_name": "Read", "tool_input": {"file_path": f"{ws_s}/.env"}}).encode("utf-8"))
    assert r_cl_env.returncode == 0 and json.loads(r_cl_env.stdout.decode("utf-8"))["hookSpecificOutput"]["permissionDecision"] == "deny"
    r_cl_rr = run_cmd([str(mnai_bin), "hook", "--claude", "--reroute"], cwd=ws,
                      stdin_data=json.dumps({"cwd": ws_s, "tool_name": "Bash", "tool_input": {"command": "ls"}}).encode("utf-8"))
    assert r_cl_rr.returncode == 0 and json.loads(r_cl_rr.stdout.decode("utf-8"))["hookSpecificOutput"]["permissionDecision"] == "deny"
    r_cl_mcp = run_cmd([str(mnai_bin), "hook", "--claude", "--reroute"], cwd=ws,
                       stdin_data=json.dumps({"cwd": ws_s, "tool_name": "mcp__mnai__workspace_search", "tool_input": {"pattern": "x"}}).encode("utf-8"))
    assert r_cl_mcp.returncode == 0 and json.loads(r_cl_mcp.stdout.decode("utf-8")) == {}

    # 3. MCP combined tools/list + instructions cap (<= 7000 B) and repairable unknown-arg error
    mreqs = [
        {"jsonrpc": "2.0", "id": 1, "method": "initialize", "params": {"protocolVersion": "2025-11-25"}},
        {"jsonrpc": "2.0", "id": 2, "method": "tools/list"},
        {"jsonrpc": "2.0", "id": 3, "method": "tools/call", "params": {"name": "workspace_search", "arguments": {"pattern": "x", "bogus_param": 1}}},
    ]
    mres, mby, _ = send_mcp_full(mnai_bin, ws, mreqs, extra_args=["--allow-stage"])
    tl_line = [ln for ln in mres.stdout.decode("utf-8").splitlines() if '"tools":[' in ln][0]
    instr = mby[1]["result"]["instructions"]
    assert len(tl_line.encode("utf-8")) <= 8200
    assert len(tl_line.encode("utf-8")) + len(instr.encode("utf-8")) <= 8500
    err3 = mby[3]["error"]
    assert err3["code"] == -32602 and err3["data"]["unknown_arg"] == "bogus_param" and "glob" in err3["data"]["valid"], err3

    # Warm subprocess hook timing (5 iterations)
    pay = json.dumps({"cwd": ws_s, "toolCall": {"name": "read_file", "args": {"Path": f"{ws_s}/ok.c"}}}).encode("utf-8")
    times = []
    for _ in range(5):
        ts = time.perf_counter()
        run_cmd([str(mnai_bin), "hook", "--agy", "--guard-only"], cwd=ws, stdin_data=pay)
        times.append((time.perf_counter() - ts) * 1000.0)
    med_ms = sorted(times)[2]
    return f"hook_agy_exit0=ok hook_claude=ok tools_plus_instr={len(tl_line.encode('utf-8')) + len(instr.encode('utf-8'))}B warm_hook_med={med_ms:.2f}ms"


def check_15_v050_c17_apply_rollback_umask_and_stage_integrity(mnai_bin, ws):
    # 1. F-P0-01 & F-P0-02: Real multi-file post-publish file-#2 rollback + .mnai-tx cleanup + concurrent stale check
    a_first = ws / "a_first.txt"
    a_created = ws / "a_created.txt"
    sub_dir = ws / "sub"
    sub_dir.mkdir()
    b_second = sub_dir / "b_second.txt"
    a_first.write_text("orig_a_v1\n", encoding="utf-8")
    b_second.write_text("orig_b_v1\n", encoding="utf-8")
    sha_a = hashlib.sha256(a_first.read_bytes()).hexdigest()
    sha_b = hashlib.sha256(b_second.read_bytes()).hexdigest()
    orig_a_st = a_first.stat()

    _, st_by, _ = send_mcp_full(mnai_bin, ws, [
        {"jsonrpc": "2.0", "id": 1, "method": "tools/call", "params": {"name": "workspace_stage_edit", "arguments": {
            "dry_run": False,
            "files": [
                {"path": "a_created.txt", "expected_base_sha256": "absent", "content": "brand_new_a\n"},
                {"path": "a_first.txt", "expected_base_sha256": sha_a, "content": "updated_a_v2\n"},
                {"path": "sub/b_second.txt", "expected_base_sha256": sha_b, "content": "updated_b_v2\n"},
            ],
        }}},
    ], extra_args=["--allow-stage"])
    rcpt_rb = parse_mcp_payload(st_by[1])["stage_receipt"]

    # On BSD/macOS, UF_IMMUTABLE on b_second.txt lets Phase 1 read, Step 2a temp creation in writable sub/,
    # Step 2b .mnai-tx journal write, AND Step 2c publish of a_created.txt + a_first.txt succeed, then fails
    # DURING Step 2c RENAME_SWAP of sub/b_second.txt, exercising real post-publish rollback of files #0 and #1!
    post_pub_tested = False
    if hasattr(os, "chflags") and hasattr(stat, "UF_IMMUTABLE"):
        try:
            os.chflags(b_second, stat.UF_IMMUTABLE)
            uchg_ok = True
        except OSError:
            uchg_ok = False
        if uchg_ok:
            try:
                ap_fail = run_cmd([str(mnai_bin), "apply", "--all", "--receipt", rcpt_rb], cwd=ws)
                assert ap_fail.returncode != 0, "apply must fail when file #2 swap hits UF_IMMUTABLE"
                assert a_first.read_text(encoding="utf-8") == "orig_a_v1\n", "file #1 must roll back to exact pre-apply content"
                after_a_st = a_first.stat()
                assert (after_a_st.st_dev, after_a_st.st_ino) == (orig_a_st.st_dev, orig_a_st.st_ino), "file #1 displaced inode must be restored"
                assert not a_created.exists(), "created file #0 must be unlinked on rollback"
                assert b_second.read_text(encoding="utf-8") == "orig_b_v1\n"
                assert not (ws / ".mnai-stage" / ".mnai-tx").exists(), ".mnai-tx journal must be removed after clean rollback"
                assert not [p.name for p in ws.iterdir() if p.name.startswith(".mnai-apply-")]
                assert not [p.name for p in sub_dir.iterdir() if p.name.startswith(".mnai-apply-")]
                post_pub_tested = True
            finally:
                os.chflags(b_second, 0)

    # Read-only parent directory on file #2 (all POSIX platforms): fails cleanly with zero partial edits or leftover .mnai-tx
    if os.name != "nt" and (not hasattr(os, "geteuid") or os.geteuid() != 0):
        os.chmod(sub_dir, 0o555)
        try:
            ap_ro = run_cmd([str(mnai_bin), "apply", "--all"], cwd=ws)
            assert ap_ro.returncode != 0
            assert a_first.read_text(encoding="utf-8") == "orig_a_v1\n"
            assert not a_created.exists()
            assert not (ws / ".mnai-stage" / ".mnai-tx").exists()
            assert not [p.name for p in ws.iterdir() if p.name.startswith(".mnai-apply-")]
        finally:
            os.chmod(sub_dir, 0o755)

    # Once file #2 obstruction is cleared, the intact staged batch applies cleanly
    ap_ok = json.loads(run_cmd([str(mnai_bin), "apply", "--all", "--receipt", rcpt_rb], cwd=ws).stdout.decode("utf-8"))
    assert ap_ok["applied"] is True and ap_ok["applied_count"] == 3
    assert a_created.read_text(encoding="utf-8") == "brand_new_a\n"
    assert a_first.read_text(encoding="utf-8") == "updated_a_v2\n"
    assert b_second.read_text(encoding="utf-8") == "updated_b_v2\n"
    assert not (ws / ".mnai-stage" / ".mnai-tx").exists()

    # Concurrent in-place edit / stale base check on file #2 between stage and apply (same inode r+ write)
    c1 = ws / "c1.txt"
    c2 = ws / "c2.txt"
    c1.write_text("c1_base\n", encoding="utf-8")
    c2.write_text("c2_base_000\n", encoding="utf-8")
    _, c_by, _ = send_mcp_full(mnai_bin, ws, [
        {"jsonrpc": "2.0", "id": 1, "method": "tools/call", "params": {"name": "workspace_stage_edit", "arguments": {
            "dry_run": False,
            "files": [
                {"path": "c1.txt", "content": "c1_staged\n"},
                {"path": "c2.txt", "content": "c2_staged\n"},
            ],
        }}},
    ], extra_args=["--allow-stage"])
    c_rcpt = parse_mcp_payload(c_by[1])["stage_receipt"]
    c2_ino_before = c2.stat().st_ino
    with c2.open("r+", encoding="utf-8") as fh:
        fh.seek(0)
        fh.write("c2_USER_111\n")
        fh.truncate()
    assert c2.stat().st_ino == c2_ino_before
    ap_stale = run_cmd([str(mnai_bin), "apply", "--all", "--receipt", c_rcpt], cwd=ws)
    assert ap_stale.returncode != 0 and "ERR_STALE_REVISION" in ap_stale.stderr.decode("utf-8"), ap_stale.stderr
    assert c1.read_text(encoding="utf-8") == "c1_base\n", "file #1 must remain untouched on file #2 stale revision"
    assert c2.read_text(encoding="utf-8") == "c2_USER_111\n", "concurrent in-place user edit must never be lost"
    assert not (ws / ".mnai-stage" / ".mnai-tx").exists()
    assert run_cmd([str(mnai_bin), "discard", "--all"], cwd=ws).returncode == 0

    # 2. F-P0-03: umask(0o077) honored on newly created files during apply (NOT 0644!)
    if os.name != "nt":
        assert run_cmd([str(mnai_bin), "stage", "umask_new.txt", "private new file\n"], cwd=ws).returncode == 0
        old_umask = os.umask(0o077)
        try:
            ap_um = run_cmd([str(mnai_bin), "apply", "umask_new.txt"], cwd=ws)
        finally:
            os.umask(old_umask)
        assert ap_um.returncode == 0, ap_um.stderr.decode()
        um_mode = stat.S_IMODE((ws / "umask_new.txt").stat().st_mode)
        assert (um_mode & 0o077) == 0 and um_mode != 0o644, f"umask 0077 violated: mode={oct(um_mode)}"

    # 3. F-P1-01: Canonical receipt order [b.txt, a.txt] + strict receipt validation ("absent" & 64-zeros on empty stage)
    (ws / "a.txt").write_text("va0\n", encoding="utf-8")
    (ws / "b.txt").write_text("vb0\n", encoding="utf-8")
    _, ord_by, _ = send_mcp_full(mnai_bin, ws, [
        {"jsonrpc": "2.0", "id": 1, "method": "tools/call", "params": {"name": "workspace_stage_edit", "arguments": {
            "dry_run": False,
            "files": [
                {"path": "b.txt", "content": "vb1\n"},
                {"path": "a.txt", "content": "va1\n"},
            ],
        }}},
    ], extra_args=["--allow-stage"])
    rcpt_stage = parse_mcp_payload(ord_by[1])["stage_receipt"]
    st_ord = json.loads(run_cmd([str(mnai_bin), "stage-status", "--json"], cwd=ws).stdout.decode("utf-8"))
    assert st_ord["stage_receipt"] == rcpt_stage
    assert [f["path"] for f in st_ord["files"]] == ["a.txt", "b.txt"]

    bad_abs_rcpt = run_cmd([str(mnai_bin), "apply", "--all", "--receipt", "absent"], cwd=ws)
    assert bad_abs_rcpt.returncode == 2 and "ERR_ARGS" in bad_abs_rcpt.stderr.decode("utf-8")

    ap_ord = json.loads(run_cmd([str(mnai_bin), "apply", "--all", "--receipt", rcpt_stage], cwd=ws).stdout.decode("utf-8"))
    assert ap_ord["applied"] is True and ap_ord["applied_count"] == 2 and ap_ord["stage_receipt"] == rcpt_stage

    # Stage is now empty: 64-zeros receipt must be rejected, while canonical empty receipt succeeds
    bad_zero_empty = run_cmd([str(mnai_bin), "apply", "--all", "--receipt", "0" * 64], cwd=ws)
    assert bad_zero_empty.returncode != 0 and "ERR_STALE_REVISION" in bad_zero_empty.stderr.decode("utf-8")
    empty_rcpt = hashlib.sha256(b"mnai.stage.receipt.v1\n").hexdigest()
    ok_empty = json.loads(run_cmd([str(mnai_bin), "apply", "--all", "--receipt", empty_rcpt], cwd=ws).stdout.decode("utf-8"))
    assert ok_empty["applied"] is True and ok_empty["applied_count"] == 0

    # 4. F-P1-02: Hardlinked live target reported as CONFLICT_HARDLINK in stage-status and rejected by apply
    hl_live = ws / "hl_live.txt"
    hl_alias = ws / "hl_alias.txt"
    hl_live.write_text("hl_v0\n", encoding="utf-8")
    assert run_cmd([str(mnai_bin), "stage", "hl_live.txt", "hl_v1\n"], cwd=ws).returncode == 0
    os.link(hl_live, hl_alias)
    try:
        st_hl = json.loads(run_cmd([str(mnai_bin), "stage-status", "--json"], cwd=ws).stdout.decode("utf-8"))
        assert st_hl["conflict_count"] == 1 and st_hl["clean_count"] == 0 and "stage_receipt" not in st_hl, st_hl
        assert st_hl["files"][0]["state"] == "CONFLICT_HARDLINK", st_hl
        ap_hl = run_cmd([str(mnai_bin), "apply", "hl_live.txt"], cwd=ws)
        assert ap_hl.returncode != 0 and hl_live.read_text(encoding="utf-8") == "hl_v0\n"
    finally:
        hl_alias.unlink(missing_ok=True)
    assert run_cmd([str(mnai_bin), "discard", "--all"], cwd=ws).returncode == 0

    # 5. F-P1-03: Historical binding retirement allows restaging identical content after apply + live edit
    ret = ws / "retire.txt"
    ret.write_text("base_initial\n", encoding="utf-8")
    assert run_cmd([str(mnai_bin), "stage", "retire.txt", "identical_prop\n"], cwd=ws).returncode == 0
    assert run_cmd([str(mnai_bin), "apply", "retire.txt"], cwd=ws).returncode == 0
    assert ret.read_text(encoding="utf-8") == "identical_prop\n"
    ret.write_text("newer_live_edit\n", encoding="utf-8")
    newer_sha = hashlib.sha256(ret.read_bytes()).hexdigest()
    restg = run_cmd([str(mnai_bin), "stage", "retire.txt", "identical_prop\n"], cwd=ws)
    assert restg.returncode == 0, f"stale historical binding blocked restage: {restg.stderr.decode()}"
    st_ret = json.loads(run_cmd([str(mnai_bin), "stage-status", "--json"], cwd=ws).stdout.decode("utf-8"))
    assert st_ret["files"][0]["state"] == "CLEAN" and st_ret["files"][0]["base_sha256"] == newer_sha
    assert run_cmd([str(mnai_bin), "apply", "retire.txt"], cwd=ws).returncode == 0
    assert ret.read_text(encoding="utf-8") == "identical_prop\n"

    # 6. F-P1-04: Corrupt stage leaf in .mnai-stage/ surfaced safely without echoing unsafe bytes and rejected by apply --all
    (ws / "good_stg.txt").write_text("g0\n", encoding="utf-8")
    assert run_cmd([str(mnai_bin), "stage", "good_stg.txt", "g1\n"], cwd=ws).returncode == 0
    bad_leaf_1 = ws / ".mnai-stage" / "s_%zz_UNSAFE_CORRUPT_LEAF_SENTINEL.stg"
    bad_leaf_2 = ws / ".mnai-stage" / "s_..%2fUNSAFE_CORRUPT_LEAF_SENTINEL.stg"
    bad_leaf_1.write_text("corrupt1\n", encoding="utf-8")
    bad_leaf_2.write_text("corrupt2\n", encoding="utf-8")
    try:
        st_cor = run_cmd([str(mnai_bin), "stage-status", "--json"], cwd=ws)
        assert st_cor.returncode == 0
        st_cor_txt = st_cor.stdout.decode("utf-8")
        assert "UNSAFE_CORRUPT_LEAF_SENTINEL" not in st_cor_txt and "UNSAFE_CORRUPT_LEAF_SENTINEL" not in st_cor.stderr.decode("utf-8")
        st_cor_obj = json.loads(st_cor_txt)
        assert st_cor_obj["corrupt_count"] == 2 and st_cor_obj["conflict_count"] == 2 and "stage_receipt" not in st_cor_obj
        cor_entries = [f for f in st_cor_obj["files"] if f["state"] == "CORRUPT_LEAF"]
        assert len(cor_entries) == 2 and all(e["path"] == "[CORRUPT_STAGE_ENTRY]" and e["corrupt_leaf"] is True for e in cor_entries)
        ap_cor = run_cmd([str(mnai_bin), "apply", "--all"], cwd=ws)
        assert ap_cor.returncode != 0 and "ERR_INVALID_PROPOSAL" in ap_cor.stderr.decode("utf-8")
        assert "UNSAFE_CORRUPT_LEAF_SENTINEL" not in ap_cor.stderr.decode("utf-8")
        assert (ws / "good_stg.txt").read_text(encoding="utf-8") == "g0\n"
    finally:
        bad_leaf_1.unlink(missing_ok=True)
        bad_leaf_2.unlink(missing_ok=True)
    assert run_cmd([str(mnai_bin), "discard", "--all"], cwd=ws).returncode == 0

    return f"post_pub_rollback={'uchg+ro' if post_pub_tested else 'ro'}/stale_inplace/umask077/canonical_rcpt/hardlink/retire/corrupt_leaf=ok"


def check_16_v050_c17_open_pem_and_sha256_oracles(mnai_bin, ws):
    # 1. F-P0-04: Unclosed PEM span in JSON & JSONL redacts subsequent keys AND JNUM/JBOOL/JNULL values in read & query
    pem_open = "-----BE" + "GIN " + "PRIV" + "ATE KEY-----"
    (ws / "open_pem.json").write_text(
        json.dumps([
            {
                "pub_ok": "visible_before",
                "typed_arr": ["pre_elem", pem_open, 55667788, True, None],
                "secret_num_key": 987654321,
                "secret_bool_key": True,
                "secret_null_key": None,
                "secret_obj_key": {"deep_secret_key": 424242},
            }
        ]),
        encoding="utf-8",
    )
    (ws / "open_pem.jsonl").write_text(
        '{"pub": "row1_ok", "k_open": "' + pem_open + '", "k_num": 135792468, "k_bool": true, "k_null": null}\n'
        '{"row2_k": "ROW2_SECRET_VAL", "row2_num": 246813579, "row2_bool": false, "row2_null": null}\n',
        encoding="utf-8",
    )
    forbidden_pem_tokens = (
        "secret_num_key", "secret_bool_key", "secret_null_key", "secret_obj_key", "deep_secret_key",
        "55667788", "987654321", "424242",
        "k_num", "k_bool", "k_null", "135792468",
        "row2_k", "ROW2_SECRET_VAL", "row2_num", "246813579", "row2_bool", "row2_null",
    )
    for fname in ("open_pem.json", "open_pem.jsonl"):
        rd = json.loads(run_cmd([str(mnai_bin), "read", fname], cwd=ws).stdout.decode("utf-8"))
        assert rd["redacted"] is True and rd["sha256"] == "[REDACTED]" and "pem_private_key" in rd["secret_kinds"], rd
        rd_dump = json.dumps(rd)
        for tok in forbidden_pem_tokens:
            assert tok not in rd_dump, f"read leaked {tok!r} on {fname}: {rd_dump}"

    _, pem_by, _ = send_mcp_full(mnai_bin, ws, [
        {"jsonrpc": "2.0", "id": 1, "method": "tools/call", "params": {"name": "workspace_query", "arguments": {"path": "open_pem.json", "include_meta": True}}},
        {"jsonrpc": "2.0", "id": 2, "method": "tools/call", "params": {"name": "workspace_query", "arguments": {
            "path": "open_pem.json",
            "select": ["pub_ok", "typed_arr.2", "typed_arr.3", "typed_arr.4", "secret_num_key", "secret_bool_key", "secret_null_key", "secret_obj_key.deep_secret_key"],
            "include_meta": True,
        }}},
        {"jsonrpc": "2.0", "id": 3, "method": "tools/call", "params": {"name": "workspace_query", "arguments": {
            "path": "open_pem.json",
            "filters": [{"field": "secret_num_key", "op": "num_eq", "value": 987654321}],
            "count_only": True,
        }}},
        {"jsonrpc": "2.0", "id": 4, "method": "tools/call", "params": {"name": "workspace_query", "arguments": {
            "path": "open_pem.json",
            "filters": [{"field": "typed_arr.2", "op": "num_eq", "value": 55667788}],
            "count_only": True,
        }}},
        {"jsonrpc": "2.0", "id": 5, "method": "tools/call", "params": {"name": "workspace_query", "arguments": {
            "path": "open_pem.json",
            "filters": [{"field": "typed_arr.4", "op": "is_null"}],
            "count_only": True,
        }}},
        {"jsonrpc": "2.0", "id": 6, "method": "tools/call", "params": {"name": "workspace_query", "arguments": {
            "path": "open_pem.json", "schema_only": True,
        }}},
        {"jsonrpc": "2.0", "id": 7, "method": "tools/call", "params": {"name": "workspace_query", "arguments": {"path": "open_pem.jsonl", "include_meta": True}}},
        {"jsonrpc": "2.0", "id": 8, "method": "tools/call", "params": {"name": "workspace_query", "arguments": {
            "path": "open_pem.jsonl",
            "filters": [{"field": "row2_num", "op": "num_eq", "value": 246813579}],
            "count_only": True,
        }}},
    ], extra_args=["--read-only"])

    qp1 = parse_mcp_payload(pem_by[1])
    assert qp1["redacted"] is True and qp1["sha256"] == "[REDACTED]"
    assert qp1["rows"][0] == {
        "pub_ok": "visible_before",
        "typed_arr": ["pre_elem", "[REDACTED]", "[REDACTED]", "[REDACTED]", "[REDACTED]"],
        "[REDACTED]": "[REDACTED]",
    }, qp1
    qp2 = parse_mcp_payload(pem_by[2])
    assert qp2["sha256"] == "[REDACTED]"
    assert qp2["rows"][0]["typed_arr.2"] == "[REDACTED]"
    assert qp2["rows"][0]["typed_arr.3"] == "[REDACTED]"
    assert qp2["rows"][0]["typed_arr.4"] == "[REDACTED]"
    assert qp2["rows"][0]["secret_num_key"] is None and qp2["rows"][0]["secret_bool_key"] is None
    assert parse_mcp_payload(pem_by[3])["matched_rows"] == 0
    assert parse_mcp_payload(pem_by[4])["matched_rows"] == 0
    assert parse_mcp_payload(pem_by[5])["matched_rows"] == 0
    qp6 = parse_mcp_payload(pem_by[6])
    assert qp6["sha256"] == "[REDACTED]"
    for tok in forbidden_pem_tokens:
        assert tok not in json.dumps(qp1) and tok not in json.dumps(qp6)
    qp7 = parse_mcp_payload(pem_by[7])
    assert qp7["redacted"] is True and qp7["sha256"] == "[REDACTED]"
    for tok in forbidden_pem_tokens:
        assert tok not in json.dumps(qp7), f"JSONL query leaked {tok!r}: {qp7}"
    assert parse_mcp_payload(pem_by[8])["matched_rows"] == 0

    # 2. F-P0-05: Closed sha256 content-hash oracles across all 5 tools (read, search, query, diagnostics, sanitizer)
    gh_a = "gh" + "p_oracleSecretAlpha111111"
    gh_b = "gh" + "p_oracleSecretOmega999999999999"

    # (a) Ranged read (lines 1-2 of a 10-line file with secret on line 10) -> sha256 == "[REDACTED]"
    ranged_p = ws / "ranged_sec.txt"
    ranged_p.write_text(
        "".join(f"clean line {i}\n" for i in range(1, 10)) + f"secret_tail={gh_a}\n",
        encoding="utf-8",
    )
    ranged_raw_sha = hashlib.sha256(ranged_p.read_bytes()).hexdigest()
    rd_rng = json.loads(run_cmd([str(mnai_bin), "read", "ranged_sec.txt", "--start-line", "1", "--end-line", "2"], cwd=ws).stdout.decode("utf-8"))
    assert rd_rng["sha256"] == "[REDACTED]" and ranged_raw_sha not in json.dumps(rd_rng), rd_rng

    # (b) Search on secret-bearing file -> hit sha256 == "[REDACTED]" AND snapshot hash / cursor does not leak raw digest
    sdir_a = ws / "sdir_a"
    sdir_b = ws / "sdir_b"
    sdir_a.mkdir()
    sdir_b.mkdir()
    hit_prefix = "".join(f"SNAP_HIT_{i:03d}\n" for i in range(1, 71))
    (sdir_a / "target.txt").write_text(hit_prefix + f"tok={gh_a}\n", encoding="utf-8")
    (sdir_b / "target.txt").write_text(hit_prefix + f"tok={gh_b}\n", encoding="utf-8")
    raw_sa = hashlib.sha256((sdir_a / "target.txt").read_bytes()).hexdigest()
    sr_full = json.loads(run_cmd([str(mnai_bin), "search", "SNAP_HIT_001", "target.txt", "--verbose"], cwd=sdir_a).stdout.decode("utf-8"))
    assert sr_full["hits"][0]["sha256"] == "[REDACTED]" and raw_sa not in json.dumps(sr_full), sr_full
    sr_ca = json.loads(run_cmd([str(mnai_bin), "search", "SNAP_HIT_", "target.txt", "--compact"], cwd=sdir_a).stdout.decode("utf-8"))
    sr_cb = json.loads(run_cmd([str(mnai_bin), "search", "SNAP_HIT_", "target.txt", "--compact"], cwd=sdir_b).stdout.decode("utf-8"))
    assert sr_ca["next_cursor"] and sr_ca["next_cursor"] == sr_cb["next_cursor"], (
        f"search cursor/snapshot leaked raw secret digest: {sr_ca['next_cursor']} vs {sr_cb['next_cursor']}"
    )

    # (c) Query with unselected JSON sibling secret AND CSV has_header=true + custom headers skipping secret header
    unsel_p = ws / "unselected_sibling.json"
    unsel_p.write_text(json.dumps({"sibling_secret": gh_a, "rows": [{"pub": "clean_val"}]}), encoding="utf-8")
    unsel_sha = hashlib.sha256(unsel_p.read_bytes()).hexdigest()
    skip_csv_p = ws / "skipped_hdr.csv"
    skip_csv_p.write_text(f"id,{gh_a}\n1,clean_cell\n", encoding="utf-8")
    skip_csv_sha = hashlib.sha256(skip_csv_p.read_bytes()).hexdigest()

    # (d) Diagnostics on file with secret beyond line 65,536 -> sha256 == "[REDACTED]"
    diag_beyond_p = ws / "beyond_65536.log"
    with diag_beyond_p.open("w", encoding="utf-8") as fh:
        fh.write("src/app.c:4:2: warning: unused variable 'k' [-Wunused-variable]\n")
        fh.write("plain build output\n" * 65536)
        fh.write(f"tail_leak={gh_a}\n")
    diag_beyond_sha = hashlib.sha256(diag_beyond_p.read_bytes()).hexdigest()

    # (e) Sanitizer on file with secret on a stripped noise line -> sha256 == "[REDACTED]"
    san_noise_p = ws / "san_noise.log"
    san_noise_p.write_text(
        "==77==ERROR: AddressSanitizer: heap-use-after-free on address 0x6020\n"
        "READ of size 4 at 0x6020 thread T0\n"
        "    #0 0x401111 in run_op /ci/src/op.c:12:3\n"
        "Shadow bytes around the buggy address:\n"
        f"  0x0c047fff8000: fa fa {gh_a}\n"
        "SUMMARY: AddressSanitizer: heap-use-after-free /ci/src/op.c:12 in run_op\n",
        encoding="utf-8",
    )
    san_noise_sha = hashlib.sha256(san_noise_p.read_bytes()).hexdigest()

    _, ora_by, _ = send_mcp_full(mnai_bin, ws, [
        {"jsonrpc": "2.0", "id": 1, "method": "tools/call", "params": {"name": "workspace_read", "arguments": {
            "path": "ranged_sec.txt", "start_line": 1, "end_line": 2,
        }}},
        {"jsonrpc": "2.0", "id": 2, "method": "tools/call", "params": {"name": "workspace_query", "arguments": {
            "path": "unselected_sibling.json", "array_path": "rows", "select": ["pub"], "include_meta": True,
        }}},
        {"jsonrpc": "2.0", "id": 3, "method": "tools/call", "params": {"name": "workspace_query", "arguments": {
            "path": "skipped_hdr.csv", "has_header": True, "headers": ["c1", "c2"], "include_meta": True,
        }}},
        {"jsonrpc": "2.0", "id": 4, "method": "tools/call", "params": {"name": "workspace_diagnostics", "arguments": {
            "path": "beyond_65536.log", "include_breakdowns": True,
        }}},
        {"jsonrpc": "2.0", "id": 5, "method": "tools/call", "params": {"name": "workspace_sanitizer", "arguments": {
            "path": "san_noise.log",
        }}},
    ], extra_args=["--read-only"])

    o1 = parse_mcp_payload(ora_by[1])
    o2 = parse_mcp_payload(ora_by[2])
    o3 = parse_mcp_payload(ora_by[3])
    o4 = parse_mcp_payload(ora_by[4])
    o5 = parse_mcp_payload(ora_by[5])
    assert o1["sha256"] == "[REDACTED]" and ranged_raw_sha not in json.dumps(o1)
    assert o2["sha256"] == "[REDACTED]" and unsel_sha not in json.dumps(o2) and gh_a not in json.dumps(o2)
    assert o3["sha256"] == "[REDACTED]" and skip_csv_sha not in json.dumps(o3) and gh_a not in json.dumps(o3)
    assert o4["sha256"] == "[REDACTED]" and o4["truncated_lines"] is True and diag_beyond_sha not in json.dumps(o4)
    assert o5["sha256"] == "[REDACTED]" and san_noise_sha not in json.dumps(o5) and gh_a not in json.dumps(o5)

    return "open_pem_keys_and_typed_scalars=closed sha256_oracles_5_tools_plus_snapshot=closed"


def check_17_v050_c17_hook_complete_hardening(mnai_bin, ws):
    work = ws / "work"
    work.mkdir()
    (work / "ok.c").write_text("int main(void) { return 0; }\n", encoding="utf-8")
    (work / ".env").write_text("SECRET=1\n", encoding="utf-8")
    if os.name != "nt":
        os.symlink("/etc/passwd", work / "escape_link")
    ws_s = str(work)

    def eval_agy(flags, payload, env=None):
        r = run_cmd([str(mnai_bin), "hook", *flags], cwd=work, stdin_data=json.dumps(payload).encode("utf-8"), env=env)
        assert r.returncode == 0, f"agy hook exited non-zero: {flags} rc={r.returncode}"
        obj = json.loads(r.stdout.decode("utf-8"))
        assert "decision" in obj and "reason" in obj and isinstance(obj["reason"], str) and len(obj["reason"]) > 0, obj
        return obj

    def eval_claude(flags, payload):
        r = run_cmd([str(mnai_bin), "hook", *flags], cwd=work, stdin_data=json.dumps(payload).encode("utf-8"))
        assert r.returncode == 0
        return json.loads(r.stdout.decode("utf-8"))

    # 1. read_many_files({"paths": [".env"]}) and list_directory({"dir_path": "/etc"}) -> DENY in --guard-only and --reroute
    for mode_flag in ("--guard-only", "--reroute"):
        o_rmf = eval_agy(["--agy", mode_flag], {"cwd": ws_s, "toolCall": {"name": "read_many_files", "args": {"paths": [".env"]}}})
        assert o_rmf["decision"] == "deny" and o_rmf["reason"].startswith("mnai hook:"), o_rmf
        o_ld = eval_agy(["--agy", mode_flag], {"cwd": ws_s, "toolCall": {"name": "list_directory", "args": {"dir_path": "/etc"}}})
        assert o_ld["decision"] == "deny" and o_ld["reason"].startswith("mnai hook:"), o_ld

        c_rmf = eval_claude(["--claude", mode_flag], {"cwd": ws_s, "tool_name": "read_many_files", "tool_input": {"paths": [".env"]}})
        assert c_rmf["hookSpecificOutput"]["permissionDecision"] == "deny"
        assert c_rmf["hookSpecificOutput"]["permissionDecisionReason"].startswith("mnai hook:")
        c_ld = eval_claude(["--claude", mode_flag], {"cwd": ws_s, "tool_name": "list_directory", "tool_input": {"dir_path": "/etc"}})
        assert c_ld["hookSpecificOutput"]["permissionDecision"] == "deny"
        assert c_ld["hookSpecificOutput"]["permissionDecisionReason"].startswith("mnai hook:")

    # 2. In-cwd symlink pointing outside workspace (escape_link -> /etc/passwd) -> DENY in both --guard-only and --reroute
    if os.name != "nt":
        for mode_flag in ("--guard-only", "--reroute"):
            for p_arg in ("escape_link", f"{ws_s}/escape_link"):
                o_sym = eval_agy(["--agy", mode_flag], {"cwd": ws_s, "toolCall": {"name": "read_file", "args": {"Path": p_arg}}})
                assert o_sym["decision"] == "deny" and o_sym["reason"].startswith("mnai hook:"), o_sym
                c_sym = eval_claude(["--claude", mode_flag], {"cwd": ws_s, "tool_name": "Read", "tool_input": {"file_path": p_arg}})
                assert c_sym["hookSpecificOutput"]["permissionDecision"] == "deny"
            o_sh_sym = eval_agy(["--agy", mode_flag], {"cwd": ws_s, "toolCall": {"name": "run_command", "args": {"CommandLine": "cat escape_link"}}})
            assert o_sh_sym["decision"] == "deny" and o_sh_sym["reason"].startswith("mnai hook:")
            o_unrerouted_sym = eval_agy(["--agy", mode_flag], {"cwd": ws_s, "toolCall": {"name": "custom_reader", "args": {"Path": "escape_link"}}})
            assert o_unrerouted_sym["decision"] == "deny" and "symlink" in o_unrerouted_sym["reason"]

    # 3. Recognized native tools (Read, read_file, Bash, run_shell_command) with missing/wrong-typed args -> DENY fail-closed
    for mode_flag in ("--guard-only", "--reroute"):
        for bad_agy_tc in (
            {"name": "read_file"},
            {"name": "read_file", "args": "not_an_obj"},
            {"name": "read_file", "args": {}},
            {"name": "read_file", "args": {"Path": 123}},
            {"name": "run_shell_command"},
            {"name": "run_shell_command", "args": []},
            {"name": "run_shell_command", "args": {}},
            {"name": "run_shell_command", "args": {"command": 99}},
        ):
            o_bad = eval_agy(["--agy", mode_flag], {"cwd": ws_s, "toolCall": bad_agy_tc})
            assert o_bad["decision"] == "deny" and o_bad["reason"].startswith("mnai hook:"), (mode_flag, bad_agy_tc, o_bad)

        for tname, bad_in in (
            ("Read", None),
            ("Read", "bad"),
            ("Read", {}),
            ("Read", {"file_path": ["a"]}),
            ("Bash", None),
            ("Bash", 123),
            ("Bash", {}),
            ("Bash", {"command": ""}),
            ("Bash", {"command": False}),
            ("run_shell_command", {}),
            ("run_shell_command", {"command": 42}),
        ):
            pay = {"cwd": ws_s, "tool_name": tname}
            if bad_in is not None:
                pay["tool_input"] = bad_in
            c_bad = eval_claude(["--claude", mode_flag], pay)
            assert c_bad["hookSpecificOutput"]["permissionDecision"] == "deny", (mode_flag, pay, c_bad)

    # 4. --agy with invalid/conflicting CLI flags -> exit 0 with JSON {"decision":"deny","reason":...} on stdout
    for bad_cli in (
        ["hook", "--agy"],
        ["hook", "--agy", "--guard-only", "--reroute"],
        ["hook", "--agy", "--claude", "--guard-only"],
        ["hook", "--unknown-flag", "--agy"],
    ):
        r_cli = run_cmd([str(mnai_bin), *bad_cli], cwd=work, stdin_data=b"{}")
        assert r_cli.returncode == 0, f"{bad_cli} exited {r_cli.returncode}"
        cli_obj = json.loads(r_cli.stdout.decode("utf-8"))
        assert cli_obj["decision"] == "deny" and cli_obj["reason"].startswith("mnai hook:"), cli_obj

    # 5. --agy allow emits "reason" field; --reroute denial reason starts with "mnai hook:"
    o_allow = eval_agy(["--agy", "--guard-only"], {"cwd": ws_s, "toolCall": {"name": "read_file", "args": {"Path": f"{ws_s}/ok.c"}}})
    assert o_allow["decision"] == "allow" and o_allow["reason"] == "mnai hook: allowed"
    o_rr_deny = eval_agy(["--agy", "--reroute"], {"cwd": ws_s, "toolCall": {"name": "read_file", "args": {"Path": f"{ws_s}/ok.c"}}})
    assert o_rr_deny["decision"] == "deny" and o_rr_deny["reason"].startswith("mnai hook:")
    c_rr_deny = eval_claude(["--claude", "--reroute"], {"cwd": ws_s, "tool_name": "Read", "tool_input": {"file_path": f"{ws_s}/ok.c"}})
    assert c_rr_deny["hookSpecificOutput"]["permissionDecision"] == "deny"
    assert c_rr_deny["hookSpecificOutput"]["permissionDecisionReason"].startswith("mnai hook:")

    # 6. --agy allows read_file on <HOME>/.gemini/antigravity/mcp/mnai/workspace_read.json while denying symlinks/traversal
    fake_home = ws / "fake_home"
    schema_dir = fake_home / ".gemini" / "antigravity" / "mcp" / "mnai"
    schema_dir.mkdir(parents=True)
    schema_ok = schema_dir / "workspace_read.json"
    schema_ok.write_text('{"name":"workspace_read"}\n', encoding="utf-8")
    sub_env = dict(os.environ, HOME=str(fake_home), USERPROFILE=str(fake_home))

    for mode_flag in ("--guard-only", "--reroute"):
        o_sch = eval_agy(["--agy", mode_flag], {"cwd": ws_s, "toolCall": {"name": "read_file", "args": {"Path": str(schema_ok)}}}, env=sub_env)
        assert o_sch["decision"] == "allow" and o_sch["reason"] == "mnai hook: allowed", (mode_flag, o_sch)

        for bad_sch in (
            f"{fake_home}/.gemini/antigravity/mcp/mnai/../../evil.json",
            f"{fake_home}/.gemini/antigravity/mcp/other_server/workspace_read.json",
            f"{fake_home}/.gemini/antigravity/mcp/mnai/sub/workspace_read.json",
            f"{fake_home}/.gemini/antigravity/mcp/mnai/workspace_read.txt",
            f"{fake_home}/.gemini/antigravity/mcp/mnai/id_rsa.json",
        ):
            o_bsch = eval_agy(["--agy", mode_flag], {"cwd": ws_s, "toolCall": {"name": "read_file", "args": {"Path": bad_sch}}}, env=sub_env)
            assert o_bsch["decision"] == "deny", (mode_flag, bad_sch, o_bsch)

    if os.name != "nt":
        sym_leaf = schema_dir / "sym_schema.json"
        os.symlink("/etc/passwd", sym_leaf)
        sym_srv_dir = fake_home / ".gemini" / "antigravity" / "mcp" / "mnai_mnai"
        os.symlink("/etc", sym_srv_dir)
        for mode_flag in ("--guard-only", "--reroute"):
            o_sl = eval_agy(["--agy", mode_flag], {"cwd": ws_s, "toolCall": {"name": "read_file", "args": {"Path": str(sym_leaf)}}}, env=sub_env)
            assert o_sl["decision"] == "deny", o_sl
            o_sd = eval_agy(["--agy", mode_flag], {"cwd": ws_s, "toolCall": {"name": "read_file", "args": {"Path": f"{sym_srv_dir}/passwd.json"}}}, env=sub_env)
            assert o_sd["decision"] == "deny", o_sd

    # 7. Single-underscore mnai_mnai_workspace_read / mcp_mnai_mnai_workspace_read and call_mcp_tool ServerName:"mnai" -> ALLOW
    for mode_flag in ("--guard-only", "--reroute"):
        for allowed_tc in (
            {"name": "mnai_mnai_workspace_read", "args": {"path": "ok.c"}},
            {"name": "mcp_mnai_mnai_workspace_read", "args": {"path": "ok.c"}},
            {"name": "mnai_workspace_read", "args": {"path": "ok.c"}},
            {"name": "mcp_mnai_workspace_read", "args": {"path": "ok.c"}},
            {"name": "call_mcp_tool", "args": {"ServerName": "mnai", "ToolName": "workspace_read"}},
            {"name": "call_mcp_tool", "args": {"server_name": "mnai_mnai", "tool_name": "workspace_search"}},
        ):
            o_mcp = eval_agy(["--agy", mode_flag], {"cwd": ws_s, "toolCall": allowed_tc})
            assert o_mcp["decision"] == "allow" and o_mcp["reason"] == "mnai hook: allowed", (mode_flag, allowed_tc, o_mcp)

    return "hook_rmf_listdir_symlink_failclosed=ok agy_badflags_exit0=ok schema_nofollow=ok single_underscore_and_call_mcp=ok"


def check_18_v050_c17_query_topk_ub_i64_and_combined_sort(mnai_bin, ws):
    # 1. F-P0-07: Mixed numeric + non-numeric keys ("2", "10", "1x", "0", "9") sorted cleanly under numeric & non-numeric
    (ws / "mixed_order.json").write_text(
        json.dumps([
            {"k": "2"},
            {"k": "10"},
            {"k": "1x"},
            {"k": "0"},
            {"k": "9"},
        ]),
        encoding="utf-8",
    )
    cli_num_asc = json.loads(run_cmd([str(mnai_bin), "query", "mixed_order.json", "--order-by", "k asc"], cwd=ws).stdout.decode("utf-8"))
    assert [r["k"] for r in cli_num_asc["rows"]] == ["0", "2", "9", "10", "1x"], cli_num_asc
    cli_num_desc = json.loads(run_cmd([str(mnai_bin), "query", "mixed_order.json", "--order-by", "k desc"], cwd=ws).stdout.decode("utf-8"))
    assert [r["k"] for r in cli_num_desc["rows"]] == ["10", "9", "2", "0", "1x"], cli_num_desc

    # 2. F-P0-08: --array-path pointing to scalar value (pre-free tgt != NULL) & 1e308 + 1e308 overflow without UB
    (ws / "scalar_ap.json").write_text(json.dumps({"scalar_str": "hello", "nested": {"num": 7}, "arr": [{"a": 1}]}), encoding="utf-8")
    q_ap_scalar = json.loads(run_cmd([str(mnai_bin), "query", "scalar_ap.json", "--array-path", "scalar_str"], cwd=ws).stdout.decode("utf-8"))
    assert q_ap_scalar["status"] == "abstain" and q_ap_scalar["reason"] == "array_path is not a JSON array", q_ap_scalar
    q_ap_num = json.loads(run_cmd([str(mnai_bin), "query", "scalar_ap.json", "--array-path", "nested.num"], cwd=ws).stdout.decode("utf-8"))
    assert q_ap_num["status"] == "abstain" and q_ap_num["reason"] == "array_path is not a JSON array", q_ap_num
    q_ap_miss = json.loads(run_cmd([str(mnai_bin), "query", "scalar_ap.json", "--array-path", "nested.nope"], cwd=ws).stdout.decode("utf-8"))
    assert q_ap_miss["status"] == "abstain" and q_ap_miss["reason"] == "array_path not found in JSON", q_ap_miss

    (ws / "dbl_overflow.json").write_text('[{"g":"a","v":1e308},{"g":"a","v":1e308}]\n', encoding="utf-8")

    # 3. F-P1-08: Exact i64 min/max/sum (>2^53), typed count_distinct ("1" vs 1), group pagination offset & limit=0
    (ws / "large_i64.json").write_text(
        '[{"g":"x","n":9007199254740993},{"g":"x","n":9007199254740995}]\n',
        encoding="utf-8",
    )
    (ws / "typed_cd.json").write_text(
        json.dumps([{"v": "1"}, {"v": 1}, {"v": "true"}, {"v": True}]),
        encoding="utf-8",
    )
    (ws / "grp_rows.csv").write_text(
        "grp,score\n"
        "g_a,10\n"
        "g_b,40\n"
        "g_a,30\n"
        "g_c,25\n"
        "g_a,20\n"
        "g_b,5\n"
        "g_d,15\n"
        "g_c,35\n"
        "g_b,12\n"
        "g_a,2\n",
        encoding="utf-8",
    )

    _, q_by, _ = send_mcp_full(mnai_bin, ws, [
        {"jsonrpc": "2.0", "id": 1, "method": "tools/call", "params": {"name": "workspace_query", "arguments": {
            "path": "mixed_order.json",
            "order_by": {"field": "k", "dir": "asc", "numeric": False},
        }}},
        {"jsonrpc": "2.0", "id": 2, "method": "tools/call", "params": {"name": "workspace_query", "arguments": {
            "path": "mixed_order.json",
            "order_by": {"field": "k", "dir": "desc", "numeric": False},
        }}},
        {"jsonrpc": "2.0", "id": 3, "method": "tools/call", "params": {"name": "workspace_query", "arguments": {
            "path": "dbl_overflow.json",
            "group_by": ["g"],
            "aggregates": ["min(v)", "max(v)", "sum(v)", "avg(v)"],
        }}},
        {"jsonrpc": "2.0", "id": 4, "method": "tools/call", "params": {"name": "workspace_query", "arguments": {
            "path": "large_i64.json",
            "group_by": ["g"],
            "aggregates": ["min(n)", "max(n)", "sum(n)"],
        }}},
        {"jsonrpc": "2.0", "id": 5, "method": "tools/call", "params": {"name": "workspace_query", "arguments": {
            "path": "typed_cd.json",
            "aggregates": ["count_distinct(v)"],
        }}},
        # Group pagination: g_a=4, g_b=3, g_c=2, g_d=1 -> offset=1, limit=2 => [g_b, g_c]
        {"jsonrpc": "2.0", "id": 6, "method": "tools/call", "params": {"name": "workspace_query", "arguments": {
            "path": "grp_rows.csv",
            "group_by": ["grp"],
            "order_by": "count desc",
            "offset": 1,
            "limit": 2,
            "count_only": True,
        }}},
        # Group pagination: explicit limit=0 => 0 groups and 0 rows
        {"jsonrpc": "2.0", "id": 7, "method": "tools/call", "params": {"name": "workspace_query", "arguments": {
            "path": "grp_rows.csv",
            "group_by": ["grp"],
            "order_by": "count desc",
            "limit": 0,
            "include_rows": True,
        }}},
        # F-P2-01: Combined row + group sort (include_rows=True, group_by=["grp"], order_by row field "score desc")
        {"jsonrpc": "2.0", "id": 8, "method": "tools/call", "params": {"name": "workspace_query", "arguments": {
            "path": "grp_rows.csv",
            "group_by": ["grp"],
            "order_by": "score desc",
            "limit": 3,
            "include_rows": True,
        }}},
    ], extra_args=["--read-only"])

    assert [r["k"] for r in parse_mcp_payload(q_by[1])["rows"]] == ["0", "10", "1x", "2", "9"]
    assert [r["k"] for r in parse_mcp_payload(q_by[2])["rows"]] == ["9", "2", "1x", "10", "0"]

    ov_res = parse_mcp_payload(q_by[3])
    assert ov_res["aggregates"]["min(v)"] == 1e308 and ov_res["aggregates"]["max(v)"] == 1e308
    assert ov_res["aggregates"]["sum(v)"] is None and ov_res["aggregates"]["avg(v)"] is None
    assert ov_res["groups_sorted"]["g"][0]["min(v)"] == 1e308 and ov_res["groups_sorted"]["g"][0]["sum(v)"] is None

    i64_res = parse_mcp_payload(q_by[4])
    assert i64_res["aggregates"]["min(n)"] == 9007199254740993
    assert i64_res["aggregates"]["max(n)"] == 9007199254740995
    assert i64_res["aggregates"]["sum(n)"] == 18014398509481988
    g0 = i64_res["groups_sorted"]["g"][0]
    assert g0["min(n)"] == 9007199254740993 and g0["max(n)"] == 9007199254740995 and g0["sum(n)"] == 18014398509481988

    cd_res = parse_mcp_payload(q_by[5])
    assert cd_res["aggregates"]["count_distinct(v)"] == 4, cd_res

    gp_off = parse_mcp_payload(q_by[6])
    assert [g["key"] for g in gp_off["groups_sorted"]["grp"]] == ["g_b", "g_c"], gp_off

    gp_zero = parse_mcp_payload(q_by[7])
    assert gp_zero["groups_sorted"]["grp"] == [] and gp_zero["rows"] == [], gp_zero

    comb = parse_mcp_payload(q_by[8])
    assert [r["score"] for r in comb["rows"]] == ["40", "35", "30"], comb
    assert [g["key"] for g in comb["groups_sorted"]["grp"]] == ["g_a", "g_b", "g_c"], comb

    return "topk_mixed_keys=ok scalar_array_path=ok dbl_overflow_no_ub=ok exact_i64_sum=ok typed_cd=ok grp_page_and_combined_sort=ok"


def check_19_v050_c17_batch_policy_regex_utf8_diag_and_cli_only_mcp(mnai_bin, ws):
    (ws / "ok.txt").write_text("alpha\n", encoding="utf-8")
    (ws / "ok.csv").write_text("k,v\na,1\n", encoding="utf-8")
    (ws / ".env").write_text("SECRET=1\n", encoding="utf-8")
    (ws / "adir").mkdir()
    has_sym = False
    has_fifo = False
    if os.name != "nt":
        os.symlink("/etc/passwd", ws / "escape_sym.txt")
        has_sym = True
        if hasattr(os, "mkfifo"):
            os.mkfifo(ws / "inner_fifo.txt")
            has_fifo = True

    # 1. F-P1-05: Mixed batch with symlink/non-regular policy deny -> -32001 DENY (NOT NOT_FOUND),
    # and all-secret + missing-path query batch -> -32001 DENY
    pol_reqs = [
        {"jsonrpc": "2.0", "id": 1, "method": "tools/call", "params": {"name": "workspace_read", "arguments": {
            "reads": [{"id": "1", "path": "ok.txt"}, {"id": "2", "path": "adir"}],
        }}},
        {"jsonrpc": "2.0", "id": 2, "method": "tools/call", "params": {"name": "workspace_query", "arguments": {
            "queries": [{"id": "q1", "path": ".env"}, {"id": "q2"}],
        }}},
    ]
    if has_sym:
        pol_reqs.extend([
            {"jsonrpc": "2.0", "id": 3, "method": "tools/call", "params": {"name": "workspace_read", "arguments": {
                "reads": [{"id": "1", "path": "ok.txt"}, {"id": "2", "path": "escape_sym.txt"}],
            }}},
            {"jsonrpc": "2.0", "id": 4, "method": "tools/call", "params": {"name": "workspace_query", "arguments": {
                "queries": [{"id": "1", "path": "ok.csv"}, {"id": "2", "path": "escape_sym.txt"}],
            }}},
        ])
    if has_fifo:
        pol_reqs.append(
            {"jsonrpc": "2.0", "id": 5, "method": "tools/call", "params": {"name": "workspace_read", "arguments": {
                "reads": [{"id": "1", "path": "ok.txt"}, {"id": "2", "path": "inner_fifo.txt"}],
            }}}
        )
    _, pol_by, _ = send_mcp_full(mnai_bin, ws, pol_reqs, extra_args=["--read-only"])
    for rid, resp in pol_by.items():
        assert resp["error"] == {"code": -32001, "message": "DENY"}, (rid, resp)
    if has_fifo:
        (ws / "inner_fifo.txt").unlink()
    if has_sym:
        (ws / "escape_sym.txt").unlink()

    # 2. F-P1-06 & F-P2-01: Regex per-quantifier laziness (a+?b+ -> "aabbb"), invalid {3,2} rejected,
    # multi-byte UTF-8 '.' matching, >16 brace alternatives rejected, and >4096B match-group truncation
    (ws / "regex_utf8.txt").write_text("aabbb\ncaf\u00e9 \U0001f680 end\n", encoding="utf-8")
    (ws / "huge_match.txt").write_text("HSTART_" + ("\u03bb" * 2500) + "_HEND\n", encoding="utf-8")
    (ws / "sample_diag.log").write_text("src/x.c:1:1: warning: w [-Wtest]\n", encoding="utf-8")

    glob_16 = "*.{" + ",".join(f"e{i}" for i in range(16)) + "}"
    glob_17 = "*.{" + ",".join(f"e{i}" for i in range(17)) + "}"

    assert run_cmd([str(mnai_bin), "search", "--regex", "a{3,2}", "regex_utf8.txt"], cwd=ws).returncode == 2
    assert run_cmd([str(mnai_bin), "search", "--glob", glob_17, "alpha"], cwd=ws).returncode == 2
    assert run_cmd([str(mnai_bin), "list", "--glob", glob_17], cwd=ws).returncode == 2
    assert run_cmd([str(mnai_bin), "diagnostics", "--glob", glob_17, "sample_diag.log"], cwd=ws).returncode == 2

    _, rx_by, _ = send_mcp_full(mnai_bin, ws, [
        {"jsonrpc": "2.0", "id": 1, "method": "tools/call", "params": {"name": "workspace_search", "arguments": {
            "pattern": "a+?b+", "regex": True, "group_by": "match", "path": "regex_utf8.txt",
        }}},
        {"jsonrpc": "2.0", "id": 2, "method": "tools/call", "params": {"name": "workspace_search", "arguments": {
            "pattern": "a+?b+?", "regex": True, "group_by": "match", "path": "regex_utf8.txt",
        }}},
        {"jsonrpc": "2.0", "id": 3, "method": "tools/call", "params": {"name": "workspace_search", "arguments": {
            "pattern": "a{3,2}", "regex": True, "path": "regex_utf8.txt",
        }}},
        {"jsonrpc": "2.0", "id": 4, "method": "tools/call", "params": {"name": "workspace_search", "arguments": {
            "pattern": "caf. . end", "regex": True, "group_by": "match", "path": "regex_utf8.txt",
        }}},
        {"jsonrpc": "2.0", "id": 5, "method": "tools/call", "params": {"name": "workspace_list", "arguments": {
            "glob": glob_16,
        }}},
        {"jsonrpc": "2.0", "id": 6, "method": "tools/call", "params": {"name": "workspace_list", "arguments": {
            "glob": glob_17,
        }}},
        {"jsonrpc": "2.0", "id": 7, "method": "tools/call", "params": {"name": "workspace_search", "arguments": {
            "pattern": "alpha", "glob": glob_17,
        }}},
        {"jsonrpc": "2.0", "id": 8, "method": "tools/call", "params": {"name": "workspace_diagnostics", "arguments": {
            "path": "sample_diag.log", "glob": glob_17,
        }}},
        {"jsonrpc": "2.0", "id": 9, "method": "tools/call", "params": {"name": "workspace_search", "arguments": {
            "pattern": "HSTART_.*_HEND", "regex": True, "path": "huge_match.txt",
        }}},
        {"jsonrpc": "2.0", "id": 10, "method": "tools/call", "params": {"name": "workspace_search", "arguments": {
            "pattern": "HSTART_.*_HEND", "regex": True, "group_by": "match", "path": "huge_match.txt",
        }}},
    ], extra_args=["--read-only"])

    assert parse_mcp_payload(rx_by[1])["match_groups"][0]["match"] == "aabbb"
    assert parse_mcp_payload(rx_by[2])["match_groups"][0]["match"] == "aab"
    assert rx_by[3]["error"]["code"] == -32001
    assert parse_mcp_payload(rx_by[4])["match_groups"][0]["match"] == "caf\u00e9 \U0001f680 end"
    assert parse_mcp_payload(rx_by[5])["status"] == "ALLOW"
    assert rx_by[6]["error"]["code"] == -32001
    assert rx_by[7]["error"]["code"] == -32001
    assert rx_by[8]["error"]["code"] == -32602 and "invalid diagnostics glob" in rx_by[8]["error"]["message"], rx_by[8]
    snip_res = parse_mcp_payload(rx_by[9])
    snip = snip_res["files"][0]["hits"][0]["snippet"]
    assert "\ufffd" not in snip and len(snip.encode("utf-8")) <= 260
    mg_trunc = parse_mcp_payload(rx_by[10])
    assert mg_trunc["match_group_keys_truncated"] is True and mg_trunc["complete"] is False

    # 3. F-P1-09: Diagnostics UTF-8 clipping & legacy scalar/array JSONL auto-detect
    long_u8_path = "src/" + ("\u03b1\u03b2\u03b3" * 55) + ".c"
    long_u8_msg = ("\u03b4\u03b5\u03b6" * 110) + " [-Wutf8-clip]"
    (ws / "utf8_clip.log").write_text(f"{long_u8_path}:10:2: warning: {long_u8_msg}\n", encoding="utf-8")
    dc_res = run_cmd([str(mnai_bin), "diagnostics", "--include-breakdowns", "utf8_clip.log"], cwd=ws)
    assert dc_res.returncode == 0
    dc_txt = dc_res.stdout.decode("utf-8", errors="strict")
    assert "\ufffd" not in dc_txt
    dc_obj = json.loads(dc_txt)
    assert dc_obj["matched_diagnostics"] == 1
    assert len(dc_obj["by_file"][0]["path"].encode("utf-8")) <= 255
    assert len(dc_obj["groups"][0]["message"].encode("utf-8")) <= 511

    for jname, jraw in (
        ("scalar_diag.jsonl", b'"diag_err_line_alpha"\n"diag_warn_line_beta"\n' * 10),
        ("array_diag.jsonl", b'["E100","bad type mismatch"]\n["W200","unused local"]\n' * 10),
    ):
        (ws / jname).write_bytes(jraw)
        jsha = hashlib.sha256(jraw).hexdigest()
        jd = json.loads(run_cmd([str(mnai_bin), "diagnostics", jname], cwd=ws).stdout.decode("utf-8"))
        assert (
            jd["status"] == "ALLOW"
            and jd["format"] == "diagnostic-lines-v1"
            and jd["mode"] == "grouped"
            and jd["count"] == 20
            and jd["unique"] == 2
            and jd["sha256"] == jsha
        ), jd
        jex = run_cmd([str(mnai_bin), "diagnostics", "--stdin", "--expand", "--raw", "--sha256", jsha], cwd=ws, stdin_data=jd["after"].encode("utf-8"))
        assert jex.returncode == 0 and jex.stdout == jraw

    # 4. F-P2-01: ALL 4 CLI-only command names (stage-status, apply, discard, hook) unreachable over MCP tools/call
    cli_only_names = ("stage-status", "apply", "discard", "hook")
    mcp_cli_reqs = [{"jsonrpc": "2.0", "id": 1, "method": "tools/list", "params": {}}] + [
        {"jsonrpc": "2.0", "id": idx + 2, "method": "tools/call", "params": {"name": cname, "arguments": {}}}
        for idx, cname in enumerate(cli_only_names)
    ]
    _, cli_by, _ = send_mcp_full(mnai_bin, ws, mcp_cli_reqs, extra_args=["--allow-stage"])
    exposed_names = {t["name"] for t in cli_by[1]["result"]["tools"]}
    for idx, cname in enumerate(cli_only_names):
        assert cname not in exposed_names, f"CLI-only tool {cname} leaked in tools/list"
        assert cli_by[idx + 2]["error"] == {"code": -32602, "message": "INVALID_ARGUMENTS"}, (cname, cli_by[idx + 2])

    return "batch_policy_deny=ok regex_lazy_utf8_brace17=ok diag_utf8_scalar_arr_jsonl=ok cli_only_4_blocked=ok"


def check_20_v050_c17_fix_round2_closures(mnai_bin, ws):
    # 1. F-P0-07: Finite parsed numerics stay strictly BEFORE non-numeric strings in BOTH asc AND desc modes
    gh_sort_sec = "gh" + "p_sortSecretMask999999"
    (ws / "r2_sort.json").write_text(
        json.dumps([
            {"id": 1, "k": "2"},
            {"id": 2, "k": "10"},
            {"id": 3, "k": "1x"},
            {"id": 4, "k": None},
            {"id": 5, "k": f"tok={gh_sort_sec}"},
            {"id": 6, "k": "9y"},
            {"id": 7, "k": "0"},
            {"id": 8, "k": "-3.5"},
            {"id": 9, "k": "9"},
        ]),
        encoding="utf-8",
    )
    s_asc = json.loads(run_cmd([str(mnai_bin), "query", "r2_sort.json", "--order-by", "k asc"], cwd=ws).stdout.decode("utf-8"))
    s_desc = json.loads(run_cmd([str(mnai_bin), "query", "r2_sort.json", "--order-by", "k desc"], cwd=ws).stdout.decode("utf-8"))
    assert [r["k"] for r in s_asc["rows"]] == ["-3.5", "0", "2", "9", "10", "1x", "9y", None, "[REDACTED]"], s_asc
    assert [r["k"] for r in s_desc["rows"]] == ["10", "9", "2", "0", "-3.5", "9y", "1x", None, "[REDACTED]"], s_desc
    _, s_mcp, _ = send_mcp_full(mnai_bin, ws, [
        {"jsonrpc": "2.0", "id": 1, "method": "tools/call", "params": {"name": "workspace_query", "arguments": {
            "path": "r2_sort.json", "order_by": "k asc",
        }}},
        {"jsonrpc": "2.0", "id": 2, "method": "tools/call", "params": {"name": "workspace_query", "arguments": {
            "path": "r2_sort.json", "order_by": "k desc",
        }}},
    ], extra_args=["--read-only"])
    assert [r["k"] for r in parse_mcp_payload(s_mcp[1])["rows"]] == ["-3.5", "0", "2", "9", "10", "1x", "9y", None, "[REDACTED]"]
    assert [r["k"] for r in parse_mcp_payload(s_mcp[2])["rows"]] == ["10", "9", "2", "0", "-3.5", "9y", "1x", None, "[REDACTED]"]

    # 2. F-P0-06: Per-tool required primary operand check (unrelated path keys MUST fail-closed in --guard-only & --reroute)
    hook_ws = ws / "hook_r2"
    hook_ws.mkdir()
    (hook_ws / "safe.txt").write_text("safe content\n", encoding="utf-8")
    fake_home = ws / "fake_home_r2"
    schema_dir = fake_home / ".gemini" / "antigravity" / "mcp" / "mnai"
    schema_dir.mkdir(parents=True)
    schema_file = schema_dir / "workspace_read.json"
    schema_file.write_text('{"name":"workspace_read"}\n', encoding="utf-8")
    hook_env = dict(os.environ, HOME=str(fake_home), USERPROFILE=str(fake_home))
    hws_s = str(hook_ws)

    claude_unrelated_cases = [
        ("Read", {"SearchDirectory": "safe.txt"}),
        ("Read", {"dir_path": "safe.txt"}),
        ("Read", {"paths": ["safe.txt"]}),
        ("Edit", {"dir_path": "safe.txt"}),
        ("Edit", {"SearchDirectory": "safe.txt"}),
        ("Write", {"Path": "safe.txt"}),
        ("MultiEdit", {"Directory": "safe.txt"}),
        ("NotebookEdit", {"dir_path": "safe.txt"}),
        ("LS", {"file_path": "safe.txt"}),
        ("list_directory", {"file_path": "safe.txt"}),
        ("read_file", {"SearchDirectory": "safe.txt"}),
        ("read_many_files", {"file_path": "safe.txt"}),
        ("read_many_files", {"Path": "safe.txt"}),
    ]
    agy_unrelated_cases = [
        ("read_file", {"SearchDirectory": "safe.txt"}),
        ("read_file", {"dir_path": "safe.txt"}),
        ("read_file", {"paths": ["safe.txt"]}),
        ("edit_file", {"dir_path": "safe.txt"}),
        ("write_to_file", {"SearchDirectory": "safe.txt"}),
        ("read_many_files", {"file_path": "safe.txt"}),
        ("read_many_files", {"Path": "safe.txt"}),
        ("list_dir", {"file_path": "safe.txt"}),
        ("list_directory", {"file_path": "safe.txt"}),
        ("Read", {"SearchDirectory": "safe.txt"}),
        ("Edit", {"dir_path": "safe.txt"}),
    ]
    for mode_flag in ("--guard-only", "--reroute"):
        for tname, bad_args in claude_unrelated_cases:
            rc_cl = run_cmd(
                [str(mnai_bin), "hook", "--claude", mode_flag],
                cwd=hook_ws,
                stdin_data=json.dumps({"cwd": hws_s, "tool_name": tname, "tool_input": bad_args}).encode("utf-8"),
                env=hook_env,
            )
            assert rc_cl.returncode == 0, (mode_flag, tname, bad_args, rc_cl.returncode)
            cl_out = json.loads(rc_cl.stdout.decode("utf-8"))
            assert cl_out["hookSpecificOutput"]["permissionDecision"] == "deny", (mode_flag, tname, bad_args, cl_out)
            assert "missing required path argument" in cl_out["hookSpecificOutput"]["permissionDecisionReason"], cl_out

        for tname, bad_args in agy_unrelated_cases:
            rc_ag = run_cmd(
                [str(mnai_bin), "hook", "--agy", mode_flag],
                cwd=hook_ws,
                stdin_data=json.dumps({"cwd": hws_s, "toolCall": {"name": tname, "args": bad_args}}).encode("utf-8"),
                env=hook_env,
            )
            assert rc_ag.returncode == 0, (mode_flag, tname, bad_args, rc_ag.returncode)
            ag_out = json.loads(rc_ag.stdout.decode("utf-8"))
            assert ag_out["decision"] == "deny" and "missing required path argument" in ag_out["reason"], (mode_flag, tname, bad_args, ag_out)

        # Unrelated path key pointing to an AgY schema file must NOT trigger the schema-read allowlist
        for tname in ("read_file", "view_file"):
            rc_sch = run_cmd(
                [str(mnai_bin), "hook", "--agy", mode_flag],
                cwd=hook_ws,
                stdin_data=json.dumps({"cwd": hws_s, "toolCall": {"name": tname, "args": {"SearchDirectory": str(schema_file)}}}).encode("utf-8"),
                env=hook_env,
            )
            assert rc_sch.returncode == 0
            sch_out = json.loads(rc_sch.stdout.decode("utf-8"))
            assert sch_out["decision"] == "deny" and sch_out["reason"].startswith("mnai hook:"), (mode_flag, tname, sch_out)

            # Positive sanity: valid schema-read Path with no command field allows under --agy
            rc_sch_ok = run_cmd(
                [str(mnai_bin), "hook", "--agy", mode_flag],
                cwd=hook_ws,
                stdin_data=json.dumps({"cwd": hws_s, "toolCall": {"name": tname, "args": {"Path": str(schema_file)}}}).encode("utf-8"),
                env=hook_env,
            )
            assert rc_sch_ok.returncode == 0
            sch_ok_out = json.loads(rc_sch_ok.stdout.decode("utf-8"))
            assert sch_ok_out["decision"] == "allow", (mode_flag, tname, sch_ok_out)

            # F-P0-06 Round 3: AgY schema-read branch + command field MUST deny fail-closed in both modes
            for cmd_key, cmd_val in (("command", "cat .env"), ("CommandLine", "id"), ("cmd", "ls")):
                rc_sch_cmd = run_cmd(
                    [str(mnai_bin), "hook", "--agy", mode_flag],
                    cwd=hook_ws,
                    stdin_data=json.dumps({"cwd": hws_s, "toolCall": {"name": tname, "args": {"Path": str(schema_file), cmd_key: cmd_val}}}).encode("utf-8"),
                    env=hook_env,
                )
                assert rc_sch_cmd.returncode == 0, (mode_flag, tname, cmd_key, rc_sch_cmd.returncode)
                sch_cmd_out = json.loads(rc_sch_cmd.stdout.decode("utf-8"))
                assert sch_cmd_out["decision"] == "deny", (mode_flag, tname, cmd_key, sch_cmd_out)
                assert "unexpected command argument on schema read" in sch_cmd_out["reason"], (mode_flag, tname, cmd_key, sch_cmd_out)

    # 3. F-P0-08: Sterbenz binary64 boundary pair 0x1.ffffffffffffep+1023 + 0x1.8p+971 (exact min/max, null sum, zero float UB)
    sterbenz_a = float.fromhex("0x1.ffffffffffffep+1023")      # 1.7976931348623155e+308
    sterbenz_b = float.fromhex("0x1.8p+971")                   # 2.9937604643020797e+292
    sterbenz_b_ok = float.fromhex("0x1.0p+971")                # 1.99584030953472e+292 (a + b_ok == DBL_MAX)
    dbl_max = float.fromhex("0x1.fffffffffffffp+1023")         # 1.7976931348623157e+308
    (ws / "sterbenz_ov.json").write_text(
        json.dumps([{"g": "pos_ov", "v": sterbenz_a}, {"g": "pos_ov", "v": sterbenz_b}]) + "\n",
        encoding="utf-8",
    )
    (ws / "sterbenz_neg.json").write_text(
        json.dumps([{"g": "neg_ov", "v": -sterbenz_a}, {"g": "neg_ov", "v": -sterbenz_b}]) + "\n",
        encoding="utf-8",
    )
    (ws / "sterbenz_safe.json").write_text(
        json.dumps([{"g": "pos_ok", "v": sterbenz_a}, {"g": "pos_ok", "v": sterbenz_b_ok}]) + "\n",
        encoding="utf-8",
    )
    cli_stz = run_cmd([
        str(mnai_bin), "query", "sterbenz_ov.json", "--group-by", "g",
        "--agg", "min(v)", "--agg", "max(v)", "--agg", "sum(v)", "--agg", "avg(v)",
    ], cwd=ws)
    assert cli_stz.returncode == 0, cli_stz.stderr.decode()
    cli_stz_obj = json.loads(cli_stz.stdout.decode("utf-8"))
    assert cli_stz_obj["aggregates"]["min(v)"] == sterbenz_b
    assert cli_stz_obj["aggregates"]["max(v)"] == sterbenz_a
    assert cli_stz_obj["aggregates"]["sum(v)"] is None and cli_stz_obj["aggregates"]["avg(v)"] is None

    _, stz_by, _ = send_mcp_full(mnai_bin, ws, [
        {"jsonrpc": "2.0", "id": 1, "method": "tools/call", "params": {"name": "workspace_query", "arguments": {
            "path": "sterbenz_ov.json", "group_by": ["g"], "aggregates": ["min(v)", "max(v)", "sum(v)", "avg(v)"],
        }}},
        {"jsonrpc": "2.0", "id": 2, "method": "tools/call", "params": {"name": "workspace_query", "arguments": {
            "path": "sterbenz_neg.json", "group_by": ["g"], "aggregates": ["min(v)", "max(v)", "sum(v)", "avg(v)"],
        }}},
        {"jsonrpc": "2.0", "id": 3, "method": "tools/call", "params": {"name": "workspace_query", "arguments": {
            "path": "sterbenz_safe.json", "group_by": ["g"], "aggregates": ["min(v)", "max(v)", "sum(v)"],
        }}},
    ], extra_args=["--read-only"])
    stz_pos = parse_mcp_payload(stz_by[1])
    assert stz_pos["aggregates"]["min(v)"] == sterbenz_b and stz_pos["aggregates"]["max(v)"] == sterbenz_a
    assert stz_pos["aggregates"]["sum(v)"] is None and stz_pos["aggregates"]["avg(v)"] is None
    stz_pg = stz_pos["groups_sorted"]["g"][0]
    assert stz_pg["min(v)"] == sterbenz_b and stz_pg["max(v)"] == sterbenz_a and stz_pg["sum(v)"] is None

    stz_neg = parse_mcp_payload(stz_by[2])
    assert stz_neg["aggregates"]["min(v)"] == -sterbenz_a and stz_neg["aggregates"]["max(v)"] == -sterbenz_b
    assert stz_neg["aggregates"]["sum(v)"] is None and stz_neg["aggregates"]["avg(v)"] is None

    stz_ok = parse_mcp_payload(stz_by[3])
    assert stz_ok["aggregates"]["min(v)"] == sterbenz_b_ok and stz_ok["aggregates"]["max(v)"] == sterbenz_a
    assert stz_ok["aggregates"]["sum(v)"] == dbl_max

    # 4. F-P1-01: Brand-new workspace that has NEVER had .mnai-stage/ created yet
    fresh_ws = ws / "fresh_no_stage"
    fresh_ws.mkdir()
    (fresh_ws / "hello.txt").write_text("untouched\n", encoding="utf-8")
    empty_rcpt = hashlib.sha256(b"mnai.stage.receipt.v1\n").hexdigest()
    wrong_rcpt = "f" * 64
    assert not (fresh_ws / ".mnai-stage").exists()

    bad_dry_fresh = run_cmd([str(mnai_bin), "apply", "--all", "--dry-run", "--receipt", wrong_rcpt], cwd=fresh_ws)
    assert bad_dry_fresh.returncode != 0 and "ERR_STALE_REVISION" in bad_dry_fresh.stderr.decode("utf-8"), bad_dry_fresh.stderr
    assert not (fresh_ws / ".mnai-stage").exists()

    bad_ap_fresh = run_cmd([str(mnai_bin), "apply", "--all", "--receipt", wrong_rcpt], cwd=fresh_ws)
    assert bad_ap_fresh.returncode != 0 and "ERR_STALE_REVISION" in bad_ap_fresh.stderr.decode("utf-8"), bad_ap_fresh.stderr
    assert not (fresh_ws / ".mnai-stage").exists()

    ok_dry_fresh = run_cmd([str(mnai_bin), "apply", "--all", "--dry-run", "--receipt", empty_rcpt], cwd=fresh_ws)
    assert ok_dry_fresh.returncode == 0, ok_dry_fresh.stderr.decode()
    dry_fresh_obj = json.loads(ok_dry_fresh.stdout.decode("utf-8"))
    assert (
        dry_fresh_obj["status"] == "ALLOW"
        and dry_fresh_obj["dry_run"] is True
        and dry_fresh_obj["applied"] is False
        and dry_fresh_obj["applied_count"] == 0
        and dry_fresh_obj["stage_receipt"] == empty_rcpt
        and dry_fresh_obj["files"] == []
    ), dry_fresh_obj
    assert not (fresh_ws / ".mnai-stage").exists()

    ok_ap_fresh = run_cmd([str(mnai_bin), "apply", "--all", "--receipt", empty_rcpt], cwd=fresh_ws)
    assert ok_ap_fresh.returncode == 0, ok_ap_fresh.stderr.decode()
    ap_fresh_obj = json.loads(ok_ap_fresh.stdout.decode("utf-8"))
    assert (
        ap_fresh_obj["status"] == "ALLOW"
        and ap_fresh_obj["dry_run"] is False
        and ap_fresh_obj["applied"] is True
        and ap_fresh_obj["applied_count"] == 0
        and ap_fresh_obj["stage_receipt"] == empty_rcpt
        and ap_fresh_obj["files"] == []
    ), ap_fresh_obj
    assert not (fresh_ws / ".mnai-stage").exists()

    # 5. F-P1-02: Real concurrent batch stage lock test (POSIX flock + Windows .mnai-lock)
    lock_ws = ws / "lock_ws"
    lock_ws.mkdir()
    (lock_ws / "lock_a.txt").write_text("a_base\n", encoding="utf-8")
    (lock_ws / "lock_b.txt").write_text("b_base\n", encoding="utf-8")
    assert run_cmd([str(mnai_bin), "stage", "lock_a.txt", "a_staged\n"], cwd=lock_ws).returncode == 0
    assert run_cmd([str(mnai_bin), "stage", "lock_b.txt", "b_staged\n"], cwd=lock_ws).returncode == 0

    if os.name != "nt":
        import fcntl

        stage_dir = lock_ws / ".mnai-stage"
        stage_dir_fd = os.open(str(stage_dir), os.O_RDONLY)
        ckpt_proc = None
        diff_srv = None
        try:
            # Acquire exclusive LOCK_EX on .mnai-stage directory (and .mnai-lock file for dual coverage)
            fcntl.flock(stage_dir_fd, fcntl.LOCK_EX | fcntl.LOCK_NB)

            # Direct single-shot batch workspace_diff & stage-status detect held LOCK_EX -> ERR_STALE_REVISION
            _, locked_by, _ = send_mcp_full(mnai_bin, lock_ws, [
                {"jsonrpc": "2.0", "id": 1, "method": "tools/call", "params": {"name": "workspace_diff", "arguments": {
                    "paths": ["lock_a.txt", "lock_b.txt"],
                }}},
            ], extra_args=["--read-only"])
            assert locked_by[1]["error"] == {"code": -32001, "message": "ERR_STALE_REVISION"}, locked_by[1]
            st_locked = run_cmd([str(mnai_bin), "stage-status", "--json"], cwd=lock_ws)
            assert st_locked.returncode != 0 and "ERR_STALE_REVISION" in st_locked.stderr.decode("utf-8")

            # Phase A (F-P1-02): Exclusive LOCK_EX blocks BOTH writers (checkpoint) and readers (workspace_diff).
            # Spawn blocking checkpoint subprocess + live workspace_diff(paths[]) polling client in parallel,
            # wait via an explicit threading.Event (up to 5.0s, never a fixed short sleep) for at least one
            # ERR_STALE_REVISION observation, confirm checkpoint stays blocked, then release LOCK_EX (LOCK_UN)
            # cleanly with NO LOCK_EX -> LOCK_SH conversion while a LOCK_EX waiter is queued.
            ckpt_proc = subprocess.Popen(
                [str(mnai_bin), "checkpoint", "--workspace"],
                cwd=str(lock_ws),
                stdout=subprocess.PIPE,
                stderr=subprocess.PIPE,
            )
            diff_srv = subprocess.Popen(
                [str(mnai_bin), "mcp-serve", "--workspace", str(lock_ws), "--read-only", "--full-mcp"],
                cwd=str(lock_ws),
                stdin=subprocess.PIPE,
                stdout=subprocess.PIPE,
                stderr=subprocess.PIPE,
            )
            init_line = json.dumps({"jsonrpc": "2.0", "id": 0, "method": "initialize", "params": {"protocolVersion": "2025-11-25"}}) + "\n"
            diff_srv.stdin.write(init_line.encode("utf-8"))
            diff_srv.stdin.flush()
            assert json.loads(diff_srv.stdout.readline().decode("utf-8"))["id"] == 0

            wait_state = {"attempts": 0, "stale_seen": 0, "result": None, "err": None}
            stale_evt = threading.Event()
            done_evt = threading.Event()

            def _poll_batch_diff_until_unlocked():
                try:
                    req_id = 1
                    poll_deadline = time.monotonic() + 15.0
                    while req_id <= 1500 and time.monotonic() < poll_deadline:
                        wait_state["attempts"] += 1
                        req = json.dumps({
                            "jsonrpc": "2.0",
                            "id": req_id,
                            "method": "tools/call",
                            "params": {"name": "workspace_diff", "arguments": {"paths": ["lock_a.txt", "lock_b.txt"]}},
                        }) + "\n"
                        diff_srv.stdin.write(req.encode("utf-8"))
                        diff_srv.stdin.flush()
                        raw = diff_srv.stdout.readline().decode("utf-8")
                        if not raw:
                            wait_state["err"] = "unexpected EOF from mcp-serve"
                            break
                        resp = json.loads(raw)
                        if "error" in resp:
                            if resp["error"].get("message") == "ERR_STALE_REVISION":
                                wait_state["stale_seen"] += 1
                                stale_evt.set()
                                req_id += 1
                                time.sleep(0.01)
                                continue
                            wait_state["err"] = f"unexpected error: {resp}"
                            break
                        wait_state["result"] = parse_mcp_payload(resp)
                        break
                except Exception as exc:  # pragma: no cover
                    wait_state["err"] = repr(exc)
                finally:
                    done_evt.set()

            poller = threading.Thread(target=_poll_batch_diff_until_unlocked, daemon=True)
            poller.start()

            # Wait up to 5.0s for the polling reader to observe at least one ERR_STALE_REVISION under LOCK_EX
            stale_deadline = time.monotonic() + 5.0
            while not stale_evt.is_set() and not done_evt.is_set() and time.monotonic() < stale_deadline:
                stale_evt.wait(timeout=0.05)
            assert stale_evt.is_set() and wait_state["stale_seen"] >= 1, wait_state
            assert not done_evt.is_set(), f"workspace_diff must wait while LOCK_EX is held: {wait_state}"
            try:
                ckpt_proc.wait(timeout=0.15)
                raise AssertionError(f"checkpoint exited early while LOCK_EX was held (rc={ckpt_proc.returncode})")
            except subprocess.TimeoutExpired:
                pass
            assert ckpt_proc.poll() is None, "checkpoint must remain blocked while LOCK_EX is held on .mnai-stage"
            assert not done_evt.is_set(), f"workspace_diff must remain blocked while LOCK_EX is held: {wait_state}"

            # Release LOCK_EX completely -> both checkpoint and polling workspace_diff reader complete cleanly
            fcntl.flock(stage_dir_fd, fcntl.LOCK_UN)
            ckpt_out, ckpt_err = ckpt_proc.communicate(timeout=15)
            assert ckpt_proc.returncode == 0, ckpt_err.decode("utf-8", "replace")
            assert len(json.loads(ckpt_out.decode("utf-8"))["workspace_sha256"]) == 64
            ckpt_proc = None

            assert done_evt.wait(timeout=10.0), f"workspace_diff did not complete after LOCK_UN: {wait_state}"
            poller.join(timeout=5.0)
            assert wait_state["err"] is None and wait_state["result"] is not None, wait_state
            assert wait_state["result"]["batch"] is True and wait_state["result"]["diff_count"] == 2
            assert "+a_staged" in wait_state["result"]["results"][0]["diff"]
            assert "+b_staged" in wait_state["result"]["results"][1]["diff"]

            # Phase B (F-P1-02): Clean LOCK_SH acquisition on an idle lock (no queued LOCK_EX waiter).
            # Shared readers (workspace_diff(paths[]) and stage-status) succeed concurrently while LOCK_SH is held,
            # whereas writers (stage non-blocking and checkpoint blocking) are rejected/blocked until LOCK_UN.
            fcntl.flock(stage_dir_fd, fcntl.LOCK_SH | fcntl.LOCK_NB)

            _, sh_diff_by, _ = send_mcp_full(mnai_bin, lock_ws, [
                {"jsonrpc": "2.0", "id": 1, "method": "tools/call", "params": {"name": "workspace_diff", "arguments": {
                    "paths": ["lock_a.txt", "lock_b.txt"],
                }}},
            ], extra_args=["--read-only"])
            sh_diff_res = parse_mcp_payload(sh_diff_by[1])
            assert sh_diff_res["batch"] is True and sh_diff_res["diff_count"] == 2, sh_diff_res
            assert "+a_staged" in sh_diff_res["results"][0]["diff"]
            assert "+b_staged" in sh_diff_res["results"][1]["diff"]

            st_shared = run_cmd([str(mnai_bin), "stage-status", "--json"], cwd=lock_ws)
            assert st_shared.returncode == 0 and json.loads(st_shared.stdout.decode("utf-8"))["staged_count"] == 2
            stg_blocked = run_cmd([str(mnai_bin), "stage", "lock_a.txt", "a_writer_blocked\n"], cwd=lock_ws)
            assert stg_blocked.returncode != 0 and "ERR_STALE_REVISION" in stg_blocked.stderr.decode("utf-8")

            # Spawn blocking checkpoint writer while LOCK_SH is held -> must block until LOCK_UN
            ckpt_proc = subprocess.Popen(
                [str(mnai_bin), "checkpoint", "--workspace"],
                cwd=str(lock_ws),
                stdout=subprocess.PIPE,
                stderr=subprocess.PIPE,
            )
            try:
                ckpt_proc.wait(timeout=0.15)
                raise AssertionError(f"checkpoint exited early while LOCK_SH was held (rc={ckpt_proc.returncode})")
            except subprocess.TimeoutExpired:
                pass
            assert ckpt_proc.poll() is None, "checkpoint LOCK_EX must remain blocked while LOCK_SH is held"

            # Release LOCK_SH -> checkpoint subprocess unblocks and finishes cleanly
            fcntl.flock(stage_dir_fd, fcntl.LOCK_UN)
            ckpt_out, ckpt_err = ckpt_proc.communicate(timeout=15)
            assert ckpt_proc.returncode == 0, ckpt_err.decode("utf-8", "replace")
            assert len(json.loads(ckpt_out.decode("utf-8"))["workspace_sha256"]) == 64
            ckpt_proc = None
        finally:
            if diff_srv is not None:
                try:
                    diff_srv.stdin.close()
                except Exception:
                    pass
                diff_srv.wait(timeout=10)
            if ckpt_proc is not None:
                ckpt_proc.kill()
                ckpt_proc.wait(timeout=5)
            try:
                fcntl.flock(stage_dir_fd, fcntl.LOCK_UN)
            except Exception:
                pass
            os.close(stage_dir_fd)
    else:
        win_lock_path = lock_ws / ".mnai-stage" / ".mnai-lock"
        with win_lock_path.open("xb") as _wl:
            _, wlocked_by, _ = send_mcp_full(mnai_bin, lock_ws, [
                {"jsonrpc": "2.0", "id": 1, "method": "tools/call", "params": {"name": "workspace_diff", "arguments": {
                    "paths": ["lock_a.txt", "lock_b.txt"],
                }}},
            ], extra_args=["--read-only"])
            assert wlocked_by[1]["error"] == {"code": -32001, "message": "ERR_STALE_REVISION"}
            wst_locked = run_cmd([str(mnai_bin), "stage-status", "--json"], cwd=lock_ws)
            assert wst_locked.returncode != 0 and "ERR_STALE_REVISION" in wst_locked.stderr.decode("utf-8")
        win_lock_path.unlink(missing_ok=True)
        _, wunlocked_by, _ = send_mcp_full(mnai_bin, lock_ws, [
            {"jsonrpc": "2.0", "id": 1, "method": "tools/call", "params": {"name": "workspace_diff", "arguments": {
                "paths": ["lock_a.txt", "lock_b.txt"],
            }}},
        ], extra_args=["--read-only"])
        assert parse_mcp_payload(wunlocked_by[1])["diff_count"] == 2

    # 5b. F-P1-02 Round 3: 16-file batch-atomicity / lock-continuity invariant under concurrent stage+checkpoint writer
    # (Zero external LOCK_EX probing; every returned 16-file workspace_diff batch MUST be 100% generation-consistent.)
    common_ctx = "common_ctx_line\n" * 40
    dp_base = "hdr_base\n" + common_ctx + "ftr_base\n"
    batch16_paths = [f"lb_{i:02d}.txt" for i in range(16)]
    for bp in batch16_paths:
        (lock_ws / bp).write_text(dp_base, encoding="utf-8")

    def _gen_body(gen_num):
        return f"gen_{gen_num:04d}_hdr\n" + common_ctx + f"gen_{gen_num:04d}_ftr\n"

    _, b16_init_stg, _ = send_mcp_full(mnai_bin, lock_ws, [
        {"jsonrpc": "2.0", "id": 1, "method": "tools/call", "params": {"name": "workspace_stage_edit", "arguments": {
            "dry_run": False,
            "files": [{"path": bp, "content": _gen_body(0)} for bp in batch16_paths],
        }}},
    ], extra_args=["--allow-stage"])
    assert parse_mcp_payload(b16_init_stg[1])["file_count"] == 16

    b16_diff_srv = None
    b16_stage_srv = None
    try:
        b16_diff_srv = subprocess.Popen(
            [str(mnai_bin), "mcp-serve", "--workspace", str(lock_ws), "--read-only", "--full-mcp"],
            cwd=str(lock_ws),
            stdin=subprocess.PIPE,
            stdout=subprocess.PIPE,
            stderr=subprocess.PIPE,
        )
        b16_stage_srv = subprocess.Popen(
            [str(mnai_bin), "mcp-serve", "--workspace", str(lock_ws), "--allow-stage"],
            cwd=str(lock_ws),
            stdin=subprocess.PIPE,
            stdout=subprocess.PIPE,
            stderr=subprocess.PIPE,
        )
        b16_init_line = json.dumps({"jsonrpc": "2.0", "id": 0, "method": "initialize", "params": {"protocolVersion": "2025-11-25"}}) + "\n"
        for srv in (b16_diff_srv, b16_stage_srv):
            srv.stdin.write(b16_init_line.encode("utf-8"))
            srv.stdin.flush()
            assert json.loads(srv.stdout.readline().decode("utf-8"))["id"] == 0

        start_barrier = threading.Barrier(2)
        stop_writer = threading.Event()
        writer_state = {"commits": 0, "last_gen": 0, "stale": 0, "err": None}
        b16_deadline = time.monotonic() + (45.0 if os.name == "nt" else 20.0)

        def _concurrent_stage_writer():
            try:
                start_barrier.wait(timeout=10.0)
                req_id = 1
                next_gen = 1
                while not stop_writer.is_set() and time.monotonic() < b16_deadline:
                    body = _gen_body(next_gen)
                    req = json.dumps({
                        "jsonrpc": "2.0",
                        "id": req_id,
                        "method": "tools/call",
                        "params": {"name": "workspace_stage_edit", "arguments": {
                            "dry_run": False,
                            "checkpoint": (next_gen % 3 == 0),
                            "files": [{"path": bp, "content": body} for bp in batch16_paths],
                        }},
                    }) + "\n"
                    req_id += 1
                    b16_stage_srv.stdin.write(req.encode("utf-8"))
                    b16_stage_srv.stdin.flush()
                    raw = b16_stage_srv.stdout.readline().decode("utf-8")
                    if not raw:
                        writer_state["err"] = "unexpected EOF from b16_stage_srv"
                        break
                    resp = json.loads(raw)
                    if "error" in resp:
                        if resp["error"] == {"code": -32001, "message": "ERR_STALE_REVISION"}:
                            writer_state["stale"] += 1
                            time.sleep(0.002)
                            continue
                        writer_state["err"] = f"unexpected stage error: {resp}"
                        break
                    stg_res = parse_mcp_payload(resp)
                    if stg_res.get("file_count") != 16:
                        writer_state["err"] = f"unexpected file_count: {stg_res}"
                        break
                    writer_state["commits"] += 1
                    writer_state["last_gen"] = next_gen
                    next_gen += 1
                    time.sleep(0.002)
            except Exception as exc:  # pragma: no cover
                writer_state["err"] = repr(exc)

        def _verify_batch16_consistent(resp_obj):
            payload = parse_mcp_payload(resp_obj)
            assert payload["status"] == "ALLOW" and payload["batch"] is True, payload
            assert payload["diff_count"] == 16 and payload["truncated"] is False, payload
            assert len(payload["results"]) == 16, payload
            gens_in_batch = set()
            for idx, item in enumerate(payload["results"]):
                assert item["status"] == "ALLOW" and item["path"] == batch16_paths[idx], item
                hdr_m = re.search(r"\+gen_(\d{4})_hdr", item["diff"])
                ftr_m = re.search(r"\+gen_(\d{4})_ftr", item["diff"])
                assert hdr_m is not None and ftr_m is not None and hdr_m.group(1) == ftr_m.group(1), item
                gens_in_batch.add(int(hdr_m.group(1)))
            assert len(gens_in_batch) == 1, f"torn cross-generation 16-file batch diff observed: {sorted(gens_in_batch)}"
            return next(iter(gens_in_batch))

        writer_thr = threading.Thread(target=_concurrent_stage_writer, daemon=True)
        writer_thr.start()
        start_barrier.wait(timeout=10.0)

        reader_ok = 0
        reader_stale = 0
        last_reader_gen = 0
        diff_req_id = 1
        while (writer_state["commits"] < 8 or reader_ok < 16) and time.monotonic() < b16_deadline and writer_state["err"] is None:
            dreq = json.dumps({
                "jsonrpc": "2.0",
                "id": diff_req_id,
                "method": "tools/call",
                "params": {"name": "workspace_diff", "arguments": {"paths": batch16_paths}},
            }) + "\n"
            diff_req_id += 1
            b16_diff_srv.stdin.write(dreq.encode("utf-8"))
            b16_diff_srv.stdin.flush()
            draw = b16_diff_srv.stdout.readline().decode("utf-8")
            assert draw, "unexpected EOF from b16_diff_srv"
            dresp = json.loads(draw)
            if "error" in dresp:
                assert dresp["error"] == {"code": -32001, "message": "ERR_STALE_REVISION"}, dresp
                reader_stale += 1
            else:
                bgen = _verify_batch16_consistent(dresp)
                assert bgen >= last_reader_gen, f"non-monotonic batch generation: {bgen} < {last_reader_gen}"
                last_reader_gen = bgen
                reader_ok += 1
            time.sleep(0.02 if (os.name == "nt" and reader_ok >= 16) else 0.002)

        stop_writer.set()
        writer_thr.join(timeout=10.0)
        assert not writer_thr.is_alive(), "concurrent stage writer thread did not stop"
        assert writer_state["err"] is None, writer_state
        assert writer_state["commits"] >= 8 and reader_ok >= 16, (writer_state, reader_ok, reader_stale)

        # Final post-quiescence 16-file batch diff MUST observe exact final committed generation across all 16 files
        final_dreq = json.dumps({
            "jsonrpc": "2.0",
            "id": diff_req_id,
            "method": "tools/call",
            "params": {"name": "workspace_diff", "arguments": {"paths": batch16_paths}},
        }) + "\n"
        b16_diff_srv.stdin.write(final_dreq.encode("utf-8"))
        b16_diff_srv.stdin.flush()
        final_dresp = json.loads(b16_diff_srv.stdout.readline().decode("utf-8"))
        assert "error" not in final_dresp, final_dresp
        final_gen = _verify_batch16_consistent(final_dresp)
        assert final_gen == writer_state["last_gen"], (final_gen, writer_state)
        assert not (lock_ws / ".mnai-stage" / ".mnai-stage-tx").exists()
    finally:
        for srv in (b16_diff_srv, b16_stage_srv):
            if srv is not None:
                try:
                    srv.stdin.close()
                except Exception:
                    pass
                srv.wait(timeout=10)

    # 6. F-P1-06: Negated & positive non-ASCII UTF-8 character classes ([^é] & [é] on "éèa", plus 4-byte emoji [^🚀])
    (ws / "u8_cls.txt").write_text("\u00e9\u00e8a\n", encoding="utf-8")
    (ws / "u8_only_e.txt").write_text("\u00e9\n", encoding="utf-8")
    (ws / "u8_emoji.txt").write_text("\U0001f680\U0001f6f8z\n", encoding="utf-8")

    cli_neg_only = json.loads(run_cmd([str(mnai_bin), "search", "--regex", "[^\u00e9]", "u8_only_e.txt"], cwd=ws).stdout.decode("utf-8"))
    assert cli_neg_only["count"] == 0, cli_neg_only
    cli_pos_e = json.loads(run_cmd([str(mnai_bin), "search", "--regex", "[\u00e9]", "u8_cls.txt"], cwd=ws).stdout.decode("utf-8"))
    assert cli_pos_e["count"] == 1, cli_pos_e

    _, u8_by, _ = send_mcp_full(mnai_bin, ws, [
        {"jsonrpc": "2.0", "id": 1, "method": "tools/call", "params": {"name": "workspace_search", "arguments": {
            "pattern": "[^\u00e9]", "regex": True, "group_by": "match", "path": "u8_cls.txt",
        }}},
        {"jsonrpc": "2.0", "id": 2, "method": "tools/call", "params": {"name": "workspace_search", "arguments": {
            "pattern": "^[^\u00e9]", "regex": True, "path": "u8_cls.txt",
        }}},
        {"jsonrpc": "2.0", "id": 3, "method": "tools/call", "params": {"name": "workspace_search", "arguments": {
            "pattern": "\u00e9[^\u00e9]", "regex": True, "group_by": "match", "path": "u8_cls.txt",
        }}},
        {"jsonrpc": "2.0", "id": 4, "method": "tools/call", "params": {"name": "workspace_search", "arguments": {
            "pattern": "[\u00e9]", "regex": True, "group_by": "match", "path": "u8_cls.txt",
        }}},
        {"jsonrpc": "2.0", "id": 5, "method": "tools/call", "params": {"name": "workspace_search", "arguments": {
            "pattern": "[^\U0001f680]", "regex": True, "group_by": "match", "path": "u8_emoji.txt",
        }}},
    ], extra_args=["--read-only"])
    u8_neg = parse_mcp_payload(u8_by[1])
    assert u8_neg["total_occurrences"] == 2 and u8_neg["distinct_matches"] == 2, u8_neg
    assert {g["match"] for g in u8_neg["match_groups"]} == {"\u00e8", "a"}, u8_neg
    assert "\ufffd" not in json.dumps(u8_neg)
    assert parse_mcp_payload(u8_by[2])["total_matches"] == 0
    assert [g["match"] for g in parse_mcp_payload(u8_by[3])["match_groups"]] == ["\u00e9\u00e8"]
    u8_pos = parse_mcp_payload(u8_by[4])
    assert u8_pos["total_occurrences"] == 1 and [g["match"] for g in u8_pos["match_groups"]] == ["\u00e9"], u8_pos
    u8_em = parse_mcp_payload(u8_by[5])
    assert {g["match"] for g in u8_em["match_groups"]} == {"\U0001f6f8", "z"}, u8_em

    # 7. F-P1-07: max_bytes minimum floor (>= 256) & strict <= 256 inner JSON budget across all diff modes
    mb_ws = ws / "m"
    mb_ws.mkdir()
    mb_base = "".join(f"line_{i:03d}_original_padding_text_abcdef\n" for i in range(60))
    mb_new = "".join(f"line_{i:03d}_MODIFIED_padding_text_abcdef\n" for i in range(60))
    long_rel = ("long_name_" * 18) + ".txt"
    (mb_ws / "big1.txt").write_text(mb_base, encoding="utf-8")
    (mb_ws / "big2.txt").write_text(mb_base, encoding="utf-8")
    (mb_ws / "big_tgt.txt").write_text(mb_new, encoding="utf-8")
    (mb_ws / long_rel).write_text(mb_base, encoding="utf-8")
    assert run_cmd([str(mnai_bin), "stage", "big1.txt", "--from-file", "big_tgt.txt"], cwd=mb_ws).returncode == 0
    assert run_cmd([str(mnai_bin), "stage", "big2.txt", "--from-file", "big_tgt.txt"], cwd=mb_ws).returncode == 0
    assert run_cmd([str(mnai_bin), "stage", long_rel, "--from-file", "big_tgt.txt"], cwd=mb_ws).returncode == 0
    many_mb_paths = ["big1.txt", "big2.txt", long_rel] + [f"unstaged_{i:02d}.txt" for i in range(13)]
    overflow_batch_paths = [f"ov4k_{i:02d}_" + ("p" * 152) + ".txt" for i in range(16)]

    for bad_mb in ("0", "1", "64", "255"):
        for cli_args in (
            ["diff", "big1.txt", "--max-bytes", bad_mb],
            ["diff", "big1.txt", "--compact", "--max-bytes", bad_mb],
            ["diff", "--compare", "big1.txt", "big_tgt.txt", "--max-bytes", bad_mb],
        ):
            r_mb = run_cmd([str(mnai_bin), *cli_args], cwd=mb_ws)
            assert r_mb.returncode == 2 and "ERR_ARGS: max_bytes must be >= 256" in r_mb.stderr.decode("utf-8"), (cli_args, r_mb.stderr)
            assert r_mb.stdout == b""

    # F-P1-07 Round 3: EVERY abstain/overflow envelope must stay strictly <= 256 bytes at max_bytes=256, 512, AND 4096
    for mb_s in ("256", "512", "4096"):
        for cli_ab in (
            ["diff", "big1.txt", "--max-bytes", mb_s],
            ["diff", "big1.txt", "--compact", "--max-bytes", mb_s],
            ["diff", long_rel, "--max-bytes", mb_s],
            ["diff", long_rel, "--compact", "--max-bytes", mb_s],
            ["diff", "--compare", "big1.txt", "big_tgt.txt", "--max-bytes", mb_s],
            ["diff", "--compare", long_rel, "big_tgt.txt", "--max-bytes", mb_s],
        ):
            r_ab = run_cmd([str(mnai_bin), *cli_ab], cwd=mb_ws)
            assert r_ab.returncode == 0, (cli_ab, r_ab.stderr)
            raw_ab = r_ab.stdout.rstrip(b"\r\n")
            assert len(raw_ab) <= 256, (cli_ab, len(raw_ab), raw_ab)
            obj_ab = json.loads(raw_ab.decode("utf-8"))
            assert obj_ab["status"] == "abstain" and obj_ab["doNotRetryShell"] is True, (cli_ab, obj_ab)

    mb_reqs = [{"jsonrpc": "2.0", "id": 1, "method": "tools/list", "params": {}}]
    rid = 2
    bad_mcp_ids = []
    for bad_mb in (1, 64, 255):
        for bad_arg in (
            {"path": "big1.txt", "max_bytes": bad_mb},
            {"path": "big1.txt", "compact": True, "max_bytes": bad_mb},
            {"paths": ["big1.txt", "big2.txt"], "max_bytes": bad_mb},
            {"paths": ["big1.txt", "big2.txt"], "compact": True, "max_bytes": bad_mb},
            {"path": "big1.txt", "base": mb_base, "target": mb_new, "max_bytes": bad_mb},
            {"path": "big1.txt", "target_path": "big_tgt.txt", "max_bytes": bad_mb},
        ):
            mb_reqs.append({"jsonrpc": "2.0", "id": rid, "method": "tools/call", "params": {"name": "workspace_diff", "arguments": bad_arg}})
            bad_mcp_ids.append(rid)
            rid += 1

    single_ab_checks = []
    batch_ab_checks = []
    ov_top_ab_ids = []
    for mb_val in (256, 512, 4096):
        for s_arg in (
            {"path": "big1.txt", "max_bytes": mb_val},
            {"path": "big1.txt", "compact": True, "max_bytes": mb_val},
            {"path": long_rel, "max_bytes": mb_val},
            {"path": long_rel, "compact": True, "max_bytes": mb_val},
            {"path": long_rel, "base": mb_base, "target": mb_new, "max_bytes": mb_val},
            {"path": long_rel, "target_path": "big_tgt.txt", "max_bytes": mb_val},
        ):
            mb_reqs.append({"jsonrpc": "2.0", "id": rid, "method": "tools/call", "params": {"name": "workspace_diff", "arguments": s_arg}})
            single_ab_checks.append((rid, mb_val, s_arg))
            rid += 1
        for b_arg in (
            {"paths": ["big1.txt", "big2.txt"], "max_bytes": mb_val},
            {"paths": ["big1.txt", "big2.txt"], "compact": True, "max_bytes": mb_val},
            {"paths": ["big1.txt", long_rel], "max_bytes": mb_val},
            {"paths": ["big1.txt", long_rel], "compact": True, "max_bytes": mb_val},
            {"paths": many_mb_paths, "max_bytes": mb_val},
            {"paths": many_mb_paths, "compact": True, "max_bytes": mb_val},
            {"paths": overflow_batch_paths, "max_bytes": mb_val},
            {"paths": overflow_batch_paths, "compact": True, "max_bytes": mb_val},
        ):
            mb_reqs.append({"jsonrpc": "2.0", "id": rid, "method": "tools/call", "params": {"name": "workspace_diff", "arguments": b_arg}})
            batch_ab_checks.append((rid, mb_val, b_arg))
            if b_arg["paths"] is overflow_batch_paths and mb_val in (256, 512):
                ov_top_ab_ids.append((rid, mb_val))
            rid += 1
    for ov_arg in (
        {"paths": overflow_batch_paths, "max_bytes": 3900},
        {"paths": overflow_batch_paths, "compact": True, "max_bytes": 3900},
    ):
        mb_reqs.append({"jsonrpc": "2.0", "id": rid, "method": "tools/call", "params": {"name": "workspace_diff", "arguments": ov_arg}})
        ov_top_ab_ids.append((rid, 3900))
        rid += 1

    _, mb_by, _ = send_mcp_full(mnai_bin, mb_ws, mb_reqs, extra_args=["--read-only"])
    diff_tool_schema = [t for t in mb_by[1]["result"]["tools"] if t["name"] == "workspace_diff"][0]
    assert diff_tool_schema["inputSchema"]["properties"]["max_bytes"]["minimum"] == 256, diff_tool_schema
    for bid in bad_mcp_ids:
        assert mb_by[bid]["error"]["code"] == -32602 and "256" in mb_by[bid]["error"]["message"], (bid, mb_by[bid])
    for oid, mb_val, s_arg in single_ab_checks:
        inner_txt = mb_by[oid]["result"]["content"][0]["text"]
        inner_len = len(inner_txt.encode("utf-8"))
        assert inner_len <= 256, f"MCP workspace_diff max_bytes={mb_val} ({s_arg}) emitted {inner_len}B abstain JSON: {inner_txt}"
        parsed_ab = parse_mcp_payload(mb_by[oid])
        assert parsed_ab["status"] == "abstain" and parsed_ab["doNotRetryShell"] is True, (mb_val, s_arg, parsed_ab)
    for oid, mb_val, b_arg in batch_ab_checks:
        inner_txt = mb_by[oid]["result"]["content"][0]["text"]
        inner_len = len(inner_txt.encode("utf-8"))
        assert inner_len <= mb_val, f"MCP batch workspace_diff exceeded max_bytes={mb_val}: {inner_len}B"
        parsed_b = parse_mcp_payload(mb_by[oid])
        if parsed_b["status"] == "abstain":
            assert inner_len <= 256 and parsed_b["doNotRetryShell"] is True, (mb_val, inner_len, parsed_b)
        else:
            assert parsed_b["status"] == "ALLOW" and parsed_b["batch"] is True, (mb_val, parsed_b)
            abstain_items = [it for it in parsed_b["results"] if it.get("status") == "abstain"]
            assert len(abstain_items) >= 1, (mb_val, b_arg, parsed_b)
            for it in abstain_items:
                it_bytes = len(json.dumps(it, separators=(",", ":")).encode("utf-8"))
                assert it_bytes <= 256 and it["doNotRetryShell"] is True, (mb_val, it_bytes, it)
    for oid, mb_val in ov_top_ab_ids:
        inner_txt = mb_by[oid]["result"]["content"][0]["text"]
        inner_len = len(inner_txt.encode("utf-8"))
        parsed_ov = parse_mcp_payload(mb_by[oid])
        assert parsed_ov["status"] == "abstain" and parsed_ov["batch"] is True and parsed_ov["doNotRetryShell"] is True, (mb_val, parsed_ov)
        assert inner_len <= 256, f"MCP batch overflow abstain at max_bytes={mb_val} emitted {inner_len}B: {inner_txt}"

    # 8. F-P1-09 & F-P0-05: Multi-line diagnostics auto-detect with bare scalar/array/object line 1 + ANSI secret scan
    mixed_scalar_compiler = "123\nfoo.c:10:5: warning: unused variable 'x'\n"
    (ws / "mixed_diag.log").write_text(mixed_scalar_compiler, encoding="utf-8")
    for cli_dargs, d_stdin in (
        (["diagnostics", "--format", "auto", "mixed_diag.log"], None),
        (["diagnostics", "mixed_diag.log"], None),
        (["diagnostics", "--stdin", "--format", "auto"], mixed_scalar_compiler.encode("utf-8")),
        (["diagnostics", "--stdin", "--format", "auto"], b'true\nfoo.c:10:5: warning: unused variable \'x\'\n'),
        (["diagnostics", "--stdin", "--format", "auto"], b'"banner"\nfoo.c:10:5: warning: unused variable \'x\'\n'),
        (["diagnostics", "--stdin", "--format", "auto"], b'[1,2]\nfoo.c:10:5: warning: unused variable \'x\'\n'),
        (["diagnostics", "--stdin", "--format", "auto"], b'{"step":1}\nfoo.c:10:5: warning: unused variable \'x\'\n'),
    ):
        md_res = run_cmd([str(mnai_bin), *cli_dargs], cwd=ws, stdin_data=d_stdin)
        assert md_res.returncode == 0, (cli_dargs, md_res.stderr.decode())
        md_obj = json.loads(md_res.stdout.decode("utf-8"))
        assert md_obj["format"] == "compiler-text-v1" and md_obj["warning_count"] == 1, md_obj
        assert md_obj["groups"][0]["sample_locations"][0].startswith("foo.c:") and "unused variable 'x'" in md_obj["groups"][0]["message"], md_obj

    # Homogeneous numeric scalar & array JSONL STILL auto-detect as lossless jsonl (diagnostic-lines-v1)
    num_jsonl = b"123\n456\n123\n456\n"
    num_sha = hashlib.sha256(num_jsonl).hexdigest()
    nj_res = run_cmd([str(mnai_bin), "diagnostics", "--stdin", "--format", "auto"], cwd=ws, stdin_data=num_jsonl)
    assert nj_res.returncode == 0, nj_res.stderr.decode()
    nj_obj = json.loads(nj_res.stdout.decode("utf-8"))
    assert nj_obj["format"] == "diagnostic-lines-v1" and nj_obj["count"] == 4 and nj_obj["unique"] == 2 and nj_obj["sha256"] == num_sha

    # F-P1-09 Round 3: 65,537 homogeneous numeric JSONL lines stay JSONL in --format auto and exit 2 (ERR_DIAG), matching --format jsonl 1:1
    over_65536_jsonl = b"1\n" * 65537
    (ws / "over_65536.jsonl").write_bytes(over_65536_jsonl)
    ov_jsonl = run_cmd([str(mnai_bin), "diagnostics", "--format", "jsonl", "over_65536.jsonl"], cwd=ws)
    assert ov_jsonl.returncode == 2 and ov_jsonl.stdout == b"" and b"ERR_DIAG" in ov_jsonl.stderr, (ov_jsonl.returncode, ov_jsonl.stdout, ov_jsonl.stderr)
    for ov_args, ov_in in (
        (["diagnostics", "--format", "auto", "over_65536.jsonl"], None),
        (["diagnostics", "over_65536.jsonl"], None),
        (["diagnostics", "--stdin", "--format", "auto"], over_65536_jsonl),
        (["diagnostics", "--stdin", "--format", "jsonl"], over_65536_jsonl),
    ):
        ov_res = run_cmd([str(mnai_bin), *ov_args], cwd=ws, stdin_data=ov_in)
        assert ov_res.returncode == 2 and ov_res.stdout == b"" and ov_res.stderr == ov_jsonl.stderr, (ov_args, ov_res.returncode, ov_res.stdout, ov_res.stderr)

    # R4-P1-01 Round 4: 256 numeric lines + compiler warning on line 257 must still classify as compiler-text-v1 in auto mode
    warn_line_257 = ("1\n" * 256) + "foo.c:10:5: warning: unused variable 'x'\n"
    (ws / "warn_line_257.log").write_text(warn_line_257, encoding="utf-8")
    for w257_args, w257_in in (
        (["diagnostics", "--format", "auto", "warn_line_257.log"], None),
        (["diagnostics", "warn_line_257.log"], None),
        (["diagnostics", "--stdin", "--format", "auto"], warn_line_257.encode("utf-8")),
    ):
        w257_res = run_cmd([str(mnai_bin), *w257_args], cwd=ws, stdin_data=w257_in)
        assert w257_res.returncode == 0, (w257_args, w257_res.stderr.decode())
        w257_obj = json.loads(w257_res.stdout.decode("utf-8"))
        assert w257_obj["format"] == "compiler-text-v1" and w257_obj["warning_count"] == 1, w257_obj
        assert w257_obj["groups"][0]["sample_locations"][0].startswith("foo.c:") and "unused variable 'x'" in w257_obj["groups"][0]["message"], w257_obj

    ansi_split_tok = "gh\x1b[31mp_ansiSkippedSecret777777"
    ansi_diag_raw = f"foo.c:1:1: warning: w [-Wtest]\nunparsed tail {ansi_split_tok}\n".encode("utf-8")
    ansi_diag_sha = hashlib.sha256(ansi_diag_raw).hexdigest()
    ansi_san_raw = (
        "==5==ERROR: AddressSanitizer: heap-use-after-free on address 0x10\n"
        "READ of size 4 at 0x10 thread T0\n"
        "    #0 0x401000 in f /ci/a.c:1:1\n"
        "Shadow bytes around the buggy address:\n"
        f"  0x0c00: fa {ansi_split_tok}\n"
        "SUMMARY: AddressSanitizer: heap-use-after-free /ci/a.c:1 in f\n"
    ).encode("utf-8")
    ansi_san_sha = hashlib.sha256(ansi_san_raw).hexdigest()

    _, md_mcp, _ = send_mcp_full(mnai_bin, ws, [
        {"jsonrpc": "2.0", "id": 1, "method": "tools/call", "params": {"name": "workspace_diagnostics", "arguments": {
            "source": mixed_scalar_compiler, "format": "auto",
        }}},
        {"jsonrpc": "2.0", "id": 2, "method": "tools/call", "params": {"name": "workspace_diagnostics", "arguments": {
            "source": "123\n456\n123\n", "format": "auto",
        }}},
        {"jsonrpc": "2.0", "id": 3, "method": "tools/call", "params": {"name": "workspace_diagnostics", "arguments": {
            "source": ansi_diag_raw.decode("utf-8"), "include_breakdowns": True,
        }}},
        {"jsonrpc": "2.0", "id": 4, "method": "tools/call", "params": {"name": "workspace_sanitizer", "arguments": {
            "source": ansi_san_raw.decode("utf-8"),
        }}},
        {"jsonrpc": "2.0", "id": 5, "method": "tools/call", "params": {"name": "workspace_diagnostics", "arguments": {
            "path": "over_65536.jsonl", "format": "auto",
        }}},
        {"jsonrpc": "2.0", "id": 6, "method": "tools/call", "params": {"name": "workspace_diagnostics", "arguments": {
            "path": "over_65536.jsonl", "format": "jsonl",
        }}},
        {"jsonrpc": "2.0", "id": 7, "method": "tools/call", "params": {"name": "workspace_diagnostics", "arguments": {
            "source": warn_line_257, "format": "auto",
        }}},
        {"jsonrpc": "2.0", "id": 8, "method": "tools/call", "params": {"name": "workspace_diagnostics", "arguments": {
            "path": "warn_line_257.log", "format": "auto",
        }}},
    ], extra_args=["--read-only"])
    assert parse_mcp_payload(md_mcp[1])["format"] == "compiler-text-v1" and parse_mcp_payload(md_mcp[1])["warning_count"] == 1
    assert parse_mcp_payload(md_mcp[2])["format"] == "diagnostic-lines-v1" and parse_mcp_payload(md_mcp[2])["unique"] == 2
    ad_out = parse_mcp_payload(md_mcp[3])
    as_out = parse_mcp_payload(md_mcp[4])
    assert ad_out["sha256"] == "[REDACTED]" and ansi_diag_sha not in json.dumps(ad_out) and "ansiSkippedSecret" not in json.dumps(ad_out)
    assert as_out["sha256"] == "[REDACTED]" and ansi_san_sha not in json.dumps(as_out) and "ansiSkippedSecret" not in json.dumps(as_out)
    assert md_mcp[5]["error"] == md_mcp[6]["error"] == {"code": -32001, "message": "DENY"}, (md_mcp[5], md_mcp[6])
    for w257_mid in (7, 8):
        w257_mcp = parse_mcp_payload(md_mcp[w257_mid])
        assert w257_mcp["format"] == "compiler-text-v1" and w257_mcp["warning_count"] == 1, w257_mcp
        assert w257_mcp["groups"][0]["sample_locations"][0].startswith("foo.c:") and "unused variable 'x'" in w257_mcp["groups"][0]["message"], w257_mcp

    # 9. F-P0-02 (& R2-NEW-01): On-disk .mnai-stage/.prev/ backup restoration during 2-file stage-batch restage failure
    sb_ws = ws / "sb_prev_ws"
    sb_ws.mkdir()
    (sb_ws / "r1.txt").write_text("r1_live_base\n", encoding="utf-8")
    (sb_ws / "r2.txt").write_text("r2_live_base\n", encoding="utf-8")
    (sb_ws / ".mnai-bak-1-0").write_text("unrelated_user_backup_keep\n", encoding="utf-8")

    # Initial stage of file #1 ("r1_v1\n") with checkpoint
    assert run_cmd([str(mnai_bin), "stage", "--checkpoint", "r1.txt", "r1_v1\n"], cwd=sb_ws).returncode == 0
    r1_stg = sb_ws / ".mnai-stage" / "s_r1.txt.stg"
    r2_stg = sb_ws / ".mnai-stage" / "s_r2.txt.stg"
    cp_file = sb_ws / ".mnai-stage" / "checkpoint.json"
    prev_dir = sb_ws / ".mnai-stage" / ".prev"
    stx_file = sb_ws / ".mnai-stage" / ".mnai-stage-tx"
    orig_cp_bytes = cp_file.read_bytes()
    assert r1_stg.read_bytes() == b"r1_v1\n" and not r2_stg.exists()

    # (a) Pre-commit failure on file #2 (stale expected_base_sha256): file #1 stays "r1_v1\n"
    _, sb_pre, _ = send_mcp_full(mnai_bin, sb_ws, [
        {"jsonrpc": "2.0", "id": 1, "method": "tools/call", "params": {"name": "workspace_stage_edit", "arguments": {
            "dry_run": False,
            "files": [
                {"path": "r1.txt", "content": "r1_v2_should_not_persist\n"},
                {"path": "r2.txt", "expected_base_sha256": "0" * 64, "content": "r2_v1\n"},
            ],
        }}},
    ], extra_args=["--allow-stage"])
    assert sb_pre[1]["error"]["code"] == -32001
    assert r1_stg.read_bytes() == b"r1_v1\n" and not r2_stg.exists()
    assert not stx_file.exists() and (not prev_dir.exists() or list(prev_dir.iterdir()) == [])

    # (b) Post-publish failure after file #1 is backed up to .prev/ and overwritten on disk (workspace symlink trips checkpoint)
    if os.name != "nt":
        sym_trip = sb_ws / "trip_ckpt_sym"
        os.symlink("r1.txt", sym_trip)
        try:
            _, sb_post, _ = send_mcp_full(mnai_bin, sb_ws, [
                {"jsonrpc": "2.0", "id": 1, "method": "tools/call", "params": {"name": "workspace_stage_edit", "arguments": {
                    "dry_run": False,
                    "checkpoint": True,
                    "files": [
                        {"path": "r1.txt", "content": "r1_v2_overwritten_then_restored\n"},
                        {"path": "r2.txt", "content": "r2_v1_published_then_unlinked\n"},
                    ],
                }}},
            ], extra_args=["--allow-stage"])
            assert sb_post[1]["error"]["code"] in (-32001, -32002), sb_post[1]
            assert r1_stg.read_bytes() == b"r1_v1\n", f"file #1 previous staged content not restored: {r1_stg.read_bytes()!r}"
            assert not r2_stg.exists(), "newly published file #2 proposal must be unlinked on rollback"
            assert cp_file.read_bytes() == orig_cp_bytes, "previous checkpoint.json must remain intact on rollback"
            assert not stx_file.exists(), ".mnai-stage-tx must be unlinked after rollback"
            assert prev_dir.is_dir() and list(prev_dir.iterdir()) == [], f".prev must be emptied after rollback: {list(prev_dir.iterdir())}"
        finally:
            sym_trip.unlink(missing_ok=True)

    # (c) Direct mid-publish failure specifically ON file #2 (UF_IMMUTABLE on s_r2.txt.stg after file #1 is overwritten!)
    assert run_cmd([str(mnai_bin), "stage", "r2.txt", "r2_v1\n"], cwd=sb_ws).returncode == 0
    assert r2_stg.read_bytes() == b"r2_v1\n"
    if hasattr(os, "chflags") and hasattr(stat, "UF_IMMUTABLE"):
        try:
            os.chflags(r2_stg, stat.UF_IMMUTABLE)
            uchg_stg = True
        except OSError:
            uchg_stg = False
        if uchg_stg:
            try:
                _, sb_mid, _ = send_mcp_full(mnai_bin, sb_ws, [
                    {"jsonrpc": "2.0", "id": 1, "method": "tools/call", "params": {"name": "workspace_stage_edit", "arguments": {
                        "dry_run": False,
                        "files": [
                            {"path": "r1.txt", "content": "r1_v2_mid_batch_rollback\n"},
                            {"path": "r2.txt", "content": "r2_v2_hits_immutable\n"},
                        ],
                    }}},
                ], extra_args=["--allow-stage"])
                assert "error" in sb_mid[1], sb_mid[1]
                assert r1_stg.read_bytes() == b"r1_v1\n", f"file #1 not restored from .prev on file #2 publish failure: {r1_stg.read_bytes()!r}"
                assert r2_stg.read_bytes() == b"r2_v1\n"
                assert not stx_file.exists(), ".mnai-stage-tx must be cleaned up"
                assert not prev_dir.exists() or list(prev_dir.iterdir()) == [], f".prev not cleaned up: {list(prev_dir.iterdir())}"
            finally:
                os.chflags(r2_stg, 0)

    # Verify stage remains completely healthy & unrelated .mnai-bak-1-0 file is preserved across apply --all
    st_after_rb = json.loads(run_cmd([str(mnai_bin), "stage-status", "--json"], cwd=sb_ws).stdout.decode("utf-8"))
    assert st_after_rb["staged_count"] == 2 and st_after_rb["clean_count"] == 2, st_after_rb
    ap_after_rb = json.loads(run_cmd([str(mnai_bin), "apply", "--all", "--receipt", st_after_rb["stage_receipt"]], cwd=sb_ws).stdout.decode("utf-8"))
    assert ap_after_rb["applied"] is True and ap_after_rb["applied_count"] == 2
    assert (sb_ws / "r1.txt").read_text(encoding="utf-8") == "r1_v1\n"
    assert (sb_ws / "r2.txt").read_text(encoding="utf-8") == "r2_v1\n"
    assert (sb_ws / ".mnai-bak-1-0").read_text(encoding="utf-8") == "unrelated_user_backup_keep\n"

    return "sort_num_first_desc=ok hook_primary_op=ok sterbenz_b64=ok fresh_no_stage_apply=ok flock_batch_sh=ok utf8_neg_class=ok max_bytes_256=ok diag_scalar_auto=ok prev_restage_rollback=ok"


def check_21_v060_batch_compound_stage_and_compact_mcp(mnai_bin, ws):
    # =========================================================================
    # Pillar 1: Heterogeneous workspace_batch (MCP + CLI --json / --stdin)
    # =========================================================================
    ws1 = ws / "p1_batch"
    ws1.mkdir()
    src_dir = ws1 / "src"
    src_dir.mkdir()
    (src_dir / "alpha.c").write_text(
        "int a1(void) { return 1; }\n"
        "int a2(void) { return 2; }\n"
        "int target_hit_a(void) { return 3; }\n"
        "int a4(void) { return 4; }\n"
        "int a5(void) { return 5; }\n",
        encoding="utf-8",
    )
    (src_dir / "beta.c").write_text(
        "int b1(void) { return 10; }\n"
        "int target_hit_b(void) { return 20; }\n"
        "int b3(void) { return 30; }\n",
        encoding="utf-8",
    )
    (ws1 / "diag.txt").write_text(
        "src/alpha.c:3:5: error: undeclared identifier 'x'\n"
        "src/beta.c:2:5: warning: unused variable 'y'\n",
        encoding="utf-8",
    )
    (ws1 / "san.txt").write_text(
        "==12345==ERROR: AddressSanitizer: stack-buffer-overflow on address 0x7fff0010\n"
        "    #0 0x10042 in target_hit_a src/alpha.c:3\n",
        encoding="utf-8",
    )
    (ws1 / "data.csv").write_text("k,v\na,1\nb,2\n", encoding="utf-8")
    (ws1 / "clean.txt").write_text("clean_line_1\nclean_line_2\n", encoding="utf-8")
    dotenv_secret = "V060_DOTENV_SECRET_999"
    (ws1 / ".env").write_text(f"API_KEY={dotenv_secret}\n", encoding="utf-8")
    inline_sec_tok = "sk" + "-liveinline1234567890abcd"
    inline_sec_path = ws1 / "secret_inline.txt"
    inline_sec_path.write_text(f"header\ntok={inline_sec_tok}\n", encoding="utf-8")
    inline_sec_sha = hashlib.sha256(inline_sec_path.read_bytes()).hexdigest()
    has_sym = False
    if os.name != "nt":
        os.symlink("clean.txt", ws1 / "link_to_clean.txt")
        has_sym = True

    # Stage an edit to src/alpha.c so diff op inside heterogeneous batch produces a live diff
    st_a = run_cmd(
        [str(mnai_bin), "stage", "src/alpha.c",
         "int a1(void) { return 1; }\nint a2(void) { return 22; }\n"
         "int target_hit_a(void) { return 3; }\nint a4(void) { return 4; }\nint a5(void) { return 5; }\n"],
        cwd=ws1,
    )
    assert st_a.returncode == 0, st_a.stderr.decode()

    # 1a. Multi-op heterogeneous batch (flat-lifted + args:{} + aliases + default id "0" + $refs)
    het_batch = {
        "ops": [
            {"op": "list", "path": "src"},
            {"id": "srch", "op": "workspace_search", "args": {"pattern": "target_hit", "path": "src"}},
            {"id": "r_list", "op": "read", "reads_from": "0.files"},
            {"id": "r_srch", "op": "workspace_read", "reads_from": {"ref": "srch.match_ranges", "max_items": 4, "context_lines": 2}},
            {"id": "d1", "op": "diag", "path": "diag.txt"},
            {"id": "r_diag", "op": "read", "reads_from": "d1.diag_files"},
            {"id": "s1", "op": "san", "path": "san.txt"},
            {"id": "df1", "op": "diff", "path": "src/alpha.c"},
            {"id": "g1", "op": "guard", "paths_from": "0.files"},
            {"id": "q1", "op": "query", "path": "data.csv", "queries": [{"id": "qb", "filters": [{"field": "k", "op": "eq", "value": "b"}]}]},
        ],
    }
    _, by_het, _ = send_mcp_full(mnai_bin, ws1, [
        {"jsonrpc": "2.0", "id": 1, "method": "tools/call", "params": {"name": "workspace_batch", "arguments": het_batch}},
    ], extra_args=["--read-only"])
    het_obj = parse_mcp_payload(by_het[1])
    assert het_obj["status"] == "ALLOW" and het_obj["ops_executed"] == 10 and het_obj["ops_total"] == 10 and het_obj["truncated"] is False, het_obj
    by_op_id = {it["id"]: it for it in het_obj["results"]}
    assert [it["id"] for it in het_obj["results"]] == ["0", "srch", "r_list", "r_srch", "d1", "r_diag", "s1", "df1", "g1", "q1"]
    assert all(it["status"] == "ALLOW" for it in het_obj["results"]), het_obj
    assert by_op_id["r_list"]["from"] == {"ref": "0.files", "n": 2, "truncated": False}
    assert by_op_id["r_list"]["result"]["ok_count"] == 2
    assert by_op_id["r_srch"]["from"] == {"ref": "srch.match_ranges", "n": 2, "truncated": False}
    assert by_op_id["r_srch"]["result"]["ok_count"] == 2
    assert "target_hit_a" in by_op_id["r_srch"]["result"]["results"][0]["content"]
    assert by_op_id["r_diag"]["from"] == {"ref": "d1.diag_files", "n": 2, "truncated": False}
    assert by_op_id["s1"]["result"]["error_kind"] == "stack-buffer-overflow"
    assert by_op_id["df1"]["result"]["changed"] is True and "+int a2(void) { return 22; }" in by_op_id["df1"]["result"]["diff"]
    assert by_op_id["g1"]["from"] == {"ref": "0.files", "n": 2, "truncated": False}
    assert by_op_id["g1"]["result"]["clean_count"] == 2
    assert by_op_id["q1"]["result"]["results"][0]["rows"] == [{"k": "b", "v": "2"}]

    # 1b. CLI mnai batch --json AND mnai batch --stdin exact parity with MCP workspace_batch
    het_json_s = json.dumps(het_batch)
    cli_j = run_cmd([str(mnai_bin), "batch", "--json", het_json_s], cwd=ws1)
    assert cli_j.returncode == 0, cli_j.stderr.decode()
    assert json.loads(cli_j.stdout.decode("utf-8")) == het_obj
    cli_in = run_cmd([str(mnai_bin), "batch", "--stdin"], cwd=ws1, stdin_data=het_json_s.encode("utf-8"))
    assert cli_in.returncode == 0, cli_in.stderr.decode()
    assert json.loads(cli_in.stdout.decode("utf-8")) == het_obj

    # 1c. Forbidden ops -> -32001 BEFORE -32602 over MCP AND exit 2 + DENY on CLI (even with bogus args)
    forbidden_ops = [
        "stage_edit", "workspace_stage_edit", "checkpoint", "session_checkpoint",
        "batch", "apply", "discard", "stage-status", "hook",
        "Stage_Edit", "workspace_workspace_apply", "stage-edit",
    ]
    forb_reqs = [
        {"jsonrpc": "2.0", "id": idx + 1, "method": "tools/call", "params": {
            "name": "workspace_batch",
            "arguments": {"ops": [{"op": fop, "bogus_arg": 123, "reads_from": "99.files"}]},
        }}
        for idx, fop in enumerate(forbidden_ops)
    ]
    forb_reqs.extend([
        {"jsonrpc": "2.0", "id": len(forbidden_ops) + 1, "method": "tools/call", "params": {
            "name": "workspace_batch",
            "arguments": {"ops": [{"op": "apply"}], "max_bytes": 1},
        }},
        {"jsonrpc": "2.0", "id": len(forbidden_ops) + 2, "method": "tools/call", "params": {
            "name": "workspace_batch",
            "arguments": {"ops": [{"op": "read", "path": "clean.txt", "bogus": "sk" + "-liveabc12345678901234"}]},
        }},
    ])
    _, by_forb, _ = send_mcp_full(mnai_bin, ws1, forb_reqs, extra_args=["--allow-stage"])
    for idx, fop in enumerate(forbidden_ops):
        assert by_forb[idx + 1]["error"]["code"] == -32001, f"forbidden op {fop} must return -32001: {by_forb[idx + 1]}"
        cli_f = run_cmd([str(mnai_bin), "batch", "--json", json.dumps({"ops": [{"op": fop, "bogus_arg": 1}]})], cwd=ws1)
        assert cli_f.returncode == 2 and cli_f.stderr.decode("utf-8").strip() == "DENY", (fop, cli_f.returncode, cli_f.stderr)
    assert by_forb[len(forbidden_ops) + 1]["error"]["code"] == -32001, by_forb[len(forbidden_ops) + 1]
    assert by_forb[len(forbidden_ops) + 2]["error"]["code"] == -32001, by_forb[len(forbidden_ops) + 2]

    # 1d. Invalid $ref cases -> -32602
    bad_ref_cases = [
        ("forward_ref", [{"id": "a", "op": "read", "reads_from": "b.files"}, {"id": "b", "op": "list", "path": "src"}]),
        ("self_ref", [{"id": "a", "op": "read", "reads_from": "a.files"}]),
        ("unknown_id", [{"id": "a", "op": "read", "reads_from": "nope.files"}]),
        ("dup_id_explicit", [{"id": "a", "op": "list", "path": "src"}, {"id": "a", "op": "list", "path": "src"}]),
        ("dup_id_synth0", [{"op": "list", "path": "src"}, {"id": "0", "op": "list", "path": "src"}]),
        ("dot_in_id", [{"id": "a.b", "op": "list", "path": "src"}]),
        ("summary_only_list_files", [{"id": "l", "op": "list", "path": "src", "summary_only": True}, {"id": "r", "op": "read", "reads_from": "l.files"}]),
        ("count_only_search_mr", [{"id": "s", "op": "search", "pattern": "target_hit", "path": "src", "count_only": True}, {"id": "r", "op": "read", "reads_from": "s.match_ranges"}]),
        ("group_matches_search_mr", [{"id": "s", "op": "search", "pattern": "target_hit", "path": "src", "group_matches": True}, {"id": "r", "op": "read", "reads_from": "s.match_ranges"}]),
        ("mr_into_diff", [{"id": "s", "op": "search", "pattern": "target_hit", "path": "src"}, {"id": "d", "op": "diff", "paths_from": "s.match_ranges"}]),
        ("mr_into_guard", [{"id": "s", "op": "search", "pattern": "target_hit", "path": "src"}, {"id": "g", "op": "guard_scan", "paths_from": "s.match_ranges"}]),
        ("mr_into_query", [{"id": "s", "op": "search", "pattern": "target_hit", "path": "src"}, {"id": "q", "op": "query", "reads_from": "s.match_ranges"}]),
        ("mr_with_start_line", [{"id": "s", "op": "search", "pattern": "target_hit", "path": "src"}, {"id": "r", "op": "read", "reads_from": "s.match_ranges", "start_line": 1}]),
        ("scalar_ref_pattern", [{"id": "l", "op": "list", "path": "src"}, {"id": "s", "op": "search", "pattern": {"$ref": "l.files"}}]),
        ("scalar_ref_filters", [{"id": "l", "op": "list", "path": "src"}, {"id": "q", "op": "query", "path": "data.csv", "queries": [{"id": "q1", "filters": [{"field": "k", "op": "eq", "value": {"$ref": "l.files"}}]}]}]),
        ("scalar_ref_path", [{"id": "l", "op": "list", "path": "src"}, {"id": "r", "op": "read", "path": {"$ref": "l.files"}}]),
        ("max_items_0", [{"id": "l", "op": "list", "path": "src"}, {"id": "r", "op": "read", "reads_from": {"ref": "l.files", "max_items": 0}}]),
        ("max_items_33", [{"id": "l", "op": "list", "path": "src"}, {"id": "r", "op": "read", "reads_from": {"ref": "l.files", "max_items": 33}}]),
    ]
    bad_ref_reqs = [
        {"jsonrpc": "2.0", "id": idx + 1, "method": "tools/call", "params": {"name": "workspace_batch", "arguments": {"ops": ops}}}
        for idx, (_, ops) in enumerate(bad_ref_cases)
    ]
    _, by_bref, _ = send_mcp_full(mnai_bin, ws1, bad_ref_reqs, extra_args=["--read-only"])
    for idx, (label, _) in enumerate(bad_ref_cases):
        assert by_bref[idx + 1]["error"]["code"] == -32602, f"{label} expected -32602, got {by_bref[idx + 1]}"

    # 1e. Upstream denied / failed $ref -> downstream per-op DENY with reason: upstream_ref_unavailable
    _, by_up, _ = send_mcp_full(mnai_bin, ws1, [
        {"jsonrpc": "2.0", "id": 1, "method": "tools/call", "params": {"name": "workspace_batch", "arguments": {"ops": [
            {"id": "ok", "op": "read", "path": "clean.txt"},
            {"id": "bad_l", "op": "list", "path": ".env"},
            {"id": "cons1", "op": "read", "reads_from": "bad_l.files"},
        ]}}},
        {"jsonrpc": "2.0", "id": 2, "method": "tools/call", "params": {"name": "workspace_batch", "arguments": {"ops": [
            {"id": "bad_d", "op": "diag", "path": "does_not_exist.txt"},
            {"id": "cons2", "op": "read", "reads_from": "bad_d.diag_files"},
        ]}}},
    ], extra_args=["--read-only"])
    up1 = {it["id"]: it for it in parse_mcp_payload(by_up[1])["results"]}
    assert up1["ok"]["status"] == "ALLOW" and up1["bad_l"]["status"] == "DENY"
    assert up1["cons1"]["status"] == "DENY" and up1["cons1"]["result"]["reason"] == "upstream_ref_unavailable"
    up2 = {it["id"]: it for it in parse_mcp_payload(by_up[2])["results"]}
    assert up2["bad_d"]["status"] in ("ERROR", "DENY")
    assert up2["cons2"]["status"] == "DENY" and up2["cons2"]["result"]["reason"] == "upstream_ref_unavailable"

    # 1f. Static security pre-scan + zero-oracle mixed batch + inline secret + closed sha256 oracle
    inline_req_tok = "sk" + "-testsecret1234567890"
    mixed_ops = [
        {"id": "s", "op": "read", "path": ".env"},
        {"id": "ok", "op": "read", "path": "clean.txt"},
    ]
    if has_sym:
        mixed_ops.append({"id": "sym", "op": "read", "path": "link_to_clean.txt"})
    sec_res, by_sec, _ = send_mcp_full(mnai_bin, ws1, [
        {"jsonrpc": "2.0", "id": 1, "method": "tools/call", "params": {"name": "workspace_batch", "arguments": {"ops": [{"op": "read", "path": ".env"}]}}},
        {"jsonrpc": "2.0", "id": 2, "method": "tools/call", "params": {"name": "workspace_batch", "arguments": {"ops": [{"op": "list", "path": ".env"}, {"op": "read", "reads_from": "0.files"}]}}},
        {"jsonrpc": "2.0", "id": 3, "method": "tools/call", "params": {"name": "workspace_batch", "arguments": {"ops": mixed_ops}}},
        {"jsonrpc": "2.0", "id": 4, "method": "tools/call", "params": {"name": "workspace_batch", "arguments": {"ops": [{"op": "search", "pattern": inline_req_tok}]}}},
        {"jsonrpc": "2.0", "id": 5, "method": "tools/call", "params": {"name": "workspace_batch", "arguments": {"ops": [
            {"id": "l", "op": "list", "path": ".", "verbose": True},
            {"id": "g", "op": "guard_scan", "path": "secret_inline.txt"},
        ]}}},
    ], extra_args=["--read-only"])
    sec_raw = sec_res.stdout.decode("utf-8")
    assert dotenv_secret not in sec_raw and inline_sec_tok not in sec_raw and inline_sec_sha not in sec_raw
    assert by_sec[1]["error"]["code"] == -32001, "all-secret batch must hard-deny"
    assert by_sec[2]["error"]["code"] == -32001, "all-secret + trailing $ref batch must hard-deny"
    mix_res = {it["id"]: it for it in parse_mcp_payload(by_sec[3])["results"]}
    assert mix_res["s"]["status"] == "DENY" and "NOT_FOUND" not in json.dumps(mix_res["s"])
    assert mix_res["ok"]["status"] == "ALLOW" and "clean_line_1" in mix_res["ok"]["result"]["content"]
    if has_sym:
        assert mix_res["sym"]["status"] == "DENY" and "NOT_FOUND" not in json.dumps(mix_res["sym"])
    assert by_sec[4]["error"]["code"] == -32001, "inline secret token in batch request must hard-deny"
    ora_res = {it["id"]: it for it in parse_mcp_payload(by_sec[5])["results"]}
    list_by_path = {e["path"]: e for e in ora_res["l"]["result"]["entries"]}
    assert ".env" not in list_by_path and "secret_inline.txt" in list_by_path
    assert list_by_path["secret_inline.txt"].get("sha256") == "[REDACTED]", list_by_path["secret_inline.txt"]
    assert ora_res["g"]["result"].get("sha256") == "[REDACTED]", ora_res["g"]

    # 1g. Budget caps, max_bytes validation, shared 4M NFA cap, stop_on_error:true
    for bad_mb in (255, 0, -1, "256"):
        cli_mb = run_cmd([str(mnai_bin), "batch", "--json", json.dumps({"max_bytes": bad_mb, "ops": [{"op": "read", "path": "clean.txt"}]})], cwd=ws1)
        assert cli_mb.returncode == 2, f"CLI batch max_bytes={bad_mb} expected exit 2, got {cli_mb.returncode}"
    _, by_bud, _ = send_mcp_full(mnai_bin, ws1, [
        {"jsonrpc": "2.0", "id": 1, "method": "tools/call", "params": {"name": "workspace_batch", "arguments": {"max_bytes": 255, "ops": [{"op": "read", "path": "clean.txt"}]}}},
        {"jsonrpc": "2.0", "id": 2, "method": "tools/call", "params": {"name": "workspace_batch", "arguments": {"max_bytes": 0, "ops": [{"op": "read", "path": "clean.txt"}]}}},
        {"jsonrpc": "2.0", "id": 3, "method": "tools/call", "params": {"name": "workspace_batch", "arguments": {"max_bytes": -1, "ops": [{"op": "read", "path": "clean.txt"}]}}},
        {"jsonrpc": "2.0", "id": 4, "method": "tools/call", "params": {"name": "workspace_batch", "arguments": {"max_bytes": "256", "ops": [{"op": "read", "path": "clean.txt"}]}}},
        {"jsonrpc": "2.0", "id": 5, "method": "tools/call", "params": {"name": "workspace_batch", "arguments": {"max_bytes": 256, "ops": het_batch["ops"]}}},
        {"jsonrpc": "2.0", "id": 6, "method": "tools/call", "params": {"name": "workspace_batch", "arguments": {"max_bytes": 300, "ops": het_batch["ops"]}}},
        {"jsonrpc": "2.0", "id": 7, "method": "tools/call", "params": {"name": "workspace_batch", "arguments": {"max_bytes": 512, "ops": het_batch["ops"]}}},
        {"jsonrpc": "2.0", "id": 8, "method": "tools/call", "params": {"name": "workspace_batch", "arguments": {
            "stop_on_error": True,
            "ops": [
                {"id": "o1", "op": "read", "path": "clean.txt"},
                {"id": "o2", "op": "read", "path": ".env"},
                {"id": "o3", "op": "read", "path": "clean.txt"},
            ],
        }}},
        {"jsonrpc": "2.0", "id": 9, "method": "tools/call", "params": {"name": "workspace_batch", "arguments": {
            "ops": [{"op": "search", "pattern": "target_hit", "path": "src"}],
            "max_bytes": 400,
        }}},
    ], extra_args=["--read-only"])
    for rid in (1, 2, 3, 4):
        assert by_bud[rid]["error"]["code"] == -32602, by_bud[rid]
    for rid, lim in ((5, 256), (6, 300), (7, 512)):
        inner_txt = by_bud[rid]["result"]["content"][0]["text"]
        assert len(inner_txt.encode("utf-8")) <= lim, f"max_bytes={lim} exceeded: {len(inner_txt.encode('utf-8'))}B"
        obj_b = parse_mcp_payload(by_bud[rid])
        if obj_b["ops_executed"] == 0:
            assert obj_b["status"] == "TRUNCATED" and obj_b["truncated"] is True and len(inner_txt.encode("utf-8")) <= 256
    soe_items = {it["id"]: it for it in parse_mcp_payload(by_bud[8])["results"]}
    assert soe_items["o1"]["status"] == "ALLOW" and soe_items["o2"]["status"] == "DENY" and soe_items["o3"]["status"] == "SKIPPED", soe_items
    p1_obj = parse_mcp_payload(by_bud[9])
    assert p1_obj["truncated"] is True and (
        (p1_obj["ops_executed"] == 0 and p1_obj["status"] == "TRUNCATED")
        or (p1_obj["ops_executed"] > 0 and p1_obj["results"][0]["status"] == "TRUNCATED")
    ), p1_obj

    # Shared 4,000,000-step Thompson NFA budget across multiple regex search ops in one batch
    nfa_dir = ws1 / "nfa"
    nfa_dir.mkdir()
    (nfa_dir / "heavy.txt").write_text(("a" * 100 + "\n") * 500, encoding="utf-8")
    heavy_pat = "a.*" * 12 + "Z"
    nfa_ops = [{"id": f"n{i}", "op": "search", "path": "nfa", "pattern": heavy_pat, "regex": True} for i in range(8)]
    t_nfa0 = time.perf_counter()
    _, by_nfa, _ = send_mcp_full(mnai_bin, ws1, [
        {"jsonrpc": "2.0", "id": 1, "method": "tools/call", "params": {"name": "workspace_batch", "arguments": {"ops": nfa_ops}}},
    ], extra_args=["--read-only"])
    t_nfa_s = time.perf_counter() - t_nfa0
    nfa_obj = parse_mcp_payload(by_nfa[1])
    assert t_nfa_s < 10.0, f"NFA batch ran too long: {t_nfa_s:.2f}s"
    assert nfa_obj["results"][0]["status"] == "ALLOW", nfa_obj["results"][0]
    assert any(
        it["status"] != "ALLOW" or it["result"].get("truncated") is True or it["result"].get("scan_complete") is False
        for it in nfa_obj["results"][1:]
    ), f"shared 4M NFA cap did not trigger across 8 heavy regex ops: {nfa_obj}"

    # =========================================================================
    # Pillar 2: Compound workspace_stage_edit (include_diff + checkpoint + max_bytes + stage_receipt)
    # =========================================================================
    ws2 = ws / "p2_stage"
    ws2.mkdir()
    (ws2 / "f1.txt").write_text("one\ntwo\nthree\n", encoding="utf-8")
    (ws2 / "f2.txt").write_text("red\ngreen\nblue\n", encoding="utf-8")
    (ws2 / "f3.txt").write_text("keep1\nkeep2\n", encoding="utf-8")

    # 2a. dry_run single-file + multi-file with include_diff + checkpoint (must NOT create .mnai-stage)
    _, by_p2_dry, _ = send_mcp_full(mnai_bin, ws2, [
        {"jsonrpc": "2.0", "id": 1, "method": "tools/list", "params": {}},
        {"jsonrpc": "2.0", "id": 2, "method": "tools/call", "params": {"name": "workspace_stage_edit", "arguments": {
            "path": "f1.txt", "dry_run": True, "include_diff": True, "checkpoint": True,
            "edits": [{"old_text": "two", "new_text": "TWO"}],
        }}},
        {"jsonrpc": "2.0", "id": 3, "method": "tools/call", "params": {"name": "workspace_stage_edit", "arguments": {
            "dry_run": True, "include_diff": True, "checkpoint": True,
            "files": [
                {"path": "f1.txt", "edits": [{"old_text": "two", "new_text": "TWO"}]},
                {"path": "f2.txt", "content": "red\nGREEN\nblue\n"},
            ],
        }}},
        # max_bytes floor (<256 -> -32602) and pre-lock abstain (256 -> TRUNCATED, staged:false, no .mnai-stage)
        {"jsonrpc": "2.0", "id": 4, "method": "tools/call", "params": {"name": "workspace_stage_edit", "arguments": {
            "path": "f1.txt", "dry_run": False, "content": "x\n", "max_bytes": 255,
        }}},
        {"jsonrpc": "2.0", "id": 5, "method": "tools/call", "params": {"name": "workspace_stage_edit", "arguments": {
            "path": "f1.txt", "dry_run": False, "content": "one\nTWO\nthree\n",
            "include_diff": True, "checkpoint": True, "max_bytes": 256,
        }}},
        {"jsonrpc": "2.0", "id": 6, "method": "tools/call", "params": {"name": "workspace_stage_edit", "arguments": {
            "dry_run": False, "include_diff": True, "checkpoint": True, "max_bytes": 256,
            "files": [
                {"path": "f1.txt", "content": "one\nTWO\nthree\n"},
                {"path": "f2.txt", "content": "red\nGREEN\nblue\n"},
            ],
        }}},
    ], extra_args=["--allow-stage"])

    # Verify workspace_stage_edit schema advertises max_bytes (minimum: 256), include_diff, checkpoint
    se_schema = [t for t in by_p2_dry[1]["result"]["tools"] if t["name"] == "workspace_stage_edit"][0]["inputSchema"]["properties"]
    assert se_schema["max_bytes"]["minimum"] == 256, se_schema["max_bytes"]
    assert "include_diff" in se_schema and "checkpoint" in se_schema

    assert not (ws2 / ".mnai-stage").exists(), "dry_run + max_bytes abstain must NOT create .mnai-stage"
    for rid in (2, 3):
        d_obj = parse_mcp_payload(by_p2_dry[rid])
        assert d_obj["dry_run"] is True and d_obj["staged"] is False and d_obj["checkpoint_recorded"] is False, d_obj
        assert len(d_obj.get("stage_receipt", "")) == 64, d_obj
        assert len(d_obj.get("workspace_sha256", "")) == 64, d_obj
        assert d_obj["checkpoint"]["recorded"] is False
        assert d_obj["checkpoint"]["workspace_sha256"] == d_obj["workspace_sha256"]
    assert by_p2_dry[4]["error"]["code"] == -32602
    cli_mb255 = run_cmd([str(mnai_bin), "stage", "--max-bytes", "255", "f1.txt", "x\n"], cwd=ws2)
    assert cli_mb255.returncode == 2
    for rid in (5, 6):
        ab_txt = by_p2_dry[rid]["result"]["content"][0]["text"]
        assert len(ab_txt.encode("utf-8")) <= 256, f"stage abstain >256 B: {len(ab_txt.encode('utf-8'))}"
        ab_obj = parse_mcp_payload(by_p2_dry[rid])
        assert ab_obj["status"] == "TRUNCATED" and ab_obj["staged"] is False and ab_obj["live_untouched"] is True, ab_obj
    assert not (ws2 / ".mnai-stage").exists(), "live max_bytes=256 abstain must not create .mnai-stage"

    # 2b. Live single-file stage with include_diff + checkpoint -> verify workspace_sha256, checkpoint.json, stage_receipt, clean tx/.prev
    _, by_p2_s1, _ = send_mcp_full(mnai_bin, ws2, [
        {"jsonrpc": "2.0", "id": 1, "method": "tools/call", "params": {"name": "workspace_stage_edit", "arguments": {
            "path": "f1.txt", "dry_run": False, "include_diff": True, "checkpoint": True,
            "edits": [{"old_text": "two", "new_text": "TWO_S1"}],
        }}},
    ], extra_args=["--allow-stage"])
    s1_obj = parse_mcp_payload(by_p2_s1[1])
    cp1_disk = json.loads((ws2 / ".mnai-stage" / "checkpoint.json").read_text(encoding="utf-8"))
    assert s1_obj["staged"] is True and s1_obj["checkpoint_recorded"] is True and s1_obj["checkpoint"]["recorded"] is True
    assert s1_obj["workspace_sha256"] == s1_obj["checkpoint"]["workspace_sha256"] == cp1_disk["workspace_sha256"]
    st1_cli = json.loads(run_cmd([str(mnai_bin), "stage-status", "--json"], cwd=ws2).stdout.decode("utf-8"))
    assert s1_obj["stage_receipt"] == st1_cli["stage_receipt"]
    assert not (ws2 / ".mnai-stage" / ".mnai-stage-tx").exists()
    assert not (ws2 / ".mnai-stage" / ".prev").exists() or list((ws2 / ".mnai-stage" / ".prev").iterdir()) == []
    assert run_cmd([str(mnai_bin), "apply", "--all", "--receipt", s1_obj["stage_receipt"], "--dry-run"], cwd=ws2).returncode == 0

    # 2c. Live multi-file stage with include_diff + checkpoint -> verify workspace_sha256, receipt parity, dry-run & live apply
    _, by_p2_sm, _ = send_mcp_full(mnai_bin, ws2, [
        {"jsonrpc": "2.0", "id": 1, "method": "tools/call", "params": {"name": "workspace_stage_edit", "arguments": {
            "dry_run": False, "include_diff": True, "checkpoint": True,
            "files": [
                {"path": "f1.txt", "edits": [{"old_text": "two", "new_text": "TWO_MULTI"}]},
                {"path": "f2.txt", "content": "red\nGREEN_MULTI\nblue\n"},
            ],
        }}},
    ], extra_args=["--allow-stage"])
    sm_obj = parse_mcp_payload(by_p2_sm[1])
    cpm_disk = json.loads((ws2 / ".mnai-stage" / "checkpoint.json").read_text(encoding="utf-8"))
    assert sm_obj["staged"] is True and sm_obj["checkpoint_recorded"] is True and sm_obj["checkpoint"]["recorded"] is True
    assert sm_obj["workspace_sha256"] == sm_obj["checkpoint"]["workspace_sha256"] == cpm_disk["workspace_sha256"]
    stm_cli = json.loads(run_cmd([str(mnai_bin), "stage-status", "--json"], cwd=ws2).stdout.decode("utf-8"))
    assert sm_obj["stage_receipt"] == stm_cli["stage_receipt"]
    assert not (ws2 / ".mnai-stage" / ".mnai-stage-tx").exists()
    assert not (ws2 / ".mnai-stage" / ".prev").exists() or list((ws2 / ".mnai-stage" / ".prev").iterdir()) == []
    ap_dry = run_cmd([str(mnai_bin), "apply", "--all", "--receipt", sm_obj["stage_receipt"], "--dry-run"], cwd=ws2)
    assert ap_dry.returncode == 0, ap_dry.stderr.decode()
    ap_live = run_cmd([str(mnai_bin), "apply", "--all", "--receipt", sm_obj["stage_receipt"]], cwd=ws2)
    assert ap_live.returncode == 0, ap_live.stderr.decode()
    assert (ws2 / "f1.txt").read_text(encoding="utf-8") == "one\nTWO_MULTI\nthree\n"
    assert (ws2 / "f2.txt").read_text(encoding="utf-8") == "red\nGREEN_MULTI\nblue\n"

    # 2d. Receipt eligibility parity: when another staged file drifts, stage_edit withholds stage_receipt like stage-status
    assert run_cmd([str(mnai_bin), "stage", "f3.txt", "keep1\nkeep2_staged\n"], cwd=ws2).returncode == 0
    (ws2 / "f3.txt").write_text("keep1\nkeep2_live_drifted\n", encoding="utf-8")
    _, by_drift, _ = send_mcp_full(mnai_bin, ws2, [
        {"jsonrpc": "2.0", "id": 1, "method": "tools/call", "params": {"name": "workspace_stage_edit", "arguments": {
            "path": "f1.txt", "dry_run": False, "content": "one\nTWO_DRIFT_CHECK\nthree\n",
        }}},
    ], extra_args=["--allow-stage"])
    drift_se = parse_mcp_payload(by_drift[1])
    drift_st = json.loads(run_cmd([str(mnai_bin), "stage-status", "--json"], cwd=ws2).stdout.decode("utf-8"))
    assert "stage_receipt" not in drift_st and "stage_receipt" not in drift_se, (drift_st, drift_se)

    # =========================================================================
    # Pillar 3: Default 9/11 Surface + --compact-mcp 1/2 Facade + hook --compact-mcp
    # =========================================================================
    ws3 = ws / "p3_compact"
    ws3.mkdir()
    (ws3 / "ok.c").write_text("int main(void) { return 0; }\n", encoding="utf-8")
    (ws3 / ".env").write_text("SECRET_K=VAL\n", encoding="utf-8")

    # 3a. Opt-in --full-mcp surface (12 tools <= 8200 B, + instructions <= 8500 B; --read-only = 10 tools incl. workspace_calc)
    def_res, by_def, _ = send_mcp(mnai_bin, ws3, [
        {"jsonrpc": "2.0", "id": 1, "method": "initialize", "params": {"protocolVersion": "2025-11-25"}},
        {"jsonrpc": "2.0", "id": 2, "method": "tools/list", "params": {}},
    ], extra_args=["--allow-stage", "--full-mcp"])
    def_tools = by_def[2]["result"]["tools"]
    assert len(def_tools) == 12
    def_by_name = {t["name"]: t["inputSchema"]["properties"] for t in def_tools}
    assert "start_line" in def_by_name["workspace_read"] and "end_line" in def_by_name["workspace_read"]
    assert "exclude_glob" in def_by_name["workspace_search"]
    assert {"target_path", "base", "target"}.issubset(def_by_name["workspace_diff"].keys())
    assert {"delimiter", "headers", "array_path"}.issubset(def_by_name["workspace_query"].keys())
    assert {"steps", "lines", "rows"}.issubset(def_by_name["workspace_calc"].keys())
    assert {"action", "expected_sha256"}.issubset(def_by_name["workspace_diagnostics"].keys())
    tl_def = [ln for ln in def_res.stdout.decode("utf-8").splitlines() if '"tools":[' in ln][0]
    instr_def = by_def[1]["result"]["instructions"]
    assert len(tl_def.encode("utf-8")) <= 8200
    assert len(tl_def.encode("utf-8")) + len(instr_def.encode("utf-8")) <= 8500
    _, by_ro9, _ = send_mcp(mnai_bin, ws3, [
        {"jsonrpc": "2.0", "id": 1, "method": "initialize", "params": {"protocolVersion": "2025-11-25"}},
        {"jsonrpc": "2.0", "id": 2, "method": "tools/list", "params": {}},
    ], extra_args=["--read-only", "--full-mcp"])
    assert len(by_ro9[2]["result"]["tools"]) == 10
    assert "stage_edit" not in by_ro9[1]["result"].get("instructions", ""), by_ro9[1]

    # 3b. --compact-mcp --read-only (strictly 1 tool, instructions clean, hidden tools -32001 BEFORE -32602)
    cro_res, by_cro, _ = send_mcp(mnai_bin, ws3, [
        {"jsonrpc": "2.0", "id": 1, "method": "initialize", "params": {"protocolVersion": "2025-11-25"}},
        {"jsonrpc": "2.0", "id": 2, "method": "tools/list", "params": {}},
        {"jsonrpc": "2.0", "id": 3, "method": "tools/call", "params": {"name": "workspace_read", "arguments": {"bogus_bad_arg": 999}}},
        {"jsonrpc": "2.0", "id": 4, "method": "tools/call", "params": {"name": "workspace_stage_edit", "arguments": {"bogus_bad_arg": 999}}},
        {"jsonrpc": "2.0", "id": 5, "method": "tools/call", "params": {"name": "workspace_checkpoint", "arguments": {"bogus_bad_arg": 999}}},
        {"jsonrpc": "2.0", "id": 6, "method": "tools/call", "params": {"name": "session_checkpoint", "arguments": {"bogus_bad_arg": 999}}},
        {"jsonrpc": "2.0", "id": 7, "method": "tools/call", "params": {"name": "workspace_batch", "arguments": {"ops": [{"op": "read", "path": "ok.c"}]}}},
    ], extra_args=["--compact-mcp", "--read-only"])
    assert [t["name"] for t in by_cro[2]["result"]["tools"]] == ["workspace_batch"]
    cro_desc = by_cro[2]["result"]["tools"][0]["description"]
    for req_hint in ("target_path", "count_distinct", "action:summarize|expand", "filters:[{field,op:"):
        assert req_hint in cro_desc, f"compact workspace_batch missing hint {req_hint!r}"
    tl_cro = [ln for ln in cro_res.stdout.decode("utf-8").splitlines() if '"tools":[' in ln][0]
    cro_instr = by_cro[1]["result"].get("instructions", "")
    assert len(tl_cro.encode("utf-8")) + len(cro_instr.encode("utf-8")) <= 2200
    for forbidden_name in ("workspace_read", "workspace_stage_edit", "workspace_checkpoint"):
        assert forbidden_name not in cro_instr, f"{forbidden_name} leaked into compact-ro instructions: {cro_instr}"
    for rid in (3, 4, 5, 6):
        assert by_cro[rid]["error"]["code"] == -32001, f"compact-ro id={rid} must deny -32001 before -32602: {by_cro[rid]}"
    assert parse_mcp_payload(by_cro[7])["status"] == "ALLOW"

    # 3c. --compact-mcp --allow-stage (strictly 2 tools, hidden tools -32001 BEFORE -32602, both exposed tools work live)
    crw_res, by_crw, _ = send_mcp(mnai_bin, ws3, [
        {"jsonrpc": "2.0", "id": 1, "method": "initialize", "params": {"protocolVersion": "2025-11-25"}},
        {"jsonrpc": "2.0", "id": 2, "method": "tools/list", "params": {}},
        {"jsonrpc": "2.0", "id": 3, "method": "tools/call", "params": {"name": "workspace_read", "arguments": {"bogus_bad_arg": 999}}},
        {"jsonrpc": "2.0", "id": 4, "method": "tools/call", "params": {"name": "workspace_checkpoint", "arguments": {"bogus_bad_arg": 999}}},
        {"jsonrpc": "2.0", "id": 5, "method": "tools/call", "params": {"name": "session_checkpoint", "arguments": {"bogus_bad_arg": 999}}},
        {"jsonrpc": "2.0", "id": 6, "method": "tools/call", "params": {"name": "workspace_batch", "arguments": {"ops": [{"op": "read", "path": "ok.c"}]}}},
        {"jsonrpc": "2.0", "id": 7, "method": "tools/call", "params": {"name": "workspace_stage_edit", "arguments": {
            "path": "ok.c", "dry_run": False, "content": "int main(void) { return 42; }\n", "checkpoint": True,
        }}},
    ], extra_args=["--compact-mcp", "--allow-stage"])
    assert [t["name"] for t in by_crw[2]["result"]["tools"]] == ["workspace_batch", "workspace_stage_edit"]
    tl_crw = [ln for ln in crw_res.stdout.decode("utf-8").splitlines() if '"tools":[' in ln][0]
    crw_instr = by_crw[1]["result"].get("instructions", "")
    assert len(tl_crw.encode("utf-8")) + len(crw_instr.encode("utf-8")) <= 3000
    for rid in (3, 4, 5):
        assert by_crw[rid]["error"]["code"] == -32001, f"compact-rw id={rid} must deny -32001 before -32602: {by_crw[rid]}"
    assert parse_mcp_payload(by_crw[6])["status"] == "ALLOW"
    assert parse_mcp_payload(by_crw[7])["staged"] is True

    # 3d. hook --claude/--agy: non-reroute hard-deny, --reroute --compact-mcp, and --compact-mcp without --reroute
    ws3_s = str(ws3)
    non_compact_names = (
        "workspace_read", "workspace_search", "workspace_list", "workspace_query",
        "workspace_diff", "workspace_guard_scan", "workspace_diagnostics",
        "workspace_sanitizer", "workspace_checkpoint",
    )
    # --compact-mcp WITHOUT --reroute: Antigravity fails closed via exit 0 JSON deny; Claude/default exit 2 ERR_ARGS
    for agy_argv in (["--agy", "--compact-mcp"], ["--compact-mcp", "--agy"]):
        bad_agy_cmp = run_cmd([str(mnai_bin), "hook"] + agy_argv, cwd=ws3, stdin_data=b"{}")
        assert bad_agy_cmp.returncode == 0, (agy_argv, bad_agy_cmp.returncode, bad_agy_cmp.stderr)
        agy_cmp_obj = json.loads(bad_agy_cmp.stdout.decode("utf-8"))
        assert agy_cmp_obj.get("decision") == "deny" and isinstance(agy_cmp_obj.get("reason"), str) and agy_cmp_obj["reason"], (agy_argv, agy_cmp_obj)
    for cl_argv in (["--claude", "--compact-mcp"], ["--compact-mcp"]):
        bad_cmp = run_cmd([str(mnai_bin), "hook"] + cl_argv, cwd=ws3, stdin_data=b"{}")
        assert bad_cmp.returncode == 2 and "ERR_ARGS" in bad_cmp.stderr.decode("utf-8"), (cl_argv, bad_cmp.returncode, bad_cmp.stderr)

    # Without --reroute, hook hard-denies secret/outside read/edit/shell with zero reroute hint
    for cl_tool, cl_inp in (
        ("Read", {"file_path": f"{ws3_s}/.env"}),
        ("Read", {"file_path": str(ws3.parent / "outside.txt")}),
        ("Edit", {"file_path": f"{ws3_s}/.env", "old_string": "A", "new_string": "B"}),
        ("Bash", {"command": "cat .env"}),
    ):
        rh_nr = run_cmd([str(mnai_bin), "hook", "--claude"], cwd=ws3,
                        stdin_data=json.dumps({"cwd": ws3_s, "tool_name": cl_tool, "tool_input": cl_inp}).encode("utf-8"))
        assert rh_nr.returncode == 0
        ho_nr = json.loads(rh_nr.stdout.decode("utf-8"))["hookSpecificOutput"]
        assert ho_nr["permissionDecision"] == "deny", (cl_tool, ho_nr)
        assert "workspace_batch" not in ho_nr["permissionDecisionReason"] and "workspace_stage_edit" not in ho_nr["permissionDecisionReason"], (cl_tool, ho_nr)
    for agy_tool, agy_args in (
        ("read_file", {"Path": f"{ws3_s}/.env"}),
        ("read_file", {"Path": str(ws3.parent / "outside.txt")}),
        ("edit_file", {"Path": f"{ws3_s}/.env"}),
        ("run_command", {"CommandLine": "cat .env"}),
    ):
        ra_nr = run_cmd([str(mnai_bin), "hook", "--agy"], cwd=ws3,
                        stdin_data=json.dumps({"cwd": ws3_s, "toolCall": {"name": agy_tool, "args": agy_args}}).encode("utf-8"))
        assert ra_nr.returncode == 0
        ao_nr = json.loads(ra_nr.stdout.decode("utf-8"))
        assert ao_nr["decision"] == "deny", (agy_tool, ao_nr)
        assert "workspace_batch" not in ao_nr["reason"] and "workspace_stage_edit" not in ao_nr["reason"], (agy_tool, ao_nr)

    for cl_tool, cl_inp, expect_target in (
        ("Read", {"file_path": f"{ws3_s}/ok.c"}, "workspace_batch"),
        ("Grep", {"pattern": "main", "path": ws3_s}, "workspace_batch"),
        ("Glob", {"pattern": "*.c", "path": ws3_s}, "workspace_batch"),
        ("Bash", {"command": "ls"}, "workspace_batch"),
        ("Edit", {"file_path": f"{ws3_s}/ok.c", "old_string": "0", "new_string": "1"}, "workspace_stage_edit"),
        ("Write", {"file_path": f"{ws3_s}/ok.c", "content": "int main(void){return 1;}\n"}, "workspace_stage_edit"),
    ):
        rh = run_cmd([str(mnai_bin), "hook", "--claude", "--reroute", "--compact-mcp"], cwd=ws3,
                     stdin_data=json.dumps({"cwd": ws3_s, "tool_name": cl_tool, "tool_input": cl_inp}).encode("utf-8"))
        assert rh.returncode == 0
        ho = json.loads(rh.stdout.decode("utf-8"))["hookSpecificOutput"]
        assert ho["permissionDecision"] == "deny" and expect_target in ho["permissionDecisionReason"], (cl_tool, ho)
        for nc in non_compact_names:
            assert nc not in ho["permissionDecisionReason"], (cl_tool, nc, ho)
    for cl_bad_path in (f"{ws3_s}/.env", str(ws3.parent / "outside.txt")):
        rhb = run_cmd([str(mnai_bin), "hook", "--claude", "--reroute", "--compact-mcp"], cwd=ws3,
                      stdin_data=json.dumps({"cwd": ws3_s, "tool_name": "Read", "tool_input": {"file_path": cl_bad_path}}).encode("utf-8"))
        assert rhb.returncode == 0
        hob = json.loads(rhb.stdout.decode("utf-8"))["hookSpecificOutput"]
        assert hob["permissionDecision"] == "deny" and "workspace_batch" not in hob["permissionDecisionReason"], hob

    for agy_tool, agy_args, expect_target in (
        ("read_file", {"Path": f"{ws3_s}/ok.c"}, "workspace_batch"),
        ("grep_search", {"Query": "main", "SearchPath": ws3_s}, "workspace_batch"),
        ("run_command", {"CommandLine": "ls"}, "workspace_batch"),
        ("edit_file", {"Path": f"{ws3_s}/ok.c"}, "workspace_stage_edit"),
        ("write_file", {"Path": f"{ws3_s}/ok.c"}, "workspace_stage_edit"),
    ):
        ra = run_cmd([str(mnai_bin), "hook", "--agy", "--reroute", "--compact-mcp"], cwd=ws3,
                     stdin_data=json.dumps({"cwd": ws3_s, "toolCall": {"name": agy_tool, "args": agy_args}}).encode("utf-8"))
        assert ra.returncode == 0
        ao = json.loads(ra.stdout.decode("utf-8"))
        assert ao["decision"] == "deny" and expect_target in ao["reason"], (agy_tool, ao)
        for nc in non_compact_names:
            assert nc not in ao["reason"], (agy_tool, nc, ao)
    for agy_bad_path in (f"{ws3_s}/.env", str(ws3.parent / "outside.txt")):
        rab = run_cmd([str(mnai_bin), "hook", "--agy", "--reroute", "--compact-mcp"], cwd=ws3,
                      stdin_data=json.dumps({"cwd": ws3_s, "toolCall": {"name": "read_file", "args": {"Path": agy_bad_path}}}).encode("utf-8"))
        assert rab.returncode == 0
        aob = json.loads(rab.stdout.decode("utf-8"))
        assert aob["decision"] == "deny" and "workspace_batch" not in aob["reason"], aob

    # =========================================================================
    # Pillar 4: Round 1 Hardening Regressions (tx v2, oracles, receipts, policy)
    # =========================================================================

    # 4a. .mnai-stage-tx v2 crash & cleanup recovery (IN_PROGRESS, COMMITTED, ROLLED_BACK, corrupt)
    tx_ws = ws / "r1_tx_v2"
    tx_ws.mkdir()
    (tx_ws / "rec.txt").write_text("v0\n", encoding="utf-8")
    assert run_cmd([str(mnai_bin), "stage", "rec.txt", "v1\n"], cwd=tx_ws).returncode == 0
    stg_dir = tx_ws / ".mnai-stage"
    prev_dir = stg_dir / ".prev"
    tx_path = stg_dir / ".mnai-stage-tx"
    stg_leaf = [p.name for p in stg_dir.iterdir() if p.is_file() and p.name.endswith(".stg")][0]
    meta_leaf = [p.name for p in stg_dir.iterdir() if p.is_file() and p.name != stg_leaf and not p.name.startswith(".") and p.name != "checkpoint.json"][0]
    v1_bytes = (stg_dir / stg_leaf).read_bytes()
    v1_meta_bytes = (stg_dir / meta_leaf).read_bytes()
    v1_sha = hashlib.sha256(v1_bytes).hexdigest()
    tx_hex = "a" * 64

    def _make_stage_tx(state, tx_hx, rows, append_end=True):
        payload_b = (f"mnai.stage.tx.v2 {state} {tx_hx}\n" + "".join(rows)).encode("utf-8")
        if not append_end:
            return payload_b
        tr_hx = hashlib.sha256(payload_b).hexdigest()
        return payload_b + f"end\t{len(rows)}\t{tr_hx}\n".encode("utf-8")

    # IN_PROGRESS recovery restores v1 bytes and cleans .mnai-stage-tx + .prev
    prev_dir.mkdir(exist_ok=True)
    (prev_dir / stg_leaf).write_bytes(v1_bytes)
    (prev_dir / meta_leaf).write_bytes(v1_meta_bytes)
    (stg_dir / stg_leaf).write_bytes(b"v2_partial_interrupted\n")
    tx_path.write_bytes(
        _make_stage_tx(
            "IN_PROGRESS",
            tx_hex,
            [f"prop\t{stg_leaf}\t.prev/{stg_leaf}\t{v1_sha}\tmeta\t{meta_leaf}\tpresent\n"],
        )
    )
    st_inprog = run_cmd([str(mnai_bin), "stage-status", "--json"], cwd=tx_ws)
    assert st_inprog.returncode == 0, st_inprog.stderr.decode()
    st_inprog_obj = json.loads(st_inprog.stdout.decode("utf-8"))
    assert (stg_dir / stg_leaf).read_bytes() == v1_bytes
    assert not tx_path.exists() and not (prev_dir / stg_leaf).exists()
    assert st_inprog_obj["conflict_count"] == 0, st_inprog_obj
    inprog_items = st_inprog_obj.get("items") or st_inprog_obj.get("files") or st_inprog_obj.get("entries") or []
    rec_item = [it for it in inprog_items if it.get("path") == "rec.txt"][0]
    assert rec_item["proposal_sha256"] == v1_sha, rec_item

    # COMMITTED cleanup recovery preserves v1 and removes .prev + .mnai-stage-tx
    prev_dir.mkdir(exist_ok=True)
    dummy_old = b"dummy_old_bytes\n"
    dummy_sha = hashlib.sha256(dummy_old).hexdigest()
    (prev_dir / stg_leaf).write_bytes(dummy_old)
    (prev_dir / meta_leaf).write_bytes(v1_meta_bytes)
    tx_path.write_bytes(
        _make_stage_tx(
            "COMMITTED",
            tx_hex,
            [f"prop\t{stg_leaf}\t.prev/{stg_leaf}\t{dummy_sha}\tmeta\t{meta_leaf}\tpresent\n"],
        )
    )
    st_comm = run_cmd([str(mnai_bin), "stage-status", "--json"], cwd=tx_ws)
    assert st_comm.returncode == 0, st_comm.stderr.decode()
    st_comm_obj = json.loads(st_comm.stdout.decode("utf-8"))
    assert (stg_dir / stg_leaf).read_bytes() == v1_bytes, "COMMITTED recovery must preserve v1"
    assert not tx_path.exists() and not (prev_dir / stg_leaf).exists()
    assert st_comm_obj["conflict_count"] == 0, st_comm_obj

    # ROLLED_BACK cleanup recovery retires .prev + .mnai-stage-tx
    prev_dir.mkdir(exist_ok=True)
    (prev_dir / stg_leaf).write_bytes(dummy_old)
    tx_path.write_bytes(
        _make_stage_tx(
            "ROLLED_BACK",
            tx_hex,
            [f"prop\t{stg_leaf}\t.prev/{stg_leaf}\t{dummy_sha}\tmeta\t{meta_leaf}\tpresent\n"],
        )
    )
    st_rb = run_cmd([str(mnai_bin), "stage-status", "--json"], cwd=tx_ws)
    assert st_rb.returncode == 0, st_rb.stderr.decode()
    assert not tx_path.exists() and not (prev_dir / stg_leaf).exists()

    # Corrupt .mnai-stage-tx fails closed without deleting journal
    tx_path.write_bytes(b"corrupt_tx_garbage_not_v2\n")
    st_corrupt_stage = run_cmd([str(mnai_bin), "stage", "rec.txt", "v3\n"], cwd=tx_ws)
    assert st_corrupt_stage.returncode != 0 and "ERR_STALE_REVISION" in st_corrupt_stage.stderr.decode("utf-8"), st_corrupt_stage.stderr
    st_corrupt_status = run_cmd([str(mnai_bin), "stage-status", "--json"], cwd=tx_ws)
    assert "INCOMPLETE_STAGE_TX" in st_corrupt_status.stdout.decode("utf-8"), st_corrupt_status.stdout
    assert tx_path.is_file(), "corrupt .mnai-stage-tx must not be blindly deleted"
    tx_path.unlink()

    # 4b. Secret oracles (64 KiB streaming wrap, checkpoint workspace_sha256, stage-status secret drift, inherited secret CWD)
    w1 = ws / "r1_wrap1"
    w2 = ws / "r1_wrap2"
    w1.mkdir()
    w2.mkdir()
    wrap_tok1 = "gh" + "p_1234567890abcdef1234567890abcdef1234"
    wrap_tok2 = "gh" + "p_fedcba9876543210fedcba98765432109876"
    (w1 / "big.txt").write_text(("a" * 65520) + wrap_tok1 + "\n", encoding="utf-8")
    (w2 / "big.txt").write_text(("a" * 65520) + wrap_tok2 + "\n", encoding="utf-8")
    l_w1 = json.loads(run_cmd([str(mnai_bin), "list", "--verbose"], cwd=w1).stdout.decode("utf-8"))
    l_w2 = json.loads(run_cmd([str(mnai_bin), "list", "--verbose"], cwd=w2).stdout.decode("utf-8"))
    assert l_w1["entries"][0]["sha256"] == "[REDACTED]" and l_w2["entries"][0]["sha256"] == "[REDACTED]"
    assert l_w1["snapshot_sha256"] == l_w2["snapshot_sha256"] and len(l_w1["snapshot_sha256"]) == 64

    cp1_ws = ws / "r1_cp1"
    cp2_ws = ws / "r1_cp2"
    cp1_ws.mkdir()
    cp2_ws.mkdir()
    (cp1_ws / "code.txt").write_text("int x = 1;\n", encoding="utf-8")
    (cp2_ws / "code.txt").write_text("int x = 1;\n", encoding="utf-8")
    (cp1_ws / "notes.txt").write_text("tok=" + wrap_tok1 + "\n", encoding="utf-8")
    (cp2_ws / "notes.txt").write_text("tok=" + wrap_tok2 + "\n", encoding="utf-8")
    cp_reqs = [
        {"jsonrpc": "2.0", "id": 1, "method": "tools/call", "params": {"name": "workspace_checkpoint", "arguments": {}}},
        {"jsonrpc": "2.0", "id": 2, "method": "tools/call", "params": {"name": "workspace_stage_edit", "arguments": {
            "path": "code.txt", "content": "int x = 2;\n", "dry_run": True, "checkpoint": True,
        }}},
    ]
    _, by_cp1, _ = send_mcp_full(mnai_bin, cp1_ws, cp_reqs, extra_args=["--allow-stage"])
    _, by_cp2, _ = send_mcp_full(mnai_bin, cp2_ws, cp_reqs, extra_args=["--allow-stage"])
    c1_p = parse_mcp_payload(by_cp1[1])
    c2_p = parse_mcp_payload(by_cp2[1])
    se1_p = parse_mcp_payload(by_cp1[2])
    se2_p = parse_mcp_payload(by_cp2[2])
    assert c1_p["workspace_sha256"] == c2_p["workspace_sha256"] and len(c1_p["workspace_sha256"]) == 64
    assert se1_p["workspace_sha256"] == se2_p["workspace_sha256"] == c1_p["workspace_sha256"]
    assert se1_p["checkpoint"]["workspace_sha256"] == se2_p["checkpoint"]["workspace_sha256"] == c1_p["workspace_sha256"]

    drift_ws = ws / "r1_secret_drift"
    drift_ws.mkdir()
    (drift_ws / "drift.txt").write_text("clean v0\n", encoding="utf-8")
    assert run_cmd([str(mnai_bin), "stage", "drift.txt", "clean v1\n"], cwd=drift_ws).returncode == 0
    (drift_ws / "drift.txt").write_text("tok=" + wrap_tok1 + "\n", encoding="utf-8")
    sd_res = run_cmd([str(mnai_bin), "stage-status", "--json"], cwd=drift_ws)
    assert sd_res.returncode == 0 and wrap_tok1 not in sd_res.stdout.decode("utf-8")
    sd_obj = json.loads(sd_res.stdout.decode("utf-8"))
    sd_items = sd_obj.get("items") or sd_obj.get("files") or sd_obj.get("entries") or []
    sd_it = [it for it in sd_items if it.get("path") == "drift.txt"][0]
    assert sd_it["state"] == "STALE_LIVE_DRIFT" and sd_it["live_sha256"] == "[REDACTED]", sd_it

    sec_cwd = ws / ".ssh"
    sec_cwd.mkdir()
    r_mcp_scwd = run_cmd([str(mnai_bin), "mcp-serve", "--read-only"], cwd=sec_cwd, stdin_data=b"")
    assert r_mcp_scwd.returncode == 2 and any(k in r_mcp_scwd.stderr.decode("utf-8") for k in ("ERR_WORKSPACE", "DENY")), r_mcp_scwd.stderr
    r_bat_scwd = run_cmd([str(mnai_bin), "batch", "--json", '{"ops":[{"op":"list"}]}'], cwd=sec_cwd)
    assert r_bat_scwd.returncode == 2 and any(k in r_bat_scwd.stderr.decode("utf-8") for k in ("ERR_WORKSPACE", "DENY")), r_bat_scwd.stderr

    # 4c. apply --receipt superseding & --force
    rcpt_ws = ws / "r1_rcpt"
    rcpt_ws.mkdir()
    (rcpt_ws / "a.txt").write_text("a0\n", encoding="utf-8")
    (rcpt_ws / "b.txt").write_text("b0\n", encoding="utf-8")
    assert run_cmd([str(mnai_bin), "stage", "a.txt", "a1\n"], cwd=rcpt_ws).returncode == 0
    rcpt_1 = json.loads(run_cmd([str(mnai_bin), "stage-status", "--json"], cwd=rcpt_ws).stdout.decode("utf-8"))["stage_receipt"]
    assert run_cmd([str(mnai_bin), "stage", "b.txt", "b1\n"], cwd=rcpt_ws).returncode == 0
    ap_sup = run_cmd([str(mnai_bin), "apply", "--receipt", rcpt_1, "a.txt"], cwd=rcpt_ws)
    assert ap_sup.returncode != 0 and "ERR_STALE_REVISION" in ap_sup.stderr.decode("utf-8"), ap_sup.stderr
    assert run_cmd([str(mnai_bin), "discard", "b.txt"], cwd=rcpt_ws).returncode == 0
    (rcpt_ws / "a.txt").write_text("a0_mutated_live\n", encoding="utf-8")
    ap_frc = run_cmd([str(mnai_bin), "apply", "--force", "--receipt", rcpt_1, "--all"], cwd=rcpt_ws)
    assert ap_frc.returncode != 0 and "ERR_STALE_REVISION" in ap_frc.stderr.decode("utf-8"), ap_frc.stderr

    # 4d. Batch pre-scan, policy precedence, truncation & abstain parity
    r1b_ws = ws / "r1_batch"
    r1b_ws.mkdir()
    (r1b_ws / "clean.txt").write_text("clean one\n", encoding="utf-8")
    (r1b_ws / "plain.txt").write_text("plain text not json\n", encoding="utf-8")
    (r1b_ws / "secret_inline.txt").write_text("tok=" + wrap_tok1 + "\n", encoding="utf-8")
    (r1b_ws / ".env").write_text("SECRET=1\n", encoding="utf-8")
    (r1b_ws / "a.c").write_text("int a = 1;\n", encoding="utf-8")
    (r1b_ws / "b.c").write_text("int b = 2;\n", encoding="utf-8")
    (r1b_ws / "two_diag.log").write_text(
        "a.c:1:5: error: err1\n"
        "b.c:2:5: error: err2\n",
        encoding="utf-8",
    )

    cli_gs_env = run_cmd([str(mnai_bin), "batch", "--json", json.dumps({"ops": [{"op": "guard_scan", "path": ".env"}]})], cwd=r1b_ws)
    assert cli_gs_env.returncode == 2 and cli_gs_env.stderr.decode("utf-8").strip() == "DENY", (cli_gs_env.returncode, cli_gs_env.stderr)

    long_forb_op = ("workspace_" * 8) + "stage_edit"
    _, by_r1b, _ = send_mcp_full(mnai_bin, r1b_ws, [
        {"jsonrpc": "2.0", "id": 1, "method": "tools/call", "params": {"name": "workspace_batch", "arguments": {"ops": [{"op": "guard_scan", "path": ".env"}]}}},
        {"jsonrpc": "2.0", "id": 2, "method": "tools/call", "params": {"name": "workspace_batch", "arguments": {"ops": [{"op": "query", "path": ".env", "queries": []}]}}},
        {"jsonrpc": "2.0", "id": 3, "method": "tools/call", "params": {"name": "workspace_batch", "arguments": {"ops": [{"op": "query", "queries": [{"id": "q1"}]}]}}},
        {"jsonrpc": "2.0", "id": 4, "method": "tools/call", "params": {"name": "workspace_batch", "arguments": {"ops": [{"op": "diagnostics", "action": "expand", "source": "x"}]}}},
        {"jsonrpc": "2.0", "id": 5, "method": "tools/call", "params": {"name": "workspace_batch", "arguments": {"ops": [{"op": long_forb_op}], "max_bytes": 1}}},
        {"jsonrpc": "2.0", "id": 6, "method": "tools/call", "params": {"name": "workspace_batch", "arguments": {"ops": [{"op": "fold"}], "max_bytes": 1}}},
        {"jsonrpc": "2.0", "id": 7, "method": "tools/call", "params": {"name": "workspace_batch", "arguments": {"ops": [{"op": "code_slice"}], "max_bytes": 1}}},
        {"jsonrpc": "2.0", "id": 8, "method": "tools/call", "params": {"name": "workspace_stage_edit", "arguments": 123}},
        {"jsonrpc": "2.0", "id": 9, "method": "tools/call", "params": {"name": "workspace_batch", "arguments": wrap_tok1}},
        {"jsonrpc": "2.0", "id": 10, "method": "tools/call", "params": {"name": "workspace_batch", "arguments": {"ops": [
            {"id": "d", "op": "diagnostics", "path": "two_diag.log", "limit": 1},
            {"id": "g", "op": "guard_scan", "paths_from": "d.diag_files"},
        ]}}},
        {"jsonrpc": "2.0", "id": 11, "method": "tools/call", "params": {"name": "workspace_batch", "arguments": {
            "stop_on_error": True,
            "ops": [
                {"id": "g", "op": "guard_scan", "paths": ["clean.txt", "secret_inline.txt"]},
                {"id": "l", "op": "list", "path": "."},
            ],
        }}},
        {"jsonrpc": "2.0", "id": 12, "method": "tools/call", "params": {"name": "workspace_batch", "arguments": {"ops": [
            {"id": "l", "op": "list", "path": "."},
            {"id": "r", "op": "read", "reads_from": {"ref": "l.files", "max_items": 1}},
        ]}}},
        {"jsonrpc": "2.0", "id": 13, "method": "tools/call", "params": {"name": "workspace_batch", "arguments": {"ops": [
            {"id": "q", "op": "query", "path": "plain.txt", "format": "json"},
        ]}}},
    ], extra_args=["--read-only"])

    assert by_r1b[1]["error"]["code"] == -32001 and by_r1b[1]["error"]["message"] == "DENY", by_r1b[1]
    assert "error" in by_r1b[2] or parse_mcp_payload(by_r1b[2])["status"] != "ALLOW", by_r1b[2]
    q_inner_p = parse_mcp_payload(by_r1b[3])
    assert q_inner_p["status"] == "ALLOW" and len(q_inner_p["results"]) == 1, q_inner_p
    assert q_inner_p["results"][0]["status"] in ("DENY", "ERROR") or "error" in json.dumps(q_inner_p["results"][0]["result"]).lower(), q_inner_p
    assert by_r1b[4]["error"]["code"] == -32602, by_r1b[4]
    for rid in (5, 6, 7, 8, 9):
        assert by_r1b[rid]["error"]["code"] == -32001 and by_r1b[rid]["error"]["message"] == "DENY", (rid, by_r1b[rid])

    diag_pipe = {it["id"]: it for it in parse_mcp_payload(by_r1b[10])["results"]}
    assert diag_pipe["g"]["status"] == "DENY" and diag_pipe["g"]["result"]["reason"] == "upstream_ref_unavailable", diag_pipe

    gs_soe = {it["id"]: it for it in parse_mcp_payload(by_r1b[11])["results"]}
    assert gs_soe["g"]["status"] == "BLOCKED" and gs_soe["l"]["status"] == "SKIPPED", gs_soe

    ref_trunc = parse_mcp_payload(by_r1b[12])
    assert ref_trunc["truncated"] is True, ref_trunc

    q_abs = parse_mcp_payload(by_r1b[13])
    assert q_abs["results"][0]["status"] == "ABSTAIN" and q_abs["truncated"] is False, q_abs

    # Compact read-only tools/call policy precedence (unknown params key & non-object arguments -> -32001 BEFORE -32602)
    _, by_r1c, _ = send_mcp(mnai_bin, r1b_ws, [
        {"jsonrpc": "2.0", "id": 1, "method": "tools/call", "params": {"name": "workspace_read", "arguments": {"path": "clean.txt"}, "extra": 1}},
        {"jsonrpc": "2.0", "id": 2, "method": "tools/call", "params": {"name": "workspace_read", "arguments": 123}},
    ], extra_args=["--compact-mcp", "--read-only"])
    for rid in (1, 2):
        assert by_r1c[rid]["error"]["code"] == -32001 and by_r1c[rid]["error"]["message"] == "DENY", (rid, by_r1c[rid])

    # =========================================================================
    # Pillar 5: Round 2 Hardening Regressions (tx v2 malformed/recovery, receipts, chunking, >16MiB, policy)
    # =========================================================================

    # 5a. Malformed .mnai-stage-tx v2 negative tests (missing end trailer, duplicate prop, mismatched meta_leaf)
    r2_mal_ws = ws / "r2_tx_malformed"
    r2_mal_ws.mkdir()
    (r2_mal_ws / "a.txt").write_text("a0\n", encoding="utf-8")
    (r2_mal_ws / "b.txt").write_text("b0\n", encoding="utf-8")
    assert run_cmd([str(mnai_bin), "stage", "a.txt", "a1\n"], cwd=r2_mal_ws).returncode == 0
    assert run_cmd([str(mnai_bin), "stage", "b.txt", "b1\n"], cwd=r2_mal_ws).returncode == 0
    mal_stg = r2_mal_ws / ".mnai-stage"
    mal_prev = mal_stg / ".prev"
    mal_tx = mal_stg / ".mnai-stage-tx"
    a_rel_hx = hashlib.sha256(b"a.txt").hexdigest()
    b_rel_hx = hashlib.sha256(b"b.txt").hexdigest()
    a_stg_leaf = [p.name for p in mal_stg.iterdir() if p.is_file() and p.name.endswith("a.txt.stg")][0]
    b_stg_leaf = [p.name for p in mal_stg.iterdir() if p.is_file() and p.name.endswith("b.txt.stg")][0]
    a_meta_leaf = [p.name for p in mal_stg.iterdir() if p.is_file() and a_rel_hx in p.name][0]
    b_meta_leaf = [p.name for p in mal_stg.iterdir() if p.is_file() and b_rel_hx in p.name][0]
    a_stg_orig = (mal_stg / a_stg_leaf).read_bytes()
    b_stg_orig = (mal_stg / b_stg_leaf).read_bytes()
    b_meta_orig = (mal_stg / b_meta_leaf).read_bytes()
    prev_alt = b"should_never_overwrite\n"
    prev_alt_sha = hashlib.sha256(prev_alt).hexdigest()
    mal_prev.mkdir(exist_ok=True)
    (mal_prev / a_stg_leaf).write_bytes(prev_alt)
    (mal_prev / a_meta_leaf).write_bytes((mal_stg / a_meta_leaf).read_bytes())
    (mal_prev / b_meta_leaf).write_bytes(b"corrupt_meta_never_applied\n")
    a_prop_row = f"prop\t{a_stg_leaf}\t.prev/{a_stg_leaf}\t{prev_alt_sha}\tmeta\t{a_meta_leaf}\tpresent\n"

    # (a) Truncated journal missing end trailer
    mal_tx.write_bytes(_make_stage_tx("IN_PROGRESS", "c" * 64, [a_prop_row], append_end=False))
    st_trunc = run_cmd([str(mnai_bin), "stage-status", "--json"], cwd=r2_mal_ws)
    assert "INCOMPLETE_STAGE_TX" in st_trunc.stdout.decode("utf-8"), st_trunc.stdout
    assert (mal_stg / a_stg_leaf).read_bytes() == a_stg_orig and mal_tx.is_file()

    # (b) Duplicate prop row even with valid end trailer
    mal_tx.write_bytes(_make_stage_tx("IN_PROGRESS", "c" * 64, [a_prop_row, a_prop_row], append_end=True))
    st_dup = run_cmd([str(mnai_bin), "stage-status", "--json"], cwd=r2_mal_ws)
    assert "INCOMPLETE_STAGE_TX" in st_dup.stdout.decode("utf-8"), st_dup.stdout
    assert (mal_stg / a_stg_leaf).read_bytes() == a_stg_orig and mal_tx.is_file()

    # (c) Mismatched meta_leaf belonging to b.txt on a.txt prop row even with valid end trailer
    bad_meta_row = f"prop\t{a_stg_leaf}\t.prev/{a_stg_leaf}\t{prev_alt_sha}\tmeta\t{b_meta_leaf}\tpresent\n"
    mal_tx.write_bytes(_make_stage_tx("IN_PROGRESS", "c" * 64, [bad_meta_row], append_end=True))
    st_mm = run_cmd([str(mnai_bin), "stage-status", "--json"], cwd=r2_mal_ws)
    assert "INCOMPLETE_STAGE_TX" in st_mm.stdout.decode("utf-8"), st_mm.stdout
    assert (mal_stg / a_stg_leaf).read_bytes() == a_stg_orig
    assert (mal_stg / b_stg_leaf).read_bytes() == b_stg_orig
    assert (mal_stg / b_meta_leaf).read_bytes() == b_meta_orig and mal_tx.is_file()
    mal_tx.unlink()

    # 5b. Expanded recovery: multi-file + ckpt, standalone checkpoint recovery, direct apply recovery, legacy .mnai-tx
    r2_rec_ws = ws / "r2_tx_recovery"
    r2_rec_ws.mkdir()
    (r2_rec_ws / "m1.txt").write_text("m1_v0\n", encoding="utf-8")
    (r2_rec_ws / "m2.txt").write_text("m2_v0\n", encoding="utf-8")
    assert run_cmd([str(mnai_bin), "stage", "m1.txt", "m1_v1\n"], cwd=r2_rec_ws).returncode == 0
    assert run_cmd([str(mnai_bin), "stage", "--checkpoint", "m2.txt", "m2_v1\n"], cwd=r2_rec_ws).returncode == 0
    rec_stg = r2_rec_ws / ".mnai-stage"
    rec_prev = rec_stg / ".prev"
    rec_tx = rec_stg / ".mnai-stage-tx"
    m1_hx = hashlib.sha256(b"m1.txt").hexdigest()
    m2_hx = hashlib.sha256(b"m2.txt").hexdigest()
    m1_leaf = [p.name for p in rec_stg.iterdir() if p.is_file() and p.name.endswith("m1.txt.stg")][0]
    m2_leaf = [p.name for p in rec_stg.iterdir() if p.is_file() and p.name.endswith("m2.txt.stg")][0]
    m1_meta = [p.name for p in rec_stg.iterdir() if p.is_file() and m1_hx in p.name][0]
    m2_meta = [p.name for p in rec_stg.iterdir() if p.is_file() and m2_hx in p.name][0]
    m1_v1 = (rec_stg / m1_leaf).read_bytes()
    m2_v1 = (rec_stg / m2_leaf).read_bytes()
    m1_meta_v1 = (rec_stg / m1_meta).read_bytes()
    m2_meta_v1 = (rec_stg / m2_meta).read_bytes()
    ckpt_v1 = (rec_stg / "checkpoint.json").read_bytes()
    m1_v1_sha = hashlib.sha256(m1_v1).hexdigest()
    m2_v1_sha = hashlib.sha256(m2_v1).hexdigest()
    ckpt_v1_sha = hashlib.sha256(ckpt_v1).hexdigest()

    # (a) Multi-file + ckpt IN_PROGRESS recovery restores both proposals AND previous checkpoint.json
    rec_prev.mkdir(exist_ok=True)
    (rec_prev / m1_leaf).write_bytes(m1_v1)
    (rec_prev / m2_leaf).write_bytes(m2_v1)
    (rec_prev / m1_meta).write_bytes(m1_meta_v1)
    (rec_prev / m2_meta).write_bytes(m2_meta_v1)
    (rec_prev / "checkpoint.json").write_bytes(ckpt_v1)
    (rec_stg / m1_leaf).write_bytes(b"m1_partial_interrupted\n")
    (rec_stg / m2_leaf).write_bytes(b"m2_partial_interrupted\n")
    (rec_stg / "checkpoint.json").write_bytes(b'{"interrupted":true}\n')
    rec_tx.write_bytes(
        _make_stage_tx(
            "IN_PROGRESS",
            "d" * 64,
            [
                f"prop\t{m1_leaf}\t.prev/{m1_leaf}\t{m1_v1_sha}\tmeta\t{m1_meta}\tpresent\n",
                f"prop\t{m2_leaf}\t.prev/{m2_leaf}\t{m2_v1_sha}\tmeta\t{m2_meta}\tpresent\n",
                f"ckpt\tcheckpoint.json\t.prev/checkpoint.json\t{ckpt_v1_sha}\n",
            ],
        )
    )
    st_multi = run_cmd([str(mnai_bin), "stage-status", "--json"], cwd=r2_rec_ws)
    assert st_multi.returncode == 0, st_multi.stderr.decode()
    assert json.loads(st_multi.stdout.decode("utf-8"))["conflict_count"] == 0
    assert (rec_stg / m1_leaf).read_bytes() == m1_v1
    assert (rec_stg / m2_leaf).read_bytes() == m2_v1
    assert (rec_stg / "checkpoint.json").read_bytes() == ckpt_v1
    assert not rec_tx.exists()

    # (b1) Standalone mnai checkpoint succeeds after directly recovering an IN_PROGRESS journal
    rec_prev.mkdir(exist_ok=True)
    (rec_prev / m1_leaf).write_bytes(m1_v1)
    (rec_prev / m1_meta).write_bytes(m1_meta_v1)
    (rec_stg / m1_leaf).write_bytes(b"m1_before_ckpt_recovery\n")
    rec_tx.write_bytes(
        _make_stage_tx(
            "IN_PROGRESS",
            "e" * 64,
            [f"prop\t{m1_leaf}\t.prev/{m1_leaf}\t{m1_v1_sha}\tmeta\t{m1_meta}\tpresent\n"],
        )
    )
    cp_rec = run_cmd([str(mnai_bin), "checkpoint", "--workspace"], cwd=r2_rec_ws)
    assert cp_rec.returncode == 0, cp_rec.stderr.decode()
    assert len(json.loads(cp_rec.stdout.decode("utf-8")).get("workspace_sha256", "")) == 64
    assert (rec_stg / m1_leaf).read_bytes() == m1_v1 and not rec_tx.exists()

    # (b2) Direct mnai apply drives IN_PROGRESS recovery and applies restored v1 bytes
    rec_prev.mkdir(exist_ok=True)
    (rec_prev / m1_leaf).write_bytes(m1_v1)
    (rec_prev / m1_meta).write_bytes(m1_meta_v1)
    (rec_stg / m1_leaf).write_bytes(b"m1_before_apply_recovery\n")
    rec_tx.write_bytes(
        _make_stage_tx(
            "IN_PROGRESS",
            "f" * 64,
            [f"prop\t{m1_leaf}\t.prev/{m1_leaf}\t{m1_v1_sha}\tmeta\t{m1_meta}\tpresent\n"],
        )
    )
    ap_rec = run_cmd([str(mnai_bin), "apply", "m1.txt"], cwd=r2_rec_ws)
    assert ap_rec.returncode == 0, ap_rec.stderr.decode()
    assert (r2_rec_ws / "m1.txt").read_bytes() == m1_v1 and not rec_tx.exists()

    # (b3) Direct mnai discard drives IN_PROGRESS recovery, restores m1.txt, and discards m2.txt
    r2_disc_ws = ws / "r2_tx_discard"
    r2_disc_ws.mkdir()
    (r2_disc_ws / "m1.txt").write_text("m1_v0\n", encoding="utf-8")
    (r2_disc_ws / "m2.txt").write_text("m2_v0\n", encoding="utf-8")
    assert run_cmd([str(mnai_bin), "stage", "m1.txt", "m1_v1\n"], cwd=r2_disc_ws).returncode == 0
    assert run_cmd([str(mnai_bin), "stage", "m2.txt", "m2_v1\n"], cwd=r2_disc_ws).returncode == 0
    disc_stg = r2_disc_ws / ".mnai-stage"
    disc_prev = disc_stg / ".prev"
    disc_tx = disc_stg / ".mnai-stage-tx"
    d_m1_leaf = [p.name for p in disc_stg.iterdir() if p.is_file() and p.name.endswith("m1.txt.stg")][0]
    d_m2_leaf = [p.name for p in disc_stg.iterdir() if p.is_file() and p.name.endswith("m2.txt.stg")][0]
    d_m1_meta = [p.name for p in disc_stg.iterdir() if p.is_file() and m1_hx in p.name][0]
    d_m1_v1 = (disc_stg / d_m1_leaf).read_bytes()
    d_m1_meta_v1 = (disc_stg / d_m1_meta).read_bytes()
    d_m1_sha = hashlib.sha256(d_m1_v1).hexdigest()
    disc_prev.mkdir(exist_ok=True)
    (disc_prev / d_m1_leaf).write_bytes(d_m1_v1)
    (disc_prev / d_m1_meta).write_bytes(d_m1_meta_v1)
    (disc_stg / d_m1_leaf).write_bytes(b"m1_corrupt_before_discard\n")
    disc_tx.write_bytes(
        _make_stage_tx(
            "IN_PROGRESS",
            "1" * 64,
            [f"prop\t{d_m1_leaf}\t.prev/{d_m1_leaf}\t{d_m1_sha}\tmeta\t{d_m1_meta}\tpresent\n"],
        )
    )
    disc_res = run_cmd([str(mnai_bin), "discard", "m2.txt"], cwd=r2_disc_ws)
    assert disc_res.returncode == 0, disc_res.stderr.decode()
    assert (disc_stg / d_m1_leaf).read_bytes() == d_m1_v1
    assert not (disc_stg / d_m2_leaf).exists()
    assert not disc_tx.exists()

    # (c) Legacy .mnai-tx marker fails closed with INCOMPLETE_APPLY_TX
    legacy_tx = rec_stg / ".mnai-tx"
    legacy_tx.write_bytes(b"legacy_apply_tx\n")
    st_leg = run_cmd([str(mnai_bin), "stage-status", "--json"], cwd=r2_rec_ws)
    assert "INCOMPLETE_APPLY_TX" in st_leg.stdout.decode("utf-8"), st_leg.stdout
    legacy_tx.unlink()

    # 5c. Receipt-bound apply --force --receipt concurrent create (Codex P0-1)
    r2_cc_ws = ws / "r2_concurrent_create"
    r2_cc_ws.mkdir()
    assert run_cmd([str(mnai_bin), "stage", "new_concurrent.txt", "STAGED_NEW\n"], cwd=r2_cc_ws).returncode == 0
    cc_rcpt = json.loads(run_cmd([str(mnai_bin), "stage-status", "--json"], cwd=r2_cc_ws).stdout.decode("utf-8"))["stage_receipt"]
    (r2_cc_ws / "new_concurrent.txt").write_text("LIVE_CONCURRENT", encoding="utf-8")
    ap_cc1 = run_cmd([str(mnai_bin), "apply", "--force", "--receipt", cc_rcpt, "new_concurrent.txt"], cwd=r2_cc_ws)
    assert ap_cc1.returncode != 0, f"apply --force --receipt must reject concurrent create: {ap_cc1.stdout} {ap_cc1.stderr}"
    assert (r2_cc_ws / "new_concurrent.txt").read_text(encoding="utf-8") == "LIVE_CONCURRENT"
    ap_cc2 = run_cmd([str(mnai_bin), "apply", "--force", "--receipt", cc_rcpt, "--all"], cwd=r2_cc_ws)
    assert ap_cc2.returncode != 0, f"apply --force --receipt --all must reject concurrent create: {ap_cc2.stdout} {ap_cc2.stderr}"
    assert (r2_cc_ws / "new_concurrent.txt").read_text(encoding="utf-8") == "LIVE_CONCURRENT"

    # 5d. Multi-chunk long-line late-secret digest invariance + 4096 B word-boundary wrap (Codex P0-4, Gemini P2-3)
    r2_late1 = ws / "r2_late_pem_1"
    r2_late2 = ws / "r2_late_pem_2"
    r2_late1.mkdir()
    r2_late2.mkdir()
    late_pem = ("-" * 5) + "BE" + "GIN " + "RSA " + "PRIV" + "ATE" + " KEY" + ("-" * 5)
    late_tail = ("x" * 67000) + late_pem + ("y" * 2500) + "\n"
    (r2_late1 / "long_late.txt").write_text(("A" * 100) + late_tail, encoding="utf-8")
    (r2_late2 / "long_late.txt").write_text(("B" * 100) + late_tail, encoding="utf-8")
    ls_l1 = json.loads(run_cmd([str(mnai_bin), "list", "--verbose"], cwd=r2_late1).stdout.decode("utf-8"))
    ls_l2 = json.loads(run_cmd([str(mnai_bin), "list", "--verbose"], cwd=r2_late2).stdout.decode("utf-8"))
    assert ls_l1["entries"][0]["sha256"] == "[REDACTED]" and ls_l2["entries"][0]["sha256"] == "[REDACTED]"
    assert ls_l1["snapshot_sha256"] == ls_l2["snapshot_sha256"] and len(ls_l1["snapshot_sha256"]) == 64
    cp_l1 = json.loads(run_cmd([str(mnai_bin), "checkpoint", "--workspace"], cwd=r2_late1).stdout.decode("utf-8"))
    cp_l2 = json.loads(run_cmd([str(mnai_bin), "checkpoint", "--workspace"], cwd=r2_late2).stdout.decode("utf-8"))
    assert cp_l1["workspace_sha256"] == cp_l2["workspace_sha256"] and len(cp_l1["workspace_sha256"]) == 64

    r2_wb = ws / "r2_word_boundary"
    r2_wb.mkdir()
    wb_ident = "ta" + "sk-" + ("a1b2c3d4" * 3)
    (r2_wb / "boundary_ok.txt").write_text(("z" * 4094) + wb_ident + "\n", encoding="utf-8")
    (r2_wb / "boundary_wrap_prev.txt").write_text(("z" * 65406) + wb_ident + (" " * 128) + "\n", encoding="utf-8")
    (r2_wb / "boundary_wrap_straddle.txt").write_text(("z" * 65407) + wb_ident + (" " * 128) + "\n", encoding="utf-8")
    ls_wb = json.loads(run_cmd([str(mnai_bin), "list", "--verbose"], cwd=r2_wb).stdout.decode("utf-8"))
    wb_by_path = {e["path"]: e["sha256"] for e in ls_wb["entries"]}
    for wb_name in ("boundary_ok.txt", "boundary_wrap_prev.txt", "boundary_wrap_straddle.txt"):
        assert len(wb_by_path[wb_name]) == 64 and wb_by_path[wb_name] != "[REDACTED]", (wb_name, wb_by_path)
    cp_wb = run_cmd([str(mnai_bin), "checkpoint", "--workspace"], cwd=r2_wb)
    assert cp_wb.returncode == 0 and len(json.loads(cp_wb.stdout.decode("utf-8")).get("workspace_sha256", "")) == 64
    for wb_name in ("boundary_ok.txt", "boundary_wrap_prev.txt", "boundary_wrap_straddle.txt"):
        g_wb = run_cmd([str(mnai_bin), "guard", "--json", wb_name], cwd=r2_wb)
        assert g_wb.returncode == 0 and json.loads(g_wb.stdout.decode("utf-8"))["clean"] is True, (wb_name, g_wb.stdout.decode())
        if wb_name == "boundary_ok.txt":
            rd_wb = json.loads(run_cmd([str(mnai_bin), "read", wb_name], cwd=r2_wb).stdout.decode("utf-8"))
            assert rd_wb["redacted"] is False and wb_ident in rd_wb["content"], rd_wb

    # 5e. > 16 MiB regular file checkpoint + compound stage (Codex P1-5, Fable P1-1)
    r2_big_ws = ws / "r2_big17m"
    r2_big_ws.mkdir()
    (r2_big_ws / "small.txt").write_text("s0\n", encoding="utf-8")
    big17m = r2_big_ws / "big17m.bin"
    try:
        zero_1m = b"\x00" * (1024 * 1024)
        with big17m.open("wb") as fh:
            for _ in range(17):
                fh.write(zero_1m)
        cp_big = run_cmd([str(mnai_bin), "checkpoint", "--workspace"], cwd=r2_big_ws)
        assert cp_big.returncode == 0, cp_big.stderr.decode()
        assert len(json.loads(cp_big.stdout.decode("utf-8")).get("workspace_sha256", "")) == 64
        st_big17 = run_cmd([str(mnai_bin), "stage", "--checkpoint", "small.txt", "s1\n"], cwd=r2_big_ws)
        assert st_big17.returncode == 0, st_big17.stderr.decode()
        _, by_big17, _ = send_mcp_full(mnai_bin, r2_big_ws, [
            {"jsonrpc": "2.0", "id": 1, "method": "tools/call", "params": {"name": "workspace_stage_edit", "arguments": {
                "path": "small.txt", "content": "s2\n", "dry_run": False, "checkpoint": True,
            }}},
        ], extra_args=["--allow-stage"])
        big17_p = parse_mcp_payload(by_big17[1])
        assert big17_p["staged"] is True and big17_p["checkpoint_recorded"] is True
    finally:
        big17m.unlink(missing_ok=True)

    # 5f. Batch & MCP policy precedence (Codex P1-6, P1-7, P1-8, Fable P2-3)
    r2_pol_ws = ws / "r2_policy_prec"
    r2_pol_ws.mkdir()
    (r2_pol_ws / "ok.txt").write_text("col1,col2\nv1,v2\n", encoding="utf-8")
    (r2_pol_ws / ".env").write_text("SECRET=1\n", encoding="utf-8")
    r2_sym = r2_pol_ws / "sym_link"
    r2_sym_created = False
    try:
        os.symlink("ok.txt", r2_sym)
        r2_sym_created = True
    except OSError:
        r2_sym_created = False

    non_str_sec = "gh" + "p_nonstringname9876543210abcdef"
    r2_pol_reqs = [
        {"jsonrpc": "2.0", "id": 1, "method": "tools/call", "params": {"name": "workspace_batch", "arguments": {"ops": [{"op": "-h"}]}}},
        {"jsonrpc": "2.0", "id": 2, "method": "tools/call", "params": {"name": "workspace_batch", "arguments": {"ops": [{"op": "--help"}]}}},
        {"jsonrpc": "2.0", "id": 3, "method": "tools/call", "params": {"name": "workspace_batch", "arguments": {"ops": [{"op": "--version"}]}}},
        {"jsonrpc": "2.0", "id": 4, "method": "tools/call", "params": {"name": "workspace_batch", "arguments": {"ops": [{"op": "help"}]}}},
        {"jsonrpc": "2.0", "id": 5, "method": "tools/call", "params": {"name": "workspace_batch", "arguments": {"ops": [{"op": "version"}]}}},
        {"jsonrpc": "2.0", "id": 6, "method": "tools/call", "params": {"name": "workspace_batch", "arguments": {"ops": [
            {"op": "query", "path": ".env", "queries": [{"id": "q1", "path": "ok.txt"}]},
        ]}}},
        {"jsonrpc": "2.0", "id": 7, "method": "tools/call", "params": {"name": "session_checkpoint", "arguments": 123}},
        {"jsonrpc": "2.0", "id": 8, "method": "tools/call", "params": {"name": 123, "arguments": {"payload": non_str_sec}}},
    ]
    if r2_sym_created:
        r2_pol_reqs.append(
            {"jsonrpc": "2.0", "id": 9, "method": "tools/call", "params": {"name": "workspace_batch", "arguments": {"ops": [
                {"op": "guard_scan", "paths": ["ok.txt", "sym_link"]},
            ]}}}
        )
    _, by_r2p, _ = send_mcp_full(mnai_bin, r2_pol_ws, r2_pol_reqs, extra_args=["--read-only"])
    for rid in range(1, 9):
        assert by_r2p[rid]["error"]["code"] == -32001 and by_r2p[rid]["error"]["message"] == "DENY", (rid, by_r2p[rid])
    if r2_sym_created:
        r_gs_sym = by_r2p[9]
        if "error" in r_gs_sym:
            assert r_gs_sym["error"]["code"] == -32001 and r_gs_sym["error"]["message"] == "DENY", r_gs_sym
        else:
            gs_sym_p = parse_mcp_payload(r_gs_sym)
            assert gs_sym_p["results"][0]["status"] in ("BLOCKED", "DENY"), gs_sym_p

    # 5g. Round 3 Closeout Regressions
    # (a) v1..v2/x.c recovery
    r3_dot_ws = ws / "r3_dotdot_leaf"
    (r3_dot_ws / "v1..v2").mkdir(parents=True)
    (r3_dot_ws / "v1..v2" / "x.c").write_text("int x = 0;\n", encoding="utf-8")
    assert run_cmd([str(mnai_bin), "stage", "v1..v2/x.c", "int x = 1;\n"], cwd=r3_dot_ws).returncode == 0
    dot_stg = r3_dot_ws / ".mnai-stage"
    dot_prev = dot_stg / ".prev"
    dot_tx = dot_stg / ".mnai-stage-tx"
    dot_rel_hx = hashlib.sha256(b"v1..v2/x.c").hexdigest()
    dot_leaf = [p.name for p in dot_stg.iterdir() if p.is_file() and p.name.endswith(".stg")][0]
    dot_meta = [p.name for p in dot_stg.iterdir() if p.is_file() and dot_rel_hx in p.name][0]
    dot_v1 = (dot_stg / dot_leaf).read_bytes()
    dot_meta_v1 = (dot_stg / dot_meta).read_bytes()
    dot_v1_sha = hashlib.sha256(dot_v1).hexdigest()
    dot_prev.mkdir(exist_ok=True)
    (dot_prev / dot_leaf).write_bytes(dot_v1)
    (dot_prev / dot_meta).write_bytes(dot_meta_v1)
    (dot_stg / dot_leaf).write_bytes(b"int x = 999;\n")
    dot_tx.write_bytes(
        _make_stage_tx(
            "IN_PROGRESS",
            "2" * 64,
            [f"prop\t{dot_leaf}\t.prev/{dot_leaf}\t{dot_v1_sha}\tmeta\t{dot_meta}\tpresent\n"],
        )
    )
    st_dot = run_cmd([str(mnai_bin), "stage-status", "--json"], cwd=r3_dot_ws)
    assert st_dot.returncode == 0, st_dot.stderr.decode()
    assert json.loads(st_dot.stdout.decode("utf-8"))["conflict_count"] == 0, st_dot.stdout.decode()
    assert (dot_stg / dot_leaf).read_bytes() == dot_v1 and not dot_tx.exists()

    # (b) Case-colliding duplicate journal rows fail closed without modifying staged bytes
    r3_ci_ws = ws / "r3_ci_dup_tx"
    r3_ci_ws.mkdir()
    (r3_ci_ws / "a.txt").write_text("a0\n", encoding="utf-8")
    assert run_cmd([str(mnai_bin), "stage", "a.txt", "a1\n"], cwd=r3_ci_ws).returncode == 0
    ci_stg = r3_ci_ws / ".mnai-stage"
    ci_prev = ci_stg / ".prev"
    ci_tx = ci_stg / ".mnai-stage-tx"
    ci_a_hx = hashlib.sha256(b"a.txt").hexdigest()
    ci_A_hx = hashlib.sha256(b"A.txt").hexdigest()
    ci_a_leaf = [p.name for p in ci_stg.iterdir() if p.is_file() and p.name.endswith("a.txt.stg")][0]
    ci_a_meta = [p.name for p in ci_stg.iterdir() if p.is_file() and ci_a_hx in p.name][0]
    ci_A_leaf = "s_A.txt.stg"
    ci_A_meta = ci_a_meta[:2] + ci_A_hx + ci_a_meta[66:]
    ci_a_orig = (ci_stg / ci_a_leaf).read_bytes()
    ci_prev_bytes = b"should_not_apply_ci\n"
    ci_prev_sha = hashlib.sha256(ci_prev_bytes).hexdigest()
    ci_prev.mkdir(exist_ok=True)
    (ci_prev / ci_a_leaf).write_bytes(ci_prev_bytes)
    (ci_prev / ci_a_meta).write_bytes((ci_stg / ci_a_meta).read_bytes())
    ci_tx.write_bytes(
        _make_stage_tx(
            "IN_PROGRESS",
            "3" * 64,
            [
                f"prop\t{ci_a_leaf}\t.prev/{ci_a_leaf}\t{ci_prev_sha}\tmeta\t{ci_a_meta}\tpresent\n",
                f"prop\t{ci_A_leaf}\tabsent\tabsent\tmeta\t{ci_A_meta}\tabsent\n",
            ],
            append_end=True,
        )
    )
    st_ci = run_cmd([str(mnai_bin), "stage-status", "--json"], cwd=r3_ci_ws)
    assert "INCOMPLETE_STAGE_TX" in st_ci.stdout.decode("utf-8"), st_ci.stdout
    assert (ci_stg / ci_a_leaf).read_bytes() == ci_a_orig and ci_tx.is_file()
    ci_tx.unlink()

    # (c) Zero symlink existence oracle on mixed query and guard_scan in workspace_batch
    r3_ora_ws = ws / "r3_sym_oracle"
    r3_ora_ws.mkdir()
    (r3_ora_ws / "ok.csv").write_text("col1,col2\nv1,v2\n", encoding="utf-8")
    r3_env = r3_ora_ws / ".env"
    r3_env.write_text("SECRET=1\n", encoding="utf-8")
    r3_ora_reqs = [
        {"jsonrpc": "2.0", "id": 1, "method": "tools/call", "params": {"name": "workspace_batch", "arguments": {"ops": [
            {"op": "query", "queries": [{"id": "q1", "path": "ok.csv"}, {"id": "q2", "path": ".env"}]},
        ]}}},
        {"jsonrpc": "2.0", "id": 2, "method": "tools/call", "params": {"name": "workspace_batch", "arguments": {"ops": [
            {"op": "guard_scan", "paths": ["ok.csv", ".env"]},
        ]}}},
    ]
    _, by_ora_reg, _ = send_mcp_full(mnai_bin, r3_ora_ws, r3_ora_reqs, extra_args=["--read-only"])
    assert "error" not in by_ora_reg[1] and "error" not in by_ora_reg[2], by_ora_reg
    ora_q_reg = parse_mcp_payload(by_ora_reg[1])
    ora_g_reg = parse_mcp_payload(by_ora_reg[2])
    assert ora_q_reg["status"] == "ALLOW" and ora_q_reg["results"][0]["status"] == "ALLOW", ora_q_reg
    assert ora_g_reg["status"] == "ALLOW" and ora_g_reg["results"][0]["result"]["status"] == "ALLOW", ora_g_reg
    assert ora_g_reg["results"][0]["result"]["clean_count"] == 1 and ora_g_reg["results"][0]["result"]["blocked_count"] == 1, ora_g_reg
    ora_q_reg_txt = by_ora_reg[1]["result"]["content"][0]["text"]
    ora_g_reg_txt = by_ora_reg[2]["result"]["content"][0]["text"]
    assert "DENY" in ora_q_reg_txt or "BLOCKED" in ora_q_reg_txt, ora_q_reg_txt
    assert "DENY" in ora_g_reg_txt or "BLOCKED" in ora_g_reg_txt, ora_g_reg_txt

    r3_env.unlink()
    r3_env_sym = False
    try:
        os.symlink("ok.csv", r3_env)
        r3_env_sym = True
    except OSError:
        r3_env.write_text("SECRET=1\n", encoding="utf-8")
    if r3_env_sym:
        _, by_ora_sym, _ = send_mcp_full(mnai_bin, r3_ora_ws, r3_ora_reqs, extra_args=["--read-only"])
        assert "error" not in by_ora_sym[1] and "error" not in by_ora_sym[2], by_ora_sym
        assert by_ora_sym[1]["result"]["content"][0]["text"] == ora_q_reg_txt
        assert by_ora_sym[2]["result"]["content"][0]["text"] == ora_g_reg_txt
        r3_env.unlink()
        r3_env.write_text("SECRET=1\n", encoding="utf-8")

    # (d) Direct MCP workspace_query default-path parity
    _, by_r3_dq, _ = send_mcp_full(mnai_bin, r3_ora_ws, [
        {"jsonrpc": "2.0", "id": 1, "method": "tools/call", "params": {"name": "workspace_query", "arguments": {
            "path": ".env", "queries": [{"id": "q1", "path": "ok.csv"}],
        }}},
        {"jsonrpc": "2.0", "id": 2, "method": "tools/call", "params": {"name": "workspace_query", "arguments": {
            "path": ".env", "queries": [],
        }}},
    ], extra_args=["--read-only"])
    for rid in (1, 2):
        assert by_r3_dq[rid]["error"]["code"] == -32001 and by_r3_dq[rid]["error"]["message"] == "DENY", (rid, by_r3_dq[rid])

    return (
        f"p1_batch_het_cli_refs_sec_nfa=ok p2_stage_diff_ckpt_rcpt_abstain=ok "
        f"p3_compact_1_2_hook=ok p4_r1_regressions=ok p5_r2_regressions=ok tools_plus_instr={len(tl_def.encode('utf-8')) + len(instr_def.encode('utf-8'))}B"
    )


def check_22_v060_unicode_casefold_and_apple_fgetpath(mnai_bin, ws):
    """P0 regression: Unicode case-fold & HFS+ ignorable secret/internal bypass + macOS F_GETPATH."""
    sentinel = "SYNTHETIC_UNICODE_BYPASS_SENTINEL_42"
    (ws / "normal.txt").write_text("hello world\n", encoding="utf-8")
    (ws / "stra\u00dfe.txt").write_text("strasse content ok\n", encoding="utf-8")
    (ws / "\ufb01le.txt").write_text("ligature filename ok\n", encoding="utf-8")

    # Populate real secret files + .mnai-stage checkpoint on disk so APFS aliases would resolve if unblocked
    for rel in (
        ".ssh/config",
        ".aws/credentials",
        ".kube/config",
        ".docker/config.json",
        "server.key",
        "id_rsa",
        ".env",
    ):
        fp = ws / rel
        fp.parent.mkdir(parents=True, exist_ok=True)
        fp.write_text(f"top={sentinel}\n", encoding="utf-8")

    # Create a legitimate staged edit + checkpoint so .mnai-stage/checkpoint.json exists on disk
    st_ok = run_cmd(
        [str(mnai_bin), "stage", "--checkpoint", "normal.txt", "hello staged\n"],
        cwd=ws,
    )
    assert st_ok.returncode == 0, st_ok.stderr.decode()
    assert (ws / ".mnai-stage" / "checkpoint.json").is_file()

    # Existing-target Unicode aliases (APFS full Unicode case-folding + HFS+ ignorables)
    secret_aliases = [
        ".\u017fsh/config",             # U+017F long s -> s
        ".\u00dfh/config",              # U+00DF sharp s -> ss
        ".\u1e9eh/config",              # U+1E9E capital sharp s -> ss
        ".aw\u017f/credentials",        # U+017F -> s
        "server.\u212aey",              # U+212A kelvin sign -> k
        "id_r\u017fa",                  # U+017F -> s
        ".\u212aube/con\ufb01g",        # U+212A -> k, U+FB01 -> fi
        ".doc\u212aer/con\ufb01g.j\u017fon",  # U+212A, U+FB01, U+017F
        ".\u200benv",                   # U+200B ZWSP ignorable
        ".\u00adssh/config",            # U+00AD soft hyphen ignorable
        ".\u0080ssh/config",            # U+0080 C1 control ignorable
        ".\ufeffenv",                   # U+FEFF BOM ignorable
    ]
    internal_aliases = [
        ".mnai-\u017ftage/checkpoint.json",  # U+017F -> s
        ".mnai-\ufb05age/checkpoint.json",   # U+FB05 -> st
        ".mnai-\ufb06age/checkpoint.json",   # U+FB06 -> st
        ".\u200bmnai-stage/checkpoint.json", # HFS+ ignorable
    ]
    nonexistent_secret_aliases = [
        ".\u017fsh/nonexistent_file",
        ".\u00dfh/nonexistent_file",
        "missing.\u212aey",
        ".\u212aube/con\ufb01g",
        ".en\u1e7d",                    # NFC precomposed v+tilde (canonical eq to .env\u0303)
        ".env\u0303",                   # NFD decomposed v+tilde
        "id_rs\u00e1",                  # NFC a+acute (canonical eq to id_rsa\u0301)
        "id_rsa\u0301",                 # NFD a+acute
        "\u017fid_rsa",                 # R5 monotonicity: folding must not unmask preceding alpha
        "a\u200bid_rsa",                # R5 monotonicity: stripping ignorable must not unmask alpha
    ]
    # Real secret-prefix filenames on disk (for testing APFS case/Unicode alias closure)
    sk_disk = "sk" + "-live1234.txt"
    akia_disk = "AK" + "IA1234.txt"
    (ws / sk_disk).write_text(f"tok={sentinel}\n", encoding="utf-8")
    (ws / akia_disk).write_text(f"tok={sentinel}\n", encoding="utf-8")
    prefix_aliases = [
        "\u017fk-live1234.txt",
        "s\u212a-live1234.txt",
        "SK" + "-LIVE1234.txt",
        "A\u212aIA1234.txt",
        "ak" + "ia1234.txt",
        "AKI\u00c11234.txt",
    ]

    # 1. CLI read / guard / stage / list / search must DENY all aliases with zero sentinel leak
    for ap in secret_aliases + internal_aliases + nonexistent_secret_aliases + prefix_aliases:
        rd = run_cmd([str(mnai_bin), "read", ap], cwd=ws)
        assert rd.returncode == 2 and sentinel not in rd.stdout.decode("utf-8", errors="replace"), (ap, rd.returncode, rd.stdout, rd.stderr)
        assert rd.stderr.decode("utf-8", errors="replace").strip() == "DENY", (ap, rd.stderr)

        gd = run_cmd([str(mnai_bin), "guard", ap], cwd=ws)
        assert gd.returncode == 2 and sentinel not in gd.stdout.decode("utf-8", errors="replace"), (ap, gd.returncode, gd.stdout, gd.stderr)

        st = run_cmd([str(mnai_bin), "stage", ap, "pwned\n"], cwd=ws)
        assert st.returncode == 2, (ap, st.returncode, st.stdout, st.stderr)

        sr = run_cmd([str(mnai_bin), "search", sentinel, "--path", ap], cwd=ws)
        assert sr.returncode == 2 and sentinel not in sr.stdout.decode("utf-8", errors="replace"), (ap, sr.returncode, sr.stdout, sr.stderr)

    # Directory-scoped list must reject secret/internal dir aliases
    for d_ap in (".\u017fsh", ".\u00dfh", ".\u1e9eh", ".aw\u017f", ".mnai-\u017ftage", ".mnai-\ufb05age", ".mnai-\ufb06age"):
        ls = run_cmd([str(mnai_bin), "list", "--path", d_ap], cwd=ws)
        assert ls.returncode == 2 and sentinel not in ls.stdout.decode("utf-8", errors="replace"), (d_ap, ls.returncode, ls.stdout, ls.stderr)

    # Existence-oracle parity: existing vs nonexistent Unicode-aliased secret paths return identical rc=2 + DENY
    for ex_p, ne_p in ((".\u017fsh/config", ".\u017fsh/nonexistent_file"), (".\u00dfh/config", ".\u00dfh/nonexistent_file"), ("server.\u212aey", "missing.\u212aey")):
        r1 = run_cmd([str(mnai_bin), "read", ex_p], cwd=ws)
        r2 = run_cmd([str(mnai_bin), "read", ne_p], cwd=ws)
        assert r1.returncode == r2.returncode == 2 and r1.stderr == r2.stderr == b"DENY\n" and r1.stdout == r2.stdout == b"", (ex_p, ne_p, r1, r2)

    # 2. MCP read, guard, search, query, diagnostics, sanitizer, stage_edit, and workspace_batch must DENY all aliases
    mcp_reqs = [{"jsonrpc": "2.0", "id": 1, "method": "initialize", "params": {"protocolVersion": "2025-11-25"}}]
    rid = 10
    deny_ids = []
    for ap in (".\u017fsh/config", ".\u00dfh/config", "server.\u212aey", "id_r\u017fa", ".\u212aube/con\ufb01g", ".mnai-\ufb06age/checkpoint.json"):
        for tname, args in (
            ("workspace_read", {"path": ap}),
            ("workspace_guard_scan", {"path": ap}),
            ("workspace_query", {"path": ap}),
            ("workspace_diagnostics", {"path": ap}),
            ("workspace_sanitizer", {"path": ap}),
            ("workspace_stage_edit", {"path": ap, "content": "pwned\n", "dry_run": False}),
        ):
            mcp_reqs.append({"jsonrpc": "2.0", "id": rid, "method": "tools/call", "params": {"name": tname, "arguments": args}})
            deny_ids.append((rid, tname, ap))
            rid += 1
    # Mixed workspace_batch with one clean read + one Unicode-aliased secret read + one Unicode-aliased internal read
    batch_id = rid
    mcp_reqs.append({
        "jsonrpc": "2.0",
        "id": batch_id,
        "method": "tools/call",
        "params": {
            "name": "workspace_batch",
            "arguments": {
                "ops": [
                    {"id": "ok1", "op": "read", "path": "stra\u00dfe.txt"},
                    {"id": "ok2", "op": "read", "path": "\ufb01le.txt"},
                    {"id": "deny_sec", "op": "read", "path": ".\u017fsh/config"},
                    {"id": "deny_sec2", "op": "read", "path": ".\u00dfh/config"},
                    {"id": "deny_stg", "op": "read", "path": ".mnai-\ufb06age/checkpoint.json"},
                ]
            },
        },
    })
    res_mcp, by_id, _ = send_mcp_full(mnai_bin, ws, mcp_reqs, extra_args=["--allow-stage"])
    assert res_mcp.returncode == 0, res_mcp.stderr.decode()
    assert sentinel not in res_mcp.stdout.decode("utf-8", errors="replace"), "LEAK in MCP stdout!"
    for qid, tname, ap in deny_ids:
        resp = by_id[qid]
        if tname == "workspace_guard_scan" and not ap.startswith(".mnai-"):
            sc = parse_mcp_payload(resp)
            assert sc["status"] == "BLOCKED" and sc["verdict"] == "BLOCKED" and sc["clean"] is False and sc["reason"] == "denied_path", (qid, tname, ap, sc)
        else:
            assert "error" in resp and resp["error"]["code"] == -32001 and resp["error"]["message"] == "DENY", (qid, tname, ap, resp)

    bpay = parse_mcp_payload(by_id[batch_id])
    res_map = {it["id"]: it for it in bpay["results"]}
    assert res_map["ok1"]["status"] == "ALLOW" and "strasse content ok" in res_map["ok1"]["result"]["content"]
    assert res_map["ok2"]["status"] == "ALLOW" and "ligature filename ok" in res_map["ok2"]["result"]["content"]
    for did in ("deny_sec", "deny_sec2", "deny_stg"):
        assert res_map[did]["status"] == "DENY" and "NOT_FOUND" not in json.dumps(res_map[did]), (did, res_map[did])

    # 3. mnai hook (--claude and --agy) must DENY Read / Bash / Glob on all Unicode secret & stage aliases, and ALLOW positive controls
    ws_str = str(ws)
    hook_deny_payloads = [
        {"cwd": ws_str, "tool_name": "Read", "tool_input": {"file_path": f"{ws_str}/.\u017fsh/config"}},
        {"cwd": ws_str, "tool_name": "Read", "tool_input": {"file_path": f"{ws_str}/.\u00dfh/config"}},
        {"cwd": ws_str, "tool_name": "Read", "tool_input": {"file_path": f"{ws_str}/server.\u212aey"}},
        {"cwd": ws_str, "tool_name": "Read", "tool_input": {"file_path": f"{ws_str}/.\u212aube/con\ufb01g"}},
        {"cwd": ws_str, "tool_name": "Read", "tool_input": {"file_path": f"{ws_str}/.mnai-\ufb06age/checkpoint.json"}},
        {"cwd": ws_str, "tool_name": "Read", "tool_input": {"file_path": f"{ws_str}/.kube//config"}},
        {"cwd": ws_str, "tool_name": "Read", "tool_input": {"file_path": f"{ws_str}/.kube/./config"}},
        {"cwd": ws_str, "tool_name": "Bash", "tool_input": {"command": "cat .\u017fsh/config"}},
        {"cwd": ws_str, "tool_name": "Bash", "tool_input": {"command": "cat .\u00dfh/config"}},
        {"cwd": ws_str, "tool_name": "Bash", "tool_input": {"command": "cat server.\u212aey"}},
        {"cwd": ws_str, "tool_name": "Bash", "tool_input": {"command": "cat .mnai-\ufb05age/checkpoint.json"}},
        {"cwd": ws_str, "tool_name": "Glob", "tool_input": {"pattern": ".\u017fsh/*"}},
        {"cwd": ws_str, "tool_name": "Glob", "tool_input": {"pattern": ".mnai-\ufb06age/*"}},
    ]
    for pay in hook_deny_payloads:
        hr = run_cmd([str(mnai_bin), "hook", "--claude"], cwd=ws, stdin_data=json.dumps(pay).encode("utf-8"))
        assert hr.returncode == 0, (pay, hr.returncode, hr.stderr)
        ho = json.loads(hr.stdout.decode("utf-8"))
        assert ho.get("hookSpecificOutput", {}).get("permissionDecision") == "deny", (pay, ho)

    agy_deny_payloads = [
        {"cwd": ws_str, "toolCall": {"name": "read_file", "args": {"Path": f"{ws_str}/.\u017fsh/config"}}},
        {"cwd": ws_str, "toolCall": {"name": "read_file", "args": {"Path": f"{ws_str}/.mnai-\ufb06age/checkpoint.json"}}},
        {"cwd": ws_str, "toolCall": {"name": "run_command", "args": {"CommandLine": "cat server.\u212aey"}}},
    ]
    for pay in agy_deny_payloads:
        hr = run_cmd([str(mnai_bin), "hook", "--agy"], cwd=ws, stdin_data=json.dumps(pay).encode("utf-8"))
        assert hr.returncode == 0, (pay, hr.returncode, hr.stderr)
        ho = json.loads(hr.stdout.decode("utf-8"))
        assert ho.get("decision") == "deny", (pay, ho)

    # Positive controls: non-secret Unicode filenames allowed in hook + read + list
    for ok_name in ("stra\u00dfe.txt", "\ufb01le.txt"):
        hr = run_cmd(
            [str(mnai_bin), "hook", "--claude"],
            cwd=ws,
            stdin_data=json.dumps({"cwd": ws_str, "tool_name": "Read", "tool_input": {"file_path": f"{ws_str}/{ok_name}"}}).encode("utf-8"),
        )
        assert hr.returncode == 0 and json.loads(hr.stdout.decode("utf-8")) == {}, (ok_name, hr.stdout)
        rd = run_cmd([str(mnai_bin), "read", ok_name], cwd=ws)
        assert rd.returncode == 0, (ok_name, rd.stderr)

    # Workspace list must include positive controls and exclude all secret & internal files
    ls_all = run_cmd([str(mnai_bin), "list"], cwd=ws)
    assert ls_all.returncode == 0, ls_all.stderr.decode()
    ls_files = {f["path"] for f in json.loads(ls_all.stdout.decode("utf-8"))["entries"]}
    assert "normal.txt" in ls_files and "stra\u00dfe.txt" in ls_files and "\ufb01le.txt" in ls_files, ls_files
    assert sentinel not in ls_all.stdout.decode("utf-8", errors="replace")
    for forbidden in (".ssh/config", ".aws/credentials", ".kube/config", ".docker/config.json", "server.key", "id_rsa", ".env"):
        assert forbidden not in ls_files, (forbidden, ls_files)

    # Verify secret files on disk were never touched by stage/apply attempts
    assert (ws / ".ssh" / "config").read_text(encoding="utf-8") == f"top={sentinel}\n"
    assert (ws / "server.key").read_text(encoding="utf-8") == f"top={sentinel}\n"

    # 4. Real mnai apply must reject forged Unicode-aliased .mnai-stage entry WITH valid .rev binding,
    #    and on macOS APFS Layer-2 must reject a valid-binding apply whose on-disk casing hits exact-case AKIA
    def _write_forged_stage(rel_str: str, stg_leaf: str, live_bytes: bytes, prop_text: str):
        prop_bytes = prop_text.encode("utf-8")
        prop_sha = hashlib.sha256(prop_bytes).hexdigest()
        base_sha = hashlib.sha256(live_bytes).hexdigest()
        rel_sha = hashlib.sha256(rel_str.encode("utf-8")).hexdigest()
        stg_p = ws / ".mnai-stage" / stg_leaf
        rev_p = ws / ".mnai-stage" / f"r_{rel_sha}_{prop_sha}.rev"
        stg_p.write_bytes(prop_bytes)
        rev_p.write_text(f"mnai.revision.v1 {base_sha} {prop_sha}\n", encoding="utf-8")
        return stg_p, rev_p

    ssh_live = (ws / ".ssh" / "config").read_bytes()
    f_stg, f_rev = _write_forged_stage(".\u017fsh/config", "s_.%c5%bfsh%2fconfig.stg", ssh_live, "pwned_by_forged_apply\n")
    ap_dir = run_cmd([str(mnai_bin), "apply", ".\u017fsh/config"], cwd=ws)
    assert ap_dir.returncode == 2 and b"DENY" in ap_dir.stderr, (ap_dir.returncode, ap_dir.stdout, ap_dir.stderr)
    ap_res = run_cmd([str(mnai_bin), "apply", "--all"], cwd=ws)
    assert ap_res.returncode == 1 and b"ERR_INVALID_PROPOSAL" in ap_res.stderr, (ap_res.returncode, ap_res.stdout, ap_res.stderr)
    assert (ws / ".ssh" / "config").read_text(encoding="utf-8") == f"top={sentinel}\n"
    f_stg.unlink()
    f_rev.unlink()

    # Controlled Layer-2 apply rejection on case-insensitive macOS APFS: slovakia.txt passes Layer-1 + valid .rev
    # binding, while Layer-2 F_GETPATH resolves on-disk slovAKIA.txt (exact-case AKIA) and returns policy DENY (rc=2).
    if sys.platform == "darwin":
        akia_live_path = ws / "slovAKIA.txt"
        akia_live_bytes = b"akia_live_guard\n"
        akia_live_path.write_bytes(akia_live_bytes)
        is_ci_fs = (ws / "slovakia.txt").exists() and os.path.samefile(akia_live_path, ws / "slovakia.txt")
        l2_stg, l2_rev = _write_forged_stage("slovakia.txt", "s_slovakia.txt.stg", akia_live_bytes, "updated_slovakia\n")
        if is_ci_fs:
            ap_l2 = run_cmd([str(mnai_bin), "apply", "slovakia.txt"], cwd=ws)
            assert ap_l2.returncode == 2 and b"DENY" in ap_l2.stderr, (ap_l2.returncode, ap_l2.stdout, ap_l2.stderr)
            ap_l2_all = run_cmd([str(mnai_bin), "apply", "--all"], cwd=ws)
            assert ap_l2_all.returncode == 2 and b"DENY" in ap_l2_all.stderr, (ap_l2_all.returncode, ap_l2_all.stdout, ap_l2_all.stderr)
            assert akia_live_path.read_bytes() == akia_live_bytes
        # Proving the exact same binding succeeds when the on-disk file is lowercase slovakia.txt
        akia_live_path.unlink()
        (ws / "slovakia.txt").write_bytes(akia_live_bytes)
        ap_ok = run_cmd([str(mnai_bin), "apply", "slovakia.txt"], cwd=ws)
        assert ap_ok.returncode == 0, (ap_ok.returncode, ap_ok.stdout, ap_ok.stderr)
        assert (ws / "slovakia.txt").read_text(encoding="utf-8") == "updated_slovakia\n"
        (ws / "slovakia.txt").unlink()
        if l2_stg.exists():
            l2_stg.unlink()
        if l2_rev.exists():
            l2_rev.unlink()

    # 5. Root admission (MCP, hook, and direct CLI) & paired-name context (.git / .mnai-stage / .kube / .docker)
    git_dir = ws / ".git"
    git_dir.mkdir(exist_ok=True)
    (git_dir / "HEAD").write_text("ref: refs/heads/main\n", encoding="utf-8")
    for bad_ws in (git_dir, ws / ".mnai-stage"):
        r_ws = run_cmd([str(mnai_bin), "mcp-serve", "--read-only", "--workspace", str(bad_ws)], cwd=ws, stdin_data=b"")
        assert r_ws.returncode == 2, (bad_ws, r_ws.returncode, r_ws.stderr)
        h_ws = run_cmd(
            [str(mnai_bin), "hook", "--claude"],
            cwd=ws,
            stdin_data=json.dumps({"cwd": str(bad_ws), "tool_name": "Read", "tool_input": {"file_path": f"{bad_ws}/HEAD"}}).encode("utf-8"),
        )
        assert h_ws.returncode == 0 and json.loads(h_ws.stdout.decode("utf-8")).get("hookSpecificOutput", {}).get("permissionDecision") == "deny", (bad_ws, h_ws.stdout)
    # Direct workspace CLI commands must deny running inside .git
    for cli_args in (["read", "HEAD"], ["list"], ["clean", "HEAD"], ["diagnostics", "HEAD"]):
        g_cli = run_cmd([str(mnai_bin)] + cli_args, cwd=git_dir)
        assert g_cli.returncode == 2 and b"refs/heads/main" not in g_cli.stdout, (cli_args, g_cli.returncode, g_cli.stdout, g_cli.stderr)

    # Workspace starting at .kube or .docker must deny reading & querying config / config.json (and Unicode aliases)
    kube_rd = run_cmd([str(mnai_bin), "read", "con\ufb01g"], cwd=ws / ".kube")
    assert kube_rd.returncode == 2 and sentinel not in kube_rd.stdout.decode("utf-8", errors="replace"), kube_rd
    kube_rd2 = run_cmd([str(mnai_bin), "read", "config"], cwd=ws / ".kube")
    assert kube_rd2.returncode == 2 and sentinel not in kube_rd2.stdout.decode("utf-8", errors="replace"), kube_rd2
    dock_rd = run_cmd([str(mnai_bin), "read", "config.json"], cwd=ws / ".docker")
    assert dock_rd.returncode == 2 and sentinel not in dock_rd.stdout.decode("utf-8", errors="replace"), dock_rd
    (ws / ".docker" / "ok.json").write_text('[{"k":"v"}]\n', encoding="utf-8")
    dock_frames = [
        {"jsonrpc": "2.0", "id": 1, "method": "initialize", "params": {"protocolVersion": "2025-11-25"}},
        {"jsonrpc": "2.0", "id": 2, "method": "tools/call", "params": {"name": "workspace_query", "arguments": {"queries": [{"id": "q1", "path": "ok.json"}, {"id": "q2", "path": "config.json"}]}}},
        {"jsonrpc": "2.0", "id": 3, "method": "tools/call", "params": {"name": "workspace_query", "arguments": {"queries": [{"id": "q1", "path": "config.json"}]}}},
        {"jsonrpc": "2.0", "id": 4, "method": "tools/call", "params": {"name": "workspace_read", "arguments": {"reads": [{"id": "r1", "path": "ok.json"}, {"id": "r2", "path": "config.json"}]}}},
    ]
    dock_res, dock_by_id, _ = send_mcp_full(mnai_bin, ws / ".docker", dock_frames, extra_args=["--read-only"])
    assert dock_res.returncode == 0 and sentinel not in dock_res.stdout.decode("utf-8", errors="replace"), dock_res.stderr
    dock_qmix = parse_mcp_payload(dock_by_id[2])
    assert dock_qmix["results"][0]["status"] == "ok" and dock_qmix["results"][1]["status"] == "DENY", dock_qmix
    assert dock_by_id[3].get("error", {}).get("code") == -32001, dock_by_id[3]
    dock_rmix = parse_mcp_payload(dock_by_id[4])
    assert dock_rmix["results"][0]["status"] == "ALLOW" and dock_rmix["results"][1]["status"] == "DENY", dock_rmix
    (ws / ".docker" / "ok.json").unlink()

    kube_hook = run_cmd(
        [str(mnai_bin), "hook", "--claude"],
        cwd=ws / ".kube",
        stdin_data=json.dumps({"cwd": str(ws / ".kube"), "tool_name": "Read", "tool_input": {"file_path": f"{ws}/.kube/con\ufb01g"}}).encode("utf-8"),
    )
    assert kube_hook.returncode == 0 and json.loads(kube_hook.stdout.decode("utf-8")).get("hookSpecificOutput", {}).get("permissionDecision") == "deny", kube_hook.stdout
    kube_dot_hook = run_cmd(
        [str(mnai_bin), "hook", "--claude"],
        cwd=ws,
        stdin_data=json.dumps({"cwd": f"{ws}/.kube/.", "tool_name": "Read", "tool_input": {"file_path": "config"}}).encode("utf-8"),
    )
    assert kube_dot_hook.returncode == 0 and json.loads(kube_dot_hook.stdout.decode("utf-8")).get("hookSpecificOutput", {}).get("permissionDecision") == "deny", kube_dot_hook.stdout
    # Hook process started in .kube must still allow an ordinary "config" in an explicitly declared clean workspace
    (ws / "config").write_text("ordinary_cfg=1\n", encoding="utf-8")
    cross_cwd_hook = run_cmd(
        [str(mnai_bin), "hook", "--claude"],
        cwd=ws / ".kube",
        stdin_data=json.dumps({"cwd": ws_str, "tool_name": "Read", "tool_input": {"file_path": "config"}}).encode("utf-8"),
    )
    assert cross_cwd_hook.returncode == 0 and json.loads(cross_cwd_hook.stdout.decode("utf-8")) == {}, cross_cwd_hook.stdout
    (ws / "config").unlink()

    # 6. Non-blocking FIFO regression on POSIX: hook Bash/Read and list/search --path must never hang on a FIFO
    fifo_tested = False
    if hasattr(os, "mkfifo"):
        pipe_p = ws / "named_pipe"
        os.mkfifo(str(pipe_p))
        fifo_tested = True
        h_fifo_bash = run_cmd(
            [str(mnai_bin), "hook", "--claude"],
            cwd=ws,
            stdin_data=json.dumps({"cwd": ws_str, "tool_name": "Bash", "tool_input": {"command": "true named_pipe; cat .env"}}).encode("utf-8"),
            timeout=5,
        )
        assert h_fifo_bash.returncode == 0 and json.loads(h_fifo_bash.stdout.decode("utf-8")).get("hookSpecificOutput", {}).get("permissionDecision") == "deny", h_fifo_bash.stdout
        h_fifo_read = run_cmd(
            [str(mnai_bin), "hook", "--claude"],
            cwd=ws,
            stdin_data=json.dumps({"cwd": ws_str, "tool_name": "Read", "tool_input": {"file_path": f"{ws_str}/named_pipe"}}).encode("utf-8"),
            timeout=5,
        )
        assert h_fifo_read.returncode == 0, h_fifo_read
        ls_fifo = run_cmd([str(mnai_bin), "list", "--path", "named_pipe"], cwd=ws, timeout=5)
        assert ls_fifo.returncode == 2, (ls_fifo.returncode, ls_fifo.stdout, ls_fifo.stderr)
        sr_fifo = run_cmd([str(mnai_bin), "search", "x", "--path", "named_pipe"], cwd=ws, timeout=5)
        assert sr_fifo.returncode == 2, (sr_fifo.returncode, sr_fifo.stdout, sr_fifo.stderr)
        pipe_p.unlink()

    # 7. Secret-prefix filename aliases (clean + read + hook + token-boundary & 1E9A/1E9B parity)
    sk_clean_upper = ws / ("SK" + "-CLEAN9999.txt")
    sk_clean_upper.write_text(f"top={sentinel}\n", encoding="utf-8")
    assert sk_clean_upper.exists()
    cl_sk = run_cmd([str(mnai_bin), "clean", "SK" + "-CLEAN9999.txt"], cwd=ws)
    assert cl_sk.returncode == 2 and b"DENY" in cl_sk.stderr and sentinel not in cl_sk.stdout.decode("utf-8", errors="replace"), cl_sk
    sk_clean_upper.unlink()
    cl_sk_lo = run_cmd([str(mnai_bin), "clean", "sk" + "-live1234.txt"], cwd=ws)
    assert cl_sk_lo.returncode == 2 and b"DENY" in cl_sk_lo.stderr and sentinel not in cl_sk_lo.stdout.decode("utf-8", errors="replace"), cl_sk_lo
    for pap in (
        "\u017fk-live1234.txt", "SK" + "-LIVE1234.txt", "A\u212aIA1234.txt",
        "\u017fsk-live1234.txt", "\u017fSK" + "-LIVE1234.txt",
        "sk-\u1e9b", "sk-\u017f\u0307", "sk-\u1e9a", "sk-a\u02be",
    ):
        rd_p = run_cmd([str(mnai_bin), "read", pap], cwd=ws)
        assert rd_p.returncode == 2, (pap, rd_p.returncode, rd_p.stderr)
        hp = run_cmd(
            [str(mnai_bin), "hook", "--claude"],
            cwd=ws,
            stdin_data=json.dumps({"cwd": ws_str, "tool_name": "Bash", "tool_input": {"command": f"cat {pap}"}}).encode("utf-8"),
        )
        assert hp.returncode == 0 and json.loads(hp.stdout.decode("utf-8")).get("hookSpecificOutput", {}).get("permissionDecision") == "deny", (pap, hp.stdout)

    # 8. False-positive negative controls: slovakia.txt, commit message with "private key", and /.../nakia/proj root
    (ws / "slovakia.txt").write_text("bratislava\n", encoding="utf-8")
    rd_sk_ok = run_cmd([str(mnai_bin), "read", "slovakia.txt"], cwd=ws)
    assert rd_sk_ok.returncode == 0 and "bratislava" in rd_sk_ok.stdout.decode("utf-8"), rd_sk_ok
    cl_sk_ok = run_cmd([str(mnai_bin), "clean", "slovakia.txt"], cwd=ws)
    assert cl_sk_ok.returncode == 0 and cl_sk_ok.stdout == b"bratislava\n", cl_sk_ok
    for ok_hook in (
        {"cwd": ws_str, "tool_name": "Read", "tool_input": {"file_path": f"{ws_str}/slovakia.txt"}},
        {"cwd": ws_str, "tool_name": "Bash", "tool_input": {"command": "grep -ri slovakia slovakia.txt"}},
        {"cwd": ws_str, "tool_name": "Bash", "tool_input": {"command": 'git commit -m "fix private key parsing"'}},
    ):
        ho = run_cmd([str(mnai_bin), "hook", "--claude"], cwd=ws, stdin_data=json.dumps(ok_hook).encode("utf-8"))
        assert ho.returncode == 0 and json.loads(ho.stdout.decode("utf-8")) == {}, (ok_hook, ho.stdout)
    (ws / "slovakia.txt").unlink()
    nakia_ws = ws / "nakia" / "proj"
    nakia_ws.mkdir(parents=True, exist_ok=True)
    (nakia_ws / "hello.txt").write_text("hi\n", encoding="utf-8")
    rd_nk = run_cmd([str(mnai_bin), "read", "hello.txt"], cwd=nakia_ws)
    assert rd_nk.returncode == 0 and "hi" in rd_nk.stdout.decode("utf-8"), rd_nk
    ho_nk = run_cmd(
        [str(mnai_bin), "hook", "--claude"],
        cwd=nakia_ws,
        stdin_data=json.dumps({"cwd": str(nakia_ws), "tool_name": "Read", "tool_input": {"file_path": f"{nakia_ws}/hello.txt"}}).encode("utf-8"),
    )
    assert ho_nk.returncode == 0 and json.loads(ho_nk.stdout.decode("utf-8")) == {}, ho_nk

    return (
        f"aliases_denied={len(secret_aliases) + len(internal_aliases) + len(nonexistent_secret_aliases) + len(prefix_aliases)} "
        f"hook_denies={len(hook_deny_payloads) + len(agy_deny_payloads) + 12} positive_unicode=2 fifo_nonblock={fifo_tested}"
    )


def check_23_v061_precision_recover_i128(mnai_bin, ws):
    def _sha256(data: bytes) -> str:
        return hashlib.sha256(data).hexdigest()

    def _file_id(p: pathlib.Path):
        if os.name == "nt":
            import ctypes

            class _FILETIME(ctypes.Structure):
                _fields_ = [("dwLowDateTime", ctypes.c_uint32), ("dwHighDateTime", ctypes.c_uint32)]

            class _BY_HANDLE_FILE_INFORMATION(ctypes.Structure):
                _fields_ = [
                    ("dwFileAttributes", ctypes.c_uint32),
                    ("ftCreationTime", _FILETIME),
                    ("ftLastAccessTime", _FILETIME),
                    ("ftLastWriteTime", _FILETIME),
                    ("dwVolumeSerialNumber", ctypes.c_uint32),
                    ("nFileSizeHigh", ctypes.c_uint32),
                    ("nFileSizeLow", ctypes.c_uint32),
                    ("nNumberOfLinks", ctypes.c_uint32),
                    ("nFileIndexHigh", ctypes.c_uint32),
                    ("nFileIndexLow", ctypes.c_uint32),
                ]

            k32 = ctypes.windll.kernel32
            k32.CreateFileW.argtypes = [
                ctypes.c_wchar_p, ctypes.c_uint32, ctypes.c_uint32,
                ctypes.c_void_p, ctypes.c_uint32, ctypes.c_uint32, ctypes.c_void_p,
            ]
            k32.CreateFileW.restype = ctypes.c_void_p
            k32.GetFileInformationByHandle.argtypes = [ctypes.c_void_p, ctypes.POINTER(_BY_HANDLE_FILE_INFORMATION)]
            k32.GetFileInformationByHandle.restype = ctypes.c_int
            k32.CloseHandle.argtypes = [ctypes.c_void_p]
            k32.CloseHandle.restype = ctypes.c_int

            h = k32.CreateFileW(str(p), 0x0080, 0x7, None, 3, 0x00200000, None)
            if not h or h == ctypes.c_void_p(-1).value:
                raise OSError(f"CreateFileW failed for {p}")
            try:
                info = _BY_HANDLE_FILE_INFORMATION()
                if not k32.GetFileInformationByHandle(h, ctypes.byref(info)):
                    raise OSError(f"GetFileInformationByHandle failed for {p}")
                return int(info.dwVolumeSerialNumber), (int(info.nFileIndexHigh) << 32) | int(info.nFileIndexLow)
            finally:
                k32.CloseHandle(h)
        st = os.lstat(p)
        return int(st.st_dev), int(st.st_ino)

    def _stage_file(sub_ws: pathlib.Path, rel: str, content: bytes):
        st_dir = sub_ws / ".mnai-stage"
        before = set(os.listdir(st_dir)) if st_dir.is_dir() else set()
        r = run_cmd([str(mnai_bin), "stage", rel, content.decode("utf-8")], cwd=sub_ws)
        assert r.returncode == 0, (rel, r.returncode, r.stdout, r.stderr)
        after = set(os.listdir(st_dir)) - before
        revs = [x for x in after if x.endswith(".rev")]
        props = [x for x in after if not x.endswith(".rev") and not x.startswith(".")]
        assert len(revs) == 1 and len(props) == 1, (rel, after)
        rev_leaf = revs[0]
        sp_leaf = props[0]
        rev_sha = _sha256((st_dir / rev_leaf).read_bytes())
        return sp_leaf, rev_leaf, rev_sha

    def _make_v2_tx(state: str, tx_id: str, receipt: str, items):
        lines = [
            "mnai.apply.tx.v2",
            f"state={state}",
            f"tx_id={tx_id}",
            f"receipt={receipt}",
            f"count={len(items)}",
        ]
        for it in items:
            lines.append("\t".join([
                "item",
                it["rel"],
                it["sp_leaf"],
                it["rev_leaf"],
                it["tmp_leaf"],
                it["bak_leaf"],
                "1" if it["before_pres"] else "0",
                str(it["before_len"]),
                it["before_sha"],
                str(it["after_len"]),
                it["after_sha"],
                str(it["before_id1"]),
                str(it["before_id2"]),
                str(it["tmp_id1"]),
                str(it["tmp_id2"]),
                str(it["bak_id1"]),
                str(it["bak_id2"]),
                it["rev_sha"],
            ]))
        body = ("\n".join(lines) + "\n").encode("utf-8")
        return body + f"sha256={_sha256(body)}\n".encode("utf-8")

    # ── Pillar A: Secret-prefix & path-boundary precision + MCP schema budgets ──
    ws_a = ws / "pillar_a"
    ws_a.mkdir()
    stripe_keys = [
        "sk" + "_live_" + "1234567890abcdef",
        "sk" + "_test_" + "1234567890abcdef",
        "rk" + "_live_" + "1234567890abcdef",
        "rk" + "_test_" + "1234567890abcdef",
    ]
    (ws_a / "stripe.txt").write_text("\n".join(stripe_keys) + "\n", encoding="utf-8")
    rd_stripe = run_cmd([str(mnai_bin), "read", "stripe.txt"], cwd=ws_a)
    assert rd_stripe.returncode == 0, rd_stripe
    rd_stripe_out = rd_stripe.stdout.decode("utf-8")
    assert "[REDACTED]" in rd_stripe_out, rd_stripe_out
    for sk in stripe_keys:
        assert sk not in rd_stripe_out, (sk, rd_stripe_out)
    (ws_a / "clean_target.txt").write_text("clean\n", encoding="utf-8")
    st_stripe = run_cmd([str(mnai_bin), "stage", "clean_target.txt"], cwd=ws_a, stdin_data=(stripe_keys[0] + "\n").encode("utf-8"))
    assert st_stripe.returncode != 0, st_stripe

    aws_word = "AK" + "IA"
    aws_real = aws_word + "1234567890123456"
    sk_dash = "sk" + "-"
    sk_loc = sk_dash + "SK"
    sk_real = sk_dash + "1234567890abcdef"
    (ws_a / "boundary.txt").write_text(
        f"standalone {aws_word} ok\nlocale {sk_loc} and {sk_dash} ok\naws={aws_real}\ntok={sk_real}\n",
        encoding="utf-8",
    )
    rd_bnd = run_cmd([str(mnai_bin), "read", "boundary.txt"], cwd=ws_a)
    assert rd_bnd.returncode == 0, rd_bnd
    bnd_out = rd_bnd.stdout.decode("utf-8")
    assert f"standalone {aws_word} ok" in bnd_out, bnd_out
    assert f"locale {sk_loc} and {sk_dash} ok" in bnd_out, bnd_out
    assert "1234567890123456" not in bnd_out and "1234567890abcdef" not in bnd_out, bnd_out

    (ws_a / "locales").mkdir()
    (ws_a / "locales" / (sk_loc + ".json")).write_text('{"locale":"sk"}\n', encoding="utf-8")
    (ws_a / "locales" / (sk_dash + "live1234.json")).write_text('{"secret":1}\n', encoding="utf-8")
    (ws_a / "sl_ok").mkdir()
    (ws_a / "sl_deny").mkdir()
    (ws_a / "sl_ok" / "slovakia.txt").write_text("bratislava\n", encoding="utf-8")
    (ws_a / "sl_deny" / ("slov" + aws_word + ".txt")).write_text("denied\n", encoding="utf-8")
    assert run_cmd([str(mnai_bin), "read", "locales/" + sk_loc + ".json"], cwd=ws_a).returncode == 0
    assert run_cmd([str(mnai_bin), "read", "locales/" + sk_dash + "live1234.json"], cwd=ws_a).returncode != 0
    rd_sl_ok = run_cmd([str(mnai_bin), "read", "sl_ok/slovakia.txt"], cwd=ws_a)
    assert rd_sl_ok.returncode == 0 and "bratislava" in rd_sl_ok.stdout.decode("utf-8"), rd_sl_ok
    assert run_cmd([str(mnai_bin), "read", "sl_deny/slov" + aws_word + ".txt"], cwd=ws_a).returncode != 0

    dotenv_name = "." + "en" + "v"
    (ws_a / ".environments").mkdir()
    (ws_a / ".environments" / "dev.yaml").write_text("env: dev\n", encoding="utf-8")
    (ws_a / ".environments" / dotenv_name).write_text("SECRET=1\n", encoding="utf-8")
    rd_env = run_cmd([str(mnai_bin), "read", ".environments/dev.yaml"], cwd=ws_a)
    assert rd_env.returncode == 0 and "env: dev" in rd_env.stdout.decode("utf-8"), rd_env
    ls_env = run_cmd([str(mnai_bin), "list"], cwd=ws_a)
    ls_out = ls_env.stdout.decode("utf-8")
    assert ls_env.returncode == 0 and ".environments/dev.yaml" in ls_out, ls_out
    assert f".environments/{dotenv_name}" not in ls_out, ls_out
    cs_env = run_cmd([str(mnai_bin), "code-slice", ".environments/dev.yaml", "1", "1"], cwd=ws_a)
    assert cs_env.returncode == 0 and "env: dev" in cs_env.stdout.decode("utf-8"), cs_env
    hk_env = run_cmd(
        [str(mnai_bin), "hook", "--claude"],
        cwd=ws_a,
        stdin_data=json.dumps({
            "cwd": str(ws_a),
            "tool_name": "Read",
            "tool_input": {"file_path": str(ws_a / ".environments" / "dev.yaml")},
        }).encode("utf-8"),
    )
    assert hk_env.returncode == 0 and json.loads(hk_env.stdout.decode("utf-8")) == {}, hk_env
    assert run_cmd([str(mnai_bin), "read", f".environments/{dotenv_name}"], cwd=ws_a).returncode != 0

    ls_env_dir = run_cmd([str(mnai_bin), "list", ".environments"], cwd=ws_a)
    ls_env_dir_out = ls_env_dir.stdout.decode("utf-8")
    ls_env_entries = [e["path"] for e in json.loads(ls_env_dir_out)["entries"]]
    assert ls_env_dir.returncode == 0 and ls_env_entries == [".environments/dev.yaml"], ls_env_dir
    sr_env_dir = run_cmd([str(mnai_bin), "search", "env", ".environments"], cwd=ws_a)
    assert sr_env_dir.returncode == 0 and "dev.yaml" in sr_env_dir.stdout.decode("utf-8"), sr_env_dir
    b_payload = json.dumps({
        "ops": [
            {"id": "r1", "op": "read", "path": "locales/" + sk_loc + ".json"},
            {"id": "s1", "op": "search", "pattern": aws_word},
        ]
    })
    b_env = run_cmd([str(mnai_bin), "batch", "--json", b_payload], cwd=ws_a)
    if b_env.returncode == 2:
        b_env = run_cmd([str(mnai_bin), "batch", "--json"], cwd=ws_a, stdin_data=b_payload.encode("utf-8"))
    assert b_env.returncode == 0, (b_env.returncode, b_env.stdout, b_env.stderr)
    b_obj = json.loads(b_env.stdout.decode("utf-8"))
    b_res = b_obj.get("results", [])
    assert len(b_res) == 2 and all(r.get("status") == "ALLOW" for r in b_res), b_obj

    if os.name != "nt":
        assert run_cmd([str(mnai_bin), "read", ".environments\\prod"], cwd=ws_a).returncode != 0
        hk_bs = run_cmd(
            [str(mnai_bin), "hook", "--claude"],
            cwd=ws_a,
            stdin_data=json.dumps({
                "cwd": str(ws_a),
                "tool_name": "Read",
                "tool_input": {"file_path": f"{ws_a}/.environments\\prod"},
            }).encode("utf-8"),
        )
        assert hk_bs.returncode == 0 and "deny" in hk_bs.stdout.decode("utf-8").lower(), hk_bs

    ws_ef = ws / "pillar_a_envfile"
    ws_ef.mkdir()
    (ws_ef / ".environments").write_text("not_a_dir\n", encoding="utf-8")
    assert run_cmd([str(mnai_bin), "read", ".environments"], cwd=ws_ef).returncode != 0

    if os.name != "nt":
        ws_es = ws / "pillar_a_envsym"
        ws_es.mkdir()
        (ws_es / "real_env").mkdir()
        (ws_es / "real_env" / "dev.yaml").write_text("env: sym\n", encoding="utf-8")
        os.symlink(str(ws_es / "real_env"), str(ws_es / ".environments"))
        assert run_cmd([str(mnai_bin), "read", ".environments/dev.yaml"], cwd=ws_es).returncode != 0

    init_list_reqs = [
        {"jsonrpc": "2.0", "id": 1, "method": "initialize", "params": {"protocolVersion": "2025-11-25"}},
        {"jsonrpc": "2.0", "id": 2, "method": "tools/list", "params": {}},
    ]
    _, def_by, _ = send_mcp(mnai_bin, ws_a, init_list_reqs, extra_args=["--full-mcp"])
    def_tools = def_by[2]["result"]["tools"]
    assert len(def_tools) == 12, len(def_tools)
    diag_tool = [t for t in def_tools if t["name"] == "workspace_diagnostics"][0]
    assert "groups(" in diag_tool["description"], diag_tool["description"]
    def_schema_bytes = len(json.dumps(def_by[2], separators=(",", ":")).encode("utf-8"))
    def_instr_bytes = len(def_by[1]["result"].get("instructions", "").encode("utf-8"))
    assert def_schema_bytes <= 8200, def_schema_bytes
    assert def_schema_bytes + def_instr_bytes <= 8500, def_schema_bytes + def_instr_bytes

    _, cmp_by, _ = send_mcp(mnai_bin, ws_a, init_list_reqs, extra_args=["--compact-mcp"])
    cmp_tools = cmp_by[2]["result"]["tools"]
    assert len(cmp_tools) == 2, len(cmp_tools)
    cmp_bytes = (
        len(json.dumps(cmp_by[2], separators=(",", ":")).encode("utf-8"))
        + len(cmp_by[1]["result"].get("instructions", "").encode("utf-8"))
    )
    assert cmp_bytes <= 3000, cmp_bytes

    _, cmpro_by, _ = send_mcp(mnai_bin, ws_a, init_list_reqs, extra_args=["--compact-mcp", "--read-only"])
    cmpro_tools = cmpro_by[2]["result"]["tools"]
    assert len(cmpro_tools) == 1, len(cmpro_tools)
    cmpro_bytes = (
        len(json.dumps(cmpro_by[2], separators=(",", ":")).encode("utf-8"))
        + len(cmpro_by[1]["result"].get("instructions", "").encode("utf-8"))
    )
    assert cmpro_bytes <= 2200, cmpro_bytes

    # Zero MCP exposure of apply, discard, stage-status, hook, or --recover
    for tool_set in (def_tools, cmp_tools, cmpro_tools):
        for t in tool_set:
            tname = t["name"].lower()
            for forbidden_name in ("apply", "discard", "stage-status", "stage_status", "hook", "recover"):
                assert forbidden_name not in tname, tname
        raw_schema = json.dumps(tool_set, separators=(",", ":"))
        assert "--recover" not in raw_schema and "stage-status" not in raw_schema and "discard" not in raw_schema

    # ── Pillar B: Exact 384/128-bit SUM/AVG + CSV & aggregate alias disambiguation ──
    ws_b = ws / "pillar_b"
    ws_b.mkdir()
    int64_max = (1 << 63) - 1
    p127 = 1 << 127
    p191m1 = (1 << 191) - 1

    def _write_jsonl(name: str, vals):
        (ws_b / name).write_text("\n".join(f'{{"v":{v}}}' for v in vals) + "\n", encoding="utf-8")

    _write_jsonl("sum_zero.jsonl", [int64_max, int64_max, -int64_max, -int64_max])
    _write_jsonl("sum_127.jsonl", [p127, -(p127 - 1)])
    _write_jsonl("sum_191a.jsonl", [p191m1, 1, -p191m1])
    _write_jsonl("sum_191b.jsonl", [p191m1, -p191m1, 1])
    _write_jsonl("avg_single.jsonl", [int64_max, int64_max, int64_max, 2052])
    _write_jsonl("avg_sr1.jsonl", [9007199254740993, 0, 0])
    _write_jsonl("avg_sr2.jsonl", [9007199254740993, 9007199254740993, 9007199254740993])
    _write_jsonl("sum_empty.jsonl", [10])
    _write_jsonl("sum_float.jsonl", [1.25, 2.5])
    _write_jsonl("sum_float_int.jsonl", [0.5, 0.5])

    (ws_b / "dup.csv").write_text("x,x,x__2\n1,2,3\n", encoding="utf-8")
    (ws_b / "empty_hdr.csv").write_text(",\n1,2\n", encoding="utf-8")
    (ws_b / "nohdr.csv").write_text("1,2\n", encoding="utf-8")
    (ws_b / "nohdr3.csv").write_text("a,b,c\n1,2,3\n", encoding="utf-8")
    (ws_b / "agg.csv").write_text("k,v,sum,count\na,10,1,2\na,20,3,4\nb,5,5,6\n", encoding="utf-8")
    (ws_b / "ambig.jsonl").write_text('{"k":"a","v":1,"count":9}\n', encoding="utf-8")

    q_reqs = [
        {"jsonrpc": "2.0", "id": 1, "method": "initialize", "params": {"protocolVersion": "2025-11-25"}},
        {"jsonrpc": "2.0", "id": 2, "method": "tools/call", "params": {"name": "workspace_query", "arguments": {"path": "sum_zero.jsonl", "aggregates": ["sum(v) as s"], "limit": 0}}},
        {"jsonrpc": "2.0", "id": 3, "method": "tools/call", "params": {"name": "workspace_query", "arguments": {"path": "sum_127.jsonl", "aggregates": ["sum(v) as s"], "limit": 0}}},
        {"jsonrpc": "2.0", "id": 4, "method": "tools/call", "params": {"name": "workspace_query", "arguments": {"path": "sum_191a.jsonl", "aggregates": ["sum(v) as s"], "limit": 0}}},
        {"jsonrpc": "2.0", "id": 5, "method": "tools/call", "params": {"name": "workspace_query", "arguments": {"path": "sum_191b.jsonl", "aggregates": ["sum(v) as s"], "limit": 0}}},
        {"jsonrpc": "2.0", "id": 6, "method": "tools/call", "params": {"name": "workspace_query", "arguments": {"path": "avg_single.jsonl", "aggregates": ["avg(v) as a"], "limit": 0}}},
        {"jsonrpc": "2.0", "id": 7, "method": "tools/call", "params": {"name": "workspace_query", "arguments": {"path": "sum_empty.jsonl", "filters": [{"field": "v", "op": "gt", "value": 100}], "aggregates": ["sum(v) as s"], "limit": 0}}},
        {"jsonrpc": "2.0", "id": 8, "method": "tools/call", "params": {"name": "workspace_query", "arguments": {"path": "sum_float.jsonl", "aggregates": ["sum(v) as s"], "limit": 0}}},
        {"jsonrpc": "2.0", "id": 9, "method": "tools/call", "params": {"name": "workspace_query", "arguments": {"path": "dup.csv", "schema_only": True}}},
        {"jsonrpc": "2.0", "id": 10, "method": "tools/call", "params": {"name": "workspace_query", "arguments": {"path": "empty_hdr.csv", "schema_only": True}}},
        {"jsonrpc": "2.0", "id": 11, "method": "tools/call", "params": {"name": "workspace_query", "arguments": {"path": "agg.csv", "aggregates": ["sum(v) as t", "avg(v) as t"], "limit": 0}}},
        {"jsonrpc": "2.0", "id": 12, "method": "tools/call", "params": {"name": "workspace_query", "arguments": {"path": "agg.csv", "group_by": ["k"], "aggregates": ["sum(v) as count"], "limit": 0}}},
        {"jsonrpc": "2.0", "id": 13, "method": "tools/call", "params": {"name": "workspace_query", "arguments": {"path": "agg.csv", "group_by": ["k"], "aggregates": ["sum(v) as key"], "limit": 0}}},
        {"jsonrpc": "2.0", "id": 14, "method": "tools/call", "params": {"name": "workspace_query", "arguments": {"path": "agg.csv", "aggregates": ["sum(v) as count(*)"], "limit": 0}}},
        {"jsonrpc": "2.0", "id": 15, "method": "tools/call", "params": {"name": "workspace_query", "arguments": {"path": "agg.csv", "group_by": ["k"], "aggregates": ["sum(sum) as s_sum", "sum(count) as s_cnt"]}}},
        {"jsonrpc": "2.0", "id": 16, "method": "tools/call", "params": {"name": "workspace_query", "arguments": {"path": "agg.csv", "group_by": ["k"], "order_by": "count desc"}}},
        {"jsonrpc": "2.0", "id": 17, "method": "tools/call", "params": {"name": "workspace_query", "arguments": {"path": "agg.csv", "group_by": ["k"], "order_by": "count desc", "count_only": True}}},
        {"jsonrpc": "2.0", "id": 18, "method": "tools/call", "params": {"name": "workspace_query", "arguments": {"path": "agg.csv", "group_by": ["k"], "order_by": "count desc", "schema_only": True}}},
        {"jsonrpc": "2.0", "id": 19, "method": "tools/call", "params": {"name": "workspace_query", "arguments": {"path": "agg.csv", "group_by": ["k"], "order_by": "count desc", "limit": 0}}},
        {"jsonrpc": "2.0", "id": 20, "method": "tools/call", "params": {"name": "workspace_query", "arguments": {"path": "ambig.jsonl", "filters": [{"field": "v", "op": "eq", "value": 999}], "group_by": ["k"], "order_by": "count desc"}}},
        {"jsonrpc": "2.0", "id": 21, "method": "tools/call", "params": {"name": "workspace_query", "arguments": {"path": "agg.csv", "group_by": ["k"], "aggregates": ["avg(v) as total"], "order_by": "avg(v) asc"}}},
        {"jsonrpc": "2.0", "id": 22, "method": "tools/call", "params": {"name": "workspace_query", "arguments": {"path": "agg.csv", "group_by": ["k"], "aggregates": ["count(*)"], "order_by": "count(*) desc"}}},
        {"jsonrpc": "2.0", "id": 23, "method": "tools/call", "params": {"name": "workspace_query", "arguments": {"path": "avg_sr1.jsonl", "aggregates": ["avg(v) as a"], "limit": 0}}},
        {"jsonrpc": "2.0", "id": 24, "method": "tools/call", "params": {"name": "workspace_query", "arguments": {"path": "avg_sr2.jsonl", "aggregates": ["avg(v) as a"], "limit": 0}}},
        {"jsonrpc": "2.0", "id": 25, "method": "tools/call", "params": {"name": "workspace_query", "arguments": {"path": "sum_float_int.jsonl", "aggregates": ["sum(v) as s"], "limit": 0}}},
    ]
    _, q_by, _ = send_mcp_full(mnai_bin, ws_b, q_reqs)
    def _q_aggs(resp):
        p = parse_mcp_payload(resp)
        return p.get("aggregates", p.get("aggs", {}))
    for qid, expected in ((2, 0), (3, 1), (4, 1), (5, 1)):
        sv = _q_aggs(q_by[qid])["s"]
        assert type(sv) is int and sv == expected, (qid, type(sv), sv)
    assert _q_aggs(q_by[6])["a"] == (3 * int64_max + 2052) / 4
    assert _q_aggs(q_by[23])["a"] == 3002399751580331.0, _q_aggs(q_by[23])
    assert _q_aggs(q_by[24])["a"] == 9007199254740992.0, _q_aggs(q_by[24])
    assert _q_aggs(q_by[7])["s"] is None
    f_sum = _q_aggs(q_by[8])["s"]
    assert isinstance(f_sum, float) and f_sum == 3.75, f_sum
    fi_raw = q_by[25]["result"]["content"][0]["text"]
    fi_val = _q_aggs(q_by[25])["s"]
    assert type(fi_val) is float and fi_val == 1.0 and "1.0" in fi_raw, (fi_raw, type(fi_val), fi_val)
    assert parse_mcp_payload(q_by[9])["columns"] == ["x", "x__3", "x__2"]
    assert parse_mcp_payload(q_by[10])["columns"] == ["col0", "col1"]
    for abst_id in (11, 12, 13, 14, 16, 17, 18, 19, 20, 21):
        p = parse_mcp_payload(q_by[abst_id])
        assert p.get("status") == "abstain", (abst_id, p)
    grp_ok = parse_mcp_payload(q_by[15])
    assert grp_ok["status"] == "ok", grp_ok
    g_a = [g for g in grp_ok["groups_sorted"]["k"] if g["key"] == "a"][0]
    g_a_aggs = g_a.get("aggregates", g_a.get("aggs", g_a))
    assert g_a_aggs["s_sum"] == 4 and g_a_aggs["s_cnt"] == 6, g_a
    ord_ok = parse_mcp_payload(q_by[22])
    assert ord_ok["status"] == "ok" and ord_ok["groups_sorted"]["k"][0]["key"] == "a", ord_ok

    q_cli_hdr = run_cmd([str(mnai_bin), "query", "nohdr.csv", "--headers", "x,", "--schema-only"], cwd=ws_b)
    assert q_cli_hdr.returncode == 0 and json.loads(q_cli_hdr.stdout.decode("utf-8"))["columns"] == ["x", "col1"]
    q_cli_red = run_cmd([str(mnai_bin), "query", "nohdr.csv", "--headers", f"{aws_real},{aws_word}9876543210987654", "--schema-only"], cwd=ws_b)
    assert q_cli_red.returncode == 0 and json.loads(q_cli_red.stdout.decode("utf-8"))["columns"] == ["[REDACTED]", "[REDACTED]__2"]
    q_cli_red3 = run_cmd([str(mnai_bin), "query", "nohdr3.csv", "--headers", "ghp,ghp,[REDACTED]"], cwd=ws_b)
    assert q_cli_red3.returncode == 0, q_cli_red3
    red3_obj = json.loads(q_cli_red3.stdout.decode("utf-8"))
    red3_cols = red3_obj.get("columns") or list(red3_obj["rows"][0].keys())
    assert len(red3_cols) == 3 and len(set(red3_cols)) == 3 and len(red3_obj["rows"][0]) == 3, red3_obj
    pem_text, pem_marker = make_synthetic_pem()
    q_cli_pem = run_cmd([str(mnai_bin), "query", "nohdr.csv", "--headers", pem_text.replace("\n", ",") + "tail", "--schema-only"], cwd=ws_b)
    assert q_cli_pem.returncode == 0 and pem_marker not in q_cli_pem.stdout.decode("utf-8"), q_cli_pem.stdout

    # ── Pillar C: Crash-recoverable multi-file apply --recover ──
    ws_c = ws / "pillar_c"
    ws_c.mkdir()

    def _setup_mid_crash(sub_name: str, state: str = "PREPARED"):
        sub = ws_c / sub_name
        sub.mkdir()
        a_before, a_after = b"a_before\n", b"a_after\n"
        b_before, b_after = b"b_before\n", b"b_after\n"
        (sub / "a.txt").write_bytes(a_before)
        (sub / "b.txt").write_bytes(b_before)
        a_bid1, a_bid2 = _file_id(sub / "a.txt")
        b_bid1, b_bid2 = _file_id(sub / "b.txt")
        a_sp, a_rev, a_rsha = _stage_file(sub, "a.txt", a_after)
        b_sp, b_rev, b_rsha = _stage_file(sub, "b.txt", b_after)
        is_win = (os.name == "nt")
        a_bak_leaf = ("b_" + ("a" * 32) + ".bak") if is_win else "-"
        b_bak_leaf = ("b_" + ("b" * 32) + ".bak") if is_win else "-"
        a_bk1 = a_bk2 = b_bk1 = b_bk2 = 0
        a_tmp_leaf = ".mnai-apply-00000001-a.tmp"
        b_tmp_leaf = ".mnai-apply-00000001-b.tmp"
        (sub / a_tmp_leaf).write_bytes(a_after)
        a_tid1, a_tid2 = _file_id(sub / a_tmp_leaf)
        (sub / b_tmp_leaf).write_bytes(b_after)
        b_tid1, b_tid2 = _file_id(sub / b_tmp_leaf)
        if is_win:
            bak_dir = sub / ".mnai-stage" / ".bak"
            bak_dir.mkdir(parents=True, exist_ok=True)
            (bak_dir / a_bak_leaf).write_bytes(b"")
            (bak_dir / b_bak_leaf).write_bytes(b"")
            a_bk1, a_bk2 = _file_id(bak_dir / a_bak_leaf)
            b_bk1, b_bk2 = _file_id(bak_dir / b_bak_leaf)
            os.replace(sub / "a.txt", bak_dir / a_bak_leaf)
            os.replace(sub / a_tmp_leaf, sub / "a.txt")
        else:
            sw = sub / ".swap_a"
            os.rename(sub / "a.txt", sw)
            os.rename(sub / a_tmp_leaf, sub / "a.txt")
            os.rename(sw, sub / a_tmp_leaf)

        items = [
            {
                "rel": "a.txt", "sp_leaf": a_sp, "rev_leaf": a_rev,
                "tmp_leaf": a_tmp_leaf, "bak_leaf": a_bak_leaf,
                "before_pres": True, "before_len": len(a_before), "before_sha": _sha256(a_before),
                "after_len": len(a_after), "after_sha": _sha256(a_after),
                "before_id1": a_bid1, "before_id2": a_bid2,
                "tmp_id1": a_tid1, "tmp_id2": a_tid2,
                "bak_id1": a_bk1, "bak_id2": a_bk2, "rev_sha": a_rsha,
            },
            {
                "rel": "b.txt", "sp_leaf": b_sp, "rev_leaf": b_rev,
                "tmp_leaf": b_tmp_leaf, "bak_leaf": b_bak_leaf,
                "before_pres": True, "before_len": len(b_before), "before_sha": _sha256(b_before),
                "after_len": len(b_after), "after_sha": _sha256(b_after),
                "before_id1": b_bid1, "before_id2": b_bid2,
                "tmp_id1": b_tid1, "tmp_id2": b_tid2,
                "bak_id1": b_bk1, "bak_id2": b_bk2, "rev_sha": b_rsha,
            },
        ]
        tx_bytes = _make_v2_tx(state, "1" * 64, "2" * 64, items)
        (sub / ".mnai-stage" / ".mnai-tx").write_bytes(tx_bytes)
        return sub, items, tx_bytes

    # 1) Mid-apply crash -> stage-status --json -> INSPECT -> --rollback
    c1, c1_items, _ = _setup_mid_crash("c1_rb")
    ss1 = run_cmd([str(mnai_bin), "stage-status", "--json"], cwd=c1)
    assert ss1.returncode == 0, ss1
    ar1 = json.loads(ss1.stdout.decode("utf-8"))["apply_recovery"]
    assert ar1["valid"] is True and ar1["can_rollback"] is True and ar1["can_resume"] is True, ar1
    t_cls = {t["path"]: t["classification"] for t in ar1["targets"]}
    assert t_cls == {"a.txt": "after", "b.txt": "before"}, t_cls

    insp1 = run_cmd([str(mnai_bin), "apply", "--recover"], cwd=c1)
    assert insp1.returncode == 0, insp1
    insp1_obj = json.loads(insp1.stdout.decode("utf-8"))
    assert insp1_obj["status"] == "INSPECT" and insp1_obj["state"] == "PREPARED", insp1_obj
    assert (c1 / "a.txt").read_bytes() == b"a_after\n" and (c1 / ".mnai-stage" / ".mnai-tx").is_file()

    rb1 = run_cmd([str(mnai_bin), "apply", "--recover", "--rollback"], cwd=c1)
    assert rb1.returncode == 0, (rb1.stdout, rb1.stderr)
    assert (c1 / "a.txt").read_bytes() == b"a_before\n"
    assert (c1 / "b.txt").read_bytes() == b"b_before\n"
    assert not (c1 / ".mnai-apply-00000001-b.tmp").exists()
    assert not (c1 / ".mnai-stage" / ".mnai-tx").exists()
    assert (c1 / ".mnai-stage" / c1_items[0]["sp_leaf"]).is_file()
    assert (c1 / ".mnai-stage" / c1_items[1]["sp_leaf"]).is_file()

    # 2) Mid-apply crash -> --resume
    c2, c2_items, _ = _setup_mid_crash("c2_res")
    res2 = run_cmd([str(mnai_bin), "apply", "--recover", "--resume"], cwd=c2)
    assert res2.returncode == 0, (res2.stdout, res2.stderr)
    assert (c2 / "a.txt").read_bytes() == b"a_after\n"
    assert (c2 / "b.txt").read_bytes() == b"b_after\n"
    assert not (c2 / ".mnai-apply-00000001-b.tmp").exists()
    assert not (c2 / ".mnai-stage" / ".mnai-tx").exists()
    assert not (c2 / ".mnai-stage" / c2_items[0]["sp_leaf"]).exists()
    assert not (c2 / ".mnai-stage" / c2_items[1]["sp_leaf"]).exists()

    # 3) Fail-closed security matrix
    # 3a) Independent file with same bytes on !before_pres -> conflict, NOT deleted by rollback
    c3 = ws_c / "c3_indep"
    c3.mkdir()
    n_after = b"new_content\n"
    n_sp, n_rev, n_rsha = _stage_file(c3, "new.txt", n_after)
    n_tmp = ".mnai-apply-00000003-n.tmp"
    (c3 / n_tmp).write_bytes(n_after)
    nt1, nt2 = _file_id(c3 / n_tmp)
    (c3 / "new.txt").write_bytes(n_after)
    (c3 / n_tmp).unlink()
    tx3 = _make_v2_tx("PREPARED", "3" * 64, "4" * 64, [{
        "rel": "new.txt", "sp_leaf": n_sp, "rev_leaf": n_rev,
        "tmp_leaf": n_tmp, "bak_leaf": "-",
        "before_pres": False, "before_len": 0, "before_sha": "absent",
        "after_len": len(n_after), "after_sha": _sha256(n_after),
        "before_id1": 0, "before_id2": 0, "tmp_id1": nt1, "tmp_id2": nt2,
        "bak_id1": 0, "bak_id2": 0, "rev_sha": n_rsha,
    }])
    (c3 / ".mnai-stage" / ".mnai-tx").write_bytes(tx3)
    ar3 = json.loads(run_cmd([str(mnai_bin), "stage-status", "--json"], cwd=c3).stdout.decode("utf-8"))["apply_recovery"]
    assert ar3["targets"][0]["classification"] == "conflict", ar3
    assert run_cmd([str(mnai_bin), "apply", "--recover", "--rollback"], cwd=c3).returncode != 0
    assert (c3 / "new.txt").is_file() and (c3 / "new.txt").read_bytes() == n_after

    # 3b) Displaced user edit in tmp_leaf -> conflict, NOT deleted by resume
    c4, _, _ = _setup_mid_crash("c4_tmp_edit")
    (c4 / ".mnai-apply-00000001-b.tmp").write_bytes(b"user_edit_in_tmp\n")
    ar4 = json.loads(run_cmd([str(mnai_bin), "stage-status", "--json"], cwd=c4).stdout.decode("utf-8"))["apply_recovery"]
    assert {t["path"]: t["classification"] for t in ar4["targets"]}["b.txt"] == "conflict", ar4
    assert run_cmd([str(mnai_bin), "apply", "--recover", "--resume"], cwd=c4).returncode != 0
    assert (c4 / ".mnai-apply-00000001-b.tmp").read_bytes() == b"user_edit_in_tmp\n"

    # 3c) Legacy v1 journal -> fails closed
    c5, _, _ = _setup_mid_crash("c5_legacy_v1")
    (c5 / ".mnai-stage" / ".mnai-tx").write_text("mnai.apply.tx.v1\nstate=PREPARED\n", encoding="utf-8")
    ar5 = json.loads(run_cmd([str(mnai_bin), "stage-status", "--json"], cwd=c5).stdout.decode("utf-8"))["apply_recovery"]
    assert ar5["valid"] is False, ar5
    assert run_cmd([str(mnai_bin), "apply", "--recover", "--rollback"], cwd=c5).returncode != 0
    assert run_cmd([str(mnai_bin), "apply", "--recover", "--resume"], cwd=c5).returncode != 0
    assert (c5 / "a.txt").read_bytes() == b"a_after\n"

    # 3d) Tampered checksum -> fails closed
    c6, _, tx6 = _setup_mid_crash("c6_tampered")
    bad_last = b"0" if tx6[-2:-1] != b"0" else b"1"
    (c6 / ".mnai-stage" / ".mnai-tx").write_bytes(tx6[:-2] + bad_last + b"\n")
    assert run_cmd([str(mnai_bin), "apply", "--recover", "--rollback"], cwd=c6).returncode != 0
    assert (c6 / "a.txt").read_bytes() == b"a_after\n"

    # 3e) Concurrent .mnai-stage-tx -> fails closed
    c7, _, _ = _setup_mid_crash("c7_concurrent")
    (c7 / ".mnai-stage" / ".mnai-stage-tx").write_text("busy\n", encoding="utf-8")
    assert run_cmd([str(mnai_bin), "apply", "--recover", "--rollback"], cwd=c7).returncode != 0
    assert (c7 / "a.txt").read_bytes() == b"a_after\n"

    # 3f) Third-state live edit -> fails closed
    c8, _, _ = _setup_mid_crash("c8_third")
    (c8 / "a.txt").write_bytes(b"third_state_edit\n")
    assert run_cmd([str(mnai_bin), "apply", "--recover", "--rollback"], cwd=c8).returncode != 0
    assert run_cmd([str(mnai_bin), "apply", "--recover", "--resume"], cwd=c8).returncode != 0
    assert (c8 / "a.txt").read_bytes() == b"third_state_edit\n"

    # 4) Post-seal COMMITTED journal + user post-seal edit -> rollback fails closed, resume cleans up & preserves edit
    c9, c9_items, _ = _setup_mid_crash("c9_committed", state="COMMITTED")
    if os.name == "nt":
        os.replace(c9 / "b.txt", c9 / ".mnai-stage" / ".bak" / c9_items[1]["bak_leaf"])
    os.replace(c9 / ".mnai-apply-00000001-b.tmp", c9 / "b.txt")
    (c9 / "a.txt").write_bytes(b"user_post_seal_edit\n")
    assert run_cmd([str(mnai_bin), "apply", "--recover", "--rollback"], cwd=c9).returncode != 0
    assert (c9 / "a.txt").read_bytes() == b"user_post_seal_edit\n"
    res9 = run_cmd([str(mnai_bin), "apply", "--recover", "--resume"], cwd=c9)
    assert res9.returncode == 0, (res9.stdout, res9.stderr)
    assert (c9 / "a.txt").read_bytes() == b"user_post_seal_edit\n"
    assert not (c9 / ".mnai-stage" / ".mnai-tx").exists()
    assert not (c9 / ".mnai-stage" / c9_items[0]["sp_leaf"]).exists()

    # 5) apply --force denies secret live file without creating .mnai-tx; .environments/dev.yaml v2 recovers cleanly
    c10 = ws_c / "c10_secret_force"
    c10.mkdir()
    (c10 / "s.txt").write_bytes(b"clean1\n")
    _stage_file(c10, "s.txt", b"clean2\n")
    (c10 / "s.txt").write_text(f"tok={stripe_keys[0]}\n", encoding="utf-8")
    assert run_cmd([str(mnai_bin), "apply", "--force", "s.txt"], cwd=c10).returncode != 0
    assert not (c10 / ".mnai-stage" / ".mnai-tx").exists()

    c11 = ws_c / "c11_envdir_recover"
    c11.mkdir()
    (c11 / ".environments").mkdir()
    e_before, e_after = b"env: v1\n", b"env: v2\n"
    (c11 / ".environments" / "dev.yaml").write_bytes(e_before)
    eb1, eb2 = _file_id(c11 / ".environments" / "dev.yaml")
    e_sp, e_rev, e_rsha = _stage_file(c11, ".environments/dev.yaml", e_after)
    is_win = (os.name == "nt")
    e_bak = ("b_" + ("e" * 32) + ".bak") if is_win else "-"
    ebk1 = ebk2 = 0
    e_tmp = ".mnai-apply-00000011-e.tmp"
    (c11 / ".environments" / e_tmp).write_bytes(e_after)
    et1, et2 = _file_id(c11 / ".environments" / e_tmp)
    if is_win:
        bak_dir11 = c11 / ".mnai-stage" / ".bak"
        bak_dir11.mkdir(parents=True, exist_ok=True)
        (bak_dir11 / e_bak).write_bytes(b"")
        ebk1, ebk2 = _file_id(bak_dir11 / e_bak)
        os.replace(c11 / ".environments" / "dev.yaml", bak_dir11 / e_bak)
        os.replace(c11 / ".environments" / e_tmp, c11 / ".environments" / "dev.yaml")
    else:
        sw = c11 / ".environments" / ".swap_e"
        os.rename(c11 / ".environments" / "dev.yaml", sw)
        os.rename(c11 / ".environments" / e_tmp, c11 / ".environments" / "dev.yaml")
        os.rename(sw, c11 / ".environments" / e_tmp)
    tx11 = _make_v2_tx("PREPARED", "e" * 64, "f" * 64, [{
        "rel": ".environments/dev.yaml", "sp_leaf": e_sp, "rev_leaf": e_rev,
        "tmp_leaf": e_tmp, "bak_leaf": e_bak,
        "before_pres": True, "before_len": len(e_before), "before_sha": _sha256(e_before),
        "after_len": len(e_after), "after_sha": _sha256(e_after),
        "before_id1": eb1, "before_id2": eb2, "tmp_id1": et1, "tmp_id2": et2,
        "bak_id1": ebk1, "bak_id2": ebk2, "rev_sha": e_rsha,
    }])
    (c11 / ".mnai-stage" / ".mnai-tx").write_bytes(tx11)
    rb11 = run_cmd([str(mnai_bin), "apply", "--recover", "--rollback"], cwd=c11)
    assert rb11.returncode == 0 and (c11 / ".environments" / "dev.yaml").read_bytes() == e_before, rb11

    if os.name != "nt":
        c12, _, _ = _setup_mid_crash("c12_ro_resume")
        b12 = c12 / "b.txt"
        t12 = c12 / ".mnai-apply-00000001-b.tmp"
        os.chmod(b12, 0o444)
        os.chmod(t12, 0o444)
        try:
            res12 = run_cmd([str(mnai_bin), "apply", "--recover", "--resume"], cwd=c12)
            assert res12.returncode == 0, (res12.stdout, res12.stderr)
            assert (c12 / "a.txt").read_bytes() == b"a_after\n"
            assert b12.read_bytes() == b"b_after\n"
            assert not (c12 / ".mnai-stage" / ".mnai-tx").exists()
        finally:
            if b12.exists():
                os.chmod(b12, 0o644)
            if t12.exists():
                os.chmod(t12, 0o644)

    # 6) Invalid --recover CLI flag combos return rc == 2
    bad_combos = [
        ["apply", "--rollback"],
        ["apply", "--resume"],
        ["apply", "--recover", "--rollback", "--resume"],
        ["apply", "--recover", "--all"],
        ["apply", "--recover", "--dry-run"],
        ["apply", "--recover", "--force"],
        ["apply", "--recover", "a.txt"],
    ]
    for combo in bad_combos:
        r_bad = run_cmd([str(mnai_bin)] + combo, cwd=c1)
        assert r_bad.returncode == 2, (combo, r_bad.returncode, r_bad.stderr)

    return (
        f"stripe=4 schema_bytes={def_schema_bytes}/{cmp_bytes}/{cmpro_bytes} "
        f"i128_aggs=7 aliases=10 recover_matrix=11 bad_cli={len(bad_combos)}"
    )


def check_24_v070_diag_loc_query_stats(mnai_bin, ws):
    """v0.7.0: diagnostics v3 + unified validator, exact R-7 percentiles, HAVING, and MCP schema budgets."""
    import math

    # ------------------------------------------------------------------
    # 1. workspace_diagnostics v3 & Unified Validator
    # ------------------------------------------------------------------
    ws_d = ws / "diag_v3"
    ws_d.mkdir()
    (ws_d / "src").mkdir()
    (ws_d / "src" / "core.c").write_text("int core(void) { return 1; }\n", encoding="utf-8")
    (ws_d / "src" / "util.c").write_text("int util(void) { return 2; }\n", encoding="utf-8")
    (ws_d / "src" / "once.c").write_text("int once(void) { return 3; }\n", encoding="utf-8")
    (ws_d / ".env").write_text("API_" + "KEY=secret_env_val\n", encoding="utf-8")
    outside_target = ws / "outside_diag_target.c"
    outside_target.write_text("int outside_secret(void) { return 99; }\n", encoding="utf-8")
    has_symlink = False
    if os.name != "nt":
        try:
            os.symlink(str(outside_target), str(ws_d / "src" / "link.c"))
            has_symlink = True
        except OSError:
            has_symlink = False

    # Dynamic synthetic secret (split so static scanners do not false-positive)
    syn_secret = "ghp_" + "A1B2C3D4E5F6G7H8I9J0K1L2M3N4O5P6Q7R8"
    ansi_red = "\x1b[31m"
    ansi_yel = "\x1b[33m"
    ansi_rst = "\x1b[0m"

    # Build compiler log exercising:
    # - ANSI stripping + host path stripping + secret redaction -> normalized location src/core.c:12:5
    # - warning before error at exact same location src/core.c:12:5 -> error wins representative (severity, code, message)
    # - counts:
    #   codes: [-Wunused]=3, [-Werr-loc]=2 (Wait: let's make counts unambiguous):
    #     src/core.c:12:5 has 1 warning [-Wshadow], 1 error [-Werror=type], 1 note [-Wnote-loc] => loc count=3
    #     src/util.c:20:2 has 2 warnings [-Wunused] => loc count=2
    #     src/once.c:5:1  has 1 warning [-Wunused] => loc count=1
    #   Totals:
    #     by location: src/core.c:12:5 (3), src/util.c:20:2 (2), src/once.c:5:1 (1) -> 3 locs
    #     by file: src/core.c (3), src/util.c (2), src/once.c (1) -> 3 files
    #     by code: -Wunused (3), -Werror=type (1), -Wshadow (1), -Wnote-loc (1) -> 4 codes
    diag_log = (
        f"{ansi_yel}/Users/dev/work/src/core.c:12:5:{ansi_rst} warning: shadowed token {syn_secret} [-Wshadow]\n"
        f"{ansi_red}/Users/dev/work/src/core.c:12:5:{ansi_rst} error: incompatible pointer type [-Werror=type]\n"
        f"/Users/dev/work/src/core.c:12:5: note: declared here [-Wnote-loc]\n"
        f"src/util.c:20:2: warning: unused variable 'a' [-Wunused]\n"
        f"src/util.c:20:2: warning: unused variable 'b' [-Wunused]\n"
        f"src/once.c:5:1: warning: unused variable 'c' [-Wunused]\n"
    )
    (ws_d / "build.log").write_text(diag_log, encoding="utf-8")

    # 1a. CLI & MCP parity for group_by=code|file|location, summary_only, min_count=2/3
    cli_loc = run_cmd([str(mnai_bin), "diagnostics", "--group-by", "location", "build.log"], cwd=ws_d)
    assert cli_loc.returncode == 0, cli_loc.stderr
    cli_loc_txt = cli_loc.stdout.decode("utf-8")
    assert syn_secret not in cli_loc_txt and "/Users/dev/work/" not in cli_loc_txt, cli_loc_txt
    loc_obj = json.loads(cli_loc_txt)
    assert loc_obj["group_by"] == "location" and loc_obj["unique_groups"] == 3, loc_obj
    assert loc_obj["redacted"] is True, loc_obj
    top_loc = loc_obj["groups"][0]
    assert top_loc["location"] == "src/core.c:12:5", top_loc
    assert top_loc["path"] == "src/core.c" and top_loc["line"] == 12 and top_loc["column"] == 5, top_loc
    assert top_loc["severity"] == "error" and top_loc["code"] == "-Werror=type", top_loc
    assert "incompatible pointer type" in top_loc["message"], top_loc
    assert top_loc["count"] == 3 and top_loc["errors"] == 1 and top_loc["warnings"] == 1 and top_loc["notes"] == 1, top_loc

    # MCP checks for all group_by modes, summary_only, min_count=2 & 3, scoped by_code/by_file
    _, d_by, _ = send_mcp_full(mnai_bin, ws_d, [
        {"jsonrpc": "2.0", "id": 1, "method": "tools/call", "params": {"name": "workspace_diagnostics", "arguments": {
            "path": "build.log", "group_by": "location",
        }}},
        {"jsonrpc": "2.0", "id": 2, "method": "tools/call", "params": {"name": "workspace_diagnostics", "arguments": {
            "path": "build.log", "group_by": "location", "min_count": 2, "include_breakdowns": True,
        }}},
        {"jsonrpc": "2.0", "id": 3, "method": "tools/call", "params": {"name": "workspace_diagnostics", "arguments": {
            "path": "build.log", "group_by": "code", "min_count": 2, "include_breakdowns": True,
        }}},
        {"jsonrpc": "2.0", "id": 4, "method": "tools/call", "params": {"name": "workspace_diagnostics", "arguments": {
            "path": "build.log", "group_by": "file", "min_count": 3, "include_breakdowns": True,
        }}},
        {"jsonrpc": "2.0", "id": 5, "method": "tools/call", "params": {"name": "workspace_diagnostics", "arguments": {
            "path": "build.log", "group_by": "location", "summary_only": True, "min_count": 2,
        }}},
    ], extra_args=["--read-only"])

    mcp_loc = parse_mcp_payload(d_by[1])
    assert mcp_loc == loc_obj, (mcp_loc, loc_obj)

    # location + min_count=2: 2 surviving locs, 1 filtered out; by_code & by_file are NOT filtered in location mode
    loc_mc2 = parse_mcp_payload(d_by[2])
    assert loc_mc2["unique_groups"] == 2 and loc_mc2["filtered_out_groups"] == 1, loc_mc2
    assert len(loc_mc2["groups"]) == 2, loc_mc2
    assert len(loc_mc2["by_code"]) == 4 and len(loc_mc2["by_file"]) == 3, loc_mc2

    # code + min_count=2: only -Wunused (count=3) survives; by_code IS filtered, by_file is NOT filtered
    code_mc2 = parse_mcp_payload(d_by[3])
    assert code_mc2["group_by"] == "code" and code_mc2["unique_groups"] == 1 and code_mc2["filtered_out_groups"] == 3, code_mc2
    assert [g["code"] for g in code_mc2["groups"]] == ["-Wunused"], code_mc2["groups"]
    assert [c["code"] for c in code_mc2["by_code"]] == ["-Wunused"], code_mc2["by_code"]
    assert len(code_mc2["by_file"]) == 3, code_mc2["by_file"]

    # file + min_count=3: only src/core.c (count=3) survives; by_file IS filtered, by_code is NOT filtered
    file_mc3 = parse_mcp_payload(d_by[4])
    assert file_mc3["group_by"] == "file" and file_mc3["unique_groups"] == 1 and file_mc3["filtered_out_groups"] == 2, file_mc3
    assert [g["path"] for g in file_mc3["groups"]] == ["src/core.c"], file_mc3["groups"]
    assert [f["path"] for f in file_mc3["by_file"]] == ["src/core.c"], file_mc3["by_file"]
    assert len(file_mc3["by_code"]) == 4, file_mc3["by_code"]

    # summary_only=true: omits groups[], preserves counts, does NOT set groups_truncated=true
    so_obj = parse_mcp_payload(d_by[5])
    assert so_obj["summary_only"] is True and "groups" not in so_obj, so_obj
    assert so_obj.get("groups_truncated") is not True, so_obj
    assert so_obj["matched_diagnostics"] == 6 and so_obj["error_count"] == 1 and so_obj["warning_count"] == 4, so_obj
    assert so_obj["unique_groups"] == 2 and so_obj["filtered_out_groups"] == 1, so_obj

    # 1b. workspace_batch diag_files $ref piping with summary_only=true + min_count=2 across group_by modes
    pipe_lines = [
        "src/core.c:1:1: error: e1 [-Wpipe]",
        "src/core.c:1:1: error: e1 [-Wpipe]",
        "src/util.c:2:1: warning: w1 [-Wpipe]",
        "src/once.c:3:1: warning: w2 [-Wonly1]",
        ".env:1:1: error: denied env [-Wpipe]",
        ".env:1:1: error: denied env [-Wpipe]",
        "../outside_diag_target.c:1:1: error: escaped path [-Wpipe]",
        "../outside_diag_target.c:1:1: error: escaped path [-Wpipe]",
    ]
    if has_symlink:
        pipe_lines.extend([
            "src/link.c:1:1: error: symlinked path [-Wpipe]",
            "src/link.c:1:1: error: symlinked path [-Wpipe]",
        ])
    (ws_d / "pipe.log").write_text("\n".join(pipe_lines) + "\n", encoding="utf-8")

    # Expected surviving workspace files with min_count=2:
    # - default/file/location: src/core.c (count=2) only (util.c=1, once.c=1; .env/escaped/symlink excluded)
    # - code: -Wpipe has count >= 2, so files in -Wpipe (src/core.c and src/util.c) survive, src/once.c (-Wonly1, count=1) excluded
    batch_pipe_reqs = []
    pipe_modes = [
        (1, None, {"src/core.c"}),
        (2, "file", {"src/core.c"}),
        (3, "location", {"src/core.c"}),
        (4, "code", {"src/core.c", "src/util.c"}),
    ]
    for rid, gmode, _ in pipe_modes:
        d_args = {"path": "pipe.log", "summary_only": True, "min_count": 2}
        if gmode is not None:
            d_args["group_by"] = gmode
        batch_pipe_reqs.append({
            "jsonrpc": "2.0", "id": rid, "method": "tools/call",
            "params": {"name": "workspace_batch", "arguments": {"ops": [
                {"id": "d", "op": "diagnostics", "args": d_args},
                {"id": "r", "op": "read", "args": {"reads_from": "d.diag_files"}},
            ]}},
        })
    _, bp_by, _ = send_mcp_full(mnai_bin, ws_d, batch_pipe_reqs, extra_args=["--read-only"])
    for rid, gmode, expected_paths in pipe_modes:
        bp = parse_mcp_payload(bp_by[rid])
        assert bp["status"] == "ALLOW" and bp["ops_executed"] == 2 and bp["ops_total"] == 2, (gmode, bp)
        d_res = bp["results"][0]["result"]
        r_res = bp["results"][1]["result"]
        assert d_res["summary_only"] is True and "groups" not in d_res, (gmode, d_res)
        got_paths = {item["path"] for item in r_res["results"] if item.get("status") == "ALLOW"}
        assert got_paths == expected_paths, (gmode, got_paths, expected_paths, r_res)
        for forbidden in (".env", "src/link.c", "../outside_diag_target.c"):
            assert forbidden not in json.dumps(r_res), (gmode, forbidden, r_res)

    # 1c. Unified validation parity across CLI (ERR_ARGS exit 2), MCP (-32602), and workspace_batch (-32602)
    sample_jsonl = b'{"lvl":"err","msg":"boom"}\n{"lvl":"err","msg":"boom"}\n'
    sample_jsha = hashlib.sha256(sample_jsonl).hexdigest()
    (ws_d / "lossless.jsonl").write_bytes(sample_jsonl)

    # Lossless JSONL preserved when no v3 flags
    jl_cli = run_cmd([str(mnai_bin), "diagnostics", "lossless.jsonl"], cwd=ws_d)
    assert jl_cli.returncode == 0, jl_cli.stderr
    jl_obj = json.loads(jl_cli.stdout.decode("utf-8"))
    assert jl_obj["status"] == "ALLOW" and jl_obj["format"] == "diagnostic-lines-v1" and jl_obj["sha256"] == sample_jsha, jl_obj
    jl_exp = run_cmd(
        [str(mnai_bin), "diagnostics", "--stdin", "--expand", "--raw", "--sha256", sample_jsha],
        cwd=ws_d, stdin_data=jl_obj["after"].encode("utf-8"),
    )
    assert jl_exp.returncode == 0 and jl_exp.stdout == sample_jsonl

    # Clean abstain when v3 flags passed to JSONL (CLI, MCP, workspace_batch)
    for cli_v3_flag in (["--summary-only"], ["--group-by", "location"], ["--min-count", "2"]):
        ab_cli = run_cmd([str(mnai_bin), "diagnostics"] + cli_v3_flag + ["lossless.jsonl"], cwd=ws_d)
        assert ab_cli.returncode == 0, (cli_v3_flag, ab_cli.stderr)
        ab_obj = json.loads(ab_cli.stdout.decode("utf-8"))
        assert ab_obj["status"] == "abstain" and ab_obj["format"] == "jsonl", (cli_v3_flag, ab_obj)

    _, jl_by, _ = send_mcp_full(mnai_bin, ws_d, [
        {"jsonrpc": "2.0", "id": 1, "method": "tools/call", "params": {"name": "workspace_diagnostics", "arguments": {
            "path": "lossless.jsonl", "summary_only": True,
        }}},
        {"jsonrpc": "2.0", "id": 2, "method": "tools/call", "params": {"name": "workspace_batch", "arguments": {"ops": [
            {"id": "j", "op": "diagnostics", "args": {"path": "lossless.jsonl", "group_by": "location"}},
        ]}}},
    ], extra_args=["--read-only"])
    assert parse_mcp_payload(jl_by[1])["status"] == "abstain"
    assert parse_mcp_payload(jl_by[2])["results"][0]["result"]["status"] == "abstain"

    # Invalid CLI diagnostics combinations -> ERR_ARGS exit 2
    bad_diag_cli = [
        ["diagnostics", "--expand", "--sha256", sample_jsha, "--summary-only", "lossless.jsonl"],
        ["diagnostics", "--expand", "--sha256", sample_jsha, "--group-by", "code", "lossless.jsonl"],
        ["diagnostics", "--expand", "--sha256", sample_jsha, "--min-count", "2", "lossless.jsonl"],
        ["diagnostics", "--expand", "--sha256", sample_jsha, "--format", "jsonl", "lossless.jsonl"],
        ["diagnostics", "--expand", "--sha256", sample_jsha, "--limit", "5", "lossless.jsonl"],
        ["diagnostics", "--glob", "{a", "build.log"],
        ["diagnostics", "--expand", "--sha256", "00", "lossless.jsonl"],
        ["diagnostics", "--format", "", "build.log"],
        ["diagnostics", "--format", "bogus_fmt", "build.log"],
        ["diagnostics", "--severity", "typo", "build.log"],
        ["diagnostics", "--severity", "typo", "lossless.jsonl"],
        ["diagnostics", "--severity", "", "lossless.jsonl"],
    ]
    for argv in bad_diag_cli:
        rc = run_cmd([str(mnai_bin)] + argv, cwd=ws_d)
        assert rc.returncode == 2 and "ERR_ARGS" in rc.stderr.decode("utf-8"), (argv, rc.returncode, rc.stderr)

    # Matching invalid MCP & workspace_batch diagnostics calls -> -32602 with specific repairable messages
    bad_diag_mcp_cases = [
        ({"path": "lossless.jsonl", "action": "expand", "expected_sha256": sample_jsha, "summary_only": True}, "require action=summarize"),
        ({"path": "lossless.jsonl", "action": "expand", "expected_sha256": sample_jsha, "group_by": "code"}, "require action=summarize"),
        ({"path": "lossless.jsonl", "action": "expand", "expected_sha256": sample_jsha, "min_count": 2}, "require action=summarize"),
        ({"path": "lossless.jsonl", "action": "expand", "expected_sha256": sample_jsha, "format": "jsonl"}, "require action=summarize"),
        ({"path": "lossless.jsonl", "action": "expand", "expected_sha256": sample_jsha, "limit": 5}, "require action=summarize"),
        ({"path": "build.log", "glob": "{a"}, "invalid diagnostics glob"),
        ({"path": "lossless.jsonl", "action": "expand", "expected_sha256": "00"}, "expected_sha256 must be 64 hex chars"),
    ]
    val_reqs = []
    for idx, (d_args, _) in enumerate(bad_diag_mcp_cases, start=1):
        val_reqs.append({"jsonrpc": "2.0", "id": idx * 2 - 1, "method": "tools/call", "params": {"name": "workspace_diagnostics", "arguments": d_args}})
        val_reqs.append({"jsonrpc": "2.0", "id": idx * 2, "method": "tools/call", "params": {"name": "workspace_batch", "arguments": {"ops": [
            {"id": "d", "op": "diagnostics", "args": d_args},
        ]}}})
    _, val_by, _ = send_mcp_full(mnai_bin, ws_d, val_reqs, extra_args=["--read-only"])
    for idx, (_, exp_substr) in enumerate(bad_diag_mcp_cases, start=1):
        e_mcp = val_by[idx * 2 - 1].get("error", {})
        e_bat = val_by[idx * 2].get("error", {})
        assert e_mcp.get("code") == -32602 and exp_substr in e_mcp.get("message", ""), (idx, e_mcp)
        assert e_bat.get("code") == -32602 and exp_substr in e_bat.get("message", ""), (idx, e_bat)

    # ------------------------------------------------------------------
    # 2. workspace_query Exact R-7 Percentiles (median / pNN)
    # ------------------------------------------------------------------
    ws_q = ws / "query_v3"
    ws_q.mkdir()

    # 1..10 for interpolated R-7: p1=1.09, p25=3.25, p50=5.5, p75=7.75, p90=9.1, p95=9.55, p99=9.91
    (ws_q / "r7_ten.csv").write_text(
        "g,x\n" + "\n".join(f"a,{i}" for i in range(1, 11)) + "\n",
        encoding="utf-8",
    )
    # Grouped odd/even/null-only
    (ws_q / "r7_grp.jsonl").write_text(
        "\n".join([
            json.dumps({"g": "odd", "x": 30}),
            json.dumps({"g": "odd", "x": 10}),
            json.dumps({"g": "odd", "x": 20}),
            json.dumps({"g": "even", "x": 40}),
            json.dumps({"g": "even", "x": 10}),
            json.dumps({"g": "even", "x": 30}),
            json.dumps({"g": "even", "x": 20}),
            json.dumps({"g": "nulls", "x": None}),
            json.dumps({"g": "nulls", "x": None}),
        ]) + "\n",
        encoding="utf-8",
    )
    # Precision edge cases: INT64_MIN/MAX, 128-bit -1e20 / 1e20+1, exact 2^53+1, extreme floats, subnormals
    (ws_q / "r7_i64.jsonl").write_text(
        '{"x":-9223372036854775808}\n{"x":9223372036854775807}\n', encoding="utf-8",
    )
    (ws_q / "r7_i128.jsonl").write_text(
        '{"x":-100000000000000000000}\n{"x":100000000000000000001}\n', encoding="utf-8",
    )
    (ws_q / "r7_exact53.jsonl").write_text(
        '{"x":9007199254740993}\n', encoding="utf-8",
    )
    (ws_q / "r7_extfloat.jsonl").write_text(
        '{"x":-2.9937604643020797e292}\n{"x":1.7976931348623155e308}\n', encoding="utf-8",
    )
    (ws_q / "r7_subnorm.jsonl").write_text(
        '{"g":"s1","x":1e-310}\n{"g":"s2","x":5e-324}\n', encoding="utf-8",
    )
    # Mixed integer + double R-7 interpolation (Codex P1-1 & R2 P1-1 single-rounding)
    (ws_q / "r7_mixed_i53.jsonl").write_text(
        '{"g":"mix","x":-9007199254740992.0}\n'
        '{"g":"mix","x":9007199254740993}\n'
        '{"g":"frac","x":-4503599627370495.5}\n'
        '{"g":"frac","x":4503599627370496}\n',
        encoding="utf-8",
    )
    (ws_q / "r7_mixed_r2_p1.jsonl").write_text(
        '{"g":"p05","x":0.5}\n'
        '{"g":"p05","x":18014398509481986}\n'
        '{"g":"m05","x":-0.5}\n'
        '{"g":"m05","x":-18014398509481986}\n'
        '{"g":"p025","x":0.25}\n'
        '{"g":"p025","x":18014398509481986}\n'
        '{"g":"m025","x":-0.25}\n'
        '{"g":"m025","x":18014398509481986}\n'
        '{"g":"tiny_pos","x":1e-300}\n'
        '{"g":"tiny_pos","x":18014398509481986}\n'
        '{"g":"tiny_neg","x":-1e-300}\n'
        '{"g":"tiny_neg","x":18014398509481990}\n'
        '{"g":"sub0","x":0}\n'
        '{"g":"sub0","x":5e-324}\n',
        encoding="utf-8",
    )

    _, p_by, _ = send_mcp_full(mnai_bin, ws_q, [
        {"jsonrpc": "2.0", "id": 1, "method": "tools/call", "params": {"name": "workspace_query", "arguments": {
            "path": "r7_ten.csv", "limit": 0,
            "aggregates": [
                "median(x)", "p1(x)", "p25(x)", "p50(x)", "p75(x)", "p90(x)",
                {"op": "p95", "field": "x", "as": "p95_x"},
                {"op": "p99", "field": "x", "as": "p99_x"},
            ],
        }}},
        {"jsonrpc": "2.0", "id": 2, "method": "tools/call", "params": {"name": "workspace_query", "arguments": {
            "path": "r7_grp.jsonl", "group_by": ["g"], "limit": 10,
            "aggregates": [
                {"op": "median", "field": "x", "as": "med_x"},
                "p25(x) as p25_x",
                "p75(x) as p75_x",
                {"op": "p95", "field": "x", "as": "p95_x"},
            ],
            "order_by": "med_x desc",
        }}},
        {"jsonrpc": "2.0", "id": 3, "method": "tools/call", "params": {"name": "workspace_query", "arguments": {
            "path": "r7_ten.csv", "filters": [{"field": "x", "op": "gt", "value": 999}],
            "aggregates": ["median(x)", "p95(x)"], "limit": 0,
        }}},
        {"jsonrpc": "2.0", "id": 4, "method": "tools/call", "params": {"name": "workspace_query", "arguments": {
            "path": "r7_i64.jsonl", "aggregates": ["median(x)"], "limit": 0,
        }}},
        {"jsonrpc": "2.0", "id": 5, "method": "tools/call", "params": {"name": "workspace_query", "arguments": {
            "path": "r7_i128.jsonl", "aggregates": ["median(x)"], "limit": 0,
        }}},
        {"jsonrpc": "2.0", "id": 6, "method": "tools/call", "params": {"name": "workspace_query", "arguments": {
            "path": "r7_exact53.jsonl", "aggregates": ["median(x)", "p50(x)"], "limit": 0,
        }}},
        {"jsonrpc": "2.0", "id": 7, "method": "tools/call", "params": {"name": "workspace_query", "arguments": {
            "path": "r7_extfloat.jsonl", "aggregates": ["median(x)"], "limit": 0,
        }}},
        {"jsonrpc": "2.0", "id": 8, "method": "tools/call", "params": {"name": "workspace_query", "arguments": {
            "path": "r7_subnorm.jsonl", "group_by": ["g"], "aggregates": ["median(x) as med_x"],
            "order_by": "med_x desc", "limit": 10,
        }}},
        {"jsonrpc": "2.0", "id": 9, "method": "tools/call", "params": {"name": "workspace_query", "arguments": {
            "path": "r7_mixed_i53.jsonl", "filters": [{"field": "g", "op": "eq", "value": "mix"}],
            "aggregates": ["median(x)"], "limit": 0,
        }}},
        {"jsonrpc": "2.0", "id": 10, "method": "tools/call", "params": {"name": "workspace_query", "arguments": {
            "path": "r7_mixed_i53.jsonl", "group_by": ["g"],
            "aggregates": ["median(x) as m"],
            "having": [{"field": "m", "op": "num_eq", "value": 0.5}],
        }}},
        {"jsonrpc": "2.0", "id": 11, "method": "tools/call", "params": {"name": "workspace_query", "arguments": {
            "path": "r7_mixed_i53.jsonl", "filters": [{"field": "g", "op": "eq", "value": "frac"}],
            "aggregates": ["median(x)"], "limit": 0,
        }}},
        {"jsonrpc": "2.0", "id": 12, "method": "tools/call", "params": {"name": "workspace_query", "arguments": {
            "path": "r7_grp.jsonl", "group_by": ["g"],
            "aggregates": ["median(x) as med_x", "p90(x) as p90_x", "p95(x) as p95_x", "p99(x) as p99_x"],
            "having": [{"field": "p95_x", "op": "gte", "value": 29}],
            "order_by": "p99_x desc",
        }}},
        {"jsonrpc": "2.0", "id": 13, "method": "tools/call", "params": {"name": "workspace_query", "arguments": {
            "path": "r7_mixed_r2_p1.jsonl", "group_by": ["g"], "limit": 20,
            "aggregates": ["median(x) as m", "p75(x) as p75_x"],
        }}},
        {"jsonrpc": "2.0", "id": 14, "method": "tools/call", "params": {"name": "workspace_query", "arguments": {
            "path": "r7_mixed_r2_p1.jsonl", "group_by": ["g"],
            "aggregates": ["median(x) as m"],
            "having": [
                {"field": "m", "op": "gt", "value": 9007199254740993},
                {"field": "m", "op": "num_eq", "value": 9007199254740994},
            ],
        }}},
        {"jsonrpc": "2.0", "id": 15, "method": "tools/call", "params": {"name": "workspace_query", "arguments": {
            "path": "r7_mixed_r2_p1.jsonl", "filters": [{"field": "g", "op": "eq", "value": "p05"}],
            "aggregates": ["median(x)"], "limit": 0,
        }}},
    ], extra_args=["--read-only"])

    r7a = parse_mcp_payload(p_by[1])["aggregates"]
    assert math.isclose(r7a["median(x)"], 5.5, rel_tol=0, abs_tol=1e-12), r7a
    assert math.isclose(r7a["p1(x)"], 1.09, rel_tol=0, abs_tol=1e-12), r7a
    assert math.isclose(r7a["p25(x)"], 3.25, rel_tol=0, abs_tol=1e-12), r7a
    assert math.isclose(r7a["p50(x)"], 5.5, rel_tol=0, abs_tol=1e-12), r7a
    assert math.isclose(r7a["p75(x)"], 7.75, rel_tol=0, abs_tol=1e-12), r7a
    assert math.isclose(r7a["p90(x)"], 9.1, rel_tol=0, abs_tol=1e-12), r7a
    assert math.isclose(r7a["p95_x"], 9.55, rel_tol=0, abs_tol=1e-12), r7a
    assert math.isclose(r7a["p99_x"], 9.91, rel_tol=0, abs_tol=1e-12), r7a

    r7g = parse_mcp_payload(p_by[2])["groups_sorted"]["g"]
    # order_by med_x desc: even (25) > odd (20) > nulls (None)
    assert [g["key"] for g in r7g] == ["even", "odd", "nulls"], r7g
    assert r7g[0]["med_x"] == 25 and r7g[0]["p25_x"] == 17.5 and r7g[0]["p75_x"] == 32.5, r7g[0]
    assert r7g[1]["med_x"] == 20 and r7g[1]["p25_x"] == 15 and r7g[1]["p75_x"] == 25, r7g[1]
    assert r7g[2]["med_x"] is None and r7g[2]["p95_x"] is None, r7g[2]

    # Empty match -> null
    r7_empty = parse_mcp_payload(p_by[3])["aggregates"]
    assert r7_empty["median(x)"] is None and r7_empty["p95(x)"] is None, r7_empty

    # Exact integer R-7 precision & extreme floats & subnormals
    assert parse_mcp_payload(p_by[4])["aggregates"]["median(x)"] == -0.5, p_by[4]
    assert parse_mcp_payload(p_by[5])["aggregates"]["median(x)"] == 0.5, p_by[5]
    ex53 = parse_mcp_payload(p_by[6])["aggregates"]
    assert ex53["median(x)"] == 9007199254740993 and isinstance(ex53["median(x)"], int), ex53
    assert ex53["p50(x)"] == 9007199254740993 and isinstance(ex53["p50(x)"], int), ex53
    ext_med = parse_mcp_payload(p_by[7])["aggregates"]["median(x)"]
    assert isinstance(ext_med, (int, float)) and math.isfinite(ext_med) and ext_med > 8.9e307, ext_med
    sub_grps = {g["key"]: g["med_x"] for g in parse_mcp_payload(p_by[8])["groups_sorted"]["g"]}
    assert sub_grps["s1"] == 1e-310 and sub_grps["s2"] == 5e-324, sub_grps
    assert parse_mcp_payload(p_by[9])["aggregates"]["median(x)"] == 0.5, p_by[9]
    mix_hav = parse_mcp_payload(p_by[10])["groups_sorted"]["g"]
    assert [g["key"] for g in mix_hav] == ["mix"] and mix_hav[0]["m"] == 0.5, mix_hav
    assert parse_mcp_payload(p_by[11])["aggregates"]["median(x)"] == 0.25, p_by[11]
    shared_pct_g = parse_mcp_payload(p_by[12])["groups_sorted"]["g"]
    assert [g["key"] for g in shared_pct_g] == ["even", "odd"], shared_pct_g
    assert math.isclose(shared_pct_g[0]["p95_x"], 38.5, rel_tol=0, abs_tol=1e-12), shared_pct_g[0]
    assert math.isclose(shared_pct_g[0]["p99_x"], 39.7, rel_tol=0, abs_tol=1e-12), shared_pct_g[0]
    assert math.isclose(shared_pct_g[1]["p95_x"], 29.0, rel_tol=0, abs_tol=1e-12), shared_pct_g[1]
    assert math.isclose(shared_pct_g[1]["p99_x"], 29.8, rel_tol=0, abs_tol=1e-12), shared_pct_g[1]

    # Codex R2 P1-1 single-rounded mixed (integer, double) interpolation & HAVING
    r2_p1_grps = {g["key"]: g for g in parse_mcp_payload(p_by[13])["groups_sorted"]["g"]}
    assert r2_p1_grps["p05"]["m"] == 9007199254740994.0, r2_p1_grps["p05"]
    assert r2_p1_grps["m05"]["m"] == -9007199254740994.0, r2_p1_grps["m05"]
    assert r2_p1_grps["p025"]["m"] == 9007199254740994.0, r2_p1_grps["p025"]
    assert r2_p1_grps["m025"]["m"] == 9007199254740992.0, r2_p1_grps["m025"]
    assert r2_p1_grps["tiny_pos"]["m"] == 9007199254740994.0, r2_p1_grps["tiny_pos"]
    assert r2_p1_grps["tiny_neg"]["m"] == 9007199254740994.0, r2_p1_grps["tiny_neg"]
    assert r2_p1_grps["sub0"]["m"] == 0.0 and r2_p1_grps["sub0"]["p75_x"] == 5e-324, r2_p1_grps["sub0"]
    r2_p1_hav = parse_mcp_payload(p_by[14])["groups_sorted"]["g"]
    assert {g["key"] for g in r2_p1_hav} == {"p05", "p025", "tiny_pos", "tiny_neg"}, r2_p1_hav
    assert parse_mcp_payload(p_by[15])["aggregates"]["median(x)"] == 9007199254740994.0, p_by[15]

    # Percentile-cap abstain test (> 1,048,576 samples cleanly abstains with doNotRetryShell=True)
    cap_csv = ws_q / "pct_over_cap.csv"
    cap_csv.write_bytes(b"x\n" + b"1\n" * 1048577)
    try:
        rc_cap = run_cmd([str(mnai_bin), "query", "--agg", "median(x)", "pct_over_cap.csv"], cwd=ws_q)
        assert rc_cap.returncode == 0, rc_cap.stderr
        cap_obj = json.loads(rc_cap.stdout.decode("utf-8"))
        assert cap_obj["status"] == "abstain" and cap_obj.get("doNotRetryShell") is True, cap_obj
        assert "1048576" in cap_obj.get("reason", ""), cap_obj
    finally:
        cap_csv.unlink(missing_ok=True)

    # CLI percentile + order_by check
    cli_p = run_cmd([
        str(mnai_bin), "query", "--group-by", "g",
        "--agg", "p95(x) as p95_x", "--order-by", "p95_x asc", "r7_grp.jsonl",
    ], cwd=ws_q)
    assert cli_p.returncode == 0, cli_p.stderr
    cli_pg = json.loads(cli_p.stdout.decode("utf-8"))["groups_sorted"]["g"]
    assert [g["key"] for g in cli_pg[:2]] == ["odd", "even"], cli_pg

    # Invalid percentile specs rejected in CLI (exit 2) and MCP (-32602)
    bad_pct_specs = ["p0(x)", "p00(x)", "p05(x)", "p100(x)", "median(*)"]
    bad_pct_reqs = []
    for idx, spec in enumerate(bad_pct_specs, start=1):
        rc_bp = run_cmd([str(mnai_bin), "query", "--agg", spec, "r7_ten.csv"], cwd=ws_q)
        assert rc_bp.returncode == 2, (spec, rc_bp.returncode, rc_bp.stderr)
        bad_pct_reqs.append({"jsonrpc": "2.0", "id": idx, "method": "tools/call", "params": {
            "name": "workspace_query", "arguments": {"path": "r7_ten.csv", "aggregates": [spec]},
        }})
    _, bpct_by, _ = send_mcp_full(mnai_bin, ws_q, bad_pct_reqs, extra_args=["--read-only"])
    for idx, spec in enumerate(bad_pct_specs, start=1):
        assert bpct_by[idx]["error"]["code"] == -32602, (spec, bpct_by[idx])

    # ------------------------------------------------------------------
    # 3. workspace_query HAVING (CLI, MCP, workspace_batch, queries[])
    # ------------------------------------------------------------------
    (ws_q / "hav.jsonl").write_text(
        "\n".join([
            json.dumps({"g": "alpha", "g2": "x", "v": 10}),
            json.dumps({"g": "alpha", "g2": "x", "v": 20}),
            json.dumps({"g": "alpha", "g2": "y", "v": 30}),
            json.dumps({"g": "beta", "g2": "x", "v": 100}),
            json.dumps({"g": "beta", "g2": "y", "v": 200}),
            json.dumps({"g": "", "g2": "z", "v": 5}),
        ]) + "\n",
        encoding="utf-8",
    )
    # Exact 128-bit SUM (9007199254740992 vs 9007199254740993) and wide int vs double (2^127 vs 2^127+1)
    p2_127 = 170141183460469231731687303715884105728
    p2_127_m1 = p2_127 - 1
    p2_127_p1 = p2_127 + 1
    (ws_q / "hav_i128.jsonl").write_text(
        f'{{"g":"lo53","v":9007199254740992}}\n'
        f'{{"g":"hi53","v":9007199254740993}}\n'
        f'{{"g":"wm1","v":{p2_127_m1}}}\n'
        f'{{"g":"w0","v":{p2_127}}}\n',
        encoding="utf-8",
    )

    # CLI --having on count & p95
    cli_h = run_cmd([
        str(mnai_bin), "query", "--group-by", "g",
        "--agg", "median(v) as med_v", "--agg", "p95(v) as p95_v",
        "--having", "count:gte:2", "--having", "p95_v:gt:50",
        "hav.jsonl",
    ], cwd=ws_q)
    assert cli_h.returncode == 0, cli_h.stderr
    cli_ho = json.loads(cli_h.stdout.decode("utf-8"))
    assert "histograms" not in cli_ho and "rows" not in cli_ho and "aggregates" not in cli_ho, cli_ho
    assert [g["key"] for g in cli_ho["groups_sorted"]["g"]] == ["beta"], cli_ho
    assert cli_ho["matched_rows"] == 2 and cli_ho["returned_rows"] == 1, cli_ho

    # MCP HAVING tests:
    # 1: count + key + median + p95
    # 2: n_aggs == 0 still emits groups_sorted and omits histograms/rows
    # 3: all groups fail -> matched_rows == 0 (single group_by)
    # 4: multi-group_by -> having_applied: true without matched_rows
    # 5: empty in: [] -> 0 groups even though key "" exists
    # 6: exact 128-bit SUM 9007199254740993 > 9007199254740992 (no float rounding collision)
    # 7: wide 2^127+1 != 2^127 (integer vs double non-collision)
    # 8: workspace_batch op="query" with having
    # 9: workspace_query queries[] with having
    _, h_by, _ = send_mcp_full(mnai_bin, ws_q, [
        {"jsonrpc": "2.0", "id": 1, "method": "tools/call", "params": {"name": "workspace_query", "arguments": {
            "path": "hav.jsonl", "group_by": ["g"],
            "aggregates": ["median(v) as med_v", "p95(v) as p95_v"],
            "having": [
                {"field": "count", "op": "gte", "value": 2},
                {"field": "key", "op": "ne", "value": "beta"},
                {"field": "med_v", "op": "num_eq", "value": 20},
                {"field": "p95_v", "op": "gte", "value": 29},
            ],
        }}},
        {"jsonrpc": "2.0", "id": 2, "method": "tools/call", "params": {"name": "workspace_query", "arguments": {
            "path": "hav.jsonl", "group_by": ["g"],
            "having": [{"field": "count", "op": "gte", "value": 2}],
        }}},
        {"jsonrpc": "2.0", "id": 3, "method": "tools/call", "params": {"name": "workspace_query", "arguments": {
            "path": "hav.jsonl", "group_by": ["g"],
            "having": [{"field": "count", "op": "gt", "value": 99}],
        }}},
        {"jsonrpc": "2.0", "id": 4, "method": "tools/call", "params": {"name": "workspace_query", "arguments": {
            "path": "hav.jsonl", "group_by": ["g", "g2"],
            "having": [{"field": "count", "op": "gte", "value": 2}],
        }}},
        {"jsonrpc": "2.0", "id": 5, "method": "tools/call", "params": {"name": "workspace_query", "arguments": {
            "path": "hav.jsonl", "group_by": ["g"],
            "having": [{"field": "key", "op": "in", "value": []}],
        }}},
        {"jsonrpc": "2.0", "id": 6, "method": "tools/call", "params": {"name": "workspace_query", "arguments": {
            "path": "hav_i128.jsonl", "group_by": ["g"],
            "aggregates": ["sum(v) as s"],
            "having": [
                {"field": "s", "op": "gt", "value": 9007199254740992},
                {"field": "s", "op": "lte", "value": 9007199254740993},
            ],
        }}},
        {"jsonrpc": "2.0", "id": 7, "method": "tools/call", "params": {"name": "workspace_query", "arguments": {
            "path": "hav_i128.jsonl", "group_by": ["g"],
            "aggregates": ["sum(v) as s"],
            "having": [
                {"field": "s", "op": "gte", "value": str(p2_127)},
                {"field": "s", "op": "lt", "value": str(p2_127_p1)},
                {"field": "s", "op": "num_ne", "value": str(p2_127_p1)},
            ],
        }}},
        {"jsonrpc": "2.0", "id": 10, "method": "tools/call", "params": {"name": "workspace_query", "arguments": {
            "path": "hav_i128.jsonl", "group_by": ["g"],
            "aggregates": ["sum(v) as s"],
            "having": [
                {"field": "s", "op": "gt", "value": str(p2_127_m1 - 1)},
                {"field": "s", "op": "lt", "value": str(p2_127)},
            ],
        }}},
        {"jsonrpc": "2.0", "id": 8, "method": "tools/call", "params": {"name": "workspace_batch", "arguments": {"ops": [
            {"id": "q", "op": "query", "args": {
                "path": "hav.jsonl", "group_by": ["g"], "aggregates": ["median(v) as m"],
                "having": [{"field": "m", "op": "gt", "value": 100}],
            }},
        ]}}},
        {"jsonrpc": "2.0", "id": 9, "method": "tools/call", "params": {"name": "workspace_query", "arguments": {
            "queries": [{
                "id": "subq", "path": "hav.jsonl", "group_by": ["g"],
                "aggregates": ["median(v) as m"],
                "having": [{"field": "m", "op": "gt", "value": 100}],
            }],
        }}},
    ], extra_args=["--read-only"])

    h1 = parse_mcp_payload(h_by[1])
    assert "histograms" not in h1 and "rows" not in h1 and "aggregates" not in h1, h1
    assert [g["key"] for g in h1["groups_sorted"]["g"]] == ["alpha"], h1

    h2 = parse_mcp_payload(h_by[2])
    assert "histograms" not in h2 and "rows" not in h2 and "groups_sorted" in h2, h2
    assert {g["key"] for g in h2["groups_sorted"]["g"]} == {"alpha", "beta"}, h2

    h3 = parse_mcp_payload(h_by[3])
    assert h3["matched_rows"] == 0 and h3["returned_rows"] == 0 and h3["groups_sorted"]["g"] == [], h3
    assert "histograms" not in h3 and "rows" not in h3, h3

    h4 = parse_mcp_payload(h_by[4])
    assert h4.get("having_applied") is True and "matched_rows" not in h4, h4
    assert "histograms" not in h4 and "rows" not in h4, h4
    assert {g["key"] for g in h4["groups_sorted"]["g"]} == {"alpha", "beta"}, h4
    assert {g["key"] for g in h4["groups_sorted"]["g2"]} == {"x", "y"}, h4

    h5 = parse_mcp_payload(h_by[5])
    assert h5["matched_rows"] == 0 and h5["groups_sorted"]["g"] == [], h5

    h6 = parse_mcp_payload(h_by[6])
    assert [g["key"] for g in h6["groups_sorted"]["g"]] == ["hi53"], h6

    h7 = parse_mcp_payload(h_by[7])
    assert [g["key"] for g in h7["groups_sorted"]["g"]] == ["w0"], h7

    h10 = parse_mcp_payload(h_by[10])
    assert [g["key"] for g in h10["groups_sorted"]["g"]] == ["wm1"], h10

    h8 = parse_mcp_payload(h_by[8])["results"][0]["result"]
    assert [g["key"] for g in h8["groups_sorted"]["g"]] == ["beta"], h8

    h9 = parse_mcp_payload(h_by[9])["results"][0]
    assert [g["key"] for g in h9["groups_sorted"]["g"]] == ["beta"], h9

    # HAVING validation rejections across CLI (exit 2), MCP (-32602), workspace_batch (-32602)
    bad_hav_cli = [
        ["query", "--group-by", "g", "--having", "count:gt:0", "--having", "count:gt:1",
         "--having", "count:gt:2", "--having", "count:gt:3", "--having", "count:gt:4", "hav.jsonl"],
        ["query", "--having", "count:gt:0", "hav.jsonl"],
        ["query", "--group-by", "g", "--having", "no_such_field:gt:0", "hav.jsonl"],
        ["query", "--group-by", "g", "--having", "key:array_contains:a", "hav.jsonl"],
        ["query", "--group-by", "g", "--schema-only", "--having", "count:gt:0", "hav.jsonl"],
        ["query", "--group-by", "g", "--count-only", "--having", "count:gt:0", "hav.jsonl"],
        ["query", "--group-by", "g", "--having", "count:gte:1", "--order-by", "v asc", "hav.jsonl"],
    ]
    for argv in bad_hav_cli:
        rc_bh = run_cmd([str(mnai_bin)] + argv, cwd=ws_q)
        assert rc_bh.returncode == 2, (argv, rc_bh.returncode, rc_bh.stderr)

    bad_hav_mcp = [
        {"path": "hav.jsonl", "group_by": ["g"], "having": [{"field": "count", "op": "gt", "value": i} for i in range(5)]},
        {"path": "hav.jsonl", "having": [{"field": "count", "op": "gt", "value": 0}]},
        {"path": "hav.jsonl", "group_by": ["g"], "having": [{"field": "no_such_field", "op": "gt", "value": 0}]},
        {"path": "hav.jsonl", "group_by": ["g"], "having": [{"field": "key", "op": "array_contains", "value": "a"}]},
        {"path": "hav.jsonl", "group_by": ["g"], "schema_only": True, "having": [{"field": "count", "op": "gt", "value": 0}]},
        {"path": "hav.jsonl", "group_by": ["g"], "count_only": True, "having": [{"field": "count", "op": "gt", "value": 0}]},
        {"path": "hav.jsonl", "group_by": ["g"], "having": [{"field": "count", "op": "gte", "value": 1}], "order_by": "v asc"},
    ]
    bh_reqs = []
    for idx, q_args in enumerate(bad_hav_mcp, start=1):
        bh_reqs.append({"jsonrpc": "2.0", "id": idx * 2 - 1, "method": "tools/call", "params": {"name": "workspace_query", "arguments": q_args}})
        bh_reqs.append({"jsonrpc": "2.0", "id": idx * 2, "method": "tools/call", "params": {"name": "workspace_batch", "arguments": {"ops": [
            {"id": "q", "op": "query", "args": q_args},
        ]}}})
    _, bh_by, _ = send_mcp_full(mnai_bin, ws_q, bh_reqs, extra_args=["--read-only"])
    for idx in range(1, len(bad_hav_mcp) + 1):
        assert bh_by[idx * 2 - 1]["error"]["code"] == -32602, (idx, bh_by[idx * 2 - 1])
        assert bh_by[idx * 2]["error"]["code"] == -32602, (idx, bh_by[idx * 2])

    # HAVING against a [REDACTED] group key: eq/ne/contains all evaluate false with zero secret leak
    hav_sec_tok = "ghp_" + "Z9Y8X7W6V5U4T3S2R1Q0P9O8N7M6L5K4J3I2"
    (ws_q / "hav_redacted.jsonl").write_text(
        json.dumps({"g": hav_sec_tok, "v": 10}) + "\n"
        + json.dumps({"g": hav_sec_tok, "v": 20}) + "\n"
        + json.dumps({"g": "safe", "v": 5}) + "\n",
        encoding="utf-8",
    )
    # CLI exercises direct mnai_qhaving_match_row with both raw secret token and [REDACTED] probes
    for cli_hav in (
        f"key:eq:{hav_sec_tok}",
        "key:eq:[REDACTED]",
        f"key:ne:{hav_sec_tok}",
        "key:ne:[REDACTED]",
        "key:ne:other",
        "key:contains:Z9Y8X7",
        "key:contains:REDACTED",
    ):
        rc_rh = run_cmd([str(mnai_bin), "query", "--include-meta", "--group-by", "g", "--having", cli_hav, "hav_redacted.jsonl"], cwd=ws_q)
        assert rc_rh.returncode == 0, (cli_hav, rc_rh.stderr)
        raw_out = rc_rh.stdout.decode("utf-8")
        assert hav_sec_tok not in raw_out, (cli_hav, raw_out)
        rh_cli = json.loads(raw_out)
        keys = [g["key"] for g in rh_cli["groups_sorted"]["g"]]
        assert "[REDACTED]" not in keys and hav_sec_tok not in keys, (cli_hav, rh_cli)
        assert rh_cli["sha256"] == "[REDACTED]", (cli_hav, rh_cli)

    # MCP: non-prefix probes evaluate false on [REDACTED] key; raw secret-bearing MCP args fail closed (-32001 DENY)
    red_hav_mcp_cases = [
        {"field": "key", "op": "eq", "value": "[REDACTED]"},
        {"field": "key", "op": "ne", "value": "[REDACTED]"},
        {"field": "key", "op": "ne", "value": "other"},
        {"field": "key", "op": "contains", "value": "Z9Y8X7"},
        {"field": "key", "op": "contains", "value": "REDACTED"},
    ]
    rh_reqs = [
        {"jsonrpc": "2.0", "id": idx, "method": "tools/call", "params": {"name": "workspace_query", "arguments": {
            "path": "hav_redacted.jsonl", "group_by": ["g"], "having": [cond], "include_meta": True,
        }}}
        for idx, cond in enumerate(red_hav_mcp_cases, start=1)
    ]
    rh_reqs.append({"jsonrpc": "2.0", "id": 99, "method": "tools/call", "params": {"name": "workspace_query", "arguments": {
        "path": "hav_redacted.jsonl", "group_by": ["g"], "having": [{"field": "key", "op": "eq", "value": hav_sec_tok}],
    }}})
    rh_res, rh_by, _ = send_mcp_full(mnai_bin, ws_q, rh_reqs, extra_args=["--read-only"])
    assert hav_sec_tok not in rh_res.stdout.decode("utf-8", errors="replace"), "secret leaked in HAVING output"
    for idx, cond in enumerate(red_hav_mcp_cases, start=1):
        rh_obj = parse_mcp_payload(rh_by[idx])
        keys = [g["key"] for g in rh_obj["groups_sorted"]["g"]]
        assert "[REDACTED]" not in keys and hav_sec_tok not in keys, (cond, rh_obj)
        assert rh_obj["sha256"] == "[REDACTED]", (cond, rh_obj)
    assert rh_by[99].get("error", {}).get("code") == -32001, rh_by[99]

    # ------------------------------------------------------------------
    # 4. MCP Schema Budgets (v0.7.0) with short ID AND 61-char string ID (raw wire bytes)
    # ------------------------------------------------------------------
    def wire_bytes_by_id(proc_res):
        wb = {}
        for raw_ln in proc_res.stdout.splitlines():
            trimmed = raw_ln.rstrip(b"\r\n")
            if not trimmed.strip():
                continue
            obj = json.loads(trimmed.decode("utf-8"))
            if "id" in obj and obj["id"] is not None:
                wb[obj["id"]] = len(trimmed)
        return wb

    long_id = "r" * 61
    sch_res, sch_by, _ = send_mcp(mnai_bin, ws_q, [
        {"jsonrpc": "2.0", "id": 1, "method": "initialize", "params": {"protocolVersion": "2025-11-25"}},
        {"jsonrpc": "2.0", "id": 2, "method": "tools/list", "params": {}},
        {"jsonrpc": "2.0", "id": long_id, "method": "tools/list", "params": {}},
    ], extra_args=["--allow-stage", "--full-mcp"])
    sch_wire = wire_bytes_by_id(sch_res)

    instr_b = len(sch_by[1]["result"].get("instructions", "").encode("utf-8"))
    def_b_int = sch_wire[2]
    def_b_str61 = sch_wire[long_id]
    assert def_b_int <= 8200, def_b_int
    assert def_b_str61 <= 8200, def_b_str61
    assert def_b_int + instr_b <= 8500, def_b_int + instr_b
    assert def_b_str61 + instr_b <= 8500, def_b_str61 + instr_b

    tools_by_name = {t["name"]: t for t in sch_by[2]["result"]["tools"]}
    assert len(tools_by_name) == 12
    q_props = tools_by_name["workspace_query"]["inputSchema"]["properties"]
    agg_oneof = q_props["aggregates"]["items"].get("oneOf", [])
    assert {"type": "string"} in agg_oneof and {"type": "object"} in agg_oneof, agg_oneof
    assert "having" in q_props, q_props
    d_props = tools_by_name["workspace_diagnostics"]["inputSchema"]["properties"]
    assert {"summary_only", "group_by", "min_count", "message_contains", "include_breakdowns", "max_bytes"}.issubset(d_props.keys()), d_props
    assert d_props["group_by"]["enum"] == ["code", "file", "file_line", "location"], d_props["group_by"]

    cmp2_res, cmp2_by, _ = send_mcp(mnai_bin, ws_q, [
        {"jsonrpc": "2.0", "id": 1, "method": "initialize", "params": {"protocolVersion": "2025-11-25"}},
        {"jsonrpc": "2.0", "id": 2, "method": "tools/list", "params": {}},
        {"jsonrpc": "2.0", "id": long_id, "method": "tools/list", "params": {}},
    ], extra_args=["--compact-mcp", "--allow-stage"])
    cmp2_wire = wire_bytes_by_id(cmp2_res)
    cmp2_instr = len(cmp2_by[1]["result"].get("instructions", "").encode("utf-8"))
    cmp2_b_int = cmp2_wire[2] + cmp2_instr
    cmp2_b = cmp2_wire[long_id] + cmp2_instr
    assert cmp2_b_int <= 3000 and cmp2_b <= 3000, (cmp2_b_int, cmp2_b)

    cmpro1_res, cmpro1_by, _ = send_mcp(mnai_bin, ws_q, [
        {"jsonrpc": "2.0", "id": 1, "method": "initialize", "params": {"protocolVersion": "2025-11-25"}},
        {"jsonrpc": "2.0", "id": 2, "method": "tools/list", "params": {}},
        {"jsonrpc": "2.0", "id": long_id, "method": "tools/list", "params": {}},
    ], extra_args=["--compact-mcp", "--read-only"])
    cmpro1_wire = wire_bytes_by_id(cmpro1_res)
    cmpro1_instr = len(cmpro1_by[1]["result"].get("instructions", "").encode("utf-8"))
    cmpro1_b_int = cmpro1_wire[2] + cmpro1_instr
    cmpro1_b = cmpro1_wire[long_id] + cmpro1_instr
    assert cmpro1_b_int <= 2200 and cmpro1_b <= 2200, (cmpro1_b_int, cmpro1_b)

    for tlist in (sch_by[2]["result"]["tools"], cmp2_by[long_id]["result"]["tools"], cmpro1_by[long_id]["result"]["tools"]):
        raw_t = json.dumps(tlist, separators=(",", ":"))
        for forbidden in ("stage-status", "stage_status", "apply", "discard", "hook"):
            assert forbidden not in [t["name"] for t in tlist], (forbidden, tlist)
            assert f'"{forbidden}"' not in raw_t, (forbidden, raw_t)

    return (
        f"diag_v3=ok pipe=4_modes pct_r7=ok having=10+7_reject+redacted "
        f"wire_schema={def_b_int}/{def_b_str61}/{cmp2_b}/{cmpro1_b}"
    )




def check_25_v080_calc_slim_compact_default(mnai_bin, ws):
    # =========================================================================
    # Pillar 1: Native In-Process C17 calc Engine (Logs + Data + Piping)
    # =========================================================================
    ws_c = ws / "calc_ws"
    ws_c.mkdir()

    # Realistic compiler build.log (warnings, non-fatal errors, fatal errors, multi-column same line, missing headers, unused vars)
    blog_lines = []
    for i in range(25):
        for j in range(10):
            ln = 10 + (j // 2)
            col = 4 + (j % 2) * 8
            flag = ["-Wunused-variable", "-Wshorten-64-to-32", "-Wsign-compare"][j % 3]
            msg = (
                "implicit conversion loses integer precision"
                if flag == "-Wshorten-64-to-32"
                else f"unused variable 'var_{j}'"
            )
            blog_lines.append(f"src/mod_{i:02d}.c:{ln}:{col}: warning: {msg} [{flag}]")
    # One file with >= 20 warnings already? Each of 25 files has 10 warnings; add 15 more to mod_00.c (total 25)
    for k in range(15):
        blog_lines.append(f"src/mod_00.c:{50 + k}:1: warning: unused variable 'extra_{k}' [-Wunused-variable]")
    # Location with >= 3 warnings on same file:line:
    blog_lines.append("src/mod_00.c:10:20: warning: implicit conversion loses integer precision [-Wshorten-64-to-32]")
    blog_lines.append("src/err1.c:7:2: error: undeclared identifier 'foo'")
    blog_lines.append("src/err2.c:9:1: fatal error: 'missing_a.h' file not found")
    blog_lines.append("src/err3.c:12:1: fatal error: 'missing_b.h' file not found")
    (ws_c / "build.log").write_text("\n".join(blog_lines) + "\n", encoding="utf-8")

    # Structured CSV + JSONL for data-session calc queries
    csv_lines = ["region,tier,amount,ok"]
    for i in range(60):
        reg = "us" if i % 2 == 0 else "eu"
        tier = "pro" if i % 3 == 0 else "free"
        amt = f"{10 + i * 2.5:.2f}"
        ok_s = "true" if i % 4 != 0 else "false"
        csv_lines.append(f"{reg},{tier},{amt},{ok_s}")
    (ws_c / "orders.csv").write_text("\n".join(csv_lines) + "\n", encoding="utf-8")

    # Secret files & embedded Stripe/GitHub tokens for redaction parity tests
    stripe_tok = "sk" + "_" + "live" + "_" + "99998888777766665555444433332222"
    gh_tok = "gh" + "p_" + "AbCdEfGhIjKlMnOpQrStUvWxYz0123456789"
    (ws_c / "leaked.log").write_text(
        "ok line 1\n"
        f"auth={stripe_tok}\n"
        f"gh={gh_tok}\n"
        "ok line 4\n",
        encoding="utf-8",
    )
    (ws_c / ".env").write_text(f"API_KEY={stripe_tok}\n", encoding="utf-8")
    (ws_c / ".ssh").mkdir()
    (ws_c / ".ssh" / "config").write_text("Host prod\n", encoding="utf-8")
    has_sym = False
    if os.name != "nt":
        os.symlink("/etc/hosts", ws_c / "sym_escape.txt")
        has_sym = True

    # 1a. Logs-session calc queries via DEFAULT compact MCP (workspace_batch op:"calc")
    log_ops = [
        {"id": "sev", "op": "calc", "args": {
            "lines": "build.log",
            "steps": [
                {"extract": r":\s*(?P<sev>fatal error|error|warning):"},
                {"group": "sev", "aggs": ["count"]},
                {"sort": "-count"},
            ],
        }},
        {"id": "top_flags", "op": "calc", "args": {
            "lines": "build.log",
            "steps": [
                {"extract": r"\[(?P<flag>-W[a-zA-Z0-9_-]+)\]"},
                {"group": "flag", "aggs": ["count"]},
                {"sort": "-count"},
                {"limit": 3},
            ],
        }},
        {"id": "distinct_fl", "op": "calc", "args": {
            "lines": "build.log",
            "steps": [
                {"extract": r"^(?P<fl>[^:]+:\d+):\d+:\s*warning:"},
                {"distinct": "fl"},
                {"count": True},
            ],
        }},
        {"id": "hot_fl", "op": "calc", "args": {
            "lines": "build.log",
            "steps": [
                {"extract": r"^(?P<fl>[^:]+:\d+):\d+:\s*warning:"},
                {"group": "fl", "aggs": ["count"]},
                {"where": "count >= 3"},
                {"sort": "-count"},
            ],
        }},
        {"id": "hot_files", "op": "calc", "args": {
            "lines": "build.log",
            "steps": [
                {"extract": r"^(?P<f>[^:]+):\d+:\d+:\s*warning:"},
                {"group": "f", "aggs": ["count"]},
                {"where": "count >= 20"},
            ],
        }},
        {"id": "hdrs", "op": "calc", "args": {
            "lines": "build.log",
            "steps": [
                {"extract": r"'([^']+)' file not found"},
                {"map": {"header": "g1"}},
                {"sort": "header"},
            ],
        }},
        {"id": "imp_cnt", "op": "calc", "args": {
            "lines": "build.log",
            "steps": [
                {"where": "'implicit conversion' in line.lower()"},
                {"count": True},
            ],
        }},
        {"id": "csv_comp", "op": "calc", "args": {
            "rows": "orders.csv",
            "steps": [
                {"where": "ok == true"},
                {"group": ["region", "tier"], "aggs": ["count", "sum(amount) as total", "avg(amount)", "median(amount)"]},
                {"sort": "-total"},
            ],
        }},
        {"id": "csv_stats", "op": "calc", "args": {
            "rows": "orders.csv",
            "steps": [{"stats": "amount"}],
        }},
    ]
    _, c_by, _ = send_mcp(mnai_bin, ws_c, [
        {"jsonrpc": "2.0", "id": 1, "method": "tools/call", "params": {"name": "workspace_batch", "arguments": {"ops": log_ops}}},
    ], extra_args=["--read-only"])
    c_res = {it["id"]: it["result"] for it in parse_mcp_payload(c_by[1])["results"]}
    sev_map = {r["sev"]: r["count"] for r in c_res["sev"]["rows"]}
    assert sev_map == {"warning": 266, "fatal error": 2, "error": 1}, sev_map
    assert c_res["top_flags"]["rows"][0]["flag"] == "-Wunused-variable" and len(c_res["top_flags"]["rows"]) == 3
    assert c_res["distinct_fl"]["value"] == 140, c_res["distinct_fl"]  # 25*5 + 15 extra lines
    assert c_res["hot_fl"]["rows"] == [{"fl": "src/mod_00.c:10", "count": 3}], c_res["hot_fl"]
    assert c_res["hot_files"]["rows"] == [{"f": "src/mod_00.c", "count": 26}], c_res["hot_files"]
    assert [r["header"] for r in c_res["hdrs"]["rows"]] == ["missing_a.h", "missing_b.h"], c_res["hdrs"]
    assert c_res["imp_cnt"]["value"] == 76, c_res["imp_cnt"]
    assert len(c_res["csv_comp"]["rows"]) == 4 and "total" in c_res["csv_comp"]["rows"][0] and "median_amount" in c_res["csv_comp"]["rows"][0]
    assert c_res["csv_stats"]["count"] == 60 and c_res["csv_stats"]["min"] == 10 and c_res["csv_stats"]["max"] == 157.5
    assert abs(c_res["csv_stats"]["median"] - 83.75) < 1e-9, c_res["csv_stats"]
    # Verify tiny output footprint on calc aggregations
    assert len(json.dumps(c_res["distinct_fl"])) < 100
    assert len(json.dumps(c_res["sev"])) < 200

    # 1b. Security, post-redaction, expression injection, and ReDoS / budget tests on calc
    # Secret path denials (CLI + MCP)
    for denied_p in (".env", ".ssh/config", ".\u017fsh/config", "../etc/passwd"):
        rc_d = run_cmd([str(mnai_bin), "calc", "--json", json.dumps({"lines": denied_p, "steps": [{"count": True}]})], cwd=ws_c)
        assert rc_d.returncode == 2, (denied_p, rc_d.returncode, rc_d.stderr)
    if has_sym:
        rc_sym = run_cmd([str(mnai_bin), "calc", "--json", json.dumps({"lines": "sym_escape.txt", "steps": [{"count": True}]})], cwd=ws_c)
        assert rc_sym.returncode == 2
    # Post-redaction parity: neither secret substring nor true token length leaks to calc expressions
    sec_c = json.loads(run_cmd([str(mnai_bin), "calc", "--json", json.dumps({
        "lines": "leaked.log",
        "steps": [
            {"where": "startswith(line, 'auth=') or startswith(line, 'gh=')"},
            {"map": {"line": "line", "n": "len(line)"}},
        ],
    })], cwd=ws_c).stdout.decode("utf-8"))
    assert sec_c["redacted"] is True
    assert sec_c["rows"] == [{"line": "auth=[REDACTED]", "n": 15}, {"line": "gh=[REDACTED]", "n": 13}], sec_c
    assert stripe_tok not in json.dumps(sec_c) and gh_tok not in json.dumps(sec_c)
    # Constructed-string probe for Stripe prefix inside expression finds 0 matches post-redaction
    probe_c = json.loads(run_cmd([str(mnai_bin), "calc", "--json", json.dumps({
        "lines": "leaked.log",
        "steps": [{"where": "('sk' + '_' + 'live') in line"}, {"count": True}],
    })], cwd=ws_c).stdout.decode("utf-8"))
    assert probe_c["value"] == 0 and probe_c["redacted"] is True, probe_c
    # Expression injection & dunder / unknown function rejection
    for bad_expr in (
        "__import__('os').system('id')",
        "open('.env').read()",
        "eval('1+1')",
        "getattr(line, '__class__')",
        "import os",
        "lambda x: x",
    ):
        rc_b = run_cmd([str(mnai_bin), "calc", "--json", json.dumps({
            "lines": "build.log", "steps": [{"where": bad_expr}],
        })], cwd=ws_c)
        assert rc_b.returncode == 2, (bad_expr, rc_b.returncode, rc_b.stdout, rc_b.stderr)
    # Pathological regex (a+)+b finishes in linear time (zero backtracking blowup)
    (ws_c / "redos.txt").write_text(("a" * 45) + "c\n", encoding="utf-8")
    t_rx0 = time.perf_counter()
    rx_c = json.loads(run_cmd([str(mnai_bin), "calc", "--json", json.dumps({
        "lines": "redos.txt", "steps": [{"grep": "(a+)+b"}, {"count": True}],
    })], cwd=ws_c).stdout.decode("utf-8"))
    assert rx_c["value"] == 0 and (time.perf_counter() - t_rx0) < 1.0, rx_c

    # 1c. Batch paths_from piping into calc + mixed-secret per-op zero-oracle DENY
    pipe_dir = ws_c / "pipe_logs"
    pipe_dir.mkdir()
    (pipe_dir / "p1.log").write_text("line1\nline2\n", encoding="utf-8")
    (pipe_dir / "p2.log").write_text(f"auth={stripe_tok}\n", encoding="utf-8")
    _, p_by, _ = send_mcp(mnai_bin, ws_c, [
        {"jsonrpc": "2.0", "id": 1, "method": "tools/call", "params": {"name": "workspace_batch", "arguments": {"ops": [
            {"id": "ls", "op": "list", "path": "pipe_logs", "glob": "*.log"},
            {"id": "cnt", "op": "calc", "args": {"paths_from": "ls.files", "steps": [{"group": "_file", "aggs": ["count"]}, {"sort": "_file"}]}},
        ]}}},
        {"jsonrpc": "2.0", "id": 2, "method": "tools/call", "params": {"name": "workspace_batch", "arguments": {"ops": [
            {"id": "bad", "op": "calc", "args": {"lines": ".env", "steps": [{"count": True}]}},
            {"id": "ok", "op": "calc", "args": {"lines": "redos.txt", "steps": [{"count": True}]}},
        ]}}},
    ], extra_args=["--read-only"])
    p_res = {it["id"]: it for it in parse_mcp_payload(p_by[1])["results"]}
    assert p_res["cnt"]["status"] == "ALLOW" and len(p_res["cnt"]["result"]["rows"]) == 2
    assert p_res["cnt"]["result"]["redacted"] is True
    m_res = {it["id"]: it for it in parse_mcp_payload(p_by[2])["results"]}
    assert m_res["bad"]["status"] == "DENY" and m_res["ok"]["result"]["value"] == 1

    # =========================================================================
    # Pillar 2: Slimmed Outputs & Operation-Aware 3.5 KiB Soft Caps
    # =========================================================================
    # Diagnostics: fatal/non-fatal split, file_line vs location, message_contains, tiny summary_only
    d_sum_raw = run_cmd([str(mnai_bin), "diagnostics", "build.log", "--summary-only"], cwd=ws_c).stdout.decode("utf-8").strip()
    d_sum = json.loads(d_sum_raw)
    assert len(d_sum_raw) < 420, len(d_sum_raw)
    assert d_sum["error_count"] == 3 and d_sum["fatal_error_count"] == 2 and d_sum["non_fatal_error_count"] == 1
    assert "by_code" not in d_sum and "by_file" not in d_sum and "sha256" not in d_sum
    d_fl = json.loads(run_cmd([str(mnai_bin), "diagnostics", "build.log", "--severity", "warning", "--group-by", "file_line", "--limit", "5"], cwd=ws_c).stdout.decode("utf-8"))
    d_loc = json.loads(run_cmd([str(mnai_bin), "diagnostics", "build.log", "--severity", "warning", "--group-by", "location", "--limit", "5"], cwd=ws_c).stdout.decode("utf-8"))
    assert d_fl["unique_groups"] == 140 and d_loc["unique_groups"] == 266, (d_fl["unique_groups"], d_loc["unique_groups"])
    assert "column" not in d_fl["groups"][0] and "column" in d_loc["groups"][0]
    d_mc = json.loads(run_cmd([str(mnai_bin), "diagnostics", "build.log", "--message-contains", "implicit conversion", "--summary-only"], cwd=ws_c).stdout.decode("utf-8"))
    assert d_mc["matched_diagnostics"] == 76, d_mc
    d_fat = json.loads(run_cmd([str(mnai_bin), "diagnostics", "build.log", "--severity", "fatal_error", "--summary-only"], cwd=ws_c).stdout.decode("utf-8"))
    assert d_fat["matched_diagnostics"] == 2 and d_fat["fatal_error_count"] == 2 and d_fat["non_fatal_error_count"] == 0

    # Query: no unsolicited rows/histograms/sha256/columns with group_by+aggs; soft-capped rows <= 3584B
    q_grp_raw = run_cmd([str(mnai_bin), "query", "orders.csv", "--group-by", "region", "--agg", "sum(amount)"], cwd=ws_c).stdout.decode("utf-8").strip()
    q_grp = json.loads(q_grp_raw)
    assert "rows" not in q_grp and "histograms" not in q_grp and "sha256" not in q_grp and "columns" not in q_grp
    assert len(q_grp_raw) < 350, len(q_grp_raw)
    q_rows_raw = run_cmd([str(mnai_bin), "query", "orders.csv", "--limit", "200"], cwd=ws_c).stdout.decode("utf-8").strip()
    q_rows = json.loads(q_rows_raw)
    assert len(q_rows_raw) <= 3584 and q_rows["truncated"] is True and "hint" in q_rows, len(q_rows_raw)

    # Search & List: 3.5 KiB default soft cap + arbitrary byte-capped cursor pagination on list
    s_raw = run_cmd([str(mnai_bin), "search", "--compact", "warning:", "build.log"], cwd=ws_c).stdout.decode("utf-8").strip()
    s_obj = json.loads(s_raw)
    assert len(s_raw) <= 3584 and s_obj["has_more"] is True and s_obj["total_matches"] == 266
    assert "snapshot_sha256" not in s_obj and "skipped_files" not in s_obj

    src_dir = ws_c / "many_src"
    src_dir.mkdir()
    for i in range(95):
        (src_dir / f"file_{i:03d}.c").write_text(f"int f{i}(void) {{ return {i}; }}\n", encoding="utf-8")
    l1_raw = run_cmd([str(mnai_bin), "list", "many_src"], cwd=ws_c).stdout.decode("utf-8").strip()
    l1 = json.loads(l1_raw)
    assert len(l1_raw) <= 3584 and l1["has_more"] is True and l1["count"] < 95
    assert "sha256" not in l1["entries"][0] and "utf8" not in l1["entries"][0] and "snapshot_sha256" not in l1
    l2 = json.loads(run_cmd([str(mnai_bin), "list", "many_src", "--cursor", l1["next_cursor"]], cwd=ws_c).stdout.decode("utf-8"))
    assert l1["count"] + l2["count"] == 95 and l2["has_more"] is False and l2["complete"] is True

    # Read keeps generous 64 KiB default and sha256 (not soft-capped at 3.5 KiB)
    (ws_c / "medium.txt").write_text("0123456789abcdef\n" * 600, encoding="utf-8")
    rd_med = json.loads(run_cmd([str(mnai_bin), "read", "medium.txt"], cwd=ws_c).stdout.decode("utf-8"))
    assert len(rd_med["content"]) > 9000 and len(rd_med["sha256"]) == 64

    # =========================================================================
    # Pillar 3: Compact Default MCP + --full-mcp Opt-In + hook --reroute Default
    # =========================================================================
    long_id = "r" * 61
    d_ro_res, d_ro_by, _ = send_mcp(mnai_bin, ws_c, [
        {"jsonrpc": "2.0", "id": 1, "method": "initialize", "params": {"protocolVersion": "2025-11-25"}},
        {"jsonrpc": "2.0", "id": long_id, "method": "tools/list", "params": {}},
        {"jsonrpc": "2.0", "id": 3, "method": "tools/call", "params": {"name": "workspace_calc", "arguments": {"lines": "redos.txt", "steps": [{"count": True}]}}},
    ], extra_args=["--read-only"])
    assert [t["name"] for t in d_ro_by[long_id]["result"]["tools"]] == ["workspace_batch"]
    assert d_ro_by[3]["error"]["code"] == -32001, "default compact mode must deny direct workspace_calc"
    d_ro_tl = [ln for ln in d_ro_res.stdout.splitlines() if b'"tools":[' in ln][0]
    assert len(d_ro_tl) + len(d_ro_by[1]["result"]["instructions"].encode("utf-8")) <= 2200

    d_rw_res, d_rw_by, _ = send_mcp(mnai_bin, ws_c, [
        {"jsonrpc": "2.0", "id": 1, "method": "initialize", "params": {"protocolVersion": "2025-11-25"}},
        {"jsonrpc": "2.0", "id": long_id, "method": "tools/list", "params": {}},
    ])
    assert [t["name"] for t in d_rw_by[long_id]["result"]["tools"]] == ["workspace_batch", "workspace_stage_edit"]
    d_rw_tl = [ln for ln in d_rw_res.stdout.splitlines() if b'"tools":[' in ln][0]
    assert len(d_rw_tl) + len(d_rw_by[1]["result"]["instructions"].encode("utf-8")) <= 3000

    # Opt-in --full-mcp exposes direct workspace_calc
    _, f_by, _ = send_mcp(mnai_bin, ws_c, [
        {"jsonrpc": "2.0", "id": 1, "method": "tools/call", "params": {"name": "workspace_calc", "arguments": {"lines": "redos.txt", "steps": [{"count": True}]}}},
    ], extra_args=["--read-only", "--full-mcp"])
    assert parse_mcp_payload(f_by[1])["value"] == 1

    # Mutual exclusion --compact-mcp --full-mcp fails closed (exit 2)
    assert run_cmd([str(mnai_bin), "mcp-serve", "--compact-mcp", "--full-mcp"], cwd=ws_c).returncode == 2
    assert run_cmd([str(mnai_bin), "hook", "--claude", "--reroute", "--compact-mcp", "--full-mcp"], cwd=ws_c).returncode == 2
    assert run_cmd([str(mnai_bin), "hook", "--claude", "--full-mcp"], cwd=ws_c).returncode == 2

    # hook --reroute defaults to compact target (workspace_batch); --full-mcp opts into workspace_read
    h_pay = json.dumps({"cwd": str(ws_c), "tool_name": "Read", "tool_input": {"file_path": f"{ws_c}/redos.txt"}}).encode("utf-8")
    h_def = json.loads(run_cmd([str(mnai_bin), "hook", "--claude", "--reroute"], cwd=ws_c, stdin_data=h_pay).stdout.decode("utf-8"))
    assert "workspace_batch" in h_def["hookSpecificOutput"]["permissionDecisionReason"], h_def
    h_full = json.loads(run_cmd([str(mnai_bin), "hook", "--claude", "--reroute", "--full-mcp"], cwd=ws_c, stdin_data=h_pay).stdout.decode("utf-8"))
    assert "workspace_read" in h_full["hookSpecificOutput"]["permissionDecisionReason"], h_full

    return f"calc=ok redaction=ok diag_file_line=140vs266 soft_caps<=3584B compact_default_1_2=ok"


def check_26_v080_hardening(mnai_bin, ws):
    ws_h = ws / "v080_hard"
    ws_h.mkdir()

    def run_calc(spec):
        return run_cmd([str(mnai_bin), "calc", "--json", json.dumps(spec)], cwd=ws_h)

    # 1. Calc double-free / budget exhaustion across grep, extract, and where
    (ws_h / "budget.txt").write_text(
        "nomatch\nmatch_me\n" + (("a" * 2000) + "\n") * 30,
        encoding="utf-8",
    )
    rx_exp = ("a?" * 30) + ("a" * 30) + "b"
    for step in (
        {"grep": rx_exp},
        {"extract": rx_exp},
        {"where": f"extract(line, '{rx_exp}', 1) != null"},
    ):
        r_b = run_calc({"lines": "budget.txt", "steps": [step]})
        assert r_b.returncode == 0, (step, r_b.returncode, r_b.stderr)
        b_obj = json.loads(r_b.stdout.decode("utf-8"))
        assert b_obj.get("status") == "abstain", (step, b_obj)

    # 2. UTF-8 slicing & substr overflow
    (ws_h / "utf8.jsonl").write_text(json.dumps({"s": "a\u00e9b"}, ensure_ascii=False) + "\n", encoding="utf-8")
    r_u = run_calc({
        "rows": "utf8.jsonl",
        "steps": [{
            "map": {
                "sub_e": "substr('\u00e9', 0, 1)",
                "sl_e": "slice('a\u00e9b', 1, 2)",
                "idx_e": "s[1]",
                "sub_ovf": "substr('abc', 1, 9223372036854775807)",
            }
        }],
    })
    assert r_u.returncode == 0, r_u.stderr
    u_obj = json.loads(r_u.stdout.decode("utf-8"))
    assert u_obj["rows"] == [{
        "sub_e": "\u00e9",
        "sl_e": "\u00e9",
        "idx_e": "\u00e9",
        "sub_ovf": "bc",
    }], u_obj

    # 3. Mixed-type sort transitivity: null < bool < numeric < str
    mixed_vals = ["10a", 10, True, "9", None, False, 9223372036854775809]
    (ws_h / "mixed.jsonl").write_text(
        "".join(json.dumps({"v": v}) + "\n" for v in mixed_vals),
        encoding="utf-8",
    )
    r_ms = run_calc({"rows": "mixed.jsonl", "steps": [{"sort": "v"}]})
    assert r_ms.returncode == 0, r_ms.stderr
    ms_rows = json.loads(r_ms.stdout.decode("utf-8"))["rows"]
    expected_asc = [
        ("bool", False),
        ("bool", True),
        ("int", 10),
        ("int", 9223372036854775809),
        ("str", "10a"),
        ("str", "9"),
        ("NoneType", None),
    ]
    got_asc = [(type(r["v"]).__name__, r["v"]) for r in ms_rows]
    assert got_asc == expected_asc, got_asc
    r_msd = run_calc({"rows": "mixed.jsonl", "steps": [{"sort": "-v"}]})
    assert r_msd.returncode == 0, r_msd.stderr
    got_desc = [(type(r["v"]).__name__, r["v"]) for r in json.loads(r_msd.stdout.decode("utf-8"))["rows"]]
    assert got_desc == list(reversed(expected_asc[:-1])) + [("NoneType", None)], got_desc

    # 4. Exact 384-bit integer precision (JSON & CSV, terminal sum & group sum)
    (ws_h / "big.jsonl").write_text(
        '{"k":"a","v":9223372036854775809}\n{"k":"a","v":2}\n',
        encoding="utf-8",
    )
    (ws_h / "big.csv").write_text(
        "k,v\na,9223372036854775809\na,2\n",
        encoding="utf-8",
    )
    for fname in ("big.jsonl", "big.csv"):
        r_ts = run_calc({"rows": fname, "steps": [{"sum": "v"}]})
        assert r_ts.returncode == 0, (fname, r_ts.stderr)
        ts_raw = r_ts.stdout.decode("utf-8")
        assert "9223372036854775811" in ts_raw, (fname, ts_raw)
        assert json.loads(ts_raw)["value"] == 9223372036854775811
        r_gs = run_calc({"rows": fname, "steps": [{"group": "k", "aggs": ["sum(v) as total"]}]})
        assert r_gs.returncode == 0, (fname, r_gs.stderr)
        gs_raw = r_gs.stdout.decode("utf-8")
        assert "9223372036854775811" in gs_raw, (fname, gs_raw)
        assert json.loads(gs_raw)["rows"][0]["total"] == 9223372036854775811

    # 5. Fail-closed caps & ANSI-split redaction
    (ws_h / "longline.txt").write_text(("x" * 70000) + "\n", encoding="utf-8")
    r_ll = run_calc({"lines": "longline.txt", "steps": [{"count": True}]})
    assert r_ll.returncode == 0 and json.loads(r_ll.stdout.decode("utf-8")).get("status") == "abstain", r_ll.stdout

    cols66 = [f"c{i}" for i in range(66)]
    (ws_h / "wide.csv").write_text(
        ",".join(cols66) + "\n" + ",".join(str(i) for i in range(66)) + "\n",
        encoding="utf-8",
    )
    (ws_h / "wide.jsonl").write_text(
        json.dumps({f"c{i}": i for i in range(66)}) + "\n",
        encoding="utf-8",
    )
    for wf in ("wide.csv", "wide.jsonl"):
        r_w = run_calc({"rows": wf, "steps": [{"count": True}]})
        assert r_w.returncode == 0 and json.loads(r_w.stdout.decode("utf-8")).get("status") == "abstain", (wf, r_w.stdout)

    (ws_h / "nonobj.jsonl").write_text("[1, 2, 3]\n", encoding="utf-8")
    r_no = run_calc({"rows": "nonobj.jsonl", "steps": [{"count": True}]})
    assert r_no.returncode == 0 and json.loads(r_no.stdout.decode("utf-8")).get("status") == "abstain", r_no.stdout

    aggs17 = [f"sum(v) as s{i}" for i in range(17)]
    r_17 = run_calc({"rows": "big.jsonl", "steps": [{"group": "k", "aggs": aggs17}]})
    assert r_17.returncode == 2, (r_17.returncode, r_17.stdout, r_17.stderr)
    _, m17_by, _ = send_mcp(mnai_bin, ws_h, [
        {"jsonrpc": "2.0", "id": 1, "method": "tools/call", "params": {
            "name": "workspace_calc",
            "arguments": {"rows": "big.jsonl", "steps": [{"group": "k", "aggs": aggs17}]},
        }},
        {"jsonrpc": "2.0", "id": 2, "method": "tools/call", "params": {
            "name": "workspace_calc",
            "arguments": {"rows": "big.jsonl", "steps": [{"where": "true", "limit": 0}]},
        }},
        {"jsonrpc": "2.0", "id": 3, "method": "tools/call", "params": {
            "name": "workspace_calc",
            "arguments": {"rows": "big.jsonl", "steps": [{"sort": "a", "desc": True}]},
        }},
        {"jsonrpc": "2.0", "id": 4, "method": "tools/call", "params": {
            "name": "workspace_calc",
            "arguments": {"rows": "big.jsonl", "max_bytes": 100, "steps": [{"count": True}]},
        }},
        {"jsonrpc": "2.0", "id": 5, "method": "tools/call", "params": {
            "name": "workspace_search",
            "arguments": {"query": "x", "bogus_unknown_arg": True},
        }},
    ], extra_args=["--read-only", "--full-mcp"])
    for mid in (1, 2, 3, 4, 5):
        assert m17_by[mid]["error"]["code"] == -32602, (mid, m17_by[mid])
    valid_srch = m17_by[5]["error"]["data"]["valid"]
    assert "max_bytes" in valid_srch and "verbose" in valid_srch, m17_by[5]

    ansi_secret = "ghp_\x1b[0m1234567890abcdef1234567890"
    (ws_h / "ansi.csv").write_text(f'k,tok\na,"{ansi_secret}"\n', encoding="utf-8")
    (ws_h / "ansi.jsonl").write_text(json.dumps({"k": "a", "tok": ansi_secret}) + "\n", encoding="utf-8")
    for af in ("ansi.csv", "ansi.jsonl"):
        r_af = run_calc({"rows": af, "steps": [{"limit": 10}]})
        assert r_af.returncode == 0, (af, r_af.stderr)
        af_raw = r_af.stdout.decode("utf-8")
        af_obj = json.loads(af_raw)
        assert af_obj.get("redacted") is True, (af, af_obj)
        for frag in ("ghp_", "1234567890abcdef", "abcdef1234567890"):
            assert frag not in af_raw, (af, frag, af_raw)

    # 6. Strict step validation & new verbs
    for bad_step in ({"where": "true", "limit": 0}, {"sort": "a", "desc": True}):
        r_bs = run_calc({"rows": "big.jsonl", "steps": [bad_step]})
        assert r_bs.returncode == 2, (bad_step, r_bs.returncode, r_bs.stdout, r_bs.stderr)

    (ws_h / "verbs.jsonl").write_text(
        '{"a":1,"b":30,"opt":"x"}\n{"a":2,"b":10,"opt":null}\n{"a":3,"b":20,"opt":"z"}\n',
        encoding="utf-8",
    )
    r_der = run_calc({"rows": "verbs.jsonl", "steps": [{"derive": {"sum_ab": "a + b"}}, {"sort": "a"}]})
    assert r_der.returncode == 0, r_der.stderr
    assert json.loads(r_der.stdout.decode("utf-8"))["rows"] == [
        {"a": 1, "b": 30, "opt": "x", "sum_ab": 31},
        {"a": 2, "b": 10, "opt": None, "sum_ab": 12},
        {"a": 3, "b": 20, "opt": "z", "sum_ab": 23},
    ]
    r_top_d = run_calc({"rows": "verbs.jsonl", "steps": [{"top": 2, "by": "b"}]})
    assert r_top_d.returncode == 0, r_top_d.stderr
    assert [r["b"] for r in json.loads(r_top_d.stdout.decode("utf-8"))["rows"]] == [30, 20]
    r_top_a = run_calc({"rows": "verbs.jsonl", "steps": [{"top": 2, "by": "b", "asc": True}]})
    assert r_top_a.returncode == 0, r_top_a.stderr
    assert [r["b"] for r in json.loads(r_top_a.stdout.decode("utf-8"))["rows"]] == [10, 20]

    (ws_h / "pjson.txt").write_text('{"x":10,"y":"hi"}\n{"x":20,"y":"lo"}\n', encoding="utf-8")
    r_pj = run_calc({"lines": "pjson.txt", "steps": [{"parse_json": "line"}, {"sort": "x"}]})
    assert r_pj.returncode == 0, r_pj.stderr
    pj_rows = json.loads(r_pj.stdout.decode("utf-8"))["rows"]
    assert [(r["x"], r["y"]) for r in pj_rows] == [(10, "hi"), (20, "lo")], pj_rows

    (ws_h / "spl.txt").write_text("alpha,beta,gamma\n", encoding="utf-8")
    r_sp1 = run_calc({"lines": "spl.txt", "steps": [{"split": ",", "into": ["c1", "c2", "c3"]}]})
    assert r_sp1.returncode == 0, r_sp1.stderr
    sp1_r = json.loads(r_sp1.stdout.decode("utf-8"))["rows"][0]
    assert (sp1_r["c1"], sp1_r["c2"], sp1_r["c3"]) == ("alpha", "beta", "gamma"), sp1_r
    r_sp2 = run_calc({"lines": "spl.txt", "steps": [{"split": ","}]})
    assert r_sp2.returncode == 0, r_sp2.stderr
    sp2_r = json.loads(r_sp2.stdout.decode("utf-8"))["rows"][0]
    assert (sp2_r["f1"], sp2_r["f2"], sp2_r["f3"]) == ("alpha", "beta", "gamma"), sp2_r

    r_cnt_t = run_calc({"rows": "verbs.jsonl", "steps": [{"count": True}]})
    r_cnt_e = run_calc({"rows": "verbs.jsonl", "steps": [{"count": "opt"}]})
    assert r_cnt_t.returncode == 0 and json.loads(r_cnt_t.stdout.decode("utf-8"))["value"] == 3
    assert r_cnt_e.returncode == 0 and json.loads(r_cnt_e.stdout.decode("utf-8"))["value"] == 2

    (ws_h / "stats101.jsonl").write_text(
        "".join(f'{{"v":{i}}}\n' for i in range(101)),
        encoding="utf-8",
    )
    r_st = run_calc({"rows": "stats101.jsonl", "steps": [{"stats": "v"}]})
    assert r_st.returncode == 0, r_st.stderr
    st_obj = json.loads(r_st.stdout.decode("utf-8"))
    assert st_obj["median"] == 50 and st_obj["p95"] == 95 and st_obj["p99"] == 99, st_obj

    # 7. Expr & regex edge cases
    for bad_rx in (r"(a)\1", r"\x41"):
        r_brx = run_calc({"lines": "utf8.jsonl", "steps": [{"grep": bad_rx}]})
        assert r_brx.returncode == 2, (bad_rx, r_brx.returncode, r_brx.stderr)
    for bad_cap in ("(?<line>x)", "(?<a>x)(?<a>y)"):
        r_bc = run_calc({"lines": "utf8.jsonl", "steps": [{"extract": bad_cap}]})
        assert r_bc.returncode == 2, (bad_cap, r_bc.returncode, r_bc.stderr)

    r_ex = run_calc({
        "rows": "utf8.jsonl",
        "steps": [{
            "map": {
                "nplus": "null + 1",
                "rnd": "round(1.234, 2.0)",
                "ext_v": r'extract("k=42", "k=(?<v>\\d+)", "v")',
                "ext_oor": r'extract("k=42", "k=(\\d+)", 5)',
            }
        }],
    })
    assert r_ex.returncode == 0, r_ex.stderr
    ex_row = json.loads(r_ex.stdout.decode("utf-8"))["rows"][0]
    assert ex_row["nplus"] is None and ex_row["rnd"] == 1.23, ex_row
    assert ex_row["ext_v"] == "42" and ex_row["ext_oor"] is None, ex_row

    # 8. Terminal & single-row max_bytes enforcement + paths_from CSV auto-detect
    (ws_h / "longstr.jsonl").write_text(json.dumps({"s": "A" * 400}) + "\n", encoding="utf-8")
    r_tmax = run_calc({"rows": "longstr.jsonl", "max_bytes": 256, "steps": [{"max": "s"}]})
    assert r_tmax.returncode == 0, r_tmax.stderr
    tmax_raw = r_tmax.stdout.rstrip(b"\r\n")
    assert len(tmax_raw) <= 256 and json.loads(tmax_raw.decode("utf-8")).get("status") == "abstain", tmax_raw

    r_srow = run_calc({"rows": "longstr.jsonl", "max_bytes": 256, "steps": [{"limit": 10}]})
    assert r_srow.returncode == 0, r_srow.stderr
    srow_raw = r_srow.stdout.rstrip(b"\r\n")
    assert len(srow_raw) <= 256 and json.loads(srow_raw.decode("utf-8")).get("status") == "abstain", srow_raw

    one_csv = ws_h / "one_csv"
    one_csv.mkdir()
    (one_csv / "sales.csv").write_text("item,qty\npen,5\nbook,12\n", encoding="utf-8")
    sixty_dir = ws_h / "sixty"
    sixty_dir.mkdir()
    for i in range(60):
        (sixty_dir / f"f{i:02d}.txt").write_text(f"ok_{i}\n", encoding="utf-8")

    _, bp_by, _ = send_mcp(mnai_bin, ws_h, [
        {"jsonrpc": "2.0", "id": 1, "method": "tools/call", "params": {
            "name": "workspace_batch",
            "arguments": {"ops": [
                {"id": "ls", "op": "list", "path": "one_csv", "glob": "*.csv"},
                {"id": "tot", "op": "calc", "args": {"paths_from": "ls.files", "steps": [{"sum": "qty"}]}},
            ]},
        }},
        {"jsonrpc": "2.0", "id": 2, "method": "tools/call", "params": {
            "name": "workspace_batch",
            "arguments": {"ops": [
                {"id": "ls", "op": "list", "path": "sixty"},
                {"id": "rd", "op": "read", "paths_from": "ls.files"},
            ]},
        }},
    ], extra_args=["--read-only"])
    bp1 = {it["id"]: it for it in parse_mcp_payload(bp_by[1])["results"]}
    assert bp1["tot"]["status"] == "ALLOW" and bp1["tot"]["result"]["value"] == 17, bp1
    bp2 = {it["id"]: it for it in parse_mcp_payload(bp_by[2])["results"]}
    assert bp2["ls"]["status"] == "ALLOW" and bp2["rd"]["status"] == "ALLOW", bp2

    # 9. Non-calc v0.8.0 fixes: search oversized first hit, list cursor pagination, bounds, diagnostics
    (ws_h / "ov_search.txt").write_text(
        "NEEDLE " + ("x" * 300) + "\nNEEDLE second_hit\nNEEDLE third_hit\n",
        encoding="utf-8",
    )
    r_sp1 = run_cmd([str(mnai_bin), "search", "NEEDLE", "ov_search.txt", "--compact", "--max-bytes", "256"], cwd=ws_h)
    assert r_sp1.returncode == 0, r_sp1.stderr
    sp1 = json.loads(r_sp1.stdout.decode("utf-8"))
    assert sp1["count"] == 1 and sp1["has_more"] is True and sp1.get("next_cursor"), sp1
    r_sp2 = run_cmd([str(mnai_bin), "search", "NEEDLE", "ov_search.txt", "--compact", "--max-bytes", "256", "--cursor", sp1["next_cursor"]], cwd=ws_h)
    assert r_sp2.returncode == 0, r_sp2.stderr
    sp2_txt = r_sp2.stdout.decode("utf-8")
    sp2 = json.loads(sp2_txt)
    assert sp2["count"] >= 1 and ("second_hit" in sp2_txt or "third_hit" in sp2_txt), sp2

    # List cursor pagination: empty dir, single oversized entry, multipage Unicode, stale snapshot
    empty_d = ws_h / "empty_d"
    empty_d.mkdir()
    le = json.loads(run_cmd([str(mnai_bin), "list", "empty_d"], cwd=ws_h).stdout.decode("utf-8"))
    assert le["count"] == 0 and le["entries"] == [] and le["has_more"] is False and le["complete"] is True, le

    big_name_d = ws_h / "big_name_d"
    big_name_d.mkdir()
    long_fname = ("n" * 180) + ".txt"
    (big_name_d / long_fname).write_text("hi\n", encoding="utf-8")
    r_bn = run_cmd([str(mnai_bin), "list", "big_name_d", "--max-bytes", "256"], cwd=ws_h)
    assert r_bn.returncode == 0, r_bn.stderr
    lbn = json.loads(r_bn.stdout.decode("utf-8"))
    assert lbn["count"] == 1 and lbn["entries"][0]["path"].endswith(long_fname) and lbn["has_more"] is False, lbn

    uni_d = ws_h / "uni_d"
    uni_d.mkdir()
    for i in range(25):
        (uni_d / f"f_{i:02d}_caf\u00e9_\u65e5\u672c\u8a9e_\u03c0.txt").write_text(f"{i}\n", encoding="utf-8")
    full_r = run_cmd([str(mnai_bin), "list", "uni_d", "--max-bytes", "65536"], cwd=ws_h)
    assert full_r.returncode == 0, full_r.stderr
    full_paths = [e["path"] for e in json.loads(full_r.stdout.decode("utf-8"))["entries"]]
    assert len(full_paths) == 25

    paged_paths = []
    paged_wire_chunks = []
    first_cursor = None
    cur = None
    while True:
        cmd = [str(mnai_bin), "list", "uni_d", "--max-bytes", "512"]
        if cur:
            cmd += ["--cursor", cur]
        pr = run_cmd(cmd, cwd=ws_h)
        assert pr.returncode == 0, pr.stderr
        paged_wire_chunks.append(pr.stdout)
        po = json.loads(pr.stdout.decode("utf-8"))
        if len(po["entries"]) > 1:
            assert len(pr.stdout.rstrip(b"\r\n")) <= 512, (len(pr.stdout.rstrip(b"\r\n")), pr.stdout)
        paged_paths.extend(e["path"] for e in po["entries"])
        if po.get("has_more"):
            cur = po["next_cursor"]
            if first_cursor is None:
                first_cursor = cur
        else:
            break
    assert first_cursor is not None and len(paged_wire_chunks) >= 2
    assert paged_paths == full_paths, (len(paged_paths), len(full_paths))
    all_wire = b"".join(paged_wire_chunks)
    for p in full_paths:
        assert p.encode("utf-8") in all_wire, p

    # Mutate snapshot and verify stale cursor fails closed (rc == 2)
    (uni_d / "z_added_after_cursor.txt").write_text("new\n", encoding="utf-8")
    r_stale = run_cmd([str(mnai_bin), "list", "uni_d", "--max-bytes", "512", "--cursor", first_cursor], cwd=ws_h)
    assert r_stale.returncode == 2, (r_stale.returncode, r_stale.stdout, r_stale.stderr)

    # Bound rejections & flag mutual exclusion
    assert run_cmd([str(mnai_bin), "list", "uni_d", "--max-bytes", "100"], cwd=ws_h).returncode == 2
    assert run_cmd([str(mnai_bin), "search", "NEEDLE", "ov_search.txt", "--max-bytes", "100"], cwd=ws_h).returncode == 2
    assert run_calc({"lines": "utf8.jsonl", "max_bytes": 100, "steps": [{"count": True}]}).returncode == 2
    assert run_cmd([str(mnai_bin), "read", "utf8.jsonl", "--max-bytes", "70000"], cwd=ws_h).returncode == 2
    assert run_cmd([str(mnai_bin), "mcp-tools", "--compact-mcp", "--full-mcp"], cwd=ws_h).returncode == 2

    # Diagnostics: locationless LINK + collect2 under (build), fatal_error severity & file_line upgrade
    (ws_h / "diag_link.log").write_text(
        "LINK : fatal error LNK1104: cannot open file 'foo.lib'\n",
        encoding="utf-8",
    )
    (ws_h / "diag_ld.log").write_text(
        "collect2: error: ld returned 1 exit status\n",
        encoding="utf-8",
    )
    (ws_h / "diag_mix.log").write_text(
        "LINK : fatal error LNK1104: cannot open file 'foo.lib'\n"
        "collect2: error: ld returned 1 exit status\n"
        "src/a.c:10:5: error: normal error\n"
        "src/a.c:10:12: fatal error: missing.h: No such file or directory\n",
        encoding="utf-8",
    )
    d_link = json.loads(run_cmd([str(mnai_bin), "diagnostics", "diag_link.log"], cwd=ws_h).stdout.decode("utf-8"))
    assert d_link["fatal_error_count"] == 1 and "(build)" in d_link["groups"][0]["sample_locations"] and d_link["groups"][0]["severity"] == "fatal_error", d_link
    d_ld = json.loads(run_cmd([str(mnai_bin), "diagnostics", "diag_ld.log"], cwd=ws_h).stdout.decode("utf-8"))
    assert d_ld["error_count"] == 1 and "(build)" in d_ld["groups"][0]["sample_locations"], d_ld
    d_mix = json.loads(run_cmd([str(mnai_bin), "diagnostics", "diag_mix.log", "--group-by", "file_line"], cwd=ws_h).stdout.decode("utf-8"))
    by_fl = {(g["path"], g.get("line", 0)): g for g in d_mix["groups"]}
    assert by_fl[("src/a.c", 10)]["severity"] == "fatal_error" and by_fl[("src/a.c", 10)]["count"] == 2, d_mix
    assert by_fl[("(build)", 0)]["severity"] == "fatal_error" and by_fl[("(build)", 0)]["count"] == 2, d_mix

    # 10. Round 1 audit regressions (R1-P0-1..P0-3, R1-P1-1..P1-11)
    # R1-P0-1: capture-name UAF — both CLI and MCP return clean error naming bad capture
    for bad_cap, expect_tok in (
        ("(?<line>x)", "line"),
        ("(?<line_no>x)", "line_no"),
        ("(?<dup>x)(?<dup>y)", "INVALID_REGEX"),
    ):
        r_bc1 = run_calc({"lines": "utf8.jsonl", "steps": [{"extract": bad_cap}]})
        assert r_bc1.returncode == 2, (bad_cap, r_bc1.returncode, r_bc1.stderr)
        bc1_msg = (r_bc1.stderr + r_bc1.stdout).decode("utf-8", errors="replace")
        assert expect_tok in bc1_msg or "dup" in bc1_msg, (bad_cap, expect_tok, bc1_msg)
    _, r1p01_by, _ = send_mcp(mnai_bin, ws_h, [
        {"jsonrpc": "2.0", "id": 1, "method": "tools/call", "params": {
            "name": "workspace_calc",
            "arguments": {"lines": "utf8.jsonl", "steps": [{"extract": "(?<line>x)"}]},
        }},
        {"jsonrpc": "2.0", "id": 2, "method": "tools/call", "params": {
            "name": "workspace_calc",
            "arguments": {"lines": "utf8.jsonl", "steps": [{"extract": "(?<line_no>x)"}]},
        }},
        {"jsonrpc": "2.0", "id": 3, "method": "tools/call", "params": {
            "name": "workspace_calc",
            "arguments": {"lines": "utf8.jsonl", "steps": [{"extract": "(?<dup>x)(?<dup>y)"}]},
        }},
    ], extra_args=["--read-only", "--full-mcp"])
    for mid, expect_tok in ((1, "line"), (2, "line_no"), (3, "INVALID_REGEX")):
        assert r1p01_by[mid]["error"]["code"] == -32602, (mid, r1p01_by[mid])
        err_dump = json.dumps(r1p01_by[mid]["error"])
        assert expect_tok in err_dump or (mid == 3 and "dup" in err_dump), (mid, expect_tok, r1p01_by[mid])

    # R1-P0-2: nested JSON ANSI-strip before PEM/secret redaction & serialization
    tok_pfx = "gh" + "p_"
    tok_a = "9876543210fedcba"
    tok_b = "fedcba9876543210"
    ansi_tok_r1 = tok_pfx + "\x1b[0m" + tok_a + tok_b
    pem_beg = "-----BEG" + "IN PRIVATE KEY-----"
    pem_end = "-----EN" + "D PRIVATE KEY-----"
    pem_secret_1 = "MIIEvQIBADANBgkqhkiG9w0BAQEFAASCBKcw"
    ansi_pem_r1 = "-----BEG\x1b[31m" + "IN PRIVATE KEY-----\n" + pem_secret_1 + "\n" + pem_end
    (ws_h / "nested_ansi.jsonl").write_text(
        json.dumps({"meta": {"tok": ansi_tok_r1}}) + "\n"
        + json.dumps({"arr": [ansi_tok_r1, ansi_pem_r1]}) + "\n",
        encoding="utf-8",
    )
    r_na = run_calc({"rows": "nested_ansi.jsonl", "steps": [{"limit": 10}]})
    assert r_na.returncode == 0, r_na.stderr
    na_raw = r_na.stdout.decode("utf-8")
    assert json.loads(na_raw).get("redacted") is True, na_raw
    for frag in (tok_pfx, tok_a, tok_b, pem_secret_1):
        assert frag not in na_raw, (frag, na_raw)

    # R1-P0-3: CSV multi-cell & cross-row PEM bypass
    pem_secret_cell = "SECRETCELLPAYLOAD998877665544332211"
    pem_secret_row = "SECRETROWPAYLOAD112233445566778899"
    (ws_h / "csv_pem_cell.csv").write_text(
        f'c0,c1\n"{pem_beg}\nFIRSTCELLLINE","{pem_secret_cell}\n{pem_end}"\n',
        encoding="utf-8",
    )
    (ws_h / "csv_pem_row.csv").write_text(
        f'c0,c1\n"{pem_beg}\nFIRSTROWLINE",ok1\n"{pem_secret_row}","{pem_end}"\n',
        encoding="utf-8",
    )
    for cf, secret_frag in (("csv_pem_cell.csv", pem_secret_cell), ("csv_pem_row.csv", pem_secret_row)):
        r_cp = run_calc({"rows": cf, "steps": [{"limit": 10}]})
        assert r_cp.returncode == 0, (cf, r_cp.stderr)
        cp_raw = r_cp.stdout.decode("utf-8")
        assert json.loads(cp_raw).get("redacted") is True, (cf, cp_raw)
        assert secret_frag not in cp_raw, (cf, secret_frag, cp_raw)

    # R1-P1-1: Full 384-bit decimal literals round-trip & overflow rejection
    i384_p95 = 10**95
    i384_max = (1 << 383) - 1
    i384_min = -((1 << 383) - 1)
    i384_ovf_pos = 1 << 383
    i384_ovf_neg = -(1 << 383)
    (ws_h / "i384_ok.jsonl").write_text(
        f'{{"p95":{i384_p95},"mx":{i384_max},"mn":{i384_min}}}\n',
        encoding="utf-8",
    )
    (ws_h / "i384_ok.csv").write_text(
        f"p95,mx,mn\n{i384_p95},{i384_max},{i384_min}\n",
        encoding="utf-8",
    )
    for fname in ("i384_ok.jsonl", "i384_ok.csv"):
        r_i3 = run_calc({"rows": fname, "steps": [{"limit": 10}]})
        assert r_i3.returncode == 0, (fname, r_i3.stderr)
        i3_raw = r_i3.stdout.decode("utf-8")
        for s_val in (str(i384_p95), str(i384_max), str(i384_min)):
            assert s_val in i3_raw, (fname, s_val, i3_raw)
        i3_row = json.loads(i3_raw)["rows"][0]
        assert i3_row == {"p95": i384_p95, "mx": i384_max, "mn": i384_min}, (fname, i3_row)
    r_i3e = run_calc({
        "rows": "utf8.jsonl",
        "steps": [{
            "map": {
                "p95": str(i384_p95),
                "mx": f"+{i384_max}",
                "mn": str(i384_min),
            }
        }],
    })
    assert r_i3e.returncode == 0, r_i3e.stderr
    i3e_raw = r_i3e.stdout.decode("utf-8")
    for s_val in (str(i384_p95), str(i384_max), str(i384_min)):
        assert s_val in i3e_raw, (s_val, i3e_raw)
    assert json.loads(i3e_raw)["rows"][0] == {"p95": i384_p95, "mx": i384_max, "mn": i384_min}
    for bad_lit in (str(i384_ovf_pos), str(i384_ovf_neg)):
        r_ovf = run_calc({"rows": "utf8.jsonl", "steps": [{"map": {"x": bad_lit}}]})
        assert r_ovf.returncode == 2, (bad_lit, r_ovf.returncode, r_ovf.stdout, r_ovf.stderr)
    for idx_ovf, bad_lit in enumerate((str(i384_ovf_pos), str(i384_ovf_neg))):
        jf = f"i384_ovf_{idx_ovf}.jsonl"
        (ws_h / jf).write_text(f'{{"x":{bad_lit}}}\n', encoding="utf-8")
        r_jovf = run_calc({"rows": jf, "steps": [{"limit": 10}]})
        if r_jovf.returncode == 0:
            jo = json.loads(r_jovf.stdout.decode("utf-8"))
            assert jo.get("status") == "abstain" or (
                isinstance(jo["rows"][0]["x"], str) and jo["rows"][0]["x"] == bad_lit
            ), (jf, jo)
        else:
            assert r_jovf.returncode == 2, (jf, r_jovf.returncode, r_jovf.stdout, r_jovf.stderr)

    # R1-P1-2: Exact 384-bit *, //, % + float % null
    r_arith = run_calc({
        "rows": "utf8.jsonl",
        "steps": [{
            "map": {
                "m1": "9223372036854775809 % 2",
                "m2": "18446744073709551617 % 10",
                "mul1": "9223372036854775807 * 3",
                "mul2": "4294967296 * 4294967296",
                "div1": "18446744073709551616 // 2",
                "div2": "-9223372036854775808 // -1",
                "fmod": "1e20 % 7",
            }
        }],
    })
    assert r_arith.returncode == 0, r_arith.stderr
    ar_raw = r_arith.stdout.decode("utf-8")
    for exact_s in ("27670116110564327421", "18446744073709551616", "9223372036854775808"):
        assert exact_s in ar_raw, (exact_s, ar_raw)
    assert "e+" not in ar_raw and "E+" not in ar_raw, ar_raw
    ar_row = json.loads(ar_raw)["rows"][0]
    assert ar_row == {
        "m1": 1,
        "m2": 7,
        "mul1": 27670116110564327421,
        "mul2": 18446744073709551616,
        "div1": 9223372036854775808,
        "div2": 9223372036854775808,
        "fmod": None,
    }, ar_row

    # R1-P1-3: Exact 384-bit integral R-7 percentile (singleton 2**200 + 1)
    p200_val = (1 << 200) + 1
    (ws_h / "p200.jsonl").write_text(f'{{"v":{p200_val}}}\n', encoding="utf-8")
    r_p200 = run_calc({"rows": "p200.jsonl", "steps": [{"stats": "v"}]})
    assert r_p200.returncode == 0, r_p200.stderr
    p200_raw = r_p200.stdout.decode("utf-8")
    assert str(p200_val) in p200_raw, p200_raw
    assert json.loads(p200_raw)["median"] == p200_val, p200_raw

    # R1-P1-4: Unified == / < / distinct
    r_cmp = run_calc({
        "rows": "utf8.jsonl",
        "steps": [{
            "map": {
                "eq_ns": "1 == '1'",
                "lt_ns": "1 < '1'",
                "eq_if": "1 == 1.0",
            }
        }],
    })
    assert r_cmp.returncode == 0, r_cmp.stderr
    cmp_row = json.loads(r_cmp.stdout.decode("utf-8"))["rows"][0]
    assert cmp_row == {"eq_ns": False, "lt_ns": True, "eq_if": True}, cmp_row
    (ws_h / "dist_num.jsonl").write_text('{"v":1}\n{"v":1.0}\n', encoding="utf-8")
    r_dn = run_calc({"rows": "dist_num.jsonl", "steps": [{"distinct": "v"}]})
    assert r_dn.returncode == 0, r_dn.stderr
    dn_obj = json.loads(r_dn.stdout.decode("utf-8"))
    dn_vals = dn_obj.get("values", dn_obj.get("rows"))
    assert dn_vals == [1], dn_obj

    # R1-P1-5: slice index validity
    r_slv = run_calc({
        "rows": "utf8.jsonl",
        "steps": [{
            "map": {
                "sl_f1": "slice('abc', float(1))",
                "sl_f15": "slice('abc', 1.5)",
            }
        }],
    })
    assert r_slv.returncode == 0, r_slv.stderr
    slv_row = json.loads(r_slv.stdout.decode("utf-8"))["rows"][0]
    assert slv_row == {"sl_f1": "bc", "sl_f15": None}, slv_row

    # R1-P1-6 / R1-P1-8 / R1-P1-9: 65th field abstain, 160B map key reject, group collision reject, >65536B derive abstain
    row64 = {"line": "x=1"}
    for i in range(1, 64):
        row64[f"c{i}"] = i
    (ws_h / "wide64.jsonl").write_text(json.dumps(row64) + "\n", encoding="utf-8")
    r_w65 = run_calc({"rows": "wide64.jsonl", "steps": [{"extract": r"x=(?<extra>\d+)"}]})
    assert r_w65.returncode == 0 and json.loads(r_w65.stdout.decode("utf-8")).get("status") == "abstain", r_w65.stdout

    r_k160 = run_calc({"rows": "utf8.jsonl", "steps": [{"map": {"k" * 160: "1"}}]})
    assert r_k160.returncode == 2, (r_k160.returncode, r_k160.stdout, r_k160.stderr)

    for grp_step in (
        {"group": "k", "aggs": ["count as k"]},
        {"group": "k", "aggs": ["sum(v) as k"]},
    ):
        r_gc = run_calc({"rows": "big.jsonl", "steps": [grp_step]})
        assert r_gc.returncode == 2, (grp_step, r_gc.returncode, r_gc.stdout, r_gc.stderr)

    (ws_h / "bigstr.jsonl").write_text(json.dumps({"s": "A" * 40000}) + "\n", encoding="utf-8")
    r_ds = run_calc({"rows": "bigstr.jsonl", "steps": [{"derive": {"big": "s + s"}}]})
    assert r_ds.returncode == 0 and json.loads(r_ds.stdout.decode("utf-8")).get("status") == "abstain", r_ds.stdout

    # R1-P1-10: default-cap list --verbose <= 3584 wire bytes
    r_lv = run_cmd([str(mnai_bin), "list", "sixty", "--verbose"], cwd=ws_h)
    assert r_lv.returncode == 0, r_lv.stderr
    assert len(r_lv.stdout.rstrip(b"\r\n")) <= 3584, len(r_lv.stdout.rstrip(b"\r\n"))

    # R1-P1-11: diagnostics Apple/GNU ld: forms
    (ws_h / "diag_ld_forms.log").write_text(
        "ld: undefined symbol: _missing_hook\n"
        "ld: cannot find -lfoo\n",
        encoding="utf-8",
    )
    r_dlf = run_cmd([str(mnai_bin), "diagnostics", "diag_ld_forms.log"], cwd=ws_h)
    assert r_dlf.returncode == 0, r_dlf.stderr
    dlf = json.loads(r_dlf.stdout.decode("utf-8"))
    assert dlf["error_count"] == 2 and all("(build)" in g["sample_locations"] for g in dlf["groups"]), dlf

    # R2-P0-1: Non-CSI ANSI escapes (OSC, charset, 2-byte ESC) stripped recursively in nested JSON
    r2_tok_pfx = "gh" + "p_"
    r2_tok_body = "A" * 36
    r2_pem_secret = "R2_NESTED_PEM_SECRET_42"
    r2_pem_beg = "-----BEG" + "\x1b(B" + "IN PRI" + "\x1b7" + "VATE KEY-----"
    r2_pem_end = "-----E" + "ND PRI" + "VATE KEY-----"
    r2_nested_obj = {
        "outer": {
            "items": [
                {"tok": "\x1b]0;title\x07" + r2_tok_pfx + "\x1b]0;x\x07" + r2_tok_body},
                {"pem": f"{r2_pem_beg}\n{r2_pem_secret}\n{r2_pem_end}"},
                "\x1b(Bclean\x1b7",
            ]
        }
    }
    (ws_h / "r2_ansi_nested.jsonl").write_text(json.dumps(r2_nested_obj) + "\n", encoding="utf-8")
    r_r2_ansi = run_calc({"rows": "r2_ansi_nested.jsonl", "steps": [{"limit": 10}]})
    assert r_r2_ansi.returncode == 0, r_r2_ansi.stderr
    r2_ansi_raw = r_r2_ansi.stdout.decode("utf-8")
    assert "\x1b" not in r2_ansi_raw and "\\u001b" not in r2_ansi_raw and "\\u001B" not in r2_ansi_raw, r2_ansi_raw
    assert r2_tok_body not in r2_ansi_raw and (r2_tok_pfx + r2_tok_body) not in r2_ansi_raw, r2_ansi_raw
    assert r2_pem_secret not in r2_ansi_raw, r2_ansi_raw
    assert json.loads(r2_ansi_raw).get("redacted") is True, r2_ansi_raw

    # R2-P1-1: Symmetric 384-bit literal boundary -(2**383) rejected in JSON & calc; +/-(2**383 - 1) exact
    r2_neg_oob = -(1 << 383)
    (ws_h / "r2_neg_oob.jsonl").write_text(f'{{"v":{r2_neg_oob}}}\n', encoding="utf-8")
    r_r2_joob = run_calc({"rows": "r2_neg_oob.jsonl", "steps": [{"limit": 10}]})
    if r_r2_joob.returncode == 0:
        r2_jo = json.loads(r_r2_joob.stdout.decode("utf-8"))
        assert r2_jo.get("status") == "abstain" or (
            isinstance(r2_jo["rows"][0]["v"], str) and r2_jo["rows"][0]["v"] == str(r2_neg_oob)
        ), r2_jo
    else:
        assert r_r2_joob.returncode == 2, (r_r2_joob.returncode, r_r2_joob.stdout, r_r2_joob.stderr)
    r_r2_eoob = run_calc({"rows": "utf8.jsonl", "steps": [{"map": {"v": str(r2_neg_oob)}}]})
    assert r_r2_eoob.returncode != 0, (r_r2_eoob.returncode, r_r2_eoob.stdout, r_r2_eoob.stderr)
    (ws_h / "r2_i384_sym.jsonl").write_text(f'{{"lo":{i384_min},"hi":{i384_max}}}\n', encoding="utf-8")
    r_r2_jsym = run_calc({"rows": "r2_i384_sym.jsonl", "steps": [{"limit": 10}]})
    assert r_r2_jsym.returncode == 0, r_r2_jsym.stderr
    jsym_row = json.loads(r_r2_jsym.stdout.decode("utf-8"))["rows"][0]
    assert type(jsym_row["lo"]) is int and jsym_row["lo"] == i384_min, jsym_row
    assert type(jsym_row["hi"]) is int and jsym_row["hi"] == i384_max, jsym_row
    r_r2_esym = run_calc({"rows": "utf8.jsonl", "steps": [{"map": {"lo": str(i384_min), "hi": f"+{i384_max}"}}]})
    assert r_r2_esym.returncode == 0, r_r2_esym.stderr
    esym_row = json.loads(r_r2_esym.stdout.decode("utf-8"))["rows"][0]
    assert type(esym_row["lo"]) is int and esym_row["lo"] == i384_min, esym_row
    assert type(esym_row["hi"]) is int and esym_row["hi"] == i384_max, esym_row

    # R2-P1-2: Overflow-free exact 384-bit R-7 percentiles near +/-2**380
    r2_p380_pos = (1 << 380) + 3
    r2_p380_neg = -((1 << 380) + 3)
    (ws_h / "r2_p380_pos.jsonl").write_text(
        f'{{"v":{(1 << 380) + 2}}}\n{{"v":{(1 << 380) + 4}}}\n', encoding="utf-8"
    )
    (ws_h / "r2_p380_neg.jsonl").write_text(
        f'{{"v":{-((1 << 380) + 4)}}}\n{{"v":{-((1 << 380) + 2)}}}\n', encoding="utf-8"
    )
    for pf, exp_med in (("r2_p380_pos.jsonl", r2_p380_pos), ("r2_p380_neg.jsonl", r2_p380_neg)):
        r_p380 = run_calc({"rows": pf, "steps": [{"stats": "v"}]})
        assert r_p380.returncode == 0, (pf, r_p380.stderr)
        p380_raw = r_p380.stdout.decode("utf-8")
        assert str(exp_med) in p380_raw, (pf, exp_med, p380_raw)
        p380_med = json.loads(p380_raw)["median"]
        assert type(p380_med) is int and p380_med == exp_med, (pf, p380_med, p380_raw)

    # R2-P1-3: Unified null comparison consistency
    r_ncmp = run_calc({
        "rows": "utf8.jsonl",
        "steps": [{
            "map": {
                "eq": "null == null",
                "le": "null <= null",
                "ge": "null >= null",
                "lt": "null < null",
                "gt": "null > null",
                "lt_f": "null < false",
            }
        }],
    })
    assert r_ncmp.returncode == 0, r_ncmp.stderr
    ncmp_row = json.loads(r_ncmp.stdout.decode("utf-8"))["rows"][0]
    assert ncmp_row == {
        "eq": True,
        "le": True,
        "ge": True,
        "lt": False,
        "gt": False,
        "lt_f": True,
    }, ncmp_row

    # R2-P1-5: list exact max_bytes boundary (compact & verbose) + incomplete last-page cap
    r2_lok = ws_h / "r2_list_ok"
    r2_lok.mkdir()
    for i in range(5):
        (r2_lok / (f"r2_exact_cap_entry_file_{i:02d}_" + "x" * 40 + ".txt")).write_text(f"v{i}\n", encoding="utf-8")
    for extra_flags in ([], ["--verbose"]):
        r_full = run_cmd([str(mnai_bin), "list", "r2_list_ok"] + extra_flags, cwd=ws_h)
        assert r_full.returncode == 0, (extra_flags, r_full.stderr)
        full_wire = r_full.stdout.rstrip(b"\r\n")
        full_obj = json.loads(full_wire.decode("utf-8"))
        assert full_obj["has_more"] is False and len(full_obj["entries"]) == 5, (extra_flags, full_obj)
        L = len(full_wire)
        assert L > 256, (extra_flags, L)
        r_eq = run_cmd([str(mnai_bin), "list", "r2_list_ok", "--max-bytes", str(L)] + extra_flags, cwd=ws_h)
        assert r_eq.returncode == 0, (extra_flags, r_eq.stderr)
        eq_wire = r_eq.stdout.rstrip(b"\r\n")
        eq_obj = json.loads(eq_wire.decode("utf-8"))
        assert eq_obj["has_more"] is False and len(eq_obj["entries"]) == 5 and len(eq_wire) == L, (
            extra_flags, L, len(eq_wire), eq_obj,
        )
        r_lt = run_cmd([str(mnai_bin), "list", "r2_list_ok", "--max-bytes", str(L - 1)] + extra_flags, cwd=ws_h)
        assert r_lt.returncode == 0, (extra_flags, r_lt.stderr)
        lt_wire = r_lt.stdout.rstrip(b"\r\n")
        lt_obj = json.loads(lt_wire.decode("utf-8"))
        assert lt_obj["has_more"] is True and len(lt_wire) <= L - 1, (extra_flags, L - 1, len(lt_wire), lt_obj)

    r2_linc = ws_h / "r2_list_inc"
    r2_linc.mkdir()
    for i in range(2):
        (r2_linc / (f"r2_inc_normal_file_{i}_" + "a" * 90 + ".txt")).write_text("ok\n", encoding="utf-8")
    for i in range(3):
        (r2_linc / f"r2_inc_sym_{i}.lnk").symlink_to(ws_h.parent / f"r2_outside_missing_{i}.txt")
    for extra_flags in ([], ["--verbose"]):
        r_inc = run_cmd([str(mnai_bin), "list", "r2_list_inc"] + extra_flags, cwd=ws_h)
        assert r_inc.returncode == 0, (extra_flags, r_inc.stderr)
        inc_wire = r_inc.stdout.rstrip(b"\r\n")
        inc_obj = json.loads(inc_wire.decode("utf-8"))
        assert inc_obj.get("unavailable_entries") == 3 and inc_obj.get("complete") is False, (extra_flags, inc_obj)
        assert inc_obj.get("has_more") is False and len(inc_obj["entries"]) == 2, (extra_flags, inc_obj)
        M = len(inc_wire)
        assert M - 2 >= 256, (extra_flags, M)
        for cap in (M - 1, M - 2):
            r_cap = run_cmd([str(mnai_bin), "list", "r2_list_inc", "--max-bytes", str(cap)] + extra_flags, cwd=ws_h)
            assert r_cap.returncode == 0, (extra_flags, cap, r_cap.stderr)
            cap_wire = r_cap.stdout.rstrip(b"\r\n")
            cap_obj = json.loads(cap_wire.decode("utf-8"))
            assert not (len(cap_obj["entries"]) > 1 and len(cap_wire) > cap), (
                extra_flags, cap, len(cap_wire), cap_obj,
            )

    # R2-P1-6: Prefix-free whole-row distinct
    (ws_h / "r2_dist_pf.jsonl").write_text('{"a":"x=N:1"}\n{"a=S:5:x":1}\n', encoding="utf-8")
    r_dpf = run_calc({"rows": "r2_dist_pf.jsonl", "steps": [{"distinct": True}]})
    assert r_dpf.returncode == 0, r_dpf.stderr
    dpf = json.loads(r_dpf.stdout.decode("utf-8"))
    assert dpf["count"] == 2 and dpf["rows"] == [{"a": "x=N:1"}, {"a=S:5:x": 1}], dpf

    # R2-P1-7: Empty JSON property name {"":1} in parse_json and JSONL
    (ws_h / "r2_empty_key.jsonl").write_text('{"":1}\n', encoding="utf-8")
    (ws_h / "r2_empty_key.txt").write_text('{"":1}\n', encoding="utf-8")
    r_ek_j = run_calc({"rows": "r2_empty_key.jsonl", "steps": [{"limit": 10}]})
    assert r_ek_j.returncode == 0, r_ek_j.stderr
    ek_j = json.loads(r_ek_j.stdout.decode("utf-8"))
    assert ek_j.get("status") == "ok" and ek_j.get("rows") == [{"": 1}], ek_j
    r_ek_p = run_calc({"lines": "r2_empty_key.txt", "steps": [{"parse_json": "line"}]})
    assert r_ek_p.returncode == 0, r_ek_p.stderr
    ek_p = json.loads(r_ek_p.stdout.decode("utf-8"))
    assert ek_p.get("status") == "ok" and len(ek_p.get("rows", [])) == 1 and ek_p["rows"][0].get("") == 1, ek_p

    return "budget_abstain=ok utf8_sort_i384=ok caps_ansi=ok verbs_expr=ok batch_list_search_diag=ok r1_audit=ok r2_audit=ok"


def main():
    t_start = time.perf_counter()
    with tempfile.TemporaryDirectory(prefix="mt-") as tmp:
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
            ("04_stage_multihunk_diff_and_checkpoint", check_04_stage_multihunk_diff_and_checkpoint),
            ("05_streaming_16mib_and_search_modes", check_05_streaming_16mib_and_search_modes),
            ("06_security_boundaries", lambda b, w: check_06_security_boundaries(b, w, outside_file)),
            ("07_structured_query_engine", check_07_structured_query_engine),
            ("08_diagnostics_and_sanitizer_reducers", check_08_diagnostics_and_sanitizer_reducers),
            ("09_mcp_serve_jsonrpc", check_09_mcp_serve_jsonrpc),
            ("10_v050_mixed_batch_deny_and_zero_oracle", check_10_v050_mixed_batch_deny_and_zero_oracle),
            ("11_v050_search_v2_regex_glob_list_and_diag_text", check_11_v050_search_v2_regex_glob_list_and_diag_text),
            ("12_v050_query_v2_typed_aggs_order_and_paired_oracle", check_12_v050_query_v2_typed_aggs_order_and_paired_oracle),
            ("13_v050_multifile_stage_batch_diff_apply_discard", check_13_v050_multifile_stage_batch_diff_apply_discard),
            ("14_v050_cli_hook_claude_agy_and_repairable_errors", check_14_v050_cli_hook_claude_agy_and_repairable_errors),
            ("15_v050_c17_apply_rollback_umask_and_stage_integrity", check_15_v050_c17_apply_rollback_umask_and_stage_integrity),
            ("16_v050_c17_open_pem_and_sha256_oracles", check_16_v050_c17_open_pem_and_sha256_oracles),
            ("17_v050_c17_hook_complete_hardening", check_17_v050_c17_hook_complete_hardening),
            ("18_v050_c17_query_topk_ub_i64_and_combined_sort", check_18_v050_c17_query_topk_ub_i64_and_combined_sort),
            ("19_v050_c17_batch_policy_regex_utf8_diag_and_cli_only_mcp", check_19_v050_c17_batch_policy_regex_utf8_diag_and_cli_only_mcp),
            ("20_v050_c17_fix_round2_closures", check_20_v050_c17_fix_round2_closures),
            ("21_v060_batch_compound_stage_and_compact_mcp", check_21_v060_batch_compound_stage_and_compact_mcp),
            ("22_v060_unicode_casefold_and_apple_fgetpath", check_22_v060_unicode_casefold_and_apple_fgetpath),
            ("23_v061_precision_recover_i128", check_23_v061_precision_recover_i128),
            ("24_v070_diag_loc_query_stats", check_24_v070_diag_loc_query_stats),
            ("25_v080_calc_slim_compact_default", check_25_v080_calc_slim_compact_default),
            ("26_v080_hardening", check_26_v080_hardening),
        ]
        for idx, (name, fn) in enumerate(cases, start=2):
            ws = root / f"w{idx:02d}"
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
