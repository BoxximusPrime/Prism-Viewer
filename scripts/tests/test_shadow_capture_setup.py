"""Exercise production capture uniform setters across inactive/active transitions."""
from pathlib import Path
import subprocess, tempfile
from test_camera_smoothing import function
ROOT = Path(__file__).resolve().parents[2]
PREFIX = r'''
#include <cassert>
#include <map>
#include <string>
using S32=int; using LLStaticHashedString=std::string;
struct LLGLSLShader {
 std::map<std::string,float> values; int calls=0,projections=0;
 void uniform1i(const std::string& n,int v){values[n]=float(v);++calls;}
 void uniform1f(const std::string& n,float v){values[n]=v;++calls;}
 void uniform4fv(const std::string&,int,const float*){++projections;}
 int enableTexture(int){return 0;}
};
struct LLViewerObject{float id=7;};
struct LLViewerFetchedTexture{static constexpr int sBlackImagep=0;};
struct LLShaderMgr{enum{HAIR_BOUNDS};};
struct Unit {int binds=0; bool actual=false;
 void bind(int){++binds;actual=false;} void bind(int*){++binds;actual=true;}
};
struct {Unit unit;Unit* getTexUnit(int){return &unit;}}gGL;
namespace glm{const float* value_ptr(const float& f){return &f;}}
struct LLPipeline {
 int mHairDepthPass=0,mSSSDepthPass=0,mHairDepthSlot=0,mHairBounds=1,idQueries=0;
 bool mSSSDepthOpaque=true;float mHairDepthProjection[3]{};
 float getSSSDepthID(const LLViewerObject* object){++idQueries;return object&&mSSSDepthOpaque?object->id:0;}
 void setSSSDepthUniforms(LLGLSLShader&,const LLViewerObject*);
 void setHairDepthUniforms(LLGLSLShader&,bool);
};
'''
MAIN = r'''
int main(){LLPipeline p;LLGLSLShader shader;LLViewerObject object;
 p.mSSSDepthPass=2;p.mHairDepthPass=3;
 p.setSSSDepthUniforms(shader,&object);p.setHairDepthUniforms(shader,true);
 assert(shader.values["sss_depth_pass"]==2&&shader.values["sss_depth_id"]==7);
 assert(shader.values["hair_depth_pass"]==3&&shader.values["hair_depth_object"]==1&&gGL.unit.actual);
 shader.values["sss_depth_batch_count"]=5;
 p.mSSSDepthPass=p.mHairDepthPass=0;int calls=shader.calls,ids=p.idQueries,binds=gGL.unit.binds,projections=shader.projections;
 for(int i=0;i<100;++i){p.setSSSDepthUniforms(shader,&object);p.setHairDepthUniforms(shader,false);}
 assert(shader.calls-calls==200&&p.idQueries==ids&&gGL.unit.binds==binds&&shader.projections==projections);
 assert(shader.values["sss_depth_pass"]==0&&shader.values["hair_depth_pass"]==0);
 // Stale object values are harmless while disabled; re-entry must initialize everything.
 p.mSSSDepthPass=1;p.mHairDepthPass=2;p.mSSSDepthOpaque=false;
 p.setSSSDepthUniforms(shader,&object);p.setHairDepthUniforms(shader,false);
 assert(shader.values["sss_depth_id"]==0&&shader.values["sss_depth_batch_count"]==0);
 assert(shader.values["hair_depth_object"]==0&&shader.values["hair_depth_blend"]==1&&!gGL.unit.actual);
 p.mSSSDepthOpaque=true;object.id=9;p.mHairDepthPass=1;
 p.setSSSDepthUniforms(shader,&object);p.setHairDepthUniforms(shader,true);
 assert(shader.values["sss_depth_id"]==9&&shader.values["hair_depth_object"]==1&&shader.values["hair_depth_blend"]==0);
}
'''
def main():
 source=PREFIX+function('indra/newview/pipeline.cpp','void LLPipeline::setHairDepthUniforms(')+function('indra/newview/pipeline.cpp','void LLPipeline::setSSSDepthUniforms(')+MAIN
 with tempfile.TemporaryDirectory() as tmp:
  p=Path(tmp);(p/'test.cpp').write_text(source)
  subprocess.run(['g++','-std=c++17','-Wall','-Wextra','-Werror',str(p/'test.cpp'),'-o',str(p/'test.exe')],check=True)
  subprocess.run([str(p/'test.exe')],check=True)
 print('PASS: inactive pass reset, two calls per ordinary draw, no inactive ID/binding work, complete active re-entry')
if __name__=='__main__':main()
