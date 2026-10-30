"""Exercise the production surface-alignment calculation with viewer API stubs."""
from pathlib import Path
import subprocess
import tempfile

ROOT = Path(__file__).resolve().parents[2]
source = (ROOT / 'indra/newview/llagentcamera.cpp').read_text()
start = source.index('void LLAgentCamera::alignToSurface(')
end = source.index('{', start) + 1
depth = 1
while depth:
    depth += (source[end] == '{') - (source[end] == '}')
    end += 1

tool = (ROOT / 'indra/newview/lltoolfocus.cpp').read_text()
assert tool.index('gAgentCamera.setFocusGlobal(pick_info)') < tool.index('gAgentCamera.alignToSurface(')
assert '!hit->isHUDAttachment() && !name_tag' in tool


def tool_method(signature):
    start = tool.index(signature)
    end = tool.index('{', start) + 1
    depth = 1
    while depth:
        depth += (tool[end] == '{') - (tool[end] == '}')
        end += 1
    return tool[start:end]

harness = r'''
#include <cassert>
#include <cmath>
#include <limits>
using F32 = float;
using F64 = double;
#define llfinite std::isfinite
struct LLVector3 {
    float x,y,z;
    static const LLVector3 z_axis;
    LLVector3 operator%(LLVector3 b) const { return {y*b.z-z*b.y,z*b.x-x*b.z,x*b.y-y*b.x}; }
    bool isNull() const { return x*x+y*y+z*z < 1e-12f; }
    bool isFinite() const { return std::isfinite(x) && std::isfinite(y) && std::isfinite(z); }
    float normalize() { float n=std::sqrt(x*x+y*y+z*z); if(n>0) {x/=n;y/=n;z/=n;} return n; }
};
const LLVector3 LLVector3::z_axis{0,0,1};
struct LLVector3d {
    double x,y,z;
    LLVector3d(double a=0,double b=0,double c=0):x(a),y(b),z(c){}
    LLVector3d(LLVector3 a):x(a.x),y(a.y),z(a.z){}
    bool isFinite() const { return std::isfinite(x) && std::isfinite(y) && std::isfinite(z); }
    double length() const { return std::sqrt(x*x+y*y+z*z); }
};
LLVector3d operator+(LLVector3d a,LLVector3d b){return {a.x+b.x,a.y+b.y,a.z+b.z};}
LLVector3d operator-(LLVector3d a,LLVector3d b){return {a.x-b.x,a.y-b.y,a.z-b.z};}
LLVector3d operator*(LLVector3d a,double b){return {a.x*b,a.y*b,a.z*b};}
struct LLUUID { static int null; }; int LLUUID::null=0;
struct LLAgentCamera {
    LLVector3d camera, result, focus;
    float mCameraFOVZoomFactor=3;
    int calls=0, unlocks=0;
    LLVector3d getCameraPositionGlobal() const {return camera;}
    void setFocusOnAvatar(bool a,bool b){assert(!a && !b); ++unlocks;}
    void setCameraPosAndFocusGlobal(LLVector3d p,LLVector3d f,int id){result=p;focus=f;assert(id==0);++calls;}
    void alignToSurface(const LLVector3d&,LLVector3);
};
'''
harness += source[start:end]
harness += r'''
int main() {
    LLAgentCamera c; c.camera={3,4,0};
    c.alignToSurface({0,0,0},{0,0,2});
    c.alignToSurface({0,0,0},{0,0,-2});
    assert(c.calls==0 && c.unlocks==0 && c.mCameraFOVZoomFactor==3);
    c.alignToSurface({0,0,0},{0,2,0});
    assert(c.calls==1 && c.unlocks==1 && c.mCameraFOVZoomFactor==0);
    assert(std::abs(c.result.x)<1e-6 && std::abs(c.result.y-5)<1e-6 && std::abs(c.result.z)<1e-6);
    c.camera={15,20,30}; c.alignToSurface({10,20,30},{-3,0,0});
    assert(c.calls==2 && std::abs(c.result.x-5)<1e-6 && c.result.y==20 && c.result.z==30);
    c.alignToSurface({10,20,30},{0,0,0});
    c.alignToSurface({15,20,30},{1,0,0});
    c.alignToSurface({0,0,0},{NAN,0,0});
    c.alignToSurface({INFINITY,0,0},{1,0,0});
    assert(c.calls==2 && c.unlocks==2);
    LLAgentCamera tilted; tilted.camera={3,4,0};
    tilted.alignToSurface({0,0,0},{0.0001f,0,1});
    assert(tilted.calls==1);
}
'''
gesture_harness = r"""
#include <cassert>
using S32=int; using MASK=int;
constexpr MASK MASK_ALT=1, MASK_CONTROL=2, MASK_SHIFT=4;
struct LLToolCamera {
    bool mMiddleMouseGesture=false, captured=false;
    int downs=0, ups=0, last_mask=0;
    bool hasMouseCapture(){return captured;}
    bool handleMouseDown(S32, S32, MASK mask){captured=true; ++downs; last_mask=mask; return true;}
    bool handleMouseUp(S32, S32, MASK mask){captured=false; mMiddleMouseGesture=false; ++ups; last_mask=mask; return true;}
    bool handleMiddleMouseDown(S32, S32, MASK);
    bool handleMiddleMouseUp(S32, S32, MASK);
};
"""
gesture_harness += tool_method('bool LLToolCamera::handleMiddleMouseDown(')
gesture_harness += tool_method('bool LLToolCamera::handleMiddleMouseUp(')
gesture_harness += r"""
int main() {
    LLToolCamera c;
    assert(!c.handleMiddleMouseDown(0,0,MASK_CONTROL));
    assert(!c.handleMiddleMouseUp(0,0,MASK_ALT));
    for (int mask : {MASK_ALT, MASK_ALT|MASK_CONTROL, MASK_ALT|MASK_SHIFT,
                     MASK_ALT|MASK_CONTROL|MASK_SHIFT}) {
        assert(c.handleMiddleMouseDown(10,20,mask));
        assert(c.mMiddleMouseGesture && c.captured && c.last_mask==mask);
        assert(!c.handleMiddleMouseDown(10,20,mask));
        assert(c.handleMiddleMouseUp(11,21,0)); // Modifier can be released first.
        assert(!c.mMiddleMouseGesture && !c.captured);
    }
    assert(c.downs==4 && c.ups==4);
    c.captured=true; // A left-button drag already owns the camera.
    assert(!c.handleMiddleMouseDown(0,0,MASK_ALT));
    assert(!c.handleMiddleMouseUp(0,0,MASK_ALT));
    assert(c.captured && c.downs==4 && c.ups==4);
}
"""
gesture_harness = gesture_harness.replace('#include <cassert>', '#include <cassert>\n#include <initializer_list>')
with tempfile.TemporaryDirectory(prefix='surface-camera-') as directory:
    cpp = Path(directory) / 'test.cpp'
    exe = Path(directory) / 'test.exe'
    cpp.write_text(harness)
    subprocess.run(['g++', '-std=c++17', str(cpp), '-o', str(exe)], check=True)
    subprocess.run([str(exe)], check=True)
    cpp.write_text(gesture_harness)
    subprocess.run(['g++', '-std=c++17', str(cpp), '-o', str(exe)], check=True)
    subprocess.run([str(exe)], check=True)
print('PASS: surface camera direction, preserved distance, vertical-normal rejection, invalid geometry, modifier combinations and release')
