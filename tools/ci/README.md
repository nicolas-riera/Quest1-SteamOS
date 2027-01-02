# tools/ci

- `pr_checks.py BASE [HEAD]`: the repository rules on what a change adds (personal data, binaries, CRLF, shell and
  Python syntax; shellcheck and pyflakes as warnings). Run by `.github/workflows/pr-checks.yml`; run it yourself before
  committing: `python3 tools/ci/pr_checks.py origin/main`.
- `local-ci.sh` and `miniact.py`: run a workflow of `.github/workflows` on the PC before pushing, as GitHub would.
- `image_tests.py`: the checks of a whole installed system, run by `.github/workflows/full-image.yml` (below).
- `image_turn.py`: the first job of `full-image.yml`: a push that `prebuilt.yml` builds too leaves the image to the run
  that prebuilt's end starts. No run of main cancels another (2026-12-22): GitHub shows a cancelled run as a failed one.
  An image run waits for the one in progress; only a third one within its ~20 minutes takes the waiting one's place.
- `prebuilt_plan.py`: the first job of `prebuilt.yml`: the test version is replaced for every change of what a headset gets, but
  the kernel, the arm64 binaries and the PC app (Windows, Linux's two, macOS) are built again only when a file they are built from changed since the
  test version. A pull request's app is built by `pr-checks.yml` alone.
- `releases.py`: the test version, the releases, the checks before and after one is published, and their withdrawal
  (docs/updates.md, "From a push to a headset").
- `discord.py`: a release told on the project's Discord once it has passed its checks (`release.yml`): a message with a ping of the role that asked for it, what is new and the downloads,
  then the fixes. Discord takes 4000 characters in a message: a longer list goes on in the next one, between two lines. Its two webhooks are secrets of the repository: `DISCORD_WEBHOOK`, and `DISCORD_WEBHOOK_TEST` for a channel of one's own, where "release",
  "try the Discord message" in the Actions tab sends the last release's without a ping. A webhook cannot write private messages: a server with nobody else in it is the way to look at one.
  `discord.py v0.2.0 --file TEXT.md --show` prints what the next one would be
- `winget.py`: the PC app's package for winget, from a release: three files, sent nowhere (docs/updates.md, "The app's package for winget").
- `sources_check.py`: `sources.yml`, every day: what `installer/sources.json` pins is still on its owner's server.
- `steamui_check.py`: `sources.yml`, every day: the scripts of the Steam client that Valve gives out, and of its beta, still have what
  `device/q1-steamui-patch.py` hooks. Read in memory, nothing kept. Red: an update of Steam is about to undo one of our patches.
- `test_version.sh`: the test version's files, and a new installation of them: the first steps of `full-image.yml`'s two jobs that need one.
- `next_version.sh`: a made-up version after a given one, to test an update.
- `arm_setup.sh`, `clean_up.sh`: the first and last steps of `full-image.yml`'s jobs.

## The full image build (`full-image.yml`, `image_tests.py`)

`.github/workflows/full-image.yml` installs the whole system from scratch on GitHub's arm64 runner (`ubuntu-24.04-arm`),
exactly as a user's headset does (`installer/update.py`), into a file the size of its `userdata`, checks it, updates it, checks
it again, then deletes everything:

1. the test version's files are downloaded and checked, then served on the runner itself as the releases page would. When the
   test version is not the tested commit (a push of this workflow alone), its binaries are used with the checked-out sources,
   the run says so (a warning), and gives no verdict;
2. `image_tests.py bootimg` on the boot and installer images: the Android header and its SHA-1 id, an arm64 kernel
   with its device trees, the ramdisk (gzip'd newc cpio) and the paths it must hold, and `/init` parsed (`sh -n`) by the
   ramdisk's own busybox (the runner is arm64);
3. `update.py fresh` installs into the file through a loop device, natively (its chroot steps need no qemu there);
4. `image_tests.py static` (root): the file mounted read-only under a throwaway overlay, and on it the root put together by
   the boot image's own `rootsel.sh`; ext4 features that kernel 4.4 mounts (no `metadata_csum`, no `orphan_file`), the size
   of `userdata`, a clean state; what the install must leave (systemd, SteamVR and `steamvr-q1`, our driver and its
   registration, Monado, libhybris, q1trackd, the layer, Meta's files, the v72 files, the repository, the version's
   description and boot image, the Steam client, the `steamos` user and its groups, the tracking and logs settings, GTK 2,
   the first-boot setup file); every enabled unit link leads to a unit file; every `Exec*` program of the units in
   `/etc/systemd` exists and is executable (one on a run-time mount, `/system`, `/run`..., is a warning); `ldd` in the root
   over our glibc ELF files in `/usr/local`, `/opt/monado`, `/opt/quest1-steamvr`, `/opt/quest1-freedreno`, `/opt/hybris` (bionic-linked ones are
   skipped: their libraries are Meta's, found at run time; Valve's GTK 2 copies only warn); `pacman -Dk`;
5. `image_tests.py boot` (root): the system's own systemd as PID 1 in `systemd-nspawn` (private network, under a throwaway
   overlay), until the boot finishes or 15 minutes. It fails on core breakage only: a boot that does not finish, a state
   other than `running`/`degraded`, journald, D-Bus or logind not active. Most of our units need the headset (Meta's mounts,
   the modem, the panels, SyncBoss, the USB gadget) and fail there: they are listed in the step summary with their journal
   in the log. `EXPECTED_FAILED` in `image_tests.py` is the allowlist of the seven that fail there for want of hardware,
   taken from the first green run (2026-12-21, issue #119); a unit outside it is a warning in the summary;
6. `update.py install` updates it to a made-up next version (a changed script), with files in place of the boot partitions,
   and steps 4 and 5 run on the result, whose root must be the new version;
7. in a job of its own, beside the others and on its own installation (`vm`), `tools/vm/scenarios.sh`: the installed system in QEMU with the headset's 4.4 kernel (job `vm-kernel`, kept in GitHub's cache
   while `kernel/` does not change): an update with the power cut three times, then that version started by systemd, which
   cannot run well there, so the one before must come back; at the same time, on another disk, the same version kept, and rolled back;
8. the work folder is deleted in an `always()` step, also after a failure or a cancel. Of the installed system nothing is
   uploaded or cached: no Meta or Valve file outlives the run.

**How long it takes.** 47 to 56 min until 2026-12-27, read off the runs: three container boots of 678 s, 600 of them for one unit that waited
for Steam (`quest1-encore.service`; nothing waits for it now); 420 s until the virtual machine gave up a version that cannot run well there
(`q1hurry`: 60 s, in that machine only); and one step after the other. A boot over 3 min is a warning of the summary now. The PC app of a
release (6 to 16 min) starts from the dependencies that `prebuilt.yml` built.

Two more jobs: `from-release` installs the last release with that release's own installer and updates it to the test version
(nothing to do before the first release), and `verdict` writes success or failure on the commit (status `whole-system`), with the
sha256 of the manifest that was tested. `release.yml` refuses a version without it.

There is no Quest 1 emulator: QEMU has no SDM835, Adreno 540, SyncBoss or camera model, and Meta's msm 4.4 kernel does
not boot on its virt machine. The container boot checks the userspace (units, users, libraries, systemd's ordering) on
the runner's kernel, not the hardware path: a flashed headset is still the only full test.

Triggers: by hand (Actions tab), weekly (Mondays: Steam's client moves without a commit here), after each green `prebuilt`
build of main (the commit it built), and on pushes to main that touch only this check's own files. One run at a time. The
workflow as it is since 2026-12-22 has not run on GitHub yet: its commands ran in WSL (qemu-user), but for the container
boots, whose place a virtual machine took (docs/updates.md, "Tests").

The parsing parts of `image_tests.py` are tested by `tests/test_image_tests.py`; `bootimg` was run on the `prebuilt`
branch's images of 2026-12-18 (in WSL, and through qemu-user for the ramdisks' busybox). The rest (mounts, chroot,
ldd, pacman, the container boot) only runs on GitHub, and its first results are to be read before they are trusted.
It can't run in `local-ci.sh`: the job is arm64.

First run, of the first installer (2026-12-18, run 50348928842, d1b135f): the downloads (~20 min) and the build's first steps went through, the
boot and installer images passed. Three findings:
- `device/install-image.sh` stopped in the `native` step, without a message: holo-audio.sh's `install_denoise` ended on
  `[ -f default-nodes ] && sed ...`; the file is not on a fresh image, the false test became the function's status and
  `set -e` ended the script (the development headset has the file). Everything install-image.sh does after
  holo-audio.sh, and the steps `ours`, `finish` and `sparse`, were missing from the image: the static checks failed on
  exactly those. Fixed with an `if`; `tests/test_shell_set_e.py` now finds any function of a `set -e` script that ends
  on a test joined by `&&` (it found a second one, in holo-android-tracking.sh's `meta_up`).
- The build step stayed green: GitHub's default shell (`bash -e`) has no `pipefail`, and build_image.py's status was
  lost behind its `| grep -v @progress`. The workflow now runs `shell: bash` (with `pipefail`).
- `image_tests.py static` raised a TypeError on the `steamos` user's row before its summary (a tuple given to `%`);
  fixed, `test_contents_on_an_empty_root` covers it.
The container boot ran on that incomplete image: its results are to be read again from the next run.

### Fresh against updated, and what was built against what is installed (2026-12-27)

- `static --native <archive>`: every file of the version's archive of binaries is in the installed system, byte for byte
  (the shared folders' files in the version's seed; files our scripts edit left out).
- job `from-release`, last step: `tree` of the system updated from the last release, then a fresh install of the same
  version into the same file and its `tree`, then `compare`. Our files must be the same; `MAY_DIFFER` in
  `image_tests.py` says what may not be, with why. That job runs beside `image`, which takes longer.
- not yet run on GitHub: a first difference there is either a real fault or a new line of `MAY_DIFFER`.

Without a headset, `tests/test_packed.py` checks that each folder of `src/` is built, that each file of the archive is named
by a script, and that each program of ours a script names is made. On a headset: `tools/headset-dev/parity.py`
([docs/updates.md](../../docs/updates.md), "Parity").

## Running a workflow locally (`local-ci.sh`)

From Git Bash on Windows with WSL 2:

```sh
tools/ci/local-ci.sh pr-checks              # both jobs, as a pull request of HEAD into the branch's upstream
tools/ci/local-ci.sh -e push pr-checks rules
tools/ci/local-ci.sh prebuilt boot          # the kernel, boot and installer images (~5 min of build)
```

It downloads Ubuntu 24.04's WSL root file system (the release of GitHub's `ubuntu-24.04` runner; hash checked
against Ubuntu's `SHA256SUMS`), imports it as a WSL distribution with a one-off name, sets it up as the runner image
is (a `runner` user with sudo without a password, the usual tools), and runs the workflow's jobs in it with
`miniact.py`. On exit, also after an error or Ctrl-C, the distribution is unregistered and its folder deleted, and the
script checks that both are gone ("nothing left"). `CI_ROOTFS=FILE` reuses a root file system you downloaded (that
file is left alone).

What `miniact.py` plays: `run:` steps with GitHub's shell (`bash --noprofile --norc -eo pipefail`), `env:`,
`working-directory`, `if:`, `timeout-minutes`, the `${{ }}` expressions the workflows here use, `GITHUB_OUTPUT` and
`steps.<id>.outputs`; `actions/checkout` (a pull request is checked out as the merge of HEAD into its base, shallow
unless `fetch-depth: 0`); `actions/cache` always misses; `actions/upload-artifact` copies the files. Other actions are
skipped and named. Jobs run one after the other.

Limits: only committed work is run (a git bundle of HEAD and the base). The jobs on `ubuntu-24.04-arm` (prebuilt's
`native`) can't run on an x86 PC; name the other jobs. The machine is close to GitHub's runner, not the same image:
a green run here is a good sign, not a promise.

Found this way before the first push (2026-12-15): Ubuntu 24.04 refuses `pip install --user` (PEP 668), and
`gcc-aarch64-linux-gnu` without its recommended packages has no arm64 C library headers.
