"""Exercise production texture binding dependency overrides and fallbacks."""
from pathlib import Path
import subprocess,tempfile
from test_camera_smoothing import function
ROOT=Path(__file__).resolve().parents[2]
PREFIX=r"""
#include "llrendercontentrevision.h"
#include <cassert>
#include <sstream>
using U32=unsigned;using S32=int;
#define LL_PROFILE_ZONE_SCOPED_CATEGORY_PIPELINE
#define LL_PROFILE_ZONE_NAMED(x)
#define LL_DEBUGS(x) diagnosticLog
#define LL_ENDL "\n"
std::ostringstream diagnosticLog;
void stop_glerror(){}
unsigned sGLTextureType[]={0,1,2},GL_TEXTURE0=0;
void glBindTexture(unsigned,unsigned){}
void glActiveTexture(unsigned){}
struct {int mCurrTextureUnitIndex=0;void flush(){}}gGL;
struct LLImageGL {
 LLRenderContentRevision revision;unsigned name=1;bool mHasMipMaps=false,mTexOptionsDirty=false;int mAddressMode=0,mFilterOption=0;
 static LLImageGL* sDefaultGLTexture;
 unsigned getTexName(){return name;}int getTarget(){return 1;}
 LLRenderContentRevision::Watch watchContent(){return revision.watch();}
 bool updateBindStats(){return true;}void forceUpdateBindStats(){}
};
LLImageGL* LLImageGL::sDefaultGLTexture=nullptr;
struct LLTexture;
struct LLTexUnit {
 using eTextureType=int;
 int mIndex=0,mCurrTexType=0;unsigned mCurrTexture=0;bool mHasMipMaps=false;
 LLRenderContentRevision::Watch mBoundContent;
 void activate(){}void enable(int type){mCurrTexType=type;mBoundContent={};}
 void setTextureAddressMode(int){}void setTextureFilteringOption(int){}
 void setTextureAddressModeFast(int,int){}void setTextureFilteringOptionFast(int,int){}
 bool bind(LLImageGL*,bool=true,bool=false,S32=0);
 bool bind(LLTexture*,bool=true,bool=false);
 bool bindManual(int,U32,bool=false);void bindFast(LLTexture*);
};
LLTexUnit* unit;
struct LLTexture {
 LLImageGL* image;LLImageGL* fallback;
 LLImageGL* getGLTexture(){return image;}
 void setActive(){}void updateBindStatsForTester(){}void forceImmediateUpdate(){}
 bool bindDefaultImage(int){return unit->bind(fallback);}
};
"""
SUFFIX=r"""
int main(){
 LLTexUnit binding;unit=&binding;LLImageGL a,b; b.name=2;
 assert(!binding.bind(static_cast<LLImageGL*>(nullptr)));
 assert(binding.bind(&a));auto aWatch=binding.mBoundContent;assert(aWatch.revision==a.revision.get());
 assert(binding.bind(&a));assert(binding.mBoundContent.revision==aWatch.revision);
 binding.bind(&a,true,false,17);assert(binding.mBoundContent.revision==0);
 binding.bind(&a);binding.bindManual(1,1);assert(binding.mBoundContent.revision==0);
 LLTexture managed{&a,&b};binding.bind(&managed);assert(binding.mBoundContent.revision==a.revision.get());
 a.name=0;binding.bind(&managed);assert(binding.mBoundContent.revision==b.revision.get());
 binding.bindFast(&managed);assert(binding.mBoundContent.revision==b.revision.get());
 LLImageGL::sDefaultGLTexture=&b;binding.bind(&a);assert(binding.mBoundContent.revision==b.revision.get());
 a.name=3;binding.bindFast(&managed);assert(binding.mBoundContent.revision==a.revision.get());
 b.revision.changed();assert(!binding.mBoundContent.changed());a.revision.changed();assert(binding.mBoundContent.changed());
}
"""
def main():
 code=PREFIX+''.join(function('indra/llrender/llrender.cpp',sig) for sig in ['void LLTexUnit::bindFast(','bool LLTexUnit::bind(LLTexture*','bool LLTexUnit::bind(LLImageGL*','bool LLTexUnit::bindManual('])+SUFFIX
 with tempfile.TemporaryDirectory() as tmp:
  p=Path(tmp);(p/'test.cpp').write_text(code)
  subprocess.run(['g++','-std=c++17','-Wall','-Wextra','-Wno-unused-parameter','-Werror','-I',str(ROOT/'indra/llrender'),str(p/'test.cpp'),'-o',str(p/'test.exe')],check=True)
  subprocess.run([str(p/'test.exe')],check=True)
 print('PASS: production texture binds, same-name binding, manual overrides, default-image fallback, null input and relevant mutation')
if __name__=='__main__':main()
