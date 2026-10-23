"""Compare capture-only receiver benefit proxies with the live projected-area policy.

No viewer mutation. Incomplete evidence is reported and excluded from comparison totals.
Max over receiver contributions avoids double-counting duplicate/overlapping draws,
but underestimates disjoint coverage. Conservative fallback bounds are kept explicit.
"""
import argparse
import json
import math
from pathlib import Path


def compare_frame(shadows, pixels):
    rows = (shadows.get("benefit_evidence") or [])
    candidates = (shadows.get("candidates") or [])
    legacy = {c["id"] for c in candidates if c["reason"].startswith("ranked_receiver_")}
    scores = {}
    invalid = 0
    for row in rows:
        values = [row[k] for k in ("coverage", "attenuation", "peak_strength", "luminance_strength")]
        if not row["valid"] or not all(math.isfinite(v) for v in values):
            invalid += 1
            continue
        coverage, attenuation, peak, luminance = values
        if not (0 <= coverage <= 1 and 0 <= attenuation <= 2 and 0 <= peak <= 1 and 0 <= luminance <= 1):
            invalid += 1
            continue
        item = scores.setdefault(row["id"], {"peak": 0., "luminance": 0., "known_peak": 0., "paths": set(), "fallback": False, "known": False, "near_plane": False, "unknown_peak": 0.})
        item["paths"].add(row["path"])
        item["fallback"] |= row["fallback"]
        item["known"] |= not row["fallback"]
        item["near_plane"] |= row["near_plane"]
        # Pixel coverage is a relevance floor, not a brightness floor.
        multiplier = 1.25 if row["resident"] else 1.
        base = coverage * attenuation * multiplier if coverage * pixels >= 1 else 0.
        peak_score, luma_score = base * peak, base * luminance
        if row.get("geometry_version", 0) >= 4:
            peak_score = peak_score if coverage * attenuation * peak * pixels >= 1 else 0.
            luma_score = luma_score if coverage * attenuation * luminance * pixels >= 1 else 0.
        item["peak"] = max(item["peak"], peak_score)
        item["luminance"] = max(item["luminance"], luma_score)
        if not row["fallback"]: item["known_peak"] = max(item["known_peak"], peak_score)
        else: item["unknown_peak"] = max(item["unknown_peak"], base * peak)
    def rank(key):
        return sorted((key_id for key_id in scores if scores[key_id][key] > 0), key=lambda key_id: (-scores[key_id][key], key_id))[:2]
    baseline = [s["pending_owner"] for s in shadows["end_of_render"]["slots"] if s.get("pending_owner")]
    complete = not (shadows.get("dropped_benefit_evidence", 0) or shadows.get("dropped_candidates", 0) or invalid or any(not r.get("collector_complete", True) for r in rows) or (legacy | set(baseline)) - scores.keys())
    for item in scores.values(): item["paths"] = sorted(item["paths"])
    # Unknown coverage is not measured benefit. Preserve the established whole-frame
    # policy rather than compare incompatible scores or silently drop unknown sources.
    unknown_relevant = any(r.get("collector_unknown", False) for r in rows) or any(s["unknown_peak"] > 0 for s in scores.values())
    policy = "incomplete" if not complete else "projected_area_unknown" if unknown_relevant else "measured_benefit"
    return {"coverage_policy": policy, "policy_peak": baseline if unknown_relevant or not complete else rank("known_peak"),
            "complete": complete, "invalid": invalid, "baseline": baseline, "peak": rank("peak"), "luminance": rank("luminance"),
            "known_peak": rank("known_peak"), "scores": scores, "evidence_rows": len(rows),
            "fallback_only_lights": sum(not s["known"] for s in scores.values())}


def compare_capture(artifact):
    data = json.loads(Path(artifact).read_text(encoding="utf-8"))
    pixels = data["metadata"]["width"] * data["metadata"]["height"]
    frames = [compare_frame(s["shadows"], pixels) for s in data["samples"]]
    valid = [f for f in frames if f["complete"]]
    summary = {"artifact": str(artifact), "frames": len(frames), "complete_frames": len(valid),
        "peak_set_changes": sum(set(f["peak"]) != set(f["baseline"]) for f in valid),
        "luminance_set_changes": sum(set(f["luminance"]) != set(f["baseline"]) for f in valid),
        "strength_metric_set_disagreements": sum(set(f["peak"]) != set(f["luminance"]) for f in valid),
        "fallback_affects_peak_set": sum(set(f["peak"]) != set(f["known_peak"]) for f in valid),
        "unknown_policy_frames": sum(f["coverage_policy"] == "projected_area_unknown" for f in valid),
        "policy_peak_set_changes": sum(set(f["policy_peak"]) != set(f["baseline"]) for f in valid),
        "fallback_only_light_frames": sum(f["fallback_only_lights"] for f in valid),
        "paths": sorted({p for f in frames for s in f["scores"].values() for p in s["paths"]}),
        "sky_start": data["metadata"]["sky"].get("name"), "sky_end": data["end_metadata"]["sky"].get("name")}
    return {"summary": summary, "frames": frames}


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("artifacts", nargs="+")
    parser.add_argument("--output", required=True)
    args = parser.parse_args()
    results = [compare_capture(path) for path in args.artifacts]
    Path(args.output).write_text(json.dumps(results, indent=2), encoding="utf-8")
    print(json.dumps([r["summary"] for r in results], indent=2))

if __name__ == "__main__": main()
