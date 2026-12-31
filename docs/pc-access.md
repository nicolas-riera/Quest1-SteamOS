# The headset from its owner's PC: its files as a disk, a terminal

The PC app's page "Headset", for a headset that runs SteamOS, has two buttons: one opens the headset's files in the PC's own file
explorer, like a disk; the other opens a terminal of the PC in the headset. Both over the USB cable only, and nothing runs on the
headset for them while the app does not use them (the user, 2026-12-23).

| | |
| --- | --- |
| `device/holo-pc-access.sh`, `device/quest1-pc.py` | the headset's side: the sockets, and `quest1-pc`, the command the app runs |
| `device/quest1-saves.py` | the saves of Encore's games, a tar in or out over ssh ([quest-games.md](quest-games.md), "The saves of the games") |
| `src/smblinks/` | a folder deleted from the PC takes its symbolic links with it, never what they point to |
| `tools/q1pc.py` | the PC's side without the app, for Windows and Linux: every call below, to copy into the app |
| `tests/test_pc_access.py` | who gets in, what the disk is made of, what the page shows |

## Design (2026-12-23)

- **The disk is SMB** (Samba): Windows and the Linux desktops open it by themselves, with a drive letter on Windows. The app asks for
  it over ssh (`quest1-pc share open`); until then the port is closed. systemd listens, and starts `quest1-pc serve share` at the first
  connection: one smbd per connection, and it ends 10 s after the last one. A connection that did nothing for 5 to 6 minutes and has no
  file open is ended too; Windows makes a new one when the drive is used again. `share close` ends everything and forgets the password.
- **No question to the user.** The headset makes a password for this boot, in memory only, and hands it to the app over ssh.
  Windows 11 refuses a share without one, and wants signed packets: both are its defaults, no setting of the PC is changed.
- **At its root**, `home`, `system` (the running system), `storage` (the whole `userdata`) and each other partition with a file
  system: `persist`, `private`, `vision`, `modem_a`, `modem_b`, `logfs`. The others (boot images, firmware) hold no files.
- **Windows must not take it for a read-only disk.** Its root is mounted read-only, so that nothing lands beside the folders, and Samba
  reported that for the whole disk: Cut, Rename and Delete were missing from the Explorer's menu everywhere, though a program could do all
  three (the owner, 2026-12-24). `src/smblinks` takes the mark away.
- **Everything can be written**: the headset is its owner's. A new file belongs to whom its folder belongs, so what is copied into
  `home` is Steam's user's. Not Meta's firmware and calibration (`persist`, `private`, `vision`, `modem_a`, `modem_b`): the kernel keeps
  them read-only since 2026-12-24 (`device/holo-android-modem.sh`), for this share as for everything else. Next to an Android still installed (the development layout) that Android's partitions are read-only.
- **The cable only**: each socket is bound to `usb0` (`BindToDevice=`). The address is not enough: Linux takes a connection to
  192.168.77.1 that comes in by the Wi-Fi.
- **The cable is what proves the owner.** The first time, the app sends its public key to port 8078 and gets the headset's own keys
  back. No question, no password, nothing to do at install time, and the same again for a second PC or after a new installation. Whoever
  holds the cable was root already, by the serial console and the rescue shell.

- **The sockets start with `usb0`**, whenever it comes (`WantedBy=sys-subsystem-net-devices-usb0.device`), and the start never waits for
  them. `BindToDevice=` makes a socket wait for the device: wanted by `sockets.target`, they held the whole start for 90 s, then,
  with a limit of 10 s, they were given up at the first start of an installation, where `usb0` came at 24 s: the app said that the headset does
  not answer. Checked with udev 20 s late: both sockets listen at 25.8 and 27.4 s.

### Partitions

Each smbd runs in a mount namespace of its own, where the disk's root is put together: no other program sees these
mounts, and they go with the connection. What is mounted already is shown from there; the rest is mounted for the connection. A
file system that one of our services holds read-only becomes writable through this mount alone, the service's own mount stays
read-only. `/proc`, `/sys`, `/dev` and `/run` stay out.

### Symbolic links are not shown

SMB clients see through links. With Samba following them, deleting a folder in Windows deleted what a link in it pointed to (tried on
2026-12-23), and every Proton prefix has a link to `/`. So links are not followed, which hides them: `/lib` or `~/.steam/steam` are not in
the listing, the folders they lead to are (`/usr/lib`, `~/.local/share/Steam`). Samba then refuses to delete a folder that still
holds one; `libquest1_smblinks.so`, preloaded into smbd, lets the links go with their folder.

## What the app calls

`tools/q1pc.py` does all of it. The app must run as the user, not as administrator: a drive made by an elevated program is not in the
user's Explorer.

`192.168.77.1` below is the cable's: a PC with another network at these addresses needs more to get there
([app.md](app.md#another-network-with-the-headsets-addresses-2026-12-30-issue-276)).

**The first time** (or when ssh answers "Permission denied" or "Host key verification failed"; not ssh again before: after a few
refused keys sshd turns the PC away for 20 s and more):

1. `ssh-keygen -q -t ed25519 -N "" -f <app>/id_ed25519`, once;
2. TCP to `192.168.77.1:8078`: the public key and a newline out, one line of JSON in: `{"name", "version", "hostkeys": [...],
   "asleep"}`;
3. `<app>/known_hosts` becomes one line `quest1 <key>` per host key.

**ssh**, always with these options: the user's own ssh settings and `known_hosts` are neither read nor written, and another headset is
refused without a question:

```
ssh -F none -i <app>/id_ed25519 -o IdentitiesOnly=yes -o HostKeyAlias=quest1 -o 'UserKnownHostsFile "<app>/known_hosts"'
    -o GlobalKnownHostsFile=none -o StrictHostKeyChecking=yes -o UpdateHostKeys=no -o ConnectTimeout=5 root@192.168.77.1
```

(the inner quotes of `UserKnownHostsFile` are part of the option, for a path with spaces). On Windows,
`%SystemRoot%\System32\OpenSSH\ssh.exe` by its full path: Git's ssh can come first in the PATH, and reads quotes differently.

| | Windows | Linux |
| --- | --- | --- |
| Open the disk | ssh `quest1-pc share open` gives `{"share", "user", "password"}`; `WNetAddConnection2W("Q:", \\192.168.77.1\Oculus Quest, password, user, CONNECT_TEMPORARY)` with a free letter | the same; `gio mount "smb://steamos@192.168.77.1/Oculus%20Quest"`, the domain (`WORKGROUP`) and the password on its standard input |
| Show it | `ShellExecute("Q:\")` | `xdg-open` of the folder GVfs shows it as (`gio info`, "local path"), of the address without one |
| Eject | `WNetCancelConnection2W("Q:", 0, FALSE)` (error 2401: a file is open on it), then ssh `quest1-pc share close` | `gio mount -u`, then the same |
| Terminal | `CreateProcess("ssh -t ...", CREATE_NEW_CONSOLE)`: it opens in the terminal the user chose | `xdg-terminal-exec`, `$TERMINAL`, else `konsole -e`, `gnome-terminal --`, ... with `ssh -t ...` |
| The page | ssh `quest1-pc state`, 0.6 s with ssh (0.1 s on the headset): below | the same |
| Is it there? | TCP to 22: on. Only 23: starting, or off and charging. Neither: no cable, asleep, or off | the same |

- **Opening again after the cable was out:** Windows answers 1203, 64 or 53 from what it remembers, for some 20 s: try again every 2 s
  before showing an error.
- **The folder of the key:** made with the user's ordinary rights. ssh.exe refuses a key others can read, and also one in a folder made
  by Python's `os.makedirs(mode=0o700)`.

`quest1-pc state`: `battery` (%), `charging` (power comes in, also when full), `used` and `size` (bytes, of the whole storage), `asleep`,
and the versions of the system ([updates.md](updates.md)): `version` and its `release` (`1.2.3`), `previous` and `previous_release`,
`next` (made, starts at the next restart), `failed` (its release, or its id: tried and not kept). `""` for what there is not: the
test version and one made from a folder have no release, the development layout has no versions.

## Linux and macOS (2026-12-24)

**The files, Linux.** GVfs mounts the share, with the password on a pipe, and shows it as a folder
(`/run/user/1000/gvfs/smb-share:...`): the app opens that folder, so Dolphin and every other file manager can, without a question. A share left
from before the headset restarted holds the password of then: when it does not list any more, it is unmounted and mounted again. A PC without
GVfs or its SMB part gets the names of the packages for its distribution (Debian and Ubuntu: `gvfs-backends`, `gvfs-fuse`, `libglib2.0-bin`;
Fedora: `gvfs-smb`, `gvfs-fuse`; Arch: `gvfs-smb`; openSUSE: `gvfs-backend-samba`, `gvfs-fuse`); so does KDE without that folder, where
Dolphin would open the address by itself and ask for a password nobody knows. Two ways to hand it to KDE were tried and left:

- in the address, over the session's bus (`org.freedesktop.FileManager1`): Dolphin starts itself again with that address on its command
  line, which every user of the PC can read, and writes it in the recent files;
- told to KDE's keeper of passwords (`kpasswdserver`, `addAuthInfo`): it wants to open KDE's wallet first, and waits for the answer to the
  dialog that makes one.

**The terminal, Linux.** The desktop's choice (`xdg-terminal-exec`), `$TERMINAL`, then konsole, gnome-terminal, ptyxis, kgx, xfce4-terminal,
mate-terminal, alacritty, kitty, foot, wezterm, `x-terminal-emulator`, xterm, each with its own way to take a command. One that ends with an error
within 1.5 s (no window here, no terminal behind the wrapper) gives way to the next. What an AppImage adds to the environment is
taken out of all that the app starts: zsh gives `ARGV0` as its name to every program it runs.

**macOS.** AppleScript's `mount volume` mounts the share, the password in the environment of that one process, which other users cannot read;
the Finder opens the folder. `open smb://...` would ask for it. The terminal is a file `headset.command`, readable by its owner alone, that `open -a
Terminal` runs with the same ssh and the same options; it holds paths and no secret.

**What was run.** The app itself (its command line, and the button's own function) in a Debian 13 made for it in WSL, in a network of
its own where 192.168.77.1 was a second sshd, `quest1-pc`'s own pairing and Samba configuration: paired, mounted, listed, read, written, opened a
second time, opened after the headset "restarted" with another password, closed, and without GVfs's SMB part or without `gio`. The folder was looked at in
Dolphin's window. The terminal: konsole, gnome-terminal, xfce4-terminal, alacritty, kitty, xterm and `x-terminal-emulator` each opened a shell on
that sshd; foot (Wayland only) and an `xdg-terminal-exec` that finds nothing gave way to xterm. The command lines of all processes were recorded
all along: the password was in none, nor in a file of the user's.

**Not run:** any of it with a headset; Nautilus' and Thunar's windows, a Wayland desktop, ptyxis, kgx, mate-terminal and wezterm; Fedora, Arch
and openSUSE, whose packages' names were not tried; and on macOS nothing at all: its commands were read, and the file for Terminal has a unit test.

## Measured (2026-12-23)

On the development headset, Steam and SteamVR running, from Windows 11 (26300) over USB 2 (Windows says 426 Mbit/s):

| | |
| --- | --- |
| From the button to the drive letter | 2.4 s |
| A file of 512 MB, to the headset / from it | 19.3 / 22.4 MB/s (ssh alone, 300 MB: 33 MB/s), the bytes compared |
| smbd's CPU meanwhile | 60 % of one core at most (nice 10) |
| 1000 files of 4 KB, one after the other: written / read / deleted | 48 / 31 / 102 a second |
| 500 files of 4 KB copied by Windows' shell / read by `robocopy /MT:8` | 14 s / 2.1 s |
| A folder of 1000 files listed with their sizes | 0.1 s |
| Editing a 512 MB file in place, 200 places | 0.3 s |
| Memory: closed | no process |
| Memory: a drive connected | 24 MB (PSS: smbd 13, its two helpers 3, `quest1-pc` 8), 27 MB after the copies |
| The cable's link down for 15 s with the drive open | the read waits 22 s, then goes on, no error |
| Samba on the storage | 73 MB; 13 MB without what `installer/slim.txt` leaves out (tried without it on a PC) |

- **Small files are slow** one by one: a round trip is 1 ms and Windows makes a dozen for each. Letting the PC remember what it read
  (SMB leases) gives 85 written and 75 read a second, but then the PC does not see what the headset writes: a file read again 15 s after
  the headset had changed it was still the old one. Off. Signing costs nothing (the same numbers without it).
- **smbd sends SIGTERM to its whole process group when it ends**: the connection of before the cable was out ended 2 minutes later and
  took the new one with it. Each one has a group of its own now; a file written during that time goes on.
- **Samba's own `deadtime` never ends an idle drive**: Windows keeps the drive's root open as long as the letter exists (seen with
  `smbstatus`: 7 minutes without a byte, still connected with a `deadtime` of 5). `quest1-pc` looks at the connection's own clock
  (TCP_INFO) and at the files smbd has open: ended 6 minutes after the last use, the letter still there, the next listing in 0.1 s.
  Tried from Windows with the same Samba on a PC.
- **systemd's `Accept=yes` does not work on this kernel** (ENOPROTOOPT: it wants SO_COOKIE, kernel 4.12): the connection is dropped
  without a word in the journal. `quest1-pc serve` accepts them itself.

### The rescue shell was open to the Wi-Fi

The initramfs leaves a telnet daemon on 192.168.77.1:23, root without a password. Bound to an address and not to an interface, it answered
from any network the headset is on: from a made-up second network (a network namespace with a route to 192.168.77.1), `id -u` gave
0. Somebody on the same Wi-Fi only had to add that route. `quest1-usb-shell.socket` takes its place on `usb0` once systemd is up;
from the same made-up network it is refused now, like the other ports. Between the start of the Wi-Fi's network and that socket nothing
was measured, but sockets start before NetworkManager.

## Why not USB MTP

What a phone does. No network, no password, no package of 13 MB. Not built, for what it cannot do:

| | SMB | MTP |
| --- | --- | --- |
| In the Explorer | a drive with a letter, for every program | a device: no letter and no path, only the Explorer and programs written for it |
| Editing a file | in place | the program gets a copy; whole files only, sent back by hand |
| Finding, opening from a program, the command line | as on any disk | not possible |
| Several things at once | yes | one operation at a time |
| Partitions | folders of one disk | each a "storage", or folders |
| Speed | above | the same cable, so at best its 33 MB/s or a little more for big files; not measured |
| On the headset | nothing runs until asked for | a program must answer as long as the function is there, or the function comes and goes |

The last line decides it against MTP here. A function cannot be added to a gadget in use: it has to leave the bus and come back. Tried on
the headset (the gadget unbound and bound again): `usb0` was made anew with another MAC address, the ssh sessions and the sockets bound to it
were dead, and the PC got no address any more, since the only one the headset has to give was lent to the old MAC. All of it can be mended,
for a result with less in it. USB mass storage is out too: Windows does not read ext4, and a file system cannot be written from two sides.

## Not proven

- **The installed layout** (`/sysroot`, versions side by side): its mounts are checked by the unit tests and, on the headset's kernel, with
  made-up partitions in files (ext4 not mounted, mounted, mounted read-only by a service; vfat). Meta's partitions themselves have not
  been written: on the development headset they are read-only.
- **A folder with a link to `/`** deleted from the PC: tried with links inside a test folder only, on the headset; with links out of it
  against the same Samba on a PC.
- **Linux and macOS with a headset**: below, what was run without one.
- **Sleep:** what an open drive does when the headset falls asleep.
