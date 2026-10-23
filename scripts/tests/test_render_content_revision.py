"""Test production upload/name-publication hooks, including worker handoff semantics."""
from pathlib import Path
import subprocess,tempfile
from test_camera_smoothing import function
ROOT=Path(__file__).resolve().parents[2]
PREFIX=r'''#include <cassert>
#include <cstdint>
#include <cstring>
#include <algorithm>
#include "llrendercontentrevision.h"
using U8=uint8_t;using U32=uint32_t;using LLGLuint=unsigned;using GLenum=unsigned;
#define LL_DARWIN 1
#define LL_ARM64 0
#define LL_PROFILE_ZONE_NAMED_CATEGORY_VERTEX(x)
#define LL_PROFILE_ZONE_NUM(x)
#define STOP_GLERROR
#define llassert(x) assert(x)
template<class T>T llmin(T a,T b){return std::min(a,b);}
enum {GL_ARRAY_BUFFER=1,GL_ELEMENT_ARRAY_BUFFER};
struct {bool mIsApple=false;}gGLManager;
unsigned sGLRenderBuffer=1,sGLRenderIndices=2,uploads=0;
void glBufferSubData(GLenum,U32,U32,const void*){++uploads;}
struct LLVertexBuffer {
 LLRenderContentRevision mContentRevision;unsigned mGLBuffer=1,mGLIndices=2;bool mapped=false;
 void _mapBuffer(){mapped=true;}
 void flush_vbo(GLenum,U32,U32,void*,U8*);
};
bool mainThread=true;
bool on_main_thread(){return mainThread;}
struct LLImageGL {
 LLRenderContentRevision mContentRevision;unsigned mTexName=7;
 static void deleteTextures(int,unsigned*){}
 void syncTexName(LLGLuint);
};
'''
SUFFIX=r'''
int main(){
 LLVertexBuffer vb;unsigned char src[16]={1,2,3},dst[16]={};auto before=vb.mContentRevision.get();
 vb.flush_vbo(GL_ARRAY_BUFFER,0,15,src,dst);assert(vb.mContentRevision.get()>before&&uploads==1);
 before=vb.mContentRevision.get();vb.flush_vbo(GL_ELEMENT_ARRAY_BUFFER,0,15,src,dst);assert(vb.mContentRevision.get()>before&&uploads==2);
 gGLManager.mIsApple=true;before=vb.mContentRevision.get();vb.flush_vbo(GL_ARRAY_BUFFER,0,15,src,dst);assert(vb.mContentRevision.get()>before&&vb.mapped&&dst[0]==1&&uploads==2);
 LLImageGL image;before=image.mContentRevision.get();image.syncTexName(8);assert(image.mTexName==8&&image.mContentRevision.get()>before);
 before=image.mContentRevision.get();image.syncTexName(8);assert(image.mContentRevision.get()>before); // Same-name content publication must invalidate.
}
'''
def main():
    code=PREFIX+function('indra/llrender/llvertexbuffer.cpp','void LLVertexBuffer::flush_vbo(')+function('indra/llrender/llimagegl.cpp','void LLImageGL::syncTexName(')+SUFFIX
    with tempfile.TemporaryDirectory() as tmp:
        p=Path(tmp);(p/'test.cpp').write_text(code)
        subprocess.run(['g++','-std=c++17','-Wall','-Wextra','-Werror','-I',str(ROOT/'indra/llrender'),str(p/'test.cpp'),'-o',str(p/'test.exe')],check=True)
        subprocess.run([str(p/'test.exe')],check=True)
    image='indra/llrender/llimagegl.cpp'
    for sig in ['bool LLImageGL::setImage(const U8*','bool LLImageGL::setSubImage(const U8*','bool LLImageGL::setSubImageFromFrameBuffer(','void LLImageGL::destroyGLTexture(','bool LLImageGL::scaleDown(']:
        assert 'if (on_main_thread()) mContentRevision.changed()' in function(image,sig)
    assert 'syncTexName(new_tex_name)' in function(image,'void LLImageGL::syncToMainThread(')
    vertex='indra/llrender/llvertexbuffer.cpp'
    for sig in ['bool LLVertexBuffer::allocateBuffer(','void LLVertexBuffer::_unmapBuffer(','void LLVertexBuffer::destroyGLBuffer(','void LLVertexBuffer::destroyGLIndices(']:
        assert 'mContentRevision.changed()' in function(vertex,sig)
    assert 'mContentRevision.changed(); mTexName = texName;' in (ROOT/'indra/llrender/llimagegl.h').read_text()
    print('PASS: production vertex/index/deferred upload and same-name texture publication revisions; mutation-hook inventory')
if __name__=='__main__':main()
