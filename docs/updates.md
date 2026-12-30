# Versions of the system: installs, updates, the way back

How SteamOS sits on the headset's storage, how an update is made and started, and what happens when something goes wrong.
Issues #51 (updates), #13 (a fresh install), #64 (its size). The installer's own page is
[installer/README.md](../installer/README.md).

## What the user sees

- **On the headset:** Steam's settings, System, "Check for updates", as on a Steam Deck; the update is made while the
  headset is in use and starts at the next restart. In a terminal: `quest1-update check | install | status | rollback |
  cancel`.
- **Which versions it is offered:** the same page, the system's update channel. "Stable" is the releases, "Preview" the
  version being tested (the last push to `main`). "Beta" is the releases too, with the Steam client's beta: that menu of Steam's
  sets the system and the client together (Stable: both stable; Beta and Preview: the client's beta).
- **From a PC:** the app's pages "Headset" and "Help", for a headset that has no Wi-Fi, no longer starts, or runs the first
  installer's system (which has no `quest1-update`).

An update keeps `/home` (games, saves, Steam's login, settings), `/root`, `/var` (Bluetooth pairings, Flatpak apps...),
`/data` (the room; Meta's tracking maps since 2026-12-24), the packages the user installed, what was put by hand in `/usr/local` and `/opt`,
and `/etc` by the rule below. If the new version does not start or does not run well, the one before comes back by itself.

## In short

Four things are easy to mix up:

| | What it is | Who runs it | How often |
| --- | --- | --- | --- |
| **The app** (`Quest1-SteamOS.exe` on Windows) | puts SteamOS on a headset that runs Meta's system | the user, on a PC | once |
| **An update** (`quest1-update`) | brings an installed headset to the last published version | the headset itself, over Wi-Fi | when the user asks for it in Steam's settings |
| **A release** (`v1.2.3`) | what both of them download of ours, on the [releases page](https://github.com/nicolas-riera/Quest1-SteamOS/releases) | a code owner publishes it | when a version is worth giving |
| **The test version** (`test`) | the same files, of the last push: what the next release will be made of | GitHub Actions replaces it | at each push to `main` that changes what a headset gets |

A **version** is a whole system in a folder of its own. An update does not change the system in use: it makes a second one
beside it, sharing the files that are the same, and starts that one at the next restart. The user's files are in folders
that all versions share. That is why an update can be interrupted, and why going back is only starting the other folder.

### From a push to a headset

**A push never reaches a headset.** It replaces the test version, which only the headsets set to it are offered.

| | What happens | Where |
| --- | --- | --- |
| 1 | `git push` to `main`: unit tests, the workflows' and the app's checks | `pr-checks.yml` |
| 2 | What changed is built (kernel and boot images, arm64 binaries, the PC app for its four files; the rest is taken from the test version), and the prerelease `test` gets the new files. A push that only changes `docs/` stops at 1 | `prebuilt.yml` |
| 3 | The test version is tested as a whole: installed from scratch, checked, started in a container, updated; updated in a virtual machine with the headset's kernel, the power cut three times, then a version that does not run well, one that does, and the way back; and the last release installed, then updated to it. The verdict is written on the commit, with the hash of the files it is about | `full-image.yml` |
| 4 | Someone runs it on a headset, worn: "Preview" as the system's update channel in Steam's settings (or `quest1-update channel test`), then an update from there | a headset |
| 5 | **Actions, "release", "Run workflow"**, with the commit that was run in 4: the test version and the PC apps of that commit become a **draft** release. Refused while anything of 1 to 4 is missing or red, when the test version is another one by now, or when main holds something newer. Nobody is told of a draft | `release.yml` |
| 6 | On the releases page, the draft's text, title and number can be edited; then **"Publish release"** | GitHub |
| 7 | At once: was it published by a code owner, are these the tested files, do they download as a headset does it? If not, it is withdrawn | `release.yml` |
| 8 | "Check for updates" finds it on every headset. The new version is made while the headset is in use, and is on trial after the restart: kept once Meta's mounts, Monado, Steam and SteamVR have run for a minute, else the headset goes back by itself within 7 minutes | the headset |

- **The released files are the tested ones**, byte for byte: nothing is built again between 3 and 7. A verdict names the sha256
  of the version's manifest, which names the sha256 of every file.
- **A release that turns out bad is withdrawn** with the same button ("withdraw"). The release before is offered again, also to
  the headsets that took the bad one; `quest1-update rollback` is quicker there. A withdrawn release stays on the page as a
  prerelease, and its number is not used again. Not covered: Holo's packages, when the two releases pin different ones, stay at
  the newer state (pacman does not go down); the version before that the headset kept has its own.
- **Its text makes itself** (`TEXT` in `tools/ci/releases.py`), so that the button can be pressed at any time: a download button for each PC app; what is new; how to install and to update;
  and the accounts that have commits in it, named with an @, from which GitHub draws its row of faces, "Contributors". The first release alone also says that it is the first.
  What is new begins with the maintainer's own part, between two comments that only the editor on GitHub shows. The lines that [release-notes.md](release-notes.md) got since the
  last release are there to begin with: a change that brings a feature adds its line to that page, a fix adds one under "Fixes" there, and a push of it alone makes no new test version. Then come the
  pull requests that the release holds.
- **Its number**, when none is given: 0.1.0 for the first, then the second number goes up with new features, the third without. It stays below 1.0 as long as SteamOS's
  own on the headset does.
- **What GitHub cannot see** is why step 4 is there: it has no panels, tracking, GPU or SteamVR.
- **Who:** the button and step 7 read `.github/CODEOWNERS`. That is no lock: anyone with write access to the repository can
  change workflows and releases, so write access is only for who may release.
- Every day `sources.yml` checks that what an install takes from Valve and Meta's mirror is still there.

**The app's package for winget** (issue #275; from the first release that `winget.py` takes, and not submitted yet). After step 7 is green, on a Windows PC with
`winget install Microsoft.WingetCreate` done once:

```powershell
$d = python tools/ci/winget.py out/winget     # the last release; the folder of its three files
winget validate --manifest $d
wingetcreate submit $d                         # opens the pull request in microsoft/winget-pkgs; the first time it asks to sign in to GitHub
```

The same three lines for the first version and for each later one; `wingetcreate update` would carry the last accepted files over instead, and what changes in ours
would be lost. By hand and not in `release.yml`: the pull request is made by an account, so a workflow needs a classic token of the maintainer's with
`public_repo`, which can write to every public repository of theirs, this one and its releases included (fine-grained tokens do not work with it). That is
too much to leave in a workflow for one command per release. **A withdrawn release** stays in winget until a pull request there removes its folder: the
releases that went out bad are the reason to submit after some days rather than at once.

A release holds `manifest.json`, `native-arm64.tar.zst`, `boot-native-holo.img`, `installer.img`, `tree.zip` (the commit's
sources) and the PC app: `Quest1-SteamOS.exe`, `Quest1-SteamOS-x86_64.AppImage` (Linux, the window), `q1steamos` (Linux, the command line
alone) and `Quest1-SteamOS.dmg`. The test version has the same files (the app since 2026-12-27: until then a change of the app alone made no new test
version, and no release could be made before `prebuilt` was run by hand); its app says its commit instead of a
number ("test-20e3696") and updates itself to the next one, unless "App versions" says otherwise in its settings (app.md). There is no
image of the whole system in it and there cannot be: it would hold Valve's and Meta's software, which each headset downloads
from its owner.

A headset's channel is in `/etc/quest1/update.conf` (`quest1-update channel [stable|test]`), or Steam's settings through
`steamos-select-branch`). Until 2026-12-22 Steam's list had "stable" alone. The names there are Steam's: `rel` is its Stable
(`stable` is a name it does not know, shown as it is), and the test version is `preview`, not `beta`, because Steam asks for
`beta` by itself once its own client is on a beta. Checked in the Steam client on the headset: both names listed, Preview taken
in 1.3 s and Stable again. Since 2026-12-23 `beta` is kept as a name of its own for the releases: Steam's simple menu always has it, and
showed no choice at all while the client was on a beta and the system said `rel`. Steam's check also asks for a BIOS
(`jupiter-biosupdate check`), after its client and the system: without that helper it ended as failed with both up to date (seen by the
owner, 2026-12-26). Ours says that there is none: 0. **The two helpers do not answer alike**: 7 is "up to date" for `steamos-update` and an update for the BIOS
(`steamclient.so`: 0 up to date, 7 available, the rest an error). v0.1.0 answered 7, and Steam found an update at each check, right after one too. The development layout has no `quest1-update`, so nothing to choose there. An install from the test version
(`installer/remote.py install --channel test`) stays on it. Set back to `stable`, a headset is offered the last release, older
than what it has.

**Steam's first check after a start installed the update (found and fixed 2026-12-27).** Before that check Steam calls `steamos-update
--supports-duplicate-detection`, to know whether the helper has that option (`steamclient.so`). Ours took each call without the word `check` for an
install. With nothing new it ended at once ("up to date" in the journal, 2 s before each check's own line), so nobody saw it. With an update there, on the
owner's headset: the new version was made without anybody asking for it, Steam's page stayed on its check for 85 s, and meanwhile the settings had no time
zone and no language to choose (both answer again since the end of the install; that they waited for it is what the times say, not measured apart).
Steam's own log has no `CSystemManagerApplyUpdateJob`: it had not asked for an install. The helper now installs only when called without a word, and says 1,
"no such option", to any other question; Steam then checks without it, as it did before. A headset on v0.1.0 has the old helper: its first check after
a start that finds 0.1.1 installs it that way, about a minute and a half, and it is there at the next restart.

**What an update brings, in Steam's settings (2026-12-26).** Steam shows its newest announcement under an update, and in its list of patch notes. For the
system these were the Steam Frame's own, for a SteamOS that this headset does not get. `device/q1-steamui-patch.py` answers that one request with the
texts of our releases, which it asks of GitHub each hour and keeps for a start without a network; the test version's shows on the test channel. The
client's notes stay Valve's. Under an update of one of the two alone the other's note is left out. Checked on the headset, with the page's
state made up and pictures of it: a system update shows ours (test channel: "SteamOS for Quest 1, test version 03289b6"; stable: "SteamOS 0.1.0 for
Quest 1", and its whole text), an update of the client Valve's "Steam Client Beta - December 23rd", none shows nothing.
The first real update found by Steam with it (2026-12-27) had the note of the version before: Steam had found acfe945, and the texts, 20 min old,
still said "test version 3574971". A version found by a check that has no text yet now has it asked for within 5 s (every 2 min at most), and no
note is shown under that update until then. Tested off the headset, not seen on it yet.
The other way round, the same evening: Steam had found fe3ae0d at 21:24, two pushes replaced that test version, its text never came and no note was shown.
Texts that are two minutes younger than the find now show whatever version they are of: that one is what the update installs. And the test version's text,
which only had its commit, lists the lines that docs/release-notes.md got since the last release (`candidate` in `tools/ci/releases.py`).

Until the first release there is nothing to install or update to, except with `--channel test`.

## The layout

On `userdata` (one ext4 file system, as before):

```
/quest1/roots/<n>-<commit>/   a version: a whole root with its own /usr /opt /etc and package database
/quest1/boot/default          the version to boot        previous   the one before it
/quest1/boot/try              "<id> <starts left> <slot>": a new version on trial
/quest1/boot/failed           a version that was not kept, and why      last   whose files are in the shared folders
/quest1/update/               the work of the install or update in progress (deleted at its end)
/home /root /var /data /srv   shared by all versions
```

`initrd/init` mounts `userdata`, `initrd/rootsel.sh` picks the version and puts its root together with bind mounts: the
version's folder as `/`, the shared folders in it, the version's package database at `/var/lib/pacman`. The whole file
system stays reachable at `/sysroot`.

A version is made from the one in use by **hard links**: a file both have is stored once. Then it is only changed through
an **overlay** (`installer/sysroot.py`), whose writes are moved in afterwards by renames. So the version in use is not
touched by one byte while its successor is made, although pacman and our scripts rewrite files in place.

### Why this design

| Alternative | Why not |
| --- | --- |
| Replacing files in the running system, with a log to undo it | an undo that must run on a system that does not start, from an initramfs that has only busybox; every script and package hook would have to be undone too |
| Two system partitions, as Android and SteamOS do | `system_a`/`_b` are 2.5 GB, a version is ~7 GB; repartitioning a headset is what this project never does |
| btrfs snapshots | the first installer's headsets are ext4 and would have to be wiped; btrfs of a 4.4 kernel on the only storage |
| A new image flashed from the PC | what this replaces: tens of GB on the PC, and `/home` in the way |
| OSTree itself | same idea (hard links, a merged `/etc`, a new version at the next start), but it wants a read-only `/usr` and its own repository: `pacman -S` by the user would not work any more |

What it costs: the folders of a second version (~100 MB with its package database), and what changed. What it does not
give: protection from a program that rewrites a file of `/usr` in place outside of an update (both versions have that file).

## An update, step by step

`installer/update.py` (`quest1-update`):

1. `manifest.json` of the last release names a commit and the sha256 of its source tree, our binaries and boot image.
   All three are downloaded and checked first, before anything long, and stay on the storage until they are used (43 MB; "A release
   that is replaced meanwhile", below). Then the tree's **own `update.py`** does the rest: the installed one may be too old to know
   how its successor is made.
2. Each component (`installer/parts.py`) has a key made of its pinned inputs; those whose key is the installed version's
   are not touched. The room is checked before anything is written, and again by each component once it knows exactly what
   it will write.
3. The new version is made from the one in use, then each changed component is downloaded, checked, put in place and
   forgotten, one after the other:
   - **Holo:** `pacman -Su` offline in the new version, from the packages pacman itself asks for, with the user's own ones;
   - **SteamVR, Meta's parts, hand tracking:** the files that are not there yet, read out of Valve's and Meta's images
     without downloading the rest of them;
   - **ours:** what the version before had from our scripts and binaries is taken out, the files our scripts had edited
     are put back as their package had them, then the new version's scripts run. So nothing stale is left, and an edit
     never piles up on an older one;
   - **Steam** updates itself and is never touched.
4. Its boot image is written to the slot in use, read back, **after** the other slot got the image that works. When the
   boot image did not change, no partition is written. A slot that does not hold an image of ours is never written.
5. `try` names it. At the next start the initramfs counts one of its three starts down and boots it.
6. `quest1-update-confirm.service` keeps it once Meta's mounts, Monado, Steam and SteamVR have all run for a minute without
   a restart. Both slots then hold its boot image, and the version before stays until the next update. If that does not
   happen within 7 minutes, it says why in `boot/failed` and restarts into the version before.

An interruption at any point (power cut, full disk, no network) leaves the version in use as it is; the next
`install` goes on after the last finished component. It starts again from the top when a package was installed or removed
in the meantime. When a package changes while a finished update waits for the restart, a pacman hook drops that update, and
the next check offers it again.

### A release that is replaced meanwhile

The test version is replaced at each push to `main`. Until 2026-12-24 an install read the manifest at its start and took
`native-arm64.tar.zst` from the release at its end: a push in between stopped it there, and trying again began from nothing, because
the commit was another one (issue #171: 2.9 GB again).

- **What is ours comes first**: the source tree, the binaries and the boot image are on the headset, checked, before the first
  component. From there on the release may change or go: everything else is pinned in the tree. If the manifest is missing, or a file
  is not the one it names, the release is just being replaced: all is read again from the manifest, 8 times 5 s apart. The app does the
  same for `installer.img`; the boot image it flashes comes from the headset.
- **A new try at another commit goes on** (`installer/update.py` `begin()`): the half made version takes the new commit's name, the
  components that are the same there stay, the others are made again over what is there, as an update does. A component that was only
  begun counts too, also when the version in use has the right one. "The same" is stricter than the key: it also covers all
  that `sources.json` says of the component (the key of `frame` does not hold the folders left out of SteamVR). A change in *how* a
  component is made is only seen through `RECIPE`, as for any update.
- **It begins again from nothing** when the packages or Holo are others at the new commit (pacman neither goes down nor removes what
  is not asked for any more), or when our scripts and binaries are in the version already: they are the last component, so that is the last
  seconds of an install, with nothing left to download but a power cut to fear. The Steam client's packages stay even then.

How long the release is inconsistent, measured on GitHub's own log and file dates (push of 2026-12-24, 02:03 UTC): 6.4 s for the whole
replacement, 79 MB; the four files are uploaded side by side in 2 s, and the manifest, removed first, is back 3 s after they
began. Uploading them under other names and renaming them afterwards was looked at and not done: a removal and a renaming for each of
five files is ten requests one after the other, no shorter. `tools/ci/releases.py` stays as it is.

Proven by `tests/test_update.py`: a release replaced in the middle of the components, at each of our three files, and with no
manifest for a while; eleven failures followed by a try at another commit, for an install and for an update of a system with a user's
things in it, each compared file by file with one that never saw the first commit; the second try killed too. Not yet run on a headset.

Closed on 2026-12-22, in the review of the whole repository:

- **A first install cut right after the formatting** (no network yet, cable pulled) left a disk where the app found nothing
  of ours: "Update or repair" refused to go on. What it is making is now written down before the first download.
- **An update finished while the PC was stopped before it wrote the boot image**: started again, it said "ready" without
  naming the slot, and the app ended with "Done" and the old boot image. The slot is named again.
- **A package installed or removed during the update** was not in the new version. It is noticed at the end, and the update
  asks to be started again.
- **`rollback` while the new version is on trial** goes to the version before (it went one further back), and the
  confirmation running beside it stops instead of keeping the new version.
- **The room after an update or a way back** (2026-12-24, by reading): Meta's map of the room is in `/vision`, which was in each version's own
  root, while its number, the anchors and the playspace are shared. A room made again between an update and its first start, or after it and
  before "Go back", met the other version's map, and stayed lost until it was made once more. It is in `/data/vision` now, bound over
  `/vision` at each start (`holo-android-tracking setup`); the first time, the newest of the versions' maps goes there.
- **A full storage** (the same day, by reading): SteamVR's unit writes its settings before each start, and that write's failure kept SteamVR
  from starting, so that nobody could delete a game in the headset. The last start's settings stay, then.
- **Switched off for more than 10 days**: systemd's daily clean-up of `/tmp` took our state files 15 minutes after the start, once the
  network had set the clock. They are not its business any more (`/etc/tmpfiles.d/quest1-tmp.conf`).
- **"Go back" from the PC, twice** (2026-12-24): the headset changes the version, then the PC writes its boot image. When that second part failed
  (a cable pulled), the button pressed again went back to the version the user was leaving. The same way back is now given again as long as no
  system has run since, which systemd's random seed tells: it is written at each start and stop.
- **After a power cut**, our own disk is mounted normally at once, so the journal is replayed before the look at it.

### `/etc`

Every version has its own `/etc`, which starts as a copy of the one in use. The update knows what our scripts had written
there (`usr/lib/quest1/ours.json`). For each file they write:

- not changed by the user: the new one is taken;
- changed by the user: **theirs stays**, the new one is put beside it as `<name>.q1new` (which goes once the file is ours again);
- removed by the user (`systemctl disable`...): it stays removed;
- users, groups, `hosts`, `pacman.conf`...: our scripts add to what is there, so their result is taken;
- a package's configuration file: pacman's own rule (`.pacnew`);
- `resolv.conf`: NetworkManager writes it at each connection, so it is nobody's choice: not kept, not named (until 2026-12-28 every
  update said that it was the user's).

Nothing of ours may write into a file that an install script writes, it would pass for the user's: until 2026-12-24 the
microphones' names, in a headset set to another language, were put into the three PipeWire files at each start, and what later
versions had in these came as `.q1new`, unread. They are in a file of their own now, and an update recognises the three with their
English names back (`installer/parts.py` `MIC_NAMES`).

`quest1-update status` lists the files concerned. What changes in `/etc`, `/usr/local` or `/opt` between the making of the
version and its first start (a Wi-Fi network added before the restart) is carried over at that start
(`quest1-carry.service`).

A system of the first installer has no such record: a file of `/etc` that our scripts write is replaced there, and the old
one is kept as `<name>.q1old`.

### Files of ours outside the version

A few of our files live in the shared folders (libraries in `/data/local/tmp`, the boot logo in `/var/cache`, defaults in
the user's folder). A version keeps its own copies (`usr/lib/quest1/seed`), and `rootsel.sh` puts them in place when another
version ran last, also on the way back. In `/home` and `/root` only what is missing, never over a file that is there.

### When it does not start

| What fails | What happens |
| --- | --- |
| The new system starts but does not run well | `confirm` restarts into the version before after 7 minutes |
| It hangs or crashes before that | each restart uses up one of 3 starts, then the version before boots |
| Its boot image does not start | the bootloader takes the other slot (the image that works) after 7 starts (below). The initramfs then sees that it runs from the other slot, does not try the new version, and the old one puts its image back |
| The power goes while the boot image is written (a fraction of a second, only when it changed) | the other slot holds the working image; same way back |
| The disk is full | nothing is started that does not fit. If the count of starts can't be written, the new version is not tried |

`quest1-update rollback` goes back at any time to the version before, and again forward.

### The bootloader's count of starts

The partition table holds eight bits for each slot in the entries of `boot_a` and `boot_b`: priority, active, starts left (7 after
`fastboot set_active`), "runs well", "does not start". Every start of a slot that never said "runs well" takes one off; at 0 the
bootloader takes the other slot, and when that one is at 0 too nothing starts any more, not even `fastboot boot` ("Failed to
load/authenticate boot image: Load Error"). Android says it at each start. **SteamOS did not until 2026-12-23**: an installed headset
stopped at its 7th start, and every headset would have ended in the bootloader menu after 14.

Every value we write is one that Android writes itself, read in its boot control library (`bootctrl.msm8998.so`, 2026-12-23):
`| 0x40` for a slot that runs well (its count stays), `0x3F` for a slot to try (7 starts, active, the highest priority).

- `quest1-update confirm` says it for the slot in use at the first start that is no trial (`installer/gpt.py`; written once). The
  other slot is only touched when it has started this installation and the bootloader gave it up: its image is put in order, then it is made
  active again.
- An update with a new boot image takes it back for the slot it writes, with 7 starts: this is what makes the bootloader come back
  by itself from an image that does not start. The slot that keeps the image that works is marked good first.
- **Only a slot that is known to be whole is ever offered to the bootloader**: one that has started this installation (`boot/started`), or that Android
  said runs well. Each slot has a bootloader of its own. Meta's updater, its cable pulled, leaves half of one in the slot it was writing, marked as
  not to be started; until 2026-12-24 the first start of SteamOS on the other slot cleared that mark ("the bootloader gave it up"), and the
  next boot image that did not start would have led the headset there, to something only a repair shop opens (found by a review; it
  happened to nobody). Without such a slot an update has the initramfs' way back alone.
- The app fills a count up that is about to run out (`set_active` of the same slot) before it starts anything from the bootloader.

The table is on the disk that holds the bootloader's own partitions (`sde`), so `gpt.py` checks both of its copies first and writes
nothing on any doubt, changes one byte of the entry and the sums, and writes and reads back the spare copy before the first one
(Android writes the first one first; the result is the same). The bootloader itself writes the same bytes at each start that it counts.

On the owner's own installation (2026-12-23) the byte of `boot_a` went 0x3F, ... 0x27 in three starts: nothing had said "runs well".
`quest1-update-confirm.service` started only with a version on trial. It starts each time now; run by hand there it wrote 0x67 in both
copies of the table (0x40 set, the count left at 4), as Android's own boot control does.

**A boot image that does not start, tried on the headset (2026-12-24).** An update made on purpose of a boot image whose system only
restarts, installed as any other (`tools/pack-local.py`, then the app's own update). Slot `a` was put on trial with 7 starts, `b` said to run
well; the headset restarted by itself seven times, the bootloader took `b`, and SteamOS answered on the USB network **2 min 35 s** after the
restart. It started the version in use, named the failed one ("has a boot image that does not start"), wrote the right image back to `a` (the
same sum as before the test), gave it 7 starts again and removed the failed version. Nobody touched the headset. A slot whose image is so
broken that the kernel hangs instead of restarting was not tried: that one needs the power button, once a start.

**What the same test found first: an update could stop half way.** Its first run ended with "No such file or directory:
/sys/class/block/sde1/uevent" just after the first slot was marked. A program that closes a disk it wrote to makes udev read the disk's
partitions again, and all of them are gone for a moment (the kernel's log shows it), `boot_a` too, which the update looks for next. Nothing
was written wrong: it stopped with both slots good. Now the disk stays open until the update ends, a partition that is not there is looked
for again for 3 s (`gpt.py`), and udev is told not to watch the headset's own disks (`61-quest1-disk.rules`, device/holo-android-blobs.sh:
no reading after such a write any more). `tests/test_gpt.py` has both.

### A repair

The app's "Repair SteamOS" (`update.py install --again --whole`, from the micro Linux; it runs in the system in use too) makes the
release in use once more, as a version of its own: an update skips the components whose key did not change, a repair makes them all.
SteamVR, Meta's system, the hands' and our files are taken again from their sources and compared; the packages are checked with
`pacman -Qkk`, and those with a file that is gone or changed are installed again. What the update keeps, a repair keeps, `/etc` by the
same rule. The version then starts on trial, as any other. On the headset: 3 min 6 s, 190 MB downloaded.

From the micro Linux it begins with the file system itself (`e2fsck -f -y`): nothing else checks it. Added after that run, not timed on
the headset yet.

**A version that failed, beside Meta's boot image (2026-12-26, read in the code)**: with a system that is started from a PC, `boot_a` and `boot_b`
hold Meta's image. When a new version did not start there, the one before came back, but putting the boot partitions in order refused
Meta's image (rightly) and ended the clean-up: an error at each start, and the failed version kept its gigabytes. A partition that
does not hold our image is now left as it is, and the rest is done.

### What an install goes on without (2026-12-28)

All that an install downloads is checked by its hash, goes on where it stopped and is asked for up to 15 times; what does not come stops the
install with a message. Two files are the exception (three things since 2026-12-29, with the Steam Frame's performance overlay, docs/frame-features.md), as SteamOS runs without them: the PS VR2 Sense controllers' pictures (one file on a
contributor's cloud drive, which refuses it for hours once it was asked for too often) and the charge screen's font. Until 2026-12-28 a headset
that did not get them stayed without until its next update, and nothing said so.

`quest1-complete.timer` now runs `quest1-update complete` 2 minutes after each start and then every 15 minutes, while one of them is
missing (`installer/parts.py`, `LATER`; the service's conditions name the same files, so that nothing starts once they are there). It
downloads in the background, from the mirrors too, and holds the updates' lock only to put a file in place. The pictures show from the next
time the controller connects. `tools/ci/sources_check.py` downloads
them whole, each day, from each of their addresses: an address that is gone is a warning, all of them an error. It used to ask for one byte,
which Google's drive answered while it refused the file ("Quota exceeded", 2026-12-28): the check said ok and no headset got the pictures.

## The first installer's system

It is the version called `legacy`: `/usr`, `/etc`... at the top of the file system. An update makes the new version beside
it, from it, and boots the new one on trial like any other; the old one stays where it is as the way back. The update after
that removes its folders, but not one the user made at the top of the file system, which becomes a shared one. It has no
`quest1-update` and its boot image does not know versions, so this first update is made by the app.

The development layout (`/data/steamos/holo.img` in Android's userdata, started by `fastboot boot`) works the same way
inside the image; its boot partitions hold Meta's image and are not written: the next `fastboot boot` has to use the
version's own `boot.img`.

## Another place to update from

`base=<URL>/` in `/etc/quest1/update.conf`, or `--base`, takes the updates from any folder that holds a release's files
(`tools/ci/releases.py pack` makes one).

**A version built on a PC, over the USB cable** (2026-12-23): `tools/pack-local.py` makes the folder out of the working copy, and the PC
app offers it on the headset's page (app/README.md, "Installing what you built"). The app gives the files at an address of the PC's
own (127.0.0.1), lends that port to the headset for as long as its ssh connection lasts (`ssh -R`), and runs `quest1-update install
--again --base` with it. All the rest is an update like any other: made beside the version in use, on trial at the next restart, given up
if it does not run well. An installation gets the same address from the app (`"base"` in `POST /install`, installer/agent.py), which only
takes 127.0.0.1 there.

To move Holo, SteamVR or Meta's parts to a newer version, change their pins in `installer/sources.json`.

## Tests

On a headset, with the app (2026-12-23, installer/README.md, "the whole life of a headset, with the app"): an installation, two
updates from the running system (45 s each; the boot image written to the slot in use, the new version kept by itself after its two
minutes on trial), a way back (43 s) and a repair (3 min 6 s). A version that cannot start, its systemd replaced by a program that
ends at once: three kernel panics, and the version before runs again 2 min 40 s after the restart, by itself; the app says so. A version
whose Monado is missing: it starts, is given up after 7 minutes, and the version before is back 7 min 50 s after the restart, with the
reason ("monado.service activating (185 restarts)"). What ran before:

1. **[`tests/test_update.py`](../tests/test_update.py)** (in the unit tests, as root on Linux; CI runs it): the real
   machinery (overlays, chroots, hard links, `rootsel.sh` run by a shell) on a small made-up system: an install; an update
   that keeps what a user did everywhere an update could break it, with the version in use unchanged by one byte; an install
   and an update **killed at 40 points each**, killed again while they recover, then compared with an undisturbed run; a
   version that does not start; a boot image that does not start; the way back and forth; a full disk, before and during;
   a package installed meanwhile; a system of the first installer taken over; Meta's boot image never overwritten.
2. **The real system in WSL** (x86, arm64 programs through qemu-user): the first installer's image was built with its own
   code, the new one installed next to it, and the two compared file by file. Same contents, modes, owners and attributes,
   but for the update's own files, the machine's id and keys, and what `slim.txt` leaves out. `tools/ci/image_tests.py`
   passes on it.
3. **The app's code on Windows** (the first app's, in Go) against the agent in the micro Linux's own root (Alpine, busybox):
   a whole install through the app's tunnels, resumed once after a real failure, an update, a way back.
   **Packages:** an update to a made-up next state of Holo's repositories: openssh, bluez and lsof replaced by it, a package
   the user had installed kept, their `sshd_config` kept with the new one as `.pacnew`.
4. **A virtual machine** ([`tools/vm/vm.py`](../tools/vm/vm.py)): the installed system on QEMU's arm64 board, with the
   headset's kernel tree and patches (`tools/build-boot.sh vm`), our initramfs and a disk laid out as the headset's. It has
   nothing of the headset's hardware, so SteamVR and Meta's services do not run, but it is Linux 4.4's ext4 and overlayfs,
   our init, and systemd:
   - **a system of the first installer taken over while it runs**: 4 min 30 s (emulated), 115 MB downloaded (most of it to
     find that nothing of SteamVR's and Meta's had changed), the boot image written to the slot's partition and read back;
   - the same with **the power cut four times** at random (during the SteamVR step twice, right after our scripts, and while
     the version was finished): each time the journal was replayed, the old version started and the update went on; the result
     and the old version are the same files as without the cuts;
   - **a version that does not run well**: started by systemd, whose units need hardware that is not there; after 7 minutes
     `quest1-update-confirm` gave up, wrote why, and restarted; everything was unmounted cleanly and the initramfs started
     the old version;
   - **a version that runs well** (that verdict given by hand): kept, the other slot's partition written too.
   - **an install from the installer's own image**: its micro Linux, with 3.7 GB of memory as the headset, an empty disk, and
     the app's code on Windows in front: 16 minutes (emulated). Then the first start (its files in the shared folders put in
     place, the swap file made, systemd up to the end), and **an update by the installed `quest1-update` itself**, from a
     folder holding what a release does: 2 min 20 s, the boot image written.

5. **On GitHub, for each test version** (`full-image.yml`, above), of which the virtual machine's part is
   [`tools/vm/scenarios.sh`](../tools/vm/scenarios.sh). Written on 2026-12-22, not run yet: read its first results before
   trusting them. The releases themselves: `tests/test_releases.py`, with a stand-in for GitHub.

6. **On the headset, by the programs Steam's settings call** (2026-12-25, over Wi-Fi, with a new kernel): `steamos-select-branch preview`, `steamos-update check`,
   `steamos-update`. Ready after 1 min 30 s, the boot image written to both slots, a normal restart, ssh 37 s after it was asked for, and the version kept 79 s after
   the kernel's start. Steam's page itself, clicked by a person, was not part of it.

Still to be seen on a headset: Steam's settings page with its helper on an installed system, and the mark in the partition table
(on a copy of the headset's own table it writes, byte for byte, what Android wrote at its next start) with the bootloader's way back from a boot image that
does not start.

To run the virtual machine:

```sh
tools/build-boot.sh vm work kernel-out                          # Image.vm
python3 tools/vm/vm.py disk base.raw userdata.raw boot.img      # userdata.raw: installer/README.md, "By hand"
python3 tools/vm/vm.py initrd rd.gz boot.img --tree .
python3 tools/vm/vm.py run base.raw --kernel kernel-out/Image.vm --initrd rd.gz --log boot.log --timeout 600
python3 tools/vm/vm.py cuts base.raw ... --job update.sh --share DIR --times 9    # the power cut at random moments
```

## Parity: the headset, the repository, a fresh install, an update (2026-12-27)

Several times something worked on the development headset only, because a file, a setting or a build had been put there by
hand. A fresh or an updated headset then lacked it, or had an older one.

| Kind of fault | Seen | What catches it now |
| --- | --- | --- |
| State made by hand that no script makes (the `/system` mount point, `/etc/quest1-tracking`, a masked unit, `/usr/bin/steam`) | 2026-11-21, 12-18, 12-23 | `image_tests.py` (its required list, units' programs) for what it names; `parity.py` for the rest, on a headset that has the hand's file |
| A program built or copied by hand, not in the archive or not installed (Encore, the WMR shim, fastfetch) | 2026-12-19, 12-24, 12-25 | `tests/test_packed.py`; `image_tests.py static --native` (every file of the archive installed); `parity.py` |
| A binary that only the real build gets wrong (`sqrtf`, atomics) | 2026-11-21, 12-23 | `tests/test_bionic_symbols.py`, the build itself |
| A script that needs a file a new system has not (`set -e`, Wi-Fi, time zone) | 2026-12-18, 12-20 | the full-image check's fresh install; `tests/test_shell_set_e.py`. What only shows at run time on a first start (boundary, Steam's welcome, settings): **not caught**, installer/README.md says how to replay one |
| An update that does not renew, or does not remove, what a fresh install would not have | hidden until 2026-12-27 | the fresh-against-updated comparison (below) for what differs since the last release; `parity.py` on an older headset |
| A file put by hand, later shipped as it was: in no record, so never removed again | 2026-12-27, 168 files on the development headset | `parts.py record()` takes it for ours in the folders where only the install writes; elsewhere `parity.py` lists it |
| Left in `/run` (a bench's drop-in that makes something work) | often | `parity.py` |
| A kernel started from RAM instead of the installed one | often | `parity.py` |

Not caught by anything off the headset: what a person wearing it sees, choices made in Steam's or SteamVR's settings (they
are the user's, in `/home`), and the muted or unmuted state of a device.

### `tools/headset-dev/parity.py`

```sh
python3 tools/headset-dev/parity.py                                    # the headset on USB, against HEAD
python3 tools/headset-dev/parity.py --native native-arm64.tar.zst      # the version's own archive: its binaries verified too
```

It reads only, over ssh, about 10 s. Never `/home`, `/var`, Wi-Fi profiles or keys. Exit status 0: the same; 1: something
differs; 2: nothing differs but some files could not be verified. What is expected comes from the install's own records on the
headset (`usr/lib/quest1/manifest.json`: every file our component wrote, with its hash, since 2026-12-27; `ours.json`,
`files-frame.json`, the seeds, pacman's database) and from the repository; there is no list of files to keep up to date.
Anything under `/usr` or `/opt` newer than the version was put there after it. A version installed before the manifest
needs `--native` for its binaries (the release's file: it is checked against the version's key), and the files its scripts
generate are listed as not verified. The allowlist is in the script, one reason per line.

### Fresh install against update (full-image.yml, job `from-release`)

After the last release was installed and updated to the version under test, that version is installed from scratch on the
same runner and the two version folders are compared (`image_tests.py tree`, `compare`). A file of ours (recorded by either
install, or where only the install writes) that differs, is only there once or only there the other time fails; packages,
Valve's files and caches are listed. A component whose way of being put in place changed without its key changing
(`parts.py` `RECIPE`) shows here: installed headsets never run it again.

