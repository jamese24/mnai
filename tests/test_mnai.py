#!/usr/bin/env python3
# SPDX-License-Identifier: Apache-2.0
"""Standalone zero-dependency test suite for mnai v0.5.0 (ISO C17 CLI + Format 1B + stdio MCP)."""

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
    assert ("ops=skipped" in out) if os.name == "nt" else ("ops=6/6" in out), out
    assert "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad" in out, out

    ver = run_cmd([str(mnai_bin), "--version"], cwd=build_dir)
    assert ver.returncode == 0 and ver.stdout.decode().strip() == "mnai 0.5.0", ver.stdout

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
    assert sr_obj["count"] == 3 and sr_obj["skipped_files"] == 0 and sr_obj["complete"] is True

    dsr = run_cmd([str(mnai_bin), "search", needle], cwd=ws)
    assert dsr.returncode == 0
    dsr_obj = json.loads(dsr.stdout.decode("utf-8"))
    assert dsr_obj["count"] == 3 and dsr_obj["skipped_files"] >= 1 and dsr_obj.get("hint")

    rd = run_cmd([str(mnai_bin), "read", "big_15mb.txt", "--start-line", str(total_lines - 1), "--end-line", str(total_lines)], cwd=ws)
    assert rd.returncode == 0
    assert f"tail {needle} row-250000" in json.loads(rd.stdout.decode("utf-8")).get("content", "")

    many = ws / "many_hits.txt"
    many.write_text("".join(f"HIT_TOKEN_{i:03d}\n" for i in range(1, 91)), encoding="utf-8")
    p1 = run_cmd([str(mnai_bin), "search", "HIT_TOKEN_", "many_hits.txt", "--compact", "--include-total-count"], cwd=ws)
    p1_obj = json.loads(p1.stdout.decode("utf-8"))
    assert p1_obj["count"] == 64 and p1_obj["total_matches"] == 90 and p1_obj["matched_files"] == 1
    assert p1_obj["scan_complete"] is True and p1_obj["complete"] is False and p1_obj["has_more"] is True
    assert p1_obj["file_counts"] == [{"path": "many_hits.txt", "matches": 90}]
    assert p1_obj.get("next_cursor") and "scan_complete:true" in p1_obj.get("hint", "")

    p2 = run_cmd([str(mnai_bin), "search", "HIT_TOKEN_", "many_hits.txt", "--compact", "--cursor", p1_obj["next_cursor"]], cwd=ws)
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
    os.symlink(str(outside_file), str(escape_link))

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

    q_csv = json.loads(run_cmd([str(mnai_bin), "query", "codes.csv", "--filter", "Code:in:200,421", "--select", "Code,Note"], cwd=ws).stdout.decode("utf-8"))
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
    q_sh = json.loads(run_cmd([str(mnai_bin), "query", "sec_hdr.csv"], cwd=ws).stdout.decode("utf-8"))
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
    res, by_id, _ = send_mcp(mnai_bin, ws, ro_reqs, extra_args=["--read-only"], launch_cwd=ws.parent)
    assert res.returncode == 0
    raw_out = res.stdout.decode("utf-8")
    assert pem_secret_marker not in raw_out and dotenv_secret not in raw_out

    assert by_id[1]["result"]["serverInfo"]["version"] == "0.5.0"
    assert by_id[1]["result"]["supportedVersions"] == ["2025-11-25"]
    assert len(by_id[1]["result"].get("instructions", "")) <= 400
    tool_names = [t["name"] for t in by_id[2]["result"]["tools"]]
    assert tool_names == [
        "workspace_read", "workspace_search", "workspace_list", "workspace_query",
        "workspace_diff", "workspace_guard_scan", "workspace_diagnostics", "workspace_sanitizer",
    ], tool_names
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
    _, by_id_def, _ = send_mcp(mnai_bin, ws, long_reqs)
    assert parse_mcp_payload(by_id_def[25])["content"].strip() == "alpha"
    assert parse_mcp_payload(by_id_def[26])["dry_run"] is True
    assert by_id_def[27]["error"]["code"] == -32001

    # 3. Opt-in --max-calls 5 denies call 6
    cap_reqs = [
        {"jsonrpc": "2.0", "id": i, "method": "tools/call", "params": {"name": "workspace_read", "arguments": {"path": "notes.txt", "start_line": 1, "end_line": 1}}}
        for i in range(1, 7)
    ]
    _, by_id_cap, _ = send_mcp(mnai_bin, ws, cap_reqs, extra_args=["--read-only", "--max-calls", "5"])
    assert parse_mcp_payload(by_id_cap[5])["content"].strip() == "alpha"
    assert by_id_cap[6]["error"]["code"] == -32001

    # 4. --raw-parity mode
    _, by_id_raw, _ = send_mcp(mnai_bin, ws, [
        {"jsonrpc": "2.0", "id": 1, "method": "tools/call", "params": {"name": "workspace_read", "arguments": {"path": "notes.txt", "start_line": 1, "end_line": 1}}}
    ], extra_args=["--read-only", "--raw-parity"])
    assert "structuredContent" not in by_id_raw[1]["result"] and by_id_raw[1]["result"]["content"].strip() == "alpha"

    # 5. --allow-stage mode: 10 tools + stage/diff/checkpoint + v0.3.0 atomic stage/edits[]/guard paths[]/search include_total_count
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
    rw_res, by_id_rw, _ = send_mcp(mnai_bin, ws, rw_reqs, extra_args=["--allow-stage"])
    assert len(by_id_rw[1]["result"]["tools"]) == 10
    tools_list_line = [ln for ln in rw_res.stdout.decode("utf-8").splitlines() if '"tools":[' in ln][0]
    assert len(tools_list_line.encode("utf-8")) <= 6500, f"tools/list too large: {len(tools_list_line.encode('utf-8'))} B"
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
    assert s_itc["total_matches"] == 3 and s_itc["matched_files"] == 1 and s_itc["scan_complete"] is True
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

    return "read_only=8_tools allow_stage=10_tools long_session_25=ok max_calls=ok frame_65536=ok"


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
    _, by_id, _ = send_mcp(mnai_bin, ws, reqs, extra_args=["--read-only"])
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
    _, by_id, _ = send_mcp(mnai_bin, ws, reqs, extra_args=["--read-only"])
    dt_ms = (time.perf_counter() - t0) * 1000.0
    assert dt_ms < 2000.0, f"ReDoS or slow regex search: {dt_ms:.1f}ms"

    r1 = parse_mcp_payload(by_id[1])
    assert r1["total_matches"] == 2 and r1["total_occurrences"] == 3 and r1["matched_files"] == 1, r1
    r2 = parse_mcp_payload(by_id[2])
    assert r2["matched_files"] == 1 and r2["files"][0]["path"] == "src/foo.c", r2
    r3 = parse_mcp_payload(by_id[3])
    assert r3["distinct_matches"] == 2 and {g["match"] for g in r3["match_groups"]} == {"alpha1beta", "alpha2beta"}, r3
    r4 = parse_mcp_payload(by_id[4])
    assert r4["total_matches"] == 0 and r4["scan_complete"] is True, r4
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
        {"jsonrpc": "2.0", "id": 1, "method": "tools/call", "params": {"name": "workspace_diagnostics", "arguments": {"path": "build.log"}}},
        {"jsonrpc": "2.0", "id": 2, "method": "tools/call", "params": {"name": "workspace_diagnostics", "arguments": {
            "path": "build.log", "severity": "warnings", "glob": "*.c",
        }}},
        {"jsonrpc": "2.0", "id": 3, "method": "tools/call", "params": {"name": "workspace_diagnostics", "arguments": {
            "path": "d.jsonl", "severity": "error",
        }}},
    ]
    _, dby, _ = send_mcp(mnai_bin, ws, dreqs, extra_args=["--read-only"])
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
        {"jsonrpc": "2.0", "id": 8, "method": "tools/call", "params": {"name": "workspace_query", "arguments": {"path": "same_row_pem.csv"}}},
        {"jsonrpc": "2.0", "id": 9, "method": "tools/call", "params": {"name": "workspace_query", "arguments": {"path": "same_row_pem.json"}}},
    ]
    _, by_id, _ = send_mcp(mnai_bin, ws, reqs, extra_args=["--read-only"])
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
        a_arg = dict(tpl, path="pair_a.json")
        b_arg = dict(tpl, path="pair_b.json")
        preqs.append({"jsonrpc": "2.0", "id": idx * 2 + 1, "method": "tools/call", "params": {"name": "workspace_query", "arguments": a_arg}})
        preqs.append({"jsonrpc": "2.0", "id": idx * 2 + 2, "method": "tools/call", "params": {"name": "workspace_query", "arguments": b_arg}})
    _, pby, _ = send_mcp(mnai_bin, ws, preqs, extra_args=["--read-only"])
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
    _, rb_by, _ = send_mcp(mnai_bin, ws, rb_reqs, extra_args=["--allow-stage"])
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
    _, ok_by, _ = send_mcp(mnai_bin, ws, ok_reqs, extra_args=["--allow-stage"])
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
    mres, mby, _ = send_mcp(mnai_bin, ws, mreqs, extra_args=["--allow-stage"])
    tl_line = [ln for ln in mres.stdout.decode("utf-8").splitlines() if '"tools":[' in ln][0]
    instr = mby[1]["result"]["instructions"]
    assert len(tl_line.encode("utf-8")) <= 6500
    assert len(tl_line.encode("utf-8")) + len(instr.encode("utf-8")) <= 7000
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

    _, st_by, _ = send_mcp(mnai_bin, ws, [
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
    _, c_by, _ = send_mcp(mnai_bin, ws, [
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
    _, ord_by, _ = send_mcp(mnai_bin, ws, [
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

    _, pem_by, _ = send_mcp(mnai_bin, ws, [
        {"jsonrpc": "2.0", "id": 1, "method": "tools/call", "params": {"name": "workspace_query", "arguments": {"path": "open_pem.json"}}},
        {"jsonrpc": "2.0", "id": 2, "method": "tools/call", "params": {"name": "workspace_query", "arguments": {
            "path": "open_pem.json",
            "select": ["pub_ok", "typed_arr.2", "typed_arr.3", "typed_arr.4", "secret_num_key", "secret_bool_key", "secret_null_key", "secret_obj_key.deep_secret_key"],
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
        {"jsonrpc": "2.0", "id": 7, "method": "tools/call", "params": {"name": "workspace_query", "arguments": {"path": "open_pem.jsonl"}}},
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
    sr_full = json.loads(run_cmd([str(mnai_bin), "search", "SNAP_HIT_001", "target.txt"], cwd=sdir_a).stdout.decode("utf-8"))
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

    _, ora_by, _ = send_mcp(mnai_bin, ws, [
        {"jsonrpc": "2.0", "id": 1, "method": "tools/call", "params": {"name": "workspace_read", "arguments": {
            "path": "ranged_sec.txt", "start_line": 1, "end_line": 2,
        }}},
        {"jsonrpc": "2.0", "id": 2, "method": "tools/call", "params": {"name": "workspace_query", "arguments": {
            "path": "unselected_sibling.json", "array_path": "rows", "select": ["pub"],
        }}},
        {"jsonrpc": "2.0", "id": 3, "method": "tools/call", "params": {"name": "workspace_query", "arguments": {
            "path": "skipped_hdr.csv", "has_header": True, "headers": ["c1", "c2"],
        }}},
        {"jsonrpc": "2.0", "id": 4, "method": "tools/call", "params": {"name": "workspace_diagnostics", "arguments": {
            "path": "beyond_65536.log",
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

    _, q_by, _ = send_mcp(mnai_bin, ws, [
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
        }}},
        # F-P2-01: Combined row + group sort (emit_rows=True, group_by=["grp"], order_by row field "score desc")
        {"jsonrpc": "2.0", "id": 8, "method": "tools/call", "params": {"name": "workspace_query", "arguments": {
            "path": "grp_rows.csv",
            "group_by": ["grp"],
            "order_by": "score desc",
            "limit": 3,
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
    _, pol_by, _ = send_mcp(mnai_bin, ws, pol_reqs, extra_args=["--read-only"])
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

    _, rx_by, _ = send_mcp(mnai_bin, ws, [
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
    assert rx_by[8]["error"]["code"] == -32001
    snip_res = parse_mcp_payload(rx_by[9])
    snip = snip_res["files"][0]["hits"][0]["snippet"]
    assert "\ufffd" not in snip and len(snip.encode("utf-8")) <= 260
    mg_trunc = parse_mcp_payload(rx_by[10])
    assert mg_trunc["match_group_keys_truncated"] is True and mg_trunc["complete"] is False

    # 3. F-P1-09: Diagnostics UTF-8 clipping & legacy scalar/array JSONL auto-detect
    long_u8_path = "src/" + ("\u03b1\u03b2\u03b3" * 55) + ".c"
    long_u8_msg = ("\u03b4\u03b5\u03b6" * 110) + " [-Wutf8-clip]"
    (ws / "utf8_clip.log").write_text(f"{long_u8_path}:10:2: warning: {long_u8_msg}\n", encoding="utf-8")
    dc_res = run_cmd([str(mnai_bin), "diagnostics", "utf8_clip.log"], cwd=ws)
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
    _, cli_by, _ = send_mcp(mnai_bin, ws, mcp_cli_reqs, extra_args=["--allow-stage"])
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
    _, s_mcp, _ = send_mcp(mnai_bin, ws, [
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

    _, stz_by, _ = send_mcp(mnai_bin, ws, [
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
            _, locked_by, _ = send_mcp(mnai_bin, lock_ws, [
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
                [str(mnai_bin), "mcp-serve", "--workspace", str(lock_ws), "--read-only"],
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

            _, sh_diff_by, _ = send_mcp(mnai_bin, lock_ws, [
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
            _, wlocked_by, _ = send_mcp(mnai_bin, lock_ws, [
                {"jsonrpc": "2.0", "id": 1, "method": "tools/call", "params": {"name": "workspace_diff", "arguments": {
                    "paths": ["lock_a.txt", "lock_b.txt"],
                }}},
            ], extra_args=["--read-only"])
            assert wlocked_by[1]["error"] == {"code": -32001, "message": "ERR_STALE_REVISION"}
            wst_locked = run_cmd([str(mnai_bin), "stage-status", "--json"], cwd=lock_ws)
            assert wst_locked.returncode != 0 and "ERR_STALE_REVISION" in wst_locked.stderr.decode("utf-8")
        win_lock_path.unlink(missing_ok=True)
        _, wunlocked_by, _ = send_mcp(mnai_bin, lock_ws, [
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

    _, b16_init_stg, _ = send_mcp(mnai_bin, lock_ws, [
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
            [str(mnai_bin), "mcp-serve", "--workspace", str(lock_ws), "--read-only"],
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

    _, u8_by, _ = send_mcp(mnai_bin, ws, [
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
    mb_ws = ws / "mb_ws"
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

    _, mb_by, _ = send_mcp(mnai_bin, mb_ws, mb_reqs, extra_args=["--read-only"])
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
        assert md_obj["by_file"][0]["path"] == "foo.c" and "unused variable 'x'" in md_obj["groups"][0]["message"], md_obj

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
        assert w257_obj["by_file"][0]["path"] == "foo.c" and "unused variable 'x'" in w257_obj["groups"][0]["message"], w257_obj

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

    _, md_mcp, _ = send_mcp(mnai_bin, ws, [
        {"jsonrpc": "2.0", "id": 1, "method": "tools/call", "params": {"name": "workspace_diagnostics", "arguments": {
            "source": mixed_scalar_compiler, "format": "auto",
        }}},
        {"jsonrpc": "2.0", "id": 2, "method": "tools/call", "params": {"name": "workspace_diagnostics", "arguments": {
            "source": "123\n456\n123\n", "format": "auto",
        }}},
        {"jsonrpc": "2.0", "id": 3, "method": "tools/call", "params": {"name": "workspace_diagnostics", "arguments": {
            "source": ansi_diag_raw.decode("utf-8"),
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
        assert w257_mcp["by_file"][0]["path"] == "foo.c" and "unused variable 'x'" in w257_mcp["groups"][0]["message"], w257_mcp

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
    _, sb_pre, _ = send_mcp(mnai_bin, sb_ws, [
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
            _, sb_post, _ = send_mcp(mnai_bin, sb_ws, [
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
                _, sb_mid, _ = send_mcp(mnai_bin, sb_ws, [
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
