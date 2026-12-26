#!/usr/bin/env python3
"""Make the folder for the PortMaster repository, and the ZIP for testing on devices.

The ZIP has the layout that PortMaster installs: the metadata lies in the port directory.
usage: package.py <stage-directory> <assets-directory> <new-output-directory>
"""
import hashlib
import json
from pathlib import Path
import re
import shutil
import sys
import zipfile

HERE = Path(__file__).resolve().parent
FONT_SHA256 = "68a3fc98800b2a27b371f2fb79991daf3633bd89309d4ffaa6946fd587f375b5"
NAME, SCRIPT = "mx5kplayer", "MX5K Player.sh"


def main(stage, assets, output):
    font = assets / "NotoSansCJKjp-Regular.otf"
    if hashlib.sha256(font.read_bytes()).hexdigest() != FONT_SHA256:
        raise SystemExit("Unexpected font file")
    manifest = json.loads((HERE / "port/port.json").read_text())
    needed = re.search(r"^GLIBC_(\S+)", (stage / "elf.txt").read_text(), re.M).group(1)
    if manifest["attr"]["min_glibc"] != needed:
        raise SystemExit(f"port.json: min_glibc must be {needed}")

    output.mkdir(parents=True)
    tree = output / NAME
    shutil.copytree(HERE / "port", tree)
    port = tree / NAME
    (port / "assets").mkdir(parents=True)
    (port / "licenses").mkdir()
    shutil.copyfile(stage / "mx5kplayer.aarch64", port / "mx5kplayer.aarch64")
    shutil.copyfile(font, port / "assets" / font.name)
    shutil.copyfile(stage / "licenses/LICENSE.ffmpeg.txt", port / "licenses/LICENSE.ffmpeg.txt")
    shutil.copyfile(HERE.parent / "LICENSE", port / "licenses/LICENSE.mx5kplayer.txt")
    shutil.copyfile(assets / "Noto-OFL.txt", port / "licenses/LICENSE.notosanscjk.txt")
    for path in tree.rglob("*"):
        assert not path.is_symlink(), path
        if path.is_file():
            path.chmod(0o644)
            assert path.suffix not in (".sh", ".md", ".json", ".xml") or b"\r" not in path.read_bytes(), path
    if not (tree / "screenshot.png").exists():
        print("Missing: screenshot.png, taken on a device")

    target = output / manifest["name"]
    with zipfile.ZipFile(target, "x", zipfile.ZIP_DEFLATED, compresslevel=9) as archive:
        for path in sorted(p for p in tree.rglob("*") if p.is_file()):
            place = path.relative_to(tree)
            if len(place.parts) == 1 and place.name != SCRIPT:
                place = Path(NAME, "mx5kplayer.md" if place.name == "README.md" else place.name)
            info = zipfile.ZipInfo(place.as_posix(), (2026, 1, 1, 0, 0, 0))
            info.external_attr = 0o100644 << 16
            info.compress_type = zipfile.ZIP_DEFLATED
            archive.writestr(info, path.read_bytes())
    print(f"{hashlib.sha256(target.read_bytes()).hexdigest()}  {target}  {target.stat().st_size} bytes")


if __name__ == "__main__":
    if len(sys.argv) != 4:
        raise SystemExit(__doc__)
    main(*map(Path, sys.argv[1:]))
