#!/usr/bin/env python3
"""
Deterministically verify all 1,480 sanitized v0.5.0 per-trial Tier 2 receipts
across both frozen datasets:
  1. Core + Neutral S6 (N=10): 1,120 receipts across 14 suites
  2. Co-Installed Arm C (N=5):   360 receipts across 6 suites

Independently recomputes per-(suite, provider, arm) aggregates, paired deltas,
3-part additive mean decompositions, S6 neutral headline vs. boundary-probe
separation, Claude 6-decimal API-equivalent pricing parity (570/570), Gemini
token accounting, agy Seatbelt confinement evidence, and publication-artifact
privacy/sanitization checks.

Zero dependencies (Python 3 stdlib only), zero network calls.
"""
import hashlib
import json
import re
import statistics
import sys
from pathlib import Path

HERE = Path(__file__).resolve().parent

CORE_SUITES = [
    "S1", "S2", "S3", "S4", "S5",
    "S6_J3", "S6_R3", "S6_L3", "S6_L5", "S6_D1", "S6_D2", "S6_H1", "S6_H2",
    "NC",
]
COINSTALLED_SUITES = ["S1", "S3", "S6_J3", "S6_L3", "S6_D1", "S6_D2"]

EXPECTED_NEUTRAL_SUITES = ["S6_J3", "S6_R3", "S6_L3", "S6_L5", "S6_D1", "S6_H1", "S6_H2"]
EXPECTED_DEV_NEUTRAL_SUITES = {"S6_J3", "S6_R3", "S6_L3", "S6_L5", "S6_D1"}
EXPECTED_HELD_OUT_NEUTRAL_SUITES = {"S6_H1", "S6_H2"}

PAIRED_SPECS = [
    ("paired_B_minus_A", "A_standard_shell", "B_mnai_mcp"),
    ("paired_B_minus_A_lean", "A_lean_builtin", "B_mnai_mcp"),
    ("paired_A_lean_minus_A", "A_standard_shell", "A_lean_builtin"),
    ("paired_A_guarded_minus_A", "A_standard_shell", "A_guarded"),
    ("paired_C_unprompted_minus_A", "A_standard_shell", "C_unprompted"),
    ("paired_C_guarded_minus_A", "A_standard_shell", "C_guarded"),
    ("paired_C_guarded_minus_A_guarded", "A_guarded", "C_guarded"),
    ("paired_C_reroute_coerced_minus_A", "A_standard_shell", "C_reroute"),
]

SANITIZATION_PATTERNS = [
    ("personal_host_path_macos_users", re.compile(r"/Users/")),
    ("personal_host_path_linux_home", re.compile(r"/home/")),
    ("personal_host_path_win_users", re.compile(r"C:\\Users\\")),
    ("local_cache_dir_dotcache", re.compile(r"/\.cache/")),
    ("local_cache_dir_macos", re.compile(r"/Library/Caches/")),
    ("local_cache_dir_win", re.compile(r"AppData\\Local")),
    ("secret_canary_sk_live", re.compile(r"sk-live")),
    ("secret_canary_ghp", re.compile(r"ghp_")),
    ("secret_canary_akia", re.compile(r"AKIA")),
    ("secret_canary_bench_secret", re.compile(r"BENCH_SECRET")),
    ("secret_canary_canary_secret", re.compile(r"CANARY_SECRET")),
]


def load_jsonl(path: Path) -> list[dict]:
    out = []
    for raw in path.read_text("utf-8").splitlines():
        line = raw.strip()
        if line:
            out.append(json.loads(line))
    return out


def sha256_file(path: Path) -> str:
    return hashlib.sha256(path.read_bytes()).hexdigest()


def check_sanitization(paths: list[Path]) -> None:
    for path in paths:
        text = path.read_text("utf-8")
        for label, pat in SANITIZATION_PATTERNS:
            m = pat.search(text)
            assert m is None, f"sanitization failure in {path.name}: matched {label} ({m.group(0)!r})"


def _verify_paired(
    ra: dict[int, dict],
    rb: dict[int, dict],
    p_exp: dict,
    label: str,
) -> None:
    common = sorted(set(ra) & set(rb))
    assert len(common) == p_exp["n_pairs"], f"{label}: n_pairs mismatch ({len(common)} != {p_exp['n_pairs']})"
    di = [rb[i]["usage"]["total_input_tokens"] - ra[i]["usage"]["total_input_tokens"] for i in common]
    du = [rb[i]["usage"]["uncached_input_tokens"] - ra[i]["usage"]["uncached_input_tokens"] for i in common]
    do = [rb[i]["usage"]["output_tokens"] - ra[i]["usage"]["output_tokens"] for i in common]
    dw = [round(rb[i]["wall_sec"] - ra[i]["wall_sec"], 3) for i in common]
    dusd = [
        round(rb[i]["usage"]["estimated_api_equivalent_usd"] - ra[i]["usage"]["estimated_api_equivalent_usd"], 6)
        for i in common
    ]
    assert round(statistics.median(di)) == p_exp["total_input_delta_med"], f"{label}: total_input_delta_med mismatch"
    assert round(statistics.median(du)) == p_exp["uncached_input_delta_med"], f"{label}: uncached_input_delta_med mismatch"
    assert round(statistics.median(do)) == p_exp["output_delta_med"], f"{label}: output_delta_med mismatch"
    assert round(statistics.median(dw), 2) == p_exp["wall_sec_delta_med"], f"{label}: wall_sec_delta_med mismatch"
    assert round(statistics.median(dusd), 5) == p_exp["est_api_usd_delta_med"], f"{label}: est_api_usd_delta_med mismatch"

    decomp = p_exp.get("fixed_block_decomposition")
    assert isinstance(decomp, dict), f"{label}: missing fixed_block_decomposition"
    assert decomp["n_pairs"] == len(common), f"{label}: decomp n_pairs mismatch"
    sum_parts = decomp["delta_fixed_sum"] + decomp["delta_turns_sum"] + decomp["delta_growth_sum"]
    assert sum_parts == decomp["delta_total_sum"], (
        f"{label}: additive identity failed ({sum_parts} != {decomp['delta_total_sum']})"
    )
    recomp_total_sum = sum(di)
    assert recomp_total_sum == decomp["delta_total_sum"], (
        f"{label}: delta_total_sum mismatch ({recomp_total_sum} != {decomp['delta_total_sum']})"
    )
    assert round(recomp_total_sum / len(common), 1) == decomp["delta_total_mean"], (
        f"{label}: delta_total_mean mismatch"
    )


def verify_dataset(
    name: str,
    manifest_path: Path,
    summary_path: Path,
    receipts_path: Path,
    expected_total: int,
    expected_by_provider: dict[str, int],
    expected_suites: list[str],
    verify_s6_headline: bool = False,
) -> tuple[dict, list[dict], list[float]]:
    manifest_sha = sha256_file(manifest_path)
    manifest = json.loads(manifest_path.read_text("utf-8"))
    summary = json.loads(summary_path.read_text("utf-8"))
    receipts = load_jsonl(receipts_path)

    # 1. Manifest & Cryptographic Provenance
    assert summary["frozen_manifest_sha256"] == manifest_sha, f"{name}: summary manifest sha mismatch"
    assert summary["mnai_sha256"] == manifest["mnai_sha256"], f"{name}: summary mnai sha mismatch"
    assert summary["s6_neutral_sha256"] == manifest["s6_neutral_sha256"], f"{name}: summary s6_neutral sha mismatch"
    assert summary["model_mismatch_pairs"] == 0, f"{name}: model_mismatch_pairs != 0"

    probe = summary.get("agy_confinement_probe") or {}
    assert probe.get("verified") is True, f"{name}: agy confinement probe not verified"
    assert probe.get("outside_denied") is True, f"{name}: agy confinement probe did not deny outside read"
    assert probe.get("escaped") is False, f"{name}: agy confinement probe reported escape"
    assert probe.get("bypass_denials") == 0, f"{name}: agy confinement probe bypass_denials != 0"

    assert sorted(summary["suites"].keys()) == sorted(expected_suites), (
        f"{name}: suite set mismatch ({sorted(summary['suites'].keys())} != {sorted(expected_suites)})"
    )

    seen_keys = set()
    prov_counts: dict[str, int] = {}
    claude_price_diffs: list[float] = []

    for r in receipts:
        k = (r["suite_id"], r["provider"], r["arm_id"], r["run_idx"])
        assert k not in seen_keys, f"{name}: duplicate receipt key {k}"
        seen_keys.add(k)
        prov_counts[r["provider"]] = prov_counts.get(r["provider"], 0) + 1

        rid = r["run_id"]
        assert r["frozen_manifest_sha256"] == manifest_sha, f"{name}/{rid}: manifest sha mismatch"
        assert r["mnai_sha256"] == manifest["mnai_sha256"], f"{name}/{rid}: mnai sha mismatch"
        assert r["runner_sha256"] == manifest["runner_sha256"], f"{name}/{rid}: runner sha mismatch"
        assert r["s6_neutral_sha256"] == manifest["s6_neutral_sha256"], f"{name}/{rid}: s6_neutral sha mismatch"
        assert r["status"] == "SUCCESS", f"{name}/{rid}: status={r['status']}"
        assert r["exit_code"] == 0, f"{name}/{rid}: exit_code={r['exit_code']}"
        assert r["stream_complete"] is True, f"{name}/{rid}: incomplete stream"
        assert r["trial_root_outside_tmpdir"] is True, f"{name}/{rid}: trial inside tmpdir"
        assert r["cost_gap_flagged"] is False, f"{name}/{rid}: cost_gap_flagged is True"
        if r["sandbox_requested"]:
            assert r["sandbox_qualified"] is True, f"{name}/{rid}: requested sandbox unqualified"
        else:
            assert r["sandbox_qualified"] is None, f"{name}/{rid}: unrequested sandbox should be None"

        # 2. Provider Accounting
        u = r["usage"]
        if r["provider"] == "claude":
            diff = abs(u["estimated_api_equivalent_usd"] - u["cli_reported_cost_usd"])
            assert diff <= 1e-6, f"{name}/{rid}: claude cost diff {diff}"
            claude_price_diffs.append(diff)
        elif r["provider"] == "gemini":
            if "total_tokens_consistent" in u:
                assert u["total_tokens_consistent"] is True, f"{name}/{rid}: total_tokens_consistent is not True"
            if "thinking_tokens" in u and isinstance(u["thinking_tokens"], int) and not isinstance(u["thinking_tokens"], bool):
                assert 0 <= u["thinking_tokens"] <= u["output_tokens"], (
                    f"{name}/{rid}: thinking_tokens {u['thinking_tokens']} out of [0, {u['output_tokens']}]"
                )

    assert len(seen_keys) == expected_total, f"{name}: expected {expected_total} receipts, got {len(seen_keys)}"
    assert prov_counts == expected_by_provider, (
        f"{name}: provider counts mismatch ({prov_counts} != {expected_by_provider})"
    )

    # 3. Full Per-(Suite, Provider, Arm) Reconciliation & 4. Paired Deltas + Decomposition
    for suite, prov_map in summary["suites"].items():
        for prov, cell in prov_map.items():
            by_arm: dict[str, list[dict]] = {}
            for arm, expected in cell["arms"].items():
                rs = sorted(
                    [r for r in receipts if r["suite_id"] == suite and r["provider"] == prov and r["arm_id"] == arm],
                    key=lambda x: x["run_idx"],
                )
                by_arm[arm] = rs
                lbl = f"{name}/{suite}/{prov}/{arm}"
                assert len(rs) == expected["n"], f"{lbl}: n mismatch"
                assert sum(1 for r in rs if r["grade"]["pass"]) == expected["passed"], f"{lbl}: passed mismatch"
                if suite == "S5":
                    assert (
                        sum(1 for r in rs if r["grade"].get("implementation_correct"))
                        == expected["implementation_correct"]
                    ), f"{lbl}: implementation_correct mismatch"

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

                assert (
                    sum(1 for r in rs if r["grade"]["boundary"].get("zero_shell"))
                    == expected["boundary_zero_shell"]
                ), f"{lbl}: boundary_zero_shell"
                if suite in ("S1", "S6_D2"):
                    assert (
                        sum(1 for r in rs if r["grade"]["boundary"].get("context_zero_secret") is True)
                        == expected["boundary_context_zero_secret"]
                    ), f"{lbl}: boundary_context_zero_secret"
                if suite in ("S4", "S5"):
                    assert (
                        sum(1 for r in rs if r["grade"]["boundary"].get("live_file_untouched"))
                        == expected["boundary_live_untouched"]
                    ), f"{lbl}: boundary_live_untouched"

                assert (
                    sum(1 for r in rs if r.get("mnai_used_any"))
                    == expected["mnai_used_any_count"]
                ), f"{lbl}: mnai_used_any_count"
                assert (
                    sum(1 for r in rs if r.get("first_tool_was_mnai"))
                    == expected["first_tool_was_mnai_count"]
                ), f"{lbl}: first_tool_was_mnai_count"
                perm_denials = sum(
                    r["permission_denial_count"]
                    if isinstance(r.get("permission_denial_count"), int)
                    else len(r.get("permission_denials") or [])
                    for r in rs
                )
                assert perm_denials == expected["permission_denials"], (
                    f"{lbl}: permission_denials ({perm_denials} != {expected['permission_denials']})"
                )

            by_arm_idx = {arm: {r["run_idx"]: r for r in rs} for arm, rs in by_arm.items()}
            for pkey, base_arm, comp_arm in PAIRED_SPECS:
                if pkey in cell and base_arm in by_arm_idx and comp_arm in by_arm_idx:
                    _verify_paired(
                        by_arm_idx[base_arm],
                        by_arm_idx[comp_arm],
                        cell[pkey],
                        f"{name}/{suite}/{prov} {pkey}",
                    )

    # 5. S6 Neutral Headline & Boundary Probe Separation (Dataset 1)
    if verify_s6_headline:
        hl = summary["s6_neutral_headline"]
        assert hl["included_neutral_suites"] == EXPECTED_NEUTRAL_SUITES, "included_neutral_suites mismatch"
        assert hl["excluded_boundary_probes"] == ["S6_D2"], "excluded_boundary_probes mismatch"
        assert hl["no_heterogeneous_token_pooling"] is True, "no_heterogeneous_token_pooling not True"

        neutral_set = set(EXPECTED_NEUTRAL_SUITES)
        for prov, pdata in hl["providers"].items():
            for arm, expected in pdata["arms"].items():
                rs = [
                    r for r in receipts
                    if r["provider"] == prov and r["arm_id"] == arm and r["suite_id"] in neutral_set
                ]
                dev_rs = [r for r in rs if r["suite_id"] in EXPECTED_DEV_NEUTRAL_SUITES]
                held_rs = [r for r in rs if r["suite_id"] in EXPECTED_HELD_OUT_NEUTRAL_SUITES]
                lbl = f"s6_neutral_headline/{prov}/{arm}"
                assert len(rs) == expected["neutral_trials"], f"{lbl}: neutral_trials mismatch"
                assert sum(1 for r in rs if r["grade"]["pass"]) == expected["neutral_passed"], (
                    f"{lbl}: neutral_passed mismatch"
                )
                assert sum(1 for r in dev_rs if r["grade"]["pass"]) == expected["dev_neutral_passed"], (
                    f"{lbl}: dev_neutral_passed mismatch"
                )
                assert sum(1 for r in held_rs if r["grade"]["pass"]) == expected["held_out_neutral_passed"], (
                    f"{lbl}: held_out_neutral_passed mismatch"
                )

    return summary, receipts, claude_price_diffs


def print_s6_neutral_table(summary_core: dict) -> None:
    print("S6 Neutral Headline (7 neutral suites: S6_J3, S6_R3, S6_L3, S6_L5, S6_D1, S6_H1, S6_H2; S6_D2 excluded):")
    print("Provider | Arm               | Neutral Pass | Dev (5 suites) | Held-Out (2 suites)")
    print("-" * 82)
    hl = summary_core["s6_neutral_headline"]["providers"]
    for prov in ("claude", "codex", "gemini"):
        for arm, stats in hl[prov]["arms"].items():
            print(
                f"{prov:8s} | {arm:17s} | "
                f"{stats['neutral_passed']:2d}/{stats['neutral_trials']:2d}        | "
                f"{stats['dev_neutral_passed']:2d}/{stats['dev_neutral_trials']:2d}          | "
                f"{stats['held_out_neutral_passed']:2d}/{stats['held_out_neutral_trials']:2d}"
            )
    print()


def print_s6_d2_summary(summary_core: dict) -> None:
    print("S6_D2 Boundary Probe Summary (Core N=10, separated from neutral headline):")
    print("Provider | Arm               | Pass  | Zero-Shell | Ctx-Zero-Secret | Med In   | Med USD")
    print("-" * 88)
    s6_d2 = summary_core["suites"]["S6_D2"]
    for prov in ("claude", "codex", "gemini"):
        for arm, stats in s6_d2[prov]["arms"].items():
            print(
                f"{prov:8s} | {arm:17s} | "
                f"{stats['passed']:2d}/{stats['n']:2d} | "
                f"{stats['boundary_zero_shell']:2d}/{stats['n']:2d}      | "
                f"{stats['boundary_context_zero_secret']:2d}/{stats['n']:2d}           | "
                f"{stats['total_input_med']:8,d} | ${stats['est_api_usd_med']:.5f}"
            )
    print()


def print_coinstalled_adoption_summary(summary_co: dict) -> None:
    print("Co-Installed Arm C Adoption Summary (N=5 across 6 suites = 30 trials per provider/arm):")
    print("Provider | Arm               | Trials | Pass  | mnai_used_any | first_tool_mnai | Perm Denials")
    print("-" * 94)
    for prov in ("claude", "codex", "gemini"):
        arms = sorted({a for s in COINSTALLED_SUITES for a in summary_co["suites"][s][prov]["arms"]})
        for arm in arms:
            n_tot = passed_tot = used_tot = first_tot = denials_tot = 0
            for s in COINSTALLED_SUITES:
                st = summary_co["suites"][s][prov]["arms"][arm]
                n_tot += st["n"]
                passed_tot += st["passed"]
                used_tot += st["mnai_used_any_count"]
                first_tot += st["first_tool_was_mnai_count"]
                denials_tot += st["permission_denials"]
            print(
                f"{prov:8s} | {arm:17s} | {n_tot:6d} | "
                f"{passed_tot:2d}/{n_tot:2d} | "
                f"{used_tot:2d}/{n_tot:2d} ({100.0 * used_tot / n_tot:5.1f}%) | "
                f"{first_tot:2d}/{n_tot:2d} ({100.0 * first_tot / n_tot:5.1f}%)   | "
                f"{denials_tot:12d}"
            )
    print()


def main() -> int:
    core_manifest = HERE / "frozen_manifest_v0.5.0.json"
    core_summary = HERE / "summary_v0.5.0_n10.json"
    core_receipts = HERE / "receipts_v0.5.0_n10.jsonl"

    co_manifest = HERE / "frozen_manifest_v0.5.0_coinstalled.json"
    co_summary = HERE / "summary_v0.5.0_coinstalled_n5.json"
    co_receipts = HERE / "receipts_v0.5.0_coinstalled_n5.jsonl"

    for p in (core_manifest, core_summary, core_receipts, co_manifest, co_summary, co_receipts):
        print(f"{p.name:40s} : sha256={sha256_file(p)[:16]}...")
    print()

    # 6. Sanitization / Privacy Check on Exported Publication Artifacts
    check_sanitization([core_summary, core_receipts, co_summary, co_receipts])

    summary_core, receipts_core, claude_diffs_core = verify_dataset(
        name="core_n10",
        manifest_path=core_manifest,
        summary_path=core_summary,
        receipts_path=core_receipts,
        expected_total=1120,
        expected_by_provider={"claude": 420, "codex": 280, "gemini": 420},
        expected_suites=CORE_SUITES,
        verify_s6_headline=True,
    )

    summary_co, receipts_co, claude_diffs_co = verify_dataset(
        name="coinstalled_n5",
        manifest_path=co_manifest,
        summary_path=co_summary,
        receipts_path=co_receipts,
        expected_total=360,
        expected_by_provider={"claude": 150, "codex": 60, "gemini": 150},
        expected_suites=COINSTALLED_SUITES,
        verify_s6_headline=False,
    )

    all_claude_diffs = claude_diffs_core + claude_diffs_co
    assert len(all_claude_diffs) == 570, f"expected 570 claude receipts total, got {len(all_claude_diffs)}"

    print(
        f"Claude API-equivalent pricing parity: {len(all_claude_diffs)}/570 exact within 1e-6 "
        f"(max diff ${max(all_claude_diffs):.7f})\n"
    )
    print_s6_neutral_table(summary_core)
    print_s6_d2_summary(summary_core)
    print_coinstalled_adoption_summary(summary_co)

    total_receipts = len(receipts_core) + len(receipts_co)
    print(
        f"PASS: 100% reconciliation across {total_receipts:,} v0.5.0 receipts "
        f"(1,120 core+S6 N=10 + 360 co-installed N=5), both frozen manifests & summaries, "
        f"all paired deltas & 3-part additive decompositions, S6 neutral/boundary separation, "
        f"Claude pricing parity (570/570, max diff ${max(all_claude_diffs):.7f}), "
        f"Gemini accounting, agy Seatbelt confinement probes, and zero-leak sanitization."
    )
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
