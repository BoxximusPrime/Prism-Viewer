"""Samples the call stacks of a running viewer's busiest threads and says where they spend their time.

    python tools/sample_threads.py <pid> [--seconds 20] [--threads 4] [--depth 4] [--save samples.json]

It needs nothing built in: no debugger, no PDB, no administrator rights. A sampled thread is suspended for
the length of one stack walk (well under a millisecond) and resumed; nothing in the viewer is changed.
Function names come from prism.map beside prism.exe, which the build writes (/MAP). System frames are named
by the nearest export, which is right for the entry points (RtlAllocateHeap, RtlFreeHeap,
RtlEnterCriticalSection, ZwWaitForAlertByThreadId) and only a hint for internal functions.

What to read: a frame thread that is short of time shows either its own functions (work to remove) or
operator new / free / a wait under them (the heap or a lock; see doc/performance, 2026-11-14).
The report also says which heap the process uses.
"""
import argparse, bisect, collections, ctypes, ctypes.wintypes as wt, glob, json, os, re, struct, subprocess, sys, time

k32 = ctypes.WinDLL("kernel32", use_last_error=True); dbg = ctypes.WinDLL("dbghelp", use_last_error=True)
psapi = ctypes.WinDLL("psapi", use_last_error=True); nt = ctypes.WinDLL("ntdll")
H = wt.HANDLE
k32.OpenProcess.restype = H; k32.OpenProcess.argtypes = [wt.DWORD, wt.BOOL, wt.DWORD]
k32.OpenThread.restype = H; k32.OpenThread.argtypes = [wt.DWORD, wt.BOOL, wt.DWORD]
k32.SuspendThread.argtypes = [H]; k32.SuspendThread.restype = wt.DWORD
k32.ResumeThread.argtypes = [H]; k32.ResumeThread.restype = wt.DWORD
k32.GetThreadContext.argtypes = [H, ctypes.c_void_p]; k32.GetThreadContext.restype = wt.BOOL
k32.CloseHandle.argtypes = [H]
k32.CreateToolhelp32Snapshot.restype = H; k32.CreateToolhelp32Snapshot.argtypes = [wt.DWORD, wt.DWORD]
k32.GetThreadTimes.argtypes = [H] + [ctypes.POINTER(ctypes.c_uint64)] * 4; k32.GetThreadTimes.restype = wt.BOOL
k32.ReadProcessMemory.argtypes = [H, ctypes.c_void_p, ctypes.c_void_p, ctypes.c_size_t, ctypes.POINTER(ctypes.c_size_t)]
k32.ReadProcessMemory.restype = wt.BOOL
dbg.SymInitializeW.argtypes = [H, wt.LPCWSTR, wt.BOOL]; dbg.SymInitializeW.restype = wt.BOOL
dbg.SymSetOptions.argtypes = [wt.DWORD]; dbg.SymCleanup.argtypes = [H]
dbg.StackWalk64.argtypes = [wt.DWORD, H, H] + [ctypes.c_void_p] * 6; dbg.StackWalk64.restype = wt.BOOL
psapi.EnumProcessModulesEx.argtypes = [H, ctypes.c_void_p, wt.DWORD, ctypes.POINTER(wt.DWORD), wt.DWORD]
psapi.GetModuleFileNameExW.argtypes = [H, H, wt.LPWSTR, wt.DWORD]

class MODULEINFO(ctypes.Structure):
    _fields_ = [("base", ctypes.c_void_p), ("size", wt.DWORD), ("entry", ctypes.c_void_p)]
psapi.GetModuleInformation.argtypes = [H, H, ctypes.POINTER(MODULEINFO), wt.DWORD]

class THREADENTRY32(ctypes.Structure):
    _fields_ = [("dwSize", wt.DWORD), ("cntUsage", wt.DWORD), ("th32ThreadID", wt.DWORD), ("th32OwnerProcessID", wt.DWORD),
                ("tpBasePri", wt.LONG), ("tpDeltaPri", wt.LONG), ("dwFlags", wt.DWORD)]
k32.Thread32First.argtypes = [H, ctypes.POINTER(THREADENTRY32)]; k32.Thread32Next.argtypes = [H, ctypes.POINTER(THREADENTRY32)]

class PBI(ctypes.Structure):
    _fields_ = [(n, ctypes.c_void_p) for n in ("exit", "peb", "affinity", "priority", "pid", "parent")]
nt.NtQueryInformationProcess.argtypes = [H, ctypes.c_int, ctypes.c_void_p, wt.ULONG, ctypes.POINTER(wt.ULONG)]

def fail(what): raise SystemExit("%s failed (%d)" % (what, ctypes.get_last_error()))

def thread_ids(pid):
    snap = k32.CreateToolhelp32Snapshot(4, 0); entry = THREADENTRY32(); entry.dwSize = ctypes.sizeof(entry); out = []
    more = k32.Thread32First(snap, ctypes.byref(entry))
    while more:
        if entry.th32OwnerProcessID == pid: out.append(entry.th32ThreadID)
        more = k32.Thread32Next(snap, ctypes.byref(entry))
    k32.CloseHandle(snap); return out

def cpu_seconds(handle):
    t = [ctypes.c_uint64() for _ in range(4)]
    return (t[2].value + t[3].value) / 1e7 if k32.GetThreadTimes(handle, *[ctypes.byref(x) for x in t]) else 0.0

def busiest(pid, count, window=2.0):
    handles = {t: k32.OpenThread(0x0800, False, t) for t in thread_ids(pid)}
    before = {t: cpu_seconds(h) for t, h in handles.items() if h}; time.sleep(window)
    use = sorted(((cpu_seconds(handles[t]) - b) / window, t) for t, b in before.items())[::-1]
    for h in handles.values():
        if h: k32.CloseHandle(h)
    return [(t, share) for share, t in use[:count] if share > 0.005]

def heap_kind(process):
    info = PBI(); got = wt.ULONG()
    if nt.NtQueryInformationProcess(process, 0, ctypes.byref(info), ctypes.sizeof(info), ctypes.byref(got)): return "unknown"
    def read(addr, n):
        buf = ctypes.create_string_buffer(n); done = ctypes.c_size_t()
        return buf.raw if k32.ReadProcessMemory(process, addr, buf, n, ctypes.byref(done)) else b"\0" * n
    heap = int.from_bytes(read(info.peb + 0x30, 8), "little")
    return {0xDDEEDDEE: "segment heap", 0xFFEEFFEE: "NT heap"}.get(int.from_bytes(read(heap + 0x10, 4), "little"), "unknown")

def sample(pid, tids, seconds):
    process = k32.OpenProcess(0x0400 | 0x0010, False, pid)
    if not process: fail("OpenProcess")
    dbg.SymSetOptions(0x4)
    if not dbg.SymInitializeW(process, None, True): fail("SymInitialize")
    mods = (H * 2048)(); needed = wt.DWORD(); modules = []
    psapi.EnumProcessModulesEx(process, mods, ctypes.sizeof(mods), ctypes.byref(needed), 3)
    for i in range(needed.value // ctypes.sizeof(H)):
        name = ctypes.create_unicode_buffer(520); info = MODULEINFO()
        psapi.GetModuleFileNameExW(process, mods[i], name, 520); psapi.GetModuleInformation(process, mods[i], ctypes.byref(info), ctypes.sizeof(info))
        modules.append((info.base or 0, info.size, name.value))
    kind = heap_kind(process)
    threads = {t: k32.OpenThread(0x0002 | 0x0008 | 0x0040, False, t) for t in tids}
    raw = ctypes.create_string_buffer(1232 + 16); ctx = (ctypes.addressof(raw) + 15) & ~15
    frame = ctypes.create_string_buffer(512); f = ctypes.addressof(frame)
    table = ctypes.cast(dbg.SymFunctionTableAccess64, ctypes.c_void_p); base_of = ctypes.cast(dbg.SymGetModuleBase64, ctypes.c_void_p)
    u64 = lambda a: ctypes.c_uint64.from_address(a); u32 = lambda a: ctypes.c_uint32.from_address(a)
    samples = {t: [] for t in tids}; end = time.perf_counter() + seconds
    while time.perf_counter() < end:
        for tid, h in threads.items():
            if not h: continue
            ctypes.memset(ctx, 0, 1232); u32(ctx + 0x30).value = 0x100003
            if k32.SuspendThread(h) == 0xFFFFFFFF: continue
            stack = []
            try:
                if k32.GetThreadContext(h, ctx):
                    ctypes.memset(frame, 0, 512)
                    u64(f).value = u64(ctx + 0xF8).value; u64(f + 32).value = u64(ctx + 0xA0).value; u64(f + 48).value = u64(ctx + 0x98).value
                    u32(f + 12).value = u32(f + 44).value = u32(f + 60).value = 3
                    for _ in range(48):
                        if not dbg.StackWalk64(0x8664, process, h, f, ctx, None, table, base_of, None) or not u64(f).value: break
                        stack.append(u64(f).value)
            finally:
                k32.ResumeThread(h)
            if stack: samples[tid].append(stack)
        time.sleep(0.002)
    dbg.SymCleanup(process)
    for h in threads.values():
        if h: k32.CloseHandle(h)
    k32.CloseHandle(process)
    return {"pid": pid, "heap": kind, "modules": modules, "samples": {str(t): s for t, s in samples.items()}}

def pe_sections(data):
    pe = struct.unpack_from("<I", data, 0x3c)[0]; count = struct.unpack_from("<H", data, pe + 6)[0]
    opt = pe + 24; size = struct.unpack_from("<H", data, pe + 20)[0]
    secs = [struct.unpack_from("<8sIIII", data, opt + size + i * 40) for i in range(count)]
    def raw(rva):
        for _, vsize, va, rawsize, at in secs:
            if va <= rva < va + max(vsize, rawsize): return at + rva - va
    return pe, opt, raw

def exports(path):
    try: data = open(path, "rb").read()
    except OSError: return [], []
    pe, opt, raw = pe_sections(data); rva = struct.unpack_from("<I", data, opt + 112)[0]
    if not rva: return [], []
    e = raw(rva); names, afun, aname, aord = struct.unpack_from("<IIII", data, e + 24); out = []
    for i in range(names):
        n = raw(struct.unpack_from("<I", data, raw(aname) + 4 * i)[0]); o = struct.unpack_from("<H", data, raw(aord) + 2 * i)[0]
        out.append((struct.unpack_from("<I", data, raw(afun) + 4 * o)[0], data[n:data.index(b"\0", n)].decode("latin-1")))
    out.sort(); return [a for a, _ in out], [n for _, n in out]

def map_symbols(exe):
    path = os.path.splitext(exe)[0] + ".map"
    if not os.path.exists(path): return None, "no %s: rebuild, the build writes it" % path
    data = open(exe, "rb").read(); pe = struct.unpack_from("<I", data, 0x3c)[0]
    stamp = struct.unpack_from("<I", data, pe + 8)[0]; base = struct.unpack_from("<Q", data, pe + 24 + 24)[0]
    syms = []; stamped = None
    for line in open(path, errors="replace"):
        if stamped is None:
            m = re.match(r"\s*Timestamp is ([0-9a-f]+)", line)
            if m: stamped = int(m.group(1), 16)
        m = re.match(r"\s*[0-9a-f]{4}:[0-9a-f]{8}\s+(\S+)\s+([0-9a-f]{16})\s", line)
        if m: syms.append((int(m.group(2), 16) - base, m.group(1)))
    if stamped != stamp: return None, "%s does not belong to this prism.exe (map %x, exe %x)" % (path, stamped or 0, stamp)
    syms.sort(); return ([a for a, _ in syms], [n for _, n in syms]), None

def undecorate(names):
    tools = glob.glob(r"C:\Program Files*\Microsoft Visual Studio\*\*\VC\Tools\MSVC\*\bin\Hostx64\x64\undname.exe")
    names = sorted(n for n in set(names) if n.startswith("?")); out = {}
    if not tools: return out
    for i in range(0, len(names), 40):
        try: text = subprocess.run([tools[-1], "0x1000"] + names[i:i + 40], capture_output=True, text=True).stdout
        except OSError: return out
        out.update(re.findall(r'Undecoration of :- "(.*?)"\nis :- "(.*?)"', text, re.S))
    return out

def report(data, depth, shares):
    modules = data["modules"]; base, size, exe = modules[0]
    symbols, problem = map_symbols(exe)
    if problem: print("names:", problem)
    tables = {}
    def where(pc):
        if base <= pc < base + size:
            if not symbols: return "prism+%x" % (pc - base)
            i = bisect.bisect_right(symbols[0], pc - base) - 1
            return symbols[1][i] if i >= 0 else "prism+%x" % (pc - base)
        for mb, ms, path in modules:
            if mb <= pc < mb + ms:
                if path not in tables: tables[path] = exports(path)
                a, n = tables[path]; i = bisect.bisect_right(a, pc - mb) - 1
                return "[%s!%s]" % (os.path.basename(path).rsplit(".", 1)[0], n[i] if i >= 0 else "?")
        return "[?]"
    stacks = {t: [[where(pc) for pc in s] for s in ss] for t, ss in data["samples"].items()}
    nice = undecorate(x for ss in stacks.values() for s in ss for x in s)
    def short(n):
        n = nice.get(n, n)
        for a, b in (("prism::", ""), ("std::", ""), ("`anonymous namespace'::", ""), ("class ", ""), ("struct ", ""), (" __ptr64", "")): n = n.replace(a, b)
        return n if len(n) <= 110 else n[:107] + "..."
    heap = lambda s: any(x.startswith(("[ntdll!RtlAllocateHeap", "[ntdll!RtlFreeHeap", "[ntdll!RtlReAllocateHeap", "[ucrtbase!_free_base", "[ucrtbase!_malloc_base",
                                       "[ucrtbase!malloc", "[ucrtbase!free", "[ucrtbase!_realloc_base")) or "operator new" in short(x)[:14] for x in s)
    waiting = lambda s: s[0].startswith(("[ntdll!ZwWait", "[ntdll!NtWait", "[ntdll!ZwDelay", "[win32u!NtUserMsgWait", "[ntdll!ZwRemoveIoCompletion", "[ntdll!ZwSignalAndWait"))
    print("default heap: %s" % data.get("heap", "unknown"))
    for tid, ss in stacks.items():
        n = len(ss)
        if not n: continue
        in_heap = [s for s in ss if heap(s)]
        print("\n=== thread %s: %d samples, %.0f%% of a core before sampling" % (tid, n, 100 * shares.get(int(tid), 0)))
        print("    waiting %.1f%%   in the heap %.1f%% (of which waiting for it %.1f%%)" % (
            100 * sum(waiting(s) and not heap(s) for s in ss) / n, 100 * len(in_heap) / n, 100 * sum(waiting(s) for s in in_heap) / n))
        inclusive = collections.Counter(x for s in ss for x in set(s) if not x.startswith("["))
        print("  -- functions on the stack")
        for name, c in inclusive.most_common(32): print("    %5.1f%%  %s" % (100 * c / n, short(name)))
        paths = collections.Counter()
        for s in ss:
            out = []
            for x in s:
                if out and x.startswith("[") and out[-1].startswith("["): continue
                out.append(short(x))
            paths[" < ".join(out[:depth])] += 1
        print("  -- where it is, innermost first")
        for path, c in paths.most_common(30): print("    %5.1f%%  %s" % (100 * c / n, path))

if __name__ == "__main__":
    ap = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    ap.add_argument("pid", nargs="?", type=int); ap.add_argument("--seconds", type=float, default=20); ap.add_argument("--threads", type=int, default=4)
    ap.add_argument("--depth", type=int, default=4); ap.add_argument("--save"); ap.add_argument("--load", help="report a saved sample instead of taking one")
    args = ap.parse_args()
    if args.load:
        data = json.load(open(args.load)); shares = {int(k): v for k, v in data.get("shares", {}).items()}
    else:
        if not args.pid: ap.error("a process id is needed")
        picked = busiest(args.pid, args.threads); shares = dict(picked)
        if not picked: raise SystemExit("no thread of %d used any processor time" % args.pid)
        data = sample(args.pid, [t for t, _ in picked], args.seconds); data["shares"] = {str(t): s for t, s in picked}
        if args.save: json.dump(data, open(args.save, "w"))
    report(data, args.depth, shares)
