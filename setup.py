from __future__ import annotations

import os
from pathlib import Path

from pybind11.setup_helpers import Pybind11Extension, build_ext
from setuptools import find_packages, setup

project_root = Path(__file__).resolve().parent
include_dir = project_root / "include"
src_native = include_dir / "src" / "pyvkgame_streamline_native.cpp"
src_native_rel = src_native.relative_to(project_root).as_posix()
include_dir_rel = include_dir.relative_to(project_root).as_posix()

msvc_args: list[str] = []
if os.name == "nt":
    msvc_args = ["/MT"]

ext_modules = [
    Pybind11Extension(
        "pyvkgame_streamline_native",
        [src_native_rel],
        cxx_std=17,
        include_dirs=[include_dir_rel],
        extra_compile_args=msvc_args,
    )
]

setup(
    name="pyvkgame",
    version="0.1.0",
    description="A pygame-like API for quick game prototyping with Vulkan-oriented rendering",
    packages=find_packages(where="src"),
    package_dir={"": "src"},
    ext_modules=ext_modules,
    cmdclass={"build_ext": build_ext},
    include_package_data=True,
    zip_safe=False,
)
