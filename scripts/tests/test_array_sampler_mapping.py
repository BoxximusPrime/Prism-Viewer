"""Run the production sampler mapper for array/raw-shadow types and indexed offsets."""
from pathlib import Path
import subprocess,tempfile
from test_camera_smoothing import ROOT,function

def main():
    method=function("indra/llrender/llglslshader.cpp","GLint LLGLSLShader::mapUniformTextureChannel(")
    finish=function("indra/llrender/llglslshader.cpp","bool LLGLSLShader::finishShader(")
    guard=finish[finish.index("if (success && mActiveTextureChannels")+4:]
    guard=guard[:guard.index(")\n    {")]
    code=r'''#include <algorithm>
#include <cassert>
#include <map>
using GLint=int;using S32=int;using GLenum=unsigned;
constexpr GLenum GL_SAMPLER_1D=0x8B5D, GL_SAMPLER_2D_RECT_SHADOW=0x8B64;
constexpr GLenum GL_SAMPLER_2D_MULTISAMPLE=0x9108,GL_SAMPLER_CUBE_MAP_ARRAY=0x900C,GL_SAMPLER_BUFFER=0x8DC2;
constexpr GLenum GL_SAMPLER_2D_ARRAY=0x8DC1,GL_SAMPLER_2D_ARRAY_SHADOW=0x8DC4;
#define LL_PROFILE_ZONE_SCOPED_CATEGORY_SHADER
#define llassert assert
#define llmin std::min
#define llmax std::max
constexpr int LL_NUM_TEXTURE_LAYERS=32;
struct { int mNumTextureImageUnits=32; } gGLManager;
std::map<int,int> uniforms;
void glUniform1i(int location,int unit){uniforms[location]=unit;}
void glUniform1iv(int location,int count,const int* units){for(int i=0;i<count;++i)uniforms[location+i]=units[i];}
struct LLGLSLShader { int mActiveTextureChannels=0; struct { int mIndexedTextureChannels=0; } mFeatures;
 int mapUniformTextureChannel(int,unsigned,int);bool exceedsCapacity(bool success=true); };
''' + method + '\nbool LLGLSLShader::exceedsCapacity(bool success) { return '+guard+'; }\n' + r'''
int main(){
 LLGLSLShader shader;shader.mActiveTextureChannels=4;
 assert(shader.mapUniformTextureChannel(10,GL_SAMPLER_2D_ARRAY,2)==4);
 assert(uniforms[10]==4 && uniforms[11]==5 && shader.mActiveTextureChannels==6);
 assert(shader.mapUniformTextureChannel(20,GL_SAMPLER_2D_ARRAY_SHADOW,1)==6);
 assert(uniforms[20]==6 && shader.mActiveTextureChannels==7);
 assert(shader.mapUniformTextureChannel(30,0x1406,1)==-1 && shader.mActiveTextureChannels==7);
 assert(shader.mapUniformTextureChannel(40,GL_SAMPLER_1D+1,1)==7);
 shader.mActiveTextureChannels=32;assert(!shader.exceedsCapacity());
 shader.mActiveTextureChannels=33;assert(shader.exceedsCapacity());
 shader.mFeatures.mIndexedTextureChannels=4;
 shader.mActiveTextureChannels=28;assert(!shader.exceedsCapacity());
 shader.mActiveTextureChannels=29;assert(shader.exceedsCapacity());
 gGLManager.mNumTextureImageUnits=16;shader.mActiveTextureChannels=12;assert(!shader.exceedsCapacity());
 shader.mActiveTextureChannels=13;assert(shader.exceedsCapacity());
}
'''
    with tempfile.TemporaryDirectory() as temp:
        p=Path(temp);(p/"test.cpp").write_text(code)
        subprocess.run(["g++","-std=c++17",str(p/"test.cpp"),"-o",str(p/"test.exe")],check=True)
        subprocess.run([str(p/"test.exe")],check=True)
    print("PASS: production 2D-array/raw-shadow sampler mapping, arrays, indexed offsets and non-sampler exclusion")
if __name__=="__main__":main()
