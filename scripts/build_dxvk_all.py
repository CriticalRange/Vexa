"""Build the VEXA DXVK DLLs for arm64ec, x86_64 and i386 from one source tree.

Meson is not needed. The source lists are read from the meson.build files, so a
new .cpp or shader only has to be added there. Needs llvm-mingw, ninja and
glslangValidator; all three are looked up next to this checkout or in the
Android SDK and can be given explicitly.

  python scripts/build_dxvk_all.py                       # all three, build/dxvk-<arch>
  python scripts/build_dxvk_all.py --arch arm64ec --jobs 8
  python scripts/stage_dxvk_runtime.py                   # then copy into the APK assets
"""
import argparse
import json
import os
from pathlib import Path
import re
import shutil
import subprocess
import sys
import time

ROOT = Path(__file__).resolve().parent.parent
TARGETS = {
    # DXVK takes its native ARM paths for arm64ec; the SSE flags must not be passed.
    # Every phone with a Vulkan 1.3 GPU has ARMv8.2, which gives inline LSE atomics.
    'arm64ec': ('arm64ec-w64-mingw32', ['-march=armv8.2-a'], []),
    'x86_64': ('x86_64-w64-mingw32', ['-msse', '-msse2', '-msse3', '-mfpmath=sse'], []),
    # 32-bit Windows code only keeps the stack 4-byte aligned.
    'i386': ('i686-w64-mingw32', ['-msse', '-msse2', '-msse3', '-mfpmath=sse', '-mstack-alignment=4'],
             ['-Wl,--enable-stdcall-fixup', '-Wl,--kill-at']),
}
WARNINGS = ['-Wall', '-Wextra', '-Wimplicit-fallthrough', '-Wno-missing-field-initializers',
            '-Wno-unused-parameter', '-Wno-misleading-indentation', '-Wno-cast-function-type',
            '-Wno-unused-private-field', '-Wno-microsoft-exception-spec', '-Wno-extern-c-compat',
            '-Wno-unused-const-variable', '-Wno-missing-braces']
SYSTEM_LIBS = '-lkernel32 -luser32 -lgdi32 -lwinspool -lshell32 -lole32 -loleaut32 -luuid -lcomdlg32 -ladvapi32'.split()
COMMON = ['dxvk', 'util', 'spirv', 'wsi', 'displayinfo', 'vulkan']
# dll: (source folder, source lists in its meson.build, shader lists, resource, static libs, import libs)
DLLS = {
    'dxgi': ('dxgi', ['dxgi_src'], [], 'version.rc', COMMON, []),
    'd3d11': ('d3d11', ['dxgi_common_src', 'd3d11_src', 'd3d10_src'], ['d3d11_shaders'], 'version.rc',
              ['dxbc'] + COMMON, ['-ldxgi']),
    'd3d10core': ('d3d10', ['d3d10_core_src'], [], 'version10_core.rc', [], ['-ld3d11']),
    'd3d9': ('d3d9', ['d3d9_src'], ['d3d9_shaders'], 'version.rc', ['dxso'] + COMMON, []),
    'd3d8': ('d3d8', ['d3d8_src'], [], 'version.rc', ['util', 'dxso'] + COMMON, ['-ld3d9']),
}
LIBS = {'wsi': ['wsi_src'], 'util': ['util_src'], 'spirv': ['spirv_src'], 'vulkan': ['vkcommon_src'],
        'dxvk': ['dxvk_src'], 'dxbc': ['dxbc_src'], 'dxso': ['dxso_src']}


def newest(pattern_root, pattern):
    found = sorted(pattern_root.glob(pattern)) if pattern_root.is_dir() else []
    return found[-1] if found else None


def find_tool(given, name, candidates):
    for path in [given, shutil.which(name), *candidates]:
        if path and Path(path).exists():
            return Path(path).resolve()
    raise SystemExit(f'{name} not found; pass it on the command line')


def meson_list(folder, name):
    """All quoted entries of `name = [..]` / files([..]) and `name += [..]`."""
    text = re.sub(r'#.*', '', (folder / 'meson.build').read_text(encoding='utf-8'))
    blocks = re.findall(rf'(?:^|\s){name}\s*\+?=\s*(?:files\()?\[(.*?)\]', text, re.S)
    entries = [e for block in blocks for e in re.findall(r"'([^']+)'", block)]
    if not entries:
        raise SystemExit(f'{folder}/meson.build has no list named {name}')
    missing = [e for e in entries if not (folder / e).is_file()]
    if missing:
        raise SystemExit(f'{folder}: listed but missing: {missing}')
    return entries


def write_if_changed(path, text):
    path.parent.mkdir(parents=True, exist_ok=True)
    if not path.is_file() or path.read_text(encoding='utf-8') != text:
        path.write_text(text, encoding='utf-8', newline='\n')


def generate(source, out, arch, tools, version):
    triple, arch_flags, arch_link = TARGETS[arch]
    bin_dir, glslang, _ = tools
    exe = '.exe' if os.name == 'nt' else ''

    def esc(path):
        return str(path).replace('\\', '/').replace('$', '$$').replace(' ', '$ ').replace(':', '$:')

    def quoted(path):
        return '"' + str(path).replace('\\', '/') + '"'

    compiler = bin_dir / f'{triple}-clang++{exe}'
    compiler_version = subprocess.check_output([str(compiler), '-dumpversion'], text=True).strip()
    write_if_changed(out / 'gen/version.h', f'#pragma once\n\n#define DXVK_VERSION "{version}"\n')
    write_if_changed(out / 'gen/buildenv.h',
                     f'#pragma once\n\n#define DXVK_TARGET "{arch}"\n#define DXVK_COMPILER "clang"\n'
                     f'#define DXVK_COMPILER_VERSION "{compiler_version}"\n')
    display = source / 'subprojects/libdisplay-info'
    table = out / 'gen/pnp-id-table.c'
    if not table.is_file():
        subprocess.check_call([sys.executable, str(display / 'tool/gen-search-table.py'),
                               str(display / 'pnp.ids'), str(table), 'pnp_id_table'])

    includes = ['gen', 'gen/shaders', source / 'include', source / 'include/vulkan/include',
                source / 'include/spirv/include', display / 'include']
    base = ['-O3', *arch_flags, '-DNOMINMAX', '-D_WIN32_WINNT=0xa00', '-DDXVK_WSI_WIN32', '-D_FILE_OFFSET_BITS=64']
    include_flags = ['-I' + quoted(i) for i in includes]
    cxx = ['-std=c++17', *base, *WARNINGS, *include_flags]
    c = ['-std=c11', *base, '-D_POSIX_C_SOURCE=200809L', '-Dstatic_array=static', '-w',
         '-I' + quoted(display), *include_flags]
    link = ['-Wl,-O1', '-shared', '-static', '-static-libgcc', '-static-libstdc++', '-pthread',
            '-Wl,--file-alignment=4096', '-Wl,-s', *arch_link]

    lines = [
        'ninja_required_version = 1.8.2',
        f'rule cxx\n command = {quoted(compiler)} {" ".join(cxx)} $dir -MD -MF $out.d -c $in -o $out\n depfile = $out.d\n deps = gcc\n description = {arch} $in',
        f'rule cc\n command = {quoted(bin_dir / f"{triple}-clang{exe}")} {" ".join(c)} $dir -MD -MF $out.d -c $in -o $out\n depfile = $out.d\n deps = gcc\n description = {arch} $in',
        f'rule ar\n command = {quoted(bin_dir / f"llvm-ar{exe}")} csrDT $out $in\n description = {arch} $out',
        f'rule rc\n command = {quoted(bin_dir / f"{triple}-windres{exe}")} -i $in -o $out\n description = {arch} $in',
        f'rule link\n command = {quoted(compiler)} {" ".join(link)} -o $out @$out.rsp\n rspfile = $out.rsp\n rspfile_content = $in $libs\n description = {arch} $out',
        f'rule glsl\n command = {quoted(glslang)} --quiet --target-env vulkan1.3 --vn $name --depfile $out.d '
        f'{"-I" + quoted(source / "src/dxvk/shaders")} $in -o $out\n depfile = $out.d\n deps = gcc\n description = glsl $name',
    ]
    headers = []

    def shaders(folder, names):
        for entry in names:
            name = Path(entry).stem
            target = f'gen/shaders/{name}.h'
            headers.append(target)
            lines.append(f'build {target}: glsl {esc(source / "src" / folder / entry)}\n name = {name}')

    shaders('dxvk', meson_list(source / 'src/dxvk', 'dxvk_shaders'))
    for folder, _, shader_lists, *_ in DLLS.values():
        for name in shader_lists:
            shaders(folder, meson_list(source / 'src' / folder, name))
    lines.append(f'build shaders: phony {" ".join(headers)}')

    def objects(tag, folder, names):
        result = []
        for entry in names:
            target = f'obj/{tag}/' + entry.replace('../', '').replace('/', '_') + '.o'
            rule = 'cc' if entry.endswith('.c') else 'cxx'
            path = entry if Path(entry).is_absolute() else source / folder / entry
            lines.append(f'build {target}: {rule} {esc(path)} || shaders\n dir = -I{quoted(source / folder)}')
            result.append(target)
        return result

    for name, lists in LIBS.items():
        sources = [e for item in lists for e in meson_list(source / 'src' / name, item)]
        lines.append(f'build lib/lib{name}.a: ar {" ".join(objects(name, Path("src") / name, sources))}')
    display_sources = ['cta.c', 'displayid.c', 'dmt-table.c', 'edid.c', 'gtf.c', 'info.c', 'log.c', 'memory-stream.c']
    display_objects = objects('displayinfo', 'subprojects/libdisplay-info', display_sources)
    lines.append('build obj/displayinfo/pnp-id-table.o: cc gen/pnp-id-table.c')
    lines.append(f'build lib/libdisplayinfo.a: ar {" ".join(display_objects)} obj/displayinfo/pnp-id-table.o')

    for dll, (folder, lists, _, resource, static_libs, import_libs) in DLLS.items():
        sources = [e for item in lists for e in meson_list(source / 'src' / folder, item)]
        compiled = objects(dll, Path('src') / folder, sources)
        lines.append(f'build obj/{dll}/version.o: rc {esc(source / "src" / folder / resource)}')
        archives = list(dict.fromkeys(f'lib/lib{n}.a' for n in static_libs))
        definition = esc(source / 'src' / folder / f'{dll}.def')
        libs = ' '.join(['-Wl,--start-group', *archives, *import_libs, '-lsetupapi', *SYSTEM_LIBS, '-Wl,--end-group'])
        lines.append(f'build bin/{dll}.dll: link obj/{dll}/version.o {" ".join(compiled)} {definition} | {" ".join(archives)}\n libs = {libs}')
    lines.append('default ' + ' '.join(f'bin/{d}.dll' for d in DLLS))
    write_if_changed(out / 'build.ninja', '\n'.join(lines) + '\n')
    write_if_changed(out / 'build-info.json', json.dumps({
        'architecture': arch, 'triple': triple, 'version': version, 'compiler': f'llvm-mingw clang {compiler_version}',
        'toolchain': bin_dir.parent.name, 'cxxflags': [f for f in cxx if not f.startswith('-I')],
        'ldflags': link}, indent=2) + '\n')


def main():
    sdk = Path(os.environ.get('ANDROID_HOME') or os.environ.get('ANDROID_SDK_ROOT')
               or Path(os.environ.get('LOCALAPPDATA', Path.home())) / 'Android/Sdk')
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument('--source', type=Path, default=ROOT / 'third_party/dxvk')
    parser.add_argument('--out', type=Path, default=ROOT / 'build', help='parent of the dxvk-<arch> build folders')
    parser.add_argument('--prefix', default='dxvk-', help='build folder name prefix')
    parser.add_argument('--arch', action='append', choices=list(TARGETS), help='repeat to build several; default all')
    parser.add_argument('--jobs', type=int, default=min(8, os.cpu_count() or 1))
    parser.add_argument('--version', help='DXVK version string; default v<meson version>-vexa')
    parser.add_argument('--toolchain', type=Path, help='llvm-mingw folder')
    parser.add_argument('--glslang')
    parser.add_argument('--ninja')
    args = parser.parse_args()
    source = args.source.resolve()
    toolchain = (args.toolchain or newest(ROOT.parent / 'llvm-mingw', 'llvm-mingw-*') or Path('/nonexistent')).resolve()
    exe = '.exe' if os.name == 'nt' else ''
    if not (toolchain / f'bin/arm64ec-w64-mingw32-clang++{exe}').is_file():
        raise SystemExit('llvm-mingw with arm64ec support not found; pass --toolchain')
    tools = (toolchain / 'bin',
             find_tool(args.glslang, 'glslangValidator', [sdk / f'emulator/lib64/vulkan/glslangValidator{exe}']),
             find_tool(args.ninja, 'ninja', [newest(sdk / 'cmake', f'*/bin/ninja{exe}')]))
    version = args.version or 'v' + re.search(r"version\s*:\s*'([^']+)'",
                                              (source / 'meson.build').read_text(encoding='utf-8')).group(1) + '-vexa'
    for arch in args.arch or TARGETS:
        out = args.out.resolve() / f'{args.prefix}{arch}'
        out.mkdir(parents=True, exist_ok=True)
        generate(source, out, arch, tools, version)
        started = time.time()
        subprocess.check_call([str(tools[2]), '-C', str(out), f'-j{args.jobs}'])
        # stage_dxvk_runtime.py compares this date with the source
        os.utime(out / 'build-info.json', (started, started))
        for dll in DLLS:
            print(f'{arch:8} {dll + ".dll":14} {(out / "bin" / (dll + ".dll")).stat().st_size:>9} bytes')


if __name__ == '__main__':
    main()
