"""Exercise production indexed shadow bindings, including sparse texture slots."""
from pathlib import Path
import subprocess,tempfile
from test_camera_smoothing import function
ROOT=Path(__file__).resolve().parents[2]
PREFIX=r'''
#include <cassert>
#include <vector>
using U32=unsigned;using F32=float;using GLfloat=float;
#define LL_PROFILE_ZONE_SCOPED_CATEGORY_DRAWPOOL
struct Texture {int id=0;bool notNull()const{return id!=0;}};
struct LLViewerFetchedTexture {static inline Texture sWhiteImagep{99};};
struct LLTexUnit {enum{TT_TEXTURE};int bound=0;void bindFast(Texture t){bound=t.id;}void unbindFast(int){bound=0;}void activate(){}};
struct LLRender {enum{MM_TEXTURE,MM_TEXTURE0,MM_MODELVIEW,TRIANGLES};LLTexUnit units[4];LLTexUnit* getTexUnit(int i){return &units[i];}void matrixMode(int){}void loadMatrix(float*){}void loadIdentity(){}}gGL;
struct LLPipeline {static inline bool sShadowRender=false;int mTextureMatrixOps=0;}gPipeline;
struct LLStaticHashedString {LLStaticHashedString(const char*){}};
struct LLGLSLShader {static LLGLSLShader* sCurBoundShaderPtr;void uniform1i(LLStaticHashedString,U32){}void uniform2fv(LLStaticHashedString,U32,const float*){}};
LLGLSLShader* LLGLSLShader::sCurBoundShaderPtr=nullptr;
struct Matrix {float mMatrix[16];};
struct Buffer {int calls=0;void setBuffer(){}void drawRange(int,U32,U32,U32,U32){++calls;}};
struct LLDrawInfo {std::vector<Texture> mTextureList;Texture mTexture;Matrix* mTextureMatrix=nullptr;Buffer* mVertexBuffer;U32 mOffset=0;};
struct LLRenderPass {bool skipSSSDepth(LLDrawInfo&){return false;}void applyModelMatrix(LLDrawInfo&){}void pushBatchRange(LLDrawInfo&,bool,U32,U32,U32,const F32*,U32);};
'''
MAIN=r'''
int main(){Buffer buffer;LLDrawInfo draw;draw.mVertexBuffer=&buffer;draw.mTextureList={{1},{0},{3}};LLRenderPass pass;
for(bool shadow:{false,true}){LLPipeline::sShadowRender=shadow;gGL.units[1].bound=42;pass.pushBatchRange(draw,true,0,2,3,nullptr,0);assert(gGL.units[0].bound==1&&gGL.units[2].bound==3);assert(gGL.units[1].bound==(shadow?99:42));}
assert(buffer.calls==2);pass.pushBatchRange(draw,true,0,2,0,nullptr,0);assert(buffer.calls==2);
}
'''
def main():
 source=PREFIX+function(ROOT/'indra/newview/lldrawpool.cpp','void LLRenderPass::pushBatchRange(')+MAIN
 with tempfile.TemporaryDirectory() as tmp:
  p=Path(tmp);(p/'test.cpp').write_text(source)
  subprocess.run(['g++','-std=c++17','-Wall','-Wextra','-Werror',str(p/'test.cpp'),'-o',str(p/'test.exe')],check=True)
  subprocess.run([str(p/'test.exe')],check=True)
 print('PASS: production sparse shadow batch binds white, populated units bind their textures, world binding and empty-draw behavior preserved')
if __name__=='__main__':main()
