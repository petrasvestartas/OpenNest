"""Builds the plug-in and its test program and runs it, without Rhino. Exit code 0 = passed.

python tools/plugin_test/plugin_test.py NFP_NEST NEST_PHYSICS NEST_CONSTRUCTIVE            the three built libraries
python tools/plugin_test/plugin_test.py NFP_NEST NEST_PHYSICS NEST_CONSTRUCTIVE --write    writes compat.txt from the present state
--quick instead leaves out the test with more than 100 sheets
"""

import os
import shutil
import subprocess
import sys
from pathlib import Path

HERE = Path(__file__).resolve().parent
sys.path.insert(0, str(HERE.parent / "api_test"))
from api_test import dotnet  # noqa: E402
from api_test import output  # noqa: E402

libraries = [Path(a).resolve() for a in sys.argv[1:4]]
net = dotnet()
build = [net, "build", "-c", "Release", "-m:1", "-nodeReuse:false", "-p:UseSharedCompilation=false"]
output([*build, HERE / "plugin_test.csproj", f"-p:NfpNest={libraries[0]}"])
folder = HERE / "bin" / "Release" / "net8.0"
shutil.copy(HERE / "forms" / "bin" / "Release" / "net8.0" / "System.Windows.Forms.dll", folder)

for library in libraries:
    shutil.copy(library, folder / "plugin")

output(
    [
        os.environ.get("CC") or "cc",
        "-shared",
        "-fPIC",
        HERE / "rhino_stub.c",
        "-o",
        folder / "rhcommon_c.so",
        "-lm",
    ]
)
run = subprocess.run(
    [net, str(folder / "plugin_test.dll"), *sys.argv[4:]], cwd=HERE.parent.parent, timeout=600
)
sys.exit(run.returncode)
