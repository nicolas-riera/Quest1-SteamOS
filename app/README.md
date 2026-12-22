# Quest1-SteamOS.exe

The Windows app that installs SteamOS on a Quest 1 from start to finish ([installer/README.md](../installer/README.md)
has the whole design). One file, about 20 MB: Go, the window is Edge WebView2 (part of Windows 10/11), Google's
adb and fastboot are embedded.

| Page | What happens |
| --- | --- |
| Welcome | what is needed (Quest 1 on Meta's last build, USB debugging, unlocked bootloader, charge); two ways on: **Install SteamOS**, **Update or repair** |
| Checks (install) | adb: the headset, model (`monterey`), Meta build, battery; 300 MB free on the PC; bootloader (`fastboot getvar unlocked`, `userdata` size), then back to Android |
| Warning (install) | the wipe, accepted with a checkbox: the agent on the headset refuses to format without it |
| Update or repair | the user puts the headset in its boot menu; the installer is started on it and says what it holds: a SteamOS to update, to bring back to the version before, whose boot image to write again, or to install from scratch; or an install that was interrupted and goes on |
| Work | one bar per part: installer started (`fastboot boot`), battery at 50 % or more, then the components the headset installs or updates, then the boot image |

The headset does the work on its own storage ([installer/README.md](../installer/README.md)); the PC holds the installer
image (35 MB) and the boot image (21 MB), deleted at the end. It never accepts a connection: the headset downloads through
tunnels the app opens to it (`GET /tunnel` of [`installer/agent.py`](../installer/agent.py)), so there is no firewall prompt
and nothing to set up. A cable that moves or a headset that answers late does not stop the work, which goes on there.

Flashed at the end, by fastboot, with the boot image of the version the headset just made: an install writes `boot_a` and
`boot_b`, erases `system_a`/`system_b` and makes slot `a` active; an update writes the slot in use only (the other one keeps
the image that works until the new version has run well). Nothing else.

## Build

```sh
app/build.sh [version]     # Linux/WSL, Go 1.27+: fetches platform-tools, writes app/Quest1-SteamOS.exe
```

There is no CI: a release is built with this script and published by hand.
`third_party/go-webview2` is a patched copy of the WebView2 binding (see its `PATCHED.md`).

## Not done yet

- Back to stock.
- Tested so far: it compiles (Go 1.27.5, 2026-12-22), and its calls to the agent (tunnels, following a job, the boot image)
  against the real agent (`app/agent_test.go`); not the window with a headset.
