"""Exercise production spotlight pair binding through eight slots and failed sources."""
from pathlib import Path
import subprocess, tempfile
from test_camera_smoothing import function

code = r"""
#include <cassert>
#include <memory>
#include <vector>
using U32=unsigned;using S32=int;
struct LLRenderTarget {bool complete=true;bool isComplete(){return complete;}};
struct LLViewerFetchedTexture {static inline int* sWhiteImagep=nullptr;};
struct LLDrawable {int slot;};
struct LLTexUnit {enum {TFO_POINT};};
struct LLShaderMgr {enum {DEFERRED_LIGHT,PROJECTOR_SHADOW_INDEX};};
struct LLGLSLShader {
 LLRenderTarget* target=nullptr;int index=-9,binds=0;
 void bindTexture(int,LLRenderTarget* t,bool,int){target=t;++binds;}
 void bindTexture(int,int*){target=nullptr;++binds;}
 void uniform1i(int,int i){index=i;}
};
struct LLPipeline {
 struct Pack {struct Pair {LLRenderTarget target;bool ready=false;};
 LLRenderTarget deferredLight;std::vector<std::unique_ptr<Pair>> projectorVisibility;} pack;
 Pack* mRT=&pack;
 int getProjectorShadowIndex(LLDrawable* d){return d?d->slot:-1;}
 LLRenderTarget* getOpaqueProjectorVisibility(U32);
 void bindOpaqueProjectorVisibility(LLGLSLShader&,LLDrawable*);
};
"""+function("indra/newview/pipeline.cpp","LLRenderTarget* LLPipeline::getOpaqueProjectorVisibility(")+function("indra/newview/pipeline.cpp","void LLPipeline::bindOpaqueProjectorVisibility(")+r"""
int main(){
 LLPipeline p;LLGLSLShader shader;
 for(unsigned count:{0,1,2,3,4,5,8}){
  p.pack.projectorVisibility.clear();
  for(unsigned pair=1;pair<(count+1)/2;++pair){
   auto target=std::make_unique<LLPipeline::Pack::Pair>();target->ready=true;
   p.pack.projectorVisibility.push_back(std::move(target));
  }
  for(int slot:{7,0,-1,3,1,6,2,-1,5,4,0}){
   LLDrawable light{slot};const auto binds=shader.binds;
   p.bindOpaqueProjectorVisibility(shader,&light);
   const bool available=slot>=0 && (slot<2 || unsigned(slot/2-1)<p.pack.projectorVisibility.size());
   assert(shader.binds==binds+1);
   assert(shader.index==(available?slot%2:-1));
   assert(shader.target==(available&&slot>=2?&p.pack.projectorVisibility[slot/2-1]->target:&p.pack.deferredLight));
  }
  assert(p.getOpaqueProjectorVisibility(0)==&p.pack.deferredLight);
  assert(p.getOpaqueProjectorVisibility(99)==nullptr);
  for(unsigned pair=1;pair<=p.pack.projectorVisibility.size();++pair){
   auto& source=p.pack.projectorVisibility[pair-1];
   assert(p.getOpaqueProjectorVisibility(pair)==&source->target);
   source->target.complete=false;assert(p.getOpaqueProjectorVisibility(pair)==nullptr);source->target.complete=true;
   source->ready=false;assert(p.getOpaqueProjectorVisibility(pair)==nullptr);source->ready=true;
  }
  for(auto& pair:p.pack.projectorVisibility)pair->ready=false;
  LLDrawable light{2};p.bindOpaqueProjectorVisibility(shader,&light);
  assert(shader.index==-1&&shader.target==&p.pack.deferredLight);
 }
 p.pack.deferredLight.complete=false;LLDrawable light{-1};p.bindOpaqueProjectorVisibility(shader,&light);
 assert(shader.index==-1&&shader.target==nullptr);
}
"""
with tempfile.TemporaryDirectory() as temp:
 p=Path(temp);(p/"test.cpp").write_text(code)
 subprocess.run(["g++","-std=c++17","-Wall","-Wextra","-Werror",str(p/"test.cpp"),"-o",str(p/"test.exe")],check=True)
 subprocess.run([str(p/"test.exe")],check=True)
print("PASS: production pair/channel binding, 0-8 capacity, arbitrary transitions, unshadowed and missing/unready source fallback")
