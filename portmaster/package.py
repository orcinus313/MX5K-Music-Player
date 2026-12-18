#!/usr/bin/env python3
"""Assemble the port directory and a reproducible ZIP from a finished build."""
import argparse
import hashlib
import json
from pathlib import Path
import re
import shutil
import subprocess
import zipfile

HERE = Path(__file__).resolve().parent
FONT_SHA256 = "68a3fc98800b2a27b371f2fb79991daf3633bd89309d4ffaa6946fd587f375b5"
PORT, SCRIPT = "mx5kmusic", "MX5K Music Player.sh"


def sha256(path):
    return hashlib.sha256(path.read_bytes()).hexdigest()


def required_glibc(binaries):
    versions = set()
    for binary in binaries:
        table = subprocess.run(["readelf", "-V", "-W", binary], check=True, capture_output=True, text=True).stdout
        versions |= {tuple(map(int, v.split("."))) for v in re.findall(r"GLIBC_([0-9.]+)", table)}
    return ".".join(map(str, max(versions)))


def main():
    cli = argparse.ArgumentParser(description=__doc__)
    cli.add_argument("--stage", type=Path, required=True, help="stage directory made by build.sh")
    cli.add_argument("--assets", type=Path, required=True, help="directory with the Noto font and its notices")
    cli.add_argument("--output", type=Path, required=True, help="new directory for the port and the ZIP")
    args = cli.parse_args()
    if sha256(args.assets / "NotoSansCJKjp-Regular.otf") != FONT_SHA256:
        raise SystemExit("Unexpected font file")

    args.output.mkdir()
    tree = args.output / "tree"
    port = tree / PORT
    shutil.copytree(HERE / "port", tree)
    for name in ("mpd", "gkd-dap-ui"):
        (port / "bin").mkdir(exist_ok=True)
        shutil.copyfile(args.stage / "bin" / name, port / "bin" / name)
    shutil.copytree(args.stage / "licenses", port / "licenses", dirs_exist_ok=True)
    (port / "assets").mkdir()
    shutil.copyfile(args.assets / "NotoSansCJKjp-Regular.otf", port / "assets/NotoSansCJKjp-Regular.otf")
    shutil.copyfile(args.assets / "Noto-OFL.txt", port / "licenses/NotoSansCJK-OFL-1.1.txt")
    shutil.copyfile(args.assets / "Noto-font-notices.txt", port / "licenses/NotoSansCJK-notices.txt")
    shutil.copyfile(HERE / "sources.tsv", port / "licenses/sources.tsv")
    shutil.copyfile(HERE.parent / "LICENSE", port / "licenses/MX5K-Music-Player-MIT.txt")

    manifest = json.loads((tree / "port.json").read_text())
    manifest["attr"]["min_glibc"] = required_glibc((port / "bin").iterdir())
    (tree / "port.json").write_text(json.dumps(manifest, indent=2, ensure_ascii=False) + "\n")
    # PortMaster installs the ZIP's port directory, so its metadata lives there as well.
    for name in ("port.json", "README.md", "README.en.md", "gameinfo.xml", "screenshot.png"):
        if (tree / name).exists():
            shutil.move(tree / name, port / name)
    assert set(manifest["items"]) == {p.name for p in tree.iterdir()} == {SCRIPT, PORT}

    target = args.output / manifest["name"]
    with zipfile.ZipFile(target, "x", zipfile.ZIP_DEFLATED, compresslevel=9) as archive:
        for path in sorted(p for p in tree.rglob("*") if not p.is_dir()):
            assert not path.is_symlink(), path
            executable = path.name == SCRIPT or path.parent.name == "bin"
            path.chmod(0o755 if executable else 0o644)
            info = zipfile.ZipInfo(path.relative_to(tree).as_posix(), (2026, 1, 1, 0, 0, 0))
            info.external_attr = (0o100755 if executable else 0o100644) << 16
            info.compress_type = zipfile.ZIP_DEFLATED
            archive.writestr(info, path.read_bytes())
    print(f"{sha256(target)}  {target.name}  {target.stat().st_size} bytes  min_glibc={manifest['attr']['min_glibc']}")


if __name__ == "__main__":
    main()
