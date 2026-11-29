#!/usr/bin/env bash
# Run the full pytest suite, including tests that open windows.
# On Linux the windows live in a private Xvfb server, so the desktop session is never touched.
# -noreset: without it Xvfb resets when the last client disconnects, and a window created
# right after (the next test) can fail with "Failed to open display".
set -euo pipefail
cd "$(dirname "$0")/.."
PYTHON="${PYTHON:-.venv/bin/python}"
export PYVKGAME_GUI_TESTS=1
if [[ "$(uname -s)" == "Linux" ]]; then
    command -v xvfb-run >/dev/null || { echo "xvfb-run not found (apt install xvfb)" >&2; exit 1; }
    exec env -u WAYLAND_DISPLAY PYVKGAME_GLFW_PLATFORM=x11 \
        xvfb-run -a -s "-screen 0 1920x1080x24 -noreset" "$PYTHON" -m pytest "$@"
else
    exec "$PYTHON" -m pytest "$@"
fi
