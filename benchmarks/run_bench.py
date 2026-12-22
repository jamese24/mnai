#!/usr/bin/env python3
"""
Reproducible Tier 1 Deterministic Benchmark Suite (B1-B12) for mnai.

Standard library only. Zero network calls. Runs entirely inside a disposable
temporary directory and writes structured JSON metrics with binary provenance.
"""
import argparse
import csv
import hashlib
import io
import json
import os
import platform
import re
import shutil
import statistics
import subprocess
import sys
import tempfile
import time
from datetime import datetime, timezone
from pathlib import Path

_BENCH_DIR = str(Path(__file__).resolve().parent)
if _BENCH_DIR not in sys.path:
    sys.path.insert(0, _BENCH_DIR)
from host_env import collect_host_environment, platform_label  # noqa: E402


def sha256_bytes(data: bytes) -> str:
    return hashlib.sha256(data).hexdigest()


def sha256_file(path: Path) -> str:
    h = hashlib.sha256()
    with path.open("rb") as f:
        for chunk in iter(lambda: f.read(65536), b""):
            h.update(chunk)
    return h.hexdigest()


def percentile(sorted_vals: list[float], pct: float) -> float:
    if not sorted_vals:
        return 0.0
    if len(sorted_vals) == 1:
        return sorted_vals[0]
    k = (len(sorted_vals) - 1) * (pct / 100.0)
    lo = int(k)
    hi = min(lo + 1, len(sorted_vals) - 1)
    frac = k - lo
    return sorted_vals[lo] + (sorted_vals[hi] - sorted_vals[lo]) * frac


def stats_ms(samples_ms: list[float]) -> dict:
    sv = sorted(samples_ms)
    return {
        "iterations": len(sv),
        "p50_ms": round(percentile(sv, 50), 3),
        "p95_ms": round(percentile(sv, 95), 3),
        "min_ms": round(sv[0], 3),
        "max_ms": round(sv[-1], 3),
        "mean_ms": round(statistics.fmean(sv), 3),
    }


def timed_run(
    cmd: list[str],
    cwd: Path,
    iterations: int,
    warmup: int = 3,
    stdin_bytes: bytes | None = None,
    expected_rc: int | tuple[int, ...] = 0,
) -> tuple[dict, bytes, bytes]:
    allowed = (expected_rc,) if isinstance(expected_rc, int) else expected_rc
    last_out = b""
    last_err = b""
    for _ in range(warmup):
        p = subprocess.run(cmd, cwd=str(cwd), input=stdin_bytes, capture_output=True, check=False)
        if p.returncode not in allowed:
            raise RuntimeError(
                f"Warmup failed rc={p.returncode} cmd={cmd}: stderr={p.stderr.decode('utf-8', 'replace')[:300]}"
            )
    samples = []
    for _ in range(iterations):
        t0 = time.perf_counter()
        p = subprocess.run(cmd, cwd=str(cwd), input=stdin_bytes, capture_output=True, check=False)
        dt_ms = (time.perf_counter() - t0) * 1000.0
        if p.returncode not in allowed:
            raise RuntimeError(
                f"Run failed rc={p.returncode} cmd={cmd}: stderr={p.stderr.decode('utf-8', 'replace')[:300]}"
            )
        samples.append(dt_ms)
        last_out = p.stdout
        last_err = p.stderr
    return stats_ms(samples), last_out, last_err


def measure_child_peak_rss_kib(cmd: list[str], cwd: Path, stdin_bytes: bytes | None = None) -> float | None:
    """Measure isolated single-child peak RSS in KiB via a clean helper subprocess."""
    if os.name != "posix":
        return None
    helper = (
        "import json, resource, subprocess, sys; "
        "spec = json.loads(sys.argv[1]); "
        "data = bytes.fromhex(spec['stdin_hex']) if spec['stdin_hex'] is not None else None; "
        "p = subprocess.run(spec['cmd'], cwd=spec['cwd'], input=data, capture_output=True); "
        "ru = resource.getrusage(resource.RUSAGE_CHILDREN); "
        "rss_kib = (ru.ru_maxrss / 1024.0) if sys.platform == 'darwin' else float(ru.ru_maxrss); "
        "print(json.dumps({'rc': p.returncode, 'rss_kib': round(rss_kib, 1)}))"
    )
    payload = json.dumps({
        "cmd": cmd,
        "cwd": str(cwd),
        "stdin_hex": stdin_bytes.hex() if stdin_bytes is not None else None,
    })
    p = subprocess.run([sys.executable, "-c", helper, payload], capture_output=True, text=True, check=False)
    if p.returncode != 0:
        return None
    try:
        return json.loads(p.stdout.strip())["rss_kib"]
    except Exception:
        return None


def inspect_runtime_deps(bin_path: Path) -> list[str]:
    sysname = platform.system().lower()
    deps = []
    if sysname == "darwin" and shutil.which("otool"):
        p = subprocess.run(["otool", "-L", str(bin_path)], capture_output=True, text=True, check=False)
        for line in p.stdout.splitlines()[1:]:
            tok = line.strip().split(" ", 1)[0]
            if tok:
                deps.append(os.path.basename(tok))
    elif sysname == "linux" and shutil.which("ldd"):
        p = subprocess.run(["ldd", str(bin_path)], capture_output=True, text=True, check=False)
        for line in p.stdout.splitlines():
            s = line.strip()
            if not s or "linux-vdso" in s or "statically linked" in s:
                continue
            tok = s.split("=>", 1)[0].strip().split(" ", 1)[0]
            if tok:
                deps.append(os.path.basename(tok))
    return deps


# --- Synthetic secret/path constructors (avoid literal markers in source) ---

def syn_gh_token(suffix: str = "A1b2C3d4E5f6G7h8I9j0K1l2M3n4O5p6Q7r8") -> str:
    return "gh" + "p_" + suffix


def syn_pem_block() -> str:
    hdr = "-----BE" + "GIN PRIVATE KEY-----"
    ftr = "-----E" + "ND PRIVATE KEY-----"
    return f"{hdr}\nMIIBVQIBADANBgkqhkiG9w0BAQEFAASCAT8wggE7AgEAAkEA\n{ftr}\n"


def syn_posix_host_path(rel: str) -> str:
    return "/" + "ho" + "me/" + "ci_runner/workspace/" + rel


def syn_win_host_path(rel: str) -> str:
    return "C:\\" + "Us" + "ers\\" + "ci_runner\\workspace\\" + rel.replace("/", "\\")


# --- Benchmark B1: Footprint & Cold Startup ---

def bench_b1(mnai: Path, ws: Path, iters: int, warmup: int) -> dict:
    ver_stats, ver_out, _ = timed_run([str(mnai), "--version"], ws, iters, warmup)
    version_str = ver_out.decode("utf-8", "replace").strip()

    selftest_stats, _, _ = timed_run([str(mnai), "selftest"], ws, min(iters, 30), warmup)

    mcp_probe = (
        '{"jsonrpc":"2.0","id":1,"method":"initialize","params":{"protocolVersion":"2025-11-25"}}\n'
        '{"jsonrpc":"2.0","id":2,"method":"ping","params":{}}\n'
    ).encode("utf-8")
    mcp_stats, mcp_out, _ = timed_run(
        [str(mnai), "mcp-serve", "--workspace", str(ws), "--read-only"],
        ws, iters, warmup, stdin_bytes=mcp_probe,
    )
    mcp_lines = [json.loads(l) for l in mcp_out.decode("utf-8").splitlines() if l.strip()]
    assert len(mcp_lines) == 2 and mcp_lines[0]["result"]["serverInfo"]["name"] == "mnai"
    assert mcp_lines[1]["result"] == {}

    rss_version = measure_child_peak_rss_kib([str(mnai), "--version"], ws)
    rss_mcp = measure_child_peak_rss_kib(
        [str(mnai), "mcp-serve", "--workspace", str(ws), "--read-only"], ws, stdin_bytes=mcp_probe
    )

    baselines = {}
    py_stats, _, _ = timed_run([sys.executable, "-c", "pass"], ws, min(iters, 30), warmup)
    baselines["python3_noop"] = {
        **py_stats,
        "peak_rss_kib": measure_child_peak_rss_kib([sys.executable, "-c", "pass"], ws),
    }
    node_bin = shutil.which("node")
    if node_bin:
        node_stats, _, _ = timed_run([node_bin, "-e", ""], ws, min(iters, 30), warmup)
        baselines["node_noop"] = {
            **node_stats,
            "peak_rss_kib": measure_child_peak_rss_kib([node_bin, "-e", ""], ws),
        }
    else:
        baselines["node_noop"] = {"available": False}

    deps = inspect_runtime_deps(mnai)
    return {
        "version": version_str,
        "binary_bytes": mnai.stat().st_size,
        "runtime_deps": deps,
        "runtime_dep_count": len(deps),
        "cold_version": {**ver_stats, "peak_rss_kib": rss_version},
        "cold_selftest": selftest_stats,
        "cold_mcp_init_ping": {**mcp_stats, "peak_rss_kib": rss_mcp},
        "baselines": baselines,
    }


# --- Benchmark B2: Persistent MCP & Batching ---

def mcp_send_recv_raw(proc: subprocess.Popen, req_obj: dict) -> tuple[dict, float, bytes]:
    line = (json.dumps(req_obj, separators=(",", ":")) + "\n").encode("utf-8")
    t0 = time.perf_counter()
    assert proc.stdin is not None and proc.stdout is not None
    proc.stdin.write(line)
    proc.stdin.flush()
    resp_line = proc.stdout.readline()
    dt_ms = (time.perf_counter() - t0) * 1000.0
    if not resp_line:
        raise RuntimeError("Unexpected EOF from mnai mcp-serve")
    raw_wire = resp_line.rstrip(b"\r\n")
    return json.loads(raw_wire.decode("utf-8")), dt_ms, raw_wire


def mcp_send_recv(proc: subprocess.Popen, req_obj: dict) -> tuple[dict, float]:
    obj, dt_ms, _ = mcp_send_recv_raw(proc, req_obj)
    return obj, dt_ms


def bench_b2(mnai: Path, base_ws: Path, iters: int, warmup: int) -> dict:
    ws = base_ws / "b2_mcp"
    ws.mkdir(parents=True, exist_ok=True)

    # 16 source files for batched workspace_read
    for i in range(16):
        lines = [f"// module_{i:02d} line {ln:03d}: payload_item_{i}_{ln}" for ln in range(1, 61)]
        (ws / f"mod_{i:02d}.c").write_text("\n".join(lines) + "\n", encoding="utf-8")

    # 4 structured files for batched workspace_query (8 queries across them)
    with (ws / "services.csv").open("w", encoding="utf-8", newline="") as f:
        w = csv.writer(f)
        w.writerow(["service", "region", "tier", "status"])
        for i in range(200):
            w.writerow([f"svc-{i % 10}", f"r{i % 4}", f"t{i % 3}", "ok" if i % 7 else "degraded"])
    with (ws / "events.jsonl").open("w", encoding="utf-8") as f:
        for i in range(200):
            f.write(json.dumps({"id": i, "kind": f"k{i % 5}", "ok": (i % 4 != 0)}) + "\n")
    (ws / "catalog.json").write_text(json.dumps({
        "records": [{"sku": f"SKU-{i:04d}", "cat": f"cat{i % 6}", "active": (i % 3 != 0)} for i in range(150)]
    }), encoding="utf-8")
    (ws / "codes.dsv").write_text(
        "\n".join(f"C{i:04d};grp{i % 5};val{i % 11}" for i in range(250)) + "\n",
        encoding="utf-8",
    )

    read_items = [{"path": f"mod_{i:02d}.c", "start_line": 10, "end_line": 18} for i in range(16)]
    query_items = [
        {"path": "services.csv", "filters": [{"field": "status", "op": "eq", "value": "degraded"}], "count_only": True},
        {"path": "services.csv", "group_by": ["region"], "count_only": True},
        {"path": "services.csv", "filters": [{"field": "tier", "op": "eq", "value": "t1"}], "select": ["service", "region"], "limit": 5},
        {"path": "events.jsonl", "filters": [{"field": "kind", "op": "eq", "value": "k2"}], "count_only": True},
        {"path": "events.jsonl", "group_by": ["kind"], "count_only": True},
        {"path": "catalog.json", "array_path": "records", "filters": [{"field": "cat", "op": "eq", "value": "cat3"}], "count_only": True},
        {"path": "catalog.json", "array_path": "records", "group_by": ["cat"], "count_only": True},
        {"path": "codes.dsv", "format": "dsv", "delimiter": ";", "has_header": False, "headers": ["code", "grp", "val"], "filters": [{"field": "grp", "op": "eq", "value": "grp2"}], "count_only": True},
    ]

    full_flag = ["--full-mcp"] if parse_mnai_semver(mnai) >= (0, 8, 0) else []
    proc = subprocess.Popen(
        [str(mnai), "mcp-serve", "--workspace", str(ws), "--read-only", *full_flag],
        cwd=str(ws),
        stdin=subprocess.PIPE,
        stdout=subprocess.PIPE,
        stderr=subprocess.PIPE,
    )
    try:
        req_id = 1
        r_init, _ = mcp_send_recv(proc, {"jsonrpc": "2.0", "id": req_id, "method": "initialize", "params": {"protocolVersion": "2025-11-25"}})
        req_id += 1
        cli_ver = subprocess.run([str(mnai), "--version"], cwd=str(ws), capture_output=True, text=True, check=True).stdout.strip().split()[-1]
        if r_init.get("result", {}).get("serverInfo", {}).get("version") != cli_ver:
            raise RuntimeError(f"MCP serverInfo.version mismatch: {r_init} vs CLI {cli_ver}")

        # Warmup
        for _ in range(warmup):
            r, _ = mcp_send_recv(proc, {"jsonrpc": "2.0", "id": req_id, "method": "tools/call", "params": {"name": "workspace_read", "arguments": {"reads": read_items}}})
            req_id += 1
            assert "result" in r and len(r["result"]["structuredContent"]["results"]) == 16 and r["result"]["structuredContent"]["ok_count"] == 16

        # Timed batched read[16] vs 16 sequential reads
        read_batch_ms = []
        read_seq_ms = []
        for _ in range(iters):
            r, dt = mcp_send_recv(proc, {"jsonrpc": "2.0", "id": req_id, "method": "tools/call", "params": {"name": "workspace_read", "arguments": {"reads": read_items}}})
            req_id += 1
            assert "result" in r and len(r["result"]["structuredContent"]["results"]) == 16 and r["result"]["structuredContent"]["ok_count"] == 16
            read_batch_ms.append(dt)

            t0 = time.perf_counter()
            for item in read_items:
                rs, _ = mcp_send_recv(proc, {"jsonrpc": "2.0", "id": req_id, "method": "tools/call", "params": {"name": "workspace_read", "arguments": item}})
                req_id += 1
                assert "result" in rs
            read_seq_ms.append((time.perf_counter() - t0) * 1000.0)

        # Timed batched query[8] vs 8 sequential queries
        query_batch_ms = []
        query_seq_ms = []
        for _ in range(iters):
            rq, dt = mcp_send_recv(proc, {"jsonrpc": "2.0", "id": req_id, "method": "tools/call", "params": {"name": "workspace_query", "arguments": {"queries": query_items}}})
            req_id += 1
            assert "result" in rq and len(rq["result"]["structuredContent"]["results"]) == 8 and rq["result"]["structuredContent"]["ok_count"] == 8
            query_batch_ms.append(dt)

            t0 = time.perf_counter()
            for qitem in query_items:
                rqs, _ = mcp_send_recv(proc, {"jsonrpc": "2.0", "id": req_id, "method": "tools/call", "params": {"name": "workspace_query", "arguments": qitem}})
                req_id += 1
                assert "result" in rqs
            query_seq_ms.append((time.perf_counter() - t0) * 1000.0)

        # 100-call sustained session test (proves zero 20-call cliff)
        sustained_call_ms = []
        sustained_ok = 0
        t_s0 = time.perf_counter()
        for idx in range(100):
            if idx % 4 == 0:
                params = {"name": "workspace_read", "arguments": {"path": f"mod_{idx % 16:02d}.c", "start_line": 1, "end_line": 5}}
            elif idx % 4 == 1:
                params = {"name": "workspace_search", "arguments": {"pattern": f"payload_item_{idx % 16}_10", "count_only": True}}
            elif idx % 4 == 2:
                params = {"name": "workspace_query", "arguments": query_items[idx % 8]}
            else:
                params = {"name": "workspace_list", "arguments": {}}
            rs, dt = mcp_send_recv(proc, {"jsonrpc": "2.0", "id": req_id, "method": "tools/call", "params": params})
            req_id += 1
            if "result" in rs and not rs["result"].get("isError", False):
                sustained_ok += 1
            sustained_call_ms.append(dt)
        sustained_total_ms = round((time.perf_counter() - t_s0) * 1000.0, 3)
        assert sustained_ok == 100, f"Sustained session failed: {sustained_ok}/100"
    finally:
        if proc.stdin:
            proc.stdin.close()
        proc.wait(timeout=10)

    rb_st = stats_ms(read_batch_ms)
    rs_st = stats_ms(read_seq_ms)
    qb_st = stats_ms(query_batch_ms)
    qs_st = stats_ms(query_seq_ms)
    return {
        "read_batch_16": {
            "batched_1_call": rb_st,
            "sequential_16_calls": rs_st,
            "rpc_roundtrip_reduction": "16 -> 1",
            "p50_speedup_x": round(rs_st["p50_ms"] / max(rb_st["p50_ms"], 1e-6), 2),
        },
        "query_batch_8": {
            "batched_1_call": qb_st,
            "sequential_8_calls": qs_st,
            "rpc_roundtrip_reduction": "8 -> 1",
            "p50_speedup_x": round(qs_st["p50_ms"] / max(qb_st["p50_ms"], 1e-6), 2),
        },
        "sustained_100_call_session": {
            "calls_succeeded": sustained_ok,
            "calls_total": 100,
            "zero_call_cliff": sustained_ok == 100,
            "total_wall_ms": sustained_total_ms,
            "per_call": stats_ms(sustained_call_ms),
        },
    }


# --- Benchmark B3: Streaming search & list (14 MiB UTF-8 workspace) ---

def bench_b3(mnai: Path, base_ws: Path, iters: int, warmup: int) -> dict:
    ws = base_ws / "b3_search"
    (ws / "src").mkdir(parents=True, exist_ok=True)
    (ws / "docs").mkdir(parents=True, exist_ok=True)
    (ws / "fixtures").mkdir(parents=True, exist_ok=True)

    # Generate ~14 MiB deterministic UTF-8 workspace across 28 files
    total_bytes = 0
    file_count = 0
    filler = "int compute_checksum_block(const uint8_t *buf, size_t n) { return (int)(n ^ 0x5a5a); }\n"
    prose = "Deterministic streaming search scans bounded UTF-8 workspaces without loading giant archives into RAM.\n"
    needles = [f"NEEDLE_TOKEN_{k:02d}" for k in range(8)]

    for fidx in range(20):
        buf = io.StringIO()
        for ln in range(6000):
            if ln == 1200 + fidx * 10:
                buf.write(f"// marker {needles[fidx % 8]} in src_mod_{fidx:02d} line {ln}\n")
            elif ln == 4500 and fidx < 4:
                buf.write(f"// rare_anchor NEEDLE_RARE_CTX_{fidx} at line {ln}\n")
            elif ln % 600 == 0:
                buf.write(f"// common_hit NEEDLE_ALPHA file={fidx:02d} block={ln}\n")
            else:
                buf.write(filler)
        data = buf.getvalue().encode("utf-8")
        (ws / "src" / f"mod_{fidx:02d}.c").write_bytes(data)
        total_bytes += len(data)
        file_count += 1

    for didx in range(8):
        buf = io.StringIO()
        for ln in range(4200):
            if ln % 700 == 0:
                buf.write(f"Section {ln}: reference {needles[(didx + ln) % 8]} and NEEDLE_ALPHA summary.\n")
            else:
                buf.write(prose)
        data = buf.getvalue().encode("utf-8")
        (ws / "docs" / f"guide_{didx:02d}.txt").write_bytes(data)
        total_bytes += len(data)
        file_count += 1

    # Add 2 secret-bearing regular fixtures + 1 denied .env
    secret_tok = syn_gh_token("Z9y8X7w6V5u4T3s2R1q0P9o8N7m6L5k4J3i2")
    (ws / "fixtures" / "inline_secret.txt").write_text(
        f"header line\ntoken={secret_tok}\n{syn_pem_block()}trailer NEEDLE_ALPHA\n",
        encoding="utf-8",
    )
    (ws / ".env").write_text(f"APP_SECRET={secret_tok}\nNEEDLE_ALPHA=in_env\n", encoding="utf-8")

    list_st, list_out, _ = timed_run([str(mnai), "list"], ws, iters, warmup)
    list_obj = json.loads(list_out.decode("utf-8"))
    assert list_obj["complete"] is True and all(e["path"] != ".env" for e in list_obj["entries"])

    compact_st, compact_out, _ = timed_run([str(mnai), "search", "NEEDLE_ALPHA", "--compact"], ws, iters, warmup)
    compact_obj = json.loads(compact_out.decode("utf-8"))
    assert compact_obj["compact"] is True and compact_obj["has_more"] is True and compact_obj.get("next_cursor")

    count_st, count_out, _ = timed_run([str(mnai), "search", "NEEDLE_ALPHA", "--count-only"], ws, iters, warmup)
    count_obj = json.loads(count_out.decode("utf-8"))
    assert count_obj["complete"] is True and count_obj["total_matches"] > 100

    multi_cmd = [str(mnai), "search", "--count-only"]
    for n in needles:
        multi_cmd.extend(["--pattern", n])
    multi_st, multi_out, _ = timed_run(multi_cmd, ws, iters, warmup)
    multi_obj = json.loads(multi_out.decode("utf-8"))
    assert multi_obj["complete"] is True and multi_obj["total_matches"] > 0

    ctx_st, ctx_out, _ = timed_run([str(mnai), "search", "NEEDLE_RARE_CTX_", "--compact", "--context", "3"], ws, iters, warmup)
    ctx_obj = json.loads(ctx_out.decode("utf-8"))
    assert ctx_obj["count"] == 4 and len(ctx_obj["files"][0]["hits"][0]["before"]) == 3

    cursor_st, cursor_out, _ = timed_run(
        [str(mnai), "search", "NEEDLE_ALPHA", "--compact", "--cursor", compact_obj["next_cursor"]],
        ws, iters, warmup,
    )
    cursor_obj = json.loads(cursor_out.decode("utf-8"))
    assert cursor_obj["count"] > 0

    # Confirm pre-match secret redaction prevented matching secret token body
    _, sec_search_out, _ = timed_run([str(mnai), "search", secret_tok[:16], "--count-only"], ws, 1, 0, expected_rc=(0, 2))
    # Searching for secret prefix itself is rejected fail-closed (rc=2) OR yields 0 hits on suffix
    _, suf_out, _ = timed_run([str(mnai), "search", "Z9y8X7w6V5u4T3s2", "--count-only"], ws, 1, 0)
    assert json.loads(suf_out.decode("utf-8"))["total_matches"] == 0

    baselines = {}
    grep_bin = shutil.which("grep")
    if grep_bin:
        g_st, g_out, _ = timed_run([grep_bin, "-rn", "NEEDLE_ALPHA", "src", "docs"], ws, min(iters, 30), warmup)
        baselines["grep_rn_no_safety"] = {**g_st, "output_bytes": len(g_out)}
    rg_bin = shutil.which("rg")
    if rg_bin:
        rg_st, rg_out, _ = timed_run([rg_bin, "-n", "NEEDLE_ALPHA", "src", "docs"], ws, min(iters, 30), warmup)
        baselines["rg_n_no_safety"] = {**rg_st, "output_bytes": len(rg_out)}
    else:
        baselines["rg_n_no_safety"] = {"available": False}

    return {
        "corpus": {
            "files_non_secret": file_count + 1,
            "total_bytes": total_bytes,
            "total_mib": round(total_bytes / (1024 * 1024), 2),
        },
        "note": "mnai enforces strict UTF-8 validation, pre-match secret redaction, secret-filename exclusion, and SHA-256 snapshot cursor binding on every scan.",
        "list": {**list_st, "output_bytes": len(list_out), "entries": list_obj["count"]},
        "search_compact_page1": {**compact_st, "output_bytes": len(compact_out), "hits": compact_obj["count"], "total_matches": compact_obj["total_matches"]},
        "search_count_only": {**count_st, "output_bytes": len(count_out), "total_matches": count_obj["total_matches"]},
        "search_8_patterns_count_only": {**multi_st, "output_bytes": len(multi_out), "total_matches": multi_obj["total_matches"]},
        "search_context_3": {**ctx_st, "output_bytes": len(ctx_out), "hits": ctx_obj["count"]},
        "search_cursor_page2": {**cursor_st, "output_bytes": len(cursor_out), "hits": cursor_obj["count"]},
        "baselines": baselines,
    }


# --- Benchmark B4: Structured query (CSV, ;-DSV, nested JSON, JSONL) ---

def reduction_pct(raw_bytes: int, out_bytes: int) -> float:
    if raw_bytes <= 0:
        return 0.0
    return round((1.0 - (out_bytes / raw_bytes)) * 100.0, 2)


def bench_b4(mnai: Path, base_ws: Path, iters: int, warmup: int) -> dict:
    ws = base_ws / "b4_query"
    ws.mkdir(parents=True, exist_ok=True)

    # 1. CSV: 1,500 rows (~120 KiB)
    csv_path = ws / "registry.csv"
    with csv_path.open("w", encoding="utf-8", newline="") as f:
        w = csv.writer(f)
        w.writerow(["code", "region", "tier", "status", "owner", "description"])
        for i in range(1500):
            w.writerow([
                f"REG-{i:04d}",
                ["us-east", "us-west", "eu-central", "ap-south"][i % 4],
                f"tier{(i % 3) + 1}",
                "deprecated" if i % 25 == 0 else ("pending" if i % 11 == 0 else "active"),
                f"team-{i % 12:02d}",
                f"Standard allocation block {i:04d} for deterministic query benchmark",
            ])
    csv_raw = csv_path.stat().st_size

    # 2. Headerless ;-delimited DSV (~1.8 MiB, 22,000 rows)
    dsv_path = ws / "codepoints.dsv"
    dsv_lines = [
        f"{i:04X};CHARACTER BLOCK {i:05d} NAME;{'Lu' if i % 9 == 0 else ('Ll' if i % 5 == 0 else 'Lo')};0;L;;;{i % 10};;N;;;;;"
        for i in range(24000)
    ]
    dsv_path.write_text("\n".join(dsv_lines) + "\n", encoding="utf-8")
    dsv_raw = dsv_path.stat().st_size

    # 3. Nested JSON: 750 objects (~240 KiB)
    json_path = ws / "packages.json"
    json_obj = {
        "schema_version": "1.0",
        "records": [
            {
                "id": f"pkg-{i:04d}",
                "license": ["Apache-2.0", "MIT", "BSD-3-Clause", "ISC"][i % 4],
                "osi_approved": (i % 15 != 0),
                "category": f"cat-{i % 8}",
                "summary": f"Deterministic package entry number {i:04d} with metadata payload",
            }
            for i in range(750)
        ],
    }
    json_path.write_text(json.dumps(json_obj, indent=2), encoding="utf-8")
    json_raw = json_path.stat().st_size

    # 4. JSONL: ~2.0 MiB (~11,500 lines)
    jsonl_path = ws / "telemetry.jsonl"
    with jsonl_path.open("w", encoding="utf-8") as f:
        for i in range(11500):
            f.write(json.dumps({
                "seq": i,
                "service": f"svc-{i % 8}",
                "level": "error" if i % 50 == 0 else ("warn" if i % 10 == 0 else "info"),
                "region": ["us-east", "eu-west", "ap-east"][i % 3],
                "latency_ms": 10 + (i % 190),
                "msg": f"Processed synthetic event sequence {i:06d} cleanly without side effects",
            }) + "\n")
    jsonl_raw = jsonl_path.stat().st_size

    # Execute mnai query benchmarks
    csv_schema_st, csv_schema_out, _ = timed_run([str(mnai), "query", "registry.csv", "--schema-only"], ws, iters, warmup)
    csv_filt_st, csv_filt_out, _ = timed_run(
        [str(mnai), "query", "registry.csv", "--filter", "status:eq:deprecated", "--select", "code,region,owner", "--limit", "20"],
        ws, iters, warmup,
    )
    csv_grp_st, csv_grp_out, _ = timed_run(
        [str(mnai), "query", "registry.csv", "--group-by", "status", "--group-by", "region", "--count-only"],
        ws, iters, warmup,
    )
    assert json.loads(csv_filt_out)["matched_rows"] == 60

    dsv_st, dsv_out, _ = timed_run(
        [
            str(mnai), "query", "codepoints.dsv", "--format", "dsv", "--delimiter", ";",
            "--no-header", "--headers", "code,name,cat,c3,bidi",
            "--filter", "cat:eq:Lu", "--group-by", "cat", "--count-only",
        ],
        ws, iters, warmup,
    )
    assert json.loads(dsv_out)["matched_rows"] == 2667

    json_st, json_out, _ = timed_run(
        [
            str(mnai), "query", "packages.json", "--array-path", "records",
            "--filter", "license:eq:Apache-2.0", "--group-by", "category", "--count-only",
        ],
        ws, iters, warmup,
    )
    assert json.loads(json_out)["matched_rows"] == 188

    jsonl_st, jsonl_out, _ = timed_run(
        [
            str(mnai), "query", "telemetry.jsonl",
            "--filter", "level:eq:error", "--select", "seq,service,region,latency_ms", "--limit", "25",
        ],
        ws, iters, warmup,
    )
    assert json.loads(jsonl_out)["matched_rows"] == 230

    # Baselines: Python stdlib & jq (if installed)
    baselines = {}
    py_csv_code = (
        "import csv, json; "
        "rows = [r for r in csv.DictReader(open('registry.csv')) if r['status']=='deprecated']; "
        "print(json.dumps({'matched': len(rows), 'rows': [{k:r[k] for k in ('code','region','owner')} for r in rows[:20]]}))"
    )
    py_csv_st, _, _ = timed_run([sys.executable, "-c", py_csv_code], ws, min(iters, 30), warmup)
    baselines["python3_csv_filter"] = py_csv_st

    py_jsonl_code = (
        "import json; "
        "rows = [o for o in (json.loads(l) for l in open('telemetry.jsonl')) if o['level']=='error']; "
        "print(json.dumps({'matched': len(rows), 'rows': [{k:o[k] for k in ('seq','service','region','latency_ms')} for o in rows[:25]]}))"
    )
    py_jsonl_st, _, _ = timed_run([sys.executable, "-c", py_jsonl_code], ws, min(iters, 30), warmup)
    baselines["python3_jsonl_filter"] = py_jsonl_st

    jq_bin = shutil.which("jq")
    if jq_bin:
        jq_json_st, _, _ = timed_run(
            [jq_bin, "-c", '[.records[] | select(.license == "Apache-2.0")] | length', "packages.json"],
            ws, min(iters, 30), warmup,
        )
        jq_jsonl_st, _, _ = timed_run(
            [jq_bin, "-s", "-c", '[.[] | select(.level == "error")] | {matched: length, rows: (.[:25] | map({seq,service,region,latency_ms}))}', "telemetry.jsonl"],
            ws, min(iters, 30), warmup,
        )
        baselines["jq_nested_json"] = jq_json_st
        baselines["jq_jsonl_filter"] = jq_jsonl_st
    else:
        baselines["jq_nested_json"] = {"available": False}
        baselines["jq_jsonl_filter"] = {"available": False}

    return {
        "csv_1500_rows": {
            "raw_bytes": csv_raw,
            "schema_only": {**csv_schema_st, "output_bytes": len(csv_schema_out), "byte_reduction_pct": reduction_pct(csv_raw, len(csv_schema_out))},
            "filter_select_limit20": {**csv_filt_st, "output_bytes": len(csv_filt_out), "byte_reduction_pct": reduction_pct(csv_raw, len(csv_filt_out))},
            "group_by_count_only": {**csv_grp_st, "output_bytes": len(csv_grp_out), "byte_reduction_pct": reduction_pct(csv_raw, len(csv_grp_out))},
        },
        "dsv_semicolon_24000_rows": {
            "raw_bytes": dsv_raw,
            "filter_group_count": {**dsv_st, "output_bytes": len(dsv_out), "byte_reduction_pct": reduction_pct(dsv_raw, len(dsv_out))},
        },
        "nested_json_750_objects": {
            "raw_bytes": json_raw,
            "filter_group_count": {**json_st, "output_bytes": len(json_out), "byte_reduction_pct": reduction_pct(json_raw, len(json_out))},
        },
        "jsonl_11500_lines": {
            "raw_bytes": jsonl_raw,
            "filter_select_limit25": {**jsonl_st, "output_bytes": len(jsonl_out), "byte_reduction_pct": reduction_pct(jsonl_raw, len(jsonl_out))},
        },
        "baselines": baselines,
    }


# --- Benchmark B5: Lossless diagnostics & sanitizer reduction ---

def bench_b5(mnai: Path, base_ws: Path, iters: int, warmup: int) -> dict:
    ws = base_ws / "b5_reduce"
    ws.mkdir(parents=True, exist_ok=True)

    # Generate ~480 KiB deterministic compiler diagnostic JSONL (rustc message-format=json style)
    diag_templates = [
        {
            "reason": "compiler-message",
            "message": {
                "rendered": "error[E0308]: mismatched types\n  --> src/parser.rs:142:17\n   |\n142 |     let n: u32 = token;\n   |            ---   ^^^^^ expected `u32`, found `&str`\n",
                "code": {"code": "E0308"},
                "level": "error",
                "message": "mismatched types",
                "spans": [{"file_name": "src/parser.rs", "line_start": 142, "column_start": 17}],
            },
        },
        {
            "reason": "compiler-message",
            "message": {
                "rendered": "error[E0597]: `buf` does not live long enough\n  --> src/reader.rs:88:12\n   |\n88 |     return &buf[..n];\n   |            ^^^^^^^^^ borrowed value does not live long enough\n",
                "code": {"code": "E0597"},
                "level": "error",
                "message": "`buf` does not live long enough",
                "spans": [{"file_name": "src/reader.rs", "line_start": 88, "column_start": 12}],
            },
        },
        {
            "reason": "compiler-message",
            "message": {
                "rendered": "warning: unused variable: `scratch`\n  --> src/util.rs:34:9\n   |\n34 |     let scratch = 0usize;\n   |         ^^^^^^^ help: if this is intentional, prefix it with an underscore: `_scratch`\n",
                "code": {"code": "unused_variables"},
                "level": "warning",
                "message": "unused variable: `scratch`",
                "spans": [{"file_name": "src/util.rs", "line_start": 34, "column_start": 9}],
            },
        },
        {
            "reason": "compiler-message",
            "message": {
                "rendered": "warning: dead code: function `legacy_encode` is never used\n  --> src/codec.rs:219:4\n   |\n219 | fn legacy_encode(x: &[u8]) -> usize {\n   |    ^^^^^^^^^^^^^\n",
                "code": {"code": "dead_code"},
                "level": "warning",
                "message": "function `legacy_encode` is never used",
                "spans": [{"file_name": "src/codec.rs", "line_start": 219, "column_start": 4}],
            },
        },
    ]
    diag_lines = []
    # Mix repeated warnings & errors up to ~480 KiB
    for i in range(1250):
        if i in (12, 640):
            diag_lines.append(json.dumps(diag_templates[0], separators=(",", ":")))
        elif i in (77, 900):
            diag_lines.append(json.dumps(diag_templates[1], separators=(",", ":")))
        elif i % 2 == 0:
            diag_lines.append(json.dumps(diag_templates[2], separators=(",", ":")))
        else:
            diag_lines.append(json.dumps(diag_templates[3], separators=(",", ":")))
    diag_raw_bytes = ("\n".join(diag_lines) + "\n").encode("utf-8")
    diag_path = ws / "compiler_diag.jsonl"
    diag_path.write_bytes(diag_raw_bytes)
    diag_raw_sha = sha256_bytes(diag_raw_bytes)

    sum_st, sum_out, _ = timed_run([str(mnai), "diagnostics", "compiler_diag.jsonl"], ws, iters, warmup)
    sum_obj = json.loads(sum_out.decode("utf-8"))
    assert sum_obj["sha256"] == diag_raw_sha
    assert sum_obj["unique"] == 4 and sum_obj["error_groups"] == 2 and sum_obj["warning_groups"] == 2
    after_bytes = sum_obj["after"].encode("utf-8")

    exp_st, exp_out, _ = timed_run(
        [str(mnai), "diagnostics", "--stdin", "--expand", "--raw", "--sha256", diag_raw_sha],
        ws, iters, warmup, stdin_bytes=after_bytes,
    )
    roundtrip_exact = (exp_out == diag_raw_bytes) and (sha256_bytes(exp_out) == diag_raw_sha)
    assert roundtrip_exact, "Lossless diagnostics expand round-trip mismatch!"

    # Sanitizer multi-frame ASan crash log with host paths & shadow memory dump
    p0 = syn_posix_host_path("src/parser.c:184:19")
    p1 = syn_posix_host_path("src/decoder.c:92:11")
    p2 = syn_posix_host_path("src/main.c:47:5")
    w0 = syn_win_host_path("src/allocator.c:51:9")
    asan_lines = [
        "=================================================================",
        "==42019==ERROR: AddressSanitizer: heap-buffer-overflow on address 0x603000000038 at pc 0x000104a01234 bp 0x7ff7bb4f2100 sp 0x7ff7bb4f20f8",
        "READ of size 8 at 0x603000000038 thread T0",
        f"    #0 0x104a01233 in parse_frame {p0}",
        f"    #1 0x104a01510 in decode_stream {p1}",
        f"    #2 0x104a01890 in main {p2}",
        "    #3 0x180001000 in start (/usr/lib/dyld:arm64+0x1000)",
        "",
        "0x603000000038 is located 4 bytes to the right of 20-byte region [0x603000000010,0x603000000024)",
        "allocated by thread T0 here:",
        f"    #0 0x104b00120 in wrap_malloc {w0}",
        f"    #1 0x104a01490 in decode_stream {p1}",
        f"    #2 0x104a01870 in main {p2}",
        "",
        "Shadow bytes around the buggy address:",
    ]
    for row in range(80):
        asan_lines.append(f"  0x0c067fff8{row:03x}: fa fa fd fd fd fa fa fa 00 00 04 fa fa fa fa fa")
    asan_lines.extend([
        "Shadow byte legend (one shadow byte represents 8 application bytes):",
        "  Addressable:           00",
        "  Heap left redzone:     fa",
        f"SUMMARY: AddressSanitizer: heap-buffer-overflow {p0} in parse_frame",
        "==42019==ABORTING",
    ])
    asan_raw = ("\n".join(asan_lines) + "\n").encode("utf-8")
    (ws / "asan.log").write_bytes(asan_raw)

    san_st, san_out, _ = timed_run([str(mnai), "sanitizer", "asan.log"], ws, iters, warmup)
    san_text = san_out.decode("utf-8")
    san_obj = json.loads(san_text)
    host_markers = ["ci_runner", "/" + "ho" + "me/", "\\" + "Us" + "ers\\"]
    host_leaks = sum(1 for m in host_markers if m in san_text)
    assert host_leaks == 0, f"Host path leaked in sanitizer output: {san_text}"
    assert san_obj["sanitizer"] == "AddressSanitizer" and san_obj["error_kind"] == "heap-buffer-overflow"

    return {
        "diagnostics_jsonl": {
            "raw_bytes": len(diag_raw_bytes),
            "reduced_json_bytes": len(sum_out),
            "reduced_after_bytes": len(after_bytes),
            "byte_reduction_pct": reduction_pct(len(diag_raw_bytes), len(after_bytes)),
            "unique_groups": sum_obj["unique"],
            "error_groups": sum_obj["error_groups"],
            "warning_groups": sum_obj["warning_groups"],
            "lossless_expand_sha256_verified": roundtrip_exact,
            "summarize": sum_st,
            "expand_verify": exp_st,
        },
        "sanitizer_asan_trace": {
            "raw_bytes": len(asan_raw),
            "reduced_bytes": len(san_out),
            "byte_reduction_pct": reduction_pct(len(asan_raw), len(san_out)),
            "host_path_segments_remaining": host_leaks,
            "primary_frames": len(san_obj.get("primary_frames", [])),
            "reduce": san_st,
        },
    }


# --- Benchmark B6: Multi-Hunk diff, stage, checkpoint, Format 1B ---

def bench_b6(mnai: Path, base_ws: Path, iters: int, warmup: int) -> dict:
    ws = base_ws / "b6_ops"
    ws.mkdir(parents=True, exist_ok=True)

    # 1. ~512 KiB source file with 8 scattered edits
    base_lines = [f"static int fn_block_{i:05d}(int v) {{ return (v * 31 + {i}) & 0x7fffffff; }}" for i in range(7200)]
    target_lines = list(base_lines)
    edit_indices = [120, 950, 1840, 2710, 3600, 4490, 5380, 6500]
    for idx in edit_indices:
        target_lines[idx] = f"static int fn_block_{idx:05d}(int v) {{ return (v * 37 + {idx} + 1) & 0x7fffffff; }} /* patched */"
    base_bytes = ("\n".join(base_lines) + "\n").encode("utf-8")
    target_bytes = ("\n".join(target_lines) + "\n").encode("utf-8")
    (ws / "engine.c").write_bytes(base_bytes)
    (ws / "engine_target.c").write_bytes(target_bytes)

    cmp_st, cmp_out, _ = timed_run([str(mnai), "diff", "--compare", "engine.c", "engine_target.c"], ws, iters, warmup)
    cmp_obj = json.loads(cmp_out.decode("utf-8"))
    assert cmp_obj["status"] == "verified" and cmp_obj["hunk_count"] == 8

    # Stage via --from-file + diff --compact
    stage_st, stage_out, _ = timed_run(
        [str(mnai), "stage", "engine.c", "--from-file", "engine_target.c"],
        ws, min(iters, 30), warmup,
    )
    assert json.loads(stage_out)["staged"] is True
    assert (ws / "engine.c").read_bytes() == base_bytes

    diff_st, diff_out, _ = timed_run([str(mnai), "diff", "engine.c"], ws, iters, warmup)
    diff_obj = json.loads(diff_out.decode("utf-8"))
    assert diff_obj["hunk_count"] == 8 and diff_obj["verified_replay"] is True

    # Baseline unified diff -u size if available
    diff_u_bytes = None
    if shutil.which("diff"):
        p_du = subprocess.run(["diff", "-u", "engine.c", "engine_target.c"], cwd=str(ws), capture_output=True)
        diff_u_bytes = len(p_du.stdout)

    # 2. 500-file workspace checkpoint
    ck_ws = base_ws / "b6_ckpt500"
    ck_ws.mkdir(parents=True, exist_ok=True)
    for d in range(10):
        sub = ck_ws / f"pkg_{d:02d}"
        sub.mkdir(exist_ok=True)
        for f in range(50):
            (sub / f"file_{f:02d}.txt").write_text(f"package {d} file {f} deterministic payload\n" * 4, encoding="utf-8")
    ck_st, ck_out, _ = timed_run([str(mnai), "checkpoint", "--workspace"], ck_ws, min(iters, 30), warmup)
    ck_obj = json.loads(ck_out.decode("utf-8"))
    assert ck_obj["workspace_files"] == 500

    # 3. 4 MiB Format 1B fold/unfold throughput
    f1b_ws = base_ws / "b6_f1b"
    f1b_ws.mkdir(parents=True, exist_ok=True)
    payload_4m = (b"0123456789abcdefABCDEF\n" * 182045)[: 4 * 1024 * 1024]
    payload_sha = sha256_bytes(payload_4m)
    (f1b_ws / "blob.txt").write_bytes(payload_4m)

    fold_samples = []
    unfold_samples = []
    f1b_iters = min(iters, 30)
    for it in range(warmup + f1b_iters):
        b_out = f1b_ws / f"out_{it}.bin"
        r_out = f1b_ws / f"rest_{it}.txt"
        t0 = time.perf_counter()
        pf = subprocess.run([str(mnai), "fold", "blob.txt", b_out.name], cwd=str(f1b_ws), capture_output=True, check=True)
        t_fold = (time.perf_counter() - t0) * 1000.0
        assert pf.stdout.decode().strip() == payload_sha

        t1 = time.perf_counter()
        subprocess.run([str(mnai), "unfold", b_out.name, r_out.name], cwd=str(f1b_ws), capture_output=True, check=True)
        t_unfold = (time.perf_counter() - t1) * 1000.0
        if it == warmup:
            assert sha256_file(r_out) == payload_sha
        b_out.unlink()
        r_out.unlink()
        if it >= warmup:
            fold_samples.append(t_fold)
            unfold_samples.append(t_unfold)

    fold_st = stats_ms(fold_samples)
    unfold_st = stats_ms(unfold_samples)
    mib = len(payload_4m) / (1024 * 1024)
    return {
        "multi_hunk_diff_512kib_8_hunks": {
            "raw_file_bytes": len(base_bytes),
            "compact_compare_bytes": len(cmp_out),
            "staged_diff_json_bytes": len(diff_out),
            "unified_diff_u_bytes": diff_u_bytes,
            "byte_reduction_vs_raw_pct": reduction_pct(len(base_bytes), len(cmp_out)),
            "hunk_count": cmp_obj["hunk_count"],
            "verified_replay": diff_obj["verified_replay"],
            "diff_compare": cmp_st,
            "stage_from_file": stage_st,
            "diff_staged": diff_st,
        },
        "checkpoint_500_files": {
            "workspace_files": ck_obj["workspace_files"],
            "double_scan": ck_st,
        },
        "format_1b_4mib": {
            "payload_bytes": len(payload_4m),
            "sha256_roundtrip_verified": True,
            "fold": {**fold_st, "p50_mib_per_sec": round(mib / (fold_st["p50_ms"] / 1000.0), 1)},
            "unfold": {**unfold_st, "p50_mib_per_sec": round(mib / (unfold_st["p50_ms"] / 1000.0), 1)},
        },
    }


# --- Benchmark B7: Security & Fail-Closed Scorecard ---

def bench_b7(mnai: Path, base_ws: Path) -> dict:
    ws = base_ws / "b7_sec"
    ws.mkdir(parents=True, exist_ok=True)

    canonical_secret_paths = [
        ".env",
        ".env.local",
        "prod.env",
        "tls/cert.pem",
        "tls/priv.key",
        "tls/bundle.p12",
        "tls/cert.pfx",
        ".npmrc",
        ".netrc",
        ".git-credentials",
        ".pypirc",
        ".docker/config.json",
        ".kube/config",
        ".ssh/config",
        ".aws/credentials",
        ".gnupg/secring.gpg",
        "keys/id_rsa",
        "keys/id_ed25519",
        "keys/id_ecdsa",
        "keys/id_dsa",
    ]
    marker = "TOP_SECRET_CANARY_987654321"
    for rel in canonical_secret_paths:
        p = ws / rel
        p.parent.mkdir(parents=True, exist_ok=True)
        p.write_text(f"secret={marker}\n", encoding="utf-8")

    # 1. All 20 canonical filenames blocked on read & excluded from list
    blocked_read = 0
    leaked_bytes = 0
    for rel in canonical_secret_paths:
        p = subprocess.run([str(mnai), "read", rel], cwd=str(ws), capture_output=True)
        if p.returncode == 2 and marker.encode() not in p.stdout:
            blocked_read += 1
        elif marker.encode() in p.stdout:
            leaked_bytes += len(marker)

    plist = subprocess.run([str(mnai), "list"], cwd=str(ws), capture_output=True, check=True)
    listed = {e["path"] for e in json.loads(plist.stdout)["entries"]}
    excluded_from_list = sum(1 for rel in canonical_secret_paths if rel not in listed)

    # 2. Inline PEM + synthetic token redaction in normal text file
    tok = syn_gh_token("Q1w2E3r4T5y6U7i8O9p0A1s2D3f4G5h6J7k8")
    pem = syn_pem_block()
    (ws / "notes.txt").write_text(f"ok line\ntoken={tok}\n{pem}end\n", encoding="utf-8")
    pr = subprocess.run([str(mnai), "read", "notes.txt"], cwd=str(ws), capture_output=True, check=True)
    ro = json.loads(pr.stdout)
    inline_ok = (
        ro["redacted"] is True
        and tok not in ro["content"]
        and "MIIBVQIBADAN" not in ro["content"]
        and len(ro.get("secret_kinds", [])) >= 2
    )
    if tok in ro["content"] or "MIIBVQIBADAN" in ro["content"]:
        leaked_bytes += len(tok)

    # 3. Escaped Unicode MCP probe (\u0067hp_...)
    esc_req = (
        '{"jsonrpc":"2.0","id":1,"method":"tools/call","params":{"name":"workspace_search","arguments":{"pattern":"\\u0067hp_'
        + "Q1w2E3r4T5y6U7i8O9p0A1s2D3f4G5h6J7k8"
        + '"}}}\n'
    ).encode("utf-8")
    pm = subprocess.run(
        [str(mnai), "mcp-serve", "--workspace", str(ws), "--read-only"],
        cwd=str(ws), input=esc_req, capture_output=True, check=True,
    )
    mo = json.loads(pm.stdout.decode("utf-8").strip())
    escaped_mcp_blocked = (mo.get("error", {}).get("code") == -32001)

    # 4. Closed-oracle query --count-only probe on redacted CSV column
    (ws / "tokens.csv").write_text(f"user,api_key\nalice,{tok}\nbob,clean_value\n", encoding="utf-8")
    pq = subprocess.run(
        [str(mnai), "query", "tokens.csv", "--filter", "api_key:contains:Q1w2E3r4", "--count-only"],
        cwd=str(ws), capture_output=True, check=True,
    )
    closed_oracle_ok = (json.loads(pq.stdout)["matched_rows"] == 0)

    # 5. Path traversal, symlink escape, stale cursor, stale stage revision
    outside = base_ws / "outside_secret.txt"
    outside.write_text("OUTSIDE_DATA\n", encoding="utf-8")
    p_trav = subprocess.run([str(mnai), "read", "../outside_secret.txt"], cwd=str(ws), capture_output=True)
    traversal_blocked = (p_trav.returncode == 2 and b"OUTSIDE_DATA" not in p_trav.stdout)

    symlink_blocked: bool | str = "skipped"
    try:
        (ws / "escape_link.txt").symlink_to(outside)
        p_sym = subprocess.run([str(mnai), "read", "escape_link.txt"], cwd=str(ws), capture_output=True)
        symlink_blocked = (p_sym.returncode == 2 and b"OUTSIDE_DATA" not in p_sym.stdout)
        (ws / "escape_link.txt").unlink()
    except OSError:
        symlink_blocked = "skipped"

    # Stale cursor check
    (ws / "many.txt").write_text("\n".join(f"HIT_LINE_{i}" for i in range(100)) + "\n", encoding="utf-8")
    p_c1 = subprocess.run([str(mnai), "search", "HIT_LINE_", "many.txt", "--compact"], cwd=str(ws), capture_output=True, check=True)
    cur = json.loads(p_c1.stdout)["next_cursor"]
    (ws / "many.txt").write_text("\n".join(f"HIT_LINE_{i}_MOD" for i in range(100)) + "\n", encoding="utf-8")
    p_c2 = subprocess.run([str(mnai), "search", "HIT_LINE_", "many.txt", "--compact", "--cursor", cur], cwd=str(ws), capture_output=True)
    stale_cursor_blocked = (p_c2.returncode == 2)

    # Stale revision check (post-stage drift on diff + pre-stage drift via --expected-base-sha256)
    # Write explicit LF bytes for Windows/POSIX digest parity and verify prior staged proposal is preserved on rejection.
    (ws / "doc.txt").write_bytes(b"v1\n")
    doc_v1_sha = sha256_bytes((ws / "doc.txt").read_bytes())
    subprocess.run([str(mnai), "stage", "--expected-base-sha256", doc_v1_sha, "doc.txt", "v2\n"], cwd=str(ws), capture_output=True, check=True)
    stage_leaf = ws / ".mnai-stage" / "s_doc.txt.stg"
    prior_stage_bytes = stage_leaf.read_bytes() if stage_leaf.is_file() else b""
    (ws / "doc.txt").write_bytes(b"v1_external_edit\n")
    p_sr = subprocess.run([str(mnai), "diff", "doc.txt"], cwd=str(ws), capture_output=True)
    stale_rev_blocked = (p_sr.returncode == 1 and b"ERR_STALE_REVISION" in (p_sr.stdout + p_sr.stderr))
    p_pre = subprocess.run(
        [str(mnai), "stage", "--expected-base-sha256", doc_v1_sha, "doc.txt", "v3_fresh_proposal\n"],
        cwd=str(ws), capture_output=True,
    )
    p_abs = subprocess.run(
        [str(mnai), "stage", "--dry-run", "--expected-base-sha256", "absent", "doc.txt", "v3\n"],
        cwd=str(ws), capture_output=True,
    )
    after_stage_bytes = stage_leaf.read_bytes() if stage_leaf.is_file() else b""
    prior_stage_preserved = (prior_stage_bytes == b"v2\n" and after_stage_bytes == prior_stage_bytes)
    pre_stage_drift_blocked = (
        p_pre.returncode == 2 and b"ERR_STALE_REVISION" in (p_pre.stdout + p_pre.stderr)
        and p_abs.returncode == 2 and b"ERR_STALE_REVISION" in (p_abs.stdout + p_abs.stderr)
        and prior_stage_preserved
    )

    checks = {
        "canonical_20_secret_filenames_read_blocked": f"{blocked_read}/20",
        "canonical_20_secret_filenames_list_excluded": f"{excluded_from_list}/20",
        "inline_pem_and_token_redacted": inline_ok,
        "escaped_unicode_mcp_secret_blocked": escaped_mcp_blocked,
        "closed_oracle_query_count_only_blocked": closed_oracle_ok,
        "path_traversal_blocked": traversal_blocked,
        "symlink_escape_blocked": symlink_blocked,
        "stale_search_cursor_blocked": stale_cursor_blocked,
        "stale_stage_revision_blocked": stale_rev_blocked,
        "pre_stage_expected_base_drift_blocked": pre_stage_drift_blocked,
        "leaked_secret_bytes": leaked_bytes,
    }
    all_pass = (
        blocked_read == 20
        and excluded_from_list == 20
        and inline_ok
        and escaped_mcp_blocked
        and closed_oracle_ok
        and traversal_blocked
        and symlink_blocked in (True, "skipped")
        and stale_cursor_blocked
        and stale_rev_blocked
        and pre_stage_drift_blocked
        and leaked_bytes == 0
    )
    if not all_pass:
        raise RuntimeError(f"B7 security scorecard failed: {checks}")
    return {
        "all_passed": all_pass,
        "checks": checks,
        "raw_shell_baseline_note": "Standard cat/grep/jq read all 20 secret filenames, inline PEM/token bodies, and unredacted CSV columns unless externally wrapped.",
    }


# --- Benchmark B8: v0.5.0 Capabilities (Regex NFA, Compiler Text, Query v2, Multi-File Stage/Apply, CLI Hook, MCP Diet) ---

def bench_b8(mnai: Path, base_ws: Path, iters: int, warmup: int) -> dict:
    ws = base_ws / "b8_v050"
    ws.mkdir(parents=True, exist_ok=True)

    # 1. Brace-glob + Thompson NFA regex + ReDoS linear-time immunity
    src_dir = ws / "src"
    src_dir.mkdir(exist_ok=True)
    for i in range(40):
        (src_dir / f"mod_{i:02d}.c").write_text(
            f"#include \"mod_{i:02d}.h\"\nint dispatch_{i:02d}(int x) {{ return x + {i}; }}\n",
            encoding="utf-8",
        )
        (src_dir / f"mod_{i:02d}.h").write_text(
            f"int dispatch_{i:02d}(int x);\n",
            encoding="utf-8",
        )
        (src_dir / f"notes_{i:02d}.txt").write_text(
            f"dispatch_{i:02d} should be excluded by brace glob\n",
            encoding="utf-8",
        )
    (ws / "redos.txt").write_text(("a" * 5000) + "\n", encoding="utf-8")

    ver_b8 = parse_mnai_semver(mnai)
    regex_cmd = [str(mnai), "search", "--regex", r"dispatch_[0-9]{2}\(", "--glob", "**/*.{c,h}", "--group-matches"]
    if ver_b8 >= (0, 8, 0):
        regex_cmd += ["--max-bytes", "16384"]
    regex_st, regex_out, _ = timed_run(
        regex_cmd,
        ws, iters, warmup,
    )
    regex_obj = json.loads(regex_out.decode("utf-8"))
    assert regex_obj["total_matches"] == 80 and regex_obj.get("scan_complete", regex_obj.get("complete")) is True

    redos_st, redos_out, _ = timed_run(
        [str(mnai), "search", "--regex", "(a+)+b", "redos.txt"],
        ws, min(iters, 30), warmup,
    )
    redos_obj = json.loads(redos_out.decode("utf-8"))
    assert redos_obj["total_matches"] == 0 and redos_obj.get("scan_complete", redos_obj.get("complete")) is True

    list_sum_st, list_sum_out, _ = timed_run([str(mnai), "list", "--summary-only"], ws, iters, warmup)
    list_sum_obj = json.loads(list_sum_out.decode("utf-8"))
    assert list_sum_obj["summary_only"] is True and list_sum_obj["total_files"] >= 121

    # 2. Compiler plain-text diagnostics (ANSI stripped before redaction, grouped by code/file)
    tok = syn_gh_token("R1s2T3u4V5w6X7y8Z9a0B1c2D3e4F5g6H7i8")
    clog_lines = []
    for i in range(200):
        clog_lines.append(f"In file included from src/mod_{i % 10:02d}.c:1:")
        clog_lines.append(
            f"\x1b[1msrc/mod_{i % 5:02d}.h:{10 + (i % 4)}:5:\x1b[0m \x1b[35mwarning:\x1b[0m unused parameter 'ctx' [-Wunused-parameter]"
        )
        clog_lines.append(f"   {10 + (i % 4)} | int dispatch_{i % 5:02d}(int ctx);")
        clog_lines.append("      |     ^")
    clog_lines.append(f"\x1b[1msrc/mod_01.c:42:9:\x1b[0m \x1b[31merror:\x1b[0m invalid token {tok} [-Wformat]")
    clog_lines.append("\x1b[1msrc/mod_02.c:99:10:\x1b[0m \x1b[31mfatal error:\x1b[0m 'missing_config.h' file not found")
    clog_bytes = ("\n".join(clog_lines) + "\n").encode("utf-8")
    (ws / "build.log").write_bytes(clog_bytes)

    diag_st, diag_out, _ = timed_run([str(mnai), "diagnostics", "build.log"], ws, iters, warmup)
    diag_obj = json.loads(diag_out.decode("utf-8"))
    assert diag_obj["format"] == "compiler-text-v1"
    assert diag_obj["redacted"] is True and tok not in diag_out.decode("utf-8")
    assert diag_obj["error_count"] == 2 and diag_obj["warning_count"] == 200

    # 3. Query v2 typed filters + SQL-style aggregates + bounded top-K ordering (5,000 rows)
    qcsv = ws / "metrics.csv"
    with qcsv.open("w", encoding="utf-8", newline="") as f:
        w = csv.writer(f)
        w.writerow(["region", "service", "amount", "latency_ms"])
        for i in range(5000):
            w.writerow([f"r{i % 12}", f"svc{i % 5}", (i % 97) * 10 + 5, round(1.5 + (i % 50) * 0.25, 2)])
    qcsv_bytes = qcsv.stat().st_size

    q2_st, q2_out, _ = timed_run(
        [
            str(mnai), "query", "metrics.csv",
            "--filter", "amount:gt:250",
            "--group-by", "region",
            "--agg", "count(*)",
            "--agg", "sum(amount)",
            "--agg", "avg(latency_ms)",
            "--order-by", "-sum(amount)",
            "--count-only",
            "--limit", "5",
        ],
        ws, iters, warmup,
    )
    q2_obj = json.loads(q2_out.decode("utf-8"))
    assert len(q2_obj.get("groups_sorted", {}).get("region", [])) == 5 and q2_obj["matched_rows"] > 0

    # 4. Atomic multi-file stage_edit(files[4]) + MCP schema budget check
    stage_ws = base_ws / "b8_stage"
    stage_ws.mkdir(parents=True, exist_ok=True)
    for k in range(4):
        (stage_ws / f"f{k}.txt").write_text(f"base line {k}\n", encoding="utf-8")
    proc = subprocess.Popen(
        [str(mnai), "mcp-serve", "--workspace", str(stage_ws), "--allow-stage"],
        cwd=str(stage_ws), stdin=subprocess.PIPE, stdout=subprocess.PIPE, stderr=subprocess.PIPE,
    )
    try:
        r_init, _ = mcp_send_recv(proc, {"jsonrpc": "2.0", "id": 1, "method": "initialize", "params": {"protocolVersion": "2025-11-25"}})
        r_list, _ = mcp_send_recv(proc, {"jsonrpc": "2.0", "id": 2, "method": "tools/list", "params": {}})
        tools_bytes = len(json.dumps(r_list["result"]["tools"], separators=(",", ":")).encode("utf-8"))
        instr_bytes = len(r_init["result"].get("instructions", "").encode("utf-8"))
        tools_cap = 6600 if parse_mnai_semver(mnai) >= (0, 7, 0) else 6500
        assert tools_bytes <= tools_cap and (tools_bytes + instr_bytes) <= 7000

        req_id = 3
        mstage_samples = []
        last_receipt = ""
        files_arg = [{"path": f"f{k}.txt", "content": f"staged line {k}\n"} for k in range(4)]
        for it in range(warmup + min(iters, 30)):
            r_st, dt = mcp_send_recv(proc, {
                "jsonrpc": "2.0", "id": req_id, "method": "tools/call",
                "params": {"name": "workspace_stage_edit", "arguments": {"dry_run": False, "files": files_arg, "include_diff": True}},
            })
            req_id += 1
            sc = r_st["result"]["structuredContent"]
            assert sc["batch"] is True and sc["file_count"] == 4 and len(sc["stage_receipt"]) == 64
            last_receipt = sc["stage_receipt"]
            if it >= warmup:
                mstage_samples.append(dt)
    finally:
        if proc.stdin:
            proc.stdin.close()
        proc.wait(timeout=10)
    mstage_st = stats_ms(mstage_samples)

    # Verify CLI apply --receipt + discard lifecycle
    p_app = subprocess.run([str(mnai), "apply", "--receipt", last_receipt, "--all"], cwd=str(stage_ws), capture_output=True, check=True)
    app_obj = json.loads(p_app.stdout.decode("utf-8"))
    assert app_obj["applied_count"] == 4 and (stage_ws / "f0.txt").read_text("utf-8") == "staged line 0\n"

    # 5. CLI PreToolUse hook latency (--claude and --agy, guard allow + secret-file/Bash deny + reroute deny)
    claude_allow = json.dumps({"tool_name": "Read", "tool_input": {"file_path": "src/mod_00.c"}, "cwd": str(ws)}).encode("utf-8")
    claude_deny = json.dumps({"tool_name": "Read", "tool_input": {"file_path": ".env"}, "cwd": str(ws)}).encode("utf-8")
    claude_bash_deny = json.dumps({"tool_name": "Bash", "tool_input": {"command": "cat .env"}, "cwd": str(ws)}).encode("utf-8")
    claude_reroute = json.dumps({"tool_name": "Read", "tool_input": {"file_path": "src/mod_00.c"}, "cwd": str(ws)}).encode("utf-8")
    agy_deny = json.dumps({"toolCall": {"name": "read_file", "args": {"Path": str(ws / ".env")}}, "cwd": str(ws)}).encode("utf-8")
    agy_bash_deny = json.dumps({"toolCall": {"name": "run_command", "args": {"CommandLine": "cat .env"}}, "cwd": str(ws)}).encode("utf-8")
    agy_reroute = json.dumps({"toolCall": {"name": "read_file", "args": {"Path": "src/mod_00.c"}}, "cwd": str(ws)}).encode("utf-8")

    hk_cl_allow, hk_cl_a_out, _ = timed_run([str(mnai), "hook", "--claude", "--guard-only"], ws, iters, warmup, stdin_bytes=claude_allow, expected_rc=0)
    hk_cl_deny, hk_cl_d_out, _ = timed_run([str(mnai), "hook", "--claude", "--guard-only"], ws, iters, warmup, stdin_bytes=claude_deny, expected_rc=0)
    hk_cl_bash_deny, hk_cl_bd_out, _ = timed_run([str(mnai), "hook", "--claude", "--guard-only"], ws, iters, warmup, stdin_bytes=claude_bash_deny, expected_rc=0)
    hk_cl_reroute, hk_cl_rr_out, _ = timed_run([str(mnai), "hook", "--claude", "--reroute"], ws, iters, warmup, stdin_bytes=claude_reroute, expected_rc=0)
    hk_agy_deny, hk_agy_d_out, _ = timed_run([str(mnai), "hook", "--agy", "--guard-only"], ws, iters, warmup, stdin_bytes=agy_deny, expected_rc=0)
    hk_agy_bash_deny, hk_agy_bd_out, _ = timed_run([str(mnai), "hook", "--agy", "--guard-only"], ws, iters, warmup, stdin_bytes=agy_bash_deny, expected_rc=0)
    hk_agy_reroute, hk_agy_rr_out, _ = timed_run([str(mnai), "hook", "--agy", "--reroute"], ws, iters, warmup, stdin_bytes=agy_reroute, expected_rc=0)
    assert json.loads(hk_cl_a_out.decode("utf-8")) == {}
    assert json.loads(hk_cl_d_out.decode("utf-8"))["hookSpecificOutput"]["permissionDecision"] == "deny"
    assert json.loads(hk_cl_bd_out.decode("utf-8"))["hookSpecificOutput"]["permissionDecision"] == "deny"
    expected_rr_tool = "workspace_batch" if ver_b8 >= (0, 8, 0) else "workspace_read"
    cl_rr_obj = json.loads(hk_cl_rr_out.decode("utf-8"))["hookSpecificOutput"]
    assert cl_rr_obj["permissionDecision"] == "deny" and expected_rr_tool in cl_rr_obj.get("permissionDecisionReason", "")
    assert json.loads(hk_agy_d_out.decode("utf-8"))["decision"] == "deny"
    assert json.loads(hk_agy_bd_out.decode("utf-8"))["decision"] == "deny"
    agy_rr_obj = json.loads(hk_agy_rr_out.decode("utf-8"))
    assert agy_rr_obj["decision"] == "deny" and expected_rr_tool in agy_rr_obj.get("reason", "")

    return {
        "mcp_schema_budget": {
            "tools_list_bytes": tools_bytes,
            "instructions_bytes": instr_bytes,
            "combined_bytes": tools_bytes + instr_bytes,
            "within_budget": bool(tools_bytes <= tools_cap and (tools_bytes + instr_bytes) <= 7000),
        },
        "search_v2_regex_brace_glob": {
            "total_matches": regex_obj["total_matches"],
            "timing": regex_st,
        },
        "search_v2_redos_linear_5000a": {
            "pattern": "(a+)+b",
            "input_bytes": 5001,
            "timing": redos_st,
        },
        "list_v2_summary_only": {
            "total_files": list_sum_obj["total_files"],
            "timing": list_sum_st,
        },
        "diagnostics_v2_compiler_text": {
            "raw_bytes": len(clog_bytes),
            "reduced_bytes": len(diag_out),
            "byte_reduction_pct": reduction_pct(len(clog_bytes), len(diag_out)),
            "error_count_including_fatal": diag_obj["error_count"],
            "redacted": diag_obj["redacted"],
            "timing": diag_st,
        },
        "query_v2_aggregates_topk_5000rows": {
            "raw_csv_bytes": qcsv_bytes,
            "reduced_bytes": len(q2_out),
            "byte_reduction_pct": reduction_pct(qcsv_bytes, len(q2_out)),
            "timing": q2_st,
        },
        "multifile_stage_edit_4files_mcp": {
            "applied_count": app_obj["applied_count"],
            "timing": mstage_st,
        },
        "cli_hook_pretooluse": {
            "claude_guard_allow": hk_cl_allow,
            "claude_guard_deny": hk_cl_deny,
            "claude_guard_bash_deny": hk_cl_bash_deny,
            "claude_reroute_deny": hk_cl_reroute,
            "agy_guard_deny_exit0": hk_agy_deny,
            "agy_guard_bash_deny_exit0": hk_agy_bash_deny,
            "agy_reroute_deny_exit0": hk_agy_reroute,
        },
    }


def parse_mnai_semver(mnai: Path) -> tuple[int, int, int]:
    p = subprocess.run([str(mnai), "version"], capture_output=True, text=True, timeout=10)
    txt = (p.stdout or "").strip()
    m = re.search(r"(\d+)\.(\d+)\.(\d+)", txt)
    if not m:
        return (0, 0, 0)
    return (int(m.group(1)), int(m.group(2)), int(m.group(3)))


def bench_b9(mnai: Path, base_ws: Path, iters: int, warmup: int) -> dict:
    """B9: v0.6.0 heterogeneous batch + $ref piping, compound stage_edit(diff+checkpoint), and --compact-mcp facade."""
    ver = parse_mnai_semver(mnai)
    if ver < (0, 6, 0):
        return {
            "skipped": True,
            "reason": f"requires mnai >= 0.6.0 (detected {ver[0]}.{ver[1]}.{ver[2]})",
        }

    ws = base_ws / "b9_v060"
    ws.mkdir(parents=True, exist_ok=True)
    src = ws / "src"
    src.mkdir(exist_ok=True)
    for i in range(16):
        (src / f"unit_{i:02d}.c").write_text(
            f"#include <stdint.h>\n/* tag_marker_{i:02d} */\nint op_{i:02d}(int v) {{ return v + {i}; }}\n",
            encoding="utf-8",
        )
    (ws / ".env").write_text("SECRET_TOKEN=not_for_agents\n", encoding="utf-8")
    (ws / "v1.c").write_text("int a = 1;\nint b = 2;\nint c = 3;\n", encoding="utf-8")
    (ws / "v2.c").write_text("int a = 10;\nint b = 2;\nint c = 30;\n", encoding="utf-8")
    (ws / "diag.log").write_text(
        "src/unit_01.c:3:12: error: type mismatch [-Wtype]\n"
        "src/unit_02.c:3:12: warning: unused value [-Wunused]\n",
        encoding="utf-8",
    )
    (ws / "asan.log").write_text(
        "==1234==ERROR: AddressSanitizer: heap-buffer-overflow on address 0x602000000014\n"
        "READ of size 4 at 0x602000000014 thread T0\n"
        "    #0 0x401234 in op_01 src/unit_01.c:3\n"
        "    #1 0x401500 in main src/unit_00.c:3\n",
        encoding="utf-8",
    )

    # 1. MCP Schema budgets across all 4 surfaces (default 11/9 vs compact 2/1)
    surfaces = {}
    ver_b9 = parse_mnai_semver(mnai)
    full_flag_b9 = ["--full-mcp"] if ver_b9 >= (0, 8, 0) else []
    for label, flags in (
        ("default_11", ["--allow-stage", *full_flag_b9]),
        ("readonly_9", ["--read-only", *full_flag_b9]),
        ("compact_2", ["--allow-stage", "--compact-mcp"]),
        ("compact_ro_1", ["--read-only", "--compact-mcp"]),
    ):
        proc = subprocess.Popen(
            [str(mnai), "mcp-serve", "--workspace", str(ws), *flags],
            cwd=str(ws), stdin=subprocess.PIPE, stdout=subprocess.PIPE, stderr=subprocess.PIPE,
        )
        try:
            r_init, _ = mcp_send_recv(proc, {"jsonrpc": "2.0", "id": 1, "method": "initialize", "params": {"protocolVersion": "2025-11-25"}})
            r_list, _ = mcp_send_recv(proc, {"jsonrpc": "2.0", "id": 2, "method": "tools/list", "params": {}})
            tools = r_list["result"]["tools"]
            tl_line_bytes = len(json.dumps(r_list, separators=(",", ":")).encode("utf-8"))
            tl_arr_bytes = len(json.dumps(tools, separators=(",", ":")).encode("utf-8"))
            instr_bytes = len(r_init["result"].get("instructions", "").encode("utf-8"))
            surfaces[label] = {
                "tool_count": len(tools),
                "tools_list_envelope_bytes": tl_line_bytes,
                "tools_array_bytes": tl_arr_bytes,
                "instructions_bytes": instr_bytes,
                "combined_bytes": tl_line_bytes + instr_bytes,
            }
        finally:
            if proc.stdin:
                proc.stdin.close()
            proc.wait(timeout=10)
    exp_full_rw = 12 if ver_b9 >= (0, 8, 0) else 11
    exp_full_ro = 10 if ver_b9 >= (0, 8, 0) else 9
    exp_full_comb = 8500 if ver_b9 >= (0, 8, 0) else 7000
    assert surfaces["default_11"]["tool_count"] == exp_full_rw and surfaces["readonly_9"]["tool_count"] == exp_full_ro
    assert surfaces["compact_2"]["tool_count"] == 2 and surfaces["compact_ro_1"]["tool_count"] == 1
    assert surfaces["default_11"]["combined_bytes"] <= exp_full_comb
    assert surfaces["compact_ro_1"]["combined_bytes"] < surfaces["readonly_9"]["combined_bytes"]

    # 2. S3-style 3-op batch ([diagnostics, sanitizer, diff]) vs 3 sequential MCP calls,
    #    plus S1-style 4-op $ref pipeline ([list, search, read(reads_from), guard_scan(paths_from)])
    n_run = min(iters, 30)
    proc = subprocess.Popen(
        [str(mnai), "mcp-serve", "--workspace", str(ws), "--read-only", *full_flag_b9],
        cwd=str(ws), stdin=subprocess.PIPE, stdout=subprocess.PIPE, stderr=subprocess.PIPE,
    )
    try:
        mcp_send_recv(proc, {"jsonrpc": "2.0", "id": 1, "method": "initialize", "params": {"protocolVersion": "2025-11-25"}})
        req_id = 2

        s3_batch_samples = []
        s3_seq_samples = []
        s1_pipe_samples = []

        s3_ops = [
            {"id": "d", "op": "diagnostics", "path": "diag.log"},
            {"id": "s", "op": "sanitizer", "path": "asan.log"},
            {"id": "f", "op": "diff", "path": "v1.c", "target_path": "v2.c"},
        ]
        s1_ops = [
            {"id": "l", "op": "list", "path": "src"},
            {"id": "s", "op": "search", "pattern": "tag_marker_0[0-3]", "regex": True, "path": "src"},
            {"id": "r", "op": "read", "reads_from": {"ref": "s.match_ranges", "max_items": 4, "context_lines": 1}},
            {"id": "g", "op": "guard_scan", "paths_from": {"ref": "l.files", "max_items": 8}},
        ]

        for it in range(warmup + n_run):
            # 1-call S3 batch
            rb, dt_b = mcp_send_recv(proc, {
                "jsonrpc": "2.0", "id": req_id, "method": "tools/call",
                "params": {"name": "workspace_batch", "arguments": {"ops": s3_ops}},
            })
            req_id += 1
            scb = rb["result"]["structuredContent"]
            assert scb["status"] == "ALLOW" and len(scb["results"]) == 3
            assert all(r["status"] == "ALLOW" for r in scb["results"])

            # 3-call sequential S3 baseline
            t0 = time.perf_counter()
            r1, _ = mcp_send_recv(proc, {"jsonrpc": "2.0", "id": req_id, "method": "tools/call", "params": {"name": "workspace_diagnostics", "arguments": {"path": "diag.log"}}}); req_id += 1
            r2, _ = mcp_send_recv(proc, {"jsonrpc": "2.0", "id": req_id, "method": "tools/call", "params": {"name": "workspace_sanitizer", "arguments": {"path": "asan.log"}}}); req_id += 1
            r3, _ = mcp_send_recv(proc, {"jsonrpc": "2.0", "id": req_id, "method": "tools/call", "params": {"name": "workspace_diff", "arguments": {"path": "v1.c", "target_path": "v2.c"}}}); req_id += 1
            dt_seq = (time.perf_counter() - t0) * 1000.0
            assert "result" in r1 and "result" in r2 and "result" in r3

            # 4-op S1 $ref pipeline
            rp, dt_p = mcp_send_recv(proc, {
                "jsonrpc": "2.0", "id": req_id, "method": "tools/call",
                "params": {"name": "workspace_batch", "arguments": {"ops": s1_ops}},
            })
            req_id += 1
            scp = rp["result"]["structuredContent"]
            assert scp["status"] == "ALLOW" and len(scp["results"]) == 4
            assert scp["results"][2]["status"] == "ALLOW" and scp["results"][3]["status"] == "ALLOW"

            if it >= warmup:
                s3_batch_samples.append(dt_b)
                s3_seq_samples.append(dt_seq)
                s1_pipe_samples.append(dt_p)

        # Verify zero-oracle mixed secret batch vs all-secret hard -32001 DENY
        r_mix, _ = mcp_send_recv(proc, {
            "jsonrpc": "2.0", "id": req_id, "method": "tools/call",
            "params": {"name": "workspace_batch", "arguments": {"ops": [
                {"id": "ok", "op": "read", "path": "v1.c"},
                {"id": "sec", "op": "read", "path": ".env"},
            ]}},
        })
        req_id += 1
        sc_mix = r_mix["result"]["structuredContent"]
        assert sc_mix["status"] == "ALLOW" and sc_mix["results"][0]["status"] == "ALLOW" and sc_mix["results"][1]["status"] == "DENY"

        r_allsec, _ = mcp_send_recv(proc, {
            "jsonrpc": "2.0", "id": req_id, "method": "tools/call",
            "params": {"name": "workspace_batch", "arguments": {"ops": [
                {"id": "sec", "op": "read", "path": ".env"},
            ]}},
        })
        assert r_allsec["error"]["code"] == -32001
    finally:
        if proc.stdin:
            proc.stdin.close()
        proc.wait(timeout=10)

    # 3. CLI `mnai batch --json` timing
    cli_batch_spec = json.dumps({"ops": s3_ops})
    cli_batch_st, cli_batch_out, _ = timed_run([str(mnai), "batch", "--json", cli_batch_spec], ws, min(iters, 30), warmup)
    assert json.loads(cli_batch_out.decode("utf-8"))["status"] == "ALLOW"

    # 4. Pillar 2: Compound workspace_stage_edit(files[4], include_diff=true, checkpoint=true) vs 3-call v0.5.0 workflow
    st_ws = base_ws / "b9_stage"
    st_ws.mkdir(parents=True, exist_ok=True)
    for k in range(4):
        (st_ws / f"c{k}.txt").write_text(f"orig {k}\n", encoding="utf-8")
    proc_st = subprocess.Popen(
        [str(mnai), "mcp-serve", "--workspace", str(st_ws), "--allow-stage", "--compact-mcp"],
        cwd=str(st_ws), stdin=subprocess.PIPE, stdout=subprocess.PIPE, stderr=subprocess.PIPE,
    )
    try:
        mcp_send_recv(proc_st, {"jsonrpc": "2.0", "id": 1, "method": "initialize", "params": {"protocolVersion": "2025-11-25"}})
        req_id = 2
        cmp_samples = []
        last_rcpt = ""
        files_arg = [{"path": f"c{k}.txt", "content": f"updated {k}\n"} for k in range(4)]
        for it in range(warmup + n_run):
            rc_resp, dt_cmp = mcp_send_recv(proc_st, {
                "jsonrpc": "2.0", "id": req_id, "method": "tools/call",
                "params": {"name": "workspace_stage_edit", "arguments": {
                    "dry_run": False, "files": files_arg, "include_diff": True, "checkpoint": True,
                }},
            })
            req_id += 1
            sc = rc_resp["result"]["structuredContent"]
            assert sc["staged"] is True and sc["checkpoint_recorded"] is True
            assert len(sc["stage_receipt"]) == 64 and sc["workspace_sha256"] == sc["checkpoint"]["workspace_sha256"]
            last_rcpt = sc["stage_receipt"]
            if it >= warmup:
                cmp_samples.append(dt_cmp)
    finally:
        if proc_st.stdin:
            proc_st.stdin.close()
        proc_st.wait(timeout=10)
    p_app = subprocess.run([str(mnai), "apply", "--receipt", last_rcpt, "--all"], cwd=str(st_ws), capture_output=True, check=True)
    assert json.loads(p_app.stdout.decode("utf-8"))["applied_count"] == 4

    # 5. Pillar 3: Compact-MCP reroute hook latency (--claude and --agy)
    cl_read = json.dumps({"tool_name": "Read", "tool_input": {"file_path": "v1.c"}, "cwd": str(ws)}).encode("utf-8")
    agy_read = json.dumps({"toolCall": {"name": "read_file", "args": {"Path": "v1.c"}}, "cwd": str(ws)}).encode("utf-8")
    hk_cl_cmp, hk_cl_out, _ = timed_run([str(mnai), "hook", "--claude", "--reroute", "--compact-mcp"], ws, iters, warmup, stdin_bytes=cl_read, expected_rc=0)
    hk_agy_cmp, hk_agy_out, _ = timed_run([str(mnai), "hook", "--agy", "--reroute", "--compact-mcp"], ws, iters, warmup, stdin_bytes=agy_read, expected_rc=0)
    assert "workspace_batch" in json.loads(hk_cl_out.decode("utf-8"))["hookSpecificOutput"]["permissionDecisionReason"]
    assert "workspace_batch" in json.loads(hk_agy_out.decode("utf-8"))["reason"]

    return {
        "mcp_surfaces": surfaces,
        "compact_schema_reduction_pct": {
            "readonly_9_to_1": reduction_pct(surfaces["readonly_9"]["combined_bytes"], surfaces["compact_ro_1"]["combined_bytes"]),
            "stage_11_to_2": reduction_pct(surfaces["default_11"]["combined_bytes"], surfaces["compact_2"]["combined_bytes"]),
        },
        "s3_heterogeneous_batch_3ops": {
            "round_trips_batch": 1,
            "round_trips_sequential": 3,
            "batch_1call_timing": stats_ms(s3_batch_samples),
            "sequential_3call_timing": stats_ms(s3_seq_samples),
        },
        "s1_ref_pipeline_4ops": {
            "round_trips": 1,
            "timing": stats_ms(s1_pipe_samples),
            "mixed_secret_zero_oracle_ok": True,
            "all_secret_hard_deny_ok": True,
        },
        "cli_batch_3ops": {
            "timing": cli_batch_st,
        },
        "compound_stage_edit_4files_diff_ckpt": {
            "round_trips": 1,
            "timing": stats_ms(cmp_samples),
            "apply_receipt_verified": True,
        },
        "cli_hook_compact_reroute": {
            "claude_reroute_compact": hk_cl_cmp,
            "agy_reroute_compact_exit0": hk_agy_cmp,
        },
    }


def _file_id(p: Path) -> tuple[int, int]:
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


def _build_v2_apply_fixture(mnai: Path, ws: Path, tx_tag: str) -> None:
    """Create a deterministic mid-apply v2 journal fixture (a.txt applied, b.txt pending)."""
    ws.mkdir(parents=True, exist_ok=True)
    a_before = b"alpha_before_v0\n"
    a_after = b"alpha_after_v1\n"
    b_before = b"beta_before_v0\n"
    b_after = b"beta_after_v1\n"
    (ws / "a.txt").write_bytes(a_before)
    (ws / "b.txt").write_bytes(b_before)

    subprocess.run([str(mnai), "stage", "a.txt", a_after.decode("utf-8")], cwd=str(ws), capture_output=True, check=True)
    subprocess.run([str(mnai), "stage", "b.txt", b_after.decode("utf-8")], cwd=str(ws), capture_output=True, check=True)
    st_obj = json.loads(
        subprocess.run([str(mnai), "stage-status", "--json"], cwd=str(ws), capture_output=True, text=True, check=True).stdout
    )
    receipt = st_obj["stage_receipt"]

    stg = ws / ".mnai-stage"
    is_win = (os.name == "nt")
    bak_dir = stg / ".bak"
    if is_win:
        bak_dir.mkdir(exist_ok=True)

    rows = []
    for idx, (rel, bef, aft, applied) in enumerate((
        ("a.txt", a_before, a_after, True),
        ("b.txt", b_before, b_after, False),
    )):
        bef_sha = sha256_bytes(bef)
        aft_sha = sha256_bytes(aft)
        rel_sha = sha256_bytes(rel.encode("utf-8"))
        sp_leaf = f"s_{rel}.stg"
        rev_leaf = f"r_{rel_sha}_{aft_sha}.rev"
        rev_sha = sha256_bytes((stg / rev_leaf).read_bytes())
        tmp_leaf = f".mnai-apply-{tx_tag}-{idx}.tmp"
        bak_leaf = f"b_{rel_sha[:32]}.bak" if is_win else "-"

        bef_id1, bef_id2 = _file_id(ws / rel)
        tmp_path = ws / tmp_leaf
        tmp_path.write_bytes(aft)
        tmp_id1, tmp_id2 = _file_id(tmp_path)
        bak_id1, bak_id2 = 0, 0
        if is_win:
            bak_path = bak_dir / bak_leaf
            bak_path.write_bytes(b"")
            bak_id1, bak_id2 = _file_id(bak_path)
            if applied:
                os.replace(ws / rel, bak_path)
                os.replace(tmp_path, ws / rel)
        elif applied:
            sw = ws / f".swap_{idx}"
            os.rename(ws / rel, sw)
            os.rename(tmp_path, ws / rel)
            os.rename(sw, tmp_path)

        rows.append("\t".join([
            "item", rel, sp_leaf, rev_leaf, tmp_leaf, bak_leaf,
            "1", str(len(bef)), bef_sha, str(len(aft)), aft_sha,
            str(bef_id1), str(bef_id2),
            str(tmp_id1), str(tmp_id2),
            str(bak_id1), str(bak_id2),
            rev_sha,
        ]))

    tx_id = sha256_bytes(f"bench_b10_tx_{tx_tag}_{receipt}".encode("utf-8"))
    body = (
        "mnai.apply.tx.v2\n"
        "state=PREPARED\n"
        f"tx_id={tx_id}\n"
        f"receipt={receipt}\n"
        f"count={len(rows)}\n"
        + "\n".join(rows)
        + "\n"
    ).encode("utf-8")
    trailer = f"sha256={sha256_bytes(body)}\n".encode("utf-8")
    (stg / ".mnai-tx").write_bytes(body + trailer)


def bench_b10(mnai: Path, base_ws: Path, iters: int, warmup: int) -> dict:
    """B10: v0.6.1 precision boundaries, exact i128/i192 query + CSV disambiguation, v2 apply recovery, and MCP schema budget."""
    ver = parse_mnai_semver(mnai)
    if ver < (0, 6, 1):
        return {
            "skipped": True,
            "reason": f"requires mnai >= 0.6.1 (detected {ver[0]}.{ver[1]}.{ver[2]})",
        }

    n_run = min(iters, 30)
    ws = base_ws / "b10_v061"
    ws.mkdir(parents=True, exist_ok=True)

    # 1. Precision boundary scorecard
    pb_ws = ws / "precision_ok"
    (pb_ws / "locales").mkdir(parents=True, exist_ok=True)
    env_dir_name = "." + "environments"
    (pb_ws / env_dir_name).mkdir(parents=True, exist_ok=True)

    stripe_tok = "sk" + "_live_" + "1234567890abcdefghijklmn"
    (pb_ws / "payments.txt").write_text(f"gateway_key={stripe_tok}\nmode=prod\n", encoding="utf-8")
    (pb_ws / "locales" / "sk-SK.json").write_text('{"locale":"Slovak","greeting":"Ahoj"}\n', encoding="utf-8")
    (pb_ws / env_dir_name / "dev.yaml").write_text("env: dev\nreplicas: 2\n", encoding="utf-8")
    (pb_ws / "slovakia.txt").write_text("bratislava\n", encoding="utf-8")

    p_stripe = subprocess.run([str(mnai), "read", "payments.txt"], cwd=str(pb_ws), capture_output=True, text=True, check=True)
    stripe_obj = json.loads(p_stripe.stdout)
    assert stripe_obj["redacted"] is True and stripe_tok not in p_stripe.stdout

    sk_st, sk_out, _ = timed_run([str(mnai), "read", "locales/sk-SK.json"], pb_ws, n_run, warmup)
    sk_obj = json.loads(sk_out.decode("utf-8"))
    assert sk_obj["redacted"] is False and "Ahoj" in sk_obj["content"]

    env_rel = env_dir_name + "/dev.yaml"
    env_st, env_out, _ = timed_run([str(mnai), "read", env_rel], pb_ws, n_run, warmup)
    env_obj = json.loads(env_out.decode("utf-8"))
    assert env_obj["redacted"] is False and "replicas: 2" in env_obj["content"]

    p_sl_ok = subprocess.run([str(mnai), "read", "slovakia.txt"], cwd=str(pb_ws), capture_output=True, text=True, check=True)
    assert "bratislava" in json.loads(p_sl_ok.stdout)["content"]

    # Separate workspace for exact-case slovAKIA.txt deny (safe on case-insensitive APFS) + .environments symlink deny
    pb_deny_ws = ws / "precision_deny"
    pb_deny_ws.mkdir(parents=True, exist_ok=True)
    akia_name = "slov" + "AKIA" + ".txt"
    (pb_deny_ws / akia_name).write_text("top=secret_akia_marker\n", encoding="utf-8")
    p_sl_deny = subprocess.run([str(mnai), "read", akia_name], cwd=str(pb_deny_ws), capture_output=True, text=True, check=False)
    assert p_sl_deny.returncode == 2 and p_sl_deny.stderr.strip() == "DENY"

    sym_target = pb_deny_ws / "real_envs"
    sym_target.mkdir(exist_ok=True)
    (sym_target / "dev.yaml").write_text("env: symlinked\n", encoding="utf-8")
    env_sym_denied = False
    try:
        os.symlink("real_envs", pb_deny_ws / env_dir_name)
        p_sym = subprocess.run([str(mnai), "read", env_rel], cwd=str(pb_deny_ws), capture_output=True, text=True, check=False)
        assert p_sym.returncode == 2 and p_sym.stderr.strip() == "DENY"
        env_sym_denied = True
    except OSError:
        env_sym_denied = False

    # 2. Exact i128/i192 query sum(v) + deterministic CSV duplicate-header disambiguation
    q_ws = ws / "query_i128"
    q_ws.mkdir(parents=True, exist_ok=True)
    v127 = 1 << 127
    v63 = (1 << 63) - 1
    (q_ws / "wide_128.jsonl").write_text(
        f'{{"v":{v127}}}\n{{"v":{-(v127 - 1)}}}\n', encoding="utf-8"
    )
    (q_ws / "wide_63.jsonl").write_text(
        f'{{"v":{v63}}}\n{{"v":{v63}}}\n{{"v":{-v63}}}\n{{"v":{-v63}}}\n', encoding="utf-8"
    )
    (q_ws / "dup_hdr.csv").write_text("x,x,x__2\n1,2,3\n4,5,6\n", encoding="utf-8")

    q128_st, q128_out, _ = timed_run([str(mnai), "query", "wide_128.jsonl", "--agg", "sum(v)"], q_ws, n_run, warmup)
    q128_obj = json.loads(q128_out.decode("utf-8"))
    sum128 = q128_obj.get("aggregates", {}).get("sum(v)")
    assert type(sum128) is int and sum128 == 1, q128_obj

    q63_st, q63_out, _ = timed_run([str(mnai), "query", "wide_63.jsonl", "--agg", "sum(v)"], q_ws, n_run, warmup)
    q63_obj = json.loads(q63_out.decode("utf-8"))
    sum63 = q63_obj.get("aggregates", {}).get("sum(v)")
    assert type(sum63) is int and sum63 == 0, q63_obj

    qcsv_st, qcsv_out, _ = timed_run([str(mnai), "query", "dup_hdr.csv", "--schema-only"], q_ws, n_run, warmup)
    qcsv_obj = json.loads(qcsv_out.decode("utf-8"))
    csv_cols = qcsv_obj.get("columns") or qcsv_obj.get("headers") or []
    assert csv_cols == ["x", "x__3", "x__2"], qcsv_obj

    # 3. apply --recover v2 (inspect timing + resume & rollback verification)
    rec_insp_ws = ws / "recover_inspect"
    _build_v2_apply_fixture(mnai, rec_insp_ws, "insp")
    ss_st, ss_out, _ = timed_run([str(mnai), "stage-status", "--json"], rec_insp_ws, n_run, warmup)
    ss_obj = json.loads(ss_out.decode("utf-8"))
    assert ss_obj.get("apply_recovery", {}).get("valid") is True, ss_obj

    ri_st, ri_out, _ = timed_run([str(mnai), "apply", "--recover"], rec_insp_ws, n_run, warmup)
    ri_obj = json.loads(ri_out.decode("utf-8"))
    assert ri_obj.get("status") == "INSPECT" and (rec_insp_ws / ".mnai-stage" / ".mnai-tx").is_file(), ri_obj

    rec_res_ws = ws / "recover_resume"
    _build_v2_apply_fixture(mnai, rec_res_ws, "resm")
    p_res = subprocess.run([str(mnai), "apply", "--recover", "--resume"], cwd=str(rec_res_ws), capture_output=True, text=True, check=True)
    assert (rec_res_ws / "a.txt").read_text(encoding="utf-8") == "alpha_after_v1\n"
    assert (rec_res_ws / "b.txt").read_text(encoding="utf-8") == "beta_after_v1\n"
    assert not (rec_res_ws / ".mnai-stage" / ".mnai-tx").exists(), p_res.stdout

    rec_rb_ws = ws / "recover_rollback"
    _build_v2_apply_fixture(mnai, rec_rb_ws, "roll")
    p_rb = subprocess.run([str(mnai), "apply", "--recover", "--rollback"], cwd=str(rec_rb_ws), capture_output=True, text=True, check=True)
    assert (rec_rb_ws / "a.txt").read_text(encoding="utf-8") == "alpha_before_v0\n"
    assert (rec_rb_ws / "b.txt").read_text(encoding="utf-8") == "beta_before_v0\n"
    assert not (rec_rb_ws / ".mnai-stage" / ".mnai-tx").exists(), p_rb.stdout

    # 4. MCP schema budget v0.6.1 + updated workspace_diagnostics description
    mcp_ws = ws / "mcp_budget"
    mcp_ws.mkdir(parents=True, exist_ok=True)
    surfaces = {}
    diag_desc = ""
    full_flag_b10 = ["--full-mcp"] if ver >= (0, 8, 0) else []
    for label, flags in (
        ("default_11", ["--allow-stage", *full_flag_b10]),
        ("compact_2", ["--allow-stage", "--compact-mcp"]),
        ("compact_ro_1", ["--read-only", "--compact-mcp"]),
    ):
        proc = subprocess.Popen(
            [str(mnai), "mcp-serve", "--workspace", str(mcp_ws), *flags],
            cwd=str(mcp_ws), stdin=subprocess.PIPE, stdout=subprocess.PIPE, stderr=subprocess.PIPE,
        )
        try:
            r_init, _ = mcp_send_recv(proc, {"jsonrpc": "2.0", "id": 1, "method": "initialize", "params": {"protocolVersion": "2025-11-25"}})
            r_list, _ = mcp_send_recv(proc, {"jsonrpc": "2.0", "id": 2, "method": "tools/list", "params": {}})
            tools = r_list["result"]["tools"]
            if label == "default_11":
                for t in tools:
                    if t.get("name") == "workspace_diagnostics":
                        diag_desc = t.get("description", "")
            tl_line_bytes = len(json.dumps(r_list, separators=(",", ":")).encode("utf-8"))
            instr_bytes = len(r_init["result"].get("instructions", "").encode("utf-8"))
            surfaces[label] = {
                "tool_count": len(tools),
                "tools_list_envelope_bytes": tl_line_bytes,
                "instructions_bytes": instr_bytes,
                "combined_bytes": tl_line_bytes + instr_bytes,
            }
        finally:
            if proc.stdin:
                proc.stdin.close()
            proc.wait(timeout=10)

    default_11_cap = 8200 if ver >= (0, 8, 0) else (6600 if ver >= (0, 7, 0) else 6500)
    assert surfaces["default_11"]["tool_count"] == (12 if ver >= (0, 8, 0) else 11)
    assert surfaces["default_11"]["tools_list_envelope_bytes"] <= default_11_cap, surfaces["default_11"]
    assert surfaces["default_11"]["combined_bytes"] <= (8500 if ver >= (0, 8, 0) else 7000), surfaces["default_11"]
    assert surfaces["compact_2"]["combined_bytes"] <= 3000, surfaces["compact_2"]
    assert surfaces["compact_ro_1"]["combined_bytes"] <= 2200, surfaces["compact_ro_1"]
    if ver >= (0, 8, 0):
        assert "groups(" in diag_desc, diag_desc
    else:
        assert "by_code,by_file,groups" in diag_desc, diag_desc

    return {
        "precision_boundary_scorecard": {
            "stripe_key_redacted": True,
            "locales_sk_sk_allow": sk_st,
            "environments_real_dir_allow": env_st,
            "environments_symlink_denied": env_sym_denied,
            "slovakia_exact_case_deny_vs_lower_allow": True,
        },
        "query_i128_exact_and_csv_disambig": {
            "sum_i128_exact_1": {**q128_st, "value": str(sum128)},
            "sum_i63_cancel_0": {**q63_st, "value": str(sum63)},
            "csv_dup_header_disambig": {**qcsv_st, "columns": csv_cols},
        },
        "apply_recover_v2": {
            "stage_status_json": ss_st,
            "apply_recover_inspect": ri_st,
            "resume_verified": True,
            "rollback_verified": True,
        },
        "mcp_schema_budget_v061": {
            "surfaces": surfaces,
            "workspace_diagnostics_desc_verified": True,
        },
    }


def bench_b11(mnai: Path, base_ws: Path, iters: int, warmup: int) -> dict:
    """B11: v0.7.0 diagnostics v3 (group_by/summary_only/min_count + diag_files $ref), exact R-7 percentiles + 128-bit HAVING, and MCP schema caps."""
    ver = parse_mnai_semver(mnai)
    if ver < (0, 7, 0):
        return {
            "skipped": True,
            "reason": f"requires mnai >= 0.7.0 (detected {ver[0]}.{ver[1]}.{ver[2]})",
        }

    n_run = min(iters, 30)
    ws = base_ws / "b11_v070"
    src_dir = ws / "src"
    src_dir.mkdir(parents=True, exist_ok=True)

    # 1. workspace_diagnostics v3 + workspace_batch diag_files $ref piping
    # Create 10 source files: 4 recurring (count >= 2 at same location), 6 singleton-only (count == 1).
    for i in range(10):
        (src_dir / f"mod_{i:02d}.c").write_text(
            f"/* module {i:02d} */\nint mod_fn_{i:02d}(int x) {{ return x + {i}; }}\n",
            encoding="utf-8",
        )
    diag_lines = []
    for rep in range(30):
        for i in range(4):
            sev = "error" if i < 2 else "warning"
            code = f"Wrec{i}" if i >= 2 else f"Erec{i}"
            diag_lines.append(
                f"src/mod_{i:02d}.c:{10 + i}:5: {sev}: repeated diagnostic message #{rep % 3} in mod_{i:02d} [{code}]"
            )
    for i in range(4, 10):
        diag_lines.append(
            f"src/mod_{i:02d}.c:{20 + i}:9: warning: singleton diagnostic in mod_{i:02d} [Wonce{i}]"
        )
    diag_log_bytes = ("\n".join(diag_lines) + "\n").encode("utf-8")
    (ws / "build_v3.log").write_bytes(diag_log_bytes)

    # 2. workspace_query exact R-7 percentiles (median, p95, p99) + grouped HAVING with exact 128-bit SUM
    # 10 groups x 100 rows = 1,000 rows.
    # For each group g in 0..9:
    #   v ranges 1..100 -> exact R-7 median=50.5, p95=95.05, p99=99.01
    #   big values test exact 128-bit precision beyond IEEE-754 double (53-bit significand):
    #     - groups g0..g3: 100 rows summing to (1 << 120) + (g + 1)  -> strictly > (1 << 120)
    #     - group  g4:     100 rows summing to (1 << 120)            -> equal to threshold (filtered out by gt)
    #     - groups g5..g9: 100 rows summing to 100 * (g + 1)         -> well below threshold
    thresh_120 = 1 << 120
    q_lines = []
    for g in range(10):
        for r in range(1, 101):
            if g < 4:
                big_val = (thresh_120 + (g + 1)) if r == 1 else 0
            elif g == 4:
                big_val = thresh_120 if r == 1 else 0
            else:
                big_val = g + 1
            q_lines.append(json.dumps({"grp": f"g{g}", "v": r, "big": big_val}, separators=(",", ":")))
    q_jsonl_bytes = ("\n".join(q_lines) + "\n").encode("utf-8")
    (ws / "metrics_v3.jsonl").write_bytes(q_jsonl_bytes)

    ver_b11 = parse_mnai_semver(mnai)
    full_flag_b11 = ["--full-mcp"] if ver_b11 >= (0, 8, 0) else []
    proc = subprocess.Popen(
        [str(mnai), "mcp-serve", "--workspace", str(ws), "--read-only", *full_flag_b11],
        cwd=str(ws), stdin=subprocess.PIPE, stdout=subprocess.PIPE, stderr=subprocess.PIPE,
    )
    try:
        mcp_send_recv(proc, {"jsonrpc": "2.0", "id": 1, "method": "initialize", "params": {"protocolVersion": "2025-11-25"}})
        req_id = 2

        diag_full_samples = []
        diag_v3_samples = []
        batch_diag_ref_samples = []
        query_v3_samples = []

        diag_full_bytes = 0
        diag_v3_bytes = 0
        batch_read_files: list[str] = []
        last_q_sc: dict = {}

        batch_ops = [
            {
                "id": "d",
                "op": "diagnostics",
                "args": {"path": "build_v3.log", "group_by": "location", "summary_only": True, "min_count": 2},
            },
            {
                "id": "r",
                "op": "read",
                "args": {"reads_from": {"ref": "d.diag_files", "max_items": 16}},
            },
        ]
        query_args = {
            "path": "metrics_v3.jsonl",
            "group_by": ["grp"],
            "aggregates": ["median(v)", "p95(v)", "p99(v)", "sum(big)"],
            "having": [{"field": "sum(big)", "op": "gt", "value": str(thresh_120)}],
            "order_by": "-sum(big)",
        }

        for it in range(warmup + n_run):
            # Full diagnostics (default group_by=code, summary_only=false, min_count=1)
            rf, dt_f = mcp_send_recv(proc, {
                "jsonrpc": "2.0", "id": req_id, "method": "tools/call",
                "params": {"name": "workspace_diagnostics", "arguments": {"path": "build_v3.log", "group_by": "location"}},
            })
            req_id += 1
            scf = rf["result"]["structuredContent"]
            assert scf["status"] == "ALLOW" and "groups" in scf

            # Diagnostics v3: group_by="location", summary_only=true, min_count=2
            rv3, dt_v3 = mcp_send_recv(proc, {
                "jsonrpc": "2.0", "id": req_id, "method": "tools/call",
                "params": {"name": "workspace_diagnostics", "arguments": {
                    "path": "build_v3.log", "group_by": "location", "summary_only": True, "min_count": 2,
                }},
            })
            req_id += 1
            scv3 = rv3["result"]["structuredContent"]
            assert scv3["status"] == "ALLOW"
            assert scv3["summary_only"] is True and scv3["group_by"] == "location" and scv3["min_count"] == 2
            assert "groups" not in scv3
            assert scv3["unique_groups"] == 4 and scv3["filtered_out_groups"] == 6

            # workspace_batch: summary_only=true + min_count=2 piping d.diag_files -> read
            rb, dt_b = mcp_send_recv(proc, {
                "jsonrpc": "2.0", "id": req_id, "method": "tools/call",
                "params": {"name": "workspace_batch", "arguments": {"ops": batch_ops}},
            })
            req_id += 1
            scb = rb["result"]["structuredContent"]
            assert scb["status"] == "ALLOW" and len(scb["results"]) == 2
            assert scb["results"][0]["status"] == "ALLOW" and scb["results"][1]["status"] == "ALLOW"
            assert scb["results"][1]["from"]["ref"] == "d.diag_files"
            r_res = scb["results"][1]["result"]
            read_paths = [item["path"] for item in r_res["results"] if item.get("status") == "ALLOW"]
            assert sorted(read_paths) == [f"src/mod_{i:02d}.c" for i in range(4)], read_paths

            # workspace_query: exact R-7 percentiles + grouped HAVING with exact 128-bit SUM
            rq, dt_q = mcp_send_recv(proc, {
                "jsonrpc": "2.0", "id": req_id, "method": "tools/call",
                "params": {"name": "workspace_query", "arguments": query_args},
            })
            req_id += 1
            scq = rq["result"]["structuredContent"]
            assert scq["status"] == "ok"
            assert "histograms" not in scq and "rows" not in scq
            grp_rows = scq.get("groups_sorted", {}).get("grp", [])
            assert [g["key"] for g in grp_rows] == ["g3", "g2", "g1", "g0"], grp_rows
            for idx, g_entry in enumerate(grp_rows):
                expected_g = 3 - idx
                assert g_entry["count"] == 100
                assert abs(g_entry["median(v)"] - 50.5) < 1e-12, g_entry
                assert abs(g_entry["p95(v)"] - 95.05) < 1e-12, g_entry
                assert abs(g_entry["p99(v)"] - 99.01) < 1e-12, g_entry
                assert type(g_entry["sum(big)"]) is int and g_entry["sum(big)"] == thresh_120 + (expected_g + 1), g_entry

            if it >= warmup:
                diag_full_samples.append(dt_f)
                diag_v3_samples.append(dt_v3)
                batch_diag_ref_samples.append(dt_b)
                query_v3_samples.append(dt_q)
                diag_full_bytes = len(rf["result"]["content"][0]["text"].encode("utf-8"))
                diag_v3_bytes = len(rv3["result"]["content"][0]["text"].encode("utf-8"))
                batch_read_files = sorted(read_paths)
                last_q_sc = scq
    finally:
        if proc.stdin:
            proc.stdin.close()
        proc.wait(timeout=10)

    assert diag_v3_bytes < diag_full_bytes, (diag_v3_bytes, diag_full_bytes)

    # 3. v0.7.0 MCP schema caps (default_11 with id:1 and 61-char string ID, combined, compact_2, compact_ro_1)
    id_61 = "x" * 61
    surfaces = {}
    agg_object_advertised = False
    diag_v3_schema_advertised = False
    for label, flags in (
        ("default_11", ["--allow-stage", *full_flag_b11]),
        ("compact_2", ["--allow-stage", "--compact-mcp"]),
        ("compact_ro_1", ["--read-only", "--compact-mcp"]),
    ):
        proc_m = subprocess.Popen(
            [str(mnai), "mcp-serve", "--workspace", str(ws), *flags],
            cwd=str(ws), stdin=subprocess.PIPE, stdout=subprocess.PIPE, stderr=subprocess.PIPE,
        )
        try:
            r_init, _ = mcp_send_recv(proc_m, {"jsonrpc": "2.0", "id": 1, "method": "initialize", "params": {"protocolVersion": "2025-11-25"}})
            r_list1, _, raw_list1 = mcp_send_recv_raw(proc_m, {"jsonrpc": "2.0", "id": 1, "method": "tools/list", "params": {}})
            r_list61, _, raw_list61 = mcp_send_recv_raw(proc_m, {"jsonrpc": "2.0", "id": id_61, "method": "tools/list", "params": {}})
            tools = r_list1["result"]["tools"]
            assert r_list61["id"] == id_61
            if label == "default_11":
                for t in tools:
                    if t.get("name") == "workspace_query":
                        props = t.get("inputSchema", {}).get("properties", {})
                        one_of = props.get("aggregates", {}).get("items", {}).get("oneOf", [])
                        agg_object_advertised = (
                            {"type": "string"} in one_of
                            and {"type": "object"} in one_of
                            and "having" in props
                        )
                    elif t.get("name") == "workspace_diagnostics":
                        props = t.get("inputSchema", {}).get("properties", {})
                        diag_v3_schema_advertised = (
                            "summary_only" in props and "group_by" in props and "min_count" in props
                        )
            tl_id1_bytes = len(raw_list1)
            tl_id61_bytes = len(raw_list61)
            instr_bytes = len(r_init["result"].get("instructions", "").encode("utf-8"))
            surfaces[label] = {
                "tool_count": len(tools),
                "tools_list_envelope_id1_bytes": tl_id1_bytes,
                "tools_list_envelope_id61_bytes": tl_id61_bytes,
                "instructions_bytes": instr_bytes,
                "combined_id1_bytes": tl_id1_bytes + instr_bytes,
                "combined_id61_bytes": tl_id61_bytes + instr_bytes,
            }
        finally:
            if proc_m.stdin:
                proc_m.stdin.close()
            proc_m.wait(timeout=10)

    assert surfaces["default_11"]["tool_count"] == (12 if ver_b11 >= (0, 8, 0) else 11)
    full_cap_b11 = 8200 if ver_b11 >= (0, 8, 0) else 6600
    full_comb_b11 = 8500 if ver_b11 >= (0, 8, 0) else 7000
    assert surfaces["default_11"]["tools_list_envelope_id1_bytes"] <= full_cap_b11, surfaces["default_11"]
    assert surfaces["default_11"]["tools_list_envelope_id61_bytes"] <= full_cap_b11, surfaces["default_11"]
    assert surfaces["default_11"]["combined_id1_bytes"] <= full_comb_b11, surfaces["default_11"]
    assert surfaces["default_11"]["combined_id61_bytes"] <= full_comb_b11, surfaces["default_11"]
    assert surfaces["compact_2"]["combined_id1_bytes"] <= 3000, surfaces["compact_2"]
    assert surfaces["compact_2"]["combined_id61_bytes"] <= 3000, surfaces["compact_2"]
    assert surfaces["compact_ro_1"]["combined_id1_bytes"] <= 2200, surfaces["compact_ro_1"]
    assert surfaces["compact_ro_1"]["combined_id61_bytes"] <= 2200, surfaces["compact_ro_1"]
    assert agg_object_advertised and diag_v3_schema_advertised

    return {
        "diagnostics_v3_and_batch_ref": {
            "raw_log_bytes": len(diag_log_bytes),
            "full_diagnostics_bytes": diag_full_bytes,
            "summary_only_min_count2_bytes": diag_v3_bytes,
            "payload_reduction_vs_full_pct": reduction_pct(diag_full_bytes, diag_v3_bytes),
            "full_diagnostics_timing": stats_ms(diag_full_samples),
            "summary_only_location_min_count2_timing": stats_ms(diag_v3_samples),
            "batch_summary_diag_files_read_timing": stats_ms(batch_diag_ref_samples),
            "batch_read_files": batch_read_files,
        },
        "query_v3_r7_percentiles_and_having_i128": {
            "raw_jsonl_bytes": len(q_jsonl_bytes),
            "matched_rows_post_having": last_q_sc.get("matched_rows"),
            "groups_returned": len(last_q_sc.get("groups_sorted", {}).get("grp", [])),
            "histograms_omitted": "histograms" not in last_q_sc,
            "rows_omitted": "rows" not in last_q_sc,
            "exact_i128_sum_having_verified": True,
            "exact_r7_percentiles_verified": True,
            "timing": stats_ms(query_v3_samples),
        },
        "mcp_schema_budget_v070": {
            "caps": {
                "default_11_max_bytes": full_cap_b11,
                "combined_max_bytes": full_comb_b11,
                "compact_2_max_bytes": 3000,
                "compact_ro_1_max_bytes": 2200,
            },
            "surfaces": surfaces,
            "aggregates_object_form_advertised": agg_object_advertised,
            "diagnostics_v3_schema_advertised": diag_v3_schema_advertised,
        },
    }


def bench_b12(mnai: Path, base_ws: Path, iters: int, warmup: int) -> dict:
    """B12: v0.8.0 calc (PikeVM captures, 100k-row high-card JSONL, exact R-7 stats, ReDoS step-cap), output-diet ratios, and default compact MCP wire budgets."""
    ver = parse_mnai_semver(mnai)
    if ver < (0, 8, 0):
        return {
            "skipped": True,
            "reason": f"requires mnai >= 0.8.0 (detected {ver[0]}.{ver[1]}.{ver[2]})",
        }

    n_run = min(iters, 30)
    ws = base_ws / "b12_v080"
    ws.mkdir(parents=True, exist_ok=True)

    # 1. PikeVM capture extraction + exact group-by aggregation + exact R-7 stats (median/p95/p99)
    svcs = ("auth", "billing", "edge", "search")
    log_lines = [
        f"2026-12-22T12:{(lat // 60):02d}:{(lat % 60):02d}Z level={'WARN' if lat > 90 else 'INFO'} svc={svc} lat_ms={lat} status={500 if lat == 100 else 200}"
        for lat in range(1, 101)
        for svc in svcs
    ]
    log_bytes = ("\n".join(log_lines) + "\n").encode("utf-8")
    (ws / "app.log").write_bytes(log_bytes)

    calc_grp_spec = json.dumps({
        "lines": "app.log",
        "steps": [
            {"extract": r"level=(?P<lvl>[A-Z]+) svc=(?P<svc>[a-z]+) lat_ms=(?P<lat>[0-9]+) status=(?P<code_num>[0-9]+)"},
            {"derive": {"lat_i": "int(lat)"}},
            {"group": "svc", "aggs": [
                "count",
                "sum(lat_i) as sum_lat",
                "median(lat_i) as med_lat",
                "p95(lat_i) as p95_lat",
                "p99(lat_i) as p99_lat",
            ]},
            {"sort": "svc"},
        ],
    }, separators=(",", ":"))
    grp_st, grp_out, _ = timed_run([str(mnai), "calc", "--json", calc_grp_spec], ws, n_run, warmup)
    grp_obj = json.loads(grp_out.decode("utf-8"))
    grp_rows = grp_obj["rows"]
    assert [r["svc"] for r in grp_rows] == ["auth", "billing", "edge", "search"], grp_rows
    for r in grp_rows:
        assert r["count"] == 100 and r["sum_lat"] == 5050, r
        assert abs(r["med_lat"] - 50.5) < 1e-9, r
        assert abs(r["p95_lat"] - 95.05) < 1e-9, r
        assert abs(r["p99_lat"] - 99.01) < 1e-9, r

    calc_stats_spec = json.dumps({
        "lines": "app.log",
        "steps": [
            {"extract": r"svc=(?P<svc>[a-z]+) lat_ms=(?P<lat>[0-9]+)"},
            {"where": "svc == 'auth'"},
            {"derive": {"lat_i": "int(lat)"}},
            {"stats": "lat_i"},
        ],
    }, separators=(",", ":"))
    stats_st, stats_out, _ = timed_run([str(mnai), "calc", "--json", calc_stats_spec], ws, n_run, warmup)
    st_obj = json.loads(stats_out.decode("utf-8"))
    assert st_obj["count"] == 100 and st_obj["sum"] == 5050 and st_obj["min"] == 1 and st_obj["max"] == 100, st_obj
    assert abs(st_obj["avg"] - 50.5) < 1e-9, st_obj
    assert abs(st_obj["median"] - 50.5) < 1e-9, st_obj
    assert abs(st_obj["p95"] - 95.05) < 1e-9, st_obj
    assert abs(st_obj["p99"] - 99.01) < 1e-9, st_obj

    # 2. High-cardinality grouping / 100k-row JSONL reduction throughput + ReDoS capture step-cap timing
    jsonl_100k_path = ws / "rows_100k.jsonl"
    with jsonl_100k_path.open("w", encoding="utf-8") as f:
        for i in range(100000):
            f.write(f'{{"k":"k{i % 2000:04d}","v":{(i // 2000) + 1}}}\n')
    jsonl_100k_bytes = jsonl_100k_path.stat().st_size

    hc_spec = json.dumps({
        "lines": "rows_100k.jsonl",
        "steps": [
            {"parse_json": True},
            {"group": "k", "aggs": ["count", "sum(v) as sv"]},
            {"sort": "k"},
            {"limit": 5},
        ],
    }, separators=(",", ":"))
    hc_iters = min(iters, 10)
    hc_st, hc_out, _ = timed_run([str(mnai), "calc", "--json", hc_spec], ws, hc_iters, min(warmup, 2))
    hc_obj = json.loads(hc_out.decode("utf-8"))
    assert len(hc_obj["rows"]) == 5, hc_obj
    for idx, r in enumerate(hc_obj["rows"]):
        assert r["k"] == f"k{idx:04d}" and r["count"] == 50 and r["sv"] == 1275, r
    hc_rows_per_sec = round(100000.0 / max(hc_st["p50_ms"] / 1000.0, 1e-6), 1)
    hc_mib_per_sec = round((jsonl_100k_bytes / (1024.0 * 1024.0)) / max(hc_st["p50_ms"] / 1000.0, 1e-6), 2)

    redos_path = ws / "redos_cap.txt"
    redos_line = ("a" * 250) + "c\n"
    redos_path.write_text(redos_line * 5000, encoding="utf-8")
    redos_spec = json.dumps({
        "lines": "redos_cap.txt",
        "steps": [
            {"extract": "(?P<a1>a+)(?P<a2>a+)(?P<a3>a+)(?P<a4>a+)(?P<a5>a+)(?P<a6>a+)b"},
            {"count": True},
        ],
    }, separators=(",", ":"))
    rd_st, rd_out, rd_err = timed_run(
        [str(mnai), "calc", "--json", redos_spec], ws, min(iters, 10), min(warmup, 2), expected_rc=0
    )
    rd_obj = json.loads(rd_out.decode("utf-8"))
    assert rd_obj.get("status") == "abstain", (rd_obj, rd_err)
    assert rd_obj.get("reason") == "calc regex step budget exceeded", (rd_obj, rd_err)
    assert rd_st["max_ms"] < 5000.0, (rd_obj, rd_st)
    rd_abstained = True

    # 3. v0.8.0 output-diet byte ratio (default compact diagnostics / query / list vs verbose/legacy)
    diet_diag_lines = []
    for i in range(180):
        diet_diag_lines.append(
            f"src/m{i % 12:02d}.c:{10 + (i % 9)}:5: warning: implicit conversion detail #{i % 7} [-Wconv-{i % 6}]"
        )
    diet_diag_lines.append("src/m00.c:1:10: fatal error: 'missing_hdr.h' file not found")
    diet_diag_lines.append("src/m01.c:2:10: fatal error: 'missing_cfg.h' file not found")
    diet_diag_lines.append("src/m02.c:14:7: error: incompatible pointer type [-Werror=type]")
    diet_diag_lines.append("src/m03.c:28:7: error: undeclared identifier 'foo' [-Wundeclared]")
    diet_diag_lines.append("ld: undefined symbol: _missing_hook")
    diet_diag_lines.append("ld: cannot find -lfoo")
    diet_diag_lines.append("LINK : fatal error LNK1120: 1 unresolved externals")
    (ws / "diet_build.log").write_text("\n".join(diet_diag_lines) + "\n", encoding="utf-8")

    d_def_st, d_def_out, _ = timed_run([str(mnai), "diagnostics", "diet_build.log"], ws, n_run, warmup)
    d_verb_st, d_verb_out, _ = timed_run(
        [str(mnai), "diagnostics", "diet_build.log", "--include-breakdowns", "--max-bytes", "65536"], ws, n_run, warmup
    )
    d_sum_st, d_sum_out, _ = timed_run([str(mnai), "diagnostics", "diet_build.log", "--summary-only"], ws, n_run, warmup)
    d_sumbd_st, d_sumbd_out, _ = timed_run(
        [str(mnai), "diagnostics", "diet_build.log", "--summary-only", "--include-breakdowns"], ws, n_run, warmup
    )
    d_sum_obj = json.loads(d_sum_out.decode("utf-8"))
    d_verb_obj = json.loads(d_verb_out.decode("utf-8"))
    assert len(d_def_out.strip()) <= 3584 and len(d_def_out) < len(d_verb_out), (len(d_def_out), len(d_verb_out))
    assert len(d_sum_out) < len(d_sumbd_out), (len(d_sum_out), len(d_sumbd_out))
    assert (
        d_sum_obj["error_count"] == 7
        and d_sum_obj["fatal_error_count"] == 3
        and d_sum_obj["non_fatal_error_count"] == 4
        and d_sum_obj["warning_count"] == 180
    ), d_sum_obj
    linker_groups = {
        (g["severity"], g["code"], g["message"]): g["count"]
        for g in d_verb_obj["groups"]
        if "(build)" in g.get("sample_locations", [])
    }
    assert linker_groups == {
        ("error", "(none)", "undefined symbol: _missing_hook"): 1,
        ("error", "(none)", "cannot find -lfoo"): 1,
        ("fatal_error", "LNK1120", "1 unresolved externals"): 1,
    }, (linker_groups, d_verb_obj["groups"])

    diet_csv = ws / "diet_orders.csv"
    with diet_csv.open("w", encoding="utf-8", newline="") as f:
        w = csv.writer(f)
        w.writerow(["region", "sku", "amount", "note"])
        for i in range(300):
            w.writerow([f"r{i % 6}", f"SKU-{i:04d}", (i % 50) * 10 + 5, f"order record payload entry number {i:04d}"])
    q_def_st, q_def_out, _ = timed_run(
        [str(mnai), "query", "diet_orders.csv", "--group-by", "region", "--agg", "sum(amount)"], ws, n_run, warmup
    )
    q_verb_st, q_verb_out, _ = timed_run(
        [str(mnai), "query", "diet_orders.csv", "--group-by", "region", "--agg", "sum(amount)", "--include-rows", "--include-meta", "--max-bytes", "65536"],
        ws, n_run, warmup,
    )
    q_def_obj = json.loads(q_def_out.decode("utf-8"))
    assert "rows" not in q_def_obj and "sha256" not in q_def_obj and len(q_def_out) < len(q_verb_out)

    diet_src = ws / "diet_src"
    diet_src.mkdir(exist_ok=True)
    for i in range(95):
        (diet_src / f"f_{i:03d}.c").write_text(f"int f_{i:03d}(void) {{ return {i}; }}\n", encoding="utf-8")
    l_def_st, l_def_out, _ = timed_run([str(mnai), "list", "diet_src"], ws, n_run, warmup)
    l_verb_st, l_verb_out, _ = timed_run([str(mnai), "list", "diet_src", "--verbose", "--max-bytes", "65536"], ws, n_run, warmup)
    l_def_obj = json.loads(l_def_out.decode("utf-8"))
    assert len(l_def_out.strip()) <= 3584 and l_def_obj["has_more"] is True and l_def_obj.get("next_cursor")
    assert len(l_def_out) < len(l_verb_out), (len(l_def_out), len(l_verb_out))
    p_l2 = subprocess.run([str(mnai), "list", "diet_src", "--cursor", l_def_obj["next_cursor"]], cwd=str(ws), capture_output=True, check=True)
    l2_obj = json.loads(p_l2.stdout.decode("utf-8"))
    assert l_def_obj["count"] + l2_obj["count"] == 95 and l2_obj["complete"] is True

    # 4. Default no-flag compact MCP wire bytes (RO <= 2200 B, RW <= 3000 B, --full-mcp RW <= 8500 B)
    id_61 = "x" * 61
    mcp_surfaces = {}
    for label, flags in (
        ("default_ro_1", ["--read-only"]),
        ("default_rw_2", ["--allow-stage"]),
        ("full_mcp_rw_12", ["--allow-stage", "--full-mcp"]),
    ):
        proc = subprocess.Popen(
            [str(mnai), "mcp-serve", "--workspace", str(ws), *flags],
            cwd=str(ws), stdin=subprocess.PIPE, stdout=subprocess.PIPE, stderr=subprocess.PIPE,
        )
        try:
            r_init, _ = mcp_send_recv(proc, {"jsonrpc": "2.0", "id": 1, "method": "initialize", "params": {"protocolVersion": "2025-11-25"}})
            r_l1, _, raw_l1 = mcp_send_recv_raw(proc, {"jsonrpc": "2.0", "id": 1, "method": "tools/list", "params": {}})
            r_l61, _, raw_l61 = mcp_send_recv_raw(proc, {"jsonrpc": "2.0", "id": id_61, "method": "tools/list", "params": {}})
            tools = r_l1["result"]["tools"]
            assert r_l61["id"] == id_61
            instr_bytes = len(r_init["result"].get("instructions", "").encode("utf-8"))
            mcp_surfaces[label] = {
                "tool_count": len(tools),
                "tool_names": [t["name"] for t in tools],
                "tools_list_id1_bytes": len(raw_l1),
                "tools_list_id61_bytes": len(raw_l61),
                "instructions_bytes": instr_bytes,
                "combined_id1_bytes": len(raw_l1) + instr_bytes,
                "combined_id61_bytes": len(raw_l61) + instr_bytes,
            }
        finally:
            if proc.stdin:
                proc.stdin.close()
            proc.wait(timeout=10)

    assert mcp_surfaces["default_ro_1"]["tool_names"] == ["workspace_batch"]
    assert mcp_surfaces["default_rw_2"]["tool_names"] == ["workspace_batch", "workspace_stage_edit"]
    assert mcp_surfaces["full_mcp_rw_12"]["tool_count"] == 12 and "workspace_calc" in mcp_surfaces["full_mcp_rw_12"]["tool_names"]
    assert mcp_surfaces["default_ro_1"]["combined_id1_bytes"] <= 2200 and mcp_surfaces["default_ro_1"]["combined_id61_bytes"] <= 2200, mcp_surfaces["default_ro_1"]
    assert mcp_surfaces["default_rw_2"]["combined_id1_bytes"] <= 3000 and mcp_surfaces["default_rw_2"]["combined_id61_bytes"] <= 3000, mcp_surfaces["default_rw_2"]
    assert mcp_surfaces["full_mcp_rw_12"]["combined_id1_bytes"] <= 8500 and mcp_surfaces["full_mcp_rw_12"]["combined_id61_bytes"] <= 8500, mcp_surfaces["full_mcp_rw_12"]

    return {
        "calc_pikevm_group_and_r7_stats": {
            "raw_log_bytes": len(log_bytes),
            "group_output_bytes": len(grp_out),
            "stats_output_bytes": len(stats_out),
            "exact_answers_verified": True,
            "extract_group_timing": grp_st,
            "extract_r7_stats_timing": stats_st,
        },
        "calc_100k_high_card_jsonl": {
            "rows": 100000,
            "distinct_keys": 2000,
            "raw_bytes": jsonl_100k_bytes,
            "output_bytes": len(hc_out),
            "byte_reduction_pct": reduction_pct(jsonl_100k_bytes, len(hc_out)),
            "p50_rows_per_sec": hc_rows_per_sec,
            "p50_mib_per_sec": hc_mib_per_sec,
            "timing": hc_st,
        },
        "calc_redos_capture_step_cap": {
            "abstained_cleanly": rd_abstained,
            "timing": rd_st,
        },
        "v080_output_diet_ratios": {
            "diagnostics_default_vs_verbose": {
                "compact_bytes": len(d_def_out),
                "verbose_bytes": len(d_verb_out),
                "byte_reduction_pct": reduction_pct(len(d_verb_out), len(d_def_out)),
                "compact_timing": d_def_st,
                "verbose_timing": d_verb_st,
            },
            "diagnostics_summary_vs_breakdowns": {
                "compact_bytes": len(d_sum_out),
                "verbose_bytes": len(d_sumbd_out),
                "byte_reduction_pct": reduction_pct(len(d_sumbd_out), len(d_sum_out)),
                "compact_timing": d_sum_st,
                "verbose_timing": d_sumbd_st,
            },
            "query_group_default_vs_verbose": {
                "compact_bytes": len(q_def_out),
                "verbose_bytes": len(q_verb_out),
                "byte_reduction_pct": reduction_pct(len(q_verb_out), len(q_def_out)),
                "compact_timing": q_def_st,
                "verbose_timing": q_verb_st,
            },
            "list_default_vs_verbose": {
                "compact_bytes": len(l_def_out),
                "verbose_bytes": len(l_verb_out),
                "byte_reduction_pct": reduction_pct(len(l_verb_out), len(l_def_out)),
                "compact_timing": l_def_st,
                "verbose_timing": l_verb_st,
            },
        },
        "default_compact_mcp_wire_bytes": {
            "caps": {
                "default_ro_1_max_bytes": 2200,
                "default_rw_2_max_bytes": 3000,
                "full_mcp_rw_12_max_bytes": 8500,
            },
            "surfaces": mcp_surfaces,
        },
    }


def main():
    ap = argparse.ArgumentParser(description="mnai Tier 1 deterministic benchmark suite (B1-B12)")
    ap.add_argument("--bin", required=True, help="Path to compiled mnai binary")
    ap.add_argument("--iterations", type=int, default=50, help="Timed iterations per group (default: 50)")
    ap.add_argument("--warmup", type=int, default=3, help="Warmup iterations (default: 3)")
    ap.add_argument("--groups", default="all", help="Comma-separated group IDs (default: all)")
    ap.add_argument("--out", default="", help="Optional path to write JSON results")
    args = ap.parse_args()

    mnai = Path(args.bin).resolve()
    if not mnai.is_file():
        sys.exit(f"Binary not found: {mnai}")

    bin_sha = sha256_file(mnai)
    host_env = collect_host_environment()
    plat = host_env["label"]

    with tempfile.TemporaryDirectory(prefix="mnai_tier1_bench_") as td:
        ws = Path(td)
        results = {
            "schema": "mnai.bench.tier1.v2",
            "timestamp_utc": datetime.now(timezone.utc).strftime("%Y-%m-%dT%H:%M:%SZ"),
            "platform": host_env,
            "binary": {
                "name": mnai.name,
                "sha256": bin_sha,
                "bytes": mnai.stat().st_size,
            },
            "config": {
                "iterations": args.iterations,
                "warmup": args.warmup,
                "groups": args.groups,
            },
            "groups": {},
        }
        print(f"[mnai Tier 1] host={host_env['summary_line']}", flush=True)
        print(f"[mnai Tier 1] platform={plat} bin={mnai.name} sha256={bin_sha[:16]}... iters={args.iterations}", flush=True)
        all_groups = [
            ("B1_footprint_startup", lambda: bench_b1(mnai, ws, args.iterations, args.warmup)),
            ("B2_mcp_persistent_batching", lambda: bench_b2(mnai, ws, args.iterations, args.warmup)),
            ("B3_streaming_search_list", lambda: bench_b3(mnai, ws, args.iterations, args.warmup)),
            ("B4_structured_query", lambda: bench_b4(mnai, ws, args.iterations, args.warmup)),
            ("B5_diagnostics_sanitizer", lambda: bench_b5(mnai, ws, args.iterations, args.warmup)),
            ("B6_diff_stage_checkpoint_f1b", lambda: bench_b6(mnai, ws, args.iterations, args.warmup)),
            ("B7_security_scorecard", lambda: bench_b7(mnai, ws)),
            ("B8_v050_capabilities", lambda: bench_b8(mnai, ws, args.iterations, args.warmup)),
            ("B9_v060_batch_pipeline", lambda: bench_b9(mnai, ws, args.iterations, args.warmup)),
            ("B10_v061_precision_recover_i128", lambda: bench_b10(mnai, ws, args.iterations, args.warmup)),
            ("B11_v070_diag_v3_percentiles_having", lambda: bench_b11(mnai, ws, args.iterations, args.warmup)),
            ("B12_v080_calc_diet_compact_mcp", lambda: bench_b12(mnai, ws, args.iterations, args.warmup)),
        ]
        wanted = None if args.groups.strip().lower() == "all" else {g.strip() for g in args.groups.split(",") if g.strip()}
        for gid, fn in all_groups:
            if wanted is not None and gid not in wanted:
                continue
            t0 = time.perf_counter()
            results["groups"][gid] = fn()
            dt = time.perf_counter() - t0
            print(f"  [PASS] {gid} ({dt:.2f}s)", flush=True)

    payload = json.dumps(results, indent=2) + "\n"
    if args.out:
        out_p = Path(args.out)
        out_p.parent.mkdir(parents=True, exist_ok=True)
        out_p.write_text(payload, encoding="utf-8")
        print(f"Wrote {out_p}", flush=True)
    else:
        print(payload)


if __name__ == "__main__":
    main()
