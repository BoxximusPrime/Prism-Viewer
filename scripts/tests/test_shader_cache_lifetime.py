"""Exercise production program unload with shared cache ownership and handle reuse."""
from pathlib import Path
import subprocess
import tempfile
from test_camera_smoothing import function

PREFIX = r"""
#include <algorithm>
#include <cassert>
#include <map>
#include <set>
#include <string>
#include <vector>
using GLuint=unsigned;using GLsizei=int;
void stop_glerror(){}
struct LLShaderMgr {
 std::map<std::string,GLuint> mVertexShaderObjects,mFragmentShaderObjects;
 static LLShaderMgr* instance(){static LLShaderMgr mgr;return &mgr;}
};
std::set<GLuint> live{1,2,3};std::vector<GLuint> attached{1,2,3},deleted;
void glGetAttachedShaders(GLuint,GLsizei,GLsizei* n,GLuint* out){*n=attached.size();std::copy(attached.begin(),attached.end(),out);}
void glDetachShader(GLuint,GLuint){}
bool glIsShader(GLuint x){return live.count(x);}
void glDeleteShader(GLuint x){assert(live.erase(x));deleted.push_back(x);}
void glDeleteProgram(GLuint){}
void glDeleteQueries(GLsizei,const GLuint*){}
struct LLGLSLShader {
 static inline std::set<LLGLSLShader*> sInstances;
 std::vector<int> mAttribute,mTexture,mUniform;
 GLuint mProgramObject=10,mTimerQuery=0,mSamplesQuery=0;
 void unbindSamplers(){}
 void unloadInternal();
};
"""
SUFFIX = r"""
int main(){
 auto* manager=LLShaderMgr::instance();
 manager->mVertexShaderObjects["shared vertex"]=1;
 manager->mFragmentShaderObjects["shared fragment"]=2;
 LLGLSLShader program;program.unloadInternal();
 assert(program.mProgramObject==0);
 assert(live==std::set<GLuint>({1,2}));assert(deleted==std::vector<GLuint>({3}));
 // The next program/fallback can attach both cached handles. An uncached ID
 // reused by GL must not get mistaken for a stale cached fragment.
 live.insert(3);attached={1,2,3};program.mProgramObject=11;
 program.unloadInternal();assert(live==std::set<GLuint>({1,2}));
 // Displaced cache entries are no longer owned by the cache during unload.
 manager->mFragmentShaderObjects["shared fragment"]=4;live.insert(4);
 attached={1,2};program.mProgramObject=12;program.unloadInternal();
 assert(live==std::set<GLuint>({1,4}));
}
"""
def main():
    code=PREFIX+function("indra/llrender/llglslshader.cpp","void LLGLSLShader::unloadInternal()")+SUFFIX
    with tempfile.TemporaryDirectory() as temp:
        root=Path(temp);(root/"test.cpp").write_text(code)
        subprocess.run(["g++","-std=c++17","-Wall","-Wextra","-Werror",str(root/"test.cpp"),"-o",str(root/"test.exe")],check=True)
        subprocess.run([str(root/"test.exe")],check=True)
    print("PASS: production unload retains cached shader handles across retries and releases uncached/displaced handles")
if __name__=="__main__":main()
