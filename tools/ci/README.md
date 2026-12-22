# tools/ci

- `pr_checks.py BASE [HEAD]`: the repository rules on what a change adds (personal data, binaries, CRLF, shell and
  Python syntax; shellcheck and pyflakes as warnings). Run by `.github/workflows/pr-checks.yml`; run it yourself before
  committing: `python3 tools/ci/pr_checks.py origin/main`.
- `local-ci.sh` and `miniact.py`: run a workflow of `.github/workflows` on the PC before pushing, as GitHub would.
- `image_tests.py`: the checks of a whole built image, run by `.github/workflows/full-image.yml` (below).
- `image_turn.py`: the first job of `full-image.yml`: a push that `prebuilt.yml` builds too leaves the image to the run
  that prebuilt's end starts. No run of main cancels another (2026-12-22): GitHub shows a cancelled run as a failed one.
  An image run waits for the one in progress; only a third one within its ~20 minutes takes the waiting one's place.

## The full image build (`full-image.yml`, `image_tests.py`)

`.github/workflows/full-image.yml` builds the whole system image from scratch on GitHub's arm64 runner
(`ubuntu-24.04-arm`, ~113 GB free once the usual folders are removed), exactly as AGENTS.md section 5 does it by hand,
checks it, then deletes everything:

1. this commit's tree is staged as `stage/repo.zip` and `stage/repo` (`git archive HEAD`), so the image is built from
   the tested commit, not from GitHub's main; its version file names that commit;
2. `installer/prepare.py --move` downloads and hash-checks the rest from each owner's server: Holo, Holo's packages,
   Valve's arm64 Steam client, the Steam Frame's SteamVR, Meta's Quest 1 OTA, the v72 hand tracking files, and our
   binaries and boot images from the `prebuilt` branch (about 10 GB). When that branch was built from another commit,
   the run says so (a warning): the image then holds that commit's binaries;
3. `image_tests.py bootimg` on the boot and installer images: the Android header and its SHA-1 id, an arm64 kernel
   with its device trees, the ramdisk (gzip'd newc cpio) and the paths it must hold, and `/init` parsed (`sh -n`) by the
   ramdisk's own busybox (the runner is arm64);
4. `installer/build_image.py --consume` builds the image natively (its chroot steps need no qemu there);
5. `image_tests.py static` (root): the raw image mounted read-only under a throwaway overlay; ext4 features that
   kernel 4.4 mounts (no `metadata_csum`, no `orphan_file`), the size of `userdata`, a clean state, the sparse image's
   header; what the install must leave (systemd, SteamVR and `steamvr-q1`, our driver and its registration, Monado,
   libhybris, q1trackd, the layer, Meta's files, the v72 files, the repository and its version file, the Steam client,
   the `steamos` user and its groups, the tracking and logs settings, GTK 2, the first-boot setup file); every enabled
   unit link leads to a unit file; every `Exec*` program of the units in `/etc/systemd` exists and is executable (one on
   a run-time mount, `/system`, `/run`..., is a warning); `ldd` in the image over our glibc ELF files in `/usr/local`,
   `/opt/monado`, `/opt/quest1-steamvr`, `/opt/hybris` (bionic-linked ones are skipped: their libraries are Meta's,
   found at run time; Valve's GTK 2 copies only warn); `pacman -Dk`;
6. `image_tests.py boot` (root): the image's own systemd as PID 1 in `systemd-nspawn` (private network, the image under
   a throwaway overlay), until the boot finishes or 15 minutes. It fails on core breakage only: a boot that does not
   finish, a state other than `running`/`degraded`, journald, D-Bus or logind not active. Most of our units need the
   headset (Meta's mounts, the modem, the panels, SyncBoss, the USB gadget) and fail there: they are listed in the
   step summary with their journal in the log. `EXPECTED_FAILED` in `image_tests.py` is the allowlist of the seven
   that fail there for want of hardware, taken from the first green run (2026-12-21, issue #119); a unit outside it
   is a warning in the summary;
7. the work folder (downloads, image, overlays) is deleted in an `always()` step, also after a failure or a cancel.
   Nothing is uploaded or cached: no Meta or Valve file outlives the run.

There is no Quest 1 emulator: QEMU has no SDM835, Adreno 540, SyncBoss or camera model, and Meta's msm 4.4 kernel does
not boot on its virt machine. The container boot checks the userspace (units, users, libraries, systemd's ordering) on
the runner's kernel, not the hardware path: a flashed headset is still the only full test.

Triggers: by hand (Actions tab), weekly (Mondays: Steam's client and Holo's packages move without a commit here),
after each green `prebuilt` build of main (the commit it built), and on pushes to main that touch `installer/` or
`device/` without going through `prebuilt.yml`. One run at a time, a newer one replaces the one in progress. It
takes about 1.5-3 h (most of it the downloads and the build; not measured yet).

The parsing parts of `image_tests.py` are tested by `tests/test_image_tests.py`; `bootimg` was run on the `prebuilt`
branch's images of 2026-12-18 (in WSL, and through qemu-user for the ramdisks' busybox). The rest (mounts, chroot,
ldd, pacman, the container boot) only runs on GitHub, and its first results are to be read before they are trusted.
It can't run in `local-ci.sh`: the job is arm64 and downloads ~10 GB.

First run (2026-12-18, run 50348928842, d1b135f): the downloads (~20 min) and the build's first steps went through, the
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
