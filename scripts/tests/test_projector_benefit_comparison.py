"""Regression checks for diagnostic comparison completeness and duplicate bounds."""
import sys
from pathlib import Path
sys.path.insert(0, str(Path(__file__).resolve().parents[1]/"metrics"))
from compare_projector_benefit import compare_frame

def main():
    def row(id, coverage, peak, luminance, fallback=False):
        return dict(id=id, coverage=coverage, peak_strength=peak, luminance_strength=luminance,
                    attenuation=1., valid=True, fallback=fallback, near_plane=False, resident=False, path="alpha")
    rows=[row("large_dim",1,.01,.01),row("small_bright",.1,1,1),row("blue",.2,1,.0722),row("green",.15,1,.7152)]
    sh=dict(benefit_evidence=rows, candidates=[],end_of_render=dict(slots=[dict(pending_owner="large_dim"),dict(pending_owner="blue")]))
    f=compare_frame(sh,10000)
    assert f["complete"] and f["peak"]==["blue","green"] and f["luminance"]==["green","small_bright"]
    sh["benefit_evidence"]=rows+rows
    assert compare_frame(sh,10000)["scores"]==f["scores"]
    sh["dropped_benefit_evidence"]=1;assert not compare_frame(sh,10000)["complete"]
    sh.pop("dropped_benefit_evidence")
    sh["end_of_render"]["slots"]=[]
    sh["benefit_evidence"]=[row("unknown",1,1,1,True)]
    f=compare_frame(sh,10000); assert f["fallback_only_lights"]==1 and not f["known_peak"]
    assert f["coverage_policy"]=="projected_area_unknown" and f["policy_peak"]==f["baseline"]
    sh["benefit_evidence"]=[row("known",.5,1,1),row("unknown",0,1,1,True)]
    f=compare_frame(sh,10000);assert f["coverage_policy"]=="measured_benefit" and f["policy_peak"]==["known"]
    sh["benefit_evidence"]=[row("unknown",1,1,1,True)]
    sh["candidates"]=[dict(id="missing",reason="ranked_receiver_union_with_retention")]
    assert not compare_frame(sh,10000)["complete"]
    sh["candidates"]=[];sh["benefit_evidence"][0]["coverage"]=float("nan")
    assert not compare_frame(sh,10000)["complete"]
    sh["benefit_evidence"]=None;sh["candidates"]=None
    assert compare_frame(sh,10000)["complete"]
    sh["end_of_render"]["slots"]=[dict(pending_owner="missing")]
    assert not compare_frame(sh,10000)["complete"]
    sh["end_of_render"]["slots"]=[]
    sh["benefit_evidence"]=[dict(row("dim",.01,.01,.01),geometry_version=4,collector_complete=True,collector_unknown=False)]
    assert compare_frame(sh,100)["peak"]==[]
    sh["benefit_evidence"][0]["collector_complete"]=False
    assert not compare_frame(sh,100)["complete"]
    sh["benefit_evidence"][0].update(collector_complete=True,collector_unknown=True)
    assert compare_frame(sh,100)["coverage_policy"]=="projected_area_unknown"
    print("PASS: brightness/color comparison, duplicate stability, fallback separation and truncation rejection")
if __name__=="__main__":main()
