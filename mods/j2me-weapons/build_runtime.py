"""Build and preverify retail v481 weapon-extension classes from a local game archive."""

import argparse
import os
from pathlib import Path
import shutil
import subprocess
import sys
import tempfile


SOURCES = Path(__file__).resolve().parent
DEFAULT_JDK8 = Path(r"C:\Program Files\Java\jdk1.8.0_231")
DEFAULT_JDK6 = Path(r"C:\Program Files\Java\jdk1.6.0_23")
DEFAULT_SDK = Path(r"C:\Java_ME_platform_SDK_3.0")
EXPECTED = {
    "a.class", "e.class", "l.class", "p.class", "q.class", "r.class", "s.class", "u.class", "v.class",
    "OeExtraWeapons.class", "OeExtraWeaponPresentation.class",
}


def build(archive, output, jdk8, jdk6, sdk):
    boot = os.pathsep.join(str(sdk / "lib" / name) for name in ("cldc_1.0.jar", "midp_2.0.jar"))
    with tempfile.TemporaryDirectory(prefix="oe-weapon-runtime-") as temporary:
        scratch = Path(temporary)
        patcher = scratch / "patcher"
        compiled = scratch / "compiled"
        verified = scratch / "verified"
        for directory in (patcher, compiled, verified):
            directory.mkdir()
        subprocess.run([
            str(jdk8 / "bin" / "javac.exe"), "-XDignore.symbol.file", "-d", str(patcher),
            str(SOURCES / "PatchWeaponClasses.java"), str(SOURCES / "ExtraWeaponPresentation.java"),
        ], check=True)
        subprocess.run([
            str(jdk8 / "bin" / "java.exe"), "-cp", str(patcher), "PatchWeaponClasses", str(archive), str(compiled),
        ], check=True)
        subprocess.run([
            str(jdk6 / "bin" / "javac.exe"), "-g:none", "-source", "1.3", "-target", "1.1",
            "-bootclasspath", boot, "-d", str(compiled), str(SOURCES / "OeExtraWeapons.java"),
            str(SOURCES / "OeExtraWeaponPresentation.java"),
        ], check=True)
        classpath = os.pathsep.join((str(compiled), boot, str(archive)))
        subprocess.run([
            str(sdk / "bin" / "preverify.exe"), "-cldc", "-classpath", classpath,
            "-d", str(verified), str(compiled),
        ], check=True)
        actual = {file.name for file in verified.glob("*.class")}
        if actual != EXPECTED:
            raise RuntimeError(f"Unexpected class set from the SDK: {sorted(actual ^ EXPECTED)}")
        output.mkdir(parents=True, exist_ok=True)
        for name in sorted(EXPECTED):
            shutil.copyfile(verified / name, output / name)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("archive", type=Path)
    parser.add_argument("output", type=Path)
    parser.add_argument("--jdk8", type=Path, default=DEFAULT_JDK8)
    parser.add_argument("--jdk6", type=Path, default=DEFAULT_JDK6)
    parser.add_argument("--sdk", type=Path, default=DEFAULT_SDK)
    args = parser.parse_args()
    try:
        build(args.archive.resolve(), args.output.resolve(), args.jdk8, args.jdk6, args.sdk)
    except (OSError, RuntimeError, subprocess.CalledProcessError) as error:
        parser.exit(1, f"Weapon runtime build failed: {error}\n")


if __name__ == "__main__":
    sys.exit(main())
