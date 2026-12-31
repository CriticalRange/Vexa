"""Build the small Win32 Epic parent-process compatibility helper with MSVC."""
from pathlib import Path
import json
import hashlib
import os
import subprocess

ROOT = Path(__file__).resolve().parents[1]


def main():
    source = ROOT / 'guest-tests/compat/epic_parent.c'
    output = ROOT / 'build/epic-parent'
    output.mkdir(parents=True, exist_ok=True)
    vswhere = Path(os.environ['ProgramFiles(x86)']) / 'Microsoft Visual Studio/Installer/vswhere.exe'
    install = subprocess.check_output([str(vswhere), '-latest', '-products', '*', '-requires',
        'Microsoft.VisualStudio.Component.VC.Tools.x86.x64', '-property', 'installationPath'], text=True).strip()
    vcvars = Path(install) / 'VC/Auxiliary/Build/vcvars64.bat'
    executable = output / 'EpicGamesLauncher.exe'
    args = ['cl', '/nologo', '/W4', '/WX', '/O2', '/MT', '/Fe:' + str(executable),
            '/Fo:' + str(output / 'epic_parent.obj'), str(source), '/link', '/SUBSYSTEM:WINDOWS']
    batch = output / 'build.bat'
    batch.write_text('@echo off\ncall "' + str(vcvars) + '" >nul\n' + subprocess.list2cmdline(args) + '\n')
    subprocess.run(['cmd.exe', '/d', '/c', str(batch)], check=True)
    (output / 'provenance.json').write_text(json.dumps({
        'source': source.relative_to(ROOT).as_posix(),
        'sourceSha256': hashlib.sha256(source.read_bytes()).hexdigest(),
        'sha256': hashlib.sha256(executable.read_bytes()).hexdigest(),
        'purpose': 'Parent process only; no auth or entitlement implementation; no argument logging',
    }, indent=2) + '\n', encoding='utf-8', newline='\n')
    print(executable)


if __name__ == '__main__':
    main()
