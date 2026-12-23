"""Speaks poseBOX's side of the live link to a viewer (doc/posebox-link.md): asks, then swings the left arm.

--hold SECONDS keeps the link open; --bad sends a pose the viewer must refuse. It sends every bone of
poseBOX's rig, read from its source (E:/Poser/src/rig_data.rs)."""
import argparse, math, re, socket, time

parser = argparse.ArgumentParser(description=__doc__)
parser.add_argument("--hold", type=float, default=5)
parser.add_argument("--bad", action="store_true")
parser.add_argument("--rig", default="E:/Poser/src/rig_data.rs")
args = parser.parse_args()

names = list(dict.fromkeys(re.findall(r'name:\s*"(m\w+)"', open(args.rig, encoding="utf-8").read())))
link = socket.create_connection(("127.0.0.1", 17635), 3)
reader = link.makefile("r")
link.settimeout(60)


def reply():
    line = reader.readline().strip()
    return line or "(closed)"


link.sendall(b"POSER-LINK 2 314159\n")
print("hello:", reply(), flush=True)
answer = reply()
print("answer:", answer, flush=True)
if answer != "READY":
    raise SystemExit(0)
start, sent, worst = time.time(), 0, 0.0
while time.time() - start < args.hold:
    angle = math.radians(60) * math.sin((time.time() - start) * 2)
    out = [f"POSE {len(names)}"]
    for name in names:
        x = angle if name == "mShoulderLeft" else 0.0
        where = "1 0 0 1.4" if name == "mPelvis" else "0"
        out.append(f"{name} {math.sin(x / 2):.7f} 0 0 {math.cos(x / 2):.7f} {where}")
    if args.bad:
        out[-1] = "mNoSuchBone 0 0 0 1 0"
    before = time.time()
    link.sendall((" ".join(out) + "\n").encode())
    got = reply()
    sent, worst = sent + 1, max(worst, time.time() - before)
    if got != "OK":
        print("ended:", got)
        break
    time.sleep(0.033)
print(f"{sent} poses of {len(names)} bones, slowest answer {worst * 1000:.0f} ms")
