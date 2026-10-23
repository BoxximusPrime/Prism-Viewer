"""Exercise production diagnostic snapshots; no cache hit is inferred from partial inputs."""
from pathlib import Path
import subprocess
import tempfile
from test_camera_smoothing import function
ROOT=Path(__file__).resolve().parents[2]
CODE=r"""
#include <cmath>
#define OVERFLOW 3
#include "llprojectorshadowdiagnostics.h"
#include <cassert>
#include <limits>
#include "llrendercontentrevision.h"
using namespace LLProjectorShadowDiagnostics;
int main()
{
 LLRenderContentRevision first, second;assert(first.get()!=second.get());
 auto previous=first.get();first.changed();assert(first.get()>previous && first.get()!=second.get());
 assert(LLRenderContentRevision::epoch()>=first.get());
 Record late;Snapshot start;start.contentEpoch=LLRenderContentRevision::epoch();late.prepare(start,1);late.commit(1,LLRenderContentRevision::epoch());
 assert(late.completionEpoch==LLRenderContentRevision::epoch());first.changed();assert(late.completionEpoch!=LLRenderContentRevision::epoch());


 Record record; Snapshot snapshot;snapshot.owner="light-a";snapshot.resource=1;snapshot.side=1024;
 Batch batch;batch.count=3;snapshot.add(batch);
 assert(!record.commit(1));record.prepare(snapshot,1);assert(record.commit(1));assert(record.changes==FIRST);
 record.prepare(snapshot,2);assert(record.commit(2));assert(record.observedUnchanged&&record.unchangedObservations==1);
 snapshot.owner="light-b";record.prepare(snapshot,3);record.commit(3);assert(record.changes==OWNER);
 snapshot.resource++;snapshot.side=2048;snapshot.layer=1;record.prepare(snapshot,4);record.commit(4);assert(record.changes==STORAGE&&record.changeCounts[2]==1);
 snapshot.matrices[1]=0.000001f;record.prepare(snapshot,5);record.commit(5);assert(record.changes==PROJECTION);
 snapshot.origin[0]=256;record.prepare(snapshot,6);record.commit(6);assert(record.changes==ORIGIN);
 snapshot.batches[0].model[3]=0.01f;record.prepare(snapshot,7);record.commit(7);assert(record.changes==PREPARED);
 snapshot.passCounts.push_back(1);record.prepare(snapshot,8);record.commit(8);assert(record.changes==PREPARED);
 record.prepare(snapshot,10);record.commit(10);assert(record.changes==GAP&&!record.observedUnchanged);
 auto serial=record.captures;record.prepare(snapshot,11);assert(!record.commit(12)&&record.captures==serial);
 // A later preparation replaces pending observations; commit cannot publish an earlier frame.
 snapshot.owner="new";record.prepare(snapshot,13);record.commit(13);assert(record.captured.owner=="new");
 Snapshot large=snapshot;for(size_t i=0;i<Snapshot::MAX_BATCHES+1;++i)large.add(batch);
 assert(large.batches.size()==Snapshot::MAX_BATCHES&&large.overflow);
 record.prepare(large,14);record.commit(14);assert(record.changes&BATCH_LIMIT);
 record.prepare(large,15);record.commit(15);assert(record.changes&BATCH_LIMIT);assert(!record.observedUnchanged);
 snapshot.matrices[0]=std::numeric_limits<float>::quiet_NaN();record.prepare(snapshot,16);record.commit(16);assert(record.changes&NONFINITE);
 record.prepare(snapshot,17);record.commit(17);assert(record.changes&NONFINITE);
 Snapshot invalid;Batch bad;bad.cutoff=std::numeric_limits<float>::infinity();invalid.add(bad);assert(!invalid.finite);
 // Numeric equality, not padding-byte hashing: signed zero does not create churn.
 Record zero;Snapshot a;a.matrices[0]=-0.f;zero.prepare(a,1);zero.commit(1);a.matrices[0]=0.f;zero.prepare(a,2);zero.commit(2);assert(zero.observedUnchanged);
 Record content;Snapshot input;input.add(Batch{});content.prepare(input,1);content.commit(1);
 input.batches[0].geometryRevision=9;content.prepare(input,2);content.commit(2);assert(content.changes==GEOMETRY);
 input.batches[0].textureRevisions={7};content.prepare(input,3);content.commit(3);assert(content.changes==TEXTURE);
 input.contentEpoch=10;content.prepare(input,4);content.commit(4,11);assert(content.changes==DURING_CAPTURE&&!content.observedUnchanged);
 Record depth;Snapshot key;depth.prepare(key,1);depth.commit(1);depth.compareDepth({1,2,3},1);assert(depth.depthComparisons==0);
 depth.prepare(key,2);depth.commit(2);depth.compareDepth({1,2,3},2);assert(depth.depthComparisons==1&&depth.changedPixels==0&&depth.writtenPixels==3);
 depth.prepare(key,3);depth.commit(3);depth.compareDepth({1,4,3},3);assert(depth.changedPixels==1&&depth.unexplainedDifferences==1);
 key.owner="replacement";depth.prepare(key,4);depth.commit(4);depth.compareDepth({8,8,8},4);assert(depth.depthComparisons==2&&depth.changedPixels==0);
 depth.prepare(key,6);depth.commit(6);depth.compareDepth({0,0,0},6);assert(depth.depthComparisons==2);
 depth.compareDepth({},7);assert(depth.depth.empty()&&depth.depthFrame==0);

}
"""
def main():
    with tempfile.TemporaryDirectory() as tmp:
        p=Path(tmp);(p/'test.cpp').write_text(CODE)
        subprocess.run(['g++','-std=c++17','-Wall','-Wextra','-Werror','-I',str(ROOT/'indra/newview'),'-I',str(ROOT/'indra/llrender'),str(p/'test.cpp'),'-o',str(p/'test.exe')],check=True)
        subprocess.run([str(p/'test.exe')],check=True)
    source=ROOT/'indra/newview/pipeline.cpp'
    prepare=function(source,'void LLPipeline::prepareProjectorShadowDiagnostics(')
    assert '!isMainShadowView()' in prepare and 'gSnapshot' in prepare and 'mSSSDepthPass' in prepare and 'mHairDepthPass' in prepare
    assert 'getPosGlobalFromAgent' in prepare and 'snapshot.MAX_BATCHES' in prepare
    render=function(source,'void LLPipeline::renderShadow(')
    assert render.index('stateSort(shadow_cam, result)') < render.index('prepareProjectorShadowDiagnostics(view, proj, result)') < render.index('renderObjects(type, false, false, rigged)')
    generate=function(source,'void LLPipeline::generateSunShadow(')
    assert generate.index('publishProjectorShadow(i,') < generate.index('observation.commit(gFrameCount')
    text=source.read_text();assert 'diagnostic["cache_reusable"] = false' in text
    print('PASS: exact observed key/batch comparisons, frame publication, owner/storage/origin changes, finite/bounded snapshots, isolated main-view integration; reuse remains disabled')
if __name__=='__main__':main()
