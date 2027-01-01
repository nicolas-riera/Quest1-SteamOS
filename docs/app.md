# The PC app

A small native program (Rust) that installs SteamOS on an Oculus Quest and looks after it once it is installed: Windows,
Linux (with a command line version) and macOS. It replaces the first app (Go and WebView2). What it drives on the headset is in
[installer/README.md](../installer/README.md) and [updates.md](updates.md).

How it is built and where its code is: [app/README.md](../app/README.md).

## How it works

- **Finding the headset.** adb and fastboot are asked once a second; the installer's micro Linux and SteamOS are looked for on the
  USB network (`192.168.77.1`, ports 8077 and 22). An Oculus Quest among other devices is taken without a question.
  Something else may have that address: a router, a virtual machine, a proxy (2026-12-27, a tester's log: the headset still in Horizon OS on
  USB, ssh answering at `192.168.77.1` and nothing behind it, so the app showed SteamOS as installed, and no terminal, files or backup worked). So only what
  answers at the end of the headset's cable counts, and everything that goes to the headset leaves by it: [below](#another-network-with-the-headsets-addresses-2026-12-30-issue-276).
- **Several headsets** ([below](#several-headsets-2026-12-24)): each is known by its serial number, and a work only touches the one it was
  started for.
- **A headset that restarts and does not come back on USB** (its boot menu, the installer) is told after 60 s, on the page of a pulled cable: the cable
  out and in is what helps when the headset shows its boot menu and the PC does not see it (#215). The work goes on by itself when it
  comes, for 10 min (the boot menu) or 5 (the installer). The log then says which of the headset's USB devices the PC has, "0000:…" for one
  that Windows could not read. Not seen on a real PC with that fault: only the tests say it.
- **A headset that comes back somewhere else** (2026-12-26, #265): the cable was out, or a button was held, and it started its own system. A step
  used to look only for what it waited for, and said "unplugged" with the headset in front of it. `scan::place` now says where a headset is, by
  every way there is (Android, its question about USB debugging, Meta's updater, the bootloader, the installer, SteamOS), and each step that waits for one asks
  it. Once it has stayed there for 10 s: the installer that did not start is started again, three times at most; one whose own system should start is
  sent on from its bootloader or the installer; in the middle of a job the page says so and "Resume" goes on. Android that waits for a yes to this PC is
  said as that. Only the tests have seen it: no cable was pulled on a real headset.
- **The checks** run again all the time: what gets fixed turns green by itself. The bootloader's lock is only told by the bootloader,
  so the headset restarts there for a moment. "Meta's software" says the version that is on it ("v7"); an old one is no fault, and the room
  and the download asked for count its update in.
- **Meta's update** ([meta-update.md](meta-update.md), 2026-12-24): a headset below v50 gets Meta's last system after its backup and before
  SteamOS, by Meta's own updater, because it brings the controllers and the sensors the firmware that the tracking expects, and
  SteamOS never writes any. Four pages, in the third part: the offer, the update, what to do when it stops, and the controllers, which Android
  updates by itself once someone presses their buttons. One that is up to date sees none of them. "Go on without" is on each.
- **The refresh rates** the panels take are one of the checks' lines, "60, 72, 80, 90, 104 Hz" or "60, 72 Hz" (2026-12-24). They go with the maker of the
  panels, which Android tells without root as `ro.boot.panel_type`: Meta's `init.monterey.rc` has `1TJ350` for "SDC panels" (Samsung's) and
  `1HC350` for "AUO panels". Any other answer, or a headset that is already in its bootloader (which does not tell it): no such line.
- **Installing** is the headset's work ([installer/README.md](../installer/README.md)). The app starts the micro Linux
  (`fastboot boot`, in memory only), lends the headset connections to the internet, follows the work and flashes the boot image. If
  the cable is pulled, the work goes on there and the app waits; if the app ends, it finds the installation again at its next start.
  An installation that had ended without the app seeing it (a first start that took too long, a PC that went off) is not made again:
  "Resume" finds SteamOS running, or on the headset, and only does what was left (`work.rs`, `made`).
- **An installation that stopped does not hold the window** (2026-12-24): beside "Resume", "Help" leads to the ways out that go on with
  nothing (a new installation, Horizon OS, a backup), and the tabs are free from there. "Back" on "Help" returns to the installation as it was, for as
  long as nothing else was begun (2026-12-26: somebody pressed "Help", the installation was gone from the window, and only a new start of the app brought
  it back). With the cable out "Help" can be read too, until the headset is there again; the button did nothing. The app comes back to that page at its next start as long as
  the headset holds nothing whole: Horizon OS or a backup put back ends that installation too, in the window and in the terminal
  (`settings::whole`). Before, "Resume" was still offered afterwards, and would have erased what had just been put back.
- **"Install again" on a headset where Horizon OS is** goes through the checks and the backup, like a first one.
- **The slot is asked, never guessed** (`Work::active`): each has a boot chain of its own, and the one not in use may hold an old one, or half
  of one. A bootloader that does not say it is asked five times, then the work stops before anything is flashed.
- **A headset that waits in the installer when the app closes** restarts only if it holds something whole: after a restore that was
  cut, it stays there, and the restore can be made again ("Keep SteamOS first" still ticked: there is none any more, it goes on without).
- **The bar's colour** is the headset's LED, read 12 times a second (`GET /led`), once it moves: before its first work the installer says white
  while the LED is still the charge's orange (2026-12-26), and the bar keeps the app's blue. **The cable's dots** are bytes counted where they
  pass: each dot leaves one end, speeds up, slows down and goes into the other, and more data is more dots and faster ones, from
  1 kB/s to 100 MB/s (`src/flow.rs`). Those on their way when the data stops still arrive.
  Since 2026-12-26 every work that goes through the installer shows the cable, not an installation alone: a backup, a restore, a repair, the way
  back to the version before and to Horizon OS. The games' saves alone go by ssh or adb, where the app counts nothing: no cable there, one at
  rest would be untrue.
- **An installation that was cut is offered again at the next start, unless its headset runs Horizon OS** with this PC allowed in (2026-12-26): it was
  set up again since, or nothing of it was ever erased. The app then forgets that installation and opens on its first page. A tester who had gone back to
  Horizon OS found the failed installation of the last time at each start.
- **Beside the step's name, the package that the headset installs just now**, and "this may take a bit" once nothing new came for 10 s (2026-12-26, asked by a
  tester: samba, the last one, is half a minute). Not in a narrow window. The details follow their last line; scrolled up, they stand still until one
  is back at their end.
- **The rows "Backup" and "Game saves" of the headset's page say how many there are** (2026-12-26): what "Restore" lists behind each, so the backups of this
  headset's SteamOS, and the files of saves in the folder. Nothing until the folder has answered.
- **"Back up SteamOS first", before Horizon OS, says when the last backup was made** and is not ticked when that one is less than 3 hours old (2026-12-26:
  it was offered again, 13 minutes of it, to somebody who had just made one).
- **The bar never stands still** (2026-12-25, an installation looked stuck while samba was unpacked, then jumped by a tenth). The
  cause: pacman writes "installing samba..." with no count when its output is not a terminal, and `installer/parts.py` waited for
  "(12/367) installing": nothing moved from the end of the downloads to the end of the step, 78 s in the logs of 2026-12-23. Now the
  headset counts each package by its installed size once pacman goes on, and the hooks (`parts.pacman_share`). Other silences are
  covered on the PC (`Course`, `src/engine/work.rs`), so that an older installer image has it too: after 1.5 s without a new
  figure the step creeps by itself, three quarters of it in its usual time, ever slower, never its end (97 %); between two steps,
  the beginning of the next. What the headset says later is spread over what is left of the step, so the bar neither goes back nor
  waits. A headset that is lost or a step that fails stops it at once. The steps' widths were measured again (`work::INSTALL`).
- **Every work's bar has the LED's colour** (2026-12-26). Only the installation's had it: while SteamOS was backed up the headset faded from white to blue,
  or through the rainbow, and the bar stayed blue. The colour is now the default of the one card that a backup, a restore, a repair and the way back share.
- **A backup asks before it stops** (2026-12-26): "Cancel", and the window closed in the middle of it, stopped it at one press. Escape, or a click beside the
  question, goes on; the copy runs meanwhile, and a backup that ends takes the question away.
- **On the light theme the bar's colour is the LED's made dark enough to be seen** (2026-12-25, `bar_colour`, `src/gui.rs`). The
  LED's own could not: at the fade's white the filled part was lost in the white card, and yellow and green were hardly there. White
  becomes a slate blue, so the fade still goes from grey to blue with the LED, and a colour that is too light is darkened, its hue
  kept, to 3:1 from the bar's track (a test goes over the fade and the whole rainbow). The dark theme shows the LED's colour, as
  before. Looked at in the gallery's pictures, both themes, not yet with a headset's LED.
- **A backup** is one file: a header, then pieces of 4 MB, each compressed and with its own hash, then an end. A copy that was cut goes
  on after its last whole piece, unless Android ran since (userdata's superblock tells). The file is read again whole before the app says it is good, and once more before a restore writes
  anything. A restore only goes to the headset the backup came from (a hash of its serial number tells). The headset's serial number is in the file's name
  ("Oculus Quest 1PABCDE0123456 2026-12-24 Horizon OS v7.q1backup") and in its header since 2026-12-24; older ones are found and restored the same.
  Its header also says which version of Horizon OS it holds, and every page that names a backup shows it; an older file's is found from its build.
  The same hash finds a backup that the PC has already: the page that asks about one says so, and offers to go on with it.
- **What a backup puts back** is [below](#what-a-backup-puts-back-2026-12-24): not every partition.
- **What a backup will take** is said before it starts, "at most": the storage in use, as Android counts it (`df /data`), whose files are
  encrypted and do not shrink, and 2.75 GB for Meta's two systems (2026-12-24: 5.2 before; they took 2.0 in a real one). When the folder's
  drive has less room than that, the page says so, and so it does of a drive in FAT32, which takes no file over 4 GB (most USB sticks as
  they come; 2026-12-24). The headset does the rest of the counting once it restarted: a backup that would not
  fit stops before the first byte. (That real one: 35.9 GB in use, a file of 17.3 GB. Most of it was a disk image of the first port of
  SteamOS, which shrinks; nothing tells that from outside.)
- **A backup's folder can go away**: a USB drive, a network share. A backup then stops with that said, keeps what it has and goes on at the
  next try. A restore, whose headset is half written by then, waits for the file to come back instead of giving up.
- **A headset that runs SteamOS** is reached by ssh over the cable, with a key of the app's own ([pc-access.md](pc-access.md)). Its files
  open in the PC's own file manager and its shell in the PC's own terminal, on Windows, Linux and macOS; on Linux the files need GVfs, and the app
  names the packages when they are missing.
- **A small process watches** the one with the window: a crash in the middle of an installation starts it again, on the page that
  offers to go on. One that ends as it opens is started again drawn without the graphics card: a virtual machine, a remote desktop or
  an old driver would otherwise show nothing at all (same pages; the film costs a third of a core).
- **The first start** is the headset's boot animation, small on black, with its sound at half its volume, then the welcome page, whose film starts once the animation has
  faded out. The settings show it again (not while something runs).
- **The logs are in English**, whatever the app or the PC speaks: they are for whoever helps. An error that the window shows in the
  user's language is written in English (`Fault::english`), Windows' own errors too (`engine::plain`). The window lays the log out
  only while "Details" is open, five times a second at most.
- **A version built on this PC** ("Dev (local)" and its commit) is offered beside the releases when there is one, for an installation
  and, on the headset's page, for an update (app/README.md, "Installing what you built"), unless it is the one the headset
  runs already. Nothing of it shows otherwise.
- **The app updates itself** at each start from the last release, before anything else; never in the middle of an installation. One that winget
  installed leaves that to winget ([below](#winget-2026-12-30-issue-275)).
- **Its versions are chosen apart from SteamOS'** (2026-12-27): in the settings, "SteamOS versions" is what the headset is offered, "App versions" what
  the app becomes, "Stable" or "Test". A change takes effect as the settings are closed. A test build says so ("test-" and its commit) and stays on the test
  versions until somebody chooses, so one that was fetched by hand is not made a release at its first start; back on "Stable" it becomes the last
  release, older or not. The test version keeps the app of an older commit when nothing of the app changed since, so the files are compared, by
  their sha256, and not the commits (`app/src/update.rs`, `becomes`). The command line follows the same setting.
- **A line says that it was updated**, and to which version: once, at the bottom of the window, for 6 s, then it slides out. Also after 0.1.0, which
  kept no version of itself, and after a version that was put in place by hand; not at the very first start.
  Not tried yet: the test version has the app from the next push on, so no app has updated itself to one.
- **Windows' USB driver** is Meta's, downloaded from Meta and checked, only when no driver on the PC knows the headset in its bootloader (`PID_0081`). Until
  2026-12-26 Android's `PID_0186` was asked for too, which only a later driver has, of Meta's own programs: a PC without those never got past the page (#266,
  Windows 10). Once Windows has taken the driver the page does not come back, whatever the search says.

## What a backup puts back (2026-12-24)

Not all of the headset: what an installation of SteamOS writes, and nothing else (`backup.rs`, `PARTS`; `installer/blocks.py`).

| partitions | in the backup, put back | written by Meta's update |
| --- | --- | --- |
| `boot_a`, `boot_b` (kernel, recovery) | yes, both | the one of the slot that was not in use |
| `system_a`, `system_b` (Horizon OS, with `vendor`) | yes, both | the one of the slot that was not in use |
| `userdata` (apps, games, saves, accounts, still encrypted) | yes, the blocks in use | not by the package; the new Android changes it as it starts |
| which slot is active | yes | the other slot becomes the active one |
| the boot chain: `xbl`, `abl`, `tz`, `hyp`, `rpm`, `pmic`, `keymaster`, `cmnlib`, `cmnlib64`, `devcfg`, `ovrtz` | **no** | of the slot that was not in use |
| `modem` (Wi-Fi, ADSP, video firmware) | **no** | of the slot that was not in use |
| `persist`, `private`, `vision` (factory calibration, maps) | **no** | no |
| `devinfo` (unlocked or not, the highest boot version seen) | **no** | not by the package; the bootloader writes it |
| the sensors' MCU and the controllers, which are chips of their own | **no** | not by the package; the new Android updates them |

**Going back to v7** after Meta's update and SteamOS. Say v7 was in slot `a`: the update wrote v50 to `b`, boot chain and modem included, and
SteamOS went to `b`. The backup writes both `boot` and both `system` again, `userdata`, and makes `a` active. Slot `a`'s own boot chain and modem were
written by nobody meanwhile: they are still v7's, so what starts is v7 on v7's own chain, and what the backup leaves out of slot `a` is not
missing. Three things are not as they were:

- slot `b` holds the old `boot_b` and `system_b` over v50's boot chain and modem. It only starts if `a` fails;
- the sensors and the controllers have v50's firmware, until v7 puts its own back as it starts;
- `devinfo` and what the keymaster keeps for itself have seen v50. Whether v7 then starts, and still decrypts its data, is for a headset to tell:
  [meta-update.md](meta-update.md), "A backup of the old version, afterwards".

A backup is only this whole for the slot that was in use when it was made. A headset that Meta's updater updates **twice** after the backup (by hand,
over Wi-Fi) has a new boot chain in both slots, and the old system would start on that one.

## Backups of SteamOS (2026-12-24, issue #173)

A headset that runs SteamOS can be kept in a file too, and put back: as it was at some moment, or after a while on Horizon OS.

- **Where:** "Backup" on the headset's page, "Restore SteamOS" there and on "Help", a box "Back up SteamOS first" on the page of the way back
  to Horizon OS (ticked when there is room for it; the backup and the way back are then one work), and, before an installation,
  "You have a backup of SteamOS" when the PC has one of that headset. On the command line `backup` keeps the system that is there, `restore
  FILE` puts back the one that the file holds, and `stock` asks whether to back up first.
- **The same file and the same copy** as a backup of Horizon OS (`backup.rs`, `installer/blocks.py`). Its header says which system it holds
  (`system`), its name too ("Oculus Quest 1PABCDE0123456 2026-12-24 SteamOS 1.0.0.q1backup"); a file without it is Horizon OS'. What is there
  is asked of the installer, never guessed from the page. Each page offers its own kind only, and a file of the other kind, or of another
  headset, is refused before anything is written. Half an installation is not backed up.
- **What it holds:** `boot_a`, `boot_b` and `userdata`'s blocks in use: all versions on the headset with their boot images, `/home`, `/var`,
  `/data` (the room, the tracking's maps). `system_a` and `system_b` stay out: an installation erases them, and SteamOS has its own copy of
  what it takes of Meta's system (`device/holo-android-blobs.sh`). Put back over Horizon OS, SteamOS leaves that system in them, unused.
- **Not the swap file's contents**: 4 GB that are of no use after a restart, and hold whatever the programs held. They are put back as zeros.
- **Unlike Horizon OS' own, SteamOS' storage is not encrypted**: the file holds the Steam login, the Wi-Fi's passwords and the ssh keys as they
  are on the headset. Whoever has the file has them.
- **The slot.** SteamOS starts from the slot in use, not from the one it had: Meta's updater may have run meanwhile, and the slot in use has the
  newer boot chain. When the two differ, the boot image that was in use goes to the slot in use, and the other one to the other: they are not
  always the same (the app's "Go back" writes one of them only). A new version that was on trial at that moment is then given up by the
  initramfs ("has a boot image that does not start") and the version in use starts.
- **SteamOS is shut down first**, not cut off. One that was switched off in the middle of something is read after its journal was replayed.
- **The size is told before**, from what the headset says of its storage: what is in use without the swap file, 8 GB of it (the system, SteamVR
  and Steam) counted as half. Holo's files take 0.43 of their size in the file, games nearly all of it. The page says when the folder has less room.

Checked on files, with a storage made by the installer's own options, the real `agent.py` and the app's own code: a 56 GB
file system with Holo's 2.5 GB, 600 MB of made-up games and a swap file with 900 MB of rubbish in it, copied by the Windows app out of WSL
(1.83 GB, 1.95 said before) and put back on another one full of something else. `e2fsck -f` finds nothing, every file is the same with its
owner, mode and date, the swap file is zeros behind its first block, and `system_a`, `system_b` and `persist` were not written.
On a headset, nothing of it has run.

## The games' saves (2026-12-24)

What is kept, what cannot be, and where it goes: [quest-games.md](quest-games.md), "The saves of the games". In the app (`src/engine/saves.rs`):

- **Before an installation**, on the page of the backup: a box, "Keep the game saves that can be read (games: 12, 340 MB)", ticked. It holds for each of the page's
  answers, with a backup, without one, or with the one that is there: the saves are taken first, while Android runs. The headset has just restarted for its
  bootloader's check, so the box says "…" until Android answers. Without any save there is no box. The page before the erasing says what was kept.
- **After it**, once SteamOS runs, they go to Encore, and the last page says so. If that fails, SteamOS is installed all the same, the page says why, and the file stays.
  An installation that the app goes on with after a crash knows of them (`installation.json`), and so does Meta's update.
- **Installed again from "Help"**, the same box, for Encore's saves.
- **Before Horizon OS**, the same box beside "Back up SteamOS first". When keeping them fails, nothing is erased.
- **At any time**, "Game saves" on the headset's page, with SteamOS or with Horizon OS: "Back up" makes a file, "Restore" lists those of the folder, or takes another one.
- On the command line, `saves` makes a file and `saves FILE` puts one back; `install` and `stock` ask.

**What a copy leaves out stays (2026-12-26, read in the code)**: a restore first removes what the game has now, and it counted as copied the
programs (ELF, dex, scripts) that a copy leaves out. They were in no copy, and gone. Only what is in the file is removed. A file's
time that no clock can hold no longer ends the restore either. Tested on the made-up headset of the app's tests.

## Several headsets (2026-12-24)

- **The list.** A headset that runs SteamOS joins it as it is plugged in; so does one that was just installed. With a second headset, known or
  plugged in, each has its tab, named by the end of its serial number; the one that is shown has a cross that takes it off the list. It
  is the one that every page and every work acts on: "Help", which has no tab of its own for each, shows its number at the right. With
  one headset there is one tab, "Headset", and the settings take it off. The plus installs another one. The headset's page has its whole
  number and its last backup. (Until the evening before, a page "Headsets" listed them: one click more, and a place to go back from.)
- **Taken off the list**, a headset is only forgotten: nothing is written to it, its backups stay. It comes back the next time it is
  plugged in. Without any, the app is as at its first start.
- **The setup ends by itself** when a headset that runs SteamOS is plugged in and the app knows of none, or not of this one: from the
  welcome to the choice of a headset, never once one was taken for an installation, nor under a work. The next start opens on it.
- **The page follows the cable** only when the headset it shows is not there and another one, alone, is plugged in. Only that page does:
  "Help" and what erases never change their headset by themselves.
- **They all have the same address** (`192.168.77.1`), in SteamOS as in the installer. So each command is run with the number of the
  headset it is for, which the shell there compares first (`headset.rs`, `only`); the installer says its own (`GET /info`), and is asked
  again each time it did not answer for a moment, a copy's threads after 1 s of silence. adb and fastboot always get `-s`.
- **What cannot work: two headsets on SteamOS or in the installer at once.** The PC reaches one of them, and nobody chooses which. The
  app shows the one that answers as connected and the other as not connected; what is asked of the other ends with "This is not the
  headset ..., leave only that one plugged in", or waits as for a cable that is out when it happens during a work. Any number of them under
  Android or in their bootloader beside it is fine.
- **On the command line**, `--serial NUMBER` (its end is enough) says which one; without it, a question when there are several.
- **Settings of an older app** are read: its headset is the list's first, and gets its number when it is next plugged in.

The project has one headset: all of this is tested against made-up ones (`src/engine/fake.rs`), which answer as adb, fastboot, the installer
and ssh do and keep what was done to each.

## macOS (2026-12-23)

The same pages in a frameless window. What differs is in `app/src/sys.rs`; what a person does to open it, and what GitHub checks,
in [app/README.md](../app/README.md#macos). **Nothing was tried on a Mac, and nothing with a headset.**

- **One bundle for Apple silicon and Intel** (`lipo`), in a disk image. The app updates itself by exchanging the whole bundle
  (`renamex_np`); the old one goes at the next start.
- **No menu bar.** Slint's has a "Quit" that ends the process at once, in the middle of an installation too, so Command+Q,
  Command+W and Command+M are read from the keys. "Quit" from the Dock and a logout still end it without asking; the next start
  offers to go on, as after a crash.
- **Resizing by the edges** is left to macOS: the window library can't start it there. To check on a Mac.
- **The headset's network** is CDC-NCM, which macOS drives itself. The headset gives the Mac `192.168.77.2` by DHCP, without a
  router, so the Mac's internet should stay where it is. Untested: no Mac has had a headset plugged in.
- **The process that watches** is the one macOS starts; it shows no icon of its own (`LSUIElement`), the window's process does.

## Another network with the headset's addresses (2026-12-30, issue #276)

The headset is always `192.168.77.1` and the PC `192.168.77.2`. When another network of the PC is `192.168.77.0/24` too, the PC has two ways to the same
address and takes the one it prefers. In made-up networks on Linux (6.6), with another machine at `192.168.77.1`:

| This PC on the other network | A plain connection reaches | From `192.168.77.2` | From `192.168.77.2`, by the cable's interface |
| --- | --- | --- | --- |
| `192.168.77.50` | the other machine | the other machine | the headset |
| `192.168.77.2` too | the other machine | the other machine | the headset |
| `192.168.77.50`, `rp_filter` 1 (strict) | the other machine | the other machine | nobody |
| `192.168.77.1` itself (a virtual machine's network) | this PC | this PC | nobody |

**So the app leaves by the cable's interface** (`app/src/engine/cable.rs`). The interface is the one that has `192.168.77.2`, the newest if there are two. A
connection is bound to that address, and to the interface on Linux (`SO_BINDTODEVICE`, free for every user since Linux 5.7) and macOS (`IP_BOUND_IF`).
Windows needs the address only: what leaves from an address leaves by its interface (Microsoft's "strong host" sends, the default since Vista).
No setting of the PC changes, no administrator is asked, and the headset does not change: it works with every version installed already.

ssh, the HTTP library and the desktop's file sharing choose no interface (OpenSSH's `-b` and `-B` only choose the address, which Linux does not follow).
**When the routes lead somewhere else, and only then, they are given a door**: a port of `127.0.0.1` whose connections the app carries on by the
cable. Without such a network nothing changes for them. The installation, the backups, the updates, the terminal, the logs, the saves
and the command line all go through one of these two ways. What a door means:

- it lives as long as the app: a terminal ends with it, and `q1steamos files` stays until `q1steamos files --close`;
- **the files on Windows do not go through one**: Windows opens a share at the address and port it knows. Another port exists since Windows 11 24H2 only,
  and a share on a port of the PC itself is also what a known attack on Windows looks like. The app says which network is in the way instead of
  giving the share's password to the other machine.

**Where it cannot work, the checks stop before anything is erased**: this PC itself has `192.168.77.1` on the other network, so that what is sent there never leaves
the PC (Linux drops what the headset answers, too), or its `rp_filter` is strict. The line "Other networks, 192.168.77.x" is red then, and goes by itself once that network is off. With the
other networks it stays orange and holds nothing up.

Left out:

- **IPv6 link-local**: the ports of a headset installed already are IPv4 only (ssh's maybe not), and the pairing comes before ssh. It would be the way for a
  PC that is `192.168.77.1` itself, once the headset listens there.
- **Another subnet on a clash**: the headset cannot know the PC's networks, and an old one would not follow.

**What was run.** In network namespaces, as an ordinary user, with this version and the one before: OpenSSH's server behind the app's own pairing, Samba, and the
installer's own `agent.py`. With the first two networks of the table, status, a command in the headset, an update of a version built on this PC, 30 MB of logs, the disk
(read, written, closed), and 200 MB downloaded by the installer through the app's tunnels all worked and the bytes were the same; the version before found no headset.
Without another network everything goes straight as before. `cargo test` makes these networks again on Linux where it may
(`the_headset_is_reached_beside_a_network_with_its_addresses`).

**Not run:** anything with a headset; Windows and macOS with such a network (on Windows, the tests of the loopback only; for macOS the code was compiled). Two
networks that both give a Windows PC `192.168.77.2`: not known what Windows does. A VPN that leads to `192.168.77.0/24` through an address of its own is not named by the
checks, but the cable is taken all the same.

## A Linux PC that leaves the headset's network alone (2027-01-01, issue #313)

The headset gives the PC `192.168.77.2` by DHCP, and somebody on the PC has to ask for it. NetworkManager makes a profile for a new Ethernet interface only when none of its own
fits it. A profile that names no interface fits them all: when it is in use for the PC's own network already, the headset's interface stays "disconnected", without an address, and
what is sent to `192.168.77.1` goes to the router. The installation then stopped at 8% and said that the headset was unplugged.

**The app asks NetworkManager for that interface alone** (`app/src/engine/nm.rs`), when it looks for the headset, the PC has no address of its network, and NetworkManager has left the
interface "disconnected" for 4 s:

- the headset is known by its USB device: `1d6b:0104`, made by "Valve-on-Quest". The numbers alone are those of any Linux device;
- the profile is in NetworkManager's memory only (`save no`), for that interface and this user (so that no administrator is asked), gives no way to the internet and no name server, and
  is deleted as the headset goes. If the app ends first, it stays until the next time or the PC's next start. No other profile changes: `nmcli device connect` would have
  moved the PC's own one from its network to the headset;
- an interface that is "unmanaged" is somebody's choice and stays so. Three refusals, and it is not asked again before the cable comes back.

Where nobody gives the PC the address (no NetworkManager, or a refusal), the app says after 60 s that the PC has to be connected to the headset's network, and no longer that the headset
was unplugged. A command that only looks once, such as `q1steamos status`, ends before the 4 s are over.

**What was run**, without a headset: Debian 13 (NetworkManager 1.52) in a virtual machine, with a made-up USB device of the same numbers, names and functions as the installer's
(Linux's `dummy_hcd`), its DHCP server and a web server on port 8077. With one Ethernet profile for any interface, in use for the machine's own network, the fault was there: "disconnected",
no address. The app's own way to look for the headset then found it after 4.8 s, as an ordinary user at the machine's own screen, without a password. The other network kept its
address and its route. The headset taken away and brought back twice was found again each time, and its profile had gone in between. Over ssh NetworkManager refuses an ordinary user
("Insufficient privileges"): it is then for an administrator. **Not run:** a whole installation on such a PC, and other systems than Debian.

## winget (2026-12-30, issue #275)

**Not submitted yet**: what is here is ready for the maintainer's yes. `winget install` would then fetch `Quest1-SteamOS.exe` from the release on GitHub
as it is (a "portable" package): a copy in winget's own folder and the command `Quest1-SteamOS`. No shortcut in the Start menu, winget makes none for
such a package.

- **The package is written by `tools/ci/winget.py`**, from a release: its number, the sha256 of its file (downloaded, and compared with GitHub's), its date.
  The identifier and the publisher stand at the top of that file and nowhere else; an accepted identifier cannot be changed. How a release is
  handed in: [updates.md](updates.md), "The app's package for winget".
- **The app does not replace itself there.** It keeps nothing of what winget did to it, so it looks in winget's own list, the registry's
  `Uninstall` keys with `WinGetInstallerType` "portable", for the folder it runs from (`sys::winget_programs`, `update::package_of`). Not for its own
  name: winget starts it through a link or, without the right to make links, by a second name of the same file. Left alone, it would have put the new program
  where the link was, and winget refuses a program whose sha256 is not the one it installed ("modified"), to update it and to remove it.
  With a later version it shows one line instead, with the command: "Version 0.1.2 of the app is out: winget upgrade ...". Only once winget-pkgs has that
  version, some days after the release: before, the command would find nothing. The settings then have no "App versions": winget has the releases alone.
- **The first version to submit is the next release**, not 0.1.1: the app of 0.1.1 knows nothing of this and replaces itself. `winget.py` refuses a program
  without it.
- **`VCRUNTIME140.dll`.** The program's imports (dumpbin, the file of 0.1.1) are all of Windows but this one, Visual C++'s runtime, which Windows does
  not have: on a PC where no other program brought it the app does not start, however it was downloaded. It is in the program now
  (`app/.cargo/config.toml`). For a release without that, `winget.py` names the runtime's package, which winget then installs first.
- **The command is written as the file is, capitals included.** For another name winget makes a second file beside the first, and removes one that has the name
  already: `quest1-steamos` is the same file on Windows (read in winget-cli's `PortableFlow.cpp` and `PortableInstaller.cpp`, not tried).

**What Microsoft's checks may say** ([winget-pkgs](https://github.com/microsoft/winget-pkgs/blob/master/doc/Validation.md), its
[policies](https://learn.microsoft.com/windows/package-manager/package/windows-package-manager-policies)):

- *Antivirus*: several engines scan the file, and a detection (`Binary-Validation-Error`) cannot be waived by anybody there. Ours is unsigned and new with each
  release, and it holds adb and fastboot packed, which it writes out and runs: what a scanner's guesswork dislikes. Not known before it is
  submitted: nothing was sent to a scanner. Not being signed is no ground for refusal in their documents.
- *SmartScreen* judges the addresses in the package there (GitHub's), not the program.
- *Administrator*: neither the installation nor the start asks for it. Meta's USB driver does, later, with Windows' own question, when the PC lacks it.
- *A person looks at it*: names and pictures of others need a right to them (policy 2.2: "SteamOS", Meta's picture of the headset), nothing above
  PEGI 12 or profane (2.1, 2.9: the two languages that insult the user), and a program should be testable (1.3: without a headset only the first pages are).

Checked: `winget validate` (1.30) accepts the three files made from 0.1.1, schema 1.28.0, with a warning that it does not look into the runtime's package;
the unit tests (`tests/test_winget.py`, `app/src/update.rs`, `app/src/sys.rs`); the gallery's pictures of the line and of the settings, in German at 480x600
and 1280x800; the imports of a debug build, where Visual C++'s runtime is gone (not of a release build yet). **Not checked**: an installation, an update and a removal
by winget. Trying one from a file needs a setting of Windows that only an administrator can change (`LocalManifestFiles`), or Windows Sandbox.

## The design (2026-12-23)

Drawn before any code, page by page, by the project's owner and Claude. The mockup is in French, as it was made; the game covers in
the background of two pages are replaced by plain tiles here. The app itself speaks the languages of Steam but Arabic, and UwU and UwU+, two rude ones, a French brainrot one and Curse of Ra, in hieroglyphs, for fun (2026-12-25 to 27), from
the JSON files of [`app/lang/`](../app/lang) ([app/README.md](../app/README.md), "A new language").

### Rules

- One light blue button on a page: what comes next. Solid red only for what erases the headset.
- What cannot be done is greyed out, without a sentence to explain it. No explanatory line under the titles.
- A page that waits (for the headset, for a backup) goes on by itself.
- Everything that changes is animated, at the display's rate, and an animation never makes a click wait.
- When the system asks for less motion (Windows' "Animation effects", macOS' "Reduce motion", GNOME's and KDE's own), nothing moves by
  itself. Slint turns its `animate` off, by itself on Windows only, so `gui::still` tells it on every system; until 2026-12-23 that
  was all, and what moves by the clock went on. Now the games stand still, the cable has no dots (the line that carries data takes
  their colour), bars go where they are told at once and do not follow the LED's pulse, the busy ring pales and comes back instead of
  turning, and no film plays unasked. It is looked at while the app is open too.
- The cable's dots stay calm: six of them on their way at the most, 2.4 s at least from one end to the other. The first ones went by
  data alone, 14 of them in 0.75 s, and were unpleasant to look at during an installation.
- A bar made of parts is one bar: a part fills once the one before it is full. Its place and its colour follow what they are told by
  a damped spring (`Follow`, `ui/widgets.slint`), so that jumps many times a second make one smooth move.
- Dark or light: the system's choice, live.
- Smallest window 480 x 600, landscape or portrait; everything scrolls when it is too low.
- It is the owner's headset: the app warns, it does not lock anything.
- USB only. Nothing runs on the headset for the app while the app is not used.

<img src="app-mockup/style-guide-dark.webp" width="400" alt="Style guide, dark theme">
<img src="app-mockup/style-guide-light.webp" width="400" alt="Style guide, light theme">

### Installing

The app updates itself first, then goes through four parts: headset, backup, confirmation, installation.

<img src="app-mockup/install-00-app-update.webp" width="400" alt="The app updates itself">
<img src="app-mockup/install-01-welcome.webp" width="400" alt="Welcome">
<img src="app-mockup/install-02-usb-driver.webp" width="400" alt="The USB driver is missing (Windows)">
<img src="app-mockup/install-02-connect.webp" width="400" alt="Connect the headset">
<img src="app-mockup/install-02-several-devices.webp" width="400" alt="Several devices">
<img src="app-mockup/install-02-another-device.webp" width="400" alt="Not an Oculus Quest">
<img src="app-mockup/install-03-checks.webp" width="400" alt="The checks">
<img src="app-mockup/install-03-checks-failed.webp" width="400" alt="A check fails">
<img src="app-mockup/install-03-bootloader-locked.webp" width="400" alt="Locked bootloader">

The backup is optional: `userdata`'s used blocks, `boot_a`, `boot_b`, `system_a`, `system_b` and the active slot (issue #162).

<img src="app-mockup/install-04-backup.webp" width="400" alt="The offer">
<img src="app-mockup/install-05-backup-running.webp" width="400" alt="The backup runs">
<img src="app-mockup/install-05-backup-no-room.webp" width="400" alt="No room left">
<img src="app-mockup/install-05-backup-unplugged.webp" width="400" alt="Unplugged during the backup">
<img src="app-mockup/install-06-confirm.webp" width="400" alt="Confirmation, with a backup">
<img src="app-mockup/install-06-confirm-no-backup.webp" width="400" alt="Confirmation, without one">

The bar has the installer's twelve real steps, as wide as they are long, and the colour of the headset's LED, read from it. The cable
under it shows the data that really goes through. The person's own Steam games scroll in the background.

Between the cable and the warning, a tip about what the headset does once SteamOS is on it (2026-12-23): 37 of them on 2026-12-25 (`tip-1`... in
`app/lang`), in a random order, each there as long as it takes to read (`src/tips.rs`). The block is as tall as the longest, so that
nothing moves, and a window too low for the whole page goes without it. Each tip says only what the pages of `docs/` show working:
when a feature changes, so does its tip.

One of them (`tip-27`) leads to an easter egg (the owner's idea): while the headset works for the app, a press of its power button turns the LED's fade
into a rainbow, and the app's bar with it; another press brings the fade back, and the end is green or red as ever
(`installer/agent.py`, `power_presses`).

<img src="app-mockup/install-07-installing.webp" width="400" alt="Installing">
<img src="app-mockup/install-07-installing-details.webp" width="400" alt="Installing, with the details">
<img src="app-mockup/install-07-stopped.webp" width="400" alt="Stopped">
<img src="app-mockup/install-07-unplugged.webp" width="400" alt="Unplugged">
<img src="app-mockup/install-07-after-a-crash.webp" width="400" alt="After a crash of the app">
<img src="app-mockup/install-07-notifications.webp" width="400" alt="Notifications">
<img src="app-mockup/install-08-done.webp" width="400" alt="Done">

### Once SteamOS is on the headset

<img src="app-mockup/headset-usb.webp" width="400" alt="Headset">
<img src="app-mockup/headset-after-a-failed-update.webp" width="400" alt="After an update that did not start">
<img src="app-mockup/headset-not-connected.webp" width="400" alt="Not connected">
<img src="app-mockup/headset-asleep.webp" width="400" alt="Asleep">
<img src="app-mockup/headset-bootloader.webp" width="400" alt="In its bootloader">
<img src="app-mockup/headset-horizon-os.webp" width="400" alt="Under Horizon OS">
<img src="app-mockup/headset-files.webp" width="400" alt="Its files, as a disk of the PC">
<img src="app-mockup/headset-update.webp" width="400" alt="An update">
<img src="app-mockup/help.webp" width="400" alt="Help">
<img src="app-mockup/help-does-not-start.webp" width="400" alt="It does not start any more">
<img src="app-mockup/help-repair.webp" width="400" alt="Repairing">
<img src="app-mockup/help-repaired.webp" width="400" alt="Repaired">
<img src="app-mockup/help-back-to-horizon-os.webp" width="400" alt="Back to Horizon OS">
<img src="app-mockup/help-horizon-os-running.webp" width="400" alt="On its way back">
<img src="app-mockup/help-horizon-os-done.webp" width="400" alt="Horizon OS is back">
<img src="app-mockup/settings.webp" width="400" alt="Settings, over any page">

### On the command line (Linux)

<img src="app-mockup/cli-01-commands.webp" width="400" alt="Commands">
<img src="app-mockup/cli-02-devices.webp" width="400" alt="Devices">
<img src="app-mockup/cli-03-checks.webp" width="400" alt="Checks">
<img src="app-mockup/cli-04-backup.webp" width="400" alt="Backup">
<img src="app-mockup/cli-05-install.webp" width="400" alt="Installation">
<img src="app-mockup/cli-06-blocked.webp" width="400" alt="When it stops">
<img src="app-mockup/cli-07-status.webp" width="400" alt="Status">
<img src="app-mockup/cli-08-update.webp" width="400" alt="Update">
<img src="app-mockup/cli-09-help.webp" width="400" alt="Repair and return to Horizon OS">
<img src="app-mockup/cli-10-files.webp" width="400" alt="Files and terminal">
<img src="app-mockup/cli-11-failures.webp" width="400" alt="What can go wrong">

### The list of features and the icon

<img src="app-mockup/features.webp" width="400" alt="The list the design started from">
<img src="app-mockup/icon.webp" width="400" alt="Three proposals for the icon; the one taken mixes A and B (app/assets/icon.svg)">
