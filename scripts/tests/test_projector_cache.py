"""Native exact cache decisions and conservative preparation/late-publication gates."""
from pathlib import Path
import subprocess,tempfile
from test_camera_smoothing import function
ROOT=Path(__file__).resolve().parents[2]
CODE=r"""
#include "llprojectorshadowcache.h"
#include <cassert>
#include <limits>
using namespace LLProjectorShadowCache;
int main(){
 LLRenderContentRevision geometry;
 Key key;key.owner="A";key.shader="opaque";key.side=512;key.eligible=true;
 Draw draw;draw.geometry=geometry.watch();draw.range={1,0,3,3,0,0};key.draws.push_back(draw);
 Observations observations;key.draws[0].identity=10;
 assert(stableCasters(key,observations).draws.empty());
 assert(stableCasters(key,observations).draws.size()==1);
 auto moved=key;moved.draws[0].model[0]=2;
 assert(stableCasters(moved,observations).draws.empty());
 assert(stableCasters(moved,observations).draws.size()==1);
 auto removed=key;removed.draws.clear();assert(stableCasters(removed,observations).draws.empty());
 assert(stableCasters(key,observations).draws.empty()); // re-entry removes the old silhouette first
 assert(stableCasters(key,observations).draws.size()==1);
 auto reordered=key;auto second=key.draws[0];second.identity=20;reordered.draws.push_back(second);
 stableCasters(reordered,observations);std::reverse(reordered.draws.begin(),reordered.draws.end());
 auto sorted=stableCasters(reordered,observations);assert(sorted.draws.size()==2);
 assert(sorted.draws[0].identity==20&&sorted.draws[1].identity==10); // preserve current submission order
 reordered.draws[1].model[0]=3;sorted=stableCasters(reordered,observations);
 assert(sorted.draws.size()==1&&sorted.draws[0].identity==20);
 Record cache;assert(!cache.matches(key));cache.capture(key,1);assert(cache.matches(key));
 for(unsigned change=0;change<10;++change){auto next=key;
  switch(change){case 0:next.owner="B";break;case 1:++next.resource;break;case 2:++next.layer;break;
  case 3:next.side=256;break;case 4:next.origin[0]=256;break;case 5:next.matrices[0]=2;break;
  case 6:next.shader="new shader";break;case 7:next.draws[0].model[0]=2;break;
  case 8:next.draws[0].range[5]=1;break;case 9:next.renderTypes.push_back(false);break;}
  assert(!cache.matches(next));
 }
 LLRenderContentRevision alpha;
 auto material=key;Texture texture;texture.content=alpha.watch();material.draws[0].textures.push_back(texture);
 Record textured;textured.capture(material,1);assert(textured.matches(material));
 for(unsigned i=0;i<5;++i){auto next=material;
  if(i==0)next.draws[0].material[24]=0.5f;
  if(i==1)next.draws[0].material[0]=2.f;
  if(i==2)next.draws[0].textures[0].sampler[0]=1;
  if(i==3)next.draws[0].textures[0].filtering[2]=1.f;
  if(i==4)next.draws[0].shader="mask-reloaded";
  assert(!textured.matches(next));
 }
 alpha.changed();assert(!textured.matches(material)&&!textured.unchangedSinceValidation());
 auto unknown=key;unknown.eligible=false;assert(!cache.matches(unknown));
 unknown=key;unknown.draws[0].model[0]=std::numeric_limits<float>::quiet_NaN();assert(!cache.matches(unknown));
 cache.reuse(2,false);assert(cache.captureFrame==1&&cache.reusedFrame==2&&cache.hits==1);
 geometry.changed();assert(!cache.matches(key)&&!cache.unchangedSinceValidation());
 key.draws.clear();key.emptyPreparation=true;cache.capture(key,3);assert(cache.canSkipPreparation(key));
 LLShadowCasterMembership::changed(LLShadowCasterMembership::INSERT);
 assert(!cache.canSkipPreparation(key)&&!cache.unchangedSinceValidation());
 cache.capture(key,4);geometry.changed();assert(!cache.canSkipPreparation(key));
 cache.capture(key,5);{LLShadowCasterMembership::Movement pending;pending.begin();assert(!cache.canSkipPreparation(key));}
 cache.capture(key,6);cache.reuse(7,true);assert(cache.prepareHits==1&&cache.captureFrame==6);
 cache.compare({1,2},{1,2});assert(cache.oraclePairs==1&&cache.matches(key));
 cache.compare({1,2},{1,3});assert(cache.oracleFailures==1&&!cache.matches(key));
 cache.capture(key,8);assert(!cache.matches(key)); // failure stays latched
 Record lifetime;{LLRenderContentRevision buffer;auto k=key;k.draws.push_back({});k.draws[0].geometry=buffer.watch();lifetime.capture(k,1);assert(lifetime.valid);assert(lifetime.unchangedSinceValidation());}
 assert(!lifetime.captured.usable());assert(!lifetime.unchangedSinceValidation());
 Record memo;LLRenderContentRevision retained;Key input;
 input.owner="memo";input.shader="opaque";input.side=512;input.eligible=true;
 Draw retainedDraw;retainedDraw.geometry=retained.watch();input.draws.push_back(retainedDraw);
 memo.capture(input,10);
 for(int i=0;i<100;++i)assert(memo.unchangedSinceValidation());
 assert(memo.dependencyScans==1&&memo.dependencyQueries==100);
 {LLRenderContentRevision unrelated;unrelated.changed();assert(memo.unchangedSinceValidation());}
 assert(memo.unchangedSinceValidation());assert(memo.dependencyScans==3);
 retained.changed();assert(!memo.unchangedSinceValidation());assert(memo.dependencyScans==4);
 input.draws[0].geometry=retained.watch();memo.capture(input,11);
 assert(memo.unchangedSinceValidation());
 {LLShadowCasterMembership::Movement pending;pending.begin();assert(!memo.unchangedSinceValidation());}

}
"""
def main():
 with tempfile.TemporaryDirectory() as temp:
  p=Path(temp);(p/'test.cpp').write_text(CODE)
  subprocess.run(['g++','-std=c++17','-Wall','-Wextra','-Werror','-I',str(ROOT/'indra/newview'),'-I',str(ROOT/'indra/llrender'),str(p/'test.cpp'),'-o',str(p/'test.exe')],check=True)
  subprocess.run([str(p/'test.exe')],check=True)
 source=ROOT/'indra/newview/pipeline.cpp'
 render=function(source,'void LLPipeline::renderShadow(')
 assert render.index('cache->canSkipPreparation')<render.index('updateCull(shadow_cam, result)')
 assert render.index('stateSort(shadow_cam, result)')<render.index('cache->matches(cache_key)')<render.index('projector_target->clear')
 assert 'mSpotShadowArray.clear' not in function(source,'void LLPipeline::generateSunShadow(')
 assert 'unchangedSinceValidation' in function(source,'bool LLPipeline::isProjectorShadowValid(')
 print('PASS: exact rigid key, resources/lifetime, fresh-preparation reuse, empty-view traversal skip, entrants/late invalidation and latched forced-refresh oracle')
if __name__=='__main__':main()
