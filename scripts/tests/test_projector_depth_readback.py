"""Exercise production diagnostic readback with hostile GL pack state and failures."""
from pathlib import Path
import subprocess,tempfile
from test_camera_smoothing import function
ROOT=Path(__file__).resolve().parents[2]
PREFIX=r'''#include <cassert>
#include <vector>
#include <map>
#include <string>
#include <sstream>
#include "llprojectorshadowdiagnostics.h"
using U32=uint32_t;using GLint=int;using GLenum=unsigned;
enum {GL_PIXEL_PACK_BUFFER_BINDING=1,GL_PACK_ALIGNMENT,GL_PACK_ROW_LENGTH,GL_PACK_SKIP_ROWS,GL_PACK_SKIP_PIXELS,GL_PACK_SWAP_BYTES,GL_PIXEL_PACK_BUFFER,GL_DEPTH_COMPONENT,GL_UNSIGNED_INT};
constexpr int GL_FALSE=0,GL_NO_ERROR=0;
std::map<int,int> pack={{1,99},{2,8},{3,33},{4,5},{5,7},{6,1}};
int error=0,reads=0;bool enabled=true;
int gSavedSettings=0;
template<class T>struct LLCachedControl {LLCachedControl(int,const char*,bool){} operator bool()const{return enabled;}};
#define LL_AUTOMATION_CPU_SCOPE(x)
std::ostringstream warnings;
#define LL_WARNS(x) warnings
#define LL_ENDL "\n"
void glGetIntegerv(int key,int* out){*out=pack.at(key);}
void glBindBuffer(int,int v){pack[GL_PIXEL_PACK_BUFFER_BINDING]=v;}
void glPixelStorei(int k,int v){pack[k]=v;}
void glReadPixels(int,int,int w,int h,int,int,void* data){++reads;assert(pack[1]==0&&pack[2]==4&&pack[3]==0&&pack[4]==0&&pack[5]==0&&pack[6]==0);for(int i=0;i<w*h;++i)static_cast<U32*>(data)[i]=i;}
unsigned glGetError(){return error;}
struct LLRenderTarget {int width=4,height=3,depth=1;int getWidth(){return width;}int getHeight(){return height;}int getDepth(){return depth;}};
'''
SUFFIX=r'''
int main(){
 LLRenderTarget target;LLProjectorShadowDiagnostics::Record record;auto saved=pack;
 auto result=readProjectorComparisonDepth(target,record);assert(result.size()==12&&result[11]==11&&pack==saved);
 error=1;result=readProjectorComparisonDepth(target,record);assert(result.empty()&&pack==saved&&std::string(record.depthStatus)=="readback_error");error=0;
 target.width=1025;auto n=reads;assert(readProjectorComparisonDepth(target,record).empty()&&reads==n&&pack==saved);
 target.width=4;enabled=false;assert(readProjectorComparisonDepth(target,record).empty()&&reads==n&&pack==saved);
}
'''
def main():
    code=PREFIX+function('indra/newview/pipeline.cpp','static std::vector<U32> readProjectorComparisonDepth(')+SUFFIX
    with tempfile.TemporaryDirectory() as tmp:
        p=Path(tmp);(p/'test.cpp').write_text(code)
        subprocess.run(['g++','-std=c++17','-Wall','-Wextra','-Werror','-I',str(ROOT/'indra/newview'),'-I',str(ROOT/'indra/llrender'),str(p/'test.cpp'),'-o',str(p/'test.exe')],check=True)
        subprocess.run([str(p/'test.exe')],check=True)
    print('PASS: production readback restores PBO/pack state; errors, disabled mode and size bound do not publish depth')
if __name__=='__main__':main()
