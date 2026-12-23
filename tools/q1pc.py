#!/usr/bin/env python3
"""What the PC app does on its page "My headset", without the app: the calls themselves, for Windows and Linux, to copy into it and
to test the headset's side (device/quest1-pc.py). Over the USB cable. docs/pc-access.md explains each one.

    q1pc.py pair                 this PC's key given to the headset, the headset's keys learnt
    q1pc.py state                on | starting or off | nothing
    q1pc.py mount | unmount      its files as a disk: a drive letter on Windows, a mounted place on Linux (gvfs)
    q1pc.py open                 the same, in the file explorer
    q1pc.py shell                a terminal in the headset
    q1pc.py run COMMAND...       one command in the headset
        [--dir FOLDER]           the app's own folder (key, the headset's keys)

Nothing is written outside that folder: not the user's ~/.ssh, not their known_hosts, no saved password."""
import argparse
import json
import os
import shutil
import socket
import subprocess
import sys
import time

USB = "192.168.77.1"
PAIR_PORT = 8078
WIN = os.name == "nt"
# Windows' own ssh, not one of Git's or another that comes first in the PATH
SSH = os.path.join(os.environ["SystemRoot"], "System32", "OpenSSH", "ssh") if WIN else "ssh"
NO_WINDOW = 0x08000000 if WIN else 0


class Headset:
    def __init__(self, folder):
        self.dir = os.path.abspath(folder)
        # (on Windows a mode of 0o700 gives the folder rights that ssh refuses for the key in it)
        os.makedirs(self.dir, exist_ok=True) if WIN else os.makedirs(self.dir, mode=0o700, exist_ok=True)
        self.key = os.path.join(self.dir, "id_ed25519")
        self.known = os.path.join(self.dir, "known_hosts")
        self.drive = os.path.join(self.dir, "mounted")
        self.mounted = ""
        if os.path.exists(self.drive):
            with open(self.drive, encoding="utf-8") as f:
                self.mounted = f.read()

    # --- ssh --------------------------------------------------------------------------------------------------------------
    def ssh_args(self, host, *more):
        """The headset's keys are looked up in the app's own file, under a name of ours: another headset is refused without a
        question (pair again). -F none: the user's own ssh settings stay out."""
        o = [SSH, "-F", "none", "-i", self.key, "-o", "IdentitiesOnly=yes", "-o", "HostKeyAlias=quest1",
             # (quotes inside the option: ssh cuts this one at spaces, and a Windows user name can have some)
             "-o", 'UserKnownHostsFile "%s"' % self.known.replace("\\", "/"), "-o", "GlobalKnownHostsFile=none",
             "-o", "StrictHostKeyChecking=yes", "-o", "UpdateHostKeys=no", "-o", "ConnectTimeout=5",
             "-o", "ServerAliveInterval=15"]
        return o + list(more) + ["root@" + host]

    def run(self, host, *cmd):
        r = subprocess.run(self.ssh_args(host, "-T", "-o", "BatchMode=yes") + list(cmd), stdin=subprocess.DEVNULL,
                           capture_output=True, text=True, encoding="utf-8", errors="replace", creationflags=NO_WINDOW)
        if r.returncode:
            raise RuntimeError(r.stderr.strip() or "ssh: %d" % r.returncode)
        return r.stdout

    def pair(self, address=(USB, PAIR_PORT)):
        if not os.path.exists(self.key):
            subprocess.run([SSH + "-keygen", "-q", "-t", "ed25519", "-N", "", "-C", "quest1-app", "-f", self.key], check=True,
                           creationflags=NO_WINDOW)
        with open(self.key + ".pub", encoding="utf-8") as f:
            pub = f.read().strip()
        with socket.create_connection(address, timeout=5) as s:
            s.settimeout(15)
            s.sendall(pub.encode() + b"\n")
            info = json.loads(s.makefile("r", encoding="utf-8").readline())
        if "error" in info:
            raise RuntimeError(info["error"])
        with open(self.known, "w", encoding="utf-8", newline="\n") as f:
            f.write("".join("quest1 %s\n" % k for k in info["hostkeys"]))
        return info

    # --- the disk ------------------------------------------------------------------------------------------------------------
    def mount(self, host):
        if WIN and self.mounted and os.path.isdir(self.mounted + "\\"):
            return self.mounted
        s = json.loads(self.run(host, "quest1-pc", "share", "open"))
        where = win_mount(host, s) if WIN else gio_mount(host, s)
        self.save(where)
        return where

    def unmount(self, host):
        """The drive goes, then the headset's port is closed: nothing is left there."""
        if self.mounted:
            win_unmount(self.mounted) if WIN else subprocess.run(["gio", "mount", "-u", self.mounted], check=True)
            self.save("")
        self.run(host, "quest1-pc", "share", "close")

    def save(self, where):
        self.mounted = where
        with open(self.drive, "w", encoding="utf-8") as f:
            f.write(where)


def port_open(host, port, timeout=1.5):
    try:
        socket.create_connection((host, port), timeout=timeout).close()
        return True
    except OSError:
        return False


def state(host=USB):
    """What answers on the cable. Nothing: no cable, a headset asleep, or switched off without charging."""
    if port_open(host, 22):
        return "on"
    return "starting or off" if port_open(host, 23) else "nothing"


# --- Windows ---------------------------------------------------------------------------------------------------------------------
def win_mount(host, share):
    """A drive letter, for this session only: without CONNECT_UPDATE_PROFILE and CONNECT_CMD_SAVECRED, Windows keeps neither the
    drive nor the password. The app must run as the user, not elevated: an administrator's drives are not the Explorer's."""
    import ctypes
    from ctypes import wintypes

    class NETRESOURCEW(ctypes.Structure):
        _fields_ = [("dwScope", wintypes.DWORD), ("dwType", wintypes.DWORD), ("dwDisplayType", wintypes.DWORD),
                    ("dwUsage", wintypes.DWORD), ("lpLocalName", wintypes.LPWSTR), ("lpRemoteName", wintypes.LPWSTR),
                    ("lpComment", wintypes.LPWSTR), ("lpProvider", wintypes.LPWSTR)]
    remote = r"\\%s\%s" % (host, share["share"])
    letters, end = list("QRSTUVWXYZPONMLKJIHGFE"), time.time() + 40
    while letters:
        c = letters[0]
        if ctypes.windll.kernel32.GetLogicalDrives() >> (ord(c) - 65) & 1:
            letters.pop(0)
            continue
        nr = NETRESOURCEW(dwType=1, lpLocalName=c + ":", lpRemoteName=remote)
        rc = ctypes.windll.mpr.WNetAddConnection2W(ctypes.byref(nr), share["password"], share["user"], 4)  # CONNECT_TEMPORARY
        if rc == 0:
            return c + ":"
        if rc in (85, 1202):  # taken after all (a remembered drive that is not connected)
            letters.pop(0)
        elif rc in (53, 64, 67, 1203) and time.time() < end:
            # after the cable was out Windows answers from what it remembers, for some 20 s
            time.sleep(2)
        else:
            raise ctypes.WinError(rc)
    raise RuntimeError("no free drive letter")


def win_unmount(letter):
    import ctypes
    rc = ctypes.windll.mpr.WNetCancelConnection2W(letter, 0, False)  # not forced: 2401 = files are open on it
    if rc not in (0, 2250):
        raise ctypes.WinError(rc)


# --- Linux -----------------------------------------------------------------------------------------------------------------------
def gio_mount(host, share):
    url = "smb://%s@%s/%s" % (share["user"], host, share["share"].replace(" ", "%20"))
    # asks for the domain, then the password
    r = subprocess.run(["gio", "mount", url], input="WORKGROUP\n%s\n" % share["password"], capture_output=True, text=True, encoding="utf-8", errors="replace")
    if r.returncode and "already mounted" not in r.stderr:
        raise RuntimeError(r.stderr.strip())
    return url


# --- what the two buttons open ------------------------------------------------------------------------------------------------------
def open_folder(where):
    if WIN:
        os.startfile(where + "\\")
    else:
        subprocess.Popen(["xdg-open", where])


def open_shell(h, host):
    cmd = h.ssh_args(host, "-t")
    if WIN:  # a console of its own: Windows opens it in the terminal the user chose (Windows Terminal on Windows 11)
        subprocess.Popen(cmd, creationflags=0x10)  # CREATE_NEW_CONSOLE
        return
    for t in (["xdg-terminal-exec"], ["konsole", "-e"], ["gnome-terminal", "--"], ["kgx", "--"], ["ptyxis", "--"],
              ["xfce4-terminal", "-x"], ["x-terminal-emulator", "-e"], ["xterm", "-e"]):
        if shutil.which(t[0]):
            subprocess.Popen(t + cmd, start_new_session=True)
            return
    raise RuntimeError("no terminal found")


def main():
    ap = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    ap.add_argument("command", choices=("pair", "state", "mount", "unmount", "open", "shell", "run"))
    ap.add_argument("args", nargs=argparse.REMAINDER)
    base = os.environ.get("LOCALAPPDATA") or os.environ.get("XDG_DATA_HOME") or os.path.expanduser("~/.local/share")
    ap.add_argument("--dir", default=os.path.join(base, "Quest1-SteamOS"))
    ap.add_argument("--host", default=USB, help="for tests")
    a = ap.parse_args()
    h = Headset(a.dir)
    if a.command == "pair":
        print(json.dumps(h.pair((a.host, PAIR_PORT))))
    elif a.command == "state":
        print(state(a.host))
    elif a.command == "unmount":
        h.unmount(a.host)
    elif a.command == "run":
        print(h.run(a.host, *a.args), end="")
    elif a.command == "shell":
        open_shell(h, a.host)
    else:
        where = h.mount(a.host)
        print(where)
        if a.command == "open":
            open_folder(where)


if __name__ == "__main__":
    main()
