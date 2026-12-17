"""Says which avatars the viewer's "Avatar outfits" thread is measuring, job by job, and whether a job's inputs
differ from the one before for the same avatar.

    python tools/outfit_jobs.py <pid> [--seconds 30] [--save jobs.json]

Like sample_threads.py it changes nothing in the viewer: the thread is suspended for one stack walk at a time.
The job in hand is found in the thread's own frame (the control block of its shared_ptr, by its vtable from
prism.map) and its fields are read from the process. That depends on the layout of avatar::OutfitJob,
avatar::OutfitMesh and AvatarInput (src/avatar_frame.cpp, avatar_outfit_depth.h, avatar_snapshot.h) as built on
2026-12-13: if the mesh list does not divide into meshes of the expected size the tool says so and stops.

What to read: in a settled crowd the thread should hold no job nearly all the time. One avatar with many jobs and
as many rigs, each job like the one before, is an avatar whose rig is being replaced with nothing changed
(doc/performance/2026-11-10-rendering-review.md, 2026-12-13).
"""
import argparse, bisect, collections, ctypes, json, os, struct, sys, time
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import sample_threads as st
from sample_threads import k32, dbg, psapi, H, wt

JOB_SIZE, MESH_SIZE = 232, 168  # bytes read of an OutfitJob; sizeof(OutfitMesh)
REGS = (0x90, 0xA8, 0xB0, 0xD8, 0xE0, 0xE8, 0xF0, 0xA0)  # CONTEXT offsets: rbx rsi rdi r12 r13 r14 r15 rbp

ap = argparse.ArgumentParser(description=__doc__.split("\n")[0])
ap.add_argument("pid", type=int); ap.add_argument("--seconds", type=float, default=30); ap.add_argument("--save")
args = ap.parse_args(); pid = args.pid

process = k32.OpenProcess(0x0400 | 0x0010, False, pid)
if not process: st.fail("OpenProcess")
dbg.SymSetOptions(0x4)
if not dbg.SymInitializeW(process, None, True): st.fail("SymInitialize")
mods = (H * 2048)(); needed = wt.DWORD()
psapi.EnumProcessModulesEx(process, mods, ctypes.sizeof(mods), ctypes.byref(needed), 3)
name = ctypes.create_unicode_buffer(520); info = st.MODULEINFO()
psapi.GetModuleFileNameExW(process, mods[0], name, 520); psapi.GetModuleInformation(process, mods[0], ctypes.byref(info), ctypes.sizeof(info))
base, size, exe = info.base, info.size, name.value
symbols, problem = st.map_symbols(exe)
if problem: raise SystemExit(problem)
addrs, names = symbols
def symbol(prefix):
    for i, n in enumerate(names):
        if n.startswith(prefix): return i
    raise SystemExit("prism.map has no %s: the outfit thread's code has changed, and so must this tool" % prefix)
at = symbol("??R<lambda_1>@?1??start_outfit_thread@State@AvatarFrameCoordinator")
lambda_lo, lambda_hi = base + addrs[at], base + addrs[at + 1]
vtable = base + addrs[symbol("??_7?$_Ref_count_obj2@UOutfitJob@")]
at = symbol("?run@OutfitJob@")
run_lo, run_hi = base + addrs[at], base + addrs[at + 1]

raw = ctypes.create_string_buffer(1232 + 16); ctx = (ctypes.addressof(raw) + 15) & ~15
frame = ctypes.create_string_buffer(512); f = ctypes.addressof(frame)
table = ctypes.cast(dbg.SymFunctionTableAccess64, ctypes.c_void_p); base_of = ctypes.cast(dbg.SymGetModuleBase64, ctypes.c_void_p)
u64 = lambda a: ctypes.c_uint64.from_address(a); u32 = lambda a: ctypes.c_uint32.from_address(a)
buf = ctypes.create_string_buffer(1 << 20); done = ctypes.c_size_t()
def read(addr, n):
    if n <= 0 or n > len(buf) or not k32.ReadProcessMemory(process, addr, buf, n, ctypes.byref(done)) or done.value != n: return None
    return buf.raw[:n]

detail = {}; last_key = [None]
def contents(body):
    """What a job measures: per mesh its geometry, weights, place in the rig, skin and hidden faces; the part ids."""
    mb, me = struct.unpack_from("<QQ", body, 32); pb, pe = struct.unpack_from("<QQ", body, 56)
    meshes = read(mb, me - mb) or b""; parts = read(pb, pe - pb) or b""
    out = {"bytes": me - mb, "meshes": [], "parts": list(struct.unpack("<%dQ" % (len(parts) // 8), parts))}
    if len(meshes) % MESH_SIZE: return out
    for i in range(0, len(meshes), MESH_SIZE):
        mesh, _, weights, _, geometry = struct.unpack_from("<QQQQI", meshes, i)
        hb, he, _, faces = struct.unpack_from("<QQQQ", meshes, i + 104); sb, se = struct.unpack_from("<QQ", meshes, i + 144)
        hidden = read(hb, min(he - hb, 64)) if hb and he > hb else b""; kinds = read(sb, min(se - sb, 64)) if sb and se > sb else b""
        out["meshes"].append((mesh, weights, geometry, meshes[i + 136], faces, (hidden or b"").hex(), (kinds or b"").hex()))
    return out

def walk(h, want_job):
    """Suspends the thread and walks its stack; with want_job, also reads the job its loop holds. (pcs, job)."""
    ctypes.memset(ctx, 0, 1232); u32(ctx + 0x30).value = 0x100003
    if k32.SuspendThread(h) == 0xFFFFFFFF: return None, None
    pcs = []; job = None
    try:
        if k32.GetThreadContext(h, ctx):
            ctypes.memset(frame, 0, 512)
            u64(f).value = u64(ctx + 0xF8).value; u64(f + 32).value = u64(ctx + 0xA0).value; u64(f + 48).value = u64(ctx + 0x98).value
            u32(f + 12).value = u32(f + 44).value = u32(f + 60).value = 3
            for _ in range(48):
                if not dbg.StackWalk64(0x8664, process, h, f, ctx, None, table, base_of, None) or not u64(f).value: break
                pc = u64(f).value; pcs.append(pc)
                if not (lambda_lo <= pc < lambda_hi): continue
                # Only while the job runs: waiting, the loop's frame still holds the last job's address, which by then is
                # freed or is the next job being filled in on the frame's thread.
                if want_job and any(run_lo <= x < run_hi for x in pcs):
                    # The walk has restored the loop's own registers; its shared_ptr<OutfitJob> is in them or in its frame.
                    # make_shared puts the object 16 bytes into its control block, so both halves are 16 apart.
                    stack = read(u64(ctx + 0x98).value, 0x300)
                    cands = [u64(ctx + r).value for r in REGS] + (list(struct.unpack("<96Q", stack)) if stack else [])
                    seen = set(cands)
                    for c in cands:
                        if c + 16 not in seen or c < 0x10000 or c & 7: continue
                        v = read(c, 8)
                        if not v or struct.unpack("<Q", v)[0] != vtable: continue
                        body = read(c + 16, JOB_SIZE)
                        if body:
                            rig, _, inp = struct.unpack_from("<QQQ", body, 0); points = struct.unpack_from("<QQ", body, 104)
                            head = read(inp, 48) if inp else None
                            job = {"key": (c + 16, rig, inp), "rig": rig, "meshes": (points[1] - points[0]) // 4, "openness": body[176], "cancelled": body[224],
                                   "avatar": head[:16].hex() if head else "", "attachments_revision": struct.unpack_from("<Q", head, 40)[0] if head else 0}
                            if job["key"] != last_key[0]: last_key[0] = job["key"]; detail[job["key"]] = contents(body)
                        break
                break
    finally:
        k32.ResumeThread(h)
    return pcs, job

# The outfit thread is the one with the loop on its stack, busy or waiting.
tid = None
for t in st.thread_ids(pid):
    h = k32.OpenThread(0x0002 | 0x0008 | 0x0040, False, t)
    if not h: continue
    pcs, _ = walk(h, False); k32.CloseHandle(h)
    if pcs and any(lambda_lo <= pc < lambda_hi for pc in pcs): tid = t; break
if tid is None: raise SystemExit("no thread of %d is in the outfit loop: skin shading is off, or the viewer is another build than prism.map" % pid)
h = k32.OpenThread(0x0002 | 0x0008 | 0x0040, False, tid)
cpu = st.cpu_seconds(h); samples = []; start = time.perf_counter()
while time.perf_counter() - start < args.seconds:
    now = time.perf_counter() - start; pcs, job = walk(h, True)
    if pcs: samples.append((now, pcs, job))
    time.sleep(0.001)
elapsed = time.perf_counter() - start; cpu = st.cpu_seconds(h) - cpu
k32.CloseHandle(h); dbg.SymCleanup(process); k32.CloseHandle(process)

def where(pc):
    if not (base <= pc < base + size): return "[sys]"
    i = bisect.bisect_right(addrs, pc - base) - 1
    return names[i] if i >= 0 else "?"
def phase(pcs):
    ns = [where(pc) for pc in pcs]
    for label, test in (("tree build", lambda n: "?build@" in n and "@mesh@" in n), ("skin depth", lambda n: "?skin_depth@mesh" in n),
                        ("layers", lambda n: "?skin_layers@" in n), ("rest pose", lambda n: "?evaluate_pose@" in n),
                        ("placing meshes", lambda n: "?outfit_depth@" in n), ("job", lambda n: "?run@OutfitJob" in n)):
        if any(test(n) for n in ns): return label
    return "waiting" if ns and ns[0] == "[sys]" else "other"

# A job: a run of samples on one job object with one rig and input (addresses are reused, so all three).
jobs = []; current = None; phases = collections.Counter(); idle = 0
for t, pcs, job in samples:
    p = phase(pcs); phases[p] += 1
    if not job: idle += 1; current = None; continue
    if current is None or current["key"] != job["key"]:
        current = dict(job, first=t, last=t); jobs.append(current)
    current["last"] = t; current["cancelled"] |= job["cancelled"]
n = max(1, len(samples))
bad = [d for d in detail.values() if d["bytes"] % MESH_SIZE]
if bad: raise SystemExit("a job's mesh list is %d bytes, not a multiple of %d: OutfitMesh has changed, and so must this tool" % (bad[0]["bytes"], MESH_SIZE))
print("thread %d: %.0f%% of a core while sampled (sampling slows it); %d samples in %.1f s" % (tid, 100 * cpu / elapsed, len(samples), elapsed))
print("no job in hand: %.1f%% of samples" % (100 * idle / n))
print("where: " + ", ".join("%s %.1f%%" % (k, 100 * v / n) for k, v in phases.most_common()))
kinds = collections.Counter("openness" if j["openness"] else "layers" for j in jobs)
print("jobs: %d (%.2f a second), %d openness and %d layers; cancelled while running: %d" % (
    len(jobs), len(jobs) / elapsed, kinds["openness"], kinds["layers"], sum(j["cancelled"] for j in jobs)))
for kind in (1, 0):
    d = sorted(1000 * (j["last"] - j["first"]) for j in jobs[1:-1] if j["openness"] == kind)
    if d: print("  %s job as sampled: median %.0f ms, longest %.0f ms, %.1f s in all" % ("openness" if kind else "layers", d[len(d) // 2], d[-1], sum(d) / 1000))
by = collections.defaultdict(list)
for j in jobs: by[j["avatar"]].append(j)
if by: print("avatars with a job: %d\n  avatar  jobs openness layers  rigs attachment-revisions meshes seconds" % len(by))
for avatar, js in sorted(by.items(), key=lambda e: -sum(j["last"] - j["first"] for j in e[1])):
    print("  %s  %4d %8d %6d %5d %20d %6d %7.2f" % (avatar[:6], len(js), sum(j["openness"] for j in js), sum(not j["openness"] for j in js),
        len({j["rig"] for j in js}), len({j["attachments_revision"] for j in js}), max(j["meshes"] for j in js), sum(j["last"] - j["first"] for j in js)))
# One job against the one before it for the same avatar and kind.
previous = {}; compared = same = 0; differed = collections.Counter()
for j in jobs:
    d = detail.get(j["key"]); k = (j["avatar"], j["openness"]); p = previous.get(k)
    if d is None: continue
    previous[k] = d
    if p is None: continue
    compared += 1; changed = set()
    if len(p["meshes"]) != len(d["meshes"]): changed.add("mesh count")
    else:
        for a, b in zip(p["meshes"], d["meshes"]):
            changed.update(name for name, x, y in zip(("mesh", "weights", "place in rig", "skin", "face count", "hidden faces", "skin faces"), a, b) if x != y)
    if p["parts"] != d["parts"]: changed.add("part ids")
    same += not changed; differed.update(changed)
if compared: print("a job against the one before for the same avatar and kind: %d compared, %d with the same meshes, weights, places, parts, skin and hidden faces%s" % (
    compared, same, "; differing in " + ", ".join("%s (%d)" % e for e in differed.most_common()) if differed else ""))
if args.save:
    for j in jobs: j["key"] = list(j["key"])
    json.dump({"pid": pid, "elapsed": elapsed, "samples": len(samples), "idle": idle, "phases": dict(phases), "jobs": jobs}, open(args.save, "w"))
