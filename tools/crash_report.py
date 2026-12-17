"""Names the stack in a crash report the viewer wrote (src/crash_report.cpp).

    python tools/crash_report.py <crash-....txt>

A crash writes crash-<UTC time>.txt and .dmp to %LOCALAPPDATA%\\Prism\\logs\\crashes (a packaged viewer) or
build\\crashes (one run from the build). The .txt gives prism.exe frames as offsets; this names them from the
prism.map of the build that crashed: build\\symbols\\<version>-<commit>, which stage.bat keeps for every staged
build, or else the current build's, if its version and commit are the report's. The .dmp opens in Visual Studio
with that folder's prism.exe and prism.pdb beside it, for the whole state of every thread.
"""
import bisect, os, re, sys
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from sample_threads import map_symbols, undecorate

root = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))

def build_folder(version, commit):
    kept = os.path.join(root, "build", "symbols", "%s-%s" % (version, commit))
    if os.path.exists(os.path.join(kept, "prism.exe")): return kept, None
    current = os.path.join(root, "build", "release", "Release")
    header = os.path.join(root, "build", "release", "generated", "prism_version.h")
    if os.path.exists(header):
        text = open(header).read()
        v = re.search(r'PRISM_VERSION_TEXT "(.*?)"', text); c = re.search(r'PRISM_COMMIT "(.*?)"', text)
        if v and c and v.group(1) == version and c.group(1) == commit:
            return current, "no %s; using the current build, which has the same version and commit" % kept
    return None, "no symbols for %s-%s: stage.bat keeps them in build\\symbols for each staged build" % (version, commit)

def main():
    if len(sys.argv) != 2: raise SystemExit(__doc__)
    lines = open(sys.argv[1], errors="replace").read().splitlines()
    head = re.match(r"Prism (\S+) \((\S+), built", lines[0]) if lines else None
    if not head: raise SystemExit("%s is not a Prism crash report" % sys.argv[1])
    folder, note = build_folder(head.group(1), head.group(2))
    if note: print("note:", note)
    symbols = None
    if folder:
        symbols, problem = map_symbols(os.path.join(folder, "prism.exe"))
        if problem: print("note:", problem)
    frames = []
    for line in lines:
        m = re.match(r"\s*#(\d+) (\S+)\+0x([0-9a-f]+)", line)
        if not m: print(line); continue
        index, module, offset = m.group(1), m.group(2), int(m.group(3), 16)
        name = None
        if symbols and module.lower() == "prism.exe":
            i = bisect.bisect_right(symbols[0], offset) - 1
            if i >= 0: name = symbols[1][i]; offset -= symbols[0][i]
        frames.append((index, module, name, offset))
    nice = undecorate(n for _, _, n, _ in frames if n)
    for index, module, name, offset in frames:
        if name:
            text = nice.get(name, name)
            for a, b in (("prism::", ""), ("std::", ""), ("`anonymous namespace'::", ""), ("class ", ""), ("struct ", ""), (" __ptr64", "")): text = text.replace(a, b)
            print("  #%s %s +0x%x" % (index, text if len(text) <= 150 else text[:147] + "...", offset))
        else: print("  #%s %s+0x%x" % (index, module, offset))
    if folder: print("\nTo open the minidump: Visual Studio, File > Open the .dmp, then Debug with Native Only; symbols from %s" % folder)

if __name__ == "__main__": main()
