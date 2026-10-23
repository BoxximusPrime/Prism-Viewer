"""Exercise production receiver bounds, fog admission and face-pool restoration."""
import os
from pathlib import Path
import shutil
import subprocess
import tempfile
from test_local_light_admission import ROOT, function


def main():
    source = (ROOT/'indra/newview/pipeline.cpp').read_text(encoding='utf-8')
    gltf = (ROOT/'indra/newview/gltfscenemanager.cpp').read_text(encoding='utf-8')
    pools = (ROOT/'indra/newview/lldrawpool.cpp').read_text(encoding='utf-8')
    display = (ROOT/'indra/newview/llviewerdisplay.cpp').read_text(encoding='utf-8')
    assert display.index('gGLTFMaterialList.flushMaterials()') < display.index('gPipeline.stateSort(') < display.index('gPipeline.prepareReceiverLightAdmission()') < display.index('gPipeline.generateMainShadowMaps(')
    shadow = function(source, 'void LLPipeline::generateSunShadow(')
    assert shadow.index('generate_directional();') < shadow.index('const bool gen_shadow')
    wrapper = function(source, 'void LLPipeline::generateMainShadowMaps(')
    assert wrapper.index('saveDrawOrder()') < wrapper.index('generateSunShadow(') < wrapper.index('generateHairDepth(') < wrapper.index('restoreDrawOrder()') < wrapper.index('sCull = main_cull;')
    fog = function(source, 'std::vector<LLPointer<LLDrawable>> LLPipeline::collectVolumeFogLights(')
    assert 'getProjectorShadowIndex' not in fog
    assert 'collectVolumeFogLights(volumes)' in function(source, 'void LLPipeline::bindVolumeFogLighting(')
    assert 'getReceiverLightBounds(draw, fallback_extents)' in function(source, 'bool LLPipeline::selectAlphaLights(')
    assert 'selectAlphaLights(draw, fallback_extents)' in function(source, 'void LLPipeline::bindAlphaLights(LLGLSLShader& shader, LLDrawInfo&')
    assert 'getReceiverLightBounds(asset, node, primitive, rigged, asset_to_agent)' in function(gltf, 'void GLTFSceneManager::render(Asset&')
    code = r'''
#include <cassert>
#include <string>
#include <map>
#include <functional>
#include <glm/glm.hpp>
#include <glm/gtc/type_ptr.hpp>
#include <glm/gtc/matrix_transform.hpp>
#include <glm/gtc/quaternion.hpp>
#include "llalphalightselection.h"
using U8=unsigned char;
using F32=float; using S32=int; using U32=unsigned;
#define llassert assert
const float F32_MAX=std::numeric_limits<float>::max();
template<class T> T llclamp(T x,T a,T b){return std::clamp(x,a,b);}
template<class T> T llmin(T a,T b){return std::min(a,b);}
template<class T> T llmax(T a,T b){return std::max(a,b);}
bool llfinite(float x){return std::isfinite(x);}
struct LLVector3 {
    float mV[3]{};
    static const LLVector3 zero;
    float operator[](int i)const{return mV[i];}
    bool operator==(const LLVector3& o)const{return std::equal(mV,mV+3,o.mV);}
    LLVector3 operator-(const LLVector3& o)const{return {{mV[0]-o[0],mV[1]-o[1],mV[2]-o[2]}};}
    LLVector3 operator*(const glm::quat& q)const{auto v=q*glm::vec3(mV[0],mV[1],mV[2]);return {{v.x,v.y,v.z}};}
    float length()const{return std::sqrt(mV[0]*mV[0]+mV[1]*mV[1]+mV[2]*mV[2]);}
    bool isFinite()const{return llfinite(mV[0])&&llfinite(mV[1])&&llfinite(mV[2]);}
};
const LLVector3 LLVector3::zero;
glm::quat operator~(const glm::quat& q){return glm::inverse(q);}
struct LLVector4a{float v[4]{};const float* getF32ptr()const{return v;}};
template<class T>struct LLPointer{T* p;LLPointer(T* p):p(p){}operator T*()const{return p;}T*get()const{return p;}T*operator->()const{return p;}};
struct SkinInfo{};
struct Avatar{LLVector3 extents[2];const LLVector3* getLastAnimExtents()const{return extents;}struct Palette{std::vector<int>mMatrixPalette;};Palette palette;const Palette&updateSkinInfoMatrixPalette(SkinInfo*){return palette;}};
struct Matrix{float mMatrix[4][4];};
struct LLDrawInfo{LLPointer<Avatar> mAvatar{nullptr};SkinInfo*mSkinInfo=nullptr;U32 mAlphaLightFrame=0;LLAlphaLightSelection::Selection mAlphaLightSelection; Matrix* mModelMatrix=nullptr; LLAlphaLightSelection::Bounds mReceiverLightBounds;};
struct LLColor3{float value=1;float magVecSquared()const{return value*value;}};
struct Volume{bool light=true,hud=false,attached=false,spot=false;float radius=10,range=10;LLColor3 color;
 bool getIsLight()const{return light;} bool isHUDAttachment()const{return hud;} bool isAttachment()const{return attached;}
 bool isLightSpotlight()const{return spot;}float getLightRadius()const{return radius;}LLColor3 getLightLinearColor()const{return color;}};
struct Object{int id;int getID()const{return id;}};
struct LLDrawable{Volume volume;Object object;LLVector3 position;bool dead=false,light=true;enum{LIGHT};
 bool isDead()const{return dead;}bool isState(int)const{return light;}Volume* getVOVolume(){return &volume;}
 Object* getVObj(){return &object;}LLVector3 getPositionAgent()const{return position;}};

struct Settings{std::map<std::string,float> values;float getF32(const char* key){return values[key];}bool getBOOL(const char* key){return values[key]!=0;}}gSavedSettings;
template<class T>struct LLCachedControl{Settings& s;const char* key;LLCachedControl(Settings& s,const char* k,T):s(s),key(k){}operator T()const{return T(s.values[key]);}};
struct LLViewerCamera{static LLViewerCamera& instance(){static LLViewerCamera c;return c;} LLVector3 getOrigin(){return {};}};
struct LLEnvironment{static LLEnvironment& instance(){static LLEnvironment e;return e;}float getWaterHeight(){return -100;}};
namespace LLVolumeFog{constexpr int MAX_LIGHTS=8,MAX_PROJECTORS=4;struct Volume{LLVector3 center,halfSize;glm::quat rotation{1,0,0,0};};}
struct Projection{float range;};Projection getProjectorParams(LLDrawable* d){return {d->volume.range};}
struct LLPipeline{
 bool ground=false;static inline bool sRenderAttachedLights=true;struct Nearby{LLDrawable* drawable;};std::vector<Nearby> mNearbyLights;
 bool useGroundFog()const{return ground;}
 U32 mAlphaLightFrame=1;LLAlphaLightSelection::Selector mAlphaLightSelector;std::map<const Avatar*,LLAlphaLightSelection::Selection>mAlphaAvatarLights;
 bool selectAlphaLights(LLDrawInfo&,const LLVector4a*);
 static LLAlphaLightSelection::Bounds getReceiverLightBounds(const LLDrawInfo&,const LLVector4a*);
 std::vector<LLPointer<LLDrawable>> collectVolumeFogLights(const std::vector<LLVolumeFog::Volume>&);
};
struct Node{glm::mat4 mAssetMatrix{1};int mSkin=0,mMesh=0;};
struct VertexBuffer{bool missing=false;bool isNull()const{return missing;}};
struct Primitive{VertexBuffer mVertexBuffer;LLAlphaLightSelection::Bounds mAlphaBounds;bool mAlphaSkinBoundsValid=true,mAlphaWeightRoundoff=false;float mAlphaWeightMaxSum=1;std::vector<LLAlphaLightSelection::Bounds> mAlphaJointBounds;};
struct Skin{std::vector<int> mJoints;std::vector<glm::mat4> mInverseBindMatricesData;};
struct Mesh{std::vector<Primitive>mPrimitives;};
struct PrimitiveData{int mNodeIndex=0,mPrimitiveIndex=0;};
struct Batch{std::vector<PrimitiveData>mPrimitives;};
struct RenderData{std::array<std::vector<Batch>,16>mBatches;};
struct Asset{std::vector<Node> mNodes;std::vector<Skin> mSkins;std::vector<Mesh>mMeshes;RenderData mRenderData[2];};
struct AssetTransform{glm::mat4 m{1};const float*getF32ptr()const{return glm::value_ptr(m);}};
struct SceneObject{Asset*mGLTFAsset=nullptr;bool dead=false;AssetTransform transform;bool isDead()const{return dead;}AssetTransform getGLTFAssetToAgentTransform()const{return transform;}};
struct LLGLSLShader{struct GLTFVariant{static constexpr U8 ALPHA_BLEND=1,RIGGED=2,UNLIT=4,MULTI_UV=8;};std::vector<int>mGLTFVariants=std::vector<int>(16);};
LLGLSLShader gGLTFPBRMetallicRoughnessProgram;
namespace FSExactOIT{LLGLSLShader&gltfProgram(LLGLSLShader&p){return p;}};
struct GLTFSceneManager{std::vector<SceneObject*>mObjects;void visitReceivers(const std::function<void(const LLAlphaLightSelection::Bounds&)>&,bool opaque=false);static LLAlphaLightSelection::Bounds getReceiverLightBounds(const Asset&,const Node&,const Primitive&,bool,const glm::mat4&);};
struct LLRenderPass{static bool hasRiggedPalette(LLDrawInfo&);};
struct LLFace{};
template<class T>void vector_replace_with_last(std::vector<T>& v,T x){auto i=std::find(v.begin(),v.end(),x);if(i!=v.end()){*i=v.back();v.pop_back();}}
struct LLFacePool{std::vector<LLFace*>mDrawFace,mSavedDrawFace;void saveDrawOrder();void restoreDrawOrder();bool removeFace(LLFace*);void removeFaceReference(LLFace*){}};
'''
    for text, signature in [(source,'LLAlphaLightSelection::Bounds LLPipeline::getReceiverLightBounds('),(source,'bool LLPipeline::selectAlphaLights('),(pools,'bool LLRenderPass::hasRiggedPalette('),(gltf,'LLAlphaLightSelection::Bounds GLTFSceneManager::getReceiverLightBounds('),(gltf,'void GLTFSceneManager::visitReceivers('),(source,'std::vector<LLPointer<LLDrawable>> LLPipeline::collectVolumeFogLights('),(pools,'void LLFacePool::saveDrawOrder('),(pools,'void LLFacePool::restoreDrawOrder('),(pools,'bool LLFacePool::removeFace(')]:
        code += function(text, signature)+'\n'
    code += r'''
int main(){
 using Bounds=LLAlphaLightSelection::Bounds;
 const Bounds box{{-1,-2,-3},{1,2,3}};
 LLDrawInfo draw;draw.mReceiverLightBounds=box;
 assert(LLPipeline::getReceiverLightBounds(draw,nullptr).min==box.min);
 Matrix matrix;auto translate=glm::translate(glm::mat4(1),glm::vec3(10,20,3000));std::copy_n(glm::value_ptr(translate),16,&matrix.mMatrix[0][0]);draw.mModelMatrix=&matrix;
 auto b=LLPipeline::getReceiverLightBounds(draw,nullptr);assert(b.min[2]==2997 && b.max[0]==11);
 Avatar avatar;draw.mAvatar=&avatar;assert(!LLPipeline::getReceiverLightBounds(draw,nullptr).valid());
 LLVector4a fallback[2]={{{2,3,4,0}},{{5,6,7,0}}};b=LLPipeline::getReceiverLightBounds(draw,fallback);assert(b.min[0]==2&&b.max[2]==7);
 avatar.extents[0]={{-2,-3,-4}};avatar.extents[1]={{2,3,4}};assert(LLPipeline::getReceiverLightBounds(draw,fallback).min[0]==-2);
 Asset asset;asset.mNodes.resize(1);asset.mSkins.push_back({{0},{glm::mat4(1)}});Node node;Primitive primitive;primitive.mAlphaBounds=box;primitive.mAlphaJointBounds={box};
 b=GLTFSceneManager::getReceiverLightBounds(asset,node,primitive,false,translate);assert(b.min[2]==2997);
 b=GLTFSceneManager::getReceiverLightBounds(asset,node,primitive,true,translate);assert(b.max[2]==3003);
 asset.mSkins[0].mJoints[0]=99;assert(!GLTFSceneManager::getReceiverLightBounds(asset,node,primitive,true,translate).valid());
 asset.mSkins[0].mJoints[0]=0;asset.mSkins[0].mInverseBindMatricesData.clear();assert(!GLTFSceneManager::getReceiverLightBounds(asset,node,primitive,true,translate).valid());
 asset.mSkins[0].mInverseBindMatricesData={glm::mat4(1)};primitive.mAlphaWeightRoundoff=true;primitive.mAlphaWeightMaxSum=1.01f;b=GLTFSceneManager::getReceiverLightBounds(asset,node,primitive,true,translate);assert(b.min[2]<2997&&b.max[2]>3003);
 asset.mMeshes.push_back({{primitive}});for(int ds=0;ds<2;++ds)for(int variant:{1,3,9,11})asset.mRenderData[ds].mBatches[variant].push_back({{{0,0}}});
 // Opaque and unlit batches must never become lit-alpha receiver demand.
 for(int variant:{0,4,5,7,13,15})asset.mRenderData[0].mBatches[variant].push_back({{{0,0}}});
 SceneObject object;object.mGLTFAsset=&asset;object.transform.m=translate;GLTFSceneManager manager;manager.mObjects={&object};
 gSavedSettings.values["RenderCanUseGLTFPBROpaqueShaders"]=1;int visits=0;auto visitor=[&](const Bounds& b){assert(b.valid()&&b.min[2]>2990);++visits;};
 manager.visitReceivers(visitor);assert(visits==8); // two cull modes times rigged/unrigged and multi/single UV
 for(int ds=0;ds<2;++ds)for(int variant:{0,2,8,10}){auto& b=asset.mRenderData[ds].mBatches[variant];b.clear();b.push_back({{{0,0}}});}
 visits=0;manager.visitReceivers(visitor,true);assert(visits==8);
 visits=0;asset.mMeshes[0].mPrimitives[0].mVertexBuffer.missing=true;manager.visitReceivers(visitor);assert(visits==0);asset.mMeshes[0].mPrimitives[0].mVertexBuffer.missing=false;
 object.dead=true;manager.visitReceivers(visitor);assert(visits==0);object.dead=false;
 gGLTFPBRMetallicRoughnessProgram.mGLTFVariants.resize(3);manager.visitReceivers(visitor);assert(visits==2);gGLTFPBRMetallicRoughnessProgram.mGLTFVariants.resize(16);
 visits=0;gSavedSettings.values["RenderCanUseGLTFPBROpaqueShaders"]=0;manager.visitReceivers(visitor);assert(visits==0);
 LLPipeline alpha;gSavedSettings.values["RenderLocalLightCount"]=1;LLAlphaLightSelection::Candidate light_candidate;light_candidate.id=0;light_candidate.position={0,0,0};light_candidate.radius=100;light_candidate.strength=1;light_candidate.falloff=1;alpha.mAlphaLightSelector.build({light_candidate});
 LLDrawInfo alpha_draw;alpha_draw.mReceiverLightBounds=box;assert(alpha.selectAlphaLights(alpha_draw,nullptr)&&alpha_draw.mAlphaLightSelection.count==1);
 alpha_draw.mReceiverLightBounds={{1000,1000,1000},{1001,1001,1001}};assert(alpha.selectAlphaLights(alpha_draw,nullptr)&&alpha_draw.mAlphaLightSelection.count==1); // submission consumes prepared choice
 ++alpha.mAlphaLightFrame;assert(alpha.selectAlphaLights(alpha_draw,nullptr)&&alpha_draw.mAlphaLightSelection.count==0);
 ++alpha.mAlphaLightFrame;alpha_draw.mReceiverLightBounds={};assert(!alpha.selectAlphaLights(alpha_draw,nullptr));
 assert(!LLRenderPass::hasRiggedPalette(alpha_draw));alpha_draw.mAvatar=&avatar;assert(!LLRenderPass::hasRiggedPalette(alpha_draw));SkinInfo skin_info;alpha_draw.mSkinInfo=&skin_info;assert(!LLRenderPass::hasRiggedPalette(alpha_draw));avatar.palette.mMatrixPalette.push_back(1);assert(LLRenderPass::hasRiggedPalette(alpha_draw));
 LLFace a,c;LLFacePool pool;pool.mDrawFace={&a,&c};pool.saveDrawOrder();pool.mDrawFace={&a};pool.removeFace(&c);pool.restoreDrawOrder();assert(pool.mDrawFace==std::vector<LLFace*>{&a}&&pool.mSavedDrawFace.empty());
 LLFacePool created;created.mDrawFace={&c};created.restoreDrawOrder();assert(created.mDrawFace.empty());
 gSavedSettings.values={{"RenderVolumeFogLightCount",8},{"RenderLocalLightCount",256},{"RenderVolumeFogLightStrength",.1f}};
 LLPipeline p;LLDrawable lights[7];for(int i=0;i<7;++i){lights[i].object.id=i;lights[i].volume.spot=i<6;p.mNearbyLights.push_back({&lights[i]});}
 std::vector<LLVolumeFog::Volume> volumes={{{},{ {1,1,1} },{1,0,0,0}}};
 auto admitted=p.collectVolumeFogLights(volumes);assert(admitted.size()==5&&admitted[4].p==&lights[6]);
 std::reverse(p.mNearbyLights.begin(),p.mNearbyLights.end());admitted=p.collectVolumeFogLights(volumes);assert(admitted.size()==5&&admitted[0].p==&lights[0]);
 lights[0].volume.range=0;admitted=p.collectVolumeFogLights(volumes);assert(admitted.size()==5&&admitted[0].p==&lights[1]);
 gSavedSettings.values["RenderLocalLightCount"]=0;assert(p.collectVolumeFogLights(volumes).empty());
 gSavedSettings.values["RenderLocalLightCount"]=1;lights[6].dead=true;assert(p.collectVolumeFogLights(volumes).empty());
 lights[6].dead=false;lights[6].volume.color.value=std::numeric_limits<float>::quiet_NaN();assert(p.collectVolumeFogLights(volumes).empty());
 lights[6].volume.color.value=1;lights[6].position={{100,0,0}};assert(p.collectVolumeFogLights(volumes).empty());
 p.ground=true;gSavedSettings.values["RenderGroundFogDensity"]=1;gSavedSettings.values["RenderGroundFogHeight"]=1;assert(p.collectVolumeFogLights({}).size()==1);
 gSavedSettings.values["RenderVolumeFogLightStrength"]=0;assert(p.collectVolumeFogLights(volumes).empty());
}
'''
    compiler=os.environ.get('CXX') or shutil.which('g++') or shutil.which('clang++')
    if not compiler: raise RuntimeError('C++17 compiler required')
    with tempfile.TemporaryDirectory(prefix='receiver-admission-') as tmp:
        src=Path(tmp)/'test.cpp';exe=Path(tmp)/('test.exe' if os.name=='nt' else 'test')
        src.write_text(code,encoding='utf-8')
        subprocess.run([compiler,'-std=c++17','-I'+str(ROOT/'indra/newview'),'-I'+str(ROOT/'build-vc170-64/packages/include'),str(src),'-o',str(exe)],check=True)
        subprocess.run([str(exe)],check=True)
    print('PASS: shared alpha/glTF bounds and invalid fallback, skin validation/roundoff, all eight lit glTF traversal variants and availability exclusions, fog cap/cookie/filter/UUID/ground admission, pool face removal/new-pool restoration and frame ordering')

if __name__=='__main__':main()
