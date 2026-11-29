"""Run every check on this machine and collect the results in one report.

    python tools/run_checks.py [--frames N] [--skip-tests] [--skip-compilers] [--skip-bench]

It writes reports/<date-time>/ (plus a .zip of it) with:
    summary.txt     pass/fail per step, plus the key numbers
    info.json/.txt  Vulkan environment (python -m pyvkgame.info)
    pytest.txt      the whole test suite, window tests included
    compilers.txt   Slang/HLSL end-to-end check (tools/check_shader_compilers.py)
    bench.txt/.png  1080p benchmark output and its last frame

On Linux, the steps that open windows run inside Xvfb when xvfb-run is available, so they
never touch the desktop session. On Windows they open real windows on the desktop.
"""

from __future__ import annotations

import argparse
import json
import os
import platform
import shutil
import subprocess
import sys
import time
import zipfile
from datetime import datetime
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent


def gui_prefix() -> tuple[list[str], dict[str, str]]:
    """Command prefix and environment for steps that open windows."""
    env = dict(os.environ, PYVKGAME_GUI_TESTS="1")
    if sys.platform.startswith("linux") and shutil.which("xvfb-run"):
        env.pop("WAYLAND_DISPLAY", None)
        env["PYVKGAME_GLFW_PLATFORM"] = "x11"
        return ["xvfb-run", "-a", "-s", "-screen 0 1920x1080x24 -noreset"], env
    return [], env


def run_step(name: str, args: list[str], log: Path, gui: bool, timeout: float) -> dict[str, object]:
    prefix, env = gui_prefix() if gui else ([], dict(os.environ))
    command = prefix + args
    print(f"[{name}] {' '.join(args)}", flush=True)
    start = time.perf_counter()
    try:
        proc = subprocess.run(
            command, cwd=ROOT, env=env, capture_output=True, text=True, encoding="utf-8",
            errors="replace", timeout=timeout,
        )  # fmt: skip
        output, code = proc.stdout + proc.stderr, proc.returncode
    except subprocess.TimeoutExpired as exc:
        output = (exc.stdout or "") + (exc.stderr or "") if isinstance(exc.stdout, str) else ""
        output += f"\n*** timed out after {timeout:.0f} s ***\n"
        code = -1
    except FileNotFoundError as exc:
        output, code = f"*** could not start: {exc} ***\n", -1
    seconds = time.perf_counter() - start
    log.write_text(f"$ {' '.join(command)}\n\n{output}", encoding="utf-8")
    status = "ok" if code == 0 else f"exit {code}"
    print(f"[{name}] {status} in {seconds:.1f} s -> {log.name}", flush=True)
    return {
        "step": name,
        "exit": code,
        "seconds": round(seconds, 1),
        "log": log.name,
        "output": output,
    }


def last_line(text: str, needle: str) -> str:
    lines = [line for line in text.splitlines() if needle in line]
    return lines[-1].strip() if lines else ""


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    parser.add_argument("--frames", type=int, default=600, help="benchmark frames (default 600)")
    parser.add_argument("--skip-tests", action="store_true")
    parser.add_argument("--skip-compilers", action="store_true")
    parser.add_argument("--skip-bench", action="store_true")
    parser.add_argument("--out", default="reports", help="parent folder of the report")
    args = parser.parse_args()

    out = ROOT / args.out / datetime.now().strftime("%Y%m%d-%H%M%S")
    out.mkdir(parents=True)
    py = sys.executable
    results: list[dict[str, object]] = []

    info = run_step("info", [py, "-m", "pyvkgame.info"], out / "info.txt", gui=False, timeout=120)
    results.append(info)
    info_json = run_step("info-json", [py, "-m", "pyvkgame.info", "--json"], out / "info.json.log",
                         gui=False, timeout=120)  # fmt: skip
    try:
        start = str(info_json["output"]).index("{")
        data = json.loads(str(info_json["output"])[start:])
        (out / "info.json").write_text(json.dumps(data, indent=2), encoding="utf-8")
        (out / "info.json.log").unlink()
    except (ValueError, json.JSONDecodeError):
        data = {}

    if not args.skip_tests:
        results.append(run_step("pytest", [py, "-m", "pytest", "-q", "-rs"], out / "pytest.txt",
                                gui=True, timeout=1800))  # fmt: skip
    if not args.skip_compilers:
        results.append(run_step("compilers", [py, "tools/check_shader_compilers.py"],
                                out / "compilers.txt", gui=True, timeout=600))  # fmt: skip
    if not args.skip_bench:
        results.append(run_step(
            "bench",
            [py, "examples/jrpg_bench.py", "--frames", str(args.frames), "--no-vsync",
             "--screenshot", str(out / "bench.png")],
            out / "bench.txt", gui=True, timeout=900,
        ))  # fmt: skip

    lines = [
        f"PyVkGame check report  {datetime.now():%Y-%m-%d %H:%M}",
        f"platform: {platform.platform()}  python {platform.python_version()}",
    ]
    for device in data.get("devices", []):
        baseline = "yes" if device.get("meets_baseline") else "NO"
        rt = "yes" if device.get("ray_tracing_pipeline") else "no"
        lines.append(
            f"GPU: {device.get('name')}  driver {device.get('driver')}  "
            f"baseline={baseline}  ray tracing={rt}"
        )
    if data:
        layer = "yes" if data.get("validation_layer") else "NO (install the Vulkan SDK)"
        lines.append(f"validation layer: {layer}")
    lines.append("")
    for r in results:
        status = "ok" if r["exit"] == 0 else f"FAILED (exit {r['exit']})"
        if r["step"] == "compilers" and r["exit"] == 2:
            status = "skipped"  # no slangc/dxc found: not a failure of PyVkGame
        detail = ""
        if r["step"] == "pytest":
            detail = last_line(str(r["output"]), " in ")
        elif r["step"] == "compilers":
            detail = last_line(str(r["output"]), "CHECK") or last_line(str(r["output"]), "compiler")
        elif r["step"] == "bench":
            detail = last_line(str(r["output"]), "FPS")
        lines.append(f"{r['step']:<10} {status:<18} {r['seconds']:>7} s  {detail}")
    summary = "\n".join(lines) + "\n"
    (out / "summary.txt").write_text(summary, encoding="utf-8")

    archive = out.with_suffix(".zip")
    with zipfile.ZipFile(archive, "w", zipfile.ZIP_DEFLATED) as z:
        for file in sorted(out.iterdir()):
            z.write(file, f"{out.name}/{file.name}")
    print("\n" + summary)
    print(f"Report: {out}\nArchive to send: {archive}")
    failed = [
        r for r in results if r["exit"] != 0 and not (r["step"] == "compilers" and r["exit"] == 2)
    ]
    return 1 if failed else 0


if __name__ == "__main__":
    sys.exit(main())
