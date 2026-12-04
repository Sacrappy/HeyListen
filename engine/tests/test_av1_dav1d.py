"""The Windows build's FFmpeg decodes AV1 through libdav1d (engine/scripts/build_ffmpeg_win.py): builds tests/av1_dav1d_probe.c against
a cpm FFmpeg folder that has lib/libdav1d.a and runs it. The probe opens the decoder by name, as host/nn_video.c does, and decodes AV1
pictures it makes itself (a sequence header and key frames of noise): no game data. Skipped (exit 0) without such a folder or
without a MinGW compiler; the folder is --ffmpeg, or the newest one with libdav1d.a in $RX_CPM / the kit's tools/cpm."""
import argparse
import os
from pathlib import Path
import subprocess
import sys
import tempfile

ROOT = Path(__file__).resolve().parents[1]


def find_ffmpeg(given):
    if given:
        return Path(given)
    roots = [os.environ.get("RX_CPM"), os.environ.get("HOOKSHOT_MINGW") and str(Path(os.environ["HOOKSHOT_MINGW"]).parent / "cpm")]
    for r in roots:
        if r and (Path(r) / "ffmpeg").is_dir():
            for d in sorted((Path(r) / "ffmpeg").iterdir(), reverse=True):
                if (d / "lib" / "libdav1d.a").exists():
                    return d
    return None


def main():
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument("--cc", default=os.environ.get("HOOKSHOT_MINGW_CC", "x86_64-w64-mingw32-clang"))
    ap.add_argument("--ffmpeg", default=None)
    args = ap.parse_args()
    ff = find_ffmpeg(args.ffmpeg)
    if os.name != "nt" or not ff:
        print("SKIP: no Windows cpm FFmpeg folder with lib/libdav1d.a (--ffmpeg, RX_CPM)")
        return 0
    with tempfile.TemporaryDirectory(prefix="av1-dav1d-") as tmp:
        exe = Path(tmp) / "probe.exe"
        libs = [str(ff / "lib" / ("lib%s.a" % n)) for n in ("avcodec", "swresample", "avutil", "dav1d")]
        r = subprocess.run([args.cc, "-O2", "-Wall", "-I" + str(ff / "include"), str(ROOT / "tests" / "av1_dav1d_probe.c"), "-o", str(exe)]
                           + libs + ["-lbcrypt", "-lmfplat", "-lmfuuid", "-lstrmiids", "-lole32"],
                           stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True)
        if r.returncode:
            print(r.stdout)
            return 1
        for size in ("64 64 8 2", "1280 720 6 3"):
            r = subprocess.run([str(exe)] + size.split(), stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True, timeout=120)
            print(r.stdout.strip())
            if r.returncode or "av1 probe: ok" not in r.stdout or "libdav1d" not in r.stdout:
                return 1
    print("ok")
    return 0


if __name__ == "__main__":
    sys.exit(main())
