"""The private files of the build in local/ (not committed), all required:

  QNX650/                        the QNX SDP 6.5.0 toolchain, unless it is installed in C:\\QNX650 (or NBT_QNX650)
  qnxconfig/                     its license (license/ in it), unless it is installed in C:\\Program Files (x86)\\QNX
                                 Software Systems (or QNX_CONFIGURATION)
  hmi-libs/libAppFramework.A.so  from the NBT's HMI library folder
  hmi-libs/libCoreFramework.A.so
  pem/cert.pem, pem/key.pem, pem/ca.pem   Android Auto TLS identity for the payload
  password.txt                   the car's SSH password (first line, usually ts&SK412), for --install
  wifi/rtl8821aufw.bin           Realtek's RTL8821AU firmware for nbt_wifi (local wireless mode), unmodified, with
  wifi/rtl8821aufw.bin.licence.txt  its licence text next to it (docs/WIRELESS-LOCAL-WIFI.md); checked: size and SHA-256

Optional: wifi/rtw8822b_fw.bin with wifi/rtw8822b_fw.bin.licence.txt, the RTL8812BU's firmware (TP-Link Archer T3U),
in the package when it is there (checked the same way).

Fetched by the build itself: NBT-AAD, Mbed TLS, FFmpeg, the CarPlay libraries (build_all.py), and on Windows MinGit
(Git for Windows' portable build, for every git call of the build), pinned and SHA-256 checked, into
local/mingit-<version>/; nothing is installed.
"""
import hashlib
import os
import shutil
import sys
import urllib.request
import zipfile
from pathlib import Path

import build_qnx

ROOT = Path(__file__).resolve().parents[1]
LOCAL = ROOT / "local"
HMI_LIBS = LOCAL / "hmi-libs"
AA_PEM = LOCAL / "pem"
PASSWORD = LOCAL / "password.txt"   # optional: the head unit's root password for build_all.py --install
# nbt_wifi's firmware (Realtek's binary, redistributable unmodified with its licence; never committed)
WIFI = LOCAL / "wifi"
WIFI_FIRMWARE = WIFI / "rtl8821aufw.bin"
WIFI_LICENCE = WIFI / "rtl8821aufw.bin.licence.txt"
WIFI_FIRMWARE_SIZE = 27804
WIFI_FIRMWARE_SHA256 = "3655d83ca6c56ed934f86402c9e3452e4b329ec970b1b07be8c52281a4f55df3"
# the RTL8812BU's (Linux's rtw88, from linux-firmware), optional
WIFI_FIRMWARE_8822B = WIFI / "rtw8822b_fw.bin"
WIFI_FIRMWARE_8822B_SIZE = 161240
WIFI_FIRMWARE_8822B_SHA256 = "a72da690597bfa99d8eb6fc2ab090d18d8ad92ac2befd35db1c9e3662d8d8418"


def wifi_firmware_ok(path=WIFI_FIRMWARE, size=WIFI_FIRMWARE_SIZE, sha256=WIFI_FIRMWARE_SHA256):
    """local/wifi/<firmware> is there, of the expected size and SHA-256, with its licence text <name>.licence.txt."""
    if not (path.is_file() and path.with_name(path.name + ".licence.txt").is_file()):
        return False
    data = path.read_bytes()
    return len(data) == size and hashlib.sha256(data).hexdigest() == sha256
# MinGit (Git for Windows without the shell and GUI): git for the build on Windows, which has none by default
MINGIT_VERSION = "2.56.1"
MINGIT_URL = ("https://github.com/git-for-windows/git/releases/download/v%s.windows.1/MinGit-%s-64-bit.zip"
              % (MINGIT_VERSION, MINGIT_VERSION))
MINGIT_SHA256 = "4a92850b6e917da4fd010669b614b55dccf5b0ec333a534cc4be4700dfefdafd"   # as in its release notes


def download(url, path, algorithm, expected):
    """url -> path, checked against its pinned digest (an already downloaded file is checked again)."""
    if not path.is_file():
        print("downloading", url, flush=True)
        urllib.request.urlretrieve(url, path)
    digest = hashlib.new(algorithm, path.read_bytes()).hexdigest()
    if digest != expected:
        path.unlink()
        raise SystemExit("%s: %s mismatch, deleted" % (path, algorithm.upper()))
    return digest


def use_mingit():
    """Windows: the pinned MinGit, fetched once into local/mingit-<version>/, first on PATH for this process and the
    programs it starts (every "git" of the build). Elsewhere the system's git."""
    if os.name != "nt":
        return
    folder = LOCAL / ("mingit-" + MINGIT_VERSION)
    if not (folder / "cmd" / "git.exe").is_file():
        archive = LOCAL / ("MinGit-%s-64-bit.zip" % MINGIT_VERSION)
        download(MINGIT_URL, archive, "sha256", MINGIT_SHA256)
        with zipfile.ZipFile(archive) as source:
            for name in source.namelist():
                path = Path(name)
                if path.is_absolute() or ".." in path.parts or ":" in name:
                    raise SystemExit("MinGit archive: unexpected path " + name)
            source.extractall(folder)
        archive.unlink()
    os.environ["PATH"] = str(folder / "cmd") + os.pathsep + os.environ.get("PATH", "")


def marks():
    """(there, missing) marks: green check, red cross; plain text where the console cannot show them."""
    color = sys.stdout.isatty()
    if color and os.name == "nt":
        os.system("")   # turns on the Windows console's ANSI colours for this process
    try:
        "\u2714\u2718".encode(sys.stdout.encoding or "ascii")
        symbols = ("\u2714", "\u2718")
    except (UnicodeEncodeError, LookupError):
        symbols = ("ok", "X")
    if not color:
        return symbols
    return tuple("\033[%sm%s\033[0m" % (code, symbol) for code, symbol in zip(("32", "31"), symbols))


def checklist():
    """Check every file the build needs, all of them required; print the list only when one is missing. Returns True
    when all are there."""
    windows = os.name == "nt"
    sdp, configuration = build_qnx.find_sdp(), build_qnx.find_configuration()
    items = [
        # (there, what)
        (build_qnx.toolchain_ok(),
         "QNX SDP 6.5.0 toolchain: %s" % sdp if build_qnx.toolchain_ok() else
         "QNX SDP 6.5.0 toolchain  (in %s, C:/QNX650 or local/QNX650)" % build_qnx.SDP_VARIABLE),
        (build_qnx.license_ok(),
         "its license: %s" % (configuration / "license") if build_qnx.license_ok() else
         "its license  (license/ in %s, C:/Program Files (x86)/QNX Software Systems or local/qnxconfig)"
         % build_qnx.CONFIGURATION_VARIABLE),
        ((HMI_LIBS / "libAppFramework.A.so").is_file(), "local/hmi-libs/libAppFramework.A.so"),
        ((HMI_LIBS / "libCoreFramework.A.so").is_file(), "local/hmi-libs/libCoreFramework.A.so"),
        ((AA_PEM / "cert.pem").is_file(), "local/pem/cert.pem  (Android Auto identity)"),
        ((AA_PEM / "key.pem").is_file(), "local/pem/key.pem"),
        ((AA_PEM / "ca.pem").is_file(), "local/pem/ca.pem"),
        (PASSWORD.is_file(), "local/password.txt  (the car's SSH password)"),
        (wifi_firmware_ok(),
         "local/wifi/rtl8821aufw.bin  (%d bytes, SHA-256 %s...) and rtl8821aufw.bin.licence.txt"
         % (WIFI_FIRMWARE_SIZE, WIFI_FIRMWARE_SHA256[:16])
         if not WIFI_FIRMWARE.is_file() or wifi_firmware_ok() else
         "local/wifi/rtl8821aufw.bin: not the expected file (%d bytes, SHA-256 %s) or its licence text missing"
         % (WIFI_FIRMWARE_SIZE, WIFI_FIRMWARE_SHA256)),
    ]
    if not windows:
        items.append((shutil.which("git") is not None, "git on PATH"))
    if all(there for there, _ in items):
        return True
    there_mark, missing_mark = marks()
    print("Build: files in local; %s there, %s missing" % (there_mark, missing_mark))
    for there, what in items:
        print("  %s %s" % (there_mark if there else missing_mark, what.replace("/", "\\") if windows else what))
    print("  fetched by the build: NBT-AAD, Mbed TLS, FFmpeg, the CarPlay libraries" +
          (", MinGit %s" % MINGIT_VERSION if windows else ""), flush=True)
    return False
