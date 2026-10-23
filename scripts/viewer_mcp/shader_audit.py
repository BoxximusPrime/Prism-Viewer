"""Validate reflected, linked viewer programs without reproducing shader assembly.

python scripts/viewer_mcp/shader_audit.py <shader-resources.json>
This checks resources/assignments, not bound images, FBOs or visual correctness.
"""
from __future__ import annotations

import argparse
import json
from pathlib import Path

VERTEX, FRAGMENT, COMPUTE = 0x8B31, 0x8B30, 0x91B9


def analyze(report):
    if report.get("schema_version") != 1:
        raise ValueError("Unsupported shader resource report schema")
    limits = report["limits"]
    for key in ("viewer_texture_units", "combined_samplers", "fragment_samplers", "vertex_samplers"):
        if not isinstance(limits.get(key), int) or limits[key] <= 0:
            raise ValueError(f"Missing or invalid {key}")
    programs = []
    errors, warnings = [], []
    for program in report["programs"]:
        name = program["name"]
        problems, notes = [], []
        if not program["linked"]:
            problems.append("Program is not linked")
        stages = {source["stage"] for source in program["sources"]}
        if COMPUTE not in stages and not {VERTEX, FRAGMENT}.issubset(stages):
            problems.append("Graphics program lacks retained vertex/fragment source metadata")
        units = {}
        counts = {stage: 0 for stage in ("vertex", "fragment", "geometry", "tess_control", "tess_evaluation", "compute")}
        count = 0
        stages_known = report.get("stage_references_available", False)
        for sampler in program["samplers"]:
            uniform = sampler["name"]
            if "global_defines" in report:
                array = "PROJECTOR_SHADOW_ARRAY" in report["global_defines"]
                expected_types = {"shadowMap4": 0x8DC4 if array else 0x8B62,
                                  "pcssDepthMap4": 0x8DC1 if array else 0x8B5E}
                if uniform in expected_types and sampler["type"] != expected_types[uniform]:
                    problems.append(f"{uniform}: sampler type disagrees with projector storage define")
                if array and uniform in ("shadowMap5", "pcssDepthMap5"):
                    problems.append(f"{uniform}: separate projector sampler remains in array variant")
            size = sampler["active_size"]
            if size < 1 or size != len(sampler["units"]):
                problems.append(f"{uniform}: reflected size and unit list disagree")
            count += size
            if "stages" not in sampler:
                stages_known = False
            for stage in counts:
                if sampler.get("stages", {}).get(stage, False):
                    counts[stage] += size
            expected = sampler.get("mapped_unit")
            if sampler["mapping"] == "explicit_or_unmapped":
                notes.append(f"{uniform}: assignment is outside the reserved/indexed mapper; inspect its explicit caller")
            for element, unit in enumerate(sampler["units"]):
                if not isinstance(unit, int) or not 0 <= unit < limits["combined_samplers"]:
                    problems.append(f"{uniform}[{element}]: unit {unit} exceeds combined binding range")
                if not isinstance(unit, int) or not 0 <= unit < limits["viewer_texture_units"]:
                    problems.append(f"{uniform}[{element}]: unit {unit} exceeds viewer binding range")
                if expected is not None and unit != expected + element:
                    problems.append(f"{uniform}[{element}]: GL unit {unit} disagrees with mapped unit {expected + element}")
                if expected is not None and expected < 0:
                    problems.append(f"{uniform}: live sampler has no reserved/indexed channel")
                previous = units.get(unit)
                if previous and previous[0] != sampler["type"]:
                    problems.append(f"{uniform}: incompatible sampler alias at unit {unit} with {previous[1]}")
                elif previous:
                    notes.append(f"{uniform}: shares unit {unit} with {previous[1]}; verify intentional alias")
                units[unit] = (sampler["type"], uniform)
        if stages_known:
            for stage in counts:
                if counts[stage] > limits.get(stage + "_samplers", 0):
                    problems.append(f"{stage}: {counts[stage]} active sampler elements exceed {limits.get(stage + '_samplers', 0)}")
            if sum(counts.values()) > limits["combined_samplers"]:
                problems.append("Active sampler references across stages exceed combined limit")
        else:
            notes.append("Per-stage resource counts unknown on this context; unit ranges still checked")
        programs.append({"name": name, "hash": program.get("hash"), "sampler_elements": count,
                         "unit_span": max(units, default=-1) + 1, "stage_counts": counts if stages_known else None,
                         "errors": problems, "warnings": notes})
        errors.extend(f"{name}: {problem}" for problem in problems)
        warnings.extend(f"{name}: {note}" for note in notes)
    if not programs:
        errors.append("No linked viewer programs were exported")
    return {"passed": not errors, "program_count": len(programs), "errors": errors, "warnings": warnings,
            "programs": sorted(programs, key=lambda item: (item["name"], str(item["hash"]))) }


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("report", type=Path)
    args = parser.parse_args()
    report = json.loads(args.report.read_text(encoding="utf-8"))
    result = analyze(report)
    print(json.dumps(result, indent=2))
    return 0 if result["passed"] else 1


if __name__ == "__main__":
    raise SystemExit(main())
