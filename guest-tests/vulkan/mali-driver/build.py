"""Build the Mali driver test for the phone:  python build.py <output file> [NDK folder]"""
import os
from pathlib import Path
import subprocess
import sys
import tempfile

HERE = Path(__file__).resolve().parent
HEADERS = HERE.parents[2] / "third_party/FEX/External/Vulkan-Headers/include"


def words(path):
    data = path.read_bytes()
    return ",".join(hex(int.from_bytes(data[i:i + 4], "little")) for i in range(0, len(data), 4))


def find_ndk(path=None):
    sdk = Path(os.environ.get("ANDROID_HOME") or Path(os.environ["LOCALAPPDATA"]) / "Android/Sdk")
    return Path(path) if path else max((sdk / "ndk").iterdir(), key=lambda p: [int(n) for n in p.name.split(".")])


def tools(path=None):
    return next((find_ndk(path) / "shader-tools").iterdir())


def main():
    ndk = find_ndk(sys.argv[2] if len(sys.argv) > 2 else None)
    tools = next((ndk / "shader-tools").iterdir())
    clang = next((ndk / "toolchains/llvm/prebuilt").iterdir()) / "bin/clang++"
    with tempfile.TemporaryDirectory() as temporary:
        out, text = Path(temporary), ["#pragma once", "#include <cstdint>", "#include <vector>"]
        for source in sorted([*HERE.glob("*.vert"), *HERE.glob("*.frag"), *HERE.glob("*.geom"), *HERE.glob("*.spvasm")]):
            name = source.name.removesuffix(".spvasm").replace(".", "_")
            binary = out / name
            if source.suffix == ".spvasm":
                subprocess.run([tools / "spirv-as", "--target-env", "vulkan1.1", source, "-o", binary], check=True)
            elif source.name == "tile.frag":  # the NDK's tools do not know GL_EXT_shader_tile_image, the emulator's do
                glslang = ndk.parents[1] / "emulator/lib64/vulkan" / ("glslangValidator" + (".exe" if os.name == "nt" else ""))
                subprocess.run([glslang, "--quiet", "--target-env", "vulkan1.3", source, "-o", binary], check=True)
                text.append(f"static const std::vector<uint32_t> {name}{{{words(binary)}}};")
                continue
            else:
                subprocess.run([tools / "glslc", "-O", source, "-o", binary], check=True)
            subprocess.run([tools / "spirv-val", "--target-env", "vulkan1.1", binary], check=True)
            text.append(f"static const std::vector<uint32_t> {name}{{{words(binary)}}};")
        (out / "shaders.h").write_text("\n".join(text) + "\n")
        subprocess.run([clang, "--target=aarch64-linux-android30", "-std=c++20", "-O1", "-Wall", "-static-libstdc++", f"-I{out}",
                        f"-I{HEADERS}", HERE / "test.cpp", "-o", sys.argv[1], "-ldl"], check=True)


if __name__ == "__main__":
    main()
