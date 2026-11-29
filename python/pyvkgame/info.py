"""Print a report of the Vulkan environment.

Usage:
    python -m pyvkgame.info          # human-readable report
    python -m pyvkgame.info --json   # machine-readable, to paste in bug reports
"""

from __future__ import annotations

import argparse
import json
import platform
import sys

from . import __version__, build_type, format_version, probe_vulkan
from ._core import DeviceInfo

_FIELDS = (
    "dynamic_rendering",
    "synchronization2",
    "descriptor_indexing",
    "buffer_device_address",
    "timeline_semaphore",
    "ray_tracing_pipeline",
    "acceleration_structure",
    "ray_query",
)


def _device_dict(device: DeviceInfo) -> dict[str, object]:
    data: dict[str, object] = {
        "name": device.name,
        "type": device.type,
        "vendor_id": f"0x{device.vendor_id:04x}",
        "device_id": f"0x{device.device_id:04x}",
        "api_version": format_version(device.api_version),
        "driver": f"{device.driver_name} {device.driver_info}".strip(),
        "meets_baseline": device.meets_baseline(),
        "missing_baseline": device.missing_baseline(),
    }
    data.update({field: getattr(device, field) for field in _FIELDS})
    return data


def collect() -> dict[str, object]:
    result = probe_vulkan()
    return {
        "pyvkgame": __version__,
        "build_type": build_type(),
        "python": sys.version.split()[0],
        "platform": platform.platform(),
        "loader_available": result.loader_available,
        "instance_version": format_version(result.instance_version)
        if result.loader_available
        else None,
        "validation_layer": result.validation_layer_available,
        "error": result.error or None,
        "devices": [_device_dict(d) for d in result.devices],
    }


def _mark(value: object) -> str:
    return "yes" if value else "no"


def main(argv: list[str] | None = None) -> int:
    parser = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    parser.add_argument("--json", action="store_true", help="print JSON instead of text")
    args = parser.parse_args(argv)

    report = collect()
    if args.json:
        print(json.dumps(report, indent=2))
        return 0 if report["loader_available"] else 1

    print(f"PyVkGame {report['pyvkgame']} ({report['build_type']}) — Python {report['python']}")
    print(f"Platform: {report['platform']}")
    if not report["loader_available"]:
        print(f"Vulkan: unavailable — {report['error']}")
        return 1
    print(f"Vulkan instance: {report['instance_version']}")
    print(f"Validation layer: {_mark(report['validation_layer'])}")
    if report["error"]:
        print(f"Error: {report['error']}")
    devices = report["devices"]
    assert isinstance(devices, list)
    if not devices:
        print("No physical devices found.")
    for index, dev in enumerate(devices):
        print(f"\n[{index}] {dev['name']} ({dev['type']}, Vulkan {dev['api_version']})")
        print(f"    driver: {dev['driver']}")
        for field in _FIELDS:
            print(f"    {field:<24} {_mark(dev[field])}")
        if dev["meets_baseline"]:
            print("    => meets the PyVkGame baseline")
        else:
            print(f"    => MISSING: {', '.join(dev['missing_baseline'])}")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
