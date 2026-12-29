#!/usr/bin/env python3
"""NBT Android Auto installer.

Installs the Android Auto package (service + iDrive's "CarPlay / Android Auto" page, opened by holding BACK) on a
BMW NBT head unit either over SSH or by writing a generated USB SWIP update file (for a slot A/B, optionally with
SRM support). In SSH mode the user enters the root password; nothing is stored on the computer. In USB mode the
installer builds the SWIP tar from its bundled payload and writes it to a USB drive or folder; the SWIP extractor on
the head unit writes it to /var. The window and the command line both go through perform().

What it changes on the head unit (and nothing else):
  /var/opt/hmi/data/rw/NbtAndroidAutoRT/        settings, vid.dpi, logs/, snapshots/, the slot file, and the
                                                two slots slot-a/ and slot-b/: each a complete version (the real
                                                plugin, its XML and texts, boot.sh, the programs, the certificates)
  /var/opt/hmi/data/rw/Plugins/NbtAndroidAuto/  the loader libNbtAndroidAuto.so and the manifest: iDrive loads the
                                                loader, which loads the plugin of a slot (src/idrive/aa_loader.c)
Installs and uninstalls are staged under /var/opt/hmi/data/rw/NbtAndroidAutoUpdate/ with a request file
(`install a|b` or `uninstall`), applied on the next start by the shared boot service (src/srm/aa_service.h):
the SRM guard in SRM mode, or the normal loader libNbtAndroidAuto.so in coded mode. The service swaps the whole
chosen slot (the other stays as fallback), swaps Plugins/NbtAndroidAuto, and moves shared files into place.
Uninstall is a request too: the service removes the SRM files, plugin folders and staging before the plugin loads.
The slot's "unproven"/"proven" 2-minute proof then works as before. Every SSH file is written as <name>.tmp, read
back and compared, and renamed; USB updates are written atomically with SHA-256 read-back.

GUI:  python3 nbt_aa_installer.py
CLI:  python3 nbt_aa_installer.py --cli install|uninstall|logs|reboot [--method ssh|usb] [--host 169.254.199.99]
          [--slot a|b] [--srm] [--drive E:|folder] [--format] [--dry-run]
Needs: Python 3.8+ with tkinter (GUI) and paramiko (pip install paramiko) for SSH mode. The release builds bundle both.
"""
import argparse
import ctypes
import getpass
import hashlib
import io
import json
import locale
import os
import posixpath
import queue
import re
import shlex
import shutil
import socket
import struct
import subprocess
import sys
import tarfile
import threading
import time
import zipfile
from pathlib import Path

try:
    import paramiko
except ImportError:  # shown nicely by the GUI / CLI below
    paramiko = None

try:
    import nbt_ssh_unlock as ssh   # the ENET SSH open/close (GPL-3.0, ported from myNBT-iD4-Apps); stdlib only
except ImportError:
    try:                            # isolated mode (-I) drops the script's own folder from sys.path: add it back
        sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
        import nbt_ssh_unlock as ssh
    except Exception:
        ssh = None

APP_NAME = 'NBT Android Auto Installer'
DEFAULT_HOST = '169.254.199.99'
RT_DIR = '/var/opt/hmi/data/rw/NbtAndroidAutoRT'
PLUGIN_DIR = '/var/opt/hmi/data/rw/Plugins/NbtAndroidAuto'
SLOT_FILE = RT_DIR + '/slot'                    # "a" / "b": the slot the loader starts
SLOT_INFO = '/fs/ram3/nbt-aa-slot-info'         # the loader, this boot: running=a|b|none|disabled
SLOT_LINK = '/fs/ram3/nbt-aa-slot'              # the loader's link to the running slot
NATIVE_DIR = '/fs/ram3/nbt-aa-native'           # native_service's folder in RAM: its programs' logs of this boot
SLOT_MARK = 'unproven'
SLOT_PROVEN = 'proven'                          # the plugin, after the slot's first 2 minutes: no mark from then on
SRM_DIR = '/var/opt/sys'
SRM_CFG = SRM_DIR + '/srm.cfg'
SRM_GUARD = SRM_DIR + '/libnbt_aa_guard.so'
SRM_FILES = (SRM_GUARD, SRM_CFG)                # global; the hook lives in each slot (slot-<x>/libnbt_aa_hook.so)
SRM_HOOK_LEGACY = SRM_DIR + '/libnbt_aa_hook.so'  # old global location, removed if still present
SRM_MARK = '/fs/ram3/nbt-aa-srm'                # the guard's marker of this boot, in RAM
SRM_LOG = '/dev/shmem/nbt-aa-srm-hook.log'      # the hook's fallback log, in RAM
UPDATE_DIR = '/var/opt/hmi/data/rw/NbtAndroidAutoUpdate'   # staged package + request for the boot service
USB_BIN = 'UPD12345.BIN'                        # BMW NBT Settings > Software update looks for UPD*.BIN
USB_BIN_LEGACY = ('NBT_AACP.BIN', 'NBT_AACP_SRM.BIN', 'NBT_AACP_UNINSTALL.BIN')
SWIP_PREFIX = 'SWIP_000014AF_002_255_077.xml'
SWIP_IDENT = '423/114'
SWIP_LINK_TARGET = '/var'
SWIP_MTIME = 1735689600  # 2025-01-01 00:00:00 UTC, as UPD12345.BIN
DRIVE_REMOVABLE = 2
FAT32 = 'FAT32'

# --------------------------------------------------------------------------------------------------------------------
# The safety net (user 2026-12-07, after the slot cleanup ran rm -rf on <slot>/. and <slot>/..): every command is
# checked before it is sent. A command that changes files may name only paths inside our two folders (and the
# loader's two RAM files); no '.' or '..' in a path, no wildcards, no variables, a relative path only after a cd into
# our folders; slay only for our own programs. Anything else is refused and nothing of that command reaches the head
# unit. The dry run (--dry-run) sends only the commands that read (READS) and prints the others.
# Also refused (2026-12-11; each of these got through before, test_installer_guard.py): a program the installer does
# not run (reboot, dd, ... were not looked at, only the programs in CHANGES and slay were), a command substitution
# (` or $( outside single quotes), a quoted operator ('&&' is a word to the shell, a separator to shlex: it hid
# "rm -rf '<ours>/x' '&&' cat /opt" as cat), an operator shlex returns as one run (');' and '&&(' hid the rm after them
# among the words before them; '>|' and '&>' write to a file), a slay naming any program not ours (only the last name
# was looked at); a cd counts only for what follows it with && (cd x || rm y, (cd x); rm y run rm elsewhere).
CHANGES = {'rm', 'rmdir', 'mv', 'cp', 'touch', 'mkdir', 'chmod', 'ln'}
READS = {'uname', 'test', 'ls', 'cksum', 'cat', 'pidin', 'grep', 'sed', 'true', 'sloginfo', 'tail', 'qdbc', 'aps'}
OTHERS = {'cd', 'echo', 'slay'}                 # the only other programs the installer runs (checked below)
OUR_PROGRAMS = {'native_service', 'nbt_cluster', 'nbt_remote'}
SEPARATORS = {'&&', '||', ';', '(', ')', '|', '&'}
OPERATOR_CHARS = '();<>|&'                      # shlex's punctuation_chars


def simple_commands(command):
    """[(words, redirect targets, the separator after it)] of a shell command line, split at && || ; ( ) | &.
    ValueError for an operator the check does not know."""
    lex = shlex.shlex(command, posix=True, punctuation_chars=True)
    lex.whitespace_split = True
    result, words, targets, redirect = [], [], [], None
    for token in list(lex) + [';']:
        if token in SEPARATORS:
            if words or targets:
                while words and '=' in words[0] and not words[0].startswith('/'):
                    words = words[1:]              # VAR=value before the program
                result.append((words, targets, token))
            words, targets = [], []
        elif token in ('>', '>>', '>&'):
            redirect = token
        elif redirect:
            if not (redirect == '>&' and (token.isdigit() or token == '-')):   # 2>&1: a descriptor, no file
                targets.append(token)
            redirect = None
        elif token and all(c in OPERATOR_CHARS for c in token):
            raise ValueError('a shell operator the check does not follow: %s' % token)
        else:
            words.append(token)
    return result


def live_syntax(command):
    """A command substitution (` or $( outside single quotes) or a quoted operator in command, or None."""
    state, start, i = None, 0, 0
    while i < len(command):
        c = command[i]
        if state != "'" and c == '\\':
            i += 2
            continue
        if state != "'" and (c == '`' or command.startswith('$(', i)):
            return 'a command substitution'
        if c in '\'"' and state in (None, c):
            if state and command[start:i] and all(p in OPERATOR_CHARS for p in command[start:i]):
                return 'a quoted shell operator: %s' % command[start - 1:i + 1]
            state, start = (None if state else c), i + 1
        i += 1
    return None


def refused(command, root=''):
    """Why command must not be sent, or None."""
    allowed = [RT_DIR, PLUGIN_DIR, UPDATE_DIR, SLOT_LINK, SLOT_INFO] + (
        [root + RT_DIR, root + PLUGIN_DIR, root + UPDATE_DIR] if root else [])
    allowed_files = set()
    for path in SRM_FILES + (SRM_HOOK_LEGACY, SRM_MARK, SRM_LOG):
        for prefix in (('', root) if root else ('',)):
            allowed_files.add(prefix + path)
            allowed_files.add(prefix + path + '.tmp')
    problem = live_syntax(command)
    if problem:
        return problem
    try:
        commands = simple_commands(command)
    except ValueError as exc:
        return 'cannot read the command (%s)' % exc
    cwd = None

    def outside(path):
        if any(c in path for c in '*?[$`~'):
            return 'a wildcard or variable in %s' % path
        if not path.startswith('/'):
            if cwd is None:
                return 'a relative path without a cd into our folders: %s' % path
            path = cwd + '/' + path
        if any(part in ('.', '..') for part in path.split('/')):
            return "'.' or '..' in %s" % path
        path = posixpath.normpath(path)
        if path in allowed_files:
            return None
        if not any(path == a or path.startswith(a + '/') for a in allowed):
            return 'outside our folders: %s' % path
        return None

    last = '&&'
    for words, targets, after in commands:
        if last != '&&':
            cwd = None                             # a cd holds only for what follows it with &&
        last = after
        for target in targets:
            if target == '/dev/null':
                continue
            problem = outside(target)
            if problem:
                return 'writes ' + problem
        if not words:
            continue
        verb, args = posixpath.basename(words[0]), [w for w in words[1:] if not w.startswith('-')]
        if verb not in CHANGES | READS | OTHERS:
            return 'a program the installer does not run: %s' % verb
        if verb == 'qdbc' and not (words[1:2] == ['-dmme'] and len(words) == 3 and words[2].startswith('SELECT ')
                                   and ';' not in words[2]):
            return 'not one SELECT on the media database: %s' % ' '.join(words)
        if verb == 'aps' and words[1:] != ['show', '-v']:
            return 'aps is only for showing: %s' % ' '.join(words)
        if verb == 'cd':
            problem = outside(args[0]) if args else 'cd without a folder'
            if problem:
                return problem
            cwd = posixpath.normpath(args[0] if args[0].startswith('/') else (cwd or '') + '/' + args[0])
        elif verb in CHANGES:
            if verb == 'chmod':
                args = args[1:]                    # the mode
            if not args:
                return '%s without a path' % verb
            for arg in args:
                if arg == '2':                     # the 2 of 2>/dev/null
                    continue
                problem = outside(arg)
                if problem:
                    return '%s: %s' % (verb, problem)
        elif verb == 'slay':
            names = [w for i, w in enumerate(words[1:], 1) if not w.startswith('-') and words[i - 1] != '-s']
            if not names or any(n not in OUR_PROGRAMS for n in names):
                return 'slay of a program that is not ours: %s' % ' '.join(words)
    return None


def reads_only(command):
    """True when every part of command only reads (the dry run sends these)."""
    try:
        commands = simple_commands(command)
    except ValueError:
        return False
    for words, targets, _ in commands:
        if any(t not in ('/dev/null',) for t in targets):
            return False
        if words and posixpath.basename(words[0]) not in READS:
            return False
    return True


def payload_dir():
    base = Path(getattr(sys, '_MEIPASS', Path(__file__).resolve().parent))
    return base / 'payload'


# --------------------------------------------------------------------------------------------------------------------
# texts
def _is_german():
    names = [os.environ.get(k, '') for k in ('LC_ALL', 'LC_MESSAGES', 'LANG')]
    try:
        names.append(locale.getlocale()[0] or '')
    except ValueError:
        pass
    if sys.platform == 'win32':
        try:
            if ctypes.windll.kernel32.GetUserDefaultUILanguage() & 0x3ff == 0x07:
                return True
        except Exception:
            pass
    return any(n.lower().startswith(('de', 'german')) for n in names)


GERMAN = _is_german()
T = {
    'intro_usb': ('USB-Stick einstecken und "USB-Update schreiben" klicken. SSH ist dafuer nicht noetig.',
                  'Plug in a USB stick and click "Write USB update". This way needs no SSH.'),
    'intro_ssh': ('Laptop per Ethernet (ENET) mit dem Auto verbinden, Zuendung an, root-Passwort eingeben.',
                  'Connect the laptop to the car via Ethernet (ENET), ignition on, and enter the root password.'),
    'method_usb': ('USB-Stick', 'USB stick'),
    'method_ssh': ('Netzwerkkabel (SSH)', 'Network cable (SSH)'),
    'drive': ('USB-Stick oder Ordner', 'USB drive or folder'),
    'browse': ('Durchsuchen ...', 'Browse ...'),
    'host': ('IP-Adresse des NBT', 'NBT IP address'),
    'password': ('Passwort', 'Password'),
    'slot': ('Slot', 'Slot'),
    'slot_auto': ('der nicht laufende (Standard)', 'the one not running (default)'),
    'port': ('Port', 'Port'),
    'port_auto': ('automatisch', 'automatic'),
    'user': ('Benutzer', 'User'),
    'srm': ('Mit SRM installieren (ohne REMOTE_HMI-Codierung)', 'Install with SRM (without REMOTE_HMI coding)'),
    'more': ('Erweitert', 'Advanced'),
    'usb_write': ('USB-Update schreiben', 'Write USB update'),
    'install': ('Installieren / Aktualisieren', 'Install / Update'),
    'uninstall': ('Deinstallieren', 'Uninstall'),
    'logs': ('Diagnose-Logs speichern', 'Save diagnostic logs'),
    'reboot': ('Head Unit neu starten', 'Reboot head unit'),
    'ssh_check': ('SSH pruefen', 'Check SSH'),
    'ssh_open': ('SSH freischalten', 'Open SSH'),
    'ssh_close': ('SSH schliessen', 'Close SSH'),
    'confirm_ssh_open': ('SSH am NBT ueber ENET freischalten? Der urspruengliche Zustand wird vorher auf diesem PC '
                         'gespeichert. Nur ein original verriegeltes Geraet wird veraendert.',
                         'Open SSH on the NBT over ENET? The original state is saved on this PC first. Only an '
                         'original, locked unit is changed.'),
    'confirm_ssh_close': ('SSH am NBT wieder schliessen und den urspruenglichen Zustand wiederherstellen?',
                          'Close SSH on the NBT again and restore the original state?'),
    'ssh_need_car': ('ENET-Kabel und Zuendung an pruefen: kein Gateway gefunden.',
                     'Check the ENET cable and the ignition: no gateway found.'),
    'ssh_state': ('Zustand: Debug %s, Port 22 %s. Einheit: %s.', 'State: debug %s, port 22 %s. Unit: %s.'),
    'ssh_open_ok': ('SSH ist offen auf %s: %s', 'SSH is open on %s: %s'),
    'ssh_open_already': ('SSH antwortet bereits auf %s; nichts gesendet.', 'SSH already answers on %s; nothing sent.'),
    'ssh_close_ok': ('SSH ist geschlossen auf %s (Port 22 abgewiesen).', 'SSH is closed on %s (port 22 refused).'),
    'ssh_saved': ('Urspruenglicher Zustand gespeichert: %s', 'Original state saved: %s'),
    'ssh_no_module': ('Das SSH-Modul (nbt_ssh_unlock.py) fehlt neben dem Installer.',
                      'The SSH module (nbt_ssh_unlock.py) is missing next to the installer.'),
    'confirm_format': ('%s\n\nDer Stick ist nicht FAT32, das braucht die Head Unit. Jetzt formatieren? ALLE Daten darauf '
                       'werden geloescht.',
                       '%s\n\nThis stick is not FAT32, which the head unit needs. Format it now? ALL DATA on it will be '
                       'erased.'),
    'confirm_uninstall': ('Android Auto wirklich vom NBT entfernen?', 'Really remove Android Auto from the NBT?'),
    'confirm_reboot': ('Head Unit jetzt neu starten? Das ENET-Kabel muss stecken und die Zuendung an sein. Nicht, solange '
                       'das Feld auf dem Bildschirm seine 2 Minuten herunterzaehlt.',
                       'Restart the head unit now? It needs the ENET cable and the ignition on. Not while the box on its '
                       'screen is counting down the 2 minutes.'),
    'ask_reboot': ('Fertig. Head Unit jetzt neu starten?', 'Done. Restart the head unit now?'),
    'done_install': ('Fertig. Jetzt die Head Unit neu starten: Knopf "Head Unit neu starten", oder Auto abschliessen und '
                     'warten, bis der Start/Stop-Knopf dunkel ist (10 bis 30 Minuten). Danach die Zuendung 2 Minuten '
                     'anlassen. BACK gedrueckt halten oeffnet CarPlay / Android Auto.',
                     'Done. Now restart the head unit: the "Reboot head unit" button, or lock the car and wait until the '
                     'Start/Stop button is dark (10 to 30 minutes). Then leave the ignition on for 2 minutes. Hold BACK to '
                     'open CarPlay / Android Auto.'),
    'done_uninstall': ('Deinstallation vorgemerkt. Nach dem naechsten iDrive-Neustart ist alles weg.',
                       'Uninstall queued. Everything is gone after the next iDrive restart.'),
    'done_uninstall_now': ('Entfernt. Jetzt das iDrive neu starten.', 'Removed. Now restart iDrive.'),
    'usb_done': ('Fertig. Im Auto:\n'
                 '  1. Stick einstecken, MENU > Einstellungen > Software-Update. Die Fehlermeldung danach ist normal.\n'
                 '  2. Stick abziehen und die Head Unit neu starten: Auto abschliessen und warten, bis der Start/Stop-Knopf '
                 'dunkel ist (10 bis 30 Minuten), oder mit ENET-Kabel der Knopf "Head Unit neu starten" hier.\n'
                 '  3. Zuendung an und 2 Minuten anlassen.',
                 'Done. In the car:\n'
                 '  1. Plug in the stick, MENU > Settings > Software update. The error message after it is normal.\n'
                 '  2. Take the stick out and restart the head unit: lock the car and wait until the Start/Stop button is '
                 'dark (10 to 30 minutes), or with an ENET cable click "Reboot head unit" here.\n'
                 '  3. Ignition on, and leave it on for 2 minutes.'),
    'usb_need_target': ('Bitte USB-Laufwerk oder Ordner waehlen.', 'Choose a USB drive or folder.'),
    'busy': ('Bitte warten ...', 'Please wait ...'),
    'rebooting': ('Starte die Head Unit neu (nbt_reset) ...', 'Rebooting the head unit (nbt_reset) ...'),
    'reboot_no_bin': ('nbt_reset ist auf der Head Unit noch nicht installiert, versuche direkten Reset ueber ENET ...',
                      'nbt_reset is not installed on the head unit yet, trying direct reset over ENET ...'),
    'gateway_searching': ('Suche das Gateway des Autos (HSFZ) ...', 'Searching for the car\'s gateway (HSFZ) ...'),
    'gateway_found': ('Gateway gefunden: %s', 'Gateway found: %s'),
    'gateway_none': ('Kein Gateway gefunden: ENET-Kabel und Zuendung pruefen und den Installer durch die Windows-Firewall '
                     'lassen.',
                     'No gateway found: check the ENET cable and the ignition, and let the installer through the Windows '
                     'firewall.'),
    'reboot_via_gateway': ('Sende den Reset ueber das Gateway %s (direkt vom Laptop) ...',
                           'Sending the reset through the gateway %s (directly from the laptop) ...'),
    'rebooted': ('Die Head Unit startet neu.', 'The head unit is rebooting.'),
    'no_paramiko': ('Das Python-Paket "paramiko" fehlt: pip install paramiko',
                    'The Python package "paramiko" is missing: pip install paramiko'),
    'error': ('Fehler', 'Error'),
    'lost': ('Die Head Unit antwortet nicht mehr (%s). Kabel und Zuendung pruefen, dann denselben Vorgang noch einmal '
             'starten. Eine nur teilweise installierte Version wird nicht gestartet.',
             'The head unit no longer answers (%s). Check the cable and the ignition, then start the same action again. '
             'A version that is only partly installed is not started.'),
    'slot_staged_auto': ('Paket vorgemerkt (Slot: der nicht laufende); wird beim naechsten Start installiert.',
                         'Update staged (slot not in use); applied on the next start.'),
    'slot_staged': ('Paket fuer Slot %s vorgemerkt; wird beim naechsten Start installiert.',
                    'Update staged for slot %s; applied on the next start.'),
    'logs_pending': ('Achtung: Version %s ist installiert, laeuft aber noch nicht, diese Logs sind von der alten. Erst '
                     'die Head Unit neu starten (Knopf "Head Unit neu starten"), dann die Logs erneut speichern.',
                     'Note: version %s is installed but not running yet, so these logs are of the old one. Reboot the '
                     'head unit first (the "Reboot head unit" button), then save the logs again.'),
    'privacy_done': ('Persoenliche Daten entfernt: %d Stellen, siehe privacy.txt im Zip. Bitte das Zip vor dem '
                     'Veroeffentlichen trotzdem durchsehen.',
                     'Personal data removed: %d places, see privacy.txt in the zip. Please still look through the zip '
                     'before posting it.'),
    'old_payload': ('Das Paket ist von vor den Slots (2026-12-06): mit make_payload.py neu bauen.',
                    'The package is from before the slots (2026-12-06): rebuild it with make_payload.py.'),
    'srm_none': ('Keine SRM-Dateien im Paket: Installer/Payload neu bauen.',
                 'No SRM files in this package: rebuild the installer/payload.'),
    'srm_done': ('SRM-Dateien installiert (Slot-Hook, /var/opt/sys/libnbt_aa_guard.so, srm.cfg)',
                 'SRM files installed (slot hook, /var/opt/sys/libnbt_aa_guard.so, srm.cfg)'),
}


def tr(key):
    return T[key][0 if GERMAN else 1]


class InstallError(Exception):
    pass


# --------------------------------------------------------------------------------------------------------------------
# SSH access (exec channels only: the NBT's sshd has no reliable SFTP)
class Nbt:
    def __init__(self, host, port, user, password=None, key_file=None, log=print, dry_run=False):
        self.log = log
        self.root = ''          # install / uninstall / save_logs set it (a test directory below which they work)
        self.dry_run = dry_run
        self.client = paramiko.SSHClient()
        # Lay users cannot verify host keys; the link is a direct cable to the car. The fingerprint is logged.
        self.client.set_missing_host_key_policy(paramiko.AutoAddPolicy())
        try:
            pkey = paramiko.RSAKey.from_private_key_file(key_file) if key_file else None
            self.client.connect(host, port=port, username=user, password=password, pkey=pkey,
                                disabled_algorithms={'pubkeys': ['rsa-sha2-512', 'rsa-sha2-256']} if pkey else None,
                                look_for_keys=False, allow_agent=False, timeout=20, banner_timeout=60,
                                auth_timeout=60)
        except paramiko.AuthenticationException:
            raise InstallError('Login failed: wrong user or password.' if not GERMAN else
                               'Anmeldung fehlgeschlagen: Benutzer oder Passwort falsch.')
        except paramiko.SSHException as exc:
            if 'host key' in str(exc).lower():
                raise InstallError('The NBT only offers ssh-rsa host keys, which paramiko %s no longer supports. '
                                   'Use paramiko 3.x: pip install "paramiko>=3.4,<4"' % paramiko.__version__)
            raise InstallError('SSH error: %s' % exc)
        except (socket.timeout, EOFError, OSError) as exc:
            raise InstallError(('No connection to %s:%d (%s). Cable, IP address and ignition?' if not GERMAN else
                                'Keine Verbindung zu %s:%d (%s). Kabel, IP-Adresse und Zuendung pruefen.')
                               % (host, port, str(exc) or type(exc).__name__))
        key = self.client.get_transport().get_remote_server_key()
        self.log('SSH %s@%s:%d  host key %s %s' % (user, host, port, key.get_name(),
                                                   hashlib.sha256(key.asbytes()).hexdigest()[:32]))
        self.client.get_transport().set_keepalive(15)

    def close(self):
        self.client.close()

    def run(self, command, stdin=b'', timeout=120, check=True):
        problem = refused(command, self.root)
        if problem:
            raise InstallError('Refused, nothing of it sent to the head unit (%s): %s' % (problem, command))
        if self.dry_run and not reads_only(command):
            self.log('  dry run, not sent: %s' % command)
            return 0, b'', b''
        try:
            return self.execute(command, stdin, timeout, check)
        except (paramiko.SSHException, EOFError, OSError) as exc:
            raise InstallError(tr('lost') % (str(exc) or type(exc).__name__))

    def execute(self, command, stdin, timeout, check):
        """The command over an exec channel (only through run, which checks it first)."""
        channel = self.client.get_transport().open_session(timeout=20)
        channel.settimeout(timeout)
        channel.exec_command(command)
        if stdin:
            view = memoryview(stdin)
            for offset in range(0, len(view), 32768):
                channel.sendall(view[offset:offset + 32768])
        channel.shutdown_write()
        out, err = bytearray(), bytearray()
        deadline = time.monotonic() + timeout
        while True:
            while channel.recv_ready():
                out.extend(channel.recv(65536))
            while channel.recv_stderr_ready():
                err.extend(channel.recv_stderr(65536))
            # done at EOF, not at the exit status: OpenSSH sends that as soon as the command exits, ahead of output
            # still in its buffer (session.c, session_exit_message), so a 1 MB read-back came back short whenever
            # the link was slower than the head unit (against a local OpenSSH behind 100 Mbit: every time)
            if (channel.eof_received or channel.closed) and channel.exit_status_ready() \
                    and not channel.recv_ready() and not channel.recv_stderr_ready():
                break
            if time.monotonic() > deadline:
                channel.close()
                raise socket.timeout('timeout: ' + command)
            time.sleep(0.02)
        code = channel.recv_exit_status()
        channel.close()
        if code == -1:
            # no exit status: the connection may be gone (paramiko closes the channels just before it says so). Also with
            # check=False: uninstall said "removed" and "Save diagnostic logs" "saved" when their last command was cut off
            self.client.get_transport().join(1)
            if not self.client.get_transport().is_active():
                raise EOFError('connection closed')
        if check and code != 0:
            raise InstallError('Command failed (%d): %s\n%s' % (code, command, (err or out).decode('utf-8', 'replace')))
        return code, bytes(out), bytes(err)

    def put(self, data, target, mode):
        """Write data to target atomically: target.tmp, read back, compare, chmod, rename."""
        tmp = target + '.tmp'
        if self.dry_run:
            problem = refused("cat > '%s'" % tmp, self.root)
            if problem:
                raise InstallError('Refused (%s): %s' % (problem, target))
            self.log('  dry run, not written: %s (%d bytes)' % (target, len(data)))
            return
        self.run("cat > '%s'" % tmp, stdin=data)
        _, back, _ = self.run("cat '%s'" % tmp)
        if back != data:
            self.run("rm -f '%s'" % tmp, check=False)
            raise InstallError('Read-back mismatch: %s (%d of %d bytes back)' % (target, len(back), len(data)))
        self.run("chmod %s '%s' && mv '%s' '%s'" % (mode, tmp, tmp, target))


# --------------------------------------------------------------------------------------------------------------------
def _crc_table():
    table = []
    for i in range(256):
        c = i << 24
        for _ in range(8):
            c = ((c << 1) ^ 0x04C11DB7) if c & 0x80000000 else (c << 1)
        table.append(c & 0xFFFFFFFF)
    return table


_CRC_TABLE = _crc_table()


def posix_cksum(data):
    """The POSIX cksum CRC (what `cksum` prints first): CRC-32/CKSUM over the data and its length."""
    crc = 0
    for b in data:
        crc = ((crc << 8) & 0xFFFFFFFF) ^ _CRC_TABLE[((crc >> 24) ^ b) & 0xFF]
    n = len(data)
    while n:
        crc = ((crc << 8) & 0xFFFFFFFF) ^ _CRC_TABLE[((crc >> 24) ^ (n & 0xFF)) & 0xFF]
        n >>= 8
    return (~crc) & 0xFFFFFFFF


def installed_sums(nbt, targets):
    """{target: (crc, size)} of the files already on the head unit, from one `cksum` call. Empty when the head unit has
    no cksum or its output is not the POSIX form: then every file is written, as before."""
    code, out, _ = nbt.run('cksum ' + ' '.join("'%s'" % t for t in targets) + ' 2>/dev/null', check=False)
    sums = {}
    for line in out.decode('utf-8', 'replace').splitlines():
        parts = line.split(None, 2)
        if len(parts) == 3 and parts[0].isdigit() and parts[1].isdigit():
            sums[parts[2]] = (int(parts[0]), int(parts[1]))
    return sums


def load_manifest():
    directory = payload_dir()
    manifest_path = directory / 'manifest.json'
    if not manifest_path.exists():
        raise InstallError('Payload missing: ' + str(manifest_path))
    manifest = json.loads(manifest_path.read_text(encoding='utf-8'))
    for entry in manifest['files']:
        data = (directory / entry['source']).read_bytes()
        if hashlib.sha256(data).hexdigest() != entry['sha256']:
            raise InstallError('Payload damaged: ' + entry['source'])
        entry['data'] = data
    return manifest


# --------------------------------------------------------------------------------------------------------------------
# USB SWIP updates: build the tar from the same payload and write it to a USB drive or folder
def staged_entries(manifest, slot, srm=False):
    """[(path under UPDATE_DIR, mode string, bytes)] for the boot service (slot/plugin/rt/sys)."""
    if slot not in ('a', 'b', 'auto'):
        raise InstallError('Install needs slot A, B or auto.')
    entries = []
    for entry in manifest['files']:
        target, mode, data = entry['target'], entry['mode'], entry['data']
        if target.startswith('{slot}/'):
            rel = 'slot/' + target[len('{slot}/'):]
        elif target.startswith(PLUGIN_DIR + '/'):
            rel = 'plugin/' + target[len(PLUGIN_DIR) + 1:]
        elif target.startswith(RT_DIR + '/'):
            rel = 'rt/' + target[len(RT_DIR) + 1:]
        elif target in SRM_FILES:
            if not srm:
                continue
            rel = 'sys/' + target.rsplit('/', 1)[1]
        else:
            raise InstallError('payload target not supported by the boot service: ' + target)
        entries.append((rel, mode, data))
    entries.append(('slot/version', '644', ('%s\n' % manifest.get('version', '?')).encode('ascii')))
    return entries


def bootstrap_entries(manifest, srm=False):
    """[(absolute target under /var, mode string, bytes)] written directly so the service can run next boot."""
    if srm:
        found = {e['target']: e for e in manifest['files'] if e['target'] in SRM_FILES}
        if any(target not in found for target in SRM_FILES):
            raise InstallError(tr('srm_none'))
        return [(target, found[target]['mode'], found[target]['data']) for target in SRM_FILES]
    plugin = [e for e in manifest['files'] if e['target'].startswith(PLUGIN_DIR + '/')]
    if not any(e['target'].endswith('/libNbtAndroidAuto.so') for e in plugin) or \
       not any(e['target'].endswith('/NbtAndroidAuto.manifest') for e in plugin):
        raise InstallError('payload is missing the loader or its manifest')
    return [(e['target'], e['mode'], e['data']) for e in plugin]


def build_swip_update(manifest, slot=None, srm=False, action='install'):
    """The SWIP tar: staged files under NbtAndroidAutoUpdate, bootstrap files, request last."""
    slot, files, request = slot or 'auto', [], 'uninstall\n'
    if action == 'install':
        files = [(UPDATE_DIR + '/' + rel, mode, data) for rel, mode, data in staged_entries(manifest, slot, srm)]
        files += bootstrap_entries(manifest, srm)
        request = 'install %s\n' % slot
    files.append((UPDATE_DIR + '/request', '644', request.encode('ascii')))
    out = io.BytesIO()
    with tarfile.open(fileobj=out, mode='w', format=tarfile.GNU_FORMAT) as tar:
        def add(name, mode, data=b'', link=''):
            info = tarfile.TarInfo(name)
            info.type, info.linkname = tarfile.SYMTYPE if link else tarfile.REGTYPE, link
            info.mode, info.size, info.mtime = mode, len(data), SWIP_MTIME
            info.uname = info.gname = 'root'
            tar.addfile(info, io.BytesIO(data))

        var = '%s/%s' % (SWIP_PREFIX, SWIP_IDENT)     # the link to /var, through which the head unit writes
        add(var, 0o777, link=SWIP_LINK_TARGET)
        add(SWIP_PREFIX, 0o644)
        for target, mode, data in files:
            add(var + target[len('/var'):], int(mode, 8), data)
    return out.getvalue()


def drive_root(target):
    """'E:\\' for a Windows drive however it is written (e:, E:/), None for a folder."""
    found = re.fullmatch(r'([A-Za-z]):[\\/]*', str(target)) if os.name == 'nt' else None
    return found and found.group(1).upper() + ':\\'


def usb_drive(root):
    """{root, label, fs, total} of a removable Windows drive with a readable file system, else None."""
    k32 = ctypes.windll.kernel32
    label, fs, total = ctypes.create_unicode_buffer(261), ctypes.create_unicode_buffer(261), ctypes.c_ulonglong()
    if k32.GetDriveTypeW(root) != DRIVE_REMOVABLE or \
       not k32.GetVolumeInformationW(root, label, 261, None, None, None, fs, 261):
        return None
    k32.GetDiskFreeSpaceExW(root, None, ctypes.byref(total), None)
    return {'root': root, 'label': label.value, 'fs': fs.value.upper(), 'total': total.value}


def usb_drives():
    """The USB sticks in this Windows PC, as usb_drive gives them."""
    if os.name != 'nt':
        return []
    ctypes.windll.kernel32.SetErrorMode(1)            # an empty card reader: no "insert a disk" window from Windows
    mask = ctypes.windll.kernel32.GetLogicalDrives()
    return [d for d in (usb_drive('%s:\\' % chr(65 + i)) for i in range(26) if mask >> i & 1) if d]


def format_fat32(target, log=print):
    """Format a removable Windows drive as FAT32 (PowerShell's Format-Volume, else format.com)."""
    root = drive_root(target)
    if not root or root == 'C:\\' or ctypes.windll.kernel32.GetDriveTypeW(root) != DRIVE_REMOVABLE:
        raise InstallError('refusing to format %s: only a removable Windows drive like E:' % target)
    over_32g = (usb_drive(root) or {'total': 0})['total'] > 32 * 1024 ** 3
    if over_32g and sys.getwindowsversion().build < 26100:
        raise InstallError('%s is larger than 32 GB; Windows before 11 24H2 only formats FAT32 up to 32 GB (use a smaller '
                           'stick or a third-party FAT32 formatter)' % root)
    log('formatting %s as FAT32 (all data on it will be erased)...' % root)
    commands = [['format.com', root[:2], '/FS:FAT32', '/Q', '/Y', '/V:NBT_AA']]
    if not over_32g:                                  # Format-Volume makes no larger FAT32
        commands.insert(0, ['powershell.exe', '-NoProfile', '-NonInteractive', '-Command',
                            "$ErrorActionPreference='Stop'; Format-Volume -DriveLetter '%s' -FileSystem FAT32 "
                            "-NewFileSystemLabel 'NBT_AA' -Confirm:$false -Force | Out-Null" % root[0]])
    errors = []
    for command in commands:
        try:
            r = subprocess.run(command, stdout=subprocess.PIPE, stderr=subprocess.STDOUT, timeout=300)
            if r.returncode == 0:
                break
            errors.append('%s: %s' % (command[0], r.stdout.decode('utf-8', 'replace').strip()[:300]))
        except (OSError, subprocess.SubprocessError) as exc:
            errors.append('%s: %s' % (command[0], exc))
    else:
        raise InstallError('could not format %s as FAT32 (run as administrator?): %s' % (root, '; '.join(errors)))
    for _ in range(20):
        if (usb_drive(root) or {'fs': ''})['fs'] == FAT32:
            log('formatted %s as FAT32' % root)
            return
        time.sleep(0.5)
    raise InstallError('could not verify FAT32 on %s after formatting' % root)


def write_usb_update(target, manifest, slot=None, srm=False, action='install', log=print, format_first=False,
                     dry_run=False):
    """Write the SWIP update as UPD12345.BIN to a USB drive or folder, read it back and compare."""
    data = build_swip_update(manifest, slot, srm, action)
    digest = hashlib.sha256(data).hexdigest()
    log('update file: %s (%d bytes, SHA-256 %s, version %s, %s)' % (
        USB_BIN, len(data), digest[:16], manifest.get('version', '?'),
        action if action == 'uninstall' else 'slot %s, %s SRM' % (slot or 'auto', 'with' if srm else 'without')))
    if dry_run:
        log('  dry run, not written to %s' % target)
        return None
    if format_first:
        format_fat32(target, log)
    root = drive_root(target)
    folder = Path(root or target)
    if not folder.is_dir():
        raise InstallError('%s does not exist or cannot be read' % folder)
    drive = root and usb_drive(root)
    if drive and drive['fs'] != FAT32:
        log('warning: %s is %s, not FAT32; the head unit may not read the update file' % (root, drive['fs']))
    destination, tmp = folder / USB_BIN, folder / (USB_BIN + '.tmp')
    with open(tmp, 'wb') as f:
        f.write(data)
        f.flush()
        os.fsync(f.fileno())
    os.replace(tmp, destination)
    if hashlib.sha256(destination.read_bytes()).hexdigest() != digest:
        raise InstallError('read-back of %s does not match what was written' % destination)
    log('verified %s' % destination)
    for old in USB_BIN_LEGACY:
        (folder / old).unlink(missing_ok=True)
    log(tr('usb_done'))
    return destination


def preflight(nbt, log, root):
    code, out, _ = nbt.run('uname -s; uname -m; uname -r', check=False)
    info = out.decode('utf-8', 'replace').split()
    log('System: ' + ' '.join(info))
    if not info or info[0] != 'QNX':
        raise InstallError('This is not a QNX head unit (uname: %s).' % ' '.join(info))
    checks = [
        ("test -d '%s/var/opt/hmi/data/rw'" % root, 'HMI data directory /var/opt/hmi/data/rw', True),
        ("test -x '%s/opt/mm/bin/NmeCmdLine'" % root, 'Cinemo NmeCmdLine (video decoder)', True),
        ("test -f '%s/opt/mm/lib/cinemo/cinemo_classes.xml'" % root, 'Cinemo configuration', True),
        ("test -f '%s/opt/sys/lib/libsys_dsi_colibry.so.3'" % root, 'DSI library (iDrive controller)', False),
        ("test -e '%s/dev/DisplayManager:0'" % root, 'DisplayManager', False),
    ]
    for command, what, required in checks:
        ok = nbt.run(command, check=False)[0] == 0
        log(('  ok      ' if ok else ('  MISSING ' if required else '  warning ')) + what)
        if required and not ok:
            raise InstallError('Unsupported head unit: %s not found. Only the original NBT is supported.' % what)
    if nbt.run('test -d /opt/hmi/ID5/data/ro/Plugins/NbtAad -o -d /var/opt/hmi/data/rw/Plugins/NbtAad',
               check=False)[0] == 0:
        log('  warning another Android Auto solution (NbtAad) is installed - do not run both at once')
    probe = root + RT_DIR + '/.write-test'
    nbt.run("mkdir -p '%s' '%s'" % (root + RT_DIR, root + PLUGIN_DIR))
    if nbt.run("touch '%s' && rm -f '%s'" % (probe, probe), check=False)[0] != 0:
        raise InstallError('The HMI data directory is read-only.')


def slot_state(nbt, root=''):
    """(running, selected): the slot the loader started at this boot ('a', 'b' or None, from its info file in RAM) and
    the one the slot file names ('a' when it is missing, as the loader reads it)."""
    running = None
    if not root:
        _, out, _ = nbt.run("cat '%s'" % SLOT_INFO, check=False)
        for line in out.decode('ascii', 'replace').splitlines():
            if line.startswith('running=') and line[8:9] in ('a', 'b'):
                running = line[8]
    _, out, _ = nbt.run("cat '%s'" % (root + SLOT_FILE), check=False)
    selected = 'b' if out.decode('ascii', 'replace').strip().lower().startswith('b') else 'a'
    return running, selected


def listing(nbt, folder):
    """The names in a folder on the head unit, without '.' and '..': its ls lists them for root (car 2026-12-07: the
    slot cleanup took them for old files, and 'rm -rf <slot>/.' removed the slot just written)."""
    _, out, _ = nbt.run("ls '%s'" % folder, check=False)
    return [n for n in out.decode('utf-8', 'replace').split() if n not in ('.', '..') and '/' not in n]


def write_files(nbt, log, entries, force):
    """entries with 'path' (where it goes): written unless the head unit has the same content (CRC and size as
    `cksum` reports; force writes everything)."""
    sums = {} if force else installed_sums(nbt, [e['path'] for e in entries])
    skipped = 0
    for entry in entries:
        name = entry['path'].split('/')[-1]
        if sums.get(entry['path']) == (posix_cksum(entry['data']), len(entry['data'])):
            nbt.run("chmod %s '%s'" % (entry['mode'], entry['path']))
            log('  same  %-46s %8d bytes' % (name, len(entry['data'])))
            skipped += 1
            continue
        log('  write %-46s %8d bytes' % (name, len(entry['data'])))
        nbt.put(entry['data'], entry['path'], entry['mode'])
    return skipped


def install_plugin_folder(nbt, log, root, entries, force):
    """Plugins/NbtAndroidAuto: the loader and the manifest, nothing else. Left alone when it holds exactly these with
    the same content; else both are written into NbtAndroidAutoRT/plugin.new and swapped in with one command (two
    renames), so iDrive finds the old pair, no folder (it loads nothing) or the new pair, never one of each."""
    folder = root + PLUGIN_DIR
    names = sorted(e['path'].split('/')[-1] for e in entries)
    present = listing(nbt, folder)
    sums = {} if force else installed_sums(nbt, [e['path'] for e in entries])
    if sorted(present) == names and all(
            sums.get(e['path']) == (posix_cksum(e['data']), len(e['data'])) for e in entries):
        for name in names:
            log('  same  %-46s' % name)
        return
    staging, old = root + RT_DIR + '/plugin.new', root + RT_DIR + '/plugin.old'
    nbt.run("rm -rf '%s' '%s' && mkdir -p '%s'" % (staging, old, staging))
    for entry in entries:
        name = entry['path'].split('/')[-1]
        log('  write %-46s %8d bytes' % (name, len(entry['data'])))
        nbt.put(entry['data'], staging + '/' + name, entry['mode'])
    # one command: the head unit finishes it even if the connection drops right after
    nbt.run("(test ! -d '%s' || mv '%s' '%s') && mv '%s' '%s' && rm -rf '%s'" % (folder, folder, old, staging, folder, old))
    log('  %s: the loader and the manifest swapped in' % PLUGIN_DIR)


def install_srm(nbt, log, root, entries, force):
    """Bootstrap the global SRM files (guard and srm.cfg) before the guard can run the service next boot."""
    if not entries:
        raise InstallError(tr('srm_none'))
    log('SRM support:')
    write_files(nbt, log, entries, force)
    nbt.run("rm -f '%s'" % (root + SRM_HOOK_LEGACY), check=False)
    log(tr('srm_done'))


def queue_request(nbt, log, root, text):
    base = root + UPDATE_DIR
    nbt.run("mkdir -p '%s'" % base)
    nbt.put(text.encode('ascii'), base + '/request', '644')


def install(nbt, log, root='', force=False, slot=None, srm=False):
    nbt.root = root
    manifest = load_manifest()
    if manifest.get('layout') != 'slots':
        raise InstallError(tr('old_payload'))
    if srm and not any(e['target'] in SRM_FILES for e in manifest['files']):
        raise InstallError(tr('srm_none'))
    log('Package %s, %d files' % (manifest.get('version', '?'), len(manifest['files'])))
    preflight(nbt, log, root)
    if srm and nbt.run("test -d '%s'" % (root + SRM_DIR), check=False)[0] != 0:
        raise InstallError('SRM directory %s not found on the head unit.' % (root + SRM_DIR))
    nbt.run("chmod 700 '%s'" % (root + RT_DIR))
    request_slot = slot or 'auto'
    staged = staged_entries(manifest, request_slot, srm)
    log('Slot: ' + (tr('slot_auto') if request_slot == 'auto' else request_slot.upper()))
    # stage the complete package under UPDATE_DIR; the guard (SRM) or loader (normal) applies it before the
    # next start's plugin load. The request is written last; 'auto' is resolved there.
    base = root + UPDATE_DIR
    nbt.run("rm -r '%s'" % base, check=False)
    nbt.run("mkdir -p '%s'" % base)
    for directory in sorted({posixpath.dirname(posixpath.join(base, rel)) for rel, _, _ in staged}):
        nbt.run("mkdir -p '%s'" % directory)
    entries = [{'path': base + '/' + rel, 'mode': mode, 'data': data} for rel, mode, data in staged]
    write_files(nbt, log, entries, True)
    # bootstrap the files that have to exist before the service can run at the next boot
    boot_entries = [{'path': root + target, 'mode': mode, 'data': data}
                    for target, mode, data in bootstrap_entries(manifest, srm)]
    if srm:
        install_srm(nbt, log, root, boot_entries, force)
    else:
        install_plugin_folder(nbt, log, root, boot_entries, force)
    nbt.put(('install %s\n' % request_slot).encode('ascii'), base + '/request', '644')
    log(tr('slot_staged_auto') if request_slot == 'auto' else tr('slot_staged') % request_slot.upper())
    log(tr('done_install'))


def reads_requests(nbt, root=''):
    """The package on the head unit applies a queued request at its next start: the SRM guard is there, or the loader
    is one with the boot service (it names UPDATE_DIR; the loaders before it do not). The loader is read and looked
    through here: the head unit's own tools are not the same everywhere (the emulator's image has no grep)."""
    if nbt.run("test -f '%s'" % (root + SRM_GUARD), check=False)[0] == 0:
        return True
    code, data, _ = nbt.run("cat '%s/libNbtAndroidAuto.so'" % (root + PLUGIN_DIR), check=False)
    return code == 0 and posixpath.basename(UPDATE_DIR).encode('ascii') in data


def uninstall(nbt, log, root=''):
    nbt.root = root
    preflight_root = root + '/var/opt/hmi/data/rw'
    if nbt.run("test -d '%s'" % preflight_root, check=False)[0] != 0:
        raise InstallError('HMI data directory not found.')
    if not root:
        log('  stopping the Android Auto service')
        nbt.run('slay -f -Q -s TERM native_service', check=False)
        nbt.run('slay -f -Q -s TERM nbt_cluster', check=False)
        nbt.run('slay -f -Q -s TERM nbt_remote', check=False)
        time.sleep(3)
    if reads_requests(nbt, root):
        queue_request(nbt, log, root, 'uninstall\n')
        log(tr('done_uninstall'))
        return
    # a package from before the boot service (3e429a15, 2026-12): its loader reads no request (discussion 249: "it
    # says queued, you restart and nothing happens"). Removed here, as the installer of that time did.
    log('  a package from before the boot service: removed now')
    nbt.run("test -d '%s' && touch '%s/disabled'" % (root + RT_DIR, root + RT_DIR), check=False)
    if not root:
        nbt.run("rm -f '%s' '%s'" % (SLOT_LINK, SLOT_INFO), check=False)   # the loader's, in RAM
    for directory in (PLUGIN_DIR, RT_DIR, UPDATE_DIR):
        nbt.run("rm -r '%s'" % (root + directory), check=False)
        still = nbt.run("test -e '%s'" % (root + directory), check=False)[0] == 0
        log('  %s %s' % ('NOT removed' if still else 'removed', directory))
        if still:
            raise InstallError('Could not remove ' + directory)
    log(tr('done_uninstall_now'))

def pending_version(slot_info, slot_file, boot_log, slot_versions):
    """The version installed since this boot began, which only a reboot starts; None when the one running is the one
    installed. slot_info: the loader's file of this boot (running=, selected=; missing: no loader ran, as with a
    package from before the slots); slot_file: the slot file now; boot_log: boot.sh's log of this boot ("version V
    (slot-x)" at each start of it); slot_versions: the text of each slot's version file, by slot letter.
    (2026-12-13, issue 147 downstream: .31 installed without a reboot, so the saved logs were all of the old package.)"""
    info = dict(line.split('=', 1) for line in slot_info.splitlines() if '=' in line)
    now = 'b' if slot_file.strip().lower().startswith('b') else 'a'
    installed = (slot_versions.get(now) or '').strip().split('\n')[0].strip()
    if not installed:
        return None
    if 'running' not in info or info.get('selected') != now:
        return installed                 # no loader at this boot, or the slot file changed since: an install since
    started = [line.split()[1] for line in boot_log.splitlines() if line.startswith('version ') and len(line.split()) > 1]
    if info.get('running') == now and started and started[-1] != installed:
        return installed                 # the running slot was written again since
    return None                          # (running another slot than the selected one: the loader's fallback)


# What the saved zip should not carry, as it is made to be attached to a public report. Applied on the PC to every file of
# the zip; the head unit's own files stay as they are. The first rules and the idea are Kammelleon's (32909da). Shapes the
# logs have, no promise: privacy.txt in the zip names what was changed, and says to look through the rest.
# (what, pattern, replacement)
PRIVACY_RULES = [
    # the first three bytes stay: they name the maker
    ('device address', re.compile(rb'(?<![0-9A-Fa-f:-])((?:[0-9A-Fa-f]{2}[:-]){2}[0-9A-Fa-f]{2})(?:[:-][0-9A-Fa-f]{2}){3}'
                                  rb'(?![0-9A-Fa-f:-])'), rb'\1:xx:xx:xx'),
    # an IPv6 link-local address is made from the device address
    ('device address', re.compile(rb'(?i)(?<![0-9a-f:])fe80:[0-9a-f:]*[0-9a-f](?:%[0-9a-z]+)?'), rb'fe80::<removed>'),
    # aa_video_capture: [NAV] ... road='...' at the line's end; nbt_cluster: big arrow: ..., next: type 5 '...'. Its length
    # stays, for reports on names cut off in the cluster
    ('street name', re.compile(rb"(\[NAV\] [^\r\n]{0,300}? road=')([^\r\n]+)(')"), None),
    ('street name', re.compile(rb"(\[cluster\] big arrow: [^\r\n]{0,80}?, next: type -?[0-9]+ ')([^\r\n]+)(')"), None),
    # aa_wifi, nbt_wifi, nbt_carplay, cp_mdns; by default the name ends in the VIN's last 5
    ('Wi-Fi name', re.compile(rb'((?:\bssid=|\baccess point |\bwifi: |\bWi-Fi |\bmdns: |\bre-announced )")[^\r\n]+'
                              rb'("(?: ch=| up | on channel |, channel |, the head unit| \())'), rb'\1<removed>\2'),
    ("car's name with the VIN's last 5", re.compile(rb'(?<![A-Za-z0-9])BMW (?=[A-Z]{0,4}[0-9])[A-HJ-NPR-Z0-9]{5}'
                                                    rb'(?![A-Za-z0-9])'), rb'BMW xxxxx'),
    ('password', re.compile(rb'(?i)(?<![a-z])(passphrase|password|psk)("?[ \t]*[:=][ \t]*"?)[^\s",}]+'),
     rb'\1\2<removed>'),
    # a quotation mark in a name: up to the one with what follows a name in that line
    ('phone name', re.compile(rb'(?<![A-Za-z])name: "[^\r\n]*?"(?=, [A-Za-z]+: |[ \t]*[}\r\n]|$)'),
     rb'name: "<removed>"'),
    ('phone name', re.compile(rb'(?<![A-Za-z])iPhone "[^\r\n]*"(?= \()'), rb'iPhone "<removed>"'),
    # nbt_knob, the cluster's telephone lists: names and numbers
    ('telephone list', re.compile(rb'(\[Cluster\] (?:recent calls|favourites|incoming call|dialling|call|call ended) '
                                  rb'\([^)\r\n]*\), list [0-9A-Fa-f]{2}: )[^\r\n]*(?=; focus [0-9])'), rb'\1<removed>'),
    ('telephone number', re.compile(rb'(\[Cluster\] to the iPhone: dial )[^\r\n]*'), rb'\1<removed>'),
    ('telephone number', re.compile(rb'(\[Cluster\] push on "dial )[^\r\n]*(?=" \()'), rb'\1<removed>'),
    ('telephone number', re.compile(rb'(?i)(?<![a-z])(tel:)[+0-9(][0-9 ().%-]{3,}'), rb'\1<removed>'),
    ('telephone number', re.compile(rb'(?<![0-9A-Za-z])\+[0-9]{9,15}(?![0-9])'), rb'<number removed>'),
    ('pairing identifier', re.compile(rb'\bHostID [^\s)]+'), rb'HostID <removed>'),
    ('pairing identifier', re.compile(rb'(airplay: (?:new )?identity) [^\s,]+(?:, key [0-9A-Fa-f]+\.*)?'), rb'\1 <removed>'),
    ('pairing identifier', re.compile(rb'(pair-setup M5|pair-verify(?: done)?): iPhone [^\s,]+'), rb'\1: iPhone <removed>'),
    ('serial number', re.compile(rb'(?i)(?<![a-z])(serial(?:[ _]?number)?|udid|imei)("?[ \t]*[:=][ \t]*"?)[^\s",}]+'),
     rb'\1\2<removed>'),
    ('position', re.compile(rb'(?i)(?<![a-z])(lat(?:itude)?|lon(?:gitude)?|lng)("?[ \t]*[:=][ \t]*"?)-?[0-9]{1,3}\.'
                            rb'[0-9]{3,}'), rb'\1\2<removed>'),
    ('position', re.compile(rb'(\$G[A-Z](?:GGA|RMC|GLL),)[^\r\n]*'), rb'\1<removed>'),
    ('VIN', re.compile(rb'(?<![A-Za-z0-9])(?=[A-Z]*[0-9])(?=[0-9]*[A-Z])[A-HJ-NPR-Z0-9]{17}(?![A-Za-z0-9])'),
     rb'<VIN removed>'),
]


def scrub(data):
    """(data without what PRIVACY_RULES name, {what: how many places})"""
    counts = {}
    for what, pattern, replacement in PRIVACY_RULES:
        data, n = pattern.subn(replacement or (lambda found: b'%s<%d letters>%s' % (
            found.group(1), len(found.group(2).decode('utf-8', 'replace')), found.group(3))), data)
        if n:
            counts[what] = counts.get(what, 0) + n
    return data, counts


def save_logs(nbt, log, target_zip, root=''):
    nbt.root = root
    sources = []
    for directory in (root + RT_DIR + '/logs', root + RT_DIR + '/logs.prev', root + RT_DIR + '/snapshots'):
        if nbt.run("test -d '%s'" % directory, check=False)[0] == 0:
            sources += [directory + '/' + name for name in listing(nbt, directory)]
    sources += ['/fs/ram3/nbt-aa-plugin.log', '/fs/ram3/nbt-aa-boot.log', '/fs/ram3/nbt-aa-state', '/fs/ram3/nbt-cluster.log',
                NATIVE_DIR + '/native.log', NATIVE_DIR + '/wifi.log', NATIVE_DIR + '/wifi.log.1', NATIVE_DIR + '/iapgate.log', NATIVE_DIR + '/btlink.log', '/fs/ram3/nbt-keygen.log', SLOT_INFO, SRM_MARK, SRM_LOG, root + SRM_CFG, root + SLOT_FILE, root + RT_DIR + '/slot-a/version',
                root + RT_DIR + '/slot-b/version', root + UPDATE_DIR + '/request', root + UPDATE_DIR + '/slot/version', root + RT_DIR + '/vid.dpi', '/fs/ram3/nbt-reboot.log']
    # this boot's session logs as they are now, from RAM (2026-12-13): logs/ has only the copy boot.sh makes when the
    # state changes (<kind>-last.log: not the end of a session still running, and of two sessions only the last), and
    # knob-tail.log 200 lines, often only MOST traffic. Every session's (until 2026-12-24 the two newest: the one
    # that dropped was gone; about 1 MB an hour) and the end of knob.log. (With persistent logging they are in logs/ and
    # none is in RAM.)
    if not root:
        sources += [NATIVE_DIR + '/' + name for name in listing(nbt, NATIVE_DIR)
                    if name.startswith(('carplay-', 'nbt_decoder-', 'capture-')) and name.endswith('.log')]
    # after a restart (car 2026-12-15: "no signal", then a restart, none of it in the zip), what stays on flash: the
    # watchdog's report (wd_err_*: CPU use and every thread) in /var/dump, whose cores overview.txt only lists, and the
    # first and last snapshot of gpu-watch.sh's newest freeze folder (the graphics hang)
    for folder in ('/var/dump', '/var/dump/save'):
        sources += [folder + '/' + name for name in listing(nbt, folder) if name.endswith('.log')]
    freezes = sorted(n for n in listing(nbt, root + RT_DIR) if n.startswith('freeze-'))
    if freezes:
        folder = root + RT_DIR + '/' + freezes[-1]
        snaps = sorted(listing(nbt, folder))
        for snap in sorted({snaps[0], snaps[-1]}) if snaps else []:
            sources += [folder + '/' + snap + '/' + name for name in listing(nbt, folder + '/' + snap)]
    count = 0
    texts = {}
    changed = []                         # (file in the zip, {what was removed: how many places})
    # under another name until it is complete (2026-12-17: two ZIPs were copied off while the last entries, knob.log
    # and slog.txt, were still being read from the car: no directory, "not a zipfile")
    with zipfile.ZipFile(target_zip + '.part', 'w', zipfile.ZIP_DEFLATED) as archive:
        def add(name, data):
            data, counts = scrub(data)
            if counts:
                changed.append((name, counts))
            archive.writestr(name, data)

        for path in sources:
            code, data, _ = nbt.run("cat '%s'" % path, check=False)
            if code == 0:
                add(path.lstrip('/'), data)
                texts[path] = data.decode('utf-8', 'replace')
                count += 1
        if not root:
            code, data, _ = nbt.run("tail -4000 '%s/knob.log'" % NATIVE_DIR, check=False)
            if code == 0 and data:
                add(NATIVE_DIR.lstrip('/') + '/knob.log', data)
                count += 1
        pending = None if root else pending_version(
            texts.get(SLOT_INFO, ''), texts.get(SLOT_FILE, ''), texts.get('/fs/ram3/nbt-aa-boot.log', ''),
            {s: texts.get(RT_DIR + '/slot-%s/version' % s, '') for s in 'ab'})
        if not root and not pending and texts.get(UPDATE_DIR + '/request', '').startswith('install '):
            staged_ver = texts.get(UPDATE_DIR + '/slot/version', '').strip().split('\n')[0].strip()
            if staged_ver:
                pending = staged_ver
        _, data, _ = nbt.run('uname -a; ls -l %s %s/slot-a %s/slot-b %s /var/dump /var/dump/save; pidin 2>&1 | '
                             'grep -e native_service -e nbt_ -e NmeCmdLine; pidin ttimes; '   # CPU time per thread
                             'aps show -v'                                # and of BMW's CPU budgets, over 0.1, 1, 10 s
                             % (root + RT_DIR, root + RT_DIR, root + RT_DIR, root + PLUGIN_DIR),
                             check=False)
        if pending:
            data = ('installed, not running yet: %s\n' % pending).encode() + data
        add('overview.txt', data)
        # the system log as it is now, unfiltered: logs/slog-tail.txt keeps only display and audio lines, so the USB
        # (io-usb, vdev-medialaunch) and camera lines (DECODER.md: "missed frame mode on" before "NEW STREAM") were
        # never in a ZIP
        _, data, _ = nbt.run('sloginfo 2>/dev/null | tail -3000', check=False)
        add('slog.txt', data)
        if not root:
            # why BMW's audio manager refuses F3 and F6 (ERROR 42): they are the online music sources, ready only when
            # the media database has the OnlineEntertainment slot; and which io-amp input each zone plays into
            try:
                _, data, err = nbt.run(
                    '; '.join('LD_LIBRARY_PATH=/lib:/usr/lib /bin/qdbc -dmme "%s"' % q for q in (
                        'SELECT * FROM slots', 'SELECT * FROM outputdevices', 'SELECT * FROM zoneoutputs',
                        'SELECT * FROM _custom_info_', "SELECT slotid, available, active FROM mediastores WHERE slotid "
                        "IN (SELECT slotid FROM slots WHERE name = 'OnlineEntertainment')"))
                    + '; ls -l /mnt/quota/mm/OnlineEntertainment', timeout=20, check=False)
            except InstallError as exc:            # the database busy: the other logs are still worth saving
                data, err = b'', str(exc).encode()
            add('media.txt', data + err)
        archive.writestr('privacy.txt', '\n'.join(
            ['Personal data removed from the files of this zip while saving (the head unit keeps its files as they are).',
             'Only known kinds are found, and nothing inside hex dumps: please look through the files before posting them.',
             ''] + (['%s: %s' % (name, ', '.join('%s x%d' % item for item in sorted(counts.items())))
                     for name, counts in changed] or ['nothing found'])) + '\n')
    os.replace(target_zip + '.part', target_zip)
    log('%d files saved: %s' % (count, target_zip))
    log(tr('privacy_done') % sum(sum(counts.values()) for _, counts in changed))
    if pending:
        log(tr('logs_pending') % pending)


def _enet_source(nbt_host):
    """Local 169.254.x.x address facing the NBT (None if the route points elsewhere, e.g. a VPN), so direct ENET
    packets leave through the ENET adapter rather than Wi-Fi."""
    try:
        probe = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
        probe.connect((nbt_host, 9))
        ip = probe.getsockname()[0]
        probe.close()
        if ip.startswith('169.254.'):
            return ip
    except OSError:
        pass
    return None


def _discover_gateway(source, timeout=4.0):
    """HSFZ identification broadcast on UDP 6811 -> gateway IP, or None."""
    sock = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
    sock.setsockopt(socket.SOL_SOCKET, socket.SO_BROADCAST, 1)
    if source:
        try:
            sock.bind((source, 0))
        except OSError:
            pass
    sock.settimeout(timeout)
    try:
        sock.sendto(struct.pack('>IH', 0, 0x0011), ('169.254.255.255', 6811))
        _, addr = sock.recvfrom(512)
        return addr[0]
    except OSError:
        return None
    finally:
        sock.close()


def _recv_exact(sock, n, deadline):
    data = b''
    while len(data) < n:
        remaining = deadline - time.monotonic()
        if remaining <= 0:
            raise ConnectionError('timeout')
        sock.settimeout(remaining)
        try:
            chunk = sock.recv(n - len(data))
        except socket.timeout:
            raise ConnectionError('timeout')
        if not chunk:
            raise ConnectionError('the gateway closed the connection')
        data += chunk
    return data


def reset_from_laptop(host, log, kind=1, timeout=5.0):
    """Fallback reboot when SSH or nbt_reset is unavailable: discover the car's gateway via HSFZ 6811 broadcast and
    send UDS 11 01 (hardReset) for ECU 0x63 to port 6801, matching scripts/nbt_reset.py."""
    source = _enet_source(host)
    log(tr('gateway_searching'))
    gateway = _discover_gateway(source)
    if not gateway:
        raise InstallError(tr('gateway_none'))
    log(tr('gateway_found') % gateway)
    log(tr('reboot_via_gateway') % gateway)
    try:
        sock = socket.create_connection((gateway, 6801), timeout=timeout,
                                        source_address=(source, 0) if source else None)
    except OSError as exc:
        raise InstallError('cannot reach the gateway %s: %s' % (gateway, exc))
    try:
        payload = bytes([0xF4, 0x63, 0x11, kind])
        frame = struct.pack('>IH', len(payload), 0x0001) + payload
        sock.sendall(frame)
        retries = 0
        deadline = time.monotonic() + timeout
        while time.monotonic() < deadline:
            try:
                hdr = _recv_exact(sock, 6, deadline)
                length, ctrl = struct.unpack('>IH', hdr)
                if length > 4096:
                    raise InstallError('invalid HSFZ frame length (%d)' % length)
                body = _recv_exact(sock, length, deadline)
            except ConnectionError:
                break
            if ctrl == 0x0002:                    # gateway ack of our request
                continue
            if ctrl == 0x0012:                    # alive check -> reply with our tester address
                sock.sendall(struct.pack('>IHB', 1, 0x0013, 0xF4))
                continue
            if ctrl != 0x0001 or len(body) < 2:
                continue
            uds = body[2:]
            if uds[:2] == bytes([0x51, kind]):
                log('the head unit accepted the reset (51 %02X), it is rebooting now' % kind)
                return
            if len(uds) >= 3 and uds[0] == 0x7F and uds[1] == 0x11:
                if uds[2] == 0x78:                # responsePending: wait longer
                    deadline = time.monotonic() + timeout
                    continue
                if uds[2] == 0x21 and retries < 3:  # busyRepeatRequest: retry shortly
                    retries += 1
                    time.sleep(0.25)
                    sock.sendall(frame)
                    deadline = time.monotonic() + timeout
                    continue
                raise InstallError('the head unit refused the reset (7F 11 %02X)' % uds[2])
            raise InstallError('unexpected answer from the gateway: %s' % uds.hex(' '))
        raise InstallError('no answer from the gateway')
    finally:
        sock.close()


def ssh_reset(nbt, log):
    """Reboot through nbt_reset on the head unit (UDS 11 01 to 127.0.0.1:6801, also clears the running slot's
    unproven mark). Returns True on success, False if nbt_reset is not installed yet (exit 127)."""
    log(tr('rebooting'))
    transport = nbt.client.get_transport()
    channel = transport.open_session(timeout=20)
    channel.exec_command("R='%s'; S='%s'; test -x $S/nbt_reset || S=$R/slot-`sed 1q $R/slot 2>/dev/null`; "
                         "test -x $S/nbt_reset || S=$R; test -x $S/nbt_reset || exit 127; "
                         "LD_LIBRARY_PATH=/opt/sys/lib:/lib:/usr/lib $S/nbt_reset"
                         % (RT_DIR, SLOT_LINK))
    deadline = time.monotonic() + 30
    while time.monotonic() < deadline:
        if channel.exit_status_ready():
            code = channel.recv_exit_status()
            if code == 127:
                return False
            if code != 0:
                err = channel.recv_stderr(65536) if channel.recv_stderr_ready() else b''
                out = channel.recv(65536) if channel.recv_ready() else b''
                raise InstallError('nbt_reset failed (%d): %s' % (code, (out + err).decode('utf-8', 'replace')))
            break
        if channel.closed or not transport.is_active():
            break
        time.sleep(0.1)
    return True


def reboot(nbt, log, host=DEFAULT_HOST):
    """Reboot the head unit. Preferred: nbt_reset on the head unit over SSH (talks to 127.0.0.1:6801 and clears the
    running slot's unproven mark). Fallback when nbt is None or nbt_reset is not installed yet: direct HSFZ UDS 11 01
    over ENET through the car's gateway."""
    if nbt is not None:
        if ssh_reset(nbt, log):
            log(tr('rebooted'))
            return
        log(tr('reboot_no_bin'))
    reset_from_laptop(host, log)
    log(tr('rebooted'))


# --------------------------------------------------------------------------------------------------------------------
def find_port(host):
    """The SSH port that answers: 22, 31 (unlocked with HU Tool), 8000 (Settings > System > Developer Options)."""
    for port in (22, 31, 8000):
        try:
            socket.create_connection((host, port), timeout=3).close()
            return port
        except OSError:
            pass
    return 22


def default_state_dir():
    """Where the original-state records for an SSH open are kept, so a later close can restore the exact unit."""
    return os.path.join(os.path.expanduser('~'), '.nbt-aacp', 'ssh-state')


def run_ssh(args, log):
    """Open, close or read the NBT's SSH state over ENET (nbt_ssh_unlock). No password, no SSH: raw diagnostics."""
    if ssh is None:
        raise InstallError(tr('ssh_no_module'))
    try:
        if args.cli == 'ssh-state':
            state = ssh.ssh_state(host=args.host, gateway_ip=args.gateway, log=log)
            log(tr('ssh_state') % (state['debug'], state['port'], ' / '.join(state['identity'][:2])))
            return state
        if args.cli == 'ssh-open':
            out = ssh.unlock_ssh(host=args.host, gateway_ip=args.gateway,
                                 state_dir=args.state_dir or default_state_dir(), log=log)
            if out.get('already_open'):
                log(tr('ssh_open_already') % out['hu_ip'])
            else:
                log(tr('ssh_saved') % out['state_file'])
                log(tr('ssh_open_ok') % (out['hu_ip'], out['banner']))
            return out
        # ssh-close: restore the exact saved state when we have the record, else force the stock locked state
        if args.state_file:
            out = ssh.restore_ssh(host=args.host, gateway_ip=args.gateway, state_file=args.state_file, log=log)
        else:
            checked = ssh.ssh_state(host=args.host, gateway_ip=args.gateway, log=log)
            out = ssh.force_close_ssh(host=args.host, gateway_ip=args.gateway, expected=checked, log=log)
        log(tr('ssh_close_ok') % out['hu_ip'])
        return out
    except ssh.UnlockError as exc:
        raise InstallError(str(exc))


def perform(args, log):
    """The action named in args.cli, for the window and the command line alike."""
    if args.cli in ('ssh-open', 'ssh-close', 'ssh-state'):
        return run_ssh(args, log)
    if args.method == 'usb' and args.cli in ('install', 'uninstall'):
        if not args.drive:
            raise InstallError(tr('usb_need_target'))
        write_usb_update(args.drive, load_manifest(), args.slot, args.srm, args.cli, log, args.format, args.dry_run)
        return
    if args.cli == 'reboot' and args.dry_run:
        log('  dry run, no reboot')
        return
    if args.cli == 'reboot' and (args.method == 'usb' or paramiko is None or not (args.password or args.key)):
        reboot(None, log, args.host)                  # over the ENET cable, without SSH
        return
    if paramiko is None:
        raise InstallError(tr('no_paramiko'))
    nbt = Nbt(args.host, args.port or find_port(args.host), args.user, args.password or None, args.key, log, args.dry_run)
    try:
        if args.dry_run:
            log('DRY RUN: only commands that read are sent; everything else is printed')
        if args.cli == 'logs':
            save_logs(nbt, log, args.output or 'nbt-aa-logs-%s.zip' % time.strftime('%Y%m%d-%H%M%S'), args.root)
        elif args.cli == 'install':
            install(nbt, log, args.root, args.force, args.slot, args.srm)
        elif args.cli == 'uninstall':
            uninstall(nbt, log, args.root)
        else:
            reboot(nbt, log, args.host)
    finally:
        nbt.close()


def run_gui(args):
    import tkinter as tk
    from tkinter import filedialog, messagebox, scrolledtext, ttk

    # White, flat, rounded-card look (inspired by the ID4 apps' manager UI).
    P, C, LINE, FD = '#ffffff', '#fafaf9', '#e6e6e2', '#d6d6d0'
    TX, MU, AC = '#1d1d1b', '#6e6e68', '#1c69d4'
    ACBG, ACBD, BAD, BADBD = '#e7eef9', '#a9c7ec', '#b3261e', '#e7b4b0'
    UIF, MONO = 'Segoe UI', 'Cascadia Mono'
    W, H, M = 760, 904, 28
    R = W - M

    window = tk.Tk()
    window.title('NBT CarPlay / Android Auto Installer')
    window.configure(bg=P)
    window.resizable(False, False)
    window.geometry('%dx%d' % (W, H))
    canvas = tk.Canvas(window, width=W, height=H, bg=P, highlightthickness=0)
    canvas.pack(fill='both', expand=True)

    style = ttk.Style(window)
    try:
        style.theme_use('clam')
    except tk.TclError:
        pass
    style.configure('.', background=C, foreground=TX, font=(UIF, 10))
    style.configure('F.TLabel', background=C, foreground=MU, font=(UIF, 9))
    style.configure('F.TCheckbutton', background=C, foreground=TX, font=(UIF, 10))
    style.map('F.TCheckbutton', background=[('active', C)])
    style.configure('F.TEntry', fieldbackground=P, bordercolor=FD, lightcolor=FD, darkcolor=FD,
                    insertcolor=TX, relief='flat', padding=3)
    style.configure('F.TCombobox', fieldbackground=P, background=P, bordercolor=FD, arrowcolor=MU,
                    lightcolor=FD, darkcolor=FD, relief='flat', padding=3)
    style.map('F.TCombobox', fieldbackground=[('readonly', P)], background=[('readonly', P)])
    style.configure('F.Horizontal.TProgressbar', background=AC, troughcolor=C, bordercolor=LINE,
                    lightcolor=AC, darkcolor=AC)

    slots = {tr('slot_auto'): 'auto', 'A': 'a', 'B': 'b'}
    fields = {key: tk.StringVar(value=value) for key, value in (
        ('method', args.method), ('drive', args.drive or ''), ('host', args.host), ('password', ''),
        ('slot', {v: k for k, v in slots.items()}[args.slot or 'auto']), ('port', args.port or tr('port_auto')),
        ('user', args.user))}
    srm, more = tk.BooleanVar(value=args.srm), tk.BooleanVar()
    ssh_state_file = tk.StringVar(value=args.state_file or '')   # set after a successful Open SSH, so Close can restore
    messages, drives, working = queue.Queue(), {}, False
    log = messages.put                                # text for the log box, or a function for the window's own thread

    HINTS = {
        'drive': ('USB drive or folder', 'The USB stick to write the update to, or a folder to save the update file in.'),
        'host': ('NBT IP address', 'The head unit\u2019s address on the ENET cable. Usually found on its own.'),
        'password': ('Password', 'The head unit\u2019s root password for the SSH login.'),
        'slot': ('Slot', 'Which of the unit\u2019s two system slots to use. Auto picks the one not running.'),
        'port': ('Port', 'SSH port. Auto tries 22, then 31, then 8000.'),
        'user': ('User', 'SSH login name. Normally root.'),
        'srm': ('SRM install', 'Installs with SRM, so the car needs no REMOTE_HMI coding.'),
        'more': ('Advanced', 'Also shows the slot, and for the network way the port and user.'),
        'uninstall': ('Uninstall', 'Removes the plug-in from the head unit at the next restart.'),
        'logs': ('Diagnostic logs', 'Pulls the plug-in\u2019s logs over SSH into a zip, personal data stripped.'),
        'reboot': ('Reboot', 'Restarts the head unit over the ENET cable so a new install takes effect.'),
        'ssh-state': ('Check SSH', 'Reads whether SSH is open on the head unit, over the ENET cable.'),
        'ssh-open': ('Open SSH', 'Opens SSH over the ENET cable and saves the unit\u2019s original state first, '
                     'so Close can put it back.'),
        'ssh-close': ('Close SSH', 'Closes SSH again and restores the original state saved when it was opened.'),
    }

    def poly(cv, x1, y1, x2, y2, r, fill, outline, width=1, tags=''):
        cv.create_polygon(x1 + r, y1, x2 - r, y1, x2, y1, x2, y1 + r, x2, y2 - r, x2, y2, x2 - r, y2,
                          x1 + r, y2, x1, y2, x1, y2 - r, x1, y1 + r, x1, y1,
                          smooth=True, fill=fill, outline=outline, width=width, tags=tags)

    def card(x1, y1, x2, y2):
        poly(canvas, x1, y1, x2, y2, 12, C, LINE, tags='deco')

    # Small Apple-style info "i" with a dark hover tooltip (one shared pop-up).
    tip = tk.Toplevel(window)
    tip.withdraw()
    tip.overrideredirect(True)
    tip_f = tk.Frame(tip, bg=TX, padx=12, pady=9)
    tip_f.pack()
    tip_title = tk.Label(tip_f, bg=TX, fg='#ffffff', font=(UIF, 10, 'bold'), justify='left', anchor='w')
    tip_title.pack(fill='x')
    tip_body = tk.Label(tip_f, bg=TX, fg='#e6e6e2', font=(UIF, 9), justify='left', anchor='w', wraplength=250)
    tip_body.pack(fill='x')

    def hint(cx, cy, key):
        tag = 'h%d_%d' % (cx, cy)
        canvas.create_oval(cx - 5, cy - 5, cx + 5, cy + 5, outline='#cbcbc6', width=1, tags=('deco', tag))
        canvas.create_text(cx, cy + 1, text='i', fill='#9a9a94', font=('Georgia', 8, 'italic'), tags=('deco', tag))
        title, body = HINTS[key]

        def enter(_):
            tip_title.configure(text=title)
            tip_body.configure(text=body)
            tip.update_idletasks()
            tip.geometry('+%d+%d' % (window.winfo_rootx() + cx - 18, window.winfo_rooty() + cy + 14))
            tip.deiconify()
            tip.lift()
        canvas.tag_bind(tag, '<Enter>', enter)
        canvas.tag_bind(tag, '<Leave>', lambda _: tip.withdraw())

    def mkbtn(text, command, fg=TX, bg=P, outline=FD, bold=False):
        b = tk.Canvas(canvas, bg=P, highlightthickness=0, bd=0)
        b._text, b._state, b._command = text, 'normal', command
        b._fg, b._bg, b._outline, b._bold = fg, bg, outline, bold

        def draw(_=None):
            b.delete('all')
            w, h = b.winfo_width(), b.winfo_height()
            poly(b, 1, 1, w - 1, h - 1, 9, b._bg, b._outline)
            b.create_text(w // 2, h // 2, text=b._text, fill=MU if b._state == 'disabled' else b._fg,
                          font=(UIF, 10, 'bold' if b._bold else 'normal'))
        b._draw = draw
        b.bind('<Configure>', draw)
        b.bind('<Button-1>', lambda e: b.invoke())
        b.invoke = lambda: b._command() if b._state == 'normal' else None
        return b

    def pick(method):
        fields['method'].set(method)
        layout()

    def browse():
        folder = filedialog.askdirectory()
        if folder:
            fields['drive'].set(folder)

    seg = {'usb': mkbtn(tr('method_usb'), lambda: pick('usb')),
           'ssh': mkbtn(tr('method_ssh'), lambda: pick('ssh'))}
    rows = {}
    for key in ('drive', 'host', 'password', 'slot', 'port', 'user'):
        label = ttk.Label(canvas, text=tr(key), style='F.TLabel')
        if key in ('drive', 'slot'):
            inp = ttk.Combobox(canvas, textvariable=fields[key], values=list(slots) if key == 'slot' else [],
                               state='readonly', style='F.TCombobox', font=(UIF, 10))
        else:
            inp = ttk.Entry(canvas, textvariable=fields[key], show='*' if key == 'password' else '',
                            style='F.TEntry', font=(UIF, 10))
        rows[key] = [label, inp]
        if key == 'drive':
            rows[key].append(mkbtn(tr('browse'), browse))
    srm_c = ttk.Checkbutton(canvas, text=tr('srm'), variable=srm, style='F.TCheckbutton')
    more_c = ttk.Checkbutton(canvas, text=tr('more'), variable=more, command=lambda: layout(), style='F.TCheckbutton')
    primary = mkbtn(tr('install'), lambda: click('install'), fg=P, bg=TX, outline=TX, bold=True)
    buttons = {'install': primary,
               'uninstall': mkbtn(tr('uninstall'), lambda: click('uninstall')),
               'logs': mkbtn(tr('logs'), lambda: click('logs')),
               'reboot': mkbtn(tr('reboot'), lambda: click('reboot'))}
    ssh_buttons = {}
    for key, action, confirm, cols in (('ssh_check', 'ssh-state', None, (P, TX, FD)),
                                       ('ssh_open', 'ssh-open', 'confirm_ssh_open', (ACBG, AC, ACBD)),
                                       ('ssh_close', 'ssh-close', 'confirm_ssh_close', (P, BAD, BADBD))):
        bg, fg, ob = cols
        ssh_buttons[action] = mkbtn(tr(key), lambda a=action, c=confirm: ssh_click(a, c), fg=fg, bg=bg, outline=ob)
    progress = ttk.Progressbar(canvas, mode='indeterminate', style='F.Horizontal.TProgressbar')
    output = scrolledtext.ScrolledText(canvas, state='disabled', wrap='word', font=(MONO, 9),
                                       bg=C, fg=MU, bd=0, relief='flat', highlightthickness=0, padx=8, pady=6)

    def layout():
        """Draw the window and show only the fields the chosen way needs."""
        usb = fields['method'].get() == 'usb'
        canvas.delete('deco')
        for widgets in rows.values():
            for widget in widgets:
                widget.place_forget()

        canvas.create_text(M, 36, anchor='w', fill=TX, font=(UIF, 19, 'bold'), tags='deco',
                           text='NBT CarPlay / Android Auto Installer')
        canvas.create_text(M, 64, anchor='w', fill=MU, font=(UIF, 10), tags='deco',
                           text='Install CarPlay and Android Auto on the NBT head unit. Pick how to connect, then install.')
        poly(canvas, R - 150, 24, R, 50, 13, P, LINE, tags='deco')
        canvas.create_oval(R - 138, 33, R - 130, 41, fill='#b9b9b3', outline='', tags='deco')
        canvas.create_text(R - 124, 37, anchor='w', fill=MU, font=(UIF, 9), tags='deco', text='Not connected')

        seg['usb'].place(x=M, y=92, width=130, height=36)
        seg['ssh'].place(x=M + 138, y=92, width=180, height=36)
        for key, b in seg.items():
            on = key == fields['method'].get()
            b._bg, b._fg, b._outline = (TX, P, TX) if on else (P, TX, FD)
            b._draw()

        # Install card
        canvas.create_text(M, 156, anchor='w', fill=TX, font=(UIF, 11, 'bold'), tags='deco', text='Install')
        top = 168
        keys = ['drive'] if usb else ['host', 'password']
        if more.get():
            keys += ['slot'] if usb else ['slot', 'port', 'user']
        card_h = 20 + len(keys) * 36 + 26 + 26 + 8
        bottom = top + card_h
        card(M, top, R, bottom)
        ry = top + 16
        fx = M + 180
        for key in keys:
            right = R - 18
            if key == 'drive':
                rows['drive'][2].place(x=right - 74, y=ry + 3, width=74, height=24)
                right -= 82
            rows[key][0].place(x=M + 18, y=ry + 7)
            poly(canvas, fx, ry, right, ry + 28, 8, P, FD, tags='deco')
            rows[key][1].place(x=fx + 6, y=ry + 4, width=right - fx - 12)
            hint(fx - 14, ry + 14, key)
            ry += 36
        srm_c.place(x=M + 18, y=ry)
        hint(R - 20, ry + 8, 'srm')
        ry += 26
        more_c.place(x=M + 18, y=ry)
        hint(R - 20, ry + 8, 'more')

        primary.place(x=M, y=bottom + 16, width=R - M, height=42)
        primary._text = tr('usb_write' if usb else 'install')
        primary._draw()
        if working:
            progress.place(x=M, y=bottom + 62, width=R - M, height=6)
        else:
            progress.place_forget()
        y = bottom + 16 + 42 + 24

        # Head unit card
        canvas.create_text(M, y, anchor='w', fill=TX, font=(UIF, 11, 'bold'), tags='deco', text='Head unit')
        y += 12
        card(M, y, R, y + 70)
        bw = (R - M - 36 - 16) // 3
        for i, action in enumerate(('uninstall', 'logs', 'reboot')):
            x = M + 18 + i * (bw + 8)
            buttons[action].place(x=x, y=y + 18, width=bw, height=36)
            hint(x + bw - 15, y + 18 + 18, action)
        y += 70 + 24

        # SSH-over-ENET card (independent of the install way; both methods)
        canvas.create_text(M, y, anchor='w', fill=TX, font=(UIF, 11, 'bold'), tags='deco', text='SSH access over ENET')
        y += 12
        card(M, y, R, y + 88)
        canvas.create_text(M + 18, y + 26, anchor='w', fill=MU, font=(UIF, 9), tags='deco',
                           text='Open or close the head unit\u2019s SSH over the ENET cable. No password \u2014 raw diagnostics.')
        bw2 = (R - M - 36 - 16) // 3
        for i, action in enumerate(('ssh-state', 'ssh-open', 'ssh-close')):
            x = M + 18 + i * (bw2 + 8)
            ssh_buttons[action].place(x=x, y=y + 46, width=bw2, height=36)
            ssh_buttons[action]._draw()
            hint(x + bw2 - 15, y + 46 + 18, action)
        y += 88 + 24

        # Log card (fills the rest)
        canvas.create_text(M, y, anchor='w', fill=TX, font=(UIF, 11, 'bold'), tags='deco', text='Log')
        y += 12
        card(M, y, R, H - 24)
        output.place(x=M + 8, y=y + 8, width=R - M - 16, height=H - 24 - y - 16)

        # states
        for action, button in buttons.items():
            button._state = 'disabled' if working or (usb and action == 'logs') else 'normal'
            button._draw()
        for button in ssh_buttons.values():
            button._state = 'disabled' if working or ssh is None else 'normal'
            button._draw()

    def find_drives():
        """Every 2 s: a stick plugged in now is chosen by itself, the chosen one stays."""
        nonlocal drives
        if not working:
            found = {'%s  %s  (%.0f GB, %s)' % (d['root'], d['label'], d['total'] / 1e9, d['fs']): d for d in usb_drives()}
            chosen = fields['drive'].get()
            if found != drives:
                rows['drive'][1].configure(values=list(found))
                if chosen in drives or not chosen:
                    root = drives.get(chosen, {}).get('root')
                    fields['drive'].set(next((k for k, d in found.items() if d['root'] == root), next(iter(found), '')))
                drives = found
        window.after(2000, find_drives)

    def pump():
        while not messages.empty():
            item = messages.get()
            if callable(item):
                item()
                continue
            output.configure(state='normal')
            output.insert('end', item + '\n')
            output.see('end')
            output.configure(state='disabled')
        window.after(100, pump)

    def start(action, **extra):
        nonlocal working
        values = {key: var.get().strip() if key != 'password' else var.get() for key, var in fields.items()}
        drive = drives.get(fields['drive'].get())
        values.update(cli=action, srm=srm.get(), slot=slots[values['slot']], format=False,
                      port=int(values['port']) if values['port'].isdecimal() else None)
        if drive:
            values['drive'] = drive['root']
            if values['method'] == 'usb' and action in ('install', 'uninstall') and drive['fs'] != FAT32:
                if not messagebox.askyesno(APP_NAME, tr('confirm_format') % fields['drive'].get(), icon='warning',
                                           default='no'):
                    return
                values['format'] = True
        job = argparse.Namespace(**{**vars(args), **values, **extra})
        working = True
        layout()
        progress.start()
        log('--- %s %s' % (time.strftime('%H:%M:%S'), tr('busy')))

        def work():
            done = False
            try:
                result = perform(job, log)
                done = True
                if isinstance(result, dict) and result.get('state_file'):   # a successful Open SSH: remember it for Close
                    path = result['state_file']
                    log(lambda: ssh_state_file.set(path))
            except InstallError as exc:
                log('%s: %s' % (tr('error'), exc))
            except Exception as exc:                  # unexpected: show it instead of dying silently
                log('%s: %s: %s' % (tr('error'), type(exc).__name__, exc))
            log(lambda: finished(job, done))

        threading.Thread(target=work, daemon=True).start()

    def finished(job, done):
        nonlocal working
        working = False
        progress.stop()
        layout()
        if done and job.method == 'ssh' and job.cli in ('install', 'uninstall') and \
                messagebox.askyesno(APP_NAME, tr('ask_reboot')):
            start('reboot')

    def ssh_click(action, confirm):
        if confirm and not messagebox.askyesno(APP_NAME, tr(confirm)):
            return
        extra = {}
        if action == 'ssh-open':
            extra['state_dir'] = default_state_dir()
        if action == 'ssh-close' and ssh_state_file.get():
            extra['state_file'] = ssh_state_file.get()     # restore the exact unit we opened; else a forced close
        start(action, **extra)

    def click(action):
        if action in ('uninstall', 'reboot') and not messagebox.askyesno(APP_NAME, tr('confirm_' + action)):
            return
        if action != 'logs':
            start(action)
            return
        target = filedialog.asksaveasfilename(defaultextension='.zip',
                                              initialfile='nbt-aa-logs-%s.zip' % time.strftime('%Y%m%d-%H%M%S'))
        if target:
            start('logs', output=target)

    try:
        manifest = json.loads((payload_dir() / 'manifest.json').read_text(encoding='utf-8'))
        log('Package: %s (%d files)' % (manifest.get('version', '?'), len(manifest['files'])))
    except Exception as exc:
        log('%s: payload: %s' % (tr('error'), exc))
    if paramiko is None:
        log(tr('no_paramiko'))
    layout()
    find_drives()
    pump()
    window.mainloop()


def main():
    parser = argparse.ArgumentParser(description=APP_NAME)
    parser.add_argument('--cli', choices=['install', 'uninstall', 'logs', 'reboot', 'ssh-state', 'ssh-open',
                                           'ssh-close'], help='run without a window')
    parser.add_argument('--host', default=DEFAULT_HOST)
    parser.add_argument('--port', type=int, help='SSH port (default: the first of 22, 31 and 8000 that answers)')
    parser.add_argument('--user', default='root')
    parser.add_argument('--output', help='logs: target zip file')
    parser.add_argument('--force', action='store_true', help='install: write every file, also the unchanged ones')
    parser.add_argument('--dry-run', action='store_true',
                        help='send only the commands that read; print the ones that would change something')
    parser.add_argument('--method', choices=['ssh', 'usb'],
                        help='ssh (head unit, default with --cli) or usb (write a SWIP update to --drive; reboot without SSH)')
    parser.add_argument('--slot', type=str.lower, choices=['a', 'b', 'auto'],
                        help='install: slot A, B or auto (the one not in use/default)')
    parser.add_argument('--srm', action='store_true',
                        help='install: also write the SRM support (/var/opt/sys/libnbt_aa_guard.so, srm.cfg; hook is in the slot)')
    parser.add_argument('--drive',
                        help='USB method: target drive root (E:) or folder to receive the generated update file')
    parser.add_argument('--format', action='store_true',
                        help='USB method: format the target drive as FAT32 first (erases it)')
    parser.add_argument('--gateway', help='SSH open/close: the ENET gateway IP (default: found by broadcast)')
    parser.add_argument('--state-dir', dest='state_dir',
                        help='SSH open: folder for the saved original-state record (default: ~/.nbt-aacp/ssh-state)')
    parser.add_argument('--state-file', dest='state_file',
                        help='SSH close: restore the exact unit from this saved original-state record')
    # development only: key login and installing below a test directory (e.g. in a QNX build VM)
    parser.add_argument('--key', help=argparse.SUPPRESS)
    parser.add_argument('--root', default='', help=argparse.SUPPRESS)
    args = parser.parse_args()
    args.password = None
    if not args.cli:
        args.method = args.method or 'usb'
        run_gui(args)
        return
    if args.cli == 'logs' or not args.method:
        args.method = 'ssh'
    try:
        no_password = args.cli in ('ssh-state', 'ssh-open', 'ssh-close') or (args.cli == 'reboot' and args.dry_run)
        if args.method == 'ssh' and paramiko and not args.key and not no_password:
            args.password = getpass.getpass('%s %s@%s: ' % (tr('password'), args.user, args.host))
        perform(args, print)
    except InstallError as exc:
        sys.exit('%s: %s' % (tr('error'), exc))


if __name__ == '__main__':
    main()
