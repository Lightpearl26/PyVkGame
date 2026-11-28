import json

import pyvkgame
from pyvkgame import info


def test_version_matches_package_metadata():
    from importlib.metadata import version

    assert pyvkgame.__version__ == version("pyvkgame").split(".dev")[0]


def test_format_version():
    packed = (1 << 22) | (3 << 12) | 250
    assert pyvkgame.format_version(packed) == "1.3.250"


def test_probe_never_raises():
    result = pyvkgame.probe_vulkan()
    if not result.loader_available:
        assert result.error
        return
    for device in result.devices:
        assert device.name
        assert device.meets_baseline() == (device.missing_baseline() == [])


def test_info_json_is_serialisable():
    data = json.loads(json.dumps(info.collect()))
    assert data["pyvkgame"] == pyvkgame.__version__
