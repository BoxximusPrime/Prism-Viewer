"""Native submitted-caster dependency and observer lifetime checks."""
from pathlib import Path
import subprocess, tempfile
from test_camera_smoothing import function
ROOT=Path(__file__).resolve().parents[2]
CODE=r"""
#include "llprojectorshadowdiagnostics.h"
#include "llrendersubmission.h"
#include <cassert>
using namespace LLProjectorShadowDiagnostics;
void collect(void* context, LLRenderContentRevision::Watch resource, const std::array<unsigned,6>& range)
{
 SubmittedDraw draw;draw.geometry=resource;draw.range=range;
 static_cast<Submitted*>(context)->add(std::move(draw));
}
int main()
{
 LLRenderContentRevision geometry, texture, unrelated;
 Submitted manifest, nested;
 {LLRenderSubmission::Scope outer(collect,&manifest);
  LLRenderSubmission::submit(geometry,1,0,3,3,0,2);
  {LLRenderSubmission::Scope inner(collect,&nested);LLRenderSubmission::submit(geometry,1,0,3,3,0,2);}
  LLRenderSubmission::submit(geometry,1,0,3,0,0,2);
  LLRenderSubmission::submit(geometry,1,0,3,3,0,2);
 }
 LLRenderSubmission::submit(geometry,1,0,3,3,0,2);
 assert(manifest.draws.size()==2 && nested.draws.size()==1);
 manifest.draws[0].textures.push_back(texture.watch());
 unrelated.changed();assert((manifest.changedDependencies()==std::array<uint32_t,2>{0,0}));
 texture.changed();assert((manifest.changedDependencies()==std::array<uint32_t,2>{0,1}));
 geometry.changed();assert((manifest.changedDependencies()==std::array<uint32_t,2>{2,1}));
 LLRenderContentRevision::Watch expired;
 {LLRenderContentRevision temporary;expired=temporary.watch();assert(!expired.changed());}
 assert(expired.changed() && expired.refreshed().revision==0);
 LLRenderContentRevision replacement;assert(replacement.get()!=expired.revision);
 Record record;Snapshot snapshot;record.prepare(snapshot,1);
 SubmittedDraw draw;draw.geometry=geometry.watch();record.pendingSubmitted.add(draw);
 record.commit(1);record.prepare(snapshot,2);record.pendingSubmitted.add(draw);record.commit(2);
 assert(record.submittedUnchanged);
 record.prepare(snapshot,3);record.pendingSubmitted.add(draw);geometry.changed();record.commit(3);
 assert(!record.submittedUnchanged && record.changedDuringSubmission[0]==1);
 Submitted bounded;for(unsigned i=0;i<Submitted::MAX_DRAWS+1;++i)bounded.add(draw);
 assert(bounded.overflow && bounded.draws.size()==Submitted::MAX_DRAWS);
}
"""
def main():
 with tempfile.TemporaryDirectory() as tmp:
  p=Path(tmp);(p/'test.cpp').write_text(CODE)
  subprocess.run(['g++','-std=c++17','-Wall','-Wextra','-Werror','-I',str(ROOT/'indra/newview'),'-I',str(ROOT/'indra/llrender'),str(p/'test.cpp'),'-o',str(p/'test.exe')],check=True)
  subprocess.run([str(p/'test.exe')],check=True)
 for signature in ['void LLVertexBuffer::drawRange(','void LLVertexBuffer::drawRangeFast(','void LLVertexBuffer::drawArrays(U32 mode, U32 first,']:
  body=function('indra/llrender/llvertexbuffer.cpp',signature)
  assert body.index('LLRenderSubmission::submit')<body.index('glDraw')
 assert 'drawRange(mode' in function('indra/llrender/llvertexbuffer.cpp','void LLVertexBuffer::draw(U32')
 print('PASS: submitted draw scope/ranges, unrelated and relevant mutations, expiry, capture-time changes and bounded overflow')
if __name__=='__main__':main()
