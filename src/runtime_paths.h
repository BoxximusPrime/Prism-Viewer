#pragma once
#include <filesystem>

namespace prism {
// Where the viewer's own files are found and its logs go. A packaged viewer has a shaders folder beside prism.exe
// (stage.bat, CMake's install rules): its shaders, UI and data are found beside it and nowhere else, and its logs,
// session evidence and performance captures go under %LOCALAPPDATA%\Prism. A viewer run from the build tree has
// none, and uses the paths the build gave it: the build's shaders, the source tree's ui and data, and build/.
bool packaged();
std::filesystem::path executable_directory();
// A file the build named by its place in the build or source tree, where this run finds it. The text lives as long
// as the process, so it can be handed on as a const char*.
const char* runtime_path(const char* build_path);
std::filesystem::path log_directory();          // fatal-errors.log, disconnects.log
std::filesystem::path session_evidence_path();  // session-evidence.jsonl
std::filesystem::path performance_directory();  // F4 captures
std::filesystem::path licenses_directory();     // the licenses shipped with the viewer (Help > Licenses)
}
// The build's path macros (CMakeLists.txt) expand to this.
#define PRISM_RUNTIME_PATH(build_path) (::prism::runtime_path(build_path))
