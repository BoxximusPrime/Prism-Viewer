"""Exercise the production WM_TIMER branch while the main thread is stalled."""
from pathlib import Path
import subprocess
import tempfile

source = Path("indra/llwindow/llwindowwin32.cpp").read_text()
branch = source.split("        case WM_TIMER:", 1)[1].split("        case WM_DEVICECHANGE:", 1)[0]
code = r"""
#include <atomic>
#include <cassert>
#include <functional>
#include <vector>
#define LL_PROFILE_ZONE_NAMED_CATEGORY_WIN32(x)
struct Window {
 std::atomic<bool> mTimerEventPending{false};
 std::vector<std::function<void()>> queue;
 int calls=0;
 Window* mCallbacks=this;
 void handleTimerEvent(Window*) { ++calls; }
 void post(std::function<void()> f) { queue.push_back(f); }
};
void tick(Window* window_imp) { switch(0) { case 0:
""" + branch + r"""
}}
int main() {
 Window w;
 for(int round=0;round<3;++round) {
  for(int i=0;i<10000;++i) tick(&w);
  assert(w.queue.size()==1 && w.mTimerEventPending);
  auto callback=w.queue.front();w.queue.clear();callback();
  assert(!w.mTimerEventPending && w.calls==round+1);
 }
}
"""
with tempfile.TemporaryDirectory() as tmp:
 p=Path(tmp);(p/"test.cpp").write_text(code)
 subprocess.run(["g++","-std=c++17","-Wall","-Wextra","-Werror",str(p/"test.cpp"),"-o",str(p/"test.exe")],check=True)
 subprocess.run([str(p/"test.exe")],check=True)
print("PASS: 30000 timer ticks coalesce across three stalled/drained main-thread cycles")
