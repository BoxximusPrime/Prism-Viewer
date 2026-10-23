"""Keep prepared main batches alive when another view replaces group geometry."""
import os
from pathlib import Path
import shutil
import subprocess
import tempfile
from test_local_light_admission import ROOT, function


def main():
    source = (ROOT/'indra/newview/llspatialpartition.cpp').read_text(encoding='utf-8')
    display = (ROOT/'indra/newview/llviewerdisplay.cpp').read_text(encoding='utf-8')
    retain = display.index('const auto main_draw_infos = result.retainDrawInfos();')
    assert display.index('gPipeline.stateSort(*LLViewerCamera::getInstance(), result);') < retain
    assert retain < display.index('gPipeline.generateMainShadowMaps(') < display.index('gPipeline.renderGeomDeferred(')
    code = r'''
#include <algorithm>
#include <cassert>
#include <cstdint>
#include <vector>
#include "llpointer.h"
void LLPointerBase::wild_dtor(std::string_view) { std::abort(); }
using U32=uint32_t;
struct LLRenderPass { static constexpr U32 NUM_RENDER_TYPES=3; };
int destroyed=0, buffers_destroyed=0;
struct Buffer {
 int refs=0; int vertices=123;
 void ref(){++refs;} void unref(){if(!--refs)delete this;}
 ~Buffer(){++buffers_destroyed;}
};
struct LLDrawInfo {
 int refs=0; LLPointer<Buffer> buffer=new Buffer;
 void ref(){++refs;} void unref(){if(!--refs)delete this;}
 ~LLDrawInfo(){++destroyed;}
};
struct LLCullResult {
 std::vector<LLDrawInfo*> mRenderMap[3]; U32 mRenderMapSize[3]{};
 std::vector<LLPointer<LLDrawInfo>> retainDrawInfos() const;
};
'''
    code += function(source, 'std::vector<LLPointer<LLDrawInfo>> LLCullResult::retainDrawInfos() const')
    code += r'''
int main(){
 LLCullResult main;
 assert(main.retainDrawInfos().empty());
 std::vector<LLPointer<LLDrawInfo>> group{new LLDrawInfo,new LLDrawInfo};
 LLDrawInfo* first=group[0];LLDrawInfo* second=group[1];
 // Include duplicate batches across passes and unused capacity/sentinel entries.
 main.mRenderMap[0]={first,second,nullptr};main.mRenderMapSize[0]=2;
 main.mRenderMap[2]={first,nullptr};main.mRenderMapSize[2]=1;
 {
  const auto held=main.retainDrawInfos();assert(held.size()==3);
  // An intervening shadow view clears and rebuilds the owning group's draw map.
  group.clear();assert(destroyed==0&&buffers_destroyed==0);
  group.emplace_back(new LLDrawInfo);
  assert(main.mRenderMap[0][0]->buffer->vertices==123);
  assert(main.mRenderMap[0][1]->buffer->vertices==123);
  assert(first->refs==2&&second->refs==1);
 }
 assert(destroyed==2&&buffers_destroyed==2); // release at end of main submission
 group.clear();assert(destroyed==3&&buffers_destroyed==3);
}
'''
    compiler=os.environ.get('CXX') or shutil.which('g++') or shutil.which('clang++')
    if not compiler: raise RuntimeError('C++17 compiler required')
    with tempfile.TemporaryDirectory(prefix='draw-lifetime-') as tmp:
        src=Path(tmp)/'test.cpp';exe=Path(tmp)/('test.exe' if os.name=='nt' else 'test')
        src.write_text(code,encoding='utf-8')
        subprocess.run([compiler,'-std=c++17','-I'+str(ROOT/'indra/llcommon'),str(src),'-o',str(exe)],check=True)
        subprocess.run([str(exe)],check=True)
    print('PASS: production draw retention and LLPointer survive group replacement, preserve buffers, ignore inactive capacity, and release duplicate references at scope end')

if __name__=='__main__':main()
