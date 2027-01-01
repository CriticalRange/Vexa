"""Check on the computer that the geometry shader rewrite gives valid modules and leaves others alone.

python spirv_test.py [NDK folder]; needs clang++ or another C++20 compiler in CXX.
"""
import os
from pathlib import Path
import subprocess
import sys
import tempfile

import build


def main():
    tools = build.tools(sys.argv[1] if len(sys.argv) > 1 else None)
    array = (build.HERE / "array.geom.spvasm").read_text()
    copied = array.replace("%p1 = OpAccessChain %in_vec4 %in_position", "%copy = OpCopyObject %in_array %in_position\n         %p1 = OpAccessChain %in_vec4 %copy")
    cases = [("indexed", array, True), ("loaded whole", (build.HERE / "whole.geom.spvasm").read_text(), True), ("used in a way the rewrite does not know", copied, False)]
    with tempfile.TemporaryDirectory() as folder:
        out = Path(folder)
        program = out / "rewrite.exe"
        subprocess.run([os.environ.get("CXX", "clang++"), "-std=c++20", "-O1", "-Wall", "-D_CRT_SECURE_NO_WARNINGS", build.HERE / "spirv_test.cpp", "-o", program], check=True)

        def check(name, module, expected):
            changed = out / "changed"
            changed.unlink(missing_ok=True)
            code = subprocess.run([program, module, changed]).returncode
            assert code == (0 if expected else 1), f"{name}: exit code {code}"
            if expected:
                subprocess.run([tools / "spirv-val", "--target-env", "vulkan1.1", changed], check=True)
                text = subprocess.run([tools / "spirv-dis", changed], check=True, capture_output=True, text=True).stdout
                assert "0 BuiltIn Position" in text and "OpDecorate %in_position" not in text, text
                assert subprocess.run([program, changed, out / "again"]).returncode == 1, f"{name}: changed twice"
            print("ok", name)

        for name, text, expected in cases:
            (out / "in.spvasm").write_text(text)
            subprocess.run([tools / "spirv-as", "--target-env", "vulkan1.1", out / "in.spvasm", "-o", out / "in"], check=True)
            subprocess.run([tools / "spirv-val", "--target-env", "vulkan1.1", out / "in"], check=True)
            check(name, out / "in", expected)
        for source in ("block.geom", "full.vert", "color.frag"):
            subprocess.run([tools / "glslc", build.HERE / source, "-o", out / "in"], check=True)
            check(source, out / "in", False)


if __name__ == "__main__":
    main()
