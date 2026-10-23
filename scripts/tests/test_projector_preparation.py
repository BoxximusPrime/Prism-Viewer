"""Run the production nonempty preparation decision against lifecycle/side-effect fixtures."""
from pathlib import Path
import subprocess,tempfile
from test_camera_smoothing import function
ROOT=Path(__file__).resolve().parents[2]
PREFIX=r"""
#include "llprojectorshadowcache.h"
#include <cassert>
#include <vector>
#include <iostream>
#include <algorithm>
#define llmax std::max
#define LL_INFOS(x) std::cout
#define LL_ENDL std::endl
static unsigned gFrameCount=1;
struct Settings{bool getBOOL(const char*){return false;}}gSavedSettings;
using U32=unsigned;using U64=unsigned long long;
struct LLCamera {};
struct LLSpatialGroup {
 enum {GEOM_DIRTY=1,MESH_DIRTY=2,NEW_DRAWINFO=4};
 float mSurfaceArea=1.f,mObjectBoxSize=1.f;U64 mDrawMapGeneration=1;bool dead=false,lod=false;U32 state=0,visible=0,occlusion=0;
 bool isDead(){return dead;}bool hasState(U32 s){return state&s;}bool changeLOD(){return lod;}
 void rebuildMesh(){}
 void checkOcclusion(){++occlusion;}void setVisible(){++visible;}
};
struct LLRenderPass {enum{NUM_RENDER_TYPES=2};};
struct LLCullResult {
 std::vector<LLSpatialGroup*> groups;U32 drawable=0,visible=0,bridge=0;
 std::vector<int> maps[2]{{42},{}};
 auto beginRenderMap(U32 i){return maps[i].begin();}auto endRenderMap(U32 i){return maps[i].end();}
 std::vector<std::pair<U32,int>> draws;
 U32 getVisibleGroupsSize(){return groups.size();}U32 getDrawableGroupsSize(){return drawable;}
 U32 getVisibleListSize(){return visible;}U32 getVisibleBridgeSize(){return bridge;}
 auto beginVisibleGroups(){return groups.begin();}auto endVisibleGroups(){return groups.end();}
 void pushDrawInfo(U32 pass,int draw){draws.emplace_back(pass,draw);}
};
struct LLVertexBuffer {static inline int flushes=0;static void flushBuffers(){++flushes;}};
struct LLPipeline {
 struct Slot {LLProjectorShadowCache::Record cache;
 std::vector<std::pair<LLSpatialGroup*,U64>> preparedGroups;
 std::vector<std::pair<U32,int>> preparedDraws;bool preparationReused=false;U64 preparationHits=0;};
 std::vector<Slot> mProjectorSlots{1};std::vector<int> mMeshDirtyGroup;
 float RenderAutoHideSurfaceAreaLimit=10000000;int notifications=0,resets=0;bool publishDirty=false,publishBatch=false;int lodChecks=0;
 void rebuildPriorityGroups(){++notifications;if(publishDirty)mMeshDirtyGroup.push_back(1);}
 void resetDrawOrders(){++resets;}
 void stateSort(LLSpatialGroup* group,LLCamera&){if(group->lod){++lodChecks;if(publishBatch)++group->mDrawMapGeneration;}}
 void rememberProjectorShadowPreparation(U32,LLCullResult&);
 bool reuseProjectorShadowPreparation(U32,const LLProjectorShadowCache::Key&,LLCullResult&,LLCamera&);
};
"""
MAIN=r"""
int main(){
 LLCamera camera;LLSpatialGroup group,entrant;group.lod=true;LLCullResult result;result.groups={&group};result.bridge=1;LLPipeline pipeline;
 auto& slot=pipeline.mProjectorSlots[0];LLProjectorShadowCache::Key header;header.eligible=true;
 slot.cache.valid=true;slot.cache.captured=header;slot.preparedGroups={{&group,1}};slot.preparedDraws={{1,42}};
 assert(pipeline.reuseProjectorShadowPreparation(0,header,result,camera));
 assert(slot.preparationHits==1&&result.draws==slot.preparedDraws&&pipeline.notifications==1&&pipeline.resets==1);
 assert(pipeline.lodChecks==1);
 pipeline.rememberProjectorShadowPreparation(0,result);
 assert(slot.preparedGroups.size()==1&&slot.preparedDraws.size()==1);
 {auto p=pipeline;group.mSurfaceArea=200000000.f;p.rememberProjectorShadowPreparation(0,result);assert(p.mProjectorSlots[0].preparedGroups.empty()&&p.mProjectorSlots[0].preparedDraws.empty());group.mSurfaceArea=1.f;}
 assert(group.visible==1&&group.occlusion==1&&LLVertexBuffer::flushes==1);
 for(int change=0;change<12;++change){
  auto p=pipeline;auto r=result;auto h=header;group={};
  switch(change){case 0:r.groups={&entrant};break;case 1:++group.mDrawMapGeneration;break;
  case 2:group.dead=true;break;case 3:group.state=LLSpatialGroup::GEOM_DIRTY;break;
  case 4:group.state=LLSpatialGroup::MESH_DIRTY;break;case 5:group.lod=true;p.publishBatch=true;break;
  case 6:r.drawable=1;break;case 7:r.visible=1;break;
  case 8:p.publishDirty=true;break;case 9:h.renderTypes.push_back(true);break;
  case 10:p.RenderAutoHideSurfaceAreaLimit=1;group.mSurfaceArea=11;break;case 11:r.groups.clear();break;}
  assert(!p.reuseProjectorShadowPreparation(0,h,r,camera));
 }
}
"""
def main():
 source=PREFIX+function(ROOT/'indra/newview/pipeline.cpp','bool LLPipeline::reuseProjectorShadowPreparation(')+function(ROOT/'indra/newview/pipeline.cpp','void LLPipeline::rememberProjectorShadowPreparation(')+MAIN
 with tempfile.TemporaryDirectory() as tmp:
  p=Path(tmp);(p/'test.cpp').write_text(source)
  subprocess.run(['g++','-std=c++17','-Wall','-Wextra','-Werror','-I',str(ROOT/'indra/newview'),'-I',str(ROOT/'indra/llrender'),str(p/'test.cpp'),'-o',str(p/'test.exe')],check=True)
  subprocess.run([str(p/'test.exe')],check=True)
 print('PASS: production preparation reuse, entrants/exits, draw-map replacement, dead/dirty/LOD groups, policy changes, mesh publication and retained visibility/buffer side effects')
if __name__=='__main__':main()
