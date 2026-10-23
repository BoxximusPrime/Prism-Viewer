"""Compile the production benefit estimator and its edge-case fixtures."""
import os
from pathlib import Path
import shutil
import subprocess
import tempfile
ROOT = Path(__file__).resolve().parents[2]
def main():
    compiler = os.environ.get("CXX") or shutil.which("g++") or shutil.which("clang++")
    assert compiler, "C++17 compiler required"
    with tempfile.TemporaryDirectory(prefix="projector-benefit-") as temp:
        exe = Path(temp)/"benefit.exe"
        subprocess.run([compiler, "-std=c++17", "-O2", "-Wall", "-Wextra", "-Werror",
            "-I", str(ROOT/"indra/newview"), "-I", str(ROOT/"build-vc170-64/packages/include"),
            str(Path(__file__).with_name("projector_benefit_test.cpp")), "-o", str(exe)], check=True)
        subprocess.run([str(exe)], check=True)
if __name__ == "__main__": main()
