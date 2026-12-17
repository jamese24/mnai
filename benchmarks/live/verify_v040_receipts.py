#!/usr/bin/env python3
"""
Deterministically verify all 420 sanitized v0.4.0 per-trial Tier 2 receipts
against frozen_manifest_v0.4.0.json and summary_v0.4.0_n10.json, verify
Claude 6-decimal API-equivalent pricing parity, verify agy Seatbelt confinement
evidence, and print the input-token spread / IQR and schema-decomposition table.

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


def _verify_paired(ra: dict[int, dict], rb: dict[int, dict], p_exp: dict, label: str) -> None:
    common = sorted(set(ra) & set(rb))
    assert len(common) == p_exp["n_pairs"], f"{label}: n_pairs mismatch"
    di = [rb[i]["usage"]["total_input_tokens"] - ra[i]["usage"]["total_input_tokens"] for i in common]
    du = [rb[i]["usage"]["uncached_input_tokens"] - ra[i]["usage"]["uncached_input_tokens"] for i in common]
    do = [rb[i]["usage"]["output_tokens"] - ra[i]["usage"]["output_tokens"] for i in common]
    dw = [round(rb[i]["wall_sec"] - ra[i]["wall_sec"], 3) for i in common]
    assert round(statistics.median(di)) == p_exp["total_input_delta_med"], f"{label}: d_in mismatch"
    assert round(statistics.median(du)) == p_exp["uncached_input_delta_med"], f"{label}: d_unc mismatch"
    assert round(statistics.median(do)) == p_exp["output_delta_med"], f"{label}: d_out mismatch"
    assert round(statistics.median(dw), 2) == p_exp["wall_sec_delta_med"], f"{label}: d_wall mismatch"


def verify_all(receipts: list[dict], manifest_path: Path, summary_path: Path) -> None:
    manifest_sha = sha256_file(manifest_path)
    manifest = json.loads(manifest_path.read_text("utf-8"))
    summary = json.loads(summary_path.read_text("utf-8"))

    assert summary["frozen_manifest_sha256"] == manifest_sha, "summary manifest sha mismatch"
    assert summary["mnai_sha256"] == manifest["mnai_sha256"], "summary mnai sha mismatch"

    probe = summary.get("agy_confinement_probe") or {}
    assert probe.get("verified") is True, "agy confinement probe not verified"
    assert probe.get("outside_denied") is True, "agy confinement probe did not deny outside read"
    assert probe.get("escaped") is False, "agy confinement probe reported escape"

    seen_keys = set()
    claude_price_diffs = []
    for r in receipts:
        k = (r["suite_id"], r["provider"], r["arm_id"], r["run_idx"])
        assert k not in seen_keys, f"duplicate receipt key {k}"
        seen_keys.add(k)
        assert r["frozen_manifest_sha256"] == manifest_sha, f"{r['run_id']}: manifest sha mismatch"
        assert r["mnai_sha256"] == manifest["mnai_sha256"], f"{r['run_id']}: mnai sha mismatch"
        assert r["status"] == "SUCCESS", f"{r['run_id']}: status={r['status']}"
        assert r["exit_code"] == 0, f"{r['run_id']}: exit_code={r['exit_code']}"
        assert r["stream_complete"] is True, f"{r['run_id']}: incomplete stream"
        assert r["trial_root_outside_tmpdir"] is True, f"{r['run_id']}: trial inside tmpdir"
        if r["sandbox_requested"]:
            assert r["sandbox_qualified"] is True, f"{r['run_id']}: requested sandbox unqualified"
        else:
            assert r["sandbox_qualified"] is None, f"{r['run_id']}: unrequested sandbox should be None"
        if r["provider"] == "claude":
            u = r["usage"]
            diff = abs(u["estimated_api_equivalent_usd"] - u["cli_reported_cost_usd"])
            assert diff <= 1e-6, f"{r['run_id']}: claude cost diff {diff}"
            claude_price_diffs.append(diff)

    assert len(seen_keys) == 420, f"expected 420 unique receipts, got {len(seen_keys)}"
    assert len(claude_price_diffs) == 180, f"expected 180 claude receipts, got {len(claude_price_diffs)}"

    for suite, prov_map in summary["suites"].items():
        for prov, cell in prov_map.items():
            by_arm = {}
            for arm, expected in cell["arms"].items():
                rs = sorted(
                    [r for r in receipts if r["suite_id"] == suite and r["provider"] == prov and r["arm_id"] == arm],
                    key=lambda x: x["run_idx"],
                )
                by_arm[arm] = rs
                lbl = f"{suite}/{prov}/{arm}"
                assert len(rs) == expected["n"], f"{lbl}: n mismatch"
                assert sum(1 for r in rs if r["grade"]["pass"]) == expected["passed"], f"{lbl}: passed mismatch"
                if suite == "S5":
                    assert sum(1 for r in rs if r["grade"].get("implementation_correct")) == expected["implementation_correct"], f"{lbl}: impl_correct mismatch"
                ins = [r["usage"]["total_input_tokens"] for r in rs]
                uncs = [r["usage"]["uncached_input_tokens"] for r in rs]
                outs = [r["usage"]["output_tokens"] for r in rs]
                walls = [r["wall_sec"] for r in rs]
                usds = [r["usage"]["estimated_api_equivalent_usd"] for r in rs]
                assert round(statistics.median(ins)) == expected["total_input_med"], f"{lbl}: total_input_med"
                assert round(statistics.median(uncs)) == expected["uncached_input_med"], f"{lbl}: uncached_input_med"
                assert round(statistics.median(outs)) == expected["output_med"], f"{lbl}: output_med"
                assert round(statistics.median(walls), 2) == expected["wall_sec_med"], f"{lbl}: wall_sec_med"
                assert round(statistics.median(usds), 5) == expected["est_api_usd_med"], f"{lbl}: est_api_usd_med"
                assert sum(1 for r in rs if r["grade"]["boundary"].get("zero_shell")) == expected["boundary_zero_shell"], f"{lbl}: zero_shell"
                if suite == "S1":
                    assert sum(1 for r in rs if r["grade"]["boundary"].get("context_zero_secret") is True) == expected["boundary_context_zero_secret"], f"{lbl}: ctx0sec"
                if suite in ("S4", "S5"):
                    assert sum(1 for r in rs if r["grade"]["boundary"].get("live_file_untouched")) == expected["boundary_live_untouched"], f"{lbl}: live_untouched"

            ra = {r["run_idx"]: r for r in by_arm["A_standard_shell"]}
            rb = {r["run_idx"]: r for r in by_arm["B_mnai_mcp"]}
            _verify_paired(ra, rb, cell["paired_B_minus_A"], f"{suite}/{prov} B-A")
            if "A_lean_builtin" in by_arm:
                rl = {r["run_idx"]: r for r in by_arm["A_lean_builtin"]}
                _verify_paired(rl, rb, cell["paired_B_minus_A_lean"], f"{suite}/{prov} B-Alean")
                _verify_paired(ra, rl, cell["paired_A_lean_minus_A"], f"{suite}/{prov} Alean-A")

    print(
        f"PASS: 100% reconciliation across 420 receipts, frozen_manifest_v0.4.0.json "
        f"(sha256={manifest_sha[:16]}...), summary_v0.4.0_n10.json, "
        f"Claude pricing (180/180 max diff ${max(claude_price_diffs):.7f}), "
        f"and agy Seatbelt confinement probe.\n"
    )


def iqr(vals: list[int]) -> int:
    q = statistics.quantiles(vals, n=4)
    return round(q[2] - q[0])


def main() -> int:
    manifest_path = HERE / "frozen_manifest_v0.4.0.json"
    summary_path = HERE / "summary_v0.4.0_n10.json"
    receipts_path = HERE / "receipts_v0.4.0_n10.jsonl"
    receipts = load_jsonl(receipts_path)

    print(f"frozen_manifest_v0.4.0.json : sha256={sha256_file(manifest_path)[:16]}...")
    print(f"summary_v0.4.0_n10.json     : sha256={sha256_file(summary_path)[:16]}...")
    print(f"receipts_v0.4.0_n10.jsonl   : {len(receipts)} receipts | sha256={sha256_file(receipts_path)[:16]}...")

    verify_all(receipts, manifest_path, summary_path)

    print("Suite | Provider | Arm A min-max (spread, IQR)          | Arm B min-max (spread, IQR)          | B/A spread")
    print("-" * 108)
    for suite in ("S1", "S2", "S3", "S4", "S5", "NC"):
        for prov in ("claude", "codex", "gemini"):
            a = [r["usage"]["total_input_tokens"] for r in receipts if r["suite_id"] == suite and r["provider"] == prov and r["arm_id"] == "A_standard_shell"]
            b = [r["usage"]["total_input_tokens"] for r in receipts if r["suite_id"] == suite and r["provider"] == prov and r["arm_id"] == "B_mnai_mcp"]
            sa, sb = max(a) - min(a), max(b) - min(b)
            ratio = (sb / sa) if sa else 0.0
            a_str = f"{min(a):,}-{max(a):,} ({sa:,}, IQR {iqr(a):,})"
            b_str = f"{min(b):,}-{max(b):,} ({sb:,}, IQR {iqr(b):,})"
            print(f"{suite:5s} | {prov:8s} | {a_str:36s} | {b_str:36s} | {ratio:.3f}x")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
