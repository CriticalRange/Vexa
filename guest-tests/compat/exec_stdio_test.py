#!/usr/bin/env python3
"""Run under guest Python/FEX: exec must preserve pipes and redirects."""
import os
from pathlib import Path
import subprocess
import tempfile

result = subprocess.run(["/bin/sh", "-c", 'test "$(/bin/uname -s)" = Linux && /bin/echo PIPE_OK'], capture_output=True, text=True, check=True)
assert result.stdout == "PIPE_OK\n", repr(result.stdout)
with tempfile.TemporaryDirectory() as directory:
    output = Path(directory) / "stdout"
    errors = Path(directory) / "stderr"
    with output.open("w") as out, errors.open("w") as err:
        subprocess.run(["/bin/sh", "-c", '/bin/echo FILE_OK; /bin/ls /vexa-stdio-deliberately-missing'], stdout=out, stderr=err)
    assert output.read_text() == "FILE_OK\n"
    assert "vexa-stdio-deliberately-missing" in errors.read_text()
print("EXEC_STDIO_PASS", flush=True)
