# SPDX-License-Identifier: GPL-3.0-only
# Copyright (C) 2026 Valentin Radu
"""Build nbt_remote (iDrive in the browser, docs/REMOTE.md) alone and put its web files behind it: one file for the car.

  python scripts/build_remote.py                      compile it (QNX SDP 6.5.0, as build_all.py), build/nbt_remote
  python scripts/build_remote.py --program P --out F  only the packing, for a program build_all.py has compiled

The end of the file is the pack, its size (8 hex digits) and "NBTPACK1"; the pack is "<path>\\n<size>\\n<data>" for each
file. nbt_remote writes them next to itself (nbt-remote/) when it starts. In it: src/remote/wwwroot, src/remote/lang
and static/logo.png, the car's icon of CarPlay, local/carplay.oem-icon.png (local/ is
not committed; none: no logo). In a second worktree without local/, the main one's is used.
"""
import argparse
import datetime
import os
import subprocess
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
SOURCE = ROOT / "src/remote"


def git(*args):
    return subprocess.run(["git", *args], cwd=ROOT, stdout=subprocess.PIPE, check=True).stdout.decode().strip()


def local():
    if (ROOT / "local").is_dir():
        return ROOT / "local"
    return (ROOT / git("rev-parse", "--git-common-dir")).resolve().parent / "local"


def version_header():
    """version_info.h, for the Information page."""
    commit = git("rev-parse", "--short=8", "HEAD") + ("+DIRTY" if git("status", "--porcelain") else "")
    now = datetime.datetime.now(datetime.timezone.utc).strftime("%Y-%m-%d %H:%M UTC")
    return "".join('#define %s "%s"\n' % item for item in (
        ("NBT_COMMIT", commit), ("NBT_COMMIT_DATE", git("log", "-1", "--format=%cs")), ("NBT_COMPILED_ON", now)))


def pack():
    files = {}
    for folder in ("wwwroot", "lang"):
        for path in sorted((SOURCE / folder).rglob("*")):
            if path.is_file():
                data = path.read_bytes()
                if path.suffix in (".html", ".js", ".css", ".json", ".txt"):
                    data = data.replace(b"\r\n", b"\n")
                files[path.relative_to(SOURCE).as_posix()] = data
    logo = local() / "carplay.oem-icon.png"
    if logo.is_file():
        files["wwwroot/static/logo.png"] = logo.read_bytes()
    else:
        print("no logo:", logo, "is missing")
    return b"".join(b"%s\n%d\n" % (name.encode(), len(data)) + data for name, data in files.items()), len(files)


def compile_alone(out):
    sys.path.insert(0, str(ROOT / "scripts"))
    import build_qnx
    if not build_qnx.toolchain_ok():
        os.environ[build_qnx.SDP_VARIABLE] = str(local() / "QNX650")
        os.environ[build_qnx.CONFIGURATION_VARIABLE] = str(local() / "qnxconfig")
    build_qnx.use_toolchain()
    header = out.parent / "nbt_remote.include/version_info.h"
    header.parent.mkdir(exist_ok=True)
    header.write_text(version_header(), encoding="ascii", newline="\n")
    # https: Mbed TLS as the last build_all.py built it (none: http only)
    built = sorted(ROOT.glob("build/qnx-build-*/work/mbedtls-3.6.7/library/libmbedcrypto.a"))
    tlsinc, tlslibs = [], []
    if built:
        top = built[-1].parent.parent
        tlsinc = ["-I" + (top / "include").as_posix()]
        tlslibs = [(top / "library" / n).as_posix() for n in ("libmbedtls.a", "libmbedx509.a", "libmbedcrypto.a")]
    else:
        print("no Mbed TLS of a build_all.py build: http only")
    subprocess.run(build_qnx.remote_command(build_qnx.tool("qcc"), out.as_posix(), header.parent.as_posix(), tlsinc, tlslibs), cwd=SOURCE, check=True)


def main():
    parser = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    parser.add_argument("--program", type=Path)
    parser.add_argument("--out", type=Path, default=ROOT / "build/nbt_remote")
    args = parser.parse_args()
    args.out.parent.mkdir(parents=True, exist_ok=True)
    program = args.program
    if not program:
        program = args.out.with_name("nbt_remote.program")
        compile_alone(program.resolve())
    data, count = pack()
    args.out.write_bytes(program.read_bytes() + data + b"%08x" % len(data) + b"NBTPACK1")
    print("%s: %d bytes, %d web files in it" % (args.out, args.out.stat().st_size, count))


if __name__ == "__main__":
    main()
