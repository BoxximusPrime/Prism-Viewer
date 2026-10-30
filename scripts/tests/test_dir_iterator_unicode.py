"""Exercise the built Release directory iterator with Unicode paths and transcripts.

Requires the configured Windows Release build; uses only temporary test files.
"""
import os
from pathlib import Path
import re
import subprocess
import tempfile
import xml.etree.ElementTree as ET

ROOT = Path(__file__).resolve().parents[2]
BUILD = ROOT / "build-vc170-64"
NS = {"m": "http://schemas.microsoft.com/developer/msbuild/2003"}


def release_settings(project):
    root = ET.parse(project).getroot()
    return next(e for e in root.findall("m:ItemDefinitionGroup", NS)
                if "Release|x64" in e.get("Condition", ""))


def entries(group, tag):
    return [v for v in group.find(f".//m:{tag}", NS).text.split(";") if not v.startswith("%")]


program = r'''
#include "linden_common.h"
#include "llcommon.h"
#include "llerrorcontrol.h"
#include "lldiriterator.h"
#include "fsyspath.h"
#include <filesystem>
#include <fstream>
#include <iostream>
#include <set>
#include <stdexcept>

void check(bool condition) {
    if (!condition) throw std::runtime_error("directory iterator regression");
}
std::set<std::string> scan(const std::string& directory, const std::string& mask) {
    std::set<std::string> names;
    LLDirIterator iterator(directory, mask);
    std::string name;
    while (iterator.next(name)) check(names.insert(name).second);
    check(name.empty());
    return names;
}
int main() try {
    LLCommon::initClass();
    LLError::initForApplication(".", ".", true);
    const fsyspath directory("history-\xe9\xaa\xa8");
    std::filesystem::create_directory(directory);
    const std::string unicode = "\xca\x99\xe1\xb4\x8f\xe1\xb4\x8f \xe9\xaa\xa8\xf0\x9f\x98\x80";
    const std::set<std::string> files = {"friend-2026-10.txt", unicode + "-2026-10.txt", "unrelated.xml"};
    for (const auto& name : files) {
        std::ofstream file(directory / fsyspath(name));
        check(file.good());
    }
    check(scan(directory.string(), "*") == files);
    check(scan(directory.string(), "friend-????-??.txt") == std::set<std::string>{"friend-2026-10.txt"});
    check(scan(directory.string(), unicode + "-????-??.txt") == std::set<std::string>{unicode + "-2026-10.txt"});
    check(scan(directory.string(), "missing-*.txt").empty());
    // Logging an invalid Unicode path must not attempt a local-code-page conversion either.
    check(scan(fsyspath(directory / fsyspath("missing-" + unicode)).string(), "*").empty());
    std::cout << "PASS: UTF-8 names and paths, Unicode/ASCII masks, unrelated entries, exhausted and missing directories\n";
} catch (const std::exception& error) {
    std::cerr << "EXCEPTION: " << error.what() << "\n";
    return 2;
}
'''

cache = (BUILD / "CMakeCache.txt").read_text(encoding="utf-8")
vs = Path(re.search(r"^CMAKE_GENERATOR_INSTANCE:[^=]+=(.+)$", cache, re.M)[1].strip())
setup = subprocess.run(f'"{vs / "VC/Auxiliary/Build/vcvars64.bat"}" >nul && set',
                       shell=True, capture_output=True, text=True, check=True)
env = dict(os.environ)
for line in setup.stdout.splitlines():
    if "=" in line:
        key, value = line.split("=", 1)
        env[key] = value
common = release_settings(BUILD / "llcommon/llcommon.vcxproj")
viewer = release_settings(BUILD / "newview/secondlife-bin.vcxproj")
includes = ["/I" + v for e in common.findall(".//m:AdditionalIncludeDirectories", NS)
            for v in e.text.split(";") if not v.startswith("%")]
defines = ["/D" + v for v in entries(common, "PreprocessorDefinitions")
           if v != "NDEBUG" and not v.startswith("CMAKE_INTDIR")]
libraries = [str((BUILD / "newview" / v).resolve()) if "\\" in v else v
             for v in entries(viewer, "AdditionalDependencies")]
with tempfile.TemporaryDirectory(prefix="prism-dir-iterator-") as directory:
    folder = Path(directory)
    # The Release library includes Tracy. Supply a test-only copy whose listen
    # operation fails before opening a socket, avoiding firewall prompts.
    tracy = BUILD / "packages/include/tracy"
    sockets = (tracy / "common/TracySocket.cpp").read_text(encoding="utf-8")
    start = sockets.index("bool ListenSocket::Listen(")
    end = sockets.index("\n}", start) + 2
    sockets = sockets[:start] + "bool ListenSocket::Listen(uint16_t, int) { return false; }" + sockets[end:]
    (folder / "test_sockets.cpp").write_text(sockets, encoding="utf-8")
    profiler = (tracy / "TracyClient.cpp").read_text(encoding="utf-8").replace('"common/TracySocket.cpp"', '"test_sockets.cpp"')
    (folder / "test_profiler.cpp").write_text(profiler, encoding="utf-8")
    (folder / "files.cpp").write_text(program, encoding="utf-8")
    compiler = sorted((vs / "VC/Tools/MSVC").glob("*/bin/Hostx64/x64/cl.exe"))[-1]
    command = [str(compiler), "/nologo", "/std:c++20", "/EHsc", "/MD", "/O2", "/utf-8",
               *includes, "/I" + str(ROOT / "indra/llfilesystem"), "/I" + str(tracy / "common"), *defines,
               "files.cpp", "test_profiler.cpp", "/Fe:files.exe", "/link",
               "/LIBPATH:" + str(BUILD / "packages/lib/release"), *libraries]
    result = subprocess.run(command, cwd=folder, env=env, capture_output=True, text=True)
    if result.returncode:
        print(result.stdout, result.stderr)
        raise SystemExit(result.returncode)
    subprocess.run([str(folder / "files.exe")], cwd=folder, env=env, check=True)
