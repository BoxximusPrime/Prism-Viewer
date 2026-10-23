"""Exercise production preview shadow neutralization for both storage backends."""
from pathlib import Path
import subprocess, tempfile
from test_camera_smoothing import function

PREFIX=r"""
#include <cassert>
#include <map>
#include <string>
#include <initializer_list>
using U32=unsigned;using S32=int;
struct LLStaticHashedString{std::string name;LLStaticHashedString(const char* s):name(s){}};
struct LLRenderTarget{int type;};
struct LLColor3{float mV[3]={1,1,1};static LLColor3 white;};LLColor3 LLColor3::white;
struct LLShaderMgr{enum{SUN_UP_FACTOR=1,SUNLIGHT_COLOR,DENSITY_MULTIPLIER,DEFERRED_SHADOW0=10,PCSS_DEPTH0=20};};
struct LLGLSLShader{
 std::map<int,int> units;int mask=-1;
 void uniform1i(int,int){}void uniform1i(LLStaticHashedString,int value){mask=value;}
 void uniform3fv(int,int,const float*){}void uniform1f(int,float){}
 int getTextureChannel(int uniform){auto i=units.find(uniform);return i==units.end()?-1:i->second;}
};
struct Unit{LLRenderTarget* target=nullptr;void bind(LLRenderTarget* t,bool depth){assert(depth);target=t;}};
struct Render{Unit units[32];Unit* getTexUnit(int i){assert(i>=0&&i<32);return &units[i];}}gGL;
struct {bool mProjectorShadowArray=false;LLRenderTarget mNeutralSpotShadowArray{2},mNeutralShadowDepth{1};}gPipeline;
"""
SUFFIX=r"""
int main(){
 for(bool array:{false,true}){
  gPipeline.mProjectorShadowArray=array;gGL={};LLGLSLShader shader;
  for(int i=0;i<6;++i){if(array&&i==5)continue;shader.units[10+i]=i+4;shader.units[20+i]=i+12;}
  fixup_shader_constants(shader);assert(shader.mask==0);
  for(int i=0;i<6;++i){
   if(array&&i==5){assert(!gGL.units[i+4].target&&!gGL.units[i+12].target);continue;}
   auto* expected=array&&i>=4?&gPipeline.mNeutralSpotShadowArray:&gPipeline.mNeutralShadowDepth;
   assert(gGL.units[i+4].target==expected&&gGL.units[i+12].target==expected);
  }
 }
}
"""
def main():
 code=PREFIX+function("indra/newview/llgltfmaterialpreviewmgr.cpp","void fixup_shader_constants(")+SUFFIX
 with tempfile.TemporaryDirectory() as temp:
  p=Path(temp);(p/"test.cpp").write_text(code)
  subprocess.run(["g++","-std=c++17","-Wall","-Wextra","-Werror",str(p/"test.cpp"),"-o",str(p/"test.exe")],check=True)
  subprocess.run([str(p/"test.exe")],check=True)
 print("PASS: production preview override binds compatible neutral comparison/raw depth, disables projector sampling and skips inactive channels")
if __name__=="__main__":main()
