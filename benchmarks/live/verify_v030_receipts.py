#!/usr/bin/env python3
"""
Deterministically verify sanitized v0.3.0 per-trial Tier 2 receipts against
frozen summary_n10.json and summary_s4_atomic_n5.json, and recompute the exact
input-token spread / IQR table and single-pass NC residuals.

Zero dependencies (Python 3 stdlib only), zero network calls.
"""
import hashlib
import json
import statistics
import sys
from pathlib import Path

HERE = Path(__file__).resolve().parent


def load_jsonl(path: Path) -> list[dict]:
    out = []
    for raw in path.read_text("utf-8").splitlines():
        line = raw.strip()
        if line:
            out.append(json.loads(line))
    return out


def sha256_file(path: Path) -> str:
    return hashlib.sha256(path.read_bytes()).hexdigest()


def verify_against_summary(receipts: list[dict], summary_path: Path, label: str) -> None:
    summary = json.loads(summary_path.read_text("utf-8"))
    for suite, prov_map in summary["suites"].items():
        for prov, cell in prov_map.items():
            by_arm = {}
            for arm, expected in cell["arms"].items():
                rs = sorted(
                    [r for r in receipts if r["suite_id"] == suite and r["provider"] == prov and r["arm_id"] == arm],
                    key=lambda x: x["run_idx"],
                )
                by_arm[arm] = rs
                assert len(rs) == expected["n"], f"{label} {suite}/{prov}/{arm}: n mismatch {len(rs)} != {expected['n']}"
                assert sum(1 for r in rs if r["grade"]["pass"]) == expected["passed"]
                ins = [r["usage"]["total_input_tokens"] for r in rs]
                uncs = [r["usage"]["uncached_input_tokens"] for r in rs]
                outs = [r["usage"]["output_tokens"] for r in rs]
                walls = [r["wall_sec"] for r in rs]
                assert round(statistics.median(ins)) == expected["total_input_med"], f"{label} {suite}/{prov}/{arm}: total_input_med"
                assert round(statistics.median(uncs)) == expected["uncached_input_med"], f"{label} {suite}/{prov}/{arm}: uncached_input_med"
                assert round(statistics.median(outs)) == expected["output_med"], f"{label} {suite}/{prov}/{arm}: output_med"
                assert round(statistics.median(walls), 2) == expected["wall_sec_med"], f"{label} {suite}/{prov}/{arm}: wall_sec_med"
            ra = {r["run_idx"]: r for r in by_arm["A_standard_shell"]}
            rb = {r["run_idx"]: r for r in by_arm["B_mnai_mcp"]}
            common = sorted(set(ra) & set(rb))
            p_exp = cell["paired_B_minus_A"]
            assert len(common) == p_exp["n_pairs"]
            di = [rb[i]["usage"]["total_input_tokens"] - ra[i]["usage"]["total_input_tokens"] for i in common]
            dw = [round(rb[i]["wall_sec"] - ra[i]["wall_sec"], 3) for i in common]
            assert round(statistics.median(di)) == p_exp["total_input_delta_med"], f"{label} {suite}/{prov}: paired d_in"
            assert round(statistics.median(dw), 2) == p_exp["wall_sec_delta_med"], f"{label} {suite}/{prov}: paired d_wall"


def iqr(vals: list[int]) -> int:
    q = statistics.quantiles(vals, n=4)
    return round(q[2] - q[0])


def main() -> int:
    n10_path = HERE / "receipts_v0.3.0_n10.jsonl"
    s4a_path = HERE / "receipts_v0.3.0_s4_atomic_n5.jsonl"
    n10 = load_jsonl(n10_path)
    s4a = load_jsonl(s4a_path)

    print(f"receipts_v0.3.0_n10.jsonl        : {len(n10)} receipts | sha256={sha256_file(n10_path)[:16]}...")
    print(f"receipts_v0.3.0_s4_atomic_n5.jsonl: {len(s4a)} receipts  | sha256={sha256_file(s4a_path)[:16]}...")

    verify_against_summary(n10, HERE / "summary_n10.json", "N=10")
    verify_against_summary(s4a, HERE / "summary_s4_atomic_n5.json", "S4-atomic")
    print("PASS: 100% reconciliation with frozen summary_n10.json and summary_s4_atomic_n5.json.\n")

    print("Suite      | Provider | Arm A min-max (spread, IQR)        | Arm B min-max (spread, IQR)        | B/A spread")
    print("-" * 108)
    rows = [
        ("S1", n10, "S1"),
        ("S2", n10, "S2"),
        ("S3", n10, "S3"),
        ("S4", n10, "S4"),
        ("S4-atomic", s4a, "S4"),
        ("NC", n10, "NC"),
    ]
    for label, ds, suite in rows:
        for prov in ("claude", "codex", "gemini"):
            a = [r["usage"]["total_input_tokens"] for r in ds if r["suite_id"] == suite and r["provider"] == prov and r["arm_id"] == "A_standard_shell"]
            b = [r["usage"]["total_input_tokens"] for r in ds if r["suite_id"] == suite and r["provider"] == prov and r["arm_id"] == "B_mnai_mcp"]
            sa, sb = max(a) - min(a), max(b) - min(b)
            ratio = (sb / sa) if sa else 0.0
            a_str = f"{min(a):,}-{max(a):,} ({sa:,}, IQR {iqr(a):,})"
            b_str = f"{min(b):,}-{max(b):,} ({sb:,}, IQR {iqr(b):,})"
            print(f"{label:10s} | {prov:8s} | {a_str:34s} | {b_str:34s} | {ratio:.3f}x")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
