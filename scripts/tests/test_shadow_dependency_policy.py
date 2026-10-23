"""Native checks for production conditional-sampler policy and membership gates."""
from pathlib import Path
import subprocess,tempfile
from test_camera_smoothing import function
ROOT=Path(__file__).resolve().parents[2]
PREFIX=r"""
#include "llprojectorshadowdiagnostics.h"
#include <cassert>
#include <map>
#include <limits>
using U32=unsigned;using GLint=int;using LLStaticHashedString=std::string;
constexpr int GL_FRAGMENT_SHADER=1, GL_VERTEX_SHADER=2;
struct LLShaderMgr {enum {HAIR_GUIDES,HAIR_BOUNDS,DIFFUSE_MAP};};
struct Vec {float mV[4];};
struct LLGLSLShader {
 std::map<std::string,int> locations;
 std::map<int,Vec> mValue;
 std::vector<std::pair<std::string,int>> mShaderFiles;
 int getUniformLocation(const std::string& s){auto it=locations.find(s);return it==locations.end()?-1:it->second;}
 bool isSamplerInactiveForShadow(U32);
};
"""
SUFFIX=r"""
int main(){
 using Membership=LLShadowCasterMembership;
 Membership::Bounds near{{0,0,0},{1,1,1},true}, far{{2,2,2},{3,3,3},true};
 auto cursor=Membership::cursor();Membership::changed(Membership::REMOVE,far);
 assert(Membership::changes(cursor,near)==Membership::Stamp{});
 Membership::changed(Membership::MOVE,near);assert(Membership::changes(cursor,near)[Membership::MOVE]);
 cursor=Membership::cursor();Membership::changed(Membership::REBUILD);assert(Membership::changes(cursor,far)[Membership::REBUILD]);
 cursor=Membership::cursor();for(unsigned i=0;i<=Membership::CAPACITY;++i)Membership::changed(Membership::REMOVE,far);
 assert(Membership::changes(cursor,near)[Membership::REMOVE]);
 cursor=Membership::cursor();Membership::changed(Membership::SHIFT,far);assert(Membership::changes(cursor,near)[Membership::SHIFT]);
 Membership::Bounds edge{{1,0,0},{2,1,1},true};assert(near.overlaps(edge));
 edge.min[0]=std::numeric_limits<double>::quiet_NaN();assert(edge.overlaps(far));
 {
  Membership::Movement moving;moving.publish(far);
  cursor=Membership::cursor();moving.begin();moving.begin();assert(Membership::pendingMoves()==1);
  assert(Membership::changes(Membership::cursor(),near)[Membership::MOVE]);
  moving.publish(near);assert(Membership::pendingMoves()==0);
  assert(Membership::changes(cursor,near)[Membership::MOVE]);assert(Membership::changes(cursor,far)[Membership::MOVE]);
  cursor=Membership::cursor();moving.begin();moving.publish(near);
  assert(!Membership::changes(cursor,far)[Membership::MOVE]);
  moving.begin();Membership::changed(Membership::SHIFT);moving.publish(far);
  assert(Membership::changes(cursor,near)[Membership::MOVE]);
  moving.begin();for(unsigned i=0;i<=Membership::CAPACITY;++i)Membership::changed(Membership::REMOVE,far);
  moving.publish(near);assert(Membership::pendingMoves()==0);
  moving.begin();
 }
 assert(Membership::pendingMoves()==0);
 cursor=Membership::cursor();
 { Membership::Movement removed;removed.publish(far);removed.begin();cursor=Membership::cursor(); }
 assert(Membership::changes(cursor,near)[Membership::REMOVE]);
 LLUniformSnapshot arrays;float matrix[16]={};arrays.upload(1,1161,false,16,matrix,true);
 auto saved=arrays.values;arrays.upload(1,1161,false,16,matrix,true);assert(arrays.values[1]==saved[1]);
 matrix[0]=2;arrays.upload(1,1161,false,16,matrix,true);assert(!LLUniformSnapshot::equal(saved,arrays.values));
 arrays.upload(1,1161,false,16,matrix,false);assert(arrays.values.empty());
 float invalid=std::numeric_limits<float>::quiet_NaN();arrays.upload(2,11,false,1,&invalid,true);
 LLProjectorShadowDiagnostics::Submitted invalidManifest;LLProjectorShadowDiagnostics::SubmittedDraw invalidDraw;
 invalidDraw.arrayUniforms=arrays.values;invalidManifest.add(invalidDraw);assert(!invalidManifest.finite);
 LLRenderContentRevision deformation;LLProjectorShadowDiagnostics::Submitted deformationManifest;
 LLProjectorShadowDiagnostics::SubmittedDraw deformDraw;deformDraw.geometry=deformation.watch();
 deformDraw.deformationBuffers.push_back(deformation.watch());deformationManifest.add(deformDraw);
 deformation.changed();assert(deformationManifest.changedDependencies()[0]==2);
 LLGLSLShader shader;shader.mShaderFiles.push_back({"deferred/shadowF.glsl",GL_FRAGMENT_SHADER});
 assert(!shader.isSamplerInactiveForShadow(LLShaderMgr::HAIR_GUIDES));
 shader.locations["hair_guide_active"]=0;shader.locations["hair_depth_pass"]=1;
 assert(!shader.isSamplerInactiveForShadow(LLShaderMgr::HAIR_GUIDES));
 shader.mValue[0]={{0,0,0,0}};shader.mValue[1]={{0,0,0,0}};
 assert(shader.isSamplerInactiveForShadow(LLShaderMgr::HAIR_GUIDES));
 assert(shader.isSamplerInactiveForShadow(LLShaderMgr::HAIR_BOUNDS));
 assert(!shader.isSamplerInactiveForShadow(LLShaderMgr::DIFFUSE_MAP));
 shader.mValue[0].mV[0]=1;assert(!shader.isSamplerInactiveForShadow(LLShaderMgr::HAIR_GUIDES));
 shader.mValue[0].mV[0]=std::numeric_limits<float>::quiet_NaN();assert(!shader.isSamplerInactiveForShadow(LLShaderMgr::HAIR_GUIDES));
 shader.locations["hair_root_radius"]=2;shader.mValue[2]={{0,0,0,0}};
 assert(shader.isSamplerInactiveForShadow(LLShaderMgr::HAIR_GUIDES));
 shader.mValue[2].mV[0]=.15f;assert(!shader.isSamplerInactiveForShadow(LLShaderMgr::HAIR_GUIDES));
 shader.mValue[1].mV[0]=3;assert(!shader.isSamplerInactiveForShadow(LLShaderMgr::HAIR_BOUNDS));
 shader.mValue[1].mV[0]=0;shader.mShaderFiles[0].first="deferred/softenLightF.glsl";
 assert(!shader.isSamplerInactiveForShadow(LLShaderMgr::HAIR_BOUNDS));
 using namespace LLProjectorShadowDiagnostics;
 Record record;Snapshot first;record.prepare(first,1);record.commit(1);
 record.prepare(first,2);record.commit(2);assert(record.submittedUnchanged);
 for(unsigned reason=0;reason<LLShadowCasterMembership::COUNT;++reason){
  Snapshot capture;record.prepare(capture,3+reason);
  LLShadowCasterMembership::changed(static_cast<LLShadowCasterMembership::Reason>(reason));
  record.commit(3+reason);assert(record.membershipChangedDuringCapture && !record.submittedUnchanged);
 }
 Snapshot next;record.prepare(next,9);record.commit(9);assert(record.membershipChanged);
 record.prepare(next,10);record.commit(10);assert(record.submittedUnchanged);
 LLRenderContentRevision buffer;SubmittedDraw draw;draw.geometry=buffer.watch();draw.unknownDeformation=true;
 record.prepare(next,11);record.pendingSubmitted.add(draw);record.commit(11);
 record.prepare(next,12);record.pendingSubmitted.add(draw);record.commit(12);assert(!record.submittedUnchanged);
 draw.unknownDeformation=false;draw.uniforms.push_back({1,{1,0,0,0}});
 record.prepare(next,13);record.pendingSubmitted.add(draw);record.commit(13);
 record.prepare(next,14);record.pendingSubmitted.add(draw);record.commit(14);assert(record.submittedUnchanged);
 draw.uniforms[0].second[0]=2;record.prepare(next,15);record.pendingSubmitted.add(draw);record.commit(15);assert(!record.submittedUnchanged);
}
"""
def main():
 code=PREFIX+function('indra/llrender/llglslshader.cpp','bool LLGLSLShader::isSamplerInactiveForShadow(')+SUFFIX
 with tempfile.TemporaryDirectory() as tmp:
  p=Path(tmp);(p/'test.cpp').write_text(code)
  subprocess.run(['g++','-std=c++17','-Wall','-Wextra','-Werror','-I',str(ROOT/'indra/newview'),'-I',str(ROOT/'indra/llrender'),str(p/'test.cpp'),'-o',str(p/'test.exe')],check=True)
  subprocess.run([str(p/'test.exe')],check=True)
 for sig in ['bool LLSpatialGroup::addObject(','bool LLSpatialGroup::removeObject(','void LLSpatialGroup::handleDestruction(','void LLSpatialPartition::move(','void LLSpatialPartition::shift(']:
  assert any(x in function('indra/newview/llspatialpartition.cpp',sig) for x in ['LLShadowCasterMembership::changed','mShadowMovement.begin'])
 for sig in ['void LLPipeline::markMoved(','void LLPipeline::unlinkDrawable(','void LLPipeline::markRebuild(LLSpatialGroup*','void LLPipeline::markRebuild(LLDrawable *']:
  assert any(x in function('indra/newview/pipeline.cpp',sig) for x in ['LLShadowCasterMembership::changed','mShadowMovement.begin'])
 assert 'if (hair_depth_pass == 0) return false;' in (ROOT/'indra/newview/app_settings/shaders/class1/deferred/hairDepthUtil.glsl').read_text()
 assert 'hair_guide_active!=0 ?' in (ROOT/'indra/newview/app_settings/shaders/class1/deferred/hairDeformV.glsl').read_text()
 assert 'hair_guide_active!=0 &&' in (ROOT/'indra/newview/app_settings/shaders/class1/avatar/objectSkinV.glsl').read_text()
 print('PASS: production inactive/active/missing shader guards; all membership reasons, late invalidation, deformation and uniform changes')
if __name__=='__main__':main()
