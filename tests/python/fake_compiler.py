"""Stand-in for slangc / dxc in tests: checks the arguments PyVkGame passes, then compiles the
input file (which holds GLSL) with glslangValidator. It exercises the plugin plumbing, not the
real Slang/HLSL front ends."""

import json
import os
import subprocess
import sys

args = sys.argv[1:]
log = os.environ.get("FAKE_COMPILER_LOG")
if log:
    with open(log, "a") as f:
        f.write(json.dumps(args) + "\n")

if "-spirv" in args:  # dxc
    stage = {"vs": "vert", "ps": "frag", "cs": "comp"}[args[args.index("-T") + 1][:2]]
    out = args[args.index("-Fo") + 1]
    source = args[-1]
else:  # slangc
    stage = {"vertex": "vert", "fragment": "frag", "compute": "comp"}[
        args[args.index("-stage") + 1]
    ]
    out = args[args.index("-o") + 1]
    source = args[0]
defines = [a for a in args if a.startswith("-D")]
proc = subprocess.run(
    [
        "glslangValidator",
        "-V",
        "--target-env",
        "vulkan1.3",
        "-S",
        stage,
        *defines,
        source,
        "-o",
        out,
    ],
    capture_output=True,
    text=True,
)
sys.stdout.write(proc.stdout)
sys.exit(proc.returncode)
