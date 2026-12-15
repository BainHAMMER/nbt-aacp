"""FreeBSD's rtwn(4) headers for nbt_wifi (src/wifi), taken by build_all.py into the work folder.

SPDX-License-Identifier: GPL-3.0-only
Copyright (C) 2026 Valentin Radu

  FreeBSD sys/dev/rtwn (BSD-2-Clause, https://github.com/freebsd/freebsd-src, main at commit c87fbaa73f68): the
  RTL8821AU's register, descriptor, firmware and ROM headers. The port itself (src/wifi/rtwn/rtwn_r21au.c,
  rtwn_port.h) is in this repository; the headers are not.

Cloned once into local/freebsd-src-<commit> (only sys/dev/rtwn, without file contents until checked out, without CR LF
conversion) and must be at the expected commit, unmodified. The headers go into the work folder as src/wifi/rtwn/<name>
after patches/freebsd-rtwn-headers.patch: their includes as the flat folder has them, and in five of them the parts that
need FreeBSD's kernel and net80211 (function prototypes, net80211 members, the rate table) left out.
"""
import shutil
import subprocess
import tempfile
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
URL = "https://github.com/freebsd/freebsd-src.git"
COMMIT = "c87fbaa73f684022d4b0f3cce09442ff9634bf1b"
SPARSE = "sys/dev/rtwn"
PATCH = ROOT / "patches" / "freebsd-rtwn-headers.patch"
HEADERS = [
    "sys/dev/rtwn/if_rtwn_fw.h", "sys/dev/rtwn/if_rtwn_ridx.h", "sys/dev/rtwn/if_rtwnreg.h",
    "sys/dev/rtwn/rtl8812a/r12a.h", "sys/dev/rtwn/rtl8812a/r12a_fw_cmd.h", "sys/dev/rtwn/rtl8812a/r12a_reg.h",
    "sys/dev/rtwn/rtl8812a/r12a_rom_defs.h", "sys/dev/rtwn/rtl8812a/r12a_rom_image.h",
    "sys/dev/rtwn/rtl8812a/r12a_rx_desc.h", "sys/dev/rtwn/rtl8812a/r12a_tx_desc.h", "sys/dev/rtwn/rtl8812a/r12a_var.h",
    "sys/dev/rtwn/rtl8812a/usb/r12au_reg.h", "sys/dev/rtwn/rtl8812a/usb/r12au_tx_desc.h",
    "sys/dev/rtwn/rtl8821a/r21a.h", "sys/dev/rtwn/rtl8821a/r21a_priv.h", "sys/dev/rtwn/rtl8821a/r21a_reg.h",
    "sys/dev/rtwn/rtl8821a/usb/r21au_reg.h",
    "sys/dev/rtwn/rtl8188e/r88e_fw_cmd.h", "sys/dev/rtwn/rtl8188e/r88e_reg.h", "sys/dev/rtwn/rtl8188e/usb/r88eu_reg.h",
    "sys/dev/rtwn/rtl8192c/r92c_fw_cmd.h", "sys/dev/rtwn/rtl8192c/r92c_reg.h", "sys/dev/rtwn/rtl8192c/r92c_rom_defs.h",
    "sys/dev/rtwn/rtl8192c/r92c_rx_desc.h", "sys/dev/rtwn/rtl8192c/usb/r92cu_reg.h",
]


def git(path, *args):
    return subprocess.run(["git", "-C", str(path), *args], stdout=subprocess.PIPE, check=True).stdout.decode().strip()


def checkout():
    path = ROOT / "local" / ("freebsd-src-" + COMMIT[:12])
    if not (path / ".git").exists():
        print("cloning FreeBSD", SPARSE, "at", COMMIT[:12], "into", path, flush=True)
        path.mkdir(parents=True, exist_ok=True)
        for args in (["init", "-q"], ["config", "core.autocrlf", "false"], ["config", "advice.detachedHead", "false"],
                     ["remote", "add", "origin", URL], ["sparse-checkout", "set", "--no-cone", "/" + SPARSE + "/"],
                     ["fetch", "-q", "--depth", "1", "--filter=blob:none", "origin", COMMIT],
                     ["checkout", "-q", "FETCH_HEAD"]):
            subprocess.run(["git", "-C", str(path), *args], check=True)
    if git(path, "rev-parse", "HEAD") != COMMIT:
        raise SystemExit("%s must be at FreeBSD commit %s" % (path, COMMIT))
    if git(path, "status", "--porcelain"):
        raise SystemExit("%s has local changes" % path)
    return path


def add_wifi_deps(archive):
    path = checkout()
    with tempfile.TemporaryDirectory() as tmp:
        work = Path(tmp)
        for name in HEADERS:
            target = work / name
            target.parent.mkdir(parents=True, exist_ok=True)
            shutil.copyfile(path / name, target)
        subprocess.run(["git", "-c", "core.autocrlf=false", "apply", "--whitespace=nowarn", str(PATCH)], cwd=work,
                       check=True)
        print("applied", PATCH.name)
        for name in HEADERS:
            archive.add("src/wifi/rtwn/" + Path(name).name, (work / name).read_bytes())
