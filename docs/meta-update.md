# Meta's update, before SteamOS

A headset whose owner never updated it, or went back to an old version, gets Meta's last system before SteamOS: after the backup, by
Meta's own updater, from the PC app (issue #170). The code is `app/src/engine/meta.rs`.

**No headset with an old version was there to try it** (2026-12-24). What is written here was read in Meta's packages of 56 builds, from
v3 to v50 (by range requests, with `installer/payload.py` and `ext4read.py`); each point says what stands behind it.

Tags: **[V]** read in Meta's files, or seen on a headset; **[W]** said by Meta's support or by people on the web; **[?]** not known.

## Why

- Meta's `libsyncboss`, which SteamOS uses, drops all the data of a controller whose firmware is not the one it was built with
  ([controllers-native.md](controllers-native.md)), and it compares the sensors' MCU (SyncBoss) the same way. SteamOS never writes either. Since
  2026-12-30 it reads the controllers with an older one all the same (section 11 there), not tried with a real one yet.
- What each version brings [V]:

| | controllers (`lcon_archive.bin`) | sensors (`syncboss.bin`) |
| --- | --- | --- |
| v3 (the first) | 1.10.5 | |
| v7, v8, v9 | 1.12.1 | |
| v10, v11 | 1.14.1 | |
| v12 to v32 | 1.14.2 | |
| v33 to v35 | 1.16.1 | |
| v37 to v47 | 1.17.2 | other builds |
| v49, and the four builds of v50 | 1.17.2 | the last one |

**What happens without it** (2026-12-26, issue #261, somebody else's headset [V]): it was on v28 and already in its boot menu, so the app could not
ask Android and said nothing. SteamOS went on it, and the first start showed the dark blue of a tracking that does not run, for good: the sensors HAL ended at each start with
"Firmware and HAL not version matched. FW: 2.15.1, HAL: 2.28.0". No head, no cameras, no controllers, as one chip has them all. The way out is Horizon OS: its
`init` runs `fw_init`, which writes the chip's firmware when it is another one, and waits for `vendor.syncbosshal.fw_update_complete` before it shows its
animation [V], so one start of v50 is enough [?].

So an update is asked for below v50. Every build of v50 has the same firmware as the last one: none is asked for there.

## What the app does

1. **The versions**, under Android, without root: `ro.build.fingerprint`, `ro.build.date.utc`, and `dumpsys OVRRemoteService` for the
   controllers. The dates tell old from new, since they count up and the builds' numbers do not always look like it. "v7" comes from a
   table of the builds' branches, made from the version of `VrShell.apk` in each package; a build that is not in it is asked for that
   version. A headset that does not say its version (in its bootloader, running SteamOS, another answer than these) is let through
   here, and the page of the checks has no line about it. **The installer then looks at it**, before anything is erased (2026-12-26): it reads
   `build.prop` in the system of the slot in use, mounted read-only ("horizon" of `GET /info`), and below v50 the app goes to the page of step 2.
2. **After the backup**, or the no to it, the page that offers the update. "Go on without" is there: it is the owner's headset.
3. **The package**, 834 MB, the one that the installer reads too (`installer/sources.json`, `meta_ota`), with its sha256. A download that
   is cut goes on where it was, also after the app ended.
4. **Meta's updater**: `adb reboot bootloader`, `fastboot oem reboot-sideload`, `adb sideload`. It is what "Sideload update" does in the
   headset's boot menu, and what Meta's support tells people to do with a Quest 1 [W]. Nothing else writes: no `fastboot flash`,
   no partition.
5. **The verdict is the system that starts next**, never what adb says: the updater hangs up as it restarts. The old system again after a
   package that went through is a refusal; after one that was cut, the app starts it again once by itself.
6. **The controllers**, which Android updates by itself. The page shows both; it goes on once both have 1.17.2, or the only one that is
   paired, or by "Go on without waiting" (one is lost, broken, or never paired).
7. The page that says what will be erased, then SteamOS.

Cut anywhere, it starts again from what the headset is, not from what the app remembers: only the headset's number and the backup are
kept (`meta-update.json`).

A headset on v50 with a controller that says an older firmware only gets step 6.

### By hand

The page of an update that stopped says how to do it in the headset (Settings, System, Software update). It looks at the version meanwhile
and goes on by itself. Whether Meta's servers still offer v50 to an old Quest 1 over Wi-Fi is not known [?].

## What stands behind it

- **From any version**: the package is a whole one (`ota-type=AB`, only full operations), without `pre-build`, `ota-downgrade` or a wipe
  [V]. They are signed with one key, which the recovery of v3, v7, v10, v20, v28 and v50 trusts [V]. v50's recovery compares the
  times of the builds; v7's has no such check [V]. `oem reboot-sideload` is in the bootloader of every version looked at, the first
  included [V].
- **The data stays**: nothing in the package wipes, and people say so [W]. The updater wants a battery that is not nearly empty [V]; the app
  waits for 30 %.
- **The unlock stays** [?]: it is in `devinfo`, which is in no package [V]. The tools that unlock a Quest 1 want its last build, so most
  unlocked headsets were on v50 once.
- **Only the slot that is not in use is written** (Android's A/B), so an update that is cut leaves the headset as it was, and the old slot
  keeps its whole boot chain: `xbl`, `abl`, `tz`, `keymaster`, `modem`, `boot`, `system`.
- **SteamOS therefore goes to the slot that is active after it**, no longer always to `a` (`work.rs`, `active`): on a headset that Meta's
  updater just brought from `a` to `b`, slot `a` still has v7's boot chain. SteamOS's own updates stay in the slot in use
  ([updates.md](updates.md)). The other slot, where the bootloader goes after 7 starts that failed, has the older chain: SteamOS was never
  started on one [?].
- **The controllers** are updated by `trackingservice`, as soon as one that needs it is seen: `persist.ovr.skipctrlfwupdate` not set, a
  battery over 10 % (`persist.ovr.tracking.fwupdatebatterythreshold`), a limited number of attempts until the next start, and a firmware
  not older than 1.4.5: the first Quest's 1.10.5 is taken [V]. How long it takes is not known [?]; after 6 minutes the page says to restart
  the headset. The app sends `com.oculus.vrpowermanager.prox_close` meanwhile, so that the headset stays awake without being
  worn, and `automation_disable` at the end (both in Meta's power service [V]).

The dump's lines, which `meta.rs` reads by the names of their fields:

```
  Paired device: %s, Type: %6s, Calibration: v%d, Firmware: %s, Battery: %3d%%, Status: %s, Streaming: %s                                   (v8)
  Paired device: %s, Type: %6s, Firmware: %s, Battery: %3d%%, Status: %s, ExternalStatus: %s, TrackingStatus: %s, BrightnessLevel: %s        (v50)
```

## A backup of the old version, afterwards

A backup holds `boot_a`, `boot_b`, `system_a`, `system_b`, `userdata` and which slot was in use, and since 2026-12-24 the version ("v7"),
which every page that names a backup shows. Put back, that slot is active again, with the boot chain it always had: [app.md](app.md),
"What a backup puts back", has the partitions one by one. **Nobody has tried it after an update** (2026-12-24). What could go wrong, the
worst first:

1. **The data does not decrypt** [?]. Android ties the keys of `userdata` to its patch level. v50 renews them at its first start and then
   asks the keymaster to delete the old ones, which are those in the backup. It depends on whether this keymaster really forgets them.
   Then Horizon OS would ask to be reset: the old version would be there, not the data.
2. **The bootloader refuses the old boot image** [?], for a backup of v28 or older. The boot images say a version (`bootver=1` until v28,
   `1596585601` since v29) and the bootloader keeps the highest one that ran well, in `devinfo`. An older one is refused ("boot image version
   is not supported") unless the headset is unlocked the "critical" way. SteamOS's own boot image says `1596585601` too, so this holds for
   any backup that old, with or without Meta's update. Against it: the owner once started v7 on a newer headset. Meta's bootloader has a
   command that clears it (`oem reset-rollback-indexes`); the app does not use it.
3. The processor's own counter against old boot chains is 0 in v3, v7 and v50 alike [V]: the old slot's chain is not locked out.
4. The sensors and the controllers have the new firmware by then. The old Android ships its own, with a `lcon-downgrade.bin`, and puts it
   back by itself: on the owner's headset v7 did so with the controllers.

If the old version does not start, the headset is not lost: its bootloader is there, and the app installs SteamOS or Horizon OS as new.

## To check on an old headset

- the whole way from a version below v37, with both controllers, and how long the package, the first start and each controller take;
- that the bootloader is still unlocked and the PC still allowed after the update;
- the dump of `OVRRemoteService` while a controller sleeps, is updated, and is missing;
- the backup put back: whether it starts, and whether the data is there.
