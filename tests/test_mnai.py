#!/usr/bin/env python3
# SPDX-License-Identifier: Apache-2.0
"""Standalone zero-dependency test suite for mnai v0.4.0 (ISO C17 CLI + Format 1B + stdio MCP)."""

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
    assert ver.returncode == 0 and ver.stdout.decode().strip() == "mnai 0.4.0", ver.stdout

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

    df_ab = json.loads(run_cmd([str(mnai_bin), "diff", "big.c", "--max-bytes", "64"], cwd=ws).stdout.decode("utf-8"))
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
    assert rd_obj["redacted"] is True and "[REDACTED]" in rd_obj["content"]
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
    assert q_csv["status"] == "ok" and q_csv["matched_rows"] == 2 and q_csv["redacted"] is True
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

    assert by_id[1]["result"]["serverInfo"]["version"] == "0.4.0"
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
