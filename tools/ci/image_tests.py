#!/usr/bin/env python3
"""Checks of a whole installed system, run by .github/workflows/full-image.yml after installer/update.py installed it.

    image_tests.py bootimg IMG [--expect PATH ...]           an Android boot image (a version's boot and
                                                             installer images): header, id, kernel, ramdisk, /init
    image_tests.py static --raw RAW --work DIR               (root) the file system and what the install leaves in it
    image_tests.py boot --raw RAW --work DIR [--timeout S]   (root) the system's userspace booted in a container

RAW is a file the size of userdata, into which `update.py fresh --device` (a loop device) or an update installed. It is
never changed: it is mounted read-only under an overlay whose writable layer is a throwaway folder in DIR, and the root
is put together on that by the boot image's own selector (initrd/rootsel.sh), as the headset does.

There is no Quest 1 emulator: QEMU has no SDM835, Adreno 540, SyncBoss or camera model, and Meta's msm 4.4 kernel does
not boot on its virt machine. "boot" is the closest: the image's own systemd as PID 1 in systemd-nspawn on the arm64
runner's kernel (no qemu). Everything that needs the headset's hardware (Meta's mounts, the modem, Monado, SteamVR,
the USB gadget, the swap file) fails or waits there; only core breakage (systemd, journald, D-Bus, logind, a boot
that does not finish) fails the check, the failed units are listed in the run's summary. EXPECTED_FAILED is the
allowlist of the hardware ones, to fill from the first run's results (issue #119).

Each check prints one line (ok / WARN / FAIL) and, on GitHub, a table in the step summary ($GITHUB_STEP_SUMMARY).
Exit status 1 when a check failed. The parsing parts are plain functions, tested by tests/test_image_tests.py.
"""
import argparse, contextlib, gzip, hashlib, json, os, platform, re, shlex, shutil, stat, struct, subprocess, sys
import tempfile, time, zlib

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.append(os.path.join(HERE, "..", "headset-dev"))
OWN = "usr/lib/quest1"
ROOTSEL = os.path.join(HERE, "..", "..", "initrd", "rootsel.sh")
USERDATA_BYTES = 56092471296  # Quest 1 userdata partition (GPT of the 64 GB model)

# --- report --------------------------------------------------------------------------------------------------------


class Report:
    def __init__(self, title):
        self.title, self.rows, self.extra = title, [], []

    def add(self, status, check, detail=""):
        self.rows.append((status, check, detail))
        print("%-4s %s%s" % ({"ok": "ok"}.get(status, status.upper()), check, ": " + detail if detail else ""),
              flush=True)

    def ok(self, check, detail=""):
        self.add("ok", check, detail)

    def warn(self, check, detail=""):
        self.add("warn", check, detail)

    def fail(self, check, detail=""):
        self.add("fail", check, detail)

    def failed(self):
        return any(s == "fail" for s, _, _ in self.rows)

    def markdown(self):
        out = ["### " + self.title, "", "| | check | detail |", "| --- | --- | --- |"]
        for s, c, d in self.rows:
            out.append("| %s | %s | %s |" % ({"ok": "ok", "warn": "**WARN**", "fail": "**FAIL**"}[s], md(c), md(d)))
        return "\n".join(out + [""] + self.extra + [""])

    def finish(self):
        summary = os.environ.get("GITHUB_STEP_SUMMARY")
        if summary:
            with open(summary, "a", encoding="utf-8", newline="\n") as f:
                f.write(self.markdown() + "\n")
        n = {s: sum(1 for r in self.rows if r[0] == s) for s in ("ok", "warn", "fail")}
        print("%s: %d ok, %d warnings, %d failed" % (self.title, n["ok"], n["warn"], n["fail"]), flush=True)
        return 1 if self.failed() else 0


def md(text):
    return str(text).replace("|", "\\|").replace("\n", "<br>")


def short(items, n=15):
    items = list(items)
    return ", ".join(items[:n]) + (" (+%d more)" % (len(items) - n) if len(items) > n else "")


def run_text(cmd, timeout=600, **kw):
    """(exit status, stdout + stderr); a missing program or a timeout is status 127 / 124 with the reason."""
    try:
        p = subprocess.run(cmd, stdout=subprocess.PIPE, stderr=subprocess.STDOUT, timeout=timeout, **kw)
    except FileNotFoundError as e:
        return 127, str(e)
    except subprocess.TimeoutExpired:
        return 124, "timed out after %d s: %s" % (timeout, " ".join(cmd))
    return p.returncode, p.stdout.decode("utf-8", "replace")


# --- Android boot images (tools/build-boot.sh mkboot: header v0, Image.gz-dtb, gzip'd newc cpio) ------------------

BOOT_HDR = struct.Struct("<8s10I16s512s32s1024s")


def parse_boot_header(data):
    """The parts of a boot image v0-v2 (v0 is what build-boot.sh writes): kernel, ramdisk, second, cmdline, id."""
    if len(data) < BOOT_HDR.size or data[:8] != b"ANDROID!":
        raise ValueError("no Android boot image magic")
    (_, ksize, _, rsize, _, ssize, _, _, page, hver, _, _, cmdline, bid, extra) = BOOT_HDR.unpack_from(data)
    if page not in (2048, 4096, 8192, 16384):
        raise ValueError("page size %d" % page)

    def up(n):
        return (n + page - 1) // page * page
    koff = page
    roff = koff + up(ksize)
    soff = roff + up(rsize)
    if soff + ssize > len(data):
        raise ValueError("truncated: the header lists %d bytes, the file has %d" % (soff + ssize, len(data)))
    return {"page": page, "header_version": hver, "id": bid,
            "cmdline": (cmdline.split(b"\0")[0] + extra.split(b"\0")[0]).decode("utf-8", "replace"),
            "kernel": data[koff:koff + ksize], "ramdisk": data[roff:roff + rsize], "second": data[soff:soff + ssize]}


def boot_id(kernel, ramdisk, second=b""):
    """mkbootimg's id for a v0 header: SHA-1 over each part and its length."""
    sha = hashlib.sha1()
    for blob in (kernel, ramdisk, second):
        sha.update(blob)
        sha.update(struct.pack("<I", len(blob)))
    return sha.digest()


def split_kernel(kernel):
    """Image.gz-dtb: (the arm64 Image, the device trees appended after the gzip stream)."""
    d = zlib.decompressobj(31)
    image = d.decompress(kernel) + d.flush()
    if not d.eof:
        raise ValueError("the kernel's gzip stream is truncated")
    return image, d.unused_data


def is_arm64_image(image):
    return len(image) >= 64 and image[56:60] == b"ARM\x64"


def cpio_newc(data):
    """{path: (mode, contents)} of a newc cpio archive (a link's contents are its target); paths without "./" or "/"."""
    out, pos = {}, 0

    def align(n):
        return (n + 3) & ~3
    while pos + 110 <= len(data):
        if data[pos:pos + 6] not in (b"070701", b"070702"):
            raise ValueError("no cpio newc header at offset %d" % pos)
        f = [int(data[pos + 6 + 8 * i:pos + 14 + 8 * i], 16) for i in range(13)]
        mode, size, namesize = f[1], f[6], f[11]
        name = data[pos + 110:pos + 110 + namesize - 1].decode("utf-8", "replace")
        pos = align(pos + 110 + namesize)
        body = data[pos:pos + size]
        pos = align(pos + size)
        if name == "TRAILER!!!":
            break
        name = name[2:] if name.startswith("./") else name
        name = name.lstrip("/")
        if name and name != ".":
            out[name] = (mode, body)
    return out


def cpio_resolve(entries, path, hops=20):
    """The regular file a path of the archive leads to, following its symbolic links; None when there is none."""
    path = path.lstrip("/")
    for _ in range(hops):
        e = entries.get(path)
        if e is None:
            return None
        if stat.S_ISLNK(e[0]):
            t = e[1].decode("utf-8", "replace")
            path = os.path.normpath(t if t.startswith("/") else os.path.join(os.path.dirname(path), t))
            path = path.replace(os.sep, "/").lstrip("/")
            continue
        return path if stat.S_ISREG(e[0]) else None
    return None


def shebang(text):
    """(interpreter, [arguments]) of a script's first line, or None."""
    first = text.split(b"\n", 1)[0].decode("utf-8", "replace")
    if not first.startswith("#!"):
        return None
    parts = first[2:].split()
    return (parts[0], parts[1:]) if parts else None


def host_is_arm64():
    return platform.machine().lower() in ("aarch64", "arm64")


def cmd_bootimg(a):
    name = os.path.basename(a.image)
    r = Report("Boot image " + name)
    try:
        with open(a.image, "rb") as f:
            data = f.read()
        b = parse_boot_header(data)
    except (OSError, ValueError) as e:
        r.fail("header", str(e))
        return r.finish()
    r.ok("header", "v%d, %d-byte pages, kernel %d bytes, ramdisk %d bytes" %
         (b["header_version"], b["page"], len(b["kernel"]), len(b["ramdisk"])))
    if b["header_version"] == 0:
        want = boot_id(b["kernel"], b["ramdisk"], b["second"])
        (r.ok if b["id"][:20] == want else r.fail)("id (SHA-1 of the parts)", want.hex())
    (r.ok if b["cmdline"] else r.warn)("command line", b["cmdline"] or "empty")
    try:
        image, dtb = split_kernel(b["kernel"])
        (r.ok if is_arm64_image(image) else r.fail)("kernel", "arm64 Image, %d bytes" % len(image))
        (r.ok if dtb[:4] == b"\xd0\x0d\xfe\xed" else r.fail)("device trees after the kernel", "%d bytes" % len(dtb))
    except (zlib.error, ValueError) as e:
        r.fail("kernel", "not a gzip'd Image with device trees appended: %s" % e)
    try:
        entries = cpio_newc(gzip.decompress(b["ramdisk"]))
    except (OSError, EOFError, ValueError, zlib.error) as e:
        r.fail("ramdisk", "not a gzip'd newc cpio: %s" % e)
        return r.finish()
    r.ok("ramdisk", "%d entries" % len(entries))
    for p in a.expect:
        (r.ok if p.lstrip("/") in entries else r.fail)("ramdisk has /" + p.lstrip("/"))
    init = entries.get("init")
    if not init or not stat.S_ISREG(init[0]) or not init[0] & 0o111:
        r.fail("/init", "missing or not an executable file")
        return r.finish()
    sb = shebang(init[1])
    if not sb:
        r.ok("/init", "a binary (%d bytes)" % len(init[1]))
        return r.finish()
    with tempfile.TemporaryDirectory() as t:
        script = os.path.join(t, "init")
        with open(script, "wb") as f:
            f.write(init[1])
        interp = cpio_resolve(entries, sb[0])
        if interp and host_is_arm64():
            # the ramdisk's own interpreter (busybox): what really runs it on the headset. Its own name: busybox
            # picks the applet from argv[0]
            exe = os.path.join(t, os.path.basename(interp))
            with open(exe, "wb") as f:
                f.write(entries[interp][1])
            os.chmod(exe, 0o755)
            cmd, how = [exe] + sb[1] + ["-n", script], "/%s %s -n" % (interp, " ".join(sb[1]))
        else:
            cmd, how = ["sh", "-n", script], "the host's sh -n (not arm64, or %s not in the ramdisk)" % sb[0]
        rc, out = run_text(cmd, timeout=60)
        (r.ok if rc == 0 else r.fail)("/init parses", how + ("" if rc == 0 else ": " + out.strip()[-500:]))
    return r.finish()


# --- the file system ----------------------------------------------------------------------------------------------

# ext4 features Linux 4.4 mounts read-write. metadata_csum (and its seed) are left out on purpose: installer/update.py
# turns them off for the headset's kernel. Anything else, e.g. orphan_file that newer e2fsprogs turn on by default,
# is a failure: the headset could not mount its root.
EXT4_FEATURES_44 = {"has_journal", "ext_attr", "resize_inode", "dir_index", "filetype", "extent", "extents", "flex_bg",
                    "sparse_super", "sparse_super2", "large_file", "huge_file", "uninit_bg", "dir_nlink", "extra_isize",
                    "64bit", "mmp", "quota", "bigalloc", "inline_data", "encrypt", "meta_bg"}


def parse_dumpe2fs(text):
    """{field: value} of `dumpe2fs -h`."""
    out = {}
    for line in text.splitlines():
        m = re.match(r"^([A-Za-z][A-Za-z0-9 /#_-]*?):\s+(.*)$", line)
        if m and m.group(1) not in out:
            out[m.group(1)] = m.group(2).strip()
    return out


def bad_ext4_features(features):
    return sorted(set(features) - EXT4_FEATURES_44)


def check_fs(r, raw):
    size = os.path.getsize(raw)
    (r.ok if size == USERDATA_BYTES else r.fail)("raw image size", "%d bytes, userdata is %d" % (size, USERDATA_BYTES))
    rc, out = run_text(["dumpe2fs", "-h", raw])
    if rc:
        r.fail("dumpe2fs", out.strip()[-300:])
    else:
        info = parse_dumpe2fs(out)
        feats = info.get("Filesystem features", "").split()
        bad = bad_ext4_features(feats)
        (r.fail if bad or not feats else r.ok)("ext4 features for kernel 4.4",
                                               "not supported: " + ", ".join(bad) if bad else " ".join(feats))
        fs = int(info.get("Block count", 0)) * int(info.get("Block size", 0))
        (r.ok if fs == USERDATA_BYTES else r.fail)("file system size", "%d bytes" % fs)
        st = info.get("Filesystem state", "?")
        (r.ok if st == "clean" else r.fail)("file system state", st)
    used = os.stat(raw).st_blocks * 512
    r.ok("storage used", "%.2f GB written in all" % (used / 1e9))


@contextlib.contextmanager
def overlay(raw, work, version=None):
    """The file system read-only, under an overlay whose writable layer is a throwaway folder, and on it the root of the
    version that would boot, put together by initrd/rootsel.sh."""
    os.makedirs(work, exist_ok=True)
    base = tempfile.mkdtemp(prefix="q1img-", dir=work)
    lower, upper, wk, top, root = (os.path.join(base, n) for n in ("lower", "upper", "work", "top", "root"))
    # a mount can only be moved (rootsel.sh) out of one that is not shared
    subprocess.run(["mount", "--bind", base, base], check=True)
    subprocess.run(["mount", "--make-private", base], check=True)
    try:
        for d in (lower, upper, wk, top, root):
            os.makedirs(d)
        subprocess.run(["mount", "-o", "loop,ro,noload", raw, lower], check=True)
        subprocess.run(["mount", "-t", "overlay", "overlay", "-o",
                        "lowerdir=%s,upperdir=%s,workdir=%s" % (lower, upper, wk), top], check=True)
        out = subprocess.run(["sh", "-c", '. "$1"; q1_select "$2" "" || exit 1; echo "version $Q1_ID ($Q1_WHY)"; '
                              'q1_mount "$2" "$Q1_ID" "$3"', "sh", ROOTSEL, top, root],
                             stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True)
        print(out.stdout, end="", flush=True)
        if out.returncode:
            raise RuntimeError("no root could be put together: %s" % out.stdout)
        if version and not out.stdout.startswith("version %s " % version):
            raise RuntimeError("expected version %s: %s" % (version, out.stdout))
        yield root
    finally:
        if subprocess.run(["umount", "-R", base], stderr=subprocess.DEVNULL).returncode:
            subprocess.run(["umount", "-l", "-R", base])
        with open("/proc/self/mountinfo") as f:
            left = any(l.split()[4].startswith(base) for l in f)
        if not left:
            shutil.rmtree(base, ignore_errors=True)


@contextlib.contextmanager
def chroot_mounts(root):
    """/proc and /dev in the root for the commands run in it."""
    done = []
    try:
        for fs, d in (("proc", "proc"), ("devtmpfs", "dev")):
            p = os.path.join(root, d)
            os.makedirs(p, exist_ok=True)
            subprocess.run(["mount", "-t", fs, fs, p], check=True)
            done.append(p)
        yield
    finally:
        for p in reversed(done):
            subprocess.run(["umount", "-l", p])


CHROOT_PATH = "PATH=/usr/local/sbin:/usr/local/bin:/usr/sbin:/usr/bin"


def in_chroot(root, cmd, env=(), timeout=300):
    return run_text(["chroot", root, "/usr/bin/env", "-i", CHROOT_PATH, "LANG=C", *env, *cmd], timeout=timeout)


def resolve_in_root(root, path, hops=40):
    """The host path a path of the image leads to, its symbolic links followed inside the image (an absolute link
    target is the image's, not the host's); None for a link loop. The result may not exist."""
    parts = [p for p in path.replace("\\", "/").split("/") if p]
    cur = []
    while parts:
        p = parts.pop(0)
        if p == ".":
            continue
        if p == "..":
            if cur:
                cur.pop()
            continue
        host = os.path.join(root, *cur, p)
        if os.path.islink(host):
            hops -= 1
            if hops < 0:
                return None
            t = os.readlink(host).replace("\\", "/")
            if t.startswith("/"):
                cur = []
            parts = [x for x in t.split("/") if x] + parts
            continue
        cur.append(p)
    return os.path.join(root, *cur)


def is_exec_file(p):
    return p is not None and os.path.isfile(p) and bool(os.stat(p).st_mode & 0o111)


# What the install must leave (installer/parts.py's steps, device/install-image.sh and the device/ scripts it
# runs, tools/build-native.sh's archive): (path, "file" | "dir" | "exec", where it comes from).
REQUIRED = [
    ("usr/lib/systemd/systemd", "exec", "initrd/init boots userdata as the root when it holds it"),
    ("usr/lib/os-release", "file", "Holo (component holo)"),
    ("opt/steamvr/bin/linuxarm64", "dir", "the Steam Frame's SteamVR (component frame)"),
    ("usr/local/bin/steamvr-q1", "exec", "device/holo-steamvr.sh (component frame)"),
    ("opt/quest1-steamvr/quest1/driver.vrdrivermanifest", "file", "our SteamVR driver (component ours)"),
    ("opt/quest1-steamvr/quest1/bin/linuxarm64/driver_quest1.so", "file", "our SteamVR driver (component ours)"),
    ("opt/monado/bin/monado-service", "exec", "Monado (component ours)"),
    ("opt/monado/share/openxr/1/openxr_monado.json", "file", "Monado's OpenXR manifest (component ours)"),
    ("opt/hybris/lib", "dir", "libhybris (component ours)"),
    ("opt/quest1-freedreno/lib/libEGL_mesa.so.0", "file", "OpenGL on the GPU, src/freedreno-mesa (component ours)"),
    ("usr/local/bin/quest1-freedreno-run", "exec", "device/holo-freedreno.sh"),
    ("usr/local/lib/q1track/q1trackd", "exec", "the tracking bridge (component ours)"),
    ("usr/local/lib/libVkLayer_quest1_steamvr_compat.so", "file", "the Vulkan layer (component ours)"),
    ("usr/lib/quest1-native.json", "file", "the native archive's manifest"),
    ("usr/local/bin/fastfetch", "exec", "fastfetch's own arm64 build (component ours)"),
    ("usr/lib/locale/locale-archive", "file", "the system's languages (component ours, else holo-locale.sh)"),
    ("usr/bin/plasma-systemmonitor", "exec", "KDE's System Monitor (packages.txt)"),
    ("usr/local/lib/encore/encore-app", "exec", "Encore (component ours)"),
    ("usr/local/lib/encore/encore-engine", "exec", "Encore's engine (tools/build-encore.sh, component ours)"),
    ("usr/local/lib/encore/encore-cli", "exec", "Encore's engine (tools/build-encore.sh, component ours)"),
    ("usr/local/lib/encore/LICENSE.engine", "file", "the engine's licence, GPL (device/holo-encore.sh)"),
    ("usr/share/applications/encore.desktop", "file", "Encore in the list of programs (device/holo-encore.sh)"),
    ("usr/local/lib/metapc/metapc-run", "exec", "Meta PC games (component ours)"),
    ("usr/local/lib/metapc/LibOVRRTImpl64_1.dll", "file", "Meta PC games: what stands behind Meta's library (component ours)"),
    ("usr/local/lib/metapc/encore-run", "exec", "Meta PC games' store program (device/holo-metapc.sh)"),
    ("usr/share/applications/metapc.desktop", "file", "Meta PC games in the list of programs (device/holo-metapc.sh)"),
    ("usr/local/sbin/holo-android-blobs", "exec", "device/install-image.sh"),
    ("etc/systemd/system/holo-android-blobs.service", "file", "device/install-image.sh"),
    ("etc/systemd/system/fakelogd.service", "file", "device/install-image.sh"),
    ("etc/ld.so.conf.d/usr-local.conf", "file", "device/install-image.sh"),
    ("data/vendor/gpu/qgl_config.txt", "file", "device/install-image.sh"),
    ("etc/systemd/system/quest1-swapfile.service", "file", "device/native-setup.sh, full layout (component ours)"),
    ("usr/lib/quest1/meta/system", "dir", "Meta's system tree (component meta)"),
    ("usr/lib/quest1/meta/modem.img", "file", "Meta's modem image (component meta)"),
    ("usr/lib/quest1/hands-v72/manifest.json", "file", "hand tracking v72 (component hands)"),
    ("usr/lib/quest1/repo/AGENTS.md", "file", "this repository (component ours)"),
    ("usr/lib/quest1/version", "file", "the version file (component ours)"),
    ("home/steamos/.local/share/Steam/package", "dir", "Valve's Steam client (component steam)"),
    ("home/steamos/.config/openvr/openvrpaths.vrpath", "file", "the driver's registration (device/install-image.sh)"),
    ("usr/lib/quest1/components.json", "file", "what the version is made of (installer/parts.py)"),
    ("usr/lib/quest1/boot.img", "file", "the version's own boot image"),
    ("usr/local/sbin/quest1-update", "exec", "updates (device/holo-update.sh)"),
    ("etc/systemd/system/timers.target.wants/quest1-complete.timer", "file", "what the install went on without, later (device/holo-update.sh)"),
    ("usr/bin/steamos-polkit-helpers/steamos-update", "exec", "Steam's settings: updates (device/holo-update.sh)"),
    ("usr/bin/steamos-polkit-helpers/steamos-select-branch", "exec", "Steam's settings: the channel (device/holo-update.sh)"),
    ("usr/bin/steamos-polkit-helpers/jupiter-biosupdate", "exec", "Steam's settings: no BIOS to update (device/holo-update.sh)"),
    ("sysroot/quest1/boot/default", "file", "the version that boots (installer/update.py)"),
    ("var/lib/pacman/local", "dir", "the version's package database (initrd/rootsel.sh)"),
    ("etc/quest1/log.conf", "file", "our logs switch (update.py --logs)"),
]

# lines a file of the image must hold: (path, regular expression, why)
CONTENTS = [
    ("etc/quest1-tracking", r"^meta$", "Meta's 6DoF tracking from the first boot (device/install-image.sh)"),
    ("etc/quest1/log.conf", r"^log=on$", "the install's default (update.py --logs on)"),
    ("etc/ld.so.conf.d/usr-local.conf", r"^/usr/local/lib$", "our libraries' folder for the loader"),
]


def parse_passwd(text):
    """{user: (uid, gid, home, shell)} of /etc/passwd."""
    out = {}
    for line in text.splitlines():
        f = line.split(":")
        if len(f) >= 7 and f[2].isdigit() and f[3].isdigit():
            out[f[0]] = (int(f[2]), int(f[3]), f[5], f[6])
    return out


def parse_group_members(text):
    """{group: set of member names} of /etc/group."""
    out = {}
    for line in text.splitlines():
        f = line.split(":")
        if len(f) >= 4:
            out[f[0]] = {m for m in f[3].split(",") if m}
    return out


def vrpath_problems(data):
    """What is wrong in openvrpaths.vrpath for our driver and SteamVR (an empty list when nothing is)."""
    try:
        j = json.loads(data)
    except ValueError as e:
        return ["not JSON: %s" % e]
    out = []
    if "/opt/quest1-steamvr/quest1" not in j.get("external_drivers", []):
        out.append("external_drivers lacks /opt/quest1-steamvr/quest1")
    if "/opt/steamvr" not in j.get("runtime", []):
        out.append("runtime lacks /opt/steamvr")
    return out


def read_in_root(root, path):
    p = resolve_in_root(root, path)
    with open(p, "r", encoding="utf-8", errors="replace") as f:
        return f.read()


def check_contents(r, root):
    for path, kind, why in REQUIRED:
        p = resolve_in_root(root, path)
        good = {"file": lambda: p and os.path.isfile(p), "dir": lambda: p and os.path.isdir(p),
                "exec": lambda: is_exec_file(p)}[kind]()
        (r.ok if good else r.fail)("/" + path, why if good else "missing or not a%s %s: %s" %
                                   ("n" if kind == "exec" else "", {"exec": "executable file"}.get(kind, kind), why))
    for path, rx, why in CONTENTS:
        try:
            text = read_in_root(root, path)
        except OSError:
            r.fail("/%s holds %s" % (path, rx), "missing: " + why)
            continue
        good = re.search(rx, text, re.M)
        (r.ok if good else r.fail)("/%s holds %s" % (path, rx), why)
    gtk = [f for f in os.listdir(os.path.join(root, "usr", "local", "lib")) if f.startswith("libgtk-x11-2.0.so")] \
        if os.path.isdir(os.path.join(root, "usr", "local", "lib")) else []
    (r.ok if gtk else r.fail)("GTK 2 in /usr/local/lib", ", ".join(sorted(gtk)) or "missing (steamui.so needs it)")
    oobe = os.path.lexists(os.path.join(root, "etc", "steamos-oobe-image"))
    (r.ok if oobe else r.fail)("/etc/steamos-oobe-image", "the Frame's first-boot setup on a fresh image")
    try:
        ver = json.loads(read_in_root(root, "usr/lib/quest1/version"))
        (r.ok if (ver.get("repo") or {}).get("ref") and ver.get("built") else r.fail)(
            "version file", "repo %s, built %s" % ((ver.get("repo") or {}).get("ref"), ver.get("built")))
    except (OSError, ValueError) as e:
        r.fail("version file", str(e))
    try:
        probs = vrpath_problems(read_in_root(root, "home/steamos/.config/openvr/openvrpaths.vrpath"))
        (r.fail if probs else r.ok)("driver registration", "; ".join(probs) or "our driver and /opt/steamvr")
    except OSError as e:
        r.fail("driver registration", str(e))
    try:
        users = parse_passwd(read_in_root(root, "etc/passwd"))
        groups = parse_group_members(read_in_root(root, "etc/group"))
        u = users.get("steamos")
        (r.ok if u and u[:2] == (1000, 1000) else r.fail)("user steamos",
                                                              "uid/gid %s" % ("%d/%d" % u[:2] if u else "missing"))
        lack = [g for g in ("wheel", "video", "audio", "input", "render") if "steamos" not in groups.get(g, set())]
        (r.fail if lack else r.ok)("steamos's groups", "not in: " + ", ".join(lack) if lack else
                                   "wheel, video, audio, input, render")
        home = os.path.join(root, "home", "steamos")
        own = os.stat(home).st_uid if os.path.isdir(home) else None
        (r.ok if own == 1000 else r.fail)("/home/steamos owned by steamos", "uid %s" % own)
    except OSError as e:
        r.fail("users", str(e))


UNIT_DIRS = ["etc/systemd/system", "etc/systemd/user", "usr/local/lib/systemd/system", "usr/local/lib/systemd/user"]
LINK_DIR_SUFFIXES = (".wants", ".requires", ".upholds")


def check_unit_links(r, root):
    """Every enabled unit (a link in a .wants/.requires folder) leads to a unit file of the image."""
    n, broken = 0, []
    for d in UNIT_DIRS:
        top = os.path.join(root, *d.split("/"))
        if not os.path.isdir(top):
            continue
        for sub in sorted(os.listdir(top)):
            if not sub.endswith(LINK_DIR_SUFFIXES) or not os.path.isdir(os.path.join(top, sub)):
                continue
            for name in sorted(os.listdir(os.path.join(top, sub))):
                n += 1
                t = resolve_in_root(root, "/%s/%s/%s" % (d, sub, name))
                if t is None or not os.path.isfile(t) or os.path.getsize(t) == 0:
                    broken.append("/%s/%s/%s" % (d, sub, name))
    (r.fail if broken else r.ok)("enabled unit links", "broken: " + short(broken) if broken else
                                 "%d links, all lead to a unit file" % n)


EXEC_KEYS = ("ExecStart", "ExecStartPre", "ExecStartPost", "ExecStop", "ExecStopPost", "ExecReload", "ExecCondition")
SYSTEMD_PATH = ("/usr/local/sbin", "/usr/local/bin", "/usr/sbin", "/usr/bin")
# made at run time (holo-android-blobs mounts Meta's partitions, the rest is the kernel's or tmpfs): a program there
# can't be checked in the image
RUNTIME_PREFIXES = ("/system/", "/vendor/", "/odm/", "/product/", "/apex/", "/run/", "/tmp/", "/proc/", "/sys/",
                    "/dev/")


def unit_exec_paths(text):
    """[(key, program)] of a unit file's Exec* lines: the prefixes (@ - : + !) dropped, empty resets skipped."""
    out = []
    for line in text.replace("\\\n", " ").splitlines():
        line = line.strip()
        if not line or line[0] in "#;" or "=" not in line:
            continue
        k, v = (s.strip() for s in line.split("=", 1))
        if k not in EXEC_KEYS:
            continue
        v = v.lstrip("@-:+!").strip()
        if not v:
            continue
        try:
            tok = shlex.split(v)[0]
        except (ValueError, IndexError):
            tok = v.split()[0]
        out.append((k, tok))
    return out


def unit_bind_paths(text):
    """{target: source} of a unit file's BindPaths= / BindReadOnlyPaths= ("source[:target[:options]]", a leading
    "-" for an optional source): a program a unit runs from a bind mount's target is in the image at its source
    (android-q1trackd runs /data/local/tmp/q1trackd, bound from /usr/local/lib/q1track/q1trackd)"""
    out = {}
    for line in text.replace("\\\n", " ").splitlines():
        line = line.strip()
        if "=" not in line or line[0] in "#;":
            continue
        k, v = (s.strip() for s in line.split("=", 1))
        if k not in ("BindPaths", "BindReadOnlyPaths"):
            continue
        for entry in v.split():
            parts = entry.lstrip("-").split(":")
            out[parts[1] if len(parts) > 1 and parts[1] else parts[0]] = parts[0]
    return out


def unit_files(root):
    """Our unit files and drop-ins: (path in the image, host path). Links (aliases, masks) are left out."""
    for d in UNIT_DIRS:
        top = os.path.join(root, *d.split("/"))
        if not os.path.isdir(top):
            continue
        for name in sorted(os.listdir(top)):
            p = os.path.join(top, name)
            if name.endswith(".service") and os.path.isfile(p) and not os.path.islink(p):
                yield "/%s/%s" % (d, name), p
            elif name.endswith(".service.d") and os.path.isdir(p) and not os.path.islink(p):
                for c in sorted(os.listdir(p)):
                    if c.endswith(".conf") and os.path.isfile(os.path.join(p, c)):
                        yield "/%s/%s/%s" % (d, name, c), os.path.join(p, c)


def check_unit_execs(r, root):
    n, missing, runtime, skipped = 0, [], [], 0
    for unit, host in unit_files(root):
        with open(host, "r", encoding="utf-8", errors="replace") as f:
            text = f.read()
        binds = unit_bind_paths(text)
        for key, prog in unit_exec_paths(text):
            prog = binds.get(prog, prog)
            if "%" in prog or "$" in prog:
                skipped += 1
                continue
            n += 1
            if prog.startswith("/"):
                ok = is_exec_file(resolve_in_root(root, prog))
            else:
                ok = any(is_exec_file(resolve_in_root(root, d + "/" + prog)) for d in SYSTEMD_PATH)
            if ok:
                continue
            where = "%s (%s %s)" % (prog, os.path.basename(unit), key)
            (runtime if prog.startswith(RUNTIME_PREFIXES) else missing).append(where)
    (r.fail if missing else r.ok)("units' programs", "missing or not executable: " + short(missing) if missing else
                                  "%d programs found (%d with specifiers or variables not checked)" % (n, skipped))
    if runtime:
        r.warn("units' programs on run-time mounts", "not in the image, made at boot: " + short(runtime))


# --- libraries -----------------------------------------------------------------------------------------------------

# our glibc programs and libraries (tools/build-native.sh's archive)
LDD_DIRS = ["usr/local", "opt/monado", "opt/quest1-steamvr", "opt/quest1-freedreno", "opt/hybris", "data/local/tmp"]
# Valve's, copied from the Steam Frame into /usr/local/lib (component frame): reported, never a failure here
VENDOR_PREFIXES = ("libgtk-x11-2.0.so", "libgdk-x11-2.0.so", "libgailutil.so")
# what a process finds at run time beyond the loader's paths (holo-monado.sh sets it for Monado)
LDD_ENV = [("opt/monado/", "LD_LIBRARY_PATH=/opt/hybris/lib"), ("opt/hybris/", "LD_LIBRARY_PATH=/opt/hybris/lib"),
           ("opt/quest1-freedreno/", "LD_LIBRARY_PATH=/opt/quest1-freedreno/lib")]  # device/holo-freedreno.sh


def parse_readelf(text):
    """(machine, interpreter or None, [needed]) from `readelf -hldW`."""
    m = re.search(r"^\s*Machine:\s*(.+?)\s*$", text, re.M)
    i = re.search(r"\[Requesting program interpreter: (.+?)\]", text)
    return (m.group(1) if m else None, i.group(1) if i else None,
            re.findall(r"\(NEEDED\)\s+Shared library: \[(.+?)\]", text))


def is_bionic(interp, needed):
    """Linked against Android's bionic (q1trackd, the camera tap, the v72 hands libraries): Android's linker, or
    bionic's libc.so (glibc's is libc.so.6). Their libraries are Meta's, found at run time only."""
    return interp == "/system/bin/linker64" or "libc.so" in needed


def parse_ldd(text):
    """The libraries ldd did not find."""
    return [m.group(1) for m in re.finditer(r"^\s*(\S+)\s+=>\s+not found", text, re.M)]


def elf_files(root):
    for d in LDD_DIRS:
        top = os.path.join(root, *d.split("/"))
        for dirpath, dirs, files in os.walk(top):
            dirs.sort()
            for f in sorted(files):
                p = os.path.join(dirpath, f)
                if os.path.islink(p) or not os.path.isfile(p):
                    continue
                with open(p, "rb") as fh:
                    if fh.read(4) != b"\x7fELF":
                        continue
                yield "/" + os.path.relpath(p, root).replace(os.sep, "/"), p


def check_ldd(r, root):
    if not shutil.which("readelf"):
        r.fail("libraries", "readelf not installed (binutils)")
        return
    n, skipped, broken, vendor = 0, {"bionic": 0, "static": 0, "not arm64": 0}, [], []
    for path, host in elf_files(root):
        rc, text = run_text(["readelf", "-hldW", host], timeout=60)
        machine, interp, needed = parse_readelf(text)
        if machine != "AArch64":
            skipped["not arm64"] += 1
            continue
        if is_bionic(interp, needed):
            skipped["bionic"] += 1
            continue
        if not interp and not needed:
            skipped["static"] += 1
            continue
        env = [e for pre, e in LDD_ENV if path.lstrip("/").startswith(pre)]
        rc, out = in_chroot(root, ["ldd", path], env=env, timeout=60)
        miss = parse_ldd(out)
        n += 1
        if rc and not miss:
            miss = ["ldd: " + out.strip().splitlines()[-1] if out.strip() else "ldd failed (%d)" % rc]
        if miss:
            (vendor if os.path.basename(path).startswith(VENDOR_PREFIXES) else broken).append(
                "%s: %s" % (path, ", ".join(miss)))
    (r.fail if broken else r.ok)("our programs' libraries (ldd)", "not found: " + short(broken, 30) if broken else
                                 "%d files, every library found (skipped: %s)" %
                                 (n, ", ".join("%d %s" % (v, k) for k, v in skipped.items())))
    if vendor:
        r.warn("Valve's GTK 2 libraries (ldd)", "not found: " + short(vendor))


def check_pacman(r, root):
    rc, out = in_chroot(root, ["pacman", "-Dk"], timeout=300)
    (r.ok if rc == 0 else r.fail)("pacman -Dk (package dependencies)", out.strip().splitlines()[-1] if rc == 0 and
                                  out.strip() else out.strip()[-1500:])


def cmd_static(a):
    r = Report("Image: file system and contents")
    check_fs(r, a.raw)
    with overlay(a.raw, a.work, a.version) as root:
        check_contents(r, root)
        check_unit_links(r, root)
        check_unit_execs(r, root)
        if a.native:
            check_native(r, root, a.native)
        with chroot_mounts(root):
            check_ldd(r, root)
            check_pacman(r, root)
    return r.finish()


# --- what the install was given, and what it left ------------------------------------------------------------------

def check_native(r, root, archive):
    """Every file of the archive of binaries (tools/build-native.sh) is in the image as it was packed: what is built is
    installed. A file our scripts edit is in ours.json "modified" and is left out."""
    import parity  # tools/headset-dev: the same reading of the archive as the comparison of a headset
    try:
        with open(os.path.join(root, *OWN.split("/"), "ours.json"), encoding="utf-8") as f:
            edited = set(json.load(f)["modified"])
    except (OSError, ValueError, KeyError):
        edited = set()
    bad, n = [], 0
    for path, want in sorted(parity.archive(archive).items()):
        if path in edited:
            continue
        # the shared folders' files come with the version as its seed (installer/sysroot.py commit)
        host = os.path.join(root, *(OWN + "/seed/" + path if path.startswith(("data/", "var/")) else path).split("/"))
        n += 1
        got = parity.sha(parity.signature(host))
        if got != want:
            bad.append("/%s %s" % (path, "missing" if got is None else "differs"))
    (r.fail if bad or not n else r.ok)("the native archive is installed", short(bad, 30) if bad else "%d files" % n)


# --- an updated system against a freshly installed one --------------------------------------------------------------

# Files of a version that may differ between the two, and why. A new line says: no fault can hide in this file.
MAY_DIFFER = (
    (r"usr/lib/quest1/(pacman|pristine)/|usr/lib/quest1/(carry|components|ours|manifest|files-[a-z]+)\.json$|usr/lib/quest1/version$",
     "the version's own bookkeeping: history and times"),
    (r".*\.q1(new|old)$", "what an update leaves beside a file of the user's"),
    (r".*/__pycache__/", "Python's cache"),
    (r"etc/quest1/update\.conf$", "the channel, set at a first install from the test version"),
    (r"usr/lib/quest1/seed/var/", "the shared /var's seed: databases and caches that record times"),
)


def parts_rules():
    sys.path.insert(0, os.path.join(HERE, "..", "..", "installer"))
    import parts
    return parts


def version_tree(folder):
    """{"files": {path: signature}, "ours": paths the install recorded, "packages": [...]} of one version's folder."""
    import parity
    own = os.path.join(folder, *OWN.split("/"))
    ours = set()
    for name in sorted(os.listdir(own) if os.path.isdir(own) else []):
        if name in ("ours.json", "manifest.json") or (name.startswith("files-") and name.endswith(".json")):
            with open(os.path.join(own, name), encoding="utf-8") as f:
                j = json.load(f)
            if name == "ours.json":
                ours.update(j["created"], j["modified"])
            else:
                ours.update(j["files"] if name == "manifest.json" else j)
    files = {}
    for base, dirs, names in os.walk(folder):
        dirs.sort()
        for n in names + [d for d in dirs if os.path.islink(os.path.join(base, d))]:
            p = os.path.join(base, n)
            files[os.path.relpath(p, folder).replace(os.sep, "/")] = parity.signature(p)
    db = os.path.join(own, "pacman", "local")
    return {"files": files, "ours": sorted(ours),
            "packages": sorted(d for d in os.listdir(db) if os.path.isdir(os.path.join(db, d))) if os.path.isdir(db) else []}


def may_differ(path):
    parts = parts_rules()
    if path.startswith("etc/") and (path[4:] in parts.ETC_EDITED or path[4:].startswith(parts.ETC_ONCE)):
        return "made once per headset, or from what is there (parts.py)"
    return next((why for rx, why in MAY_DIFFER if re.match(rx, path)), None)


def compare_trees(fresh, updated):
    """(differences that fail, others): a file of ours, or in a place where only our install writes, must be the same in
    both; elsewhere (packages, Valve's, caches) a difference is listed."""
    parts = parts_rules()
    strict = set(fresh["ours"]) | set(updated["ours"])
    alone = parts.OURS_ALONE + (OWN + "/repo/", OWN + "/seed/data/", OWN + "/boot.img")
    bad, other = [], []
    a, b = fresh["files"], updated["files"]
    for p in sorted(set(a) | set(b)):
        if a.get(p) == b.get(p) or may_differ(p):
            continue
        how = "only in the updated system" if p not in a else "only in the fresh install" if p not in b else "differs"
        (bad if p in strict or p.startswith(alone) else other).append("/%s %s" % (p, how))
    return bad, other


def cmd_tree(a):
    os.makedirs(a.work, exist_ok=True)
    top = tempfile.mkdtemp(prefix="q1tree-", dir=a.work)
    subprocess.run(["mount", "-o", "loop,ro,noload", a.raw, top], check=True)
    try:
        vid = a.version
        if not vid:
            with open(os.path.join(top, "quest1", "boot", "default")) as f:
                vid = f.read().split()[0]
        tree = version_tree(os.path.join(top, "quest1", "roots", vid))
    finally:
        subprocess.run(["umount", top], check=True)
        os.rmdir(top)
    with open(a.out, "w", encoding="utf-8") as f:
        json.dump(tree, f)
    print("version %s: %d files, %d of them recorded as ours" % (vid, len(tree["files"]), len(tree["ours"])))
    return 0


def cmd_compare(a):
    r = Report("Updated from the last release, against a fresh install of the same version")
    trees = []
    for p in (a.fresh, a.updated):
        with open(p, encoding="utf-8") as f:
            trees.append(json.load(f))
    fresh, updated = trees
    if not fresh["files"] or not updated["files"]:
        r.fail("trees", "empty")
        return r.finish()
    bad, other = compare_trees(fresh, updated)
    (r.fail if bad else r.ok)("our files", "%d differ: %s" % (len(bad), short(bad, 60)) if bad else
                              "the same in both (%d recorded)" % len(fresh["ours"]))
    if other:
        r.warn("other files", "%d differ: %s" % (len(other), short(other, 40)))
    pk = sorted(set(updated["packages"]) ^ set(fresh["packages"]))
    if pk:
        r.warn("packages", "not in both: " + short(pk, 30))
    return r.finish()


# --- booted in a container -----------------------------------------------------------------------------------------

MACHINE = "q1img"
CORE_UNITS = ("systemd-journald.service", "dbus.socket", "systemd-logind.service")
FINAL_STATES = ("running", "degraded", "maintenance", "stopping", "offline")
# units that fail in a container for want of the headset's hardware, from the first green run on GitHub (2026-12-21,
# issue #119), each with the reason its log gave there
EXPECTED_FAILED = {
    "android-tracking-boot.service",  # Meta's services, whose Android mounts are not there
    "holo-android-blobs.service",  # no loop devices in the container: Meta's images can't be mounted
    "q1-cpuset.service",  # mounting the cpuset hierarchy is denied in the container
    "q1-cpuset-quick.service",  # the same
    "quest1-bootlogo.service",  # no /dev/fb0
    "quest1-video-nodes.service",  # no venus decoder nodes: it waits for them, then times out
    "quest1-zram.service",  # no zram device
}
# ours, listed with their state in the summary
OUR_UNITS = ["holo-*", "q1*", "quest1*", "fakelogd*", "android-*", "monado*", "steam*", "steamvr*", "vr*"]


def parse_unit_list(text):
    """[(unit, load, active, sub)] of `systemctl list-units --plain --no-legend`."""
    out = []
    for line in text.splitlines():
        f = line.replace("\u25cf", " ").split()
        if len(f) >= 4 and "." in f[0]:
            out.append(tuple(f[:4]))
    return out


SLOW_BOOT_S = 180  # about 70 s in the container


def boot_verdict(state, core, failed, expected):
    """(problems that fail the check, failed units not in the allowlist): only a boot that did not finish, a state
    other than running/degraded, or a core unit not active is a problem; hardware units fail in a container."""
    problems = []
    if state not in ("running", "degraded"):
        problems.append("system state: %s" % state)
    for u in sorted(core):
        if core[u] != "active":
            problems.append("%s is %s" % (u, core[u] or "unknown"))
    return problems, sorted(u for u in failed if u not in expected)


def leader_pid(p, timeout=60):
    end = time.time() + timeout
    while time.time() < end and p.poll() is None:
        rc, out = run_text(["machinectl", "show", MACHINE, "-p", "Leader", "--value"], timeout=10)
        if rc == 0 and out.strip().isdigit() and int(out.strip()) > 1:
            return out.strip()
        time.sleep(1)
    return None


def cmd_boot(a):
    r = Report("Image: booted in a container (systemd-nspawn, the runner's kernel)")
    log = os.path.join(a.work, "nspawn.log")
    os.makedirs(a.work, exist_ok=True)
    with overlay(a.raw, a.work) as root, open(log, "wb") as lf:
        t0 = time.time()
        p = subprocess.Popen(["systemd-nspawn", "-q", "-D", root, "--boot", "--machine", MACHINE, "--register=yes",
                              "--private-network", "--link-journal=no", "--console=read-only"],
                             stdin=subprocess.DEVNULL, stdout=lf, stderr=subprocess.STDOUT)
        try:
            boot_checks(r, p, t0, a.timeout)
        finally:
            stop(p)
    with open(log, "r", encoding="utf-8", errors="replace") as f:
        tail = f.read().splitlines()[-150:]
    print("--- the container's console (last %d lines)" % len(tail))
    print("\n".join(tail), flush=True)
    return r.finish()


def boot_checks(r, p, t0, timeout):
    pid = leader_pid(p)
    if not pid:
        r.fail("container started", "systemd-nspawn exited (%s) or never registered" % p.poll())
        return

    def sh(*cmd, t=60):
        # the container's own systemctl and journalctl, in its namespaces (no D-Bus between host and image versions)
        return run_text(["nsenter", "-t", pid, "-m", "-u", "-i", "-n", "-p", "--root", "--wd", "/usr/bin/env", "-i",
                         "PATH=/usr/local/sbin:/usr/local/bin:/usr/sbin:/usr/bin", "SYSTEMD_COLORS=0", "SYSTEMD_PAGER=",
                         *cmd], timeout=t)
    r.ok("container started", "leader pid %s" % pid)
    state = "timeout"
    while time.time() - t0 < timeout and p.poll() is None:
        rc, out = sh("systemctl", "is-system-running", "--wait", t=max(5, int(timeout - (time.time() - t0))))
        s = out.strip().splitlines()[-1] if out.strip() else ""
        if s in FINAL_STATES:
            state = s
            break
        time.sleep(2)  # its bus not up yet
    took = time.time() - t0
    if state == "timeout":
        state = "did not finish in %d s (%s)" % (timeout, sh("systemctl", "is-system-running")[1].strip())
        _, jobs = sh("systemctl", "list-jobs", "--no-legend", "--plain")
        print("--- jobs still running\n" + jobs, flush=True)
    if took > SLOW_BOOT_S:  # 676 s until 2026-12-27, for one unit that waited for Steam: nobody saw it in a green run
        r.warn("a slow boot", "%d s; the slowest: %s" % (took, short(sh("systemd-analyze", "blame", "--no-pager")[1].splitlines(), 5)))
    core = {u: sh("systemctl", "is-active", u)[1].strip() for u in CORE_UNITS}
    failed = [u[0] for u in parse_unit_list(sh("systemctl", "list-units", "--failed", "--plain", "--no-legend")[1])]
    problems, unexpected = boot_verdict(state, core, failed, EXPECTED_FAILED)
    (r.fail if problems else r.ok)("boot", "; ".join(problems) if problems else "%s after %d s" % (state, took))
    for u in CORE_UNITS:
        (r.ok if core[u] == "active" else r.fail)(u, core[u])
    known = sorted(set(failed) & EXPECTED_FAILED)
    if known:
        r.ok("failed units expected in a container", short(known, 40))
    if unexpected:
        r.warn("failed units (not in EXPECTED_FAILED)", short(unexpected, 60))
    for u in failed:
        _, j = sh("journalctl", "-b", "-u", u, "-n", "25", "--no-pager", "-o", "short-monotonic")
        print("--- %s\n%s" % (u, j.rstrip()), flush=True)
    units = parse_unit_list(sh("systemctl", "list-units", "--all", "--plain", "--no-legend", *OUR_UNITS)[1])
    if units:
        r.extra += ["<details><summary>Our units in the container (%d)</summary>" % len(units), "",
                    "| unit | load | active | sub |", "| --- | --- | --- | --- |"]
        r.extra += ["| %s | %s | %s | %s |" % tuple(md(x) for x in u) for u in units]
        r.extra += ["", "</details>"]


def stop(p):
    if p.poll() is not None:
        return
    run_text(["machinectl", "poweroff", MACHINE], timeout=30)
    try:
        p.wait(120)
        return
    except subprocess.TimeoutExpired:
        pass
    run_text(["machinectl", "terminate", MACHINE], timeout=30)
    try:
        p.wait(30)
    except subprocess.TimeoutExpired:
        p.kill()
        p.wait()


def main():
    ap = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    sub = ap.add_subparsers(dest="cmd", required=True)
    b = sub.add_parser("bootimg", help="an Android boot image")
    b.add_argument("image")
    b.add_argument("--expect", action="append", default=[], help="a path the ramdisk must hold")
    s = sub.add_parser("static", help="(root) the file system and its contents")
    s.add_argument("--raw", required=True)
    s.add_argument("--work", required=True)
    s.add_argument("--version", help="the version that must be the one to boot")
    s.add_argument("--native", help="the version's native-arm64.tar.zst: each of its files must be installed")
    t = sub.add_parser("tree", help="(root) a version's files with what they are, for compare")
    t.add_argument("--raw", required=True)
    t.add_argument("--work", required=True)
    t.add_argument("--version")
    t.add_argument("--out", required=True)
    c = sub.add_parser("compare", help="the trees of a fresh install and of an update to the same version")
    c.add_argument("fresh")
    c.add_argument("updated")
    o = sub.add_parser("boot", help="(root) the image booted in systemd-nspawn")
    o.add_argument("--raw", required=True)
    o.add_argument("--work", required=True)
    o.add_argument("--timeout", type=int, default=900, help="seconds for the boot to finish")
    a = ap.parse_args()
    if a.cmd not in ("bootimg", "compare") and os.geteuid() != 0:
        sys.exit("run as root")
    sys.exit({"bootimg": cmd_bootimg, "static": cmd_static, "boot": cmd_boot, "tree": cmd_tree,
              "compare": cmd_compare}[a.cmd](a))


if __name__ == "__main__":
    main()
