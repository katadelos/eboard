"""Build the Qt plugin inside platform-specific Python wheels."""

import os
import shutil
import subprocess
import sys
from pathlib import Path

from setuptools import Extension, setup
from setuptools.command.build_ext import build_ext


class BuildEBoard(build_ext):
    def get_ext_filename(self, name):
        suffix = ".dylib" if sys.platform == "darwin" else ".so"
        return os.path.join(*name.split(".")) + suffix

    def build_extension(self, ext):
        build = Path(self.build_temp).resolve()
        build.mkdir(parents=True, exist_ok=True)
        project = Path(__file__).resolve().with_name("eboard.pro")
        subprocess.run([os.environ.get("QMAKE", "qmake"), project], cwd=build, check=True)
        subprocess.run(["make", "-j4"], cwd=build, check=True)
        library = Path(self.get_ext_fullpath(ext.name))
        library.parent.mkdir(parents=True, exist_ok=True)
        shutil.copy2(build / library.name, library)
        if sys.platform == "darwin":
            # Load PyQt's frameworks, even when qmake links Homebrew's absolute paths.
            changes = []
            for line in subprocess.check_output(["otool", "-L", library], text=True).splitlines()[1:]:
                path = line.strip().split(" (", 1)[0]
                if ".framework/Versions/5/Qt" in path and path.startswith("/"):
                    changes.extend(["-change", path, "@rpath/" + "/".join(path.split("/")[-4:])])
            subprocess.run(["install_name_tool", *changes, "-add_rpath",
                            "@loader_path/../PyQt5/Qt5/lib", library], check=True)
            subprocess.run(["codesign", "-f", "-s", "-", library], check=True)


setup(ext_modules=[Extension("eboard.libeboard", [])], cmdclass={"build_ext": BuildEBoard})
