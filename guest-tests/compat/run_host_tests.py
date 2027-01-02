"""Run the portable compatibility tests on Windows using the installed MSVC toolchain."""
from pathlib import Path
import os
import subprocess

ROOT = Path(__file__).resolve().parent
OUT = ROOT.parents[1] / 'build' / 'compat-host-tests'
TESTS = (
    'unsigned_byte_attrib', 'bitmap_unpack_core', 'pixel_unpack_core', 'raster_position_core',
    'raster_position_guest', 'pixel_transfer_guest', 'interleaved_layout',
    'evaluator_state', 'evaluator_glue', 'evaluator_draw', 'selection_state',
    'legacy_lighting_state', 'legacy_lighting_guest', 'legacy_lighting_wire_abi',
    'ff_legacy_state', 'selection_draw', 'legacy_array_decode', 'stipple_core', 'present_result',
    'vma_prot_transition', 'visible_area',
)


def main():
    OUT.mkdir(parents=True, exist_ok=True)
    vswhere = Path(os.environ['ProgramFiles(x86)']) / 'Microsoft Visual Studio/Installer/vswhere.exe'
    install = subprocess.check_output([
        str(vswhere), '-latest', '-products', '*', '-requires',
        'Microsoft.VisualStudio.Component.VC.Tools.x86.x64', '-property', 'installationPath',
    ], text=True).strip()
    vcvars = Path(install) / 'VC/Auxiliary/Build/vcvars64.bat'
    shim = OUT / 'portable_env.h'
    shim.write_text('#include <cstdlib>\ninline int setenv(const char* k, const char* v, int) { return _putenv_s(k,v); }\n')
    for name in TESTS:
        exe = OUT / (name + '.exe')
        args = ['cl', '/nologo', '/EHsc', '/std:c++20', '/W3', '/D_CRT_SECURE_NO_WARNINGS',
                '/I' + str(ROOT.parents[1] / 'third_party/FEX/External/Vulkan-Headers/include'),
                '/FI' + str(shim), '/Fe:' + str(exe), '/Fo:' + str(OUT / (name + '.obj')),
                str(ROOT / (name + '_test.cpp'))]
        compile_only = name.endswith('_abi')
        if compile_only:
            args.append('/c')
        command = f'call "{vcvars}" >nul && ' + subprocess.list2cmdline(args)
        batch = OUT / 'compile.bat'
        batch.write_text('@echo off\n' + command + '\n')
        result = subprocess.run(['cmd.exe', '/d', '/c', str(batch)], capture_output=True, text=True, errors='replace')
        if result.returncode:
            raise RuntimeError(result.stdout + result.stderr)
        if not compile_only:
            subprocess.run([str(exe)], check=True)
    print(f'{len(TESTS)} portable compatibility tests passed')


if __name__ == '__main__':
    main()
