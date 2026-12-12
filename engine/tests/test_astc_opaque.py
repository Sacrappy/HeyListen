"""Compile and run the check of which ASTC blocks are opaque or gray by their encoding alone (gpu/vk/astc_block_kind.h; no
game/GPU). Ported from Longshot de091ae29's tests/test_astc_opaque.py: this tree has no texdecode folder, so the full decode
the rule is checked against is suyu's (engine/gpu/third_party/suyu), -DNDEBUG over its asserts (an error block decodes to
transparent black, as the check expects)."""
import argparse
import subprocess
import tempfile
from pathlib import Path

RUN_ALL_ARGS = ["--cxx", "{cxx}"]

ROOT = Path(__file__).resolve().parents[1]


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--cxx", default="g++")
    args = parser.parse_args()
    with tempfile.TemporaryDirectory(prefix="astc-opaque-") as tmp:
        exe = Path(tmp) / "astc-opaque"
        subprocess.run([args.cxx, "-std=c++20", "-Wall", "-Wextra", "-Werror", "-DNDEBUG",
                        "-I", str(ROOT / "gpu/third_party/suyu"), "-I", str(ROOT / "gpu/compat"),
                        str(ROOT / "tests/test_astc_opaque.cpp"),
                        str(ROOT / "gpu/third_party/suyu/video_core/textures/astc.cpp"), "-o", str(exe)], check=True)
        subprocess.run([str(exe)], check=True)


if __name__ == "__main__":
    main()