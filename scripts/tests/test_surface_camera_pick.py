"""Run the actual camera pick callback with a small viewer stub."""
from pathlib import Path
import subprocess
import tempfile

source = (Path(__file__).resolve().parents[2] / 'indra/newview/lltoolfocus.cpp').read_text()
start = source.index('void LLToolCamera::pickCallback(')
end = source.index('{', start) + 1
depth = 1
while depth:
    depth += (source[end] == '{') - (source[end] == '}')
    end += 1

code = r'''
#include <cassert>
#include <string>
using MASK=int;
constexpr int MASK_ALT=1, MASK_CONTROL=2, MASK_SHIFT=4, CAMERA_MODE_CUSTOMIZE_AVATAR=1, SELECT_TYPE_HUD=2;
constexpr bool ANIMATE=true;
struct LLVector3 { explicit LLVector3(const float*) {} };
struct LLVector3d { bool zero=false; bool isExactlyZero() const { return zero; } };
struct LLVector4a { float data[4]{}; void clear(){} const float* getF32ptr() const {return data;} };
struct LLViewerObject { bool hud=false; bool isHUDAttachment(){return hud;} bool isAttachment(){return false;} bool permYouOwner(){return false;} } object;
struct LLVOAvatar: LLViewerObject { bool isSelf(){return true;} static LLVOAvatar* findAvatarFromAttachment(LLViewerObject*){static LLVOAvatar a; return &a;} };
LLVOAvatar* gAgentAvatarp=nullptr;
bool isAgentAvatarValid(){return false;}
struct LLPickInfo { struct {int mX=10,mY=20;} mMousePt; int mKeyMask=MASK_ALT; LLVector3d mPosGlobal; int mObjectID=0; LLViewerObject* obj=&object; LLViewerObject* getObject() const {return obj;} };
struct LLToolCamera {
    bool mClickPickPending=true, mValidClickPoint=false, mMiddleMouseGesture=true, mMouseSteering=false;
    int mMouseDownX=0,mMouseDownY=0;
    static LLToolCamera* getInstance();
    const char* getName(){return "Camera";}
    static void pickCallback(const LLPickInfo&);
} camera;
LLToolCamera* LLToolCamera::getInstance(){return &camera;}
struct LLToolMgr { static LLToolMgr* getInstance(){static LLToolMgr m;return &m;} LLToolCamera* getCurrentTool(){return &camera;} LLToolCamera* getBaseTool(){return &camera;} };
struct LLObjectSelectionHandle { LLObjectSelectionHandle* operator->(){return this;} int getObjectCount(){return 0;} int getSelectType(){return 0;} };
struct LLSelectMgr { static LLSelectMgr* getInstance(){static LLSelectMgr m;return &m;} LLObjectSelectionHandle getSelection(){return {};} };
struct LLFloaterCamera { static bool inFreeCameraMode(){return false;} };
struct { bool getBOOL(const char*){return false;} } gSavedSettings;
struct { void setCameraDrivenByKeys(bool){} } *gMorphView=nullptr;
struct LLViewerJoystick { bool fly=false; static LLViewerJoystick* getInstance(){static LLViewerJoystick j;return &j;} bool getOverrideCamera(){return fly;} };
bool gCameraBtnZoom=true;
struct { LLVector3d getPosGlobalFromAgent(LLVector3){return {};} } gAgent;
struct { int mode=0, focuses=0, aligns=0, step=0, focus_step=0, align_step=0;
    int getCameraMode(){return mode;} bool cameraMouselook(){return mode==2;} bool cameraCustomizeAvatar(){return mode==1;} bool cameraThirdPerson(){return mode==0;}
    void setFocusOnAvatar(bool,bool){} void setFocusGlobal(const LLPickInfo&){++focuses;focus_step=++step;}
    void alignToSurface(LLVector3d,LLVector3){++aligns;align_step=++step;}
    LLVector3d getCameraPositionGlobal(){return {};} void setCameraPosAndFocusGlobal(LLVector3d,LLVector3d,int){}
} gAgentCamera;
struct Viewer { bool name_tag=false; LLViewerObject* hit=&object; int picks=0, x=0, y=0;
    void moveCursorToCenter(){} bool getLeftMouseDown(){return false;}
    template<class... T> LLViewerObject* cursorIntersect(int px,int py,float, void*,int,bool,bool,bool,bool,void*,void*,void*,LLVector4a*,void*,LLVector4a*,void*,void*,void*,bool* tag) {
        ++picks; x=px;y=py;*tag=name_tag;return hit;
    }
} viewer;
Viewer* gViewerWindow=&viewer;
'''
# cursorIntersect's fixed signature needs no template deduction for nullptr arguments.
code = code.replace('    template<class... T> LLViewerObject* cursorIntersect', '    LLViewerObject* cursorIntersect')
code += source[start:end]
code += r'''
void reset() { camera=LLToolCamera{}; gAgentCamera.focuses=gAgentCamera.aligns=gAgentCamera.step=0; viewer.picks=0; viewer.hit=&object; viewer.name_tag=false; object.hud=false; }
int main() {
    for(int mask : {MASK_ALT, MASK_ALT|MASK_CONTROL, MASK_ALT|MASK_SHIFT, MASK_ALT|MASK_CONTROL|MASK_SHIFT}) {
        reset(); LLPickInfo pick; pick.mKeyMask=mask; LLToolCamera::pickCallback(pick);
        assert(gAgentCamera.focuses==1 && gAgentCamera.aligns==1 && viewer.picks==1);
        assert(gAgentCamera.focus_step < gAgentCamera.align_step && viewer.x==10 && viewer.y==20);
        assert(camera.mValidClickPoint && !camera.mClickPickPending);
        LLToolCamera::pickCallback(pick); assert(gAgentCamera.aligns==1);
    }
    reset(); camera.mMiddleMouseGesture=false; LLToolCamera::pickCallback(LLPickInfo{});
    assert(gAgentCamera.focuses==1 && gAgentCamera.aligns==0 && viewer.picks==0);
    reset(); viewer.name_tag=true; LLToolCamera::pickCallback(LLPickInfo{});
    assert(gAgentCamera.focuses==1 && gAgentCamera.aligns==0);
    reset(); viewer.hit=nullptr; LLToolCamera::pickCallback(LLPickInfo{});
    assert(gAgentCamera.focuses==1 && gAgentCamera.aligns==0);
    reset(); LLPickInfo sky; sky.obj=nullptr; sky.mPosGlobal.zero=true; LLToolCamera::pickCallback(sky);
    assert(!camera.mValidClickPoint && viewer.picks==0 && gAgentCamera.aligns==0);
    reset(); object.hud=true; LLToolCamera::pickCallback(LLPickInfo{});
    assert(!camera.mValidClickPoint && viewer.picks==0 && gAgentCamera.aligns==0);
}
'''
code = code.replace('#include <cassert>', '#include <cassert>\n#include <initializer_list>')
with tempfile.TemporaryDirectory(prefix='surface-pick-') as directory:
    cpp = Path(directory) / 'test.cpp'
    exe = Path(directory) / 'test.exe'
    cpp.write_text(code)
    subprocess.run(['g++', '-std=c++17', str(cpp), '-o', str(exe)], check=True)
    subprocess.run([str(exe)], check=True)
print('PASS: async focus precedes one-shot alignment for modifier combinations; ordinary clicks and invalid picks')
