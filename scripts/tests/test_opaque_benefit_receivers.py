"""Exercise actual opaque evidence traversal with owning test draw lists."""
import os
from pathlib import Path
import shutil
import subprocess
import tempfile
from test_no_shadow import function
ROOT=Path(__file__).resolve().parents[2]
def main():
 source=(ROOT/'indra/newview/pipeline.cpp').read_text(encoding='utf-8')
 header=(ROOT/'indra/newview/lldrawpool.h').read_text(encoding='utf-8')
 def enum_after(start):
  a=header.index('    enum',start);b=header.index('    };',a)+6
  return header[a:b]
 pool_enum=enum_after(0)
 pass_enum=enum_after(header.index('class LLRenderPass :'))
 code=r"""
#include "llprojectorbenefit.h"
#include <cassert>
#include <map>
#include <set>
#include <string>
#include <functional>
using U32=unsigned;using Bounds=LLAlphaLightSelection::Bounds;
struct LLVector3{float v[3]{};float operator[](int i)const{return v[i];}static const LLVector3 zero;
 bool operator!=(const LLVector3& b)const{return !std::equal(v,v+3,b.v);}};
const LLVector3 LLVector3::zero;
struct Avatar{LLVector3 extents[2]{{{-1,-1,-6}},{{1,1,-4}}};const LLVector3*getLastAnimExtents(){return extents;}};
struct Object{Avatar*avatar=nullptr;Avatar*asAvatar(){return avatar;}};
struct Volume{LLVector3 pos{{0,0,-5}};LLVector3 getRenderPosition(){return pos;}float getLightRadius(){return 5;}};
struct Extent{float v[3];const float*getF32ptr()const{return v;}};
struct Buffer{int getNumIndices(){return 3;}};
struct LLDrawable{Extent extents[2]{{{-1,-1,-6}},{{1,1,-4}}};const Extent*getSpatialExtents(){return extents;}Object obj;Volume vol;bool dead=false;bool isDead(){return dead;}Object*getVObj(){return &obj;}Volume*getVOVolume(){return &vol;}};
struct LLFace{LLDrawable*d;Buffer buffer;bool ready=true;Buffer*getVertexBuffer(){return ready?&buffer:nullptr;}LLDrawable*getDrawable(){return d;}};
struct LLDrawPool{
"""+pool_enum+r"""
 unsigned type=POOL_SIMPLE;bool face=false;int passes=1;
 bool isFacePool(){return face;}unsigned getType(){return type;}int getNumDeferredPasses(){return passes;}
};
struct LLFacePool:LLDrawPool{std::vector<LLFace*>mDrawFace;};
struct LLDrawInfo{bool mVertexBuffer=true;unsigned mCount=3;bool palette=true;Bounds bounds;};
struct LLRenderPass:LLDrawPool{
"""+pass_enum+r"""
 static bool hasRiggedPalette(LLDrawInfo&d){return d.palette;}
};
namespace LLViewerAutomation{bool active=true;bool wantsProjectorBenefit(){return active;}}
namespace LL{struct GLTFSceneManager{std::vector<Bounds>bounds;static GLTFSceneManager&instance(){static GLTFSceneManager s;return s;}
 void visitReceivers(const std::function<void(const Bounds&)>&v,bool opaque){assert(opaque);for(auto&b:bounds)v(b);}};}
struct LLCullResult{template<class T>static void increment_iterator(T&i,const T&){++i;}};
struct LLPipeline{
 std::vector<LLDrawPool*>mPools;std::vector<LLDrawable*>mDeferredLightAdmission;
 std::map<unsigned,std::vector<LLDrawInfo*>>draws;std::set<unsigned>disabled;
 struct Evidence{Bounds bounds;std::string path;bool empty;};std::vector<Evidence>evidence;
 bool hasRenderType(unsigned t){return !disabled.count(t);}auto beginRenderMap(unsigned t){return draws[t].data();}
 auto endRenderMap(unsigned t){return draws[t].data()+draws[t].size();}
 bool isProjectorShadowEligible(LLDrawable*d){return d&&!d->dead;}
 Bounds getReceiverLightBounds(LLDrawInfo&d,void*){return d.bounds;}
 void recordProjectorBenefit(LLProjectorBenefit::Frame&,LLDrawable*,const Bounds&b,const char*p,bool empty=false){evidence.push_back({b,p,empty});}
 void recordOpaqueProjectorBenefits(LLProjectorBenefit::Frame&);
};
"""+function(source,'void LLPipeline::recordOpaqueProjectorBenefits(')+r"""
int main(){
 LLProjectorBenefit::Frame frame(true,glm::dmat4(1.),10000);LLPipeline p;LLDrawable light;p.mDeferredLightAdmission={&light};
 LLDrawInfo draw;draw.bounds={{-1,-1,-6},{1,1,-4}};
 p.draws[LLRenderPass::PASS_SIMPLE]={&draw};p.recordOpaqueProjectorBenefits(frame);
 assert(p.evidence.size()==2&&p.evidence[0].empty&&p.evidence[1].bounds.valid());
 p.evidence.clear();p.draws[LLRenderPass::PASS_SIMPLE].push_back(&draw);p.recordOpaqueProjectorBenefits(frame);assert(p.evidence.size()==2);
 p.evidence.clear();p.disabled.insert(LLDrawPool::POOL_SIMPLE);p.recordOpaqueProjectorBenefits(frame);assert(p.evidence.size()==1&&p.evidence[0].empty);
 p.disabled.clear();p.evidence.clear();draw.bounds={};p.recordOpaqueProjectorBenefits(frame);assert(p.evidence.back().path=="opaque_unknown_bounds");
 p.draws.clear();p.evidence.clear();Avatar avatar;LLDrawable body;body.obj.avatar=&avatar;LLFace face{&body};LLFacePool pool;pool.face=true;pool.type=LLDrawPool::POOL_AVATAR;pool.mDrawFace={&face};p.mPools={&pool};
 p.recordOpaqueProjectorBenefits(frame);assert(p.evidence.size()==2&&p.evidence.back().bounds.valid());
 p.evidence.clear();body.obj.avatar=nullptr;pool.type=LLDrawPool::POOL_TERRAIN;p.recordOpaqueProjectorBenefits(frame);assert(p.evidence.size()==2&&p.evidence.back().bounds.valid());
 p.evidence.clear();pool.type=LLDrawPool::POOL_TREE;p.recordOpaqueProjectorBenefits(frame);assert(p.evidence.size()==2&&p.evidence.back().bounds.valid());
 p.evidence.clear();face.ready=false;p.recordOpaqueProjectorBenefits(frame);assert(p.evidence.size()==1&&p.evidence[0].empty);
 p.evidence.clear();face.ready=true;pool.type=LLDrawPool::POOL_WATER;p.recordOpaqueProjectorBenefits(frame);assert(p.evidence.back().path=="opaque_unknown_face_pool");
 p.mPools.clear();p.evidence.clear();LL::GLTFSceneManager::instance().bounds={{{-1,-1,-6},{1,1,-4}}};p.recordOpaqueProjectorBenefits(frame);assert(p.evidence.size()==2);
 p.evidence.clear();frame.enabled=false;p.recordOpaqueProjectorBenefits(frame);assert(p.evidence.empty());
}
"""
 compiler=os.environ.get('CXX') or shutil.which('g++') or shutil.which('clang++')
 assert compiler
 with tempfile.TemporaryDirectory(prefix='opaque-benefit-') as temp:
  cpp=Path(temp)/'test.cpp';exe=Path(temp)/'test.exe';cpp.write_text(code)
  subprocess.run([compiler,'-std=c++17','-O2','-I'+str(ROOT/'indra/newview'),'-I'+str(ROOT/'build-vc170-64/packages/include'),str(cpp),'-o',str(exe)],check=True)
  subprocess.run([str(exe)],check=True)
 print('PASS: opaque traversal, parent masks, known-empty/missing bounds, live avatar, terrain/tree buffer gating, unsupported-pool fallback, duplicate bounds, glTF and inactive capture')
if __name__=='__main__':main()
