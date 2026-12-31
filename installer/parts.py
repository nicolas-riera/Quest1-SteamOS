"""What a version of the system is made of, and how each part gets into it (installer/update.py runs them).

A component has a key made of its pinned inputs. A version records its components' keys (usr/lib/quest1/components.json);
an update only does the components whose key changed. Each one downloads what it needs, checks it, puts it in place and
forgets it before the next one starts.

    holo    SteamOS Holo core aarch64 (first install only; later its packages are updated by the next one)
    pkgs    Holo's packages: device/packages.txt with their dependencies, and every package installed, at the
            repositories' pinned state
    frame   SteamVR, GTK 2 and the desktop's look, from the Steam Frame's update server
    steam   Valve's Steam client, in the user's folder (first install only: it updates itself)
    meta    Meta's tracking stack, GPU driver and firmware, from Meta's Quest 1 OTA
    hands   hand tracking v72, from Meta's Quest 2 OTA and the community's converted models
    ours    our binaries, then every install script of this repository (device/), then the repository itself"""
import contextlib, fnmatch, hashlib, io, json, lzma, os, re, shutil, stat, subprocess, tarfile, time, zipfile
from concurrent.futures import ThreadPoolExecutor

import btrfsread, ext4read, frame_ota, payload, sysroot
from q1net import Error, NoRoom, Remote, fetch, fetch_any, log, read_url, sha256_file
from sysroot import MANIFEST, OURS, OWN, PRISTINE, copy_one, enter, rmtree, signature

SENSE = "usr/lib/quest1/rendermodels"  # the PS VR2 Sense controllers' models (sources.json, sense_models)

ORDER = ["holo", "pkgs", "frame", "steam", "meta", "hands", "ours"]
FIRST_ONLY = ("holo", "steam")
# raised when the way a component is put in place changes, so that installed systems get it again
RECIPE = {"holo": 1, "pkgs": 1, "frame": 1, "steam": 1, "meta": 1, "hands": 1, "ours": 1}


# what sources.json says of each component (made_of)
SOURCES = {"holo": "holo_rootfs", "pkgs": "holo_packages", "frame": "steam_frame_ota", "steam": "steam_client",
           "meta": "meta_ota", "hands": "hands_v72"}
RELEASE = ("native-arm64.tar.zst", "boot-native-holo.img")  # our own files that a version is made of, beside its source tree

# What an install goes on without when its server does not answer: (key in sources.json, the file that says it is there). complete() gets it later
LATER = (("charger_font", "usr/lib/quest1/charger.ttf"), ("sense_models", SENSE + "/models.zip"), ("frame_hud", "usr/lib/quest1/mangoapp/mangoapp"))

MARGIN = 400 << 20  # room left to the system in use while an update is made


def text_lines(path):
    with open(path) as f:
        return [l.strip() for l in f if l.strip() and not l.startswith("#")]


def put_whole(src, dest, mode=0o644):
    """A copy of src that has its name only once it is on the disk, whole. A new file: other versions of the system can share the one before."""
    with open(src, "rb") as a, open(dest + ".q1new", "wb") as b:
        shutil.copyfileobj(a, b, 1 << 20)
        b.flush()
        os.fsync(b.fileno())
    os.chmod(dest + ".q1new", mode)
    os.replace(dest + ".q1new", dest)


def missing(root):
    return [key for key, rel in LATER if not os.path.isfile(os.path.join(root, rel))]


def complete(root, src, dl, guard=contextlib.nullcontext):
    """What an install or update had to go on without, into the installed system root. guard is held only while files are put in place, so that
    a slow server never keeps an update waiting. Returns what is still missing."""
    for key in missing(root):
        s, rel = src[key], dict(LATER)[key]
        try:
            f = frame_hud(src, dl) if key == "frame_hud" else fetch_any([s["url"]] + s["mirrors"], os.path.join(dl, key), s["sha256"], s["size"])
        except (Error, frame_ota.Error, btrfsread.Error, OSError) as e:
            log("%s: %s; tried again later" % (key, e))
            continue
        with guard():
            if key == "sense_models":
                Context.put_sense_models(f, root)
                link_sense_models(root)
            elif key == "frame_hud":
                put_frame_hud(f, root)
            else:
                os.makedirs(os.path.dirname(os.path.join(root, rel)), exist_ok=True)
                put_whole(f, os.path.join(root, rel))
        rmtree(f)
        log("%s: here now" % key)
    return missing(root)


@contextlib.contextmanager
def frame_image(s, dl, net, **how):
    """The Steam Frame's system as (btrfsread.Image, its reader): what is read of it is what is downloaded."""
    name = "deckard-%s-%s.raucb" % (s["buildid"], s["version"])
    raucb = fetch(s["base"] + s["buildid"] + "/" + name, os.path.join(dl, name), s["raucb_sha256"])
    r, text = frame_ota.rootfs(s, raucb, net, **how)
    try:
        log("Steam Frame %s: %s" % (s["version"], frame_ota.manifest_value(text, "update", "version")))
        yield btrfsread.Image(r), r
    finally:
        r.close()
    os.remove(raucb)


def frame_hud(src, dl, before=None, im=None):
    """The Frame's performance overlay as a folder in dl, each file checked. before: a version of the system that can have them already;
    im: the Frame's image when it is open anyway."""
    to = os.path.join(dl, "frame_hud")

    def good(p, f):
        return os.path.isfile(p) and os.path.getsize(p) == f["size"] and sha256_file(p) == f["sha256"]

    def take(im, left):
        for f in left:
            p = os.path.join(to, f["to"])
            os.makedirs(os.path.dirname(p), exist_ok=True)
            with open(p, "wb") as h:
                h.write(im.read_file("/" + f["from"]))
            if not good(p, f):
                raise Error("%s is not the one that sources.json pins" % f["from"])
    left = []
    for f in src["frame_hud"]["files"]:
        p, has = os.path.join(to, f["to"]), before and os.path.join(before, os.path.dirname(dict(LATER)["frame_hud"]), f["to"])
        if good(p, f):
            continue
        if has and good(has, f):
            os.makedirs(os.path.dirname(p), exist_ok=True)
            shutil.copyfile(has, p)
        else:
            left.append(f)
    if left and im:
        take(im, left)
    elif left:
        with frame_image(src["steam_frame_ota"], dl, Remote(), threads=16, ahead=16, cache=32) as (im, _):
            take(im, left)
    return to


def put_frame_hud(folder, root):
    """Into the system root; the program last: it says that all of it is there."""
    prog = os.path.join(root, dict(LATER)["frame_hud"])
    rmtree(os.path.dirname(prog))
    os.makedirs(os.path.join(os.path.dirname(prog), "lib"))
    for n in sorted(os.listdir(os.path.join(folder, "lib"))):
        put_whole(os.path.join(folder, "lib", n), os.path.join(os.path.dirname(prog), "lib", n), 0o755)
    put_whole(os.path.join(folder, "mangoapp"), prog, 0o755)


def link_sense_models(root):
    """The driver's links, which device/holo-steamvr.sh pointed at the user's folder as these were not there."""
    for side in ("left", "right"):
        n = "playstation_vr2_sense_" + side
        link = os.path.join(root, "opt/quest1-steamvr/quest1/resources/rendermodels", n)
        os.makedirs(os.path.dirname(link), exist_ok=True)
        if os.path.lexists(link + ".q1new"):
            os.remove(link + ".q1new")
        os.symlink("/%s/%s" % (SENSE, n), link + ".q1new")
        os.replace(link + ".q1new", link)


def slim_patterns(path):
    """slim.txt as the NoExtract patterns it stands for, in order: a {lang} line once for each of its "languages"."""
    out, langs = [], []
    for l in text_lines(path):
        if l.startswith("languages "):
            langs = l.split()[1:]
        elif "{lang}" in l:
            out += [l.replace("{lang}", n) for n in langs]
        else:
            out.append(l)
    return out


def slim_rules(slim):
    """What pacman makes of its NoExtract patterns: left_out(path, ...) says whether the last pattern that matches one of
    these names leaves it out ("!": keeps it). A folder's name ends in "/"."""
    rules = [(not p.startswith("!"), re.compile(fnmatch.translate(p.lstrip("!")))) for p in slim]
    drops = re.compile("|".join(fnmatch.translate(p) for p in slim if not p.startswith("!")) or "(?!)")

    def left_out(*names):
        if not any(drops.match(n) for n in names):
            return False
        return next((drop for drop, r in reversed(rules) if any(r.match(n) for n in names)), False)
    return left_out


def slim_for_pacman(slim):
    """The patterns pacman gets during an install or update: those without exceptions ("!"). The translations' go once the version
    is made (Context.drop). pacman compares every file it installed with every pattern for its hooks, after the last package and
    without a word: 35 s on the headset with 11 patterns (2026-12-23), 433 s with the 140 that the languages make (2026-12-26)."""
    # the folder a "!" pattern stands in (its last "/" can be one of a [set])
    kept = tuple({re.split(r"[*?[]", p[1:])[0].rpartition("/")[0] + "/" for p in slim if p.startswith("!")})
    return [p for p in slim if not p.startswith("!") and not (kept and p.startswith(kept))]


def words(path):
    with open(path) as f:
        return [w for l in f for w in l.split("#")[0].split()]


def digest(*parts):
    return hashlib.sha256(json.dumps(parts, sort_keys=True).encode()).hexdigest()[:32]


def unzip(path, dst, strip=0, only=None):
    """Extract a zip keeping the Unix modes and symlinks it stores. Entries made on Windows (Valve's client packages:
    everything 666) get 755 when they are ELF files or scripts, 644 otherwise, as the client does. strip: leading path
    components to drop."""
    with zipfile.ZipFile(path) as f:
        for m in f.infolist():
            parts = m.filename.split("/")[strip:]
            rel = "/".join(parts)
            if not rel or (only and not only(rel)):
                continue
            if ".." in parts or rel.startswith("/"):
                raise Error("%s: bad path %s" % (path, m.filename))
            out = os.path.join(dst, rel)
            mode = m.external_attr >> 16 if m.create_system == 3 else 0
            if m.is_dir():
                os.makedirs(out, exist_ok=True)
                continue
            os.makedirs(os.path.dirname(out), exist_ok=True)
            if stat.S_ISLNK(mode):
                rmtree(out)
                os.symlink(f.read(m).decode(), out)
                continue
            with f.open(m) as a, open(out + ".q1new", "wb") as b:
                shutil.copyfileobj(a, b, 1 << 20)
            if not mode & 0o777:
                with open(out + ".q1new", "rb") as b:
                    magic = b.read(4)
                mode = 0o755 if magic == b"\x7fELF" or magic[:2] == b"#!" else 0o644
            os.chmod(out + ".q1new", mode & 0o777)
            os.replace(out + ".q1new", out)


def vdf(text):
    """Valve KeyValues text (the client manifest) -> nested dicts."""
    toks = re.findall(r'"((?:[^"\\]|\\.)*)"|([{}])', text)
    stack, cur, key = [], {}, None
    for s, brace in toks:
        if brace == "{":
            new = {}
            cur[key] = new
            stack.append(cur)
            cur, key = new, None
        elif brace == "}":
            cur = stack.pop()
        elif key is None:
            key = s
        else:
            cur[key], key = s, None
    return cur


def pacman_db(raw):
    """{package: its desc fields} of a repository's .db (a tar, xz or not, of name-version/desc)."""
    out = {}
    with tarfile.open(fileobj=io.BytesIO(lzma.decompress(raw) if raw[:6] == b"\xfd7zXZ\x00" else raw)) as t:
        for m in t:
            if m.name.endswith("/desc"):
                d, key = {}, None
                for line in t.extractfile(m).read().decode().splitlines():
                    if line.startswith("%") and line.endswith("%"):
                        key = line[1:-1]
                        d[key] = []
                    elif line and key:
                        d[key].append(line)
                out[d["NAME"][0]] = d
    return out


def offline_conf(text, slim, repos):
    """/etc/pacman.conf for a transaction from checked files alone: the repositories point nowhere, so a package that is
    not there stops it. Holo's repositories are unsigned (SigLevel Optional): pacman would want each package's .sig and
    download the package again to get it. Integrity: the databases are pinned in sources.json, each package was checked
    against its database when downloaded, and pacman checks it again. A repository the user added is left out: its packages
    stay as they are."""
    parts = re.split(r"(?m)^(?=\[)", text)
    text = "".join(p for p in parts if not p.startswith("[") or p[1:p.index("]")] in ["options", *repos])
    text = re.sub(r"(?m)^Include\s*=.*mirrorlist\s*$", "Server = file:///nonexistent", text)
    text = re.sub(r"(?m)^SigLevel\s*=.*$", "SigLevel = Never", text)
    text = re.sub(r"(?m)^(NoExtract|CacheDir|CheckSpace).*\n", "", text)
    extra = "CacheDir = /run/q1pkgs/\n" + "".join("NoExtract = %s\n" % p for p in slim)
    return re.sub(r"(?m)^\[options\]\s*$", "[options]\n" + extra.rstrip("\n"), text, count=1)


# what `pacman -Qkk` says of a file that is not the package's any more (another date or owner is no damage; "backup file: ..." is a
# configuration someone may have changed)
DAMAGED = re.compile(r"warning: ([^\s:]+): /(.+) \((No such file or directory|Size mismatch|Symlink path mismatch|File type mismatch|"
                     r"(?:SHA256|MD5) checksum mismatch)\)")

# a package's file that its own hook writes again: always "changed"
GENERATED = {"usr/lib/vlc/plugins/plugins.dat"}


def damaged(lines, slim, ours):
    """The packages with a file that is gone or changed, from pacman's own check. Not those we left out (slim.txt) nor those our scripts
    make or edit (`ours`: their paths), nor /var, which is the headset's and no part of a version.

    A warning can stand in the middle of a line: pacman writes them to stderr and its summaries, buffered, to stdout, and both end
    in one pipe ("harfbuzz: 68 total filewarning: konsole: ..."). On 2026-12-23 a deleted konsole was missed that way."""
    left_out = slim_rules(slim)
    out = {}
    for l in lines:
        m = DAMAGED.search(l)
        if not m:
            continue
        rel = m.group(2)
        # (pacman names a folder without its "/")
        if rel in ours or rel.startswith("var/") or rel in GENERATED or left_out(rel, rel + "/"):
            continue
        if "/" + rel not in out.setdefault(m.group(1), []):  # (its size and its sum: one file)
            out[m.group(1)].append("/" + rel)
    return out


# files of /etc that our scripts and pacman's hooks edit or generate from what is there: their result is taken as it is,
# also when the user changed the file (users added by hand are still in it)
ETC_EDITED = {"passwd", "group", "shadow", "gshadow", "subuid", "subgid", "passwd-", "group-", "shadow-", "gshadow-",
              "subuid-", "subgid-", "ld.so.cache", "pacman.conf", "hosts", "machine-info", "udev/hwdb.bin", ".updated",
              # NetworkManager's, written again at each connection: taken for the user's, each update said so (2026-12-28)
              "resolv.conf"}
# until 2026-12-24 the microphones' names were written into these files of ours in the headset's language, at each start
# (src/q1lang/q1lang.py audio-names, which has a file of its own now): their node, and its English name as it was
MIC_NAMES = {"pipewire/pipewire.conf.d/50-quest1-audio.conf": ("quest1-mic", "Quest 1 microphone"),
             "pipewire/pipewire.conf.d/51-quest1-mic-aec.conf": ("quest1-mic-aec", "Microphone (echo cancelled)"),
             "pipewire/pipewire.conf.d/52-quest1-mic-denoise.conf": (None, "Microphone")}
# made once per headset, or chosen at the first install (the logs switch): never removed to be made again
ETC_ONCE = ("machine-id", "pacman.d/gnupg", "ssh", "NetworkManager/system-connections", "quest1/log.conf")


# folders in which a file that no package lists is from our install, never the user's or the system's (parts.py record)
OURS_ALONE = ("usr/local/", "opt/monado/", "opt/hybris/", "opt/quest1-steamvr/", "opt/quest1-freedreno/", "etc/systemd/system/", "etc/udev/rules.d/")


def names_back(path, node, name):
    """The signature a file of MIC_NAMES has with its English names back; None when it is not there or no text."""
    before = r'(node\.name = "%s"\s*node\.description = ")' % node if node else r'((?:node\.description|media\.name) = ")'
    try:
        with open(path, encoding="utf-8", newline="") as f:
            text = re.sub(before + r'[^"\n]*"', lambda m: m.group(1) + name + '"', f.read())
        return "f%o:%s" % (os.stat(path).st_mode & 0o7777, hashlib.sha256(text.encode()).hexdigest())
    except (OSError, ValueError):
        return None


def pacman_share(prog, amount, sizes):
    """on_line for pacman (sysroot.enter): `amount` of prog as it installs the packages of sizes {name: bytes}, then runs
    their hooks. It writes "installing foo..." without a count when its output is not a terminal: the line looked for until
    2026-12-25 never came, so the bar stood still for the 80 s of the unpacking and jumped at its end. A package counts for
    its size, once pacman goes on to the next thing: samba is the last one and takes half a minute. A quarter is the hooks'."""
    packages, total = amount * 3 // 4, max(sum(sizes.values()), 1)
    state = {"name": None, "size": 0, "packages": 0, "hooks": 0}

    def on_line(line):
        new = re.match(r"(?:installing|upgrading|reinstalling|downgrading) (\S+?)\.\.\.", line)
        hook = re.match(r"\(\s*(\d+)/(\d+)\) ", line)
        if not (new or hook or line.startswith(":: Running post-transaction hooks")):
            return
        if state["name"] in sizes:
            state["size"] += sizes[state["name"]]
            part = packages * min(state["size"], total) // total
            prog.add(part - state["packages"])
            state["packages"] = part
        state["name"] = new.group(1) if new else None
        if hook:
            part = (amount - packages) * int(hook.group(1)) // max(int(hook.group(2)), 1)
            if part > state["hooks"]:
                prog.add(part - state["hooks"])
                state["hooks"] = part
    return on_line


class Context:
    """One install or update. tree: this version's source tree; pre: the prebuilt manifest's files; local: a folder with
    our binaries to take instead of downloading them (development, CI)."""

    def __init__(self, sr, vid, tree, manifest, net, fresh, logs="on", local=None, live=False):
        self.sr, self.vid, self.tree, self.man, self.net = sr, vid, tree, manifest, net
        self.fresh, self.logs, self.local, self.live = fresh, logs, local, live
        with open(os.path.join(tree, "installer", "sources.json")) as f:
            self.src = json.load(f)
        self.dl = os.path.join(sr.work, "dl")
        self.dir = sr.path(vid)
        self.slim = slim_patterns(os.path.join(tree, "installer", "slim.txt"))
        self.notes = []
        self.later = 0  # room the components after the packages need
        self.whole = False  # a repair: the packages' own files are looked at too

    def room(self, need):
        """Refuses before a component writes what does not fit, with a margin the running system keeps."""
        free = sysroot.free_space(self.sr.top)
        if free < need + MARGIN:
            raise NoRoom("not enough free space on the headset: %.1f GB needed, %.1f GB free" % ((need + MARGIN) / 1e9,
                                                                                              free / 1e9))

    def t(self, *p):
        return os.path.join(self.tree, *p)

    def ours_file(self, name, prog=None):
        """One of our binaries (the release's manifest), downloaded and checked, or the local one."""
        f = self.man["files"][name]
        if self.local:
            p = os.path.join(self.local, name)
            if sha256_file(p) != f["sha256"]:
                raise Error("%s does not match the manifest" % p)
            return p
        return fetch(self.man["base"] + name, os.path.join(self.dl, name), f["sha256"], f["size"], prog)

    def keys(self):
        s = self.src
        k = {"holo": s["holo_rootfs"]["sha256"],
             "pkgs": digest(s["holo_packages"]["db_sha256"], sorted(words(self.t("device", "packages.txt"))), self.slim),
             "frame": s["steam_frame_ota"]["rootfs_sha256"],
             "steam": s["steam_client"]["channel"],
             "meta": digest(s["meta_ota"]["payload_sha256"], text_lines(self.t("installer", "meta-exclude.txt")),
                            s["meta_ota"]["keep"]),
             "hands": digest(s["hands_v72"]["payload_sha256"], s["hands_v72"]["files"],  # (what is taken, not where from)
                             {k: s["hands_v72"]["q1_models"][k] for k in ("sha256", "from", "to", "take")}),
             "ours": digest(self.man["commit"], self.man["files"]["native-arm64.tar.zst"]["sha256"])}
        return {n: "%s-%d" % (k[n][:32], RECIPE[n]) for n in ORDER}

    def made_of(self):
        """The keys, for an install or update that goes on with another commit than it began with: they also hold everything
        sources.json says of the component. A key leaves out what is no reason for installed systems to get it again (SteamVR's
        folders that are left out), but a version must not come out with one commit's and be called another's."""
        return {n: digest(k, self.src[SOURCES[n]]) if n in SOURCES else k for n, k in self.keys().items()}

    def forget(self, c):
        """What the component c of another commit left here, where the component itself would take it for its own."""
        if c == "hands":  # hands_there()
            rmtree(os.path.join(self.dir, OWN, "hands-v72"))
        elif c == "steam":  # (a first install: nobody has used it yet)
            rmtree(self.sr.p("home/steamos/.local/share/Steam"))
            rmtree(os.path.join(self.sr.work, "steam-done"))

    # --- components ------------------------------------------------------------------------------------------------
    def holo(self, prog):
        s = self.src["holo_rootfs"]
        z = os.path.join(self.dl, "holo.tar.zst")
        prog.total = s["size"] * 2
        fetch(s["url"], z, s["sha256"], s["size"], prog)
        d = self.sr.begin(self.vid)  # from the start: a half unpacked one is thrown away
        self.untar(z, d, prog)
        self.drop(d)
        # what the versions share goes to the top of the file system, pacman's database to the version's own folder
        rmtree(os.path.join(d, sysroot.PACMAN))
        os.makedirs(os.path.join(d, OWN), exist_ok=True)
        os.replace(os.path.join(d, "var/lib/pacman"), os.path.join(d, sysroot.PACMAN))
        for n in sysroot.SHARED:
            top = self.sr.p(n)
            for e in os.listdir(os.path.join(d, n)):
                rmtree(os.path.join(top, e))
                os.rename(os.path.join(d, n, e), os.path.join(top, e))
            sysroot.copy_meta(os.path.join(d, n), top)
        os.makedirs(self.sr.p("var/lib/pacman"), exist_ok=True)
        os.sync()
        os.remove(z)

    @staticmethod
    def untar(z, dst, prog, *opts):
        """A checked .tar.zst into dst, with its attributes (file capabilities)."""
        p = subprocess.Popen(["tar", "-xp", "--xattrs", "--xattrs-include=*", "--numeric-owner", *opts, "-C", dst],
                             stdin=subprocess.PIPE)
        z1 = subprocess.Popen(["zstd", "-dc", "-"], stdin=subprocess.PIPE, stdout=p.stdin)
        p.stdin.close()
        try:
            with open(z, "rb") as f:
                for b in iter(lambda: f.read(4 << 20), b""):
                    z1.stdin.write(b)
                    prog.add(len(b))
        except BrokenPipeError:  # its status says why
            pass
        with_close(z1.stdin)
        if z1.wait() or p.wait():
            raise Error("unpacking %s failed" % os.path.basename(z))

    def drop(self, root):
        """What slim.txt leaves out, removed from the tree as pacman would not have unpacked it. A version made by an
        update shares its files with the one in use by hard links: only its own names go."""
        left_out = slim_rules(self.slim)
        for top in sorted({p.split("/")[0] for p in self.slim if not p.startswith("!")}):
            for folder, dirs, files in os.walk(os.path.join(root, top), topdown=False):
                rel = os.path.relpath(folder, root).replace(os.sep, "/") + "/"
                links = [d for d in dirs if os.path.islink(os.path.join(folder, d))]
                for n in files + links:
                    if left_out(rel + n):
                        os.remove(os.path.join(folder, n))
                for n in dirs:
                    p = os.path.join(folder, n)
                    if n not in links and left_out(rel + n + "/") and not os.listdir(p):
                        os.rmdir(p)

    def pkgs(self, prog):
        s = self.src["holo_packages"]
        cache = os.path.join(self.sr.work, "pkgs")
        names = os.path.join(cache, "names")  # what an interrupted run was installing
        os.makedirs(cache, exist_ok=True)
        dbs = {r: read_url(s["server"].format(repo=r) + r + ".db", s["db_sha256"][r]) for r in s["repos"]}
        info = {(r, n): d for r in dbs for n, d in pacman_db(dbs[r]).items()}
        want = words(self.t("device", "packages.txt"))
        with self.sr.root(self.vid, layer=not self.fresh) as m:
            sync = os.path.join(m, sysroot.PACMAN, "sync")
            os.makedirs(sync, exist_ok=True)
            for r, raw in dbs.items():
                with open(os.path.join(sync, r + ".db"), "wb") as f:
                    f.write(raw)
            rmtree(os.path.join(m, sysroot.PACMAN, "db.lck"))
            with open(os.path.join(m, "etc", "pacman.conf")) as f:
                conf = offline_conf(f.read(), slim_for_pacman(self.slim), s["repos"])
            with open(os.path.join(m, "etc", "pacman-offline.conf"), "w") as f:
                f.write(conf)
            os.makedirs(os.path.join(m, "run"), exist_ok=True)
            pac = ["pacman", "--config", "/etc/pacman-offline.conf", "--noconfirm"]
            again = text_lines(names) if self.fresh and os.path.exists(names) else []
            # asked of pacman itself: what is missing or older, with the user's own packages, replacements, providers
            ask = pac + (["-Sp"] + again if again else ["-Sup", "--needed"] + want)
            got = []
            enter(m, *ask, "--print-format", "Q1PKG %r %n", tree=cache, at="q1pkgs",
                  on_line=lambda l: got.append(l.split()[1:]) or True if l.startswith("Q1PKG ") else False)
            todo = [info[(r, n)] | {"repo": r} for r, n in got]
            repair = []
            if self.whole:
                rec, said = self.ours_record(), []
                with contextlib.suppress(Error):  # (its exit status only says that it found something)
                    enter(m, *pac, "-Qkk", on_line=lambda l: said.append(l) or True)
                bad = damaged(said, self.slim, {*rec["created"], *rec["modified"]})
                known = {n: (r, n) for r, n in reversed(info)}  # (the first repository that has it, as pacman)
                repair = sorted(n for n in bad if n in known and n not in {n for _, n in got})
                for n in repair:
                    log("damaged: %s (%s)" % (n, ", ".join(bad[n][:3]) + ("..." if len(bad[n]) > 3 else "")))
                todo += [info[known[n]] | {"repo": known[n][0]} for n in repair]
            log("Holo packages: %d to install or update, %.0f MB" % (len(todo), sum(int(d["CSIZE"][0]) for d in todo) / 1e6))
            prog.total = max(sum(int(d["CSIZE"][0]) for d in todo) * 2, 1)
            self.room(self.later + sum(int(d["CSIZE"][0]) + int(d["ISIZE"][0]) for d in todo))

            def one(d):
                fn = d["FILENAME"][0]
                fetch(s["server"].format(repo=d["repo"]) + fn.replace(":", "%3A"), os.path.join(cache, fn),
                      d["SHA256SUM"][0], int(d["CSIZE"][0]), prog)
            # Valve's package server gives about 1 MB/s to each connection (2026-12-23: 6 of them 6 MB/s, 16 17 MB/s, 32 33 MB/s, the
            # whole of the cable). A system in use keeps the network for what it is used for.
            with ThreadPoolExecutor(6 if self.live else 16) as pool:
                list(pool.map(one, todo))
            if todo:
                # pacman must not take our edits for the user's: it would leave its new file aside (.pacnew). They are made
                # again after ("ours")
                self.originals(m, self.ours_record())
                sysroot.put(names, "\n".join(d["NAME"][0] for d in todo) + "\n")
                on_line = pacman_share(prog, prog.total // 2, {d["NAME"][0]: int(d["ISIZE"][0]) for d in todo})
                # --overwrite: an interrupted run's files, and ours that a package brings now (ours are put back after).
                # again: all of them once more, so that the hooks of the ones that were done run too
                if again or got:
                    enter(m, *pac, "--noprogressbar", "--overwrite", "*",
                          *(["-S"] + again if again else ["-Su", "--needed"] + want), tree=cache, at="q1pkgs", on_line=on_line)
                if repair:  # not with --needed: they are there, in the right version
                    enter(m, *pac, "--noprogressbar", "--overwrite", "*", "-S", *repair, tree=cache, at="q1pkgs", on_line=on_line)
            os.remove(os.path.join(m, "etc", "pacman-offline.conf"))

    def frame(self, prog):
        s = self.src["steam_frame_ota"]
        # Valve's server takes up to 0.8 s for a piece that nobody asked for lately, at any speed of the line: many are asked for at
        # once. On the headset (2026-12-23), a piece came every 34 ms with 16 connections, 10 with 64, 4 with 64 and 256 asked for
        # ahead, 45 with 128. A system in use keeps its memory.
        how = {"threads": 32, "ahead": 96, "cache": 32} if self.live else {"threads": 64, "ahead": 256, "cache": 512}
        with frame_image(s, self.dl, self.net, **how) as (im, r):
            files = {}
            self.tree_in(im.tree_entries(im.lookup("/opt/steamvr")), "opt/steamvr", r, prog,
                         lambda p: any(p == x or p.startswith(x + "/") for x in s["steamvr_without"]))
            gtk = ("libgtk-x11-2.0.so", "libgdk-x11-2.0.so", "libgailutil.so")
            for n, child in im.children(im.lookup("/usr/lib")):
                f = os.fsdecode(n)
                if f.startswith(gtk):
                    files["usr/local/lib/" + f] = child
            files.update(self.kde_presets(im))
            self.place("frame", files, im.copy)
            self.hud(im)  # for ours(): the image is open here

    # the Frame's own copy is replaced by ours (device/steamos-nested-desktop in /usr/local/bin), it has no sddm, and the
    # theme service only tells the Frame apart from the Deck: device/holo-desktop.sh does its job
    # Nor the Deck's "Return to Gaming Mode" on the desktop, which a script put back at each start: the desktop is a window of
    # SteamVR here (2026-12-26, #200).
    KDE_SKIP = ("usr/bin/steamos-nested-desktop", "etc/sddm.conf.d/", "usr/lib/systemd/",
                "usr/lib/steamos/steamos-set-plasma-theme", "etc/skel/Desktop/",
                "etc/xdg/plasma-workspace/env/set-return-icon.sh")

    def kde_presets(self, im):
        """The Frame's desktop mode look and entries, package steamdeck-kde-presets (not in Holo's repositories), file by
        file from its pacman file list: the Vapor look-and-feel (dark, SteamOS wallpaper, Steam Deck logo on the
        launcher), the Steam desktop entries, and the NoDisplay entries in /usr/local/share/applications that keep
        developer tools (Qt Designer, qv4l2...) out of Steam's "+" menu."""
        db = im.lookup("/usr/lib/holo/pacmandb/local")
        pkg = [c for n, c in im.children(db) if os.fsdecode(n).startswith("steamdeck-kde-presets-")]
        if not pkg:
            raise Error("steamdeck-kde-presets not in the Frame image")
        files = [c for f, c in im.children(pkg[0]) if f == b"files"][0]
        text = b"".join(d for _, d in im.extents(files)).decode()
        listed = text.split("%FILES%\n", 1)[1].split("\n\n", 1)[0].split("\n")
        return {r: im.lookup("/" + r) for r in listed if r and not r.endswith("/") and not r.startswith(self.KDE_SKIP)}

    def tree_in(self, entries, rel, reader, prog, without=lambda p: False):
        """A whole folder of the version (rel) made what the entries say: what has not changed stays, the rest goes."""
        dst = os.path.join(self.dir, rel)
        os.makedirs(os.path.dirname(dst), exist_ok=True)
        keep = [e for e in entries if not without(e.path)]
        ext4read.copy_tree(keep, dst, reader, prog, room=self.room)
        names = {e.path for e in keep}
        for root, dirs, files in os.walk(dst, topdown=False):
            for n in dirs + files:
                p = os.path.join(root, n)
                if os.path.relpath(p, dst) not in names:
                    rmtree(p)

    def etc_before(self):
        """{path in /etc: signature} as the version before had it when this one was made from it, before any component of
        this one: what the user can have changed. Empty for a first install."""
        try:
            with open(os.path.join(self.dir, sysroot.CARRY)) as f:
                etc = json.load(f)["etc"]
        except OSError:
            return {}
        for rel, (node, name) in MIC_NAMES.items():  # translated by us, not by the user
            if rel in etc and etc[rel] == signature(os.path.join(self.dir, "etc", rel)):
                etc[rel] = names_back(os.path.join(self.dir, "etc", rel), node, name) or etc[rel]
        return etc

    def from_before(self, f):
        """The record f (a path in this version) as it is in the version this one was made from."""
        with open(os.path.join(self.dir, sysroot.CARRY)) as c:
            old = os.path.join(self.sr.path(json.load(c)["from"]), os.path.relpath(f, self.dir))
        return json.load(open(old)) if os.path.exists(old) else {}

    def place(self, name, files, copy):
        """The files a component puts among others, {path: what copy() takes}: those of its version before that are no
        longer in it are removed. In /etc, only over what it had put there, or our scripts had made of it: anything else is
        the user's (or, with no record, a system of the first installer's, where they are in place)."""
        f = os.path.join(self.dir, OWN, "files-%s.json" % name)
        had = json.load(open(f)) if os.path.exists(f) else {}
        rec = self.ours_record()
        ours = {**rec["created"], **rec["modified"]}

        before = self.etc_before()
        prev = self.from_before(f) if before else had  # (had may be this very step's, of an earlier commit)

        def free(rel):
            if self.fresh or not rel.startswith("etc/"):
                return True
            was = before.get(rel[4:])
            if was is None:
                return rel not in prev and rel not in ours  # new, else removed by the user
            # (changed since this version was made: by an earlier run of this very step)
            return was in (prev.get(rel), ours.get(rel)) or was != signature(os.path.join(self.dir, rel))
        for rel in set(had) - set(files):
            if free(rel):
                rmtree(os.path.join(self.dir, rel))
        # before they are there: another commit may go on from here, whose files these are not
        sysroot.put(f, json.dumps({**dict.fromkeys(files, ""), **had}))
        for rel, what in files.items():
            if free(rel):
                os.makedirs(os.path.join(self.dir, os.path.dirname(rel)), exist_ok=True)
                copy(what, os.path.join(self.dir, rel))
                had[rel] = signature(os.path.join(self.dir, rel)) if rel.startswith("etc/") else ""
        sysroot.put(f, json.dumps({r: had.get(r, "") for r in sorted(files)}))

    def steam(self, prog):
        """Valve's client packages, unpacked into the user's folder. package/ is kept: the client checks it on start."""
        s = self.src["steam_client"]
        text = read_url(s["cdn"] + s["channel"]).decode()
        plat = next(iter(vdf(text).values()))
        zips = {k: v for k, v in plat.items() if isinstance(v, dict) and "file" in v}
        prog.total = sum(int(v["size"]) for v in zips.values()) * 2
        log("Steam client %s version %s: %d packages, %.0f MB" % (s["channel"], plat.get("version"), len(zips), prog.total / 2e6))
        home = self.sr.p("home", "steamos")
        dst = os.path.join(home, ".local", "share", "Steam")
        done = os.path.join(self.sr.work, "steam-done")
        os.makedirs(os.path.join(dst, "package"), exist_ok=True)
        had = text_lines(done) if os.path.exists(done) else []
        zips = [v for _, v in sorted(zips.items())]
        with ThreadPoolExecutor(4) as pool:  # the next ones come while one is unpacked: they are kept anyway
            came = [pool.submit(fetch, s["cdn"] + v["file"], os.path.join(dst, "package", v["file"]), v["sha2"], int(v["size"]), prog)
                    for v in zips]
            try:
                for v, f in zip(zips, came):
                    z = f.result()
                    if v["file"] not in had:
                        unzip(z, dst)
                        os.sync()
                        had.append(v["file"])
                        sysroot.put(done, "\n".join(had) + "\n")
                    prog.add(int(v["size"]))
            except BaseException:
                pool.shutdown(cancel_futures=True)
                raise
        with open(os.path.join(dst, "package", s["channel"] + ".manifest"), "w", newline="\n") as f:
            f.write(text)
        sysroot.run("chown", "-R", "1000:1000", home)

    def meta(self, prog):
        """Meta's system tree without what native Holo never runs (apps, Java, 32-bit, fonts...), and the modem image."""
        s = self.src["meta_ota"]
        pl = payload.Payload(s, self.net)
        r, _, _ = pl.partition("system", cache=6 if self.live else 24, ahead=4 if self.live else 12)
        try:
            fs = ext4read.Ext4(r)
            ex = text_lines(self.t("installer", "meta-exclude.txt"))
            entries = {e.path: e for e in fs.tree("/", ex)}
            for k in s["keep"]:  # files used in place, kept from folders left out
                parts = k.split("/")
                for i in range(1, len(parts)):  # their folders
                    d = "/".join(parts[:i])
                    if d not in entries:
                        entries[d] = next(iter(fs.tree(d)))._replace(path=d)
                entries[k] = next(iter(fs.tree(k)))._replace(path=k)
            self.tree_in(sorted(entries.values(), key=lambda e: e.path), OWN + "/meta/system", r, prog)
        finally:
            r.close()
        self.partition_file(pl, "modem", OWN + "/meta/modem.img")

    def partition_file(self, pl, name, rel):
        dst = os.path.join(self.dir, rel)
        r, size, sha = pl.partition(name)
        try:
            if os.path.exists(dst) and sha256_file(dst) == sha:
                return
            h = hashlib.sha256()
            r.plan([(0, size)])
            with open(dst + ".q1new", "wb") as o:
                for off in range(0, size, 4 << 20):
                    b = r.read_at(off, min(4 << 20, size - off))
                    h.update(b)
                    o.write(b)
            if h.hexdigest() != sha:
                raise Error("%s: sha256 %s, the OTA says %s" % (name, h.hexdigest(), sha))
            os.replace(dst + ".q1new", dst)
        finally:
            r.close()

    def hands(self, prog):
        """The Quest 2's tracking engine and hand models (v72), for the hand tracking (docs/hand-tracking.md), then the
        models converted for the Quest 1 over them."""
        s = self.src["hands_v72"]
        dst = os.path.join(self.dir, OWN, "hands-v72")
        if self.hands_there(s, dst):  # a system of the first installer, whose components have no keys
            return
        pl = payload.Payload(s, self.net)
        rmtree(dst)
        files = {}
        for part in sorted({f["partition"] for f in s["files"]}):
            r, _, _ = pl.partition(part, cache=6, ahead=4)
            try:
                fs = ext4read.Ext4(r)
                for f in (f for f in s["files"] if f["partition"] == part):
                    fs.copy(f["path"], os.path.join(dst, f["to"]), prog=prog)
                    if f.get("sha256") and sha256_file(os.path.join(dst, f["to"])) != f["sha256"]:
                        raise Error("hands: %s is not the expected file" % f["to"])
            finally:
                r.close()
        mod = s["q1_models"]
        mz = fetch_any([mod["url"]] + mod.get("mirrors", []), os.path.join(self.dl, "q1_models.zip"), mod["sha256"])
        up = mod["from"].count("/")

        def take(rel):
            return any(rel == t or (t.endswith("/") and rel.startswith(t)) for t in mod["take"])
        unzip(mz, os.path.join(dst, mod["to"]), strip=up, only=take)
        os.remove(mz)
        for root, dirs, names in os.walk(dst):
            for n in dirs + names:
                p = os.path.join(root, n)
                os.chown(p, 0, 0, follow_symlinks=False)
                os.chmod(p, 0o755 if n in dirs else 0o644)
                if n in names:
                    files[os.path.relpath(p, dst)] = sha256_file(p)
        sysroot.put(os.path.join(dst, "manifest.json"), json.dumps({"build": s["post_build"], "files": files}, indent=1,
                                                                   sort_keys=True))

    def hands_there(self, s, dst):
        """The first installer's files are these ones."""
        try:
            with open(os.path.join(dst, "manifest.json")) as f:
                man = json.load(f)
        except (OSError, ValueError):
            return False
        return man.get("build") == s["post_build"] and "hands" not in self.sr.info(self.vid).get("components", {}) and \
            all(man["files"].get(f["to"]) == f["sha256"] for f in s["files"] if f.get("sha256")) and \
            all(os.path.isfile(os.path.join(dst, f)) and sha256_file(os.path.join(dst, f)) == h for f, h in man["files"].items())

    # --- ours ------------------------------------------------------------------------------------------------------
    def ours(self, prog):
        """Our binaries and scripts, on a clean ground: what the version before had from us is removed first (but not a
        file of /etc the user changed), and what our scripts edited in a package's file is as the package had it."""
        d = self.dir
        native = self.ours_file("native-arm64.tar.zst")
        prog.total = os.path.getsize(native) * 3
        font, sense, hud = self.charger_font(), self.sense_models(), self.hud()
        rec = self.ours_record()
        known = {**rec["created"], **rec["modified"]}
        with self.sr.root(self.vid, layer=True) as m:
            for rel, sig in rec["created"].items():
                p = os.path.join(m, rel)
                if os.path.lexists(p) and (not rel.startswith("etc/") or
                                           (signature(p) == sig and not rel[4:].startswith(ETC_ONCE))):
                    os.remove(p)
            before = self.etc_before()
            for rel, sig in known.items():  # what an update left beside a file of the user's that is ours again
                p = os.path.join(m, rel + ".q1new")
                if rel.startswith("etc/") and before.get(rel[4:]) == sig and os.path.lexists(p):
                    os.remove(p)
            self.stale = self.originals(m, rec)
            if self.fresh:
                write_log_conf(m, self.logs)  # before holo-logs.sh, which keeps a setting already there
                if self.man.get("channel") == "test":
                    set_channel(m, "test")
            self.untar(native, m, prog, "--no-overwrite-dir")
            if font:
                os.makedirs(os.path.join(m, "usr/lib/quest1"), exist_ok=True)
                shutil.copyfile(font, os.path.join(m, "usr/lib/quest1/charger.ttf"))
            if sense:
                self.put_sense_models(sense, m)
            if hud:
                put_frame_hud(hud, m)
            dev = "/run/q1src/device/"
            enter(m, "/bin/bash", "-e", dev + "native-setup.sh", tree=self.tree)
            enter(m, "/bin/sh", "-e", dev + "holo-steamvr.sh", "install", tree=self.tree)
            prog.add(prog.total // 3)
            enter(m, "/bin/sh", "-e", dev + "install-image.sh", tree=self.tree)
            self.fix_etc(known)
            self.record(rec)
        prog.add(prog.total // 3)

    def charger_font(self):
        """The charge screen's font, or None: q1charger has digits of its own, so its server never stops an install."""
        s = self.src["charger_font"]
        dest, has = os.path.join(self.dl, "charger.ttf"), os.path.join(self.dir, "usr/lib/quest1/charger.ttf")
        try:
            # the version before had it: an update over the USB cable needs no Wi-Fi then (it waited for this file alone, 2026-12-23)
            if os.path.isfile(has) and sha256_file(has) == s["sha256"]:
                shutil.copyfile(has, dest)
                return dest
            return fetch_any([s["url"]] + s["mirrors"], dest, s["sha256"], s["size"])
        except NoRoom:
            raise
        except (Error, OSError) as e:
            log("the charge screen's font: %s; without it" % e)

    def hud(self, im=None):
        """The Frame's performance overlay, or None: q1-perfhud has numbers of its own, so Valve's server never stops an install for it."""
        try:
            return frame_hud(self.src, self.dl, self.dir, im)
        except NoRoom:
            raise
        except (Error, frame_ota.Error, btrfsread.Error, OSError) as e:
            log("the Frame's performance overlay: %s; without it" % e)

    def sense_models(self):
        """The PS VR2 Sense's render models (a zip), or None: the driver shows the Touch's then, so their server never stops an install."""
        s = self.src["sense_models"]
        dest, has = os.path.join(self.dl, "sense_models.zip"), os.path.join(self.dir, SENSE, "models.zip")
        try:
            if os.path.isfile(has) and sha256_file(has) == s["sha256"]:  # the version before had them: not downloaded again
                shutil.copyfile(has, dest)
                return dest
            return fetch_any([s["url"]] + s["mirrors"], dest, s["sha256"], s["size"])
        except NoRoom:
            raise
        except (Error, OSError) as e:
            log("the PS VR2 Sense's models: %s; without them" % e)

    @staticmethod
    def put_sense_models(z, m):
        """Into the root m, where device/holo-steamvr.sh links them from. The zip stays for the next update."""
        to = os.path.join(m, SENSE)
        rmtree(to)
        os.makedirs(to)
        unzip(z, to, strip=1)
        for root, dirs, names in os.walk(to):
            for n in dirs + names:
                os.chmod(os.path.join(root, n), 0o755 if n in dirs else 0o644)
        put_whole(z, os.path.join(to, "models.zip"))  # last: complete() and its service take it as the sign that all of it is there

    def ours_record(self):
        f = os.path.join(self.dir, OURS)
        return json.load(open(f)) if os.path.exists(f) else {"created": {}, "modified": {}}

    def originals(self, m, rec):
        """The files our scripts had edited, in the root m as their package had them. Returns those that are something else
        by now: a package or SteamVR brought another file (that one is the original), or the user changed it."""
        other = set()
        for rel, sig in rec["modified"].items():
            o = os.path.join(self.dir, PRISTINE, rel)
            if os.path.lexists(o) and signature(os.path.join(self.dir, rel)) == sig:
                copy_one(o, os.path.join(m, rel))
            else:
                other.add(rel)
        return other

    def upper(self, rel=""):
        return os.path.join(self.sr.work, "up", "@", rel)

    def fix_etc(self, known):
        """The user's files of /etc win over what our scripts wrote. known: {path: signature} of what they had written in
        the version before; a system of the first installer has no such record, and the user's cannot be told from ours
        there: the new file is taken and the old one kept beside it as <name>.q1old."""
        first = not self.fresh and not known
        before = self.etc_before()
        for rel in sysroot.written(self.upper("etc")) if os.path.isdir(self.upper("etc")) else []:
            full = "etc/" + rel
            if rel in ETC_EDITED or rel.startswith(ETC_ONCE):
                continue
            mine, new = signature(os.path.join(self.dir, full)), signature(self.upper(full))
            if full in known and rel not in before and not self.fresh:
                if mine is None:  # removed by the user
                    os.remove(self.upper(full))
                    self.notes.append("/%s stays removed" % full)
                continue
            if mine is None or mine == new:
                continue
            if first and mine.startswith("f"):
                copy_one(os.path.join(self.dir, full), self.upper(full + ".q1old"))
                self.notes.append("/%s was replaced, the old one is %s.q1old" % (full, os.path.basename(full)))
            elif full in known and before[rel] != known[full]:
                if new.startswith("f"):
                    os.replace(self.upper(full), self.upper(full + ".q1new"))
                    self.notes.append("/%s is yours and stays; the new one is %s.q1new" % (full, os.path.basename(full)))
                else:
                    os.remove(self.upper(full))

    def renewed(self, rel, rec):
        """A file of /etc that a component of this version replaced: not what the version before had."""
        return rel in self.stale and self.etc_before().get(rel[4:]) != signature(os.path.join(self.dir, rel))

    def package_files(self):
        """The paths pacman's packages of this version list."""
        out, db = set(), os.path.join(self.dir, sysroot.PACMAN, "local")
        for n in os.listdir(db) if os.path.isdir(db) else []:
            with contextlib.suppress(OSError):
                with open(os.path.join(db, n, "files"), encoding="utf-8") as f:
                    out.update(f.read().split("%FILES%\n", 1)[-1].split("\n\n", 1)[0].split("\n"))
        return out

    def record(self, rec):
        """What our scripts made and what they changed, for the next update; the originals of what they changed. And the
        manifest: every file they wrote with what it is, whether or not the record needs it, so that a headset can be
        compared with what its install put there (tools/headset-dev/parity.py, docs/updates.md, "Parity")."""
        out = {"created": {}, "modified": {}}
        owned, manifest = self.package_files(), {}
        for rel in sysroot.written(self.upper()):
            etc = rel.startswith("etc/")
            if rel.startswith((OWN + "/", "usr/lib/quest1/")) or rel.endswith((".q1old", ".q1new")) or \
                    (etc and (rel[4:].startswith(ETC_ONCE) or rel[4:] in ETC_EDITED)):
                continue
            low, up = os.path.join(self.dir, rel), self.upper(rel)
            sig = manifest[rel] = signature(up)
            if not os.path.lexists(low) or rel in rec["created"]:
                out["created"][rel] = sig if etc else ""
                continue
            o = os.path.join(self.dir, PRISTINE, rel)
            if rel in rec["modified"] and rel not in self.stale and os.path.lexists(o) and signature(o) == sig:
                continue  # no longer changed by us
            if sig == signature(low) and rel not in rec["modified"]:
                # The same as what was there, in no record and in no package: somebody had put it there by hand before this
                # version brought it. Taken for ours, or no later update would ever remove it (the development headset,
                # 2026-12-27: 168 such files, Encore's and fastfetch among them). Only where nothing but our install writes.
                if rel.startswith(OURS_ALONE) and rel not in owned:
                    out["created"][rel] = sig if etc else ""
                continue
            out["modified"][rel] = sig
            # the original is saved once: what is there after that is ours already (or the user's, in /etc)
            if rel not in rec["modified"] or (rel in self.stale and not etc) or (etc and self.renewed(rel, rec)):
                t = self.upper(PRISTINE + "/" + rel)
                os.makedirs(os.path.dirname(t), exist_ok=True)
                copy_one(low, t)
        # what the user changed or removed stays known as what we had written
        for kind in ("created", "modified"):
            for rel, sig in rec[kind].items():
                if rel.startswith("etc/") and rel not in out["created"] and rel not in out["modified"] and \
                        signature(os.path.join(self.dir, rel)) != sig:
                    out[kind][rel] = sig
        os.makedirs(self.upper(OWN), exist_ok=True)
        with open(self.upper(OURS), "w") as f:
            json.dump(out, f)
        with open(self.upper(MANIFEST), "w") as f:
            json.dump({"commit": self.man["commit"], "files": manifest}, f)

    # the repository's folders a version keeps: what its scripts and its next update need
    REPO = ("device", "installer", "tools", "src", "initrd", "AGENTS.md", "README.md", "LICENSE")

    def finish(self, keys):
        """The version's description, our repository and its boot image."""
        own = os.path.join(self.dir, OWN)
        repo = os.path.join(own, "repo")
        rmtree(repo)
        os.makedirs(repo)
        for n in self.REPO:
            s = self.t(n)
            if os.path.isdir(s):
                shutil.copytree(s, os.path.join(repo, n), symlinks=True, ignore=shutil.ignore_patterns("__pycache__"))
            elif os.path.exists(s):
                shutil.copy2(s, repo)
        sysroot.run("chown", "-R", "0:0", repo)
        copy_one(self.ours_file("boot-native-holo.img"), os.path.join(own, "boot.img"))
        built = time.strftime("%Y-%m-%dT%H:%M:%S")
        # (every file here is a new one renamed over the old: that one is the version in use's too)
        sysroot.put(os.path.join(own, "version"), json.dumps({"repo": {"ref": self.man["commit"]}, "built": built}))
        sysroot.put(os.path.join(own, "components.json"), json.dumps(
            {"commit": self.man["commit"], "release": self.man.get("release"), "id": self.vid, "built": built, "components": keys,
             "boot": self.man["files"]["boot-native-holo.img"]["sha256"], "notes": self.notes}, indent=1))


def with_close(f):
    try:
        f.close()
    except BrokenPipeError:
        pass


def set_channel(root, name):
    """The versions this headset is offered (installer/update.py where())."""
    p = os.path.join(root, "etc/quest1/update.conf")
    os.makedirs(os.path.dirname(p), exist_ok=True)
    sysroot.put(p, "# quest1-update channel stable|test: which versions of the system this headset is offered\nchannel=%s\n" % name)


def write_log_conf(root, state):
    """Our logs as the install chose them (issue #116, device/q1-log.py): on for every install (the user, 2026-12-23),
    off only when asked. quest1-log, or SteamVR's "Oculus Quest" page, changes it later."""
    conf = os.path.join(root, "etc", "quest1", "log.conf")
    os.makedirs(os.path.dirname(conf), exist_ok=True)
    with open(conf, "w", newline="\n") as f:
        f.write("# quest1-log on|off: our logs (device/q1-log.py, issue #116); set by the install\nlog=%s\n" % state)
