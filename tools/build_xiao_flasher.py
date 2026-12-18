#!/usr/bin/env python3
"""Package the already-built XIAO ePaper firmware as a static Pages artifact."""
import argparse
import hashlib
import json
from pathlib import Path
import re
import shutil
import subprocess
import zipfile

FULL = "BambuHelper-xiao_epaper_75-Full.bin"
OTA = "BambuHelper-xiao_epaper_75-OTA.bin"
APP_OFFSET = 0x10000
APP_SLOT = 0x1C0000
ESP32_C3_CHIP_ID = 5


def check_images(full, ota):
    full_data, ota_data = full.read_bytes(), ota.read_bytes()
    for name, data in ((FULL, full_data), (OTA, ota_data)):
        if len(data) < 24 or data[0] != 0xE9 or int.from_bytes(data[12:14], "little") != ESP32_C3_CHIP_ID:
            raise ValueError(f"{name} is not an ESP32-C3 image")
    if len(ota_data) > APP_SLOT:
        raise ValueError("Application exceeds the 4 MB dual-OTA partition slot")
    if full_data[0x8000:0x8002] != b"\xaa\x50":
        raise ValueError("Missing partition table at 0x8000")
    if full_data[APP_OFFSET:] != ota_data:
        raise ValueError("Full image must contain the exact OTA image at 0x10000")


def git(repo, *args):
    return subprocess.check_output(["git", "-C", str(repo), *args])


def source_zip(repo, commit, libdeps, output, packages):
    # Preserve the exact checked-out sources/build files. The upstream website's
    # prebuilt TFT images and screenshots are not part of this firmware's source.
    tracked = git(repo, "ls-tree", "-r", "--name-only", "-z", commit).decode().split("\0")
    paths = [
        path for path in tracked if path
        and not path.startswith(("docs/", "img/"))
        and path != "tools/BambuHelper-CompanionTool.exe"
    ]
    if not paths:
        raise ValueError("No source files in commit")
    subprocess.run(
        ["git", "-C", str(repo), "archive", "--format=zip",
         f"--output={output}", "--prefix=project/", commit, "--", *paths],
        check=True,
    )
    libraries = sorted(p for p in libdeps.iterdir() if p.is_dir())
    for expected in ("GxEPD2", "ArduinoJson", "PubSubClient", "Adafruit BusIO", "Adafruit GFX"):
        if not any(expected.lower().replace(" ", "") in p.name.lower().replace(" ", "").replace("-", "").replace("_", "") for p in libraries):
            raise ValueError(f"Expected dependency missing from source archive: {expected}")
    with zipfile.ZipFile(output, "a", zipfile.ZIP_DEFLATED) as archive:
        for library in libraries:
            for path in sorted(library.rglob("*")):
                if path.is_file():
                    archive.write(path, "dependencies/" + path.relative_to(libdeps).as_posix())
        archive.writestr("BUILD-INFO.txt", f"""BambuHelper XIAO ePaper / exact source commit {commit}
Build from project/ with Python and PlatformIO Core 6.1.19:
  python -m pip install platformio==6.1.19
  python -m platformio run -e xiao_epaper_75

The PlatformIO configuration pins the platform and external libraries.
The dependencies/ directory contains libraries installed for this build.
For an offline library build, replace the target's lib_deps in
project/boards/xiao_epaper_75.ini with lib_extra_dirs = ../dependencies
and use the PlatformIO platform/framework/toolchain listed in packages.txt.
The build still needs those standard toolchain and framework packages.

See project/XIAO-EPAPER.md for hardware, licensing, and flashing details.
The first-flash image is assembled by project/.github/workflows/xiao-epaper.yml.
""")
        archive.write(packages, "packages.txt")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--repo", type=Path, default=Path.cwd())
    parser.add_argument("--commit", default="HEAD")
    parser.add_argument("--build-dir", type=Path, required=True)
    parser.add_argument("--libdeps", type=Path, required=True)
    parser.add_argument("--web-tools-package", type=Path, required=True)
    parser.add_argument("--packages", type=Path, required=True)
    parser.add_argument("--output", type=Path, required=True)
    args = parser.parse_args()
    repo = args.repo.resolve()
    commit = git(repo, "rev-parse", "--verify", f"{args.commit}^{{commit}}").decode().strip()
    version_file = git(repo, "show", f"{commit}:include/config.h").decode()
    match = re.search(r'^#define\s+FW_VERSION\s+"(v?\d+\.\d+\.\d+)"', version_file, re.M)
    if not match:
        raise ValueError("Could not find FW_VERSION")
    version = match.group(1)
    full, ota = args.build_dir / FULL, args.build_dir / OTA
    check_images(full, ota)

    output = args.output.resolve()
    # Never delete or overwrite an existing directory.
    output.mkdir(parents=True, exist_ok=False)
    firmware_rel = f"firmware/{commit}"
    firmware = output / firmware_rel
    firmware.mkdir(parents=True)
    for name in (FULL, OTA):
        shutil.copyfile(args.build_dir / name, firmware / name)
    manifest = {
        # Match Improv's firmware identity and version, not the flasher label.
        "name": "BambuHelper",
        "version": version,
        "new_install_prompt_erase": True,
        "new_install_improv_wait_time": 30,
        "builds": [{"chipFamily": "ESP32-C3", "parts": [{"path": FULL, "offset": 0}]}],
    }
    (firmware / "manifest.json").write_text(json.dumps(manifest, indent=2) + "\n", encoding="utf-8")

    source_zip(repo, commit, args.libdeps, firmware / "source.zip", args.packages)
    (firmware / "LICENSE").write_bytes(git(repo, "show", f"{commit}:LICENSE"))
    (firmware / "GPL-3.0.txt").write_bytes(git(repo, "show", f"{commit}:licenses/GxEPD2-GPL-3.0.txt"))
    (firmware / "SHA256SUMS.txt").write_text(
        "".join(f"{hashlib.sha256((firmware / name).read_bytes()).hexdigest()}  {name}\n"
                for name in (FULL, OTA, "source.zip", "manifest.json")),
        encoding="utf-8",
    )
    html = git(repo, "show", f"{commit}:flasher/index.html").decode()
    replacements = {"__VERSION__": version, "__COMMIT__": commit,
                    "__SHORT_COMMIT__": commit[:8], "__FIRMWARE_DIR__": firmware_rel}
    for token, value in replacements.items():
        html = html.replace(token, value)
    (output / "index.html").write_text(html, encoding="utf-8")
    for name in ("style.css", "install.js"):
        (output / name).write_bytes(git(repo, "show", f"{commit}:flasher/{name}"))
    (output / ".nojekyll").touch()

    package = args.web_tools_package
    if not (package / "dist/web/install-button.js").is_file():
        raise ValueError("ESP Web Tools package is missing its browser component")
    vendor = output / "vendor/esp-web-tools"
    shutil.copytree(package / "dist/web", vendor)
    licenses = list(package.glob("LICENSE*"))
    if not licenses:
        raise ValueError("ESP Web Tools package is missing license notice")
    for license_path in licenses + list(package.glob("NOTICE*")):
        if license_path.is_file():
            shutil.copyfile(license_path, vendor / license_path.name)

    print(f"Created XIAO ePaper site for {version}, commit {commit[:8]}: {output}")


if __name__ == "__main__":
    main()
