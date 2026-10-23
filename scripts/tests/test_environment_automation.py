"""Compile production MCP environment lifecycle against a controlled asynchronous loader."""
import os, shutil, subprocess, tempfile
from pathlib import Path
from test_no_shadow import function
ROOT=Path(__file__).resolve().parents[2]
def main():
    source=(ROOT/'indra/newview/llviewerautomation.cpp').read_text(encoding='utf-8')
    handle=function(source,'    void handle(')
    assert handle.index('if (active())') < handle.index('if (op == "environment_set")') < handle.index('if (op == "profile_start")')
    assert handle.index('if (environment_pending)') < handle.index('if (op == "profile_start")')
    assert 'restoreEnvironment();' in function(source,'void restoreSettings()')
    assert 'restoreEnvironment();' in function(source,'void LLViewerAutomation::cleanup()')
    code=r"""
#include <cassert>
#include <memory>
#include <string>
#include <vector>
#include <functional>
using U32=unsigned; using S32=int; using LLUUID=std::string; using LLExtStat=int;
struct LLSettingsBase { using ptr_t=std::shared_ptr<LLSettingsBase>; std::string type="sky"; std::string getSettingsType(){return type;} };
struct LLEnvironment {
 struct DayInstance { using ptr_t=std::shared_ptr<DayInstance>; int flags=0; };
 enum EnvSelection_t {ENV_EDIT,ENV_LOCAL,ENV_PARCEL};
 static constexpr int TRANSITION_INSTANT=0;
 inline static const LLUUID KNOWN_SKY_MIDDAY="midday",KNOWN_SKY_SUNRISE="sunrise",KNOWN_SKY_SUNSET="sunset",KNOWN_SKY_MIDNIGHT="midnight";
 DayInstance::ptr_t local; EnvSelection_t selected=ENV_LOCAL; int applied=0;
 static LLEnvironment& instance(){static LLEnvironment e;return e;}
 EnvSelection_t getSelectedEnvironment(){return selected;}
 DayInstance::ptr_t getLocalEnvironment(){return local;}
 void restoreLocalEnvironment(const DayInstance::ptr_t& e){local=e;}
 void clearEnvironment(EnvSelection_t){local.reset();}
 void setSelectedEnvironment(EnvSelection_t e,int,bool){selected=e;}
 void setEnvironment(EnvSelection_t,LLSettingsBase::ptr_t){assert(!local);local=std::make_shared<DayInstance>();++applied;}
};
struct LLSettingsVOBase {
 using Callback=std::function<void(LLUUID,LLSettingsBase::ptr_t,S32,LLExtStat)>;
 inline static std::vector<Callback> callbacks;
 static void getSettingsAsset(LLUUID,Callback cb){callbacks.push_back(cb);}
};
struct LLApp {static bool isQuitting(){return false;}};
struct Pipeline {struct Reflection {void reset(){}} mReflectionMapManager;} gPipeline;
"""
    code+=source[source.index('bool environment_saved'):source.index('LLSD environmentState()')]
    code+=function(source,'void restoreEnvironment()')+function(source,'bool setEnvironmentPreset(')
    code+=r"""
int main(){
 auto& env=LLEnvironment::instance();auto original=std::make_shared<LLEnvironment::DayInstance>();original->flags=17;env.local=original;
 assert(!setEnvironmentPreset("invalid") && !environment_saved);
 env.selected=LLEnvironment::ENV_EDIT;assert(!setEnvironmentPreset("midday"));env.selected=LLEnvironment::ENV_LOCAL;
 assert(setEnvironmentPreset("midday") && environment_pending && env.local==original);
 auto sky=std::make_shared<LLSettingsBase>();
 assert(setEnvironmentPreset("sunset"));
 LLSettingsVOBase::callbacks[0]("",sky,0,0);assert(environment_pending && env.local==original && env.applied==0);
 LLSettingsVOBase::callbacks[1]("",sky,0,0);assert(!environment_pending && env.local!=original && env.applied==1);
 assert(setEnvironmentPreset("shared") && !env.local);
 assert(setEnvironmentPreset("restore") && env.local==original && original->flags==17 && !environment_saved);
 assert(setEnvironmentPreset("midnight"));restoreEnvironment();LLSettingsVOBase::callbacks.back()("",sky,0,0);assert(env.local==original && env.applied==1);
 assert(setEnvironmentPreset("sunrise"));LLSettingsVOBase::callbacks.back()("",nullptr,1,0);assert(!environment_pending && !environment_error.empty() && env.local==original);restoreEnvironment();
 assert(setEnvironmentPreset("midday"));sky->type="water";LLSettingsVOBase::callbacks.back()("",sky,0,0);assert(!environment_error.empty() && env.local==original);restoreEnvironment();
 env.local.reset();env.selected=LLEnvironment::ENV_PARCEL;
 assert(setEnvironmentPreset("shared"));restoreEnvironment();assert(!env.local && env.selected==LLEnvironment::ENV_PARCEL);
 restoreEnvironment();assert(!environment_saved);
}
"""
    compiler=os.environ.get('CXX') or shutil.which('g++') or shutil.which('clang++')
    with tempfile.TemporaryDirectory() as tmp:
        src=Path(tmp)/'test.cpp';exe=Path(tmp)/'test.exe';src.write_text(code,encoding='utf-8')
        subprocess.run([compiler,'-std=c++17',str(src),'-o',str(exe)],check=True);subprocess.run([str(exe)],check=True)
    print('PASS: production environment preset validation, preview exclusion, delayed load, supersession, restore cancellation, load/type failure, original instance/selection preservation and capture guards')
if __name__=='__main__':main()
