"""Conservative projector screen coverage and separable cleanup support."""
from pathlib import Path
import subprocess, tempfile
ROOT = Path(__file__).resolve().parents[2]
CODE = r"""
#define near
#include "llprojectorresolvebounds.h"
#undef near
#include <glm/gtc/matrix_transform.hpp>
#include <cassert>
#include <iostream>
int main() {
 using namespace LLProjectorResolve;
 const auto view=glm::perspective(glm::radians(70.),1.6,.1,100.);
 const auto light=glm::perspective(glm::radians(40.),1.,.1,15.);
 const auto tex=glm::translate(glm::dmat4(1.),glm::dvec3(.5))*glm::scale(glm::dmat4(1.),glm::dvec3(.5));
 unsigned seed=19;auto random=[&](){seed=1664525u*seed+1013904223u;return double(seed%10001)/10000.;};
 for(int n=0;n<2000;++n) {
  const auto placement=glm::translate(glm::dmat4(1.),glm::dvec3(random()*30-15,random()*20-10,random()*20-10)) *
   glm::rotate(glm::dmat4(1.),random()*6.28,glm::dvec3(0,1,0));
  const auto matrix=view*placement*glm::inverse(tex*light);
  const auto r=project(matrix,1600,1000);
  assert(r.left>=0 && r.bottom>=0 && r.right<=1600 && r.top<=1000);
  for(int i=0;i<100;++i) {
   const auto p=matrix*glm::dvec4(random(),random(),random(),1.);
   if(p.w<=0 || p.z < -p.w) continue;
   const auto uv=glm::dvec2(p)/p.w*.5+.5;
   if(uv.x<0 || uv.y<0 || uv.x>=1 || uv.y>=1) continue;
   assert(!r.empty() && uv.x*1600>=r.left && uv.x*1600<r.right && uv.y*1000>=r.bottom && uv.y*1000<r.top);
  }
 }
 auto invalid=glm::dmat4(1.);invalid[0][0]=NAN;assert(project(invalid,128,128).full(128,128));
 assert(project(glm::translate(glm::dmat4(1.),glm::dvec3(0,0,-5)),128,128).empty());
 Rect r{40,50,60,70};const auto h=r.expanded(CLEANUP_RADIUS,0,128,128),v=h.expanded(0,CLEANUP_RADIUS,128,128);
 assert(h.left==16 && h.right==84 && h.bottom==50 && v.bottom==26 && v.top==94);
 Rect empty;assert(empty.expanded(24,24,128,128).empty());empty.include(r);assert(empty.left==40);
 std::cout << "PASS: 200000 projected interior samples, near-plane crossings, invalid/empty bounds, pair union and filter expansion\n";
}
"""
with tempfile.TemporaryDirectory() as temp:
    p=Path(temp);(p/'test.cpp').write_text(CODE)
    subprocess.run(['g++','-std=c++17','-O2','-Wall','-Wextra','-Werror','-I',str(ROOT/'indra/newview'),'-I',str(ROOT/'build-vc170-64/packages/include'),str(p/'test.cpp'),'-o',str(p/'test.exe')],check=True)
    subprocess.run([str(p/'test.exe')],check=True)
shader=(ROOT/'indra/newview/app_settings/shaders/class1/deferred/blurLightF.glsl').read_text()
assert '12.0)' in shader and 'ceil(2.0 * sigma)' in shader, 'Revalidate maximum cleanup support'
