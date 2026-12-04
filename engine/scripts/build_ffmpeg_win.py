#!/usr/bin/env python3
"""FFmpeg with dav1d for the Windows build, with llvm-mingw only (no meson, ninja, nasm or MSVC needed).

  python -I engine/scripts/build_ffmpeg_win.py --dav1d <dav1d-1.5.x source> --ffmpeg <ffmpeg-9.0.x source> \
      --out <new cpm folder> [--work <build folder>] [--jobs 4]

Environment: HOOKSHOT_MINGW (the llvm-mingw folder, default kit/tools/llvm-mingw next to RX_CPM's parent) and Git for
Windows' usr/bin (sh, sed, awk, tr... that FFmpeg's configure runs on), found through --git or PATH.

What it makes in --out (a NEW folder beside the old cpm FFmpeg: never the old one):
  lib/libavcodec.a libswscale.a libswresample.a libavutil.a libdav1d.a   (static, llvm-mingw's ABI)
  include/        FFmpeg's headers (as the old folder) and dav1d's under include/dav1d
  licenses/       FFmpeg's LGPL-2.1 text and dav1d's BSD-2-Clause COPYING
  BUILD-INFO.txt  versions, source checksums, the configure line and its differences from the old cache's
Written as an updated copy of the old folder's layout: CMakeLists.txt is not made (nothing here uses it).

dav1d is built as the C code only: its assembly is NASM's and meson/nasm are not in the kit; the pilot's PC can add them
(--dav1d-asm uses `nasm` when it is on PATH, not tried here). Decoding is then slower than a normal dav1d: BUILD-INFO says
how much on the machine that built it. FFmpeg's other options are the old cache's (read from its avutil.lib), except the
ones that need an MSVC build or headers the kit does not have (see CACHE_OPTIONS below).
"""
import argparse, hashlib, json, os, re, shutil, subprocess, sys, textwrap
from concurrent.futures import ThreadPoolExecutor

# The old cache's configure line (FFmpeg 9.0.2, MSVC, read from its avutil.lib), minus what is MSVC's own
# (--toolchain=msvc --arch --target-os --cc --cxx --prefix) which llvm-mingw replaces below. Kept as they were:
CACHE_OPTIONS = ["--disable-avdevice", "--disable-avformat", "--disable-doc", "--disable-everything", "--disable-ffmpeg",
                 "--disable-ffprobe", "--disable-network", "--enable-static", "--enable-filter=yadif,scale", "--enable-small",
                 "--enable-pic", "--enable-swresample", "--enable-decoder=h264", "--enable-decoder=vp8",
                 "--enable-decoder=vp9", "--enable-decoder=opus"]
# The hardware options of the old cache (vulkan, cuvid/ffnvcodec/nvdec, d3d11va/d3d12va/dxva2 and their hwaccels). They name
# headers (Vulkan's, nv-codec-headers, D3D12 video) that this build may not have: each is tried, and the ones configure
# refuses are dropped and listed in BUILD-INFO (HW_OPTIONS_TRIED / HW_OPTIONS_KEPT).
HW_OPTIONS = ["--enable-d3d11va", "--enable-dxva2",
              "--enable-hwaccel=h264_d3d11va", "--enable-hwaccel=vp9_d3d11va", "--enable-hwaccel=h264_d3d11va2",
              "--enable-hwaccel=vp9_d3d11va2", "--enable-hwaccel=h264_dxva2", "--enable-hwaccel=vp9_dxva2",
              "--enable-d3d12va", "--enable-hwaccel=h264_d3d12va", "--enable-hwaccel=vp9_d3d12va"]
# New: dav1d for the AV1 movies (the Linux build's: engine/scripts/linux/deps.sh)
DAV1D_OPTIONS = ["--enable-libdav1d", "--enable-decoder=libdav1d", "--enable-parser=av1"]

DAV1D_SOURCES = """cdf cpu ctx data decode dequant_tables getbits intra_edge itx_1d lf_mask lib log mem msac obu pal picture
qm ref refmvs scan tables thread_task warpmv wedge win32/thread""".split()
DAV1D_TMPL = """cdef_apply_tmpl cdef_tmpl fg_apply_tmpl filmgrain_tmpl ipred_prepare_tmpl ipred_tmpl itx_tmpl lf_apply_tmpl
loopfilter_tmpl looprestoration_tmpl lr_apply_tmpl mc_tmpl recon_tmpl""".split()

CONFIG_H = """/* dav1d's config.h for Windows x86_64 without assembly (what meson would write with -Denable_asm=false) */
#pragma once
#define ARCH_AARCH64 0
#define ARCH_ARM 0
#define ARCH_PPC64LE 0
#define ARCH_RISCV 0
#define ARCH_RV32 0
#define ARCH_RV64 0
#define ARCH_LOONGARCH 0
#define ARCH_LOONGARCH32 0
#define ARCH_LOONGARCH64 0
#define ARCH_X86 1
#define ARCH_X86_32 0
#define ARCH_X86_64 1
#define CONFIG_8BPC 1
#define CONFIG_16BPC 1
#define CONFIG_ASM_DEBUG 0
#define CONFIG_LOG 1
#define ENDIANNESS_BIG 0
#define HAVE_ASM 0
#define HAVE_ALIGNED_ALLOC 0
#define HAVE_AS_ARCH_DIRECTIVE 0
#define HAVE_AS_FUNC 0
#define HAVE_C11_GENERIC 1
#define HAVE_CLOCK_GETTIME 0
#define HAVE_DLSYM 0
#define HAVE_ELF_AUX_INFO 0
#define HAVE_GETAUXVAL 0
#define HAVE_IO_H 1
#define HAVE_MEMALIGN 0
#define HAVE_POSIX_MEMALIGN 0
#define HAVE_PTHREAD_GETAFFINITY_NP 0
#define HAVE_PTHREAD_NP_H 0
#define HAVE_PTHREAD_SETAFFINITY_NP 0
#define HAVE_PTHREAD_SETNAME_NP 0
#define HAVE_PTHREAD_SET_NAME_NP 0
#define HAVE_SIGACTION 0
#define HAVE_SYS_TYPES_H 1
#define HAVE_UNISTD_H 0
#define TRIM_DSP_FUNCTIONS 0
#define _WIN32_WINNT 0x0601
#define UNICODE 1
#define _UNICODE 1
#define __USE_MINGW_ANSI_STDIO 1
#define _CRT_DECLARE_NONSTDC_NAMES 1
#define _FILE_OFFSET_BITS 64
"""


def sha256(path):
    h = hashlib.sha256()
    with open(path, "rb") as f:
        for b in iter(lambda: f.read(1 << 20), b""):
            h.update(b)
    return h.hexdigest()


def run(cmd, cwd=None, env=None, log=None):
    r = subprocess.run(cmd, cwd=cwd, env=env, stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True, errors="replace")
    if log:
        with open(log, "a", encoding="utf-8") as f:
            f.write("$ %s\n%s\n" % (" ".join(map(str, cmd)), r.stdout))
    return r


def build_dav1d(src, work, out, mingw, jobs):
    """dav1d's C sources into libdav1d.a (8 and 16 bit), the way src/meson.build lists them"""
    b = os.path.join(work, "dav1d")
    shutil.rmtree(b, ignore_errors=True)
    os.makedirs(os.path.join(b, "gen"))
    with open(os.path.join(b, "gen", "config.h"), "w") as f:
        f.write(CONFIG_H)
    with open(os.path.join(b, "gen", "vcs_version.h"), "w") as f:
        f.write('#define DAV1D_VERSION "%s"\n' % os.path.basename(src).replace("dav1d-", ""))
    clang = os.path.join(mingw, "bin", "x86_64-w64-mingw32-clang.exe")
    flags = ["-O3", "-DNDEBUG", "-std=c11", "-fomit-frame-pointer", "-ffast-math", "-fvisibility=hidden", "-w", "-DHAVE_CONFIG_H",
             "-I" + os.path.join(b, "gen"), "-I" + src, "-I" + os.path.join(src, "include"),
             "-I" + os.path.join(src, "include", "dav1d"), "-I" + os.path.join(src, "src"), "-include", "config.h"]
    jobs_list = []
    for n in DAV1D_SOURCES:
        jobs_list.append((os.path.join(src, "src", n + ".c"), os.path.join(b, n.replace("/", "_") + ".o"), []))
    for n in DAV1D_TMPL:
        for bd in (8, 16):
            jobs_list.append((os.path.join(src, "src", n + ".c"), os.path.join(b, "%s_%d.o" % (n, bd)), ["-DBITDEPTH=%d" % bd]))
    log = os.path.join(work, "dav1d-build.log")
    open(log, "w").close()

    def one(j):
        c, o, extra = j
        r = run([clang, "-c", c, "-o", o] + flags + extra, log=log)
        if r.returncode:
            raise SystemExit("dav1d: %s failed:\n%s" % (c, r.stdout[-3000:]))
    with ThreadPoolExecutor(jobs) as ex:
        list(ex.map(one, jobs_list))
    lib = os.path.join(b, "libdav1d.a")
    if os.path.exists(lib):
        os.remove(lib)
    r = run([os.path.join(mingw, "bin", "llvm-ar.exe"), "rcs", lib] + [j[1] for j in jobs_list], log=log)
    if r.returncode:
        raise SystemExit("dav1d: ar failed:\n" + r.stdout)
    return lib


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--dav1d", required=True), ap.add_argument("--ffmpeg", required=True), ap.add_argument("--out", required=True)
    ap.add_argument("--work", default=None), ap.add_argument("--jobs", type=int, default=4)
    ap.add_argument("--mingw", default=os.environ.get("HOOKSHOT_MINGW"))
    ap.add_argument("--git", default=None, help="Git for Windows' folder (its usr/bin has sh, sed, awk...)")
    ap.add_argument("--dav1d-only", action="store_true"), ap.add_argument("--finish-only", action="store_true", help="the folder from an earlier build in --work"), ap.add_argument("--dav1d-sha"), ap.add_argument("--ffmpeg-sha")
    ap.add_argument("--skip-hw", action="store_true", help="do not try the old cache's D3D hwaccel options")
    a = ap.parse_args()
    jobs = max(1, min(a.jobs, 4))
    out = os.path.abspath(a.out)
    if os.path.exists(out) and os.listdir(out):
        raise SystemExit("%s exists and is not empty: a new folder is made, the old one is never overwritten" % out)
    work = os.path.abspath(a.work or os.path.join(out + ".work"))
    os.makedirs(work, exist_ok=True)
    mingw = os.path.abspath(a.mingw)
    dav1d_src, ffmpeg_src = os.path.abspath(a.dav1d), os.path.abspath(a.ffmpeg)

    if a.finish_only:
        m = re.search(r"dav1d-(\d+\.\d+\.\d+)", dav1d_src)
        return finish(a, work, os.path.join(work, "ffbuild"), out, os.path.join(work, "dav1d", "libdav1d.a"), dav1d_src,
                      ffmpeg_src, m.group(1) if m else "0")
    lib = build_dav1d(dav1d_src, work, out, mingw, jobs)
    print("libdav1d.a:", lib, os.path.getsize(lib))
    if a.dav1d_only:
        return
    # dav1d's prefix for FFmpeg's configure: the headers and the library, and a stub for pkg-config (the kit has none): it
    # answers --exists/--cflags/--libs/--modversion for dav1d only
    pre = os.path.join(work, "prefix")
    shutil.rmtree(pre, ignore_errors=True)
    os.makedirs(os.path.join(pre, "lib")), os.makedirs(os.path.join(pre, "include", "dav1d"))
    shutil.copy(lib, os.path.join(pre, "lib", "libdav1d.a"))
    for h in ("common.h", "data.h", "dav1d.h", "headers.h", "picture.h", "version.h"):
        shutil.copy(os.path.join(dav1d_src, "include", "dav1d", h), os.path.join(pre, "include", "dav1d", h))
    m = re.search(r"dav1d-(\d+\.\d+\.\d+)", dav1d_src)
    ver = m.group(1) if m else "0"
    posix = lambda p: p.replace("\\", "/")   # (C:/...: native make and clang do not read /c/...)
    stub = os.path.join(work, "pkgconf.sh")
    with open(stub, "w", newline="\n") as f:
        f.write('#!/bin/sh\nfor a in "$@"; do case "$a" in\n --cflags) echo "-I%s/include";;\n --libs) echo "-L%s/lib -ldav1d";;\n'
                ' --modversion) echo %s;;\nesac; done\nexit 0\n' % (posix(pre), posix(pre), ver))
    # a `make` for configure (llvm-mingw has mingw32-make only)
    bindir = os.path.join(work, "bin")
    os.makedirs(bindir, exist_ok=True)
    shutil.copy(os.path.join(mingw, "bin", "mingw32-make.exe"), os.path.join(bindir, "make.exe"))
    gitbin = os.path.join(os.path.abspath(a.git), "usr", "bin") if a.git else None
    env = dict(os.environ)
    env["PATH"] = os.pathsep.join([bindir, os.path.join(mingw, "bin")] + ([gitbin] if gitbin else []) + [env["PATH"]])
    env["TMP"] = env["TEMP"] = os.environ.get("TMP", work)
    sh = os.path.join(gitbin, "sh.exe") if gitbin else "sh"
    fb = os.path.join(work, "ffbuild")
    shutil.rmtree(fb, ignore_errors=True)
    os.makedirs(fb)
    ffout = os.path.join(work, "ffout")
    shutil.rmtree(ffout, ignore_errors=True)
    base = ["--prefix=" + posix(ffout), "--cc=x86_64-w64-mingw32-clang", "--ar=llvm-ar", "--nm=llvm-nm", "--ranlib=llvm-ranlib",
            "--target-os=mingw32", "--arch=x86_64", "--pkg-config=sh " + posix(stub), "--disable-shared"]
    # no nasm/yasm in the kit: FFmpeg's own assembly is left out (the old cache had it). With nasm on PATH it is kept
    if not shutil.which("nasm", path=env["PATH"]):
        base.append("--disable-x86asm")
    log = os.path.join(work, "ffmpeg-build.log")
    open(log, "w").close()
    cfg_src = posix(os.path.relpath(os.path.join(ffmpeg_src, "configure"), fb))   # (relative: native make reads it too)
    tried = []
    for hw in ([] if a.skip_hw else [HW_OPTIONS]) + [[]]:
        opts = base + CACHE_OPTIONS + hw + DAV1D_OPTIONS
        r = run([sh, "-c", " ".join("'%s'" % o if " " in o else o for o in [cfg_src] + opts)], cwd=fb, env=env, log=log)
        tried.append((hw, r.returncode))
        if r.returncode == 0:
            break
        shutil.rmtree(fb, ignore_errors=True)
        os.makedirs(fb)
    else:
        raise SystemExit("FFmpeg's configure failed: see %s" % log)
    kept_hw = hw
    # configure (msys) wrote the source path as /c/Users/...: native make reads it as a path of the current drive's root, so
    # in the makefiles it is made C:/Users/... again (sh reads that too)
    drv = os.path.splitdrive(fb)[0]
    for root, _, files in os.walk(fb):
        for n in files:
            if n == "Makefile" or n.endswith(".mak"):
                p = os.path.join(root, n)
                t = open(p, encoding="utf-8", errors="surrogateescape", newline="").read()
                t2 = re.sub(r"(?<![\w.:])/%s/" % drv[:1].lower(), drv + "/", t)
                if t2 != t:
                    open(p, "w", encoding="utf-8", errors="surrogateescape", newline="").write(t2)
    r = run([os.path.join(bindir, "make.exe"), "-j%d" % jobs], cwd=fb, env=env, log=log)
    if r.returncode:
        raise SystemExit("FFmpeg make failed: see %s\n%s" % (log, r.stdout[-2000:]))
    with open(os.path.join(work, "configure.json"), "w") as f:
        json.dump({"opts": opts, "kept_hw": kept_hw, "tried": tried}, f)
    finish(a, work, fb, out, lib, dav1d_src, ffmpeg_src, ver)


def public_headers(libdir):
    """The headers a library's Makefile installs (its HEADERS lines, the conditional ones too): `make install` of a Windows
    make cuts its install command at 8 KB, so the files are copied here instead"""
    text = open(os.path.join(libdir, "Makefile"), encoding="utf-8").read().replace("\\\n", " ")
    names = set()
    for line in text.splitlines():
        if re.match(r"^(ARCH_)?HEADERS\b", line):
            names.update(re.findall(r"[\w.]+\.h\b", line))
    return sorted(names)


def finish(a, work, fb, out, lib, dav1d_src, ffmpeg_src, ver):
    """the result: a new cpm folder (--finish-only: from an earlier build in --work)"""
    info = json.load(open(os.path.join(work, "configure.json")))
    os.makedirs(out, exist_ok=True)
    for n in ("avcodec", "avfilter", "avutil", "swresample", "swscale"):
        src = os.path.join(ffmpeg_src, "lib" + n)
        dst = os.path.join(out, "include", "lib" + n)
        os.makedirs(dst, exist_ok=True)
        for h in public_headers(src):
            for d in (src, os.path.join(fb, "lib" + n)):
                if os.path.exists(os.path.join(d, h)):
                    shutil.copy(os.path.join(d, h), os.path.join(dst, h))
                    break
        for gen in ("avconfig.h", "ffversion.h"):   # (made by configure, in the build folder)
            if os.path.exists(os.path.join(fb, "lib" + n, gen)):
                shutil.copy(os.path.join(fb, "lib" + n, gen), os.path.join(dst, gen))
    shutil.copytree(os.path.join(dav1d_src, "include", "dav1d"), os.path.join(out, "include", "dav1d"),
                    ignore=shutil.ignore_patterns("meson.build"), dirs_exist_ok=True)
    os.makedirs(os.path.join(out, "lib"), exist_ok=True)
    for n in ("avcodec", "avfilter", "avutil", "swresample", "swscale"):
        shutil.copy(os.path.join(fb, "lib" + n, "lib%s.a" % n), os.path.join(out, "lib", "lib%s.a" % n))
    shutil.copy(lib, os.path.join(out, "lib", "libdav1d.a"))
    os.makedirs(os.path.join(out, "licenses"), exist_ok=True)
    shutil.copy(os.path.join(dav1d_src, "COPYING"), os.path.join(out, "licenses", "dav1d-COPYING"))
    for n in ("COPYING.LGPLv2.1", "LICENSE.md"):
        shutil.copy(os.path.join(ffmpeg_src, n), os.path.join(out, "licenses", "FFmpeg-" + n))
    with open(os.path.join(out, "BUILD-INFO.txt"), "w") as f:
        f.write("FFmpeg %s (source sha256 %s)\ndav1d %s (C only, no assembly; source sha256 %s)\nllvm-mingw clang, static, LGPL\n"
                % (open(os.path.join(ffmpeg_src, "RELEASE")).read().strip(), a.ffmpeg_sha or "?", ver, a.dav1d_sha or "?"))
        f.write("configure: %s\n" % " ".join(info["opts"]))
        f.write("old cache options kept: %s\nhardware options tried and kept: %s (configure result %s)\n"
                % (" ".join(CACHE_OPTIONS), " ".join(info["kept_hw"]) or "none", info["tried"]))
        f.write("dropped from the old cache: --toolchain=msvc, --enable-vulkan and the vulkan hwaccels, --enable-cuvid/ffnvcodec/nvdec "
                "and the nvdec hwaccels (headers not in the kit), x86 assembly (no nasm)\n")
    print("done:", out)


if __name__ == "__main__":
    main()