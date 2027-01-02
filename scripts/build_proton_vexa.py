"""Build Proton VEXA: ARM64 (arm64ec, bionic) Wine from source, on Windows, without WSL or Docker.

Needs Git, Python, the Android SDK (NDK and CMake), llvm-mingw and Rust with the aarch64-linux-android
target. Everything else is downloaded with pinned hashes (scripts/patches/proton/build.lock.json) into the
work folder, including a portable MSYS2 that only provides make, autoconf, perl, flex and bison. Nothing
is installed into Windows. The VEXA patches are scripts/patches/proton/NNNN-*.patch.

  python scripts/build_proton_vexa.py                     # all steps; finished ones are skipped
  python scripts/build_proton_vexa.py build package       # only these steps
  python scripts/build_proton_vexa.py --force configure   # repeat a step
  python scripts/build_proton_vexa.py --work D:/pv --output D:/proton-vexa

Steps: fetch, prepare, deps, tools, configure, build, fex, package. A first build takes about an hour
on 10 threads and 10 GB. Keep the work folder path short and without spaces.
"""
import argparse
import hashlib
import io
import json
import os
from pathlib import Path
import re
import shutil
import subprocess
import sys
import tarfile
import time
import urllib.request

ROOT = Path(__file__).resolve().parent.parent
PATCHES = ROOT / "scripts/patches/proton"
LOCK = json.loads((PATCHES / "build.lock.json").read_text(encoding="utf-8"))
DOWNLOADS = ROOT.parent / "VEXA-Downloads"
SDK = Path(os.environ.get("ANDROID_HOME") or Path(os.environ.get("LOCALAPPDATA", "")) / "Android/Sdk")
API = 28
STEPS = ("fetch", "prepare", "deps", "tools", "configure", "build", "fex", "package")
# Runtime libraries that only have to exist while linking; the phone provides the real ones.
# termux-main has no SDL2 and no libXcomposite, FFmpeg is never built.
STUBS = {
    "libSDL2.so": ("libSDL2-2.0.so", ["SDL_Init"]),
    "libEGL.so": ("libEGL.so.1", ["eglGetProcAddress", "eglCreateContext"]),
    "libGL.so": ("libGL.so.1", ["glXCreateContext", "glXGetProcAddressARB"]),
    "libvulkan.so": ("libvulkan.so.1", ["vkGetInstanceProcAddr"]),
    "libXcomposite.so": ("libXcomposite.so", ["XCompositeRedirectWindow"]),
}
FFMPEG_SONAMES = {"avutil": 59, "avcodec": 61, "avformat": 61}
XCOMPOSITE_H = """/* Interface declarations of libXcomposite, written for the VEXA Wine build. */
#ifndef _XCOMPOSITE_H_
#define _XCOMPOSITE_H_
#include <X11/extensions/composite.h>
#include <X11/extensions/Xfixes.h>
#include <X11/Xfuncproto.h>
_XFUNCPROTOBEGIN
Bool XCompositeQueryExtension(Display *dpy, int *event_base, int *error_base);
Status XCompositeQueryVersion(Display *dpy, int *major, int *minor);
int XCompositeVersion(void);
void XCompositeRedirectWindow(Display *dpy, Window window, int update);
void XCompositeRedirectSubwindows(Display *dpy, Window window, int update);
void XCompositeUnredirectWindow(Display *dpy, Window window, int update);
void XCompositeUnredirectSubwindows(Display *dpy, Window window, int update);
XserverRegion XCompositeCreateRegionFromBorderClip(Display *dpy, Window window);
Pixmap XCompositeNameWindowPixmap(Display *dpy, Window window);
Window XCompositeGetOverlayWindow(Display *dpy, Window window);
void XCompositeReleaseOverlayWindow(Display *dpy, Window window);
_XFUNCPROTOEND
#endif
"""
# The feature switches of GameNative's build-step-arm64ec.sh.
FEATURES = """--enable-archs=arm64ec,aarch64,i386 --with-mingw=clang --enable-win64 --disable-win16 --enable-nls
 --disable-amd_ags_x64 --enable-wineandroid_drv=no --disable-tests --with-alsa --without-capi --without-coreaudio
 --without-cups --without-dbus --with-ffmpeg --with-fontconfig --with-freetype --without-gcrypt --without-gettext
 --with-gettextpo=no --without-gphoto --with-gnutls --without-gssapi --with-gstreamer --without-inotify
 --without-krb5 --without-netapi --without-opencl --with-opengl --without-oss --without-pcap --without-pcsclite
 --without-piper --with-pthread --with-pulse --without-sane --with-sdl --without-udev --without-unwind
 --without-usb --without-v4l2 --without-vosk --with-vulkan --without-wayland --with-xcomposite --with-xfixes
 --without-xinerama --with-xrandr --with-xrender --without-xshape --with-xshm --without-xxf86vm"""


def fail(message):
    raise SystemExit("error: " + message)


def sha256(path):
    with open(path, "rb") as stream:
        return hashlib.file_digest(stream, "sha256").hexdigest()


def newest(folder, pattern):
    found = [p for p in folder.glob(pattern) if p.is_dir()]
    return max(found, key=lambda p: [int(n) for n in re.findall(r"\d+", p.name)], default=None)


class Build:
    def __init__(self, args):
        self.args = args
        self.work = args.work.resolve()
        self.output = args.output.resolve()
        if " " in str(self.work) or len(str(self.work)) > 80:
            fail(f"the work folder has to be short and without spaces: {self.work}")
        self.dl, self.msys = self.work / "dl", self.work / "msys/msys64"
        self.wine, self.ntsync = self.work / "wine", self.work / "ntsync-android"
        self.deps, self.b = self.work / "deps", self.work / "b"
        self.bin = self.work / "work/bin"  # lld-link, which llvm-mingw doesn't have under that name
        ndk = args.ndk or SDK / "ndk/29.0.14206865"
        ndk = ndk if ndk.is_dir() else newest(SDK / "ndk", "*")
        if not ndk:
            fail("no Android NDK found, use --ndk")
        self.ndk_name = ndk.name
        self.ndk = ndk / "toolchains/llvm/prebuilt/windows-x86_64"
        mingw = args.llvm_mingw or newest(ROOT.parent / "llvm-mingw", "llvm-mingw-*-ucrt-x86_64")
        if not mingw or not (mingw / "bin/clang.exe").is_file():
            fail("no llvm-mingw found, use --llvm-mingw")
        self.mingw = mingw
        for folder in (self.dl, self.b, self.bin, self.work / "home", self.work / "work/tmp"):
            folder.mkdir(parents=True, exist_ok=True)

    # helpers

    def done(self, step):
        return self.work / "work" / f"{step}.done"

    def inputs(self, step):
        """A step is repeated when this changes."""
        digest = hashlib.sha256((PATCHES / "build.lock.json").read_bytes())
        names = {"fetch": [], "fex": [], "deps": ["ntsync-*.patch"]}.get(step, ["[0-9]*.patch", "ntsync-*.patch"])
        for patch in (p for name in names for p in sorted(PATCHES.glob(name))):
            digest.update(patch.read_bytes())
        return digest.hexdigest()

    def run(self, command, cwd=None, env=None, log=None):
        command = [str(c) for c in command]
        if log:
            with open(log, "wb") as stream:
                code = subprocess.run(command, cwd=cwd, env=env, stdout=stream, stderr=subprocess.STDOUT).returncode
        else:
            code = subprocess.run(command, cwd=cwd, env=env).returncode
        if code:
            fail(f"{' '.join(command[:4])} ... failed with {code}" + (f", see {log}" if log else ""))

    def git(self, *command, cwd=None):
        self.run(["git", "-c", "core.autocrlf=false", "-c", "core.longpaths=true", "-c", "core.symlinks=false",
                  *command], cwd=cwd)

    def shell(self, script, log=None):
        """Run a script in the portable MSYS2, with a clean environment and llvm-mingw in PATH."""
        def posix(path):
            path = Path(path).as_posix()
            return f"/{path[0].lower()}{path[2:]}"
        name = self.work / "work/step.sh"
        name.write_text(f"set -e\nexport PATH={posix(self.bin)}:/usr/bin:{posix(self.mingw / 'bin')}\n"
                        "export MSYS2_ARG_CONV_EXCL='*'\n" + script, encoding="utf-8", newline="\n")
        temp = str(self.work / "work/tmp")
        env = {key: os.environ[key] for key in ("SYSTEMROOT", "COMSPEC", "WINDIR") if key in os.environ}
        env.update(SYSTEMDRIVE="C:", TEMP=temp, TMP=temp, USERNAME="vexa", MSYSTEM="MSYS", LC_ALL="C.UTF-8",
                   MSYS2_PATH_TYPE="minimal", CHERE_INVOKING="1", HOME=str(self.work / "home"))
        self.run([self.msys / "usr/bin/bash.exe", "-l", name.as_posix()], self.work, env, log)

    def download(self, url, target, digest):
        if not (target.is_file() and sha256(target) == digest):
            print("  ", url)
            target.parent.mkdir(parents=True, exist_ok=True)
            part = target.with_name(target.name + ".part")
            with urllib.request.urlopen(url, timeout=120) as source, open(part, "wb") as out:
                shutil.copyfileobj(source, out)
            if sha256(part) != digest:
                part.unlink()
                fail(f"{url} doesn't have the pinned SHA-256 {digest}")
            part.replace(target)
        return target

    def cc(self, *command):
        self.run([self.ndk / "bin/clang.exe", f"--target=aarch64-linux-android{API}", "-O2", "-shared", "-fPIC",
                  "-Wl,-z,max-page-size=16384", *command])

    # steps

    def fetch(self):
        for name, folder in (("wine", self.wine), ("ntsync", self.ntsync)):
            source = LOCK[name]
            if not (folder / ".git").is_dir():
                self.git("clone", "--depth", "1", "-b", source["tag"], "--config", "core.autocrlf=false", "--config",
                         "core.longpaths=true", "--config", "core.symlinks=false", source["repository"], folder)
            head = subprocess.check_output(["git", "-C", str(folder), "rev-parse", "HEAD"], text=True).strip()
            if head != source["commit"]:
                fail(f"{folder} is at {head} instead of {source['commit']}")
        ffmpeg, msys = LOCK["ffmpeg"], LOCK["msys2"]
        self.download(ffmpeg["url"], self.dl / ffmpeg["url"].rsplit("/", 1)[1], ffmpeg["sha256"])
        for package in msys["packages"]:
            self.download(msys["repository"] + package["file"], self.dl / "msys" / package["file"], package["sha256"])
        for package in LOCK["termux"]["packages"]:
            name = package["file"].rsplit("/", 1)[1].replace(":", "_")
            self.download(LOCK["termux"]["repository"] + package["file"], self.work / "termux/debs" / name,
                          package["sha256"])
        if not (self.msys / "usr/bin/bash.exe").is_file():
            archive = self.download(msys["url"], self.dl / msys["url"].rsplit("/", 1)[1], msys["sha256"])
            (self.work / "msys").mkdir(exist_ok=True)
            self.run([Path(os.environ["SYSTEMROOT"]) / "System32/tar.exe", "-xf", archive, "-C", self.work / "msys"])
        if not (self.msys / "usr/bin/autoreconf").is_file():
            packages = " ".join(f"'{(self.dl / 'msys' / p['file']).as_posix()}'" for p in msys["packages"])
            self.shell("pacman-key --init\npacman-key --populate msys2\ngpgconf --homedir /etc/pacman.d/gnupg --kill all\n"
                       f"pacman -U --needed --noconfirm --noprogressbar $(cygpath -u {packages})\n",
                       self.work / "work/pacman.log")

    def prepare(self):
        """Generate the files upstream leaves out, then apply GameNative's patches and ours.

        The state before our patches goes into the index of the clone: 'git diff' there shows our changes."""
        if self.done("prepare").is_file() or self.args.force:
            if not self.args.force:
                fail(f"the patches changed. To apply them, rerun with --force prepare; this discards edits in {self.wine} and {self.ntsync}")
            self.git("reset", "--hard", "-q", cwd=self.wine)
            self.git("clean", "-fdxq", cwd=self.wine)
            self.git("reset", "--hard", "-q", cwd=self.ntsync)
        self.run([sys.executable, "-I", "-X", "utf8", "dlls/winevulkan/make_vulkan", "-x", "vk.xml", "-X", "video.xml"],
                 cwd=self.wine)
        generate = f"cd {self.wine.as_posix()}\nperl tools/make_requests\nperl tools/make_specfiles\n"
        self.shell(generate + "autoreconf -ifv\nrm -rf autom4te.cache\n", self.work / "work/autoreconf.log")
        changed = subprocess.check_output(["git", "-C", str(self.wine), "status", "--porcelain", "--ignored", "-uall",
                                           "-z"], text=True)
        for name in filter(None, changed.split("\0")):
            path = self.wine / name[3:]
            if path.is_file() and b"\r\n" in (data := path.read_bytes()):
                path.write_bytes(data.replace(b"\r\n", b"\n"))
        self.git("add", "-A", "-f", ".", cwd=self.wine)
        recipe = (self.wine / "build-scripts/build-step-arm64ec.sh").read_text(encoding="utf-8")
        listed = re.search(r"^ *PATCHES=\((.*?)^ *\)", recipe, re.S | re.M).group(1)
        listed = [n for line in listed.splitlines() if not line.strip().startswith("#") for n in re.findall(r'"([^"]+)"', line)]
        for name in ["tools/tools_winebuild_arm64ec_x86_64_asm.patch",
                     "tools/tools_winebuild_spec32_c_import_thunks.patch", *listed]:
            self.git("apply", "--whitespace=nowarn", f"android/patches/{name}", cwd=self.wine)
        self.shell(generate)
        self.git("add", "-A", "-f", ".", cwd=self.wine)
        for patch in sorted(PATCHES.glob("[0-9]*.patch")):
            print("  ", patch.name)
            self.git("apply", "--whitespace=nowarn", patch, cwd=self.wine)
        for patch in sorted(PATCHES.glob("ntsync-*.patch")):
            print("  ", patch.name)
            self.git("apply", "--whitespace=nowarn", patch, cwd=self.ntsync)

    def dependencies(self):
        """Headers and link libraries for the Android side."""
        shutil.rmtree(self.deps, ignore_errors=True)
        links = []
        for package in LOCK["termux"]["packages"]:
            data = (self.work / "termux/debs" / package["file"].rsplit("/", 1)[1].replace(":", "_")).read_bytes()
            position, archive = 8, None
            while position < len(data):  # an ar archive
                name, size = data[position:position + 16].decode().strip(), int(data[position + 48:position + 58])
                if name.startswith("data.tar"):
                    archive = data[position + 60:position + 60 + size]
                position += 60 + size + (size & 1)
            with tarfile.open(fileobj=io.BytesIO(archive)) as tar:
                for member in tar:
                    relative = member.name.partition("usr/")[2]
                    if not re.match(r"(include|lib)/", relative) or relative.startswith(("lib/python", "lib/gstreamer-1.0/libgst")):
                        continue
                    target = (self.deps / relative).resolve()
                    if not target.is_relative_to(self.deps):
                        fail(f"{package['file']} contains {member.name}")
                    if member.isfile():
                        target.parent.mkdir(parents=True, exist_ok=True)
                        target.write_bytes(tar.extractfile(member).read())
                    elif member.issym() or member.islnk():
                        absolute = member.islnk() or member.linkname.startswith("/")
                        source = self.deps / member.linkname.partition("usr/")[2] if absolute else target.parent / member.linkname
                        links.append((source.resolve(), target))
        for _ in range(4):  # links to links
            for source, target in links:
                if not target.exists() and source.is_relative_to(self.deps) and source.exists():
                    target.parent.mkdir(parents=True, exist_ok=True)
                    (shutil.copytree if source.is_dir() else shutil.copyfile)(source, target)

        include, lib, ff = self.deps / "include", self.deps / "lib", self.deps / "ffmpeg"
        source = self.work / "work/stub.c"

        def stub(target, soname, functions):
            source.write_text("".join(f"void {name}(void){{}}\n" for name in functions), encoding="utf-8")
            target.parent.mkdir(parents=True, exist_ok=True)
            self.cc("-nostdlib", f"-Wl,-soname,{soname}", "-o", target, source)
        for name, (soname, functions) in STUBS.items():
            stub(lib / name, soname, functions)
        (include / "X11/extensions/Xcomposite.h").write_text(XCOMPOSITE_H, encoding="utf-8", newline="\n")
        shutil.copytree(ROOT / "third_party/SDL2/include", include / "SDL2", dirs_exist_ok=True)

        exported = {name: set() for name in FFMPEG_SONAMES}
        with tarfile.open(self.dl / LOCK["ffmpeg"]["url"].rsplit("/", 1)[1]) as tar:
            for member in tar:
                match = re.fullmatch(r"ffmpeg-[\d.]+/lib(avutil|avcodec|avformat)/(\w+\.h)", member.name)
                if match and member.isfile():
                    data = tar.extractfile(member).read()
                    target = ff / "include" / f"lib{match[1]}" / match[2]
                    target.parent.mkdir(parents=True, exist_ok=True)
                    target.write_bytes(data)
                    exported[match[1]] |= set(re.findall(r"\b(av\w+)(?=\()", data.decode("utf-8", "replace")))
        (ff / "include/libavutil/avconfig.h").write_text(
            "#ifndef AVUTIL_AVCONFIG_H\n#define AVUTIL_AVCONFIG_H\n#define AV_HAVE_BIGENDIAN 0\n"
            "#define AV_HAVE_FAST_UNALIGNED 1\n#endif\n", encoding="utf-8")
        for name, version in FFMPEG_SONAMES.items():
            stub(ff / f"lib/lib{name}.so", f"lib{name}.so.{version}", sorted(exported[name]))

        shm = self.wine / "android/android_sysvshm"
        self.cc("-std=gnu99", f"-I{shm}", "-o", lib / "libandroid-sysvshm.so", shm / "android_sysvshm.c")
        env = dict(os.environ, CARGO_TARGET_AARCH64_LINUX_ANDROID_LINKER=str(self.ndk / f"bin/aarch64-linux-android{API}-clang.cmd"))
        self.run(["cargo", "build", "--release", "--locked", "--target", "aarch64-linux-android"], cwd=self.ntsync, env=env)
        shutil.copyfile(self.ntsync / "target/aarch64-linux-android/release/libntsync_android.a", lib / "libntsync_android.a")
        for name in ("server/wineserver", "dlls/ntdll/ntdll.so"):  # make doesn't know that they contain it
            (self.b / "wine" / name).unlink(missing_ok=True)

    def tools(self):
        """winegcc, widl and the rest of Wine's own build tools, as Windows programs."""
        shutil.copyfile(self.mingw / "bin/ld.lld.exe", self.bin / "lld-link.exe")
        folder = self.b / "tools"
        folder.mkdir(exist_ok=True)
        if not (folder / "Makefile").is_file():
            self.shell(f"cd {folder.as_posix()}\n../../wine/configure --build=x86_64-w64-mingw32 --host=x86_64-w64-mingw32"
                       " CC=x86_64-w64-mingw32-clang CXX=x86_64-w64-mingw32-clang++ LDFLAGS=-Wl,--allow-multiple-definition"
                       " --without-x --without-gstreamer --without-vulkan --without-wayland --without-freetype"
                       " --enable-win64\n", self.work / "work/tools-configure.log")
        self.shell(f"cd {folder.as_posix()}\nrm -f tools/winegcc/winecpp tools/winegcc/wineg++\n"
                   f"make -j{self.args.jobs} __tooldeps__ nls/all\ncd tools\n"
                   "cp -p winegcc/winegcc.exe winegcc/wineg++.exe\ncp -p winegcc/winegcc.exe winegcc/winecpp.exe\n"
                   "mkdir -p wine\ntouch wine/wine.exe\n", self.work / "work/tools.log")

    def configure(self):
        folder, d, bin = self.b / "wine", self.deps.as_posix(), (self.ndk / "bin").as_posix()
        folder.mkdir(exist_ok=True)
        variables = {
            "CC": f"{bin}/clang.exe --target=aarch64-linux-android{API}",
            "CXX": f"{bin}/clang++.exe --target=aarch64-linux-android{API}",
            "AS": f"{bin}/clang.exe --target=aarch64-linux-android{API}", "LD": f"{bin}/ld.lld.exe",
            **{tool.upper(): f"{bin}/llvm-{tool}.exe" for tool in ("ar", "ranlib", "strip", "objcopy", "nm", "readelf")},
            "PKG_CONFIG": "false",
            # -idirafter: a few of these headers would hide the ones of bionic
            "CPPFLAGS": f"-idirafter {d}/include",
            "CFLAGS": (flags := "-g0 -O2 -DANDROID_SUPPORT_FLEXIBLE_PAGE_SIZES -Wno-declaration-after-statement"
                       " -Wno-implicit-function-declaration -Wno-int-conversion"),
            "CXXFLAGS": flags,
            "i386_CFLAGS": "-g0 -O2", "x86_64_CFLAGS": "-g0 -O2",
            # Every phone with a Vulkan 1.3 GPU has the ARMv8.1 atomics.
            "aarch64_CFLAGS": "-g0 -O2 -march=armv8.1-a", "arm64ec_CFLAGS": "-g0 -O2 -march=armv8.1-a",
            "LDFLAGS": f"-L{d}/ffmpeg/lib -L{d}/lib -Wl,-z,max-page-size=16384",
            "FREETYPE_CFLAGS": f"-I{d}/include/freetype2", "FREETYPE_LIBS": "-lfreetype",
            "PULSE_CFLAGS": f"-I{d}/include/pulse", "PULSE_LIBS": f"-L{d}/lib/pulseaudio -lpulse",
            "SDL2_CFLAGS": f"-I{d}/include/SDL2", "SDL2_LIBS": f"-L{d}/lib -lSDL2",
            "FONTCONFIG_CFLAGS": " ", "FONTCONFIG_LIBS": "-lfontconfig", "GNUTLS_CFLAGS": " ", "GNUTLS_LIBS": "-lgnutls",
            "GMP_CFLAGS": " ", "GMP_LIBS": "-lgmp", "X_CFLAGS": " ", "X_LIBS": "-landroid-sysvshm",
            "GSTREAMER_CFLAGS": f"-I{d}/include/gstreamer-1.0 -I{d}/include/glib-2.0 -I{d}/lib/glib-2.0/include"
                                f" -I{d}/lib/gstreamer-1.0/include",
            "GSTREAMER_LIBS": f"-L{d}/lib -lgstgl-1.0 -lgstapp-1.0 -lgstvideo-1.0 -lgstaudio-1.0 -lglib-2.0 -lgobject-2.0"
                              " -lgio-2.0 -lgsttag-1.0 -lgstbase-1.0 -lgstreamer-1.0",
            "FFMPEG_CFLAGS": f"-I{d}/ffmpeg/include", "FFMPEG_LIBS": f"-L{d}/ffmpeg/lib -lavutil -lavcodec -lavformat",
        }
        exports = "".join(f'export {key}="{value}"\n' for key, value in variables.items())
        self.shell(exports + f"cd {folder.as_posix()}\n../../wine/configure --no-create --build=x86_64-w64-mingw32"
                   f" --host=aarch64-linux-android{API} --prefix=/proton-vexa --bindir=/proton-vexa/bin"
                   " --libdir=/proton-vexa/lib --with-wine-tools=../tools " + " ".join(FEATURES.split()) + "\n"
                   # makedep only accepts one way to make links; they are not used
                   "sed -i 's/^LN_S = .*/LN_S = ln -s/' config.status\n"
                   # the NDK puts headers and code into one segment, which makes a 2 GB file with this -Ttext
                   "sed -i 's/^WINEPRELOADER_LDFLAGS = .*/& -Wl,--rosegment/' config.status\n./config.status\n",
                   self.work / "work/configure.log")

    def build(self):
        folder, log = self.b / "wine", self.work / "work/make.log"
        self.shell(f"cd {folder.as_posix()}\n./config.status\n", self.work / "work/makefile.log")
        # Converting the bitmap fonts needs a FreeType for Windows; take the files of the reference tree instead.
        for name in re.findall(r"^fonts/(\w+\.fon):", (folder / "Makefile").read_text(encoding="utf-8"), re.M):
            reference, target = self.args.reference / "share/wine/fonts" / name, folder / "fonts" / name
            target.parent.mkdir(exist_ok=True)
            target.write_bytes(reference.read_bytes() if reference.is_file() else b"")
        self.shell(f"cd {folder.as_posix()}\nmake -k -j{self.args.jobs}\n", log)

    def fex(self):
        cmake = newest(SDK / "cmake", "*") / "bin"
        shim = self.work / "work/pyshim/Scripts"  # FEX calls python3
        if not (shim / "python3.exe").is_file():
            self.run([sys.executable, "-m", "venv", "--without-pip", shim.parent])
            shutil.copyfile(shim / "python.exe", shim / "python3.exe")
        path = os.pathsep.join(map(str, (shim, self.mingw / "bin", cmake, os.environ["PATH"])))
        env = dict(os.environ, PATH=path)
        for name, triple, target in (("fex-ec", "arm64ec", "arm64ecfex"), ("fex-wow", "aarch64", "wow64fex")):
            folder = self.b / name
            cache = folder / "CMakeCache.txt"
            if cache.is_file() and f"CMAKE_HOME_DIRECTORY:INTERNAL={Path(self.args.fex).resolve().as_posix()}\n" not in cache.read_text(encoding="utf-8"):
                shutil.rmtree(folder)  # made for a FEX tree that was somewhere else
            if not (folder / "build.ninja").is_file():
                self.run([cmake / "cmake.exe", "-S", self.args.fex, "-B", folder, "-G", "Ninja", "-DCMAKE_BUILD_TYPE=Release",
                          f"-DCMAKE_TOOLCHAIN_FILE={(self.args.fex / 'Data/CMake/toolchain_mingw.cmake').as_posix()}",
                          f"-DMINGW_TRIPLE={triple}-w64-mingw32", "-DTUNE_CPU=none", "-DBUILD_TESTING=False",
                          "-DENABLE_ASSERTIONS=False", "-DENABLE_LTO=False"], env=env, log=self.work / f"work/{name}.log")
            self.run([cmake / "ninja.exe", "-C", folder, f"-j{self.args.jobs}", target], env=env,
                     log=self.work / f"work/{name}-build.log")

    def package(self):
        """The layout of GameNative's package: bin, lib/wine, share/wine, plus fex and manifest.json."""
        stage = self.work / "stage"
        shutil.rmtree(stage, ignore_errors=True)
        self.shell(f"cd {(self.b / 'wine').as_posix()}\n"
                   f"make -j{self.args.jobs} install-lib DESTDIR={stage.as_posix()}\n", self.work / "work/install.log")
        source, out = stage / "proton-vexa", self.output.with_name(self.output.name + ".new")
        shutil.rmtree(out, ignore_errors=True)
        unix, arm, x86 = (out / "lib/wine" / name for name in ("aarch64-unix", "aarch64-windows", "i386-windows"))
        for part in ("lib/wine", "share/wine"):
            shutil.copytree(source / part, out / part, ignore=shutil.ignore_patterns("*.a", "*.def"))
        (out / "bin").mkdir()
        shutil.copyfile(source / "bin/wineserver", out / "bin/wineserver")
        # Our own glue library; the other unix libraries come from Termux when the app is packaged.
        shutil.copyfile(self.deps / "lib/libandroid-sysvshm.so", unix / "libandroid-sysvshm.so")

        borrowed = {}
        if (self.args.reference / "lib/wine").is_dir():
            for part in ("lib/wine/aarch64-windows", "lib/wine/i386-windows"):
                for path in sorted((self.args.reference / part).glob("icu*68.dll")):
                    shutil.copyfile(path, out / part / path.name)
                    borrowed[f"{part}/{path.name}"] = sha256(path)
        else:
            print("   no reference tree: the ICU DLLs and bitmap fonts are missing")
        for path in sorted((out / "share/wine/fonts").glob("*.fon")):  # see build
            if path.stat().st_size:
                borrowed[f"share/wine/fonts/{path.name}"] = sha256(path)
            else:
                path.unlink()

        strip = self.ndk / "bin/llvm-strip.exe"
        for path in [out / "bin/wineserver", *unix.iterdir(), *arm.iterdir(), *x86.iterdir()]:
            if path.read_bytes()[:4] == b"\x7fELF" or path.read_bytes()[:2] == b"MZ":
                if path.relative_to(out).as_posix() not in borrowed and \
                        subprocess.run([strip, "--strip-all", path], capture_output=True).returncode:
                    subprocess.run([strip, "--strip-debug", path], capture_output=True)
        (out / "fex").mkdir()
        for folder, name in (("fex-ec", "libarm64ecfex.dll"), ("fex-wow", "libwow64fex.dll")):
            shutil.copyfile(self.b / folder / "Bin" / name, out / "fex" / name)
        licenses = out / "share/licenses"
        for name, files in (("wine", [self.wine / n for n in ("LICENSE", "COPYING.LIB", "AUTHORS")]),
                            ("ntsync-android", [self.ntsync / "LICENSE"]), ("FEX", [self.args.fex / "LICENSE"])):
            (licenses / name).mkdir(parents=True)
            for path in files:
                shutil.copyfile(path, licenses / name / path.name)
        for name in ("LICENSE", "COPYING.LIB"):
            shutil.copyfile(self.wine / name, out / name)

        def head(folder):
            commit = subprocess.check_output(["git", "-C", str(folder), "rev-parse", "HEAD"], text=True).strip()
            changes = subprocess.check_output(["git", "-C", str(folder), "diff", "HEAD"])
            return {"commit": commit, "changes_sha256": hashlib.sha256(changes).hexdigest() if changes else None}
        files = {p.relative_to(out).as_posix(): sha256(p) for p in sorted(out.rglob("*")) if p.is_file()}
        manifest = {
            "name": "Proton VEXA", "version": "11.0-3-vexa1", "license": "LGPL-2.1-or-later",
            "wine": LOCK["wine"], "ntsync": LOCK["ntsync"], "fex": head(self.args.fex),
            "upstream_patches": "build-scripts/build-step-arm64ec.sh of the same commit",
            "patches": {p.name: sha256(p) for p in sorted(PATCHES.glob("*.patch"))},
            "toolchain": {"ndk": self.ndk_name, "llvm_mingw": self.mingw.name},
            "not_built_from_source": borrowed, "files": files,
        }
        (out / "manifest.json").write_text(json.dumps(manifest, indent=1) + "\n", encoding="utf-8", newline="\n")
        if self.output.exists():
            if not (self.output / "manifest.json").is_file():
                fail(f"{self.output} exists and was not made by this script")
            shutil.rmtree(self.output)
        out.rename(self.output)
        shutil.rmtree(stage)
        size = sum((self.output / name).stat().st_size for name in files)
        print(f"   {self.output}: {len(files)} files, {size / 1e6:.0f} MB, {len(borrowed)} from the reference tree")


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("steps", nargs="*", help=f"any of {', '.join(STEPS)}; default: all")
    parser.add_argument("--force", action="store_true", help="repeat the steps even if they are done")
    parser.add_argument("--work", type=Path, default=DOWNLOADS / "proton-vexa-src")
    parser.add_argument("--output", type=Path, default=DOWNLOADS / "proton-vexa")
    parser.add_argument("--reference", type=Path, default=DOWNLOADS / "proton-arm64ec/pkg",
                        help="GameNative's package, for the ICU DLLs and bitmap fonts")
    parser.add_argument("--fex", type=Path, default=ROOT / "third_party/FEX")
    parser.add_argument("--ndk", type=Path)
    parser.add_argument("--llvm-mingw", type=Path)
    parser.add_argument("--jobs", type=int, default=min(10, os.cpu_count() or 4))
    args = parser.parse_args()
    for step in args.steps:
        if step not in STEPS:
            parser.error(f"unknown step {step}")
    build = Build(args)
    functions = dict(zip(STEPS, (build.fetch, build.prepare, build.dependencies, build.tools, build.configure, build.build,
                                 build.fex, build.package)))
    for step in args.steps or STEPS:
        # build, fex and package find out themselves what changed
        stamp = build.done(step)
        if step not in ("build", "fex", "package") and not args.force and stamp.is_file() and \
                stamp.read_text(encoding="utf-8") == build.inputs(step):
            continue
        print(f"== {step}", flush=True)
        start = time.time()
        functions[step]()
        stamp.write_text(build.inputs(step), encoding="utf-8")
        print(f"   {time.time() - start:.0f} s", flush=True)


if __name__ == "__main__":
    main()
