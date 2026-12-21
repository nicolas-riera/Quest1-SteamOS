#!/usr/bin/env python3
"""Installer step 1 (PC): fetch and verify everything the SteamOS image is built from, into a work folder.

    prepare.py [--workdir DIR] [--only repo,holo,steam,frame,meta,hands] [--cleanup]

Work folder (default %TEMP%/quest1-steamos): dl/ holds the downloads (kept between runs, re-used when their hash
still matches), stage/ what the image build (build_image.py, on the headset) takes:
    stage/repo/       this repository's source tree (sources.json "repo"), repo.zip the same with Unix modes
    stage/holo/       system.rootfs.zst, SteamOS Holo core aarch64 (Valve)
    stage/steam/      the arm64 Steam client: package/ holds Valve's zips + manifest (unpacked by the build)
    stage/frame/      SteamVR and GTK 2 from Valve's Steam Frame, extracted by the build: the recovery image (.img.bz2,
                      sources.json "frame_source": "recovery") or the update server's RAUC bundle
                      (.raucb) with its chunk store, chunks/<4 hex>/<id>.cacnk ("ota": up to date and smaller)
    stage/prebuilt/   our binaries (prebuilt branch): native-arm64.tar.zst, boot-native-holo.img, installer.img
    stage/pkgs/       Holo packages (device/packages.txt + dependencies) and the repository databases
    stage/meta/       system.img and modem.img from Meta's OTA (tracking stack, GPU driver, firmware), boot.img (restore)
    stage/hands/      hand tracking v72 from the Quest 2's OTA: lib64/libtrackingengines.so and etc/handtracking/
    stage/report.json versions and hashes of all of the above
Progress for the app: lines "@step {json}" (a step starts/ends) and "@progress {json}" (bytes done/total of the
step), at most twice a second; other lines are a human log. Before anything, the free space of the work folder's
drive is checked against what is still to download, to stage and to build (the image comes back to the PC).
Standard library only. --cleanup deletes the work folder (after flashing).
Nothing here is ever shipped: every file comes from its owner's server on the user's machine.
"""
import argparse, hashlib, http.client, importlib.util, io, json, lzma, os, re, shutil, sys, tarfile, tempfile, threading, time, urllib.error, urllib.request, zipfile
from concurrent.futures import ThreadPoolExecutor

HERE = os.path.dirname(os.path.abspath(__file__))
LOCAL_PREBUILT = None
MOVE = False  # --move: no copy kept in dl/ (the headset's run: the build deletes what it used)
UA = {"User-Agent": "Quest1-SteamOS-installer"}
GB = 1 << 30
IMAGE_BYTES = 12 * GB    # the sparse userdata image that comes back from the headset (~8-10 GB)
MARGIN = 1.15            # +15 % on top of the estimate


def log(*a):
    print(time.strftime("%H:%M:%S"), *a, flush=True)


def event(kind, **kw):
    print("@%s %s" % (kind, json.dumps(kw)), flush=True)


class Progress:
    """@progress lines for the current step, throttled."""

    def __init__(self, step, total):
        self.step, self.total, self.done, self.last = step, total, 0, 0
        self.lock = threading.Lock()  # the OTA chunks are fetched by several threads

    def add(self, n):
        with self.lock:
            self.done += n
            if time.time() - self.last > 0.5 or self.done >= self.total:
                self.last = time.time()
                event("progress", step=self.step, done=self.done, total=self.total)


def sha256(path, prog=None):
    h = hashlib.sha256()
    with open(path, "rb") as f:
        for b in iter(lambda: f.read(1 << 20), b""):
            h.update(b)
            if prog:
                prog.add(len(b))
    return h.hexdigest()


RETRIES, RETRY_WAIT = 4, 5  # downloads cut short: the connection dropped or timed out


class _Redirects(urllib.request.HTTPRedirectHandler):
    """Redirects followed even when the server announces a body it never sends. urllib reads a redirect's body before
    it follows the redirect; on 2026-12-21 a mirror of Holo's packages answered 302 with "Content-Length: 164" and
    closed the connection at 0 bytes, so every try failed the same way (IncompleteRead) and the full image CI run with
    it, twice. The body of a redirect is never used."""

    def http_error_302(self, req, fp, code, msg, headers):
        read = fp.read

        def read_what_came(*a):
            try:
                return read(*a)
            except http.client.IncompleteRead as e:
                return e.partial

        fp.read = read_what_came
        return super().http_error_302(req, fp, code, msg, headers)

    http_error_301 = http_error_303 = http_error_307 = http_error_308 = http_error_302


urllib.request.install_opener(urllib.request.build_opener(_Redirects))


def transient(e):
    """A download error worth another try: the connection dropped or timed out, or the server said 5xx / 429.
    A 404 or 403 stays an error at once."""
    if isinstance(e, urllib.error.HTTPError):
        return e.code >= 500 or e.code == 429
    return True


def fetch(url, dest, want=None, prog=None, size=None):
    """Download url to dest unless dest already has the wanted hash; returns the file's sha256."""
    if os.path.exists(dest) and want and sha256(dest) == want:
        log("cached", os.path.basename(dest))
        if prog:
            prog.add(size or os.path.getsize(dest))
        return want
    os.makedirs(os.path.dirname(dest), exist_ok=True)
    tmp = dest + ".part"
    for attempt in range(1, RETRIES + 1):
        h, n = hashlib.sha256(), 0
        try:
            with urllib.request.urlopen(urllib.request.Request(url, headers=UA), timeout=120) as r, \
                    open(tmp, "wb") as f:
                for b in iter(lambda: r.read(1 << 20), b""):
                    f.write(b)
                    h.update(b)
                    n += len(b)
                    if prog:
                        prog.add(len(b))
            break
        except (OSError, http.client.HTTPException) as e:
            if prog:
                prog.add(-n)  # the next attempt counts its bytes again
            if not transient(e) or attempt == RETRIES:
                raise
            log("retry", os.path.basename(dest), "(%s: %s)" % (type(e).__name__, e))
            time.sleep(RETRY_WAIT * attempt)
    got = h.hexdigest()
    if want and got != want:
        os.remove(tmp)
        sys.exit("%s: sha256 %s, expected %s" % (url, got, want))
    os.replace(tmp, dest)
    log("downloaded", os.path.basename(dest), "" if want else "(unpinned sha256 %s)" % got)
    return got


def place(src, dst):
    """Put a downloaded file into stage/ without a second copy (hard link, else copy; moved with --move)."""
    os.makedirs(os.path.dirname(dst), exist_ok=True)
    if os.path.exists(dst):
        os.remove(dst)
    if MOVE:
        os.replace(src, dst)
        return
    try:
        os.link(src, dst)
    except OSError:
        shutil.copyfile(src, dst)


def read_url(url, timeout=60):
    """A small file (a manifest, a package database) in memory, with fetch()'s retries."""
    for attempt in range(1, RETRIES + 1):
        try:
            with urllib.request.urlopen(urllib.request.Request(url, headers=UA), timeout=timeout) as r:
                return r.read()
        except (OSError, http.client.HTTPException) as e:
            if not transient(e) or attempt == RETRIES:
                raise
            log("retry", url.rsplit("/", 1)[-1], "(%s: %s)" % (type(e).__name__, e))
            time.sleep(RETRY_WAIT * attempt)


def head_size(url):
    req = urllib.request.Request(url, method="HEAD", headers=UA)
    with urllib.request.urlopen(req, timeout=60) as r:
        return int(r.headers.get("Content-Length") or 0)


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


def steam_manifest(src):
    text = read_url(src["cdn"] + src["channel"]).decode()
    plat = next(iter(vdf(text).values()))
    return text, plat, {k: v for k, v in plat.items() if isinstance(v, dict) and "file" in v}


# --- steps: each returns nothing, fills rep[...] -------------------------------------------------------------

def step_repo(src, dl, stage, rep, prog):
    url = src["zip_url"].format(ref=src["ref"])
    z = os.path.join(dl, "repo.zip")
    if os.path.exists(z):
        os.remove(z)  # a branch moves: always fetch
    rep["repo"] = {"ref": src["ref"], "sha256": fetch(url, z, prog=prog)}
    out = os.path.join(stage, "repo")
    shutil.rmtree(out, ignore_errors=True)
    with zipfile.ZipFile(z) as f:
        root = f.namelist()[0].split("/")[0] + "/"
        for m in f.infolist():
            rel = m.filename[len(root):]
            if rel and not m.is_dir():
                p = os.path.join(out, rel)
                os.makedirs(os.path.dirname(p), exist_ok=True)
                with f.open(m) as a, open(p, "wb") as b:
                    shutil.copyfileobj(a, b)
    place(z, os.path.join(stage, "repo.zip"))  # the build unpacks it again: Windows loses the Unix modes


def step_file(name):
    """holo / frame: one pinned file, placed in stage/<name>/."""
    def run(src, dl, stage, rep, prog):
        url = src["url"]
        d = os.path.join(dl, os.path.basename(url))
        rep[name] = {"url": url, "sha256": fetch(url, d, src.get("sha256"), prog)}
        place(d, os.path.join(stage, name, os.path.basename(url)))
    return run


def step_frame(src, dl, stage, rep, prog):
    """The recovery image (one file) or, with frame_source "ota", the update server's bundle and chunks."""
    out = os.path.join(stage, "frame")
    for f in (os.listdir(out) if os.path.isdir(out) else []):  # another source's leftovers: the build takes one
        if f.endswith(".img.bz2") or f.endswith(".raucb") or f == "chunks":
            q = os.path.join(out, f)
            shutil.rmtree(q) if os.path.isdir(q) else os.remove(q)
    if src.get("frame_source", "recovery") == "ota":
        return frame_ota(src["steam_frame_ota"], dl, stage, rep, prog)
    return step_file("frame")(src["steam_frame"], dl, stage, rep, prog)


def ota_url(s, *parts):
    return s["base"] + s["buildid"] + "/" + "".join(parts)


def ota_files(s, dl):
    """The bundle's local path (fetched, pinned) and the chunk list: [{id, uncompressed_size, compressed_size}]."""
    name = "deckard-%s-%s" % (s["buildid"], s["version"])
    d = os.path.join(dl, "frame-ota", s["buildid"])
    raucb = os.path.join(d, name + ".raucb")
    fetch(ota_url(s, name, ".raucb"), raucb, s["raucb_sha256"])
    details = os.path.join(d, name + ".chunks_details.json")
    if not os.path.exists(details):
        fetch(ota_url(s, name, ".chunks_details.json"), details)
    with open(details) as f:
        return raucb, json.load(f)


def chunk_rel(cid):
    return os.path.join("chunks", cid[:4], cid + ".cacnk")


def fetch_chunk(url, dest, size, prog, tries=6):
    """One compressed chunk; its integrity (SHA-512/256 of the decompressed data = its id) is checked by the build."""
    if os.path.exists(dest) and os.path.getsize(dest) == size:
        prog.add(size)
        return
    os.makedirs(os.path.dirname(dest), exist_ok=True)
    tmp = dest + ".part"
    for t in range(tries):
        got = 0
        try:
            with urllib.request.urlopen(urllib.request.Request(url, headers=UA), timeout=60) as r, open(tmp, "wb") as f:
                for b in iter(lambda: r.read(1 << 18), b""):
                    f.write(b)
                    got += len(b)
            if got != size:
                raise OSError("%d bytes, expected %d" % (got, size))
            os.replace(tmp, dest)
            prog.add(size)
            return
        except (OSError, http.client.HTTPException):  # URLError and timeouts are OSErrors; IncompleteRead is not
            if t == tries - 1:
                raise
            time.sleep(1 + 2 * t)


def frame_ota(s, dl, stage, rep, prog, threads=16):
    raucb, details = ota_files(s, dl)
    details = list({c["id"]: c for c in details}.values())  # a chunk can be listed twice
    prog.total = sum(int(c["compressed_size"]) for c in details)
    log("Steam Frame %s (SteamVR %s, build %s): %d chunks, %.0f MB" % (s["version"], s["steamvr"], s["buildid"],
                                                                      len(details), prog.total / 1e6))
    out = os.path.join(stage, "frame")
    os.makedirs(out, exist_ok=True)
    place(raucb, os.path.join(out, os.path.basename(raucb)))
    base = os.path.join(dl, "frame-ota", "chunks")  # shared by all builds: a chunk's id is its content's hash

    def one(c):
        cid, size = c["id"], int(c["compressed_size"])
        if not re.fullmatch("[0-9a-f]{64}", cid):
            raise ValueError("bad chunk id %r" % cid)
        d = os.path.join(base, cid[:4], cid + ".cacnk")
        fetch_chunk(s["base"] + "chunks.castr/%s/%s.cacnk" % (cid[:4], cid), d, size, prog)
        place(d, os.path.join(out, chunk_rel(cid)))

    with ThreadPoolExecutor(threads) as pool:
        for _ in pool.map(one, details):
            pass
    rep["frame"] = {"source": "ota", "version": s["version"], "steamvr": s["steamvr"], "buildid": s["buildid"],
                    "raucb_sha256": s["raucb_sha256"], "rootfs_sha256": s["rootfs_sha256"], "chunks": len(details)}


def step_steam(src, dl, stage, rep, prog):
    text, plat, pkgs = steam_manifest(src)
    prog.total = sum(int(v["size"]) for v in pkgs.values())
    log("Steam client %s version %s: %d packages, %.0f MB" % (src["channel"], plat.get("version"), len(pkgs), prog.total / 1e6))
    pkgdir = os.path.join(stage, "steam", "package")
    os.makedirs(pkgdir, exist_ok=True)
    for name, p in sorted(pkgs.items()):
        z = os.path.join(dl, "steam", p["file"])
        fetch(src["cdn"] + p["file"], z, p["sha2"], prog, int(p["size"]))
        place(z, os.path.join(pkgdir, p["file"]))
    with open(os.path.join(pkgdir, src["channel"] + ".manifest"), "w", newline="\n") as f:
        f.write(text)
    rep["steam"] = {"channel": src["channel"], "version": plat.get("version"), "packages": len(pkgs)}


def step_prebuilt(src, dl, stage, rep, prog):
    out = os.path.join(stage, "prebuilt")
    os.makedirs(out, exist_ok=True)
    if LOCAL_PREBUILT:  # development: files built locally (tools/build-native.sh, tools/build-boot.sh)
        for f in src["files"]:
            place(os.path.join(LOCAL_PREBUILT, f), os.path.join(out, f))
            prog.add(os.path.getsize(os.path.join(out, f)))
        rep["prebuilt"] = {"local": LOCAL_PREBUILT}
        return
    man = json.loads(read_url(src["base"] + "manifest.json"))
    prog.total = sum(man["files"][f]["size"] for f in src["files"])
    for f in src["files"]:
        d = os.path.join(dl, "prebuilt", f)
        fetch(src["base"] + f, d, man["files"][f]["sha256"], prog, man["files"][f]["size"])
        place(d, os.path.join(out, f))
    rep["prebuilt"] = {"commit": man["commit"]}


def pacman_dbs(src):
    """{repo: {pkgname: desc dict}} from the repositories' .db files (tar.xz of name-version/desc)."""
    dbs = {}
    for repo in src["repos"]:
        url = src["server"].format(repo=repo) + repo + ".db"
        raw = read_url(url)
        pk = {}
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
                    pk[d["NAME"][0]] = d
        dbs[repo] = (raw, pk)
    return dbs


def pacman_closure(dbs, wanted):
    """Package names needed for `wanted`, with their dependencies. A dependency is the package of that name, else
    the first provider in repository order then name order, as pacman --noconfirm picks it."""
    names, provides = {}, {}
    for repo, (_, pk) in dbs.items():
        for n in sorted(pk):
            names.setdefault(n, (repo, pk[n]))
            for pv in pk[n].get("PROVIDES", []):
                provides.setdefault(re.split("[<>=]", pv)[0], (repo, pk[n]))
    out, todo = {}, list(wanted)
    while todo:
        dep = re.split("[<>=]", todo.pop())[0]
        hit = names.get(dep) or provides.get(dep)
        if not hit:
            sys.exit("Holo packages: nothing provides %s" % dep)
        repo, d = hit
        n = d["NAME"][0]
        if n not in out:
            out[n] = (repo, d)
            todo += d.get("DEPENDS", [])
    return out


def step_pkgs(src, dl, stage, rep, prog):
    lst = os.path.join(stage, "repo", src["list"])
    if not os.path.exists(lst):
        lst = os.path.join(HERE, "..", src["list"])
    wanted = [w for l in open(lst) for w in l.split("#")[0].split()]
    dbs = pacman_dbs(src)
    need = pacman_closure(dbs, wanted)
    prog.total = sum(int(d["CSIZE"][0]) for _, d in need.values())
    log("Holo packages: %d asked, %d with dependencies, %.0f MB" % (len(wanted), len(need), prog.total / 1e6))
    out = os.path.join(stage, "pkgs")
    os.makedirs(out, exist_ok=True)
    for repo, (raw, _) in dbs.items():
        with open(os.path.join(out, repo + ".db"), "wb") as f:
            f.write(raw)
    keep = set()
    for n, (repo, d) in sorted(need.items()):
        fn = d["FILENAME"][0]
        local = fn.replace(":", "%3A")  # epochs ("1:1.4.9"): no ':' in Windows file names; the build decodes it
        z = os.path.join(dl, "pkgs", local)
        fetch(src["server"].format(repo=repo) + fn.replace(":", "%3A"), z, d["SHA256SUM"][0], prog, int(d["CSIZE"][0]))
        place(z, os.path.join(out, local))
        keep.add(local)
    for f in os.listdir(out):  # packages of an older list
        if f.endswith(".pkg.tar.zst") or f.endswith(".pkg.tar.xz"):
            if f not in keep:
                os.remove(os.path.join(out, f))
    with open(os.path.join(out, "packages.txt"), "w", newline="\n") as f:
        f.write(" ".join(wanted) + "\n")
    rep["pkgs"] = {"asked": len(wanted), "installed": len(need)}


def step_meta(src, dl, stage, rep, prog):
    z = os.path.join(dl, os.path.basename(src["url"]))
    fetch(src["url"], z, src["sha256"], prog)
    with zipfile.ZipFile(z) as f:
        meta = f.read("META-INF/com/android/metadata").decode()
    post = dict(l.split("=", 1) for l in meta.splitlines() if "=" in l).get("post-build")
    if post != src["post_build"]:
        sys.exit("Meta OTA: build %s, expected %s" % (post, src["post_build"]))
    out = os.path.join(stage, "meta")
    os.makedirs(out, exist_ok=True)
    pe_path = os.path.join(stage, "repo", "tools", "payload_extract.py")
    if not os.path.exists(pe_path):
        pe_path = os.path.join(HERE, "..", "tools", "payload_extract.py")
    spec = importlib.util.spec_from_file_location("payload_extract", pe_path)
    pe = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(pe)
    argv = sys.argv
    try:
        sys.argv = ["payload_extract.py", z, out] + src["partitions"]
        pe.main()
    finally:
        sys.argv = argv
    rep["meta"] = {"build": post, "sha256": src["sha256"],
                   "images": {p: sha256(os.path.join(out, p + ".img")) for p in src["partitions"]}}


def load_tool(stage, name):
    """A module of this repository: the staged tree's when there is one, else the one next to this file."""
    for d in (os.path.join(stage, "repo", "installer"), os.path.join(stage, "repo", "tools"), HERE,
              os.path.join(HERE, "..", "tools")):
        p = os.path.join(d, name + ".py")
        if os.path.exists(p):
            spec = importlib.util.spec_from_file_location(name, p)
            m = importlib.util.module_from_spec(spec)
            spec.loader.exec_module(m)
            return m
    sys.exit("%s.py not found" % name)


def step_hands(src, dl, stage, rep, prog):
    """The Quest 2's tracking engine and hand models (v72): their partitions out of the OTA's payload, the files out of
    those (ext4, read in Python), the partition images deleted again."""
    z = os.path.join(dl, os.path.basename(src["url"]))
    fetch(src["url"], z, src["sha256"], prog)
    with zipfile.ZipFile(z) as f:
        meta = f.read("META-INF/com/android/metadata").decode()
    post = dict(l.split("=", 1) for l in meta.splitlines() if "=" in l).get("post-build")
    if post != src["post_build"]:
        sys.exit("Quest 2 OTA: build %s, expected %s" % (post, src["post_build"]))
    out = os.path.join(stage, "hands")
    tmp = os.path.join(stage, "hands-partitions")
    shutil.rmtree(out, ignore_errors=True)
    os.makedirs(tmp, exist_ok=True)
    pe, e4 = load_tool(stage, "payload_extract"), load_tool(stage, "ext4read")
    parts = sorted({f["partition"] for f in src["files"]})
    argv = sys.argv
    try:
        sys.argv = ["payload_extract.py", z, tmp] + parts
        pe.main()
    finally:
        sys.argv = argv
    files = {}
    try:
        for f in src["files"]:
            dest = os.path.join(out, *f["to"].split("/"))
            for rel, size in e4.Ext4(os.path.join(tmp, f["partition"] + ".img")).copy(f["path"], dest):
                p = dest if os.path.isfile(dest) else os.path.join(dest, *rel.split("/"))
                files[os.path.relpath(p, out).replace(os.sep, "/")] = sha256(p)
            if f.get("sha256") and files.get(f["to"]) != f["sha256"]:
                sys.exit("Quest 2 OTA: %s is %s, expected %s" % (f["to"], files.get(f["to"]), f["sha256"]))
    finally:
        shutil.rmtree(tmp, ignore_errors=True)
    if MOVE:
        os.remove(z)
    # the hand models converted for the Quest 1, over the OTA's
    mod = src.get("q1_models")
    if mod:
        mz = os.path.join(dl, os.path.basename(mod["url"]))
        fetch(mod["url"], mz, mod["sha256"], prog)
        n = 0
        with zipfile.ZipFile(mz) as f:
            for i in f.infolist():
                if i.is_dir() or not i.filename.startswith(mod["from"]):
                    continue
                rel = i.filename[len(mod["from"]):]
                if not any(rel == t or (t.endswith("/") and rel.startswith(t)) for t in mod["take"]):
                    continue
                to = mod["to"] + rel
                if ".." in to.split("/"):
                    sys.exit("hand models: bad path %s" % i.filename)
                p = os.path.join(out, *to.split("/"))
                os.makedirs(os.path.dirname(p), exist_ok=True)
                with f.open(i) as s, open(p, "wb") as d:
                    shutil.copyfileobj(s, d)
                files[to] = sha256(p)
                n += 1
        if MOVE:
            os.remove(mz)
        log("hands: %d models for the Quest 1 from %s" % (n, mod["url"]))
    with open(os.path.join(out, "manifest.json"), "w", newline="\n") as m:
        json.dump({"build": post, "files": files}, m, indent=1, sort_keys=True)
    log("hands: %d files from %s" % (len(files), post))
    rep["hands"] = {"build": post, "sha256": src["sha256"], "files": len(files)}


# name, function, sources.json key, download size estimate (bytes) or None (HEAD), staged bytes beyond the download
STEPS = [("repo", step_repo, "repo", 8 << 20, 16 << 20),
         ("prebuilt", step_prebuilt, "prebuilt", 80 << 20, 0),
         ("holo", step_file("holo"), "holo_rootfs", None, 0),
         ("pkgs", step_pkgs, "holo_packages", None, 0),
         ("steam", step_steam, "steam_client", None, 0),
         ("frame", step_frame, None, None, 0),
         ("meta", step_meta, "meta_ota", None, int(2.8 * GB)),
         ("hands", step_hands, "hands_v72", None, int(2.4 * GB))]  # (its two partitions, for a while)


def check_space(src, workdir, steps, dl):
    """Free space on the work folder's drive >= what is left to download + stage + the image, with a margin."""
    need = IMAGE_BYTES
    for name, _, key, est, staged in steps:
        s = src[key] if key else src
        if name == "frame":
            if src.get("frame_source", "recovery") == "ota":
                _, details = ota_files(src["steam_frame_ota"], dl)  # the bundle and the chunk list are fetched here
                base = os.path.join(dl, "frame-ota", "chunks")
                for c in details:
                    f = os.path.join(base, c["id"][:4], c["id"] + ".cacnk")
                    if not (os.path.exists(f) and os.path.getsize(f) == int(c["compressed_size"])):
                        need += int(c["compressed_size"])
                continue
            s = src["steam_frame"]
        if name == "steam":
            size = sum(int(v["size"]) for v in steam_manifest(s)[2].values())
        elif name == "pkgs":
            size = 600 << 20
        elif est is not None:
            size = est
        else:
            size = head_size(s["url"])
        d = os.path.join(dl, os.path.basename(s.get("url", "x")))
        if not os.path.exists(d):
            need += size
        need += staged
    need = int(need * MARGIN)
    os.makedirs(workdir, exist_ok=True)
    free = shutil.disk_usage(workdir).free
    event("space", need=need, free=free)
    log("disk space: %.1f GB needed (with margin), %.1f GB free" % (need / GB, free / GB))
    if free < need:
        sys.exit("not enough free space on the drive of %s: %.1f GB needed, %.1f GB free" % (workdir, need / GB, free / GB))


def main():
    ap = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    ap.add_argument("--workdir", default=os.path.join(tempfile.gettempdir(), "quest1-steamos"))
    ap.add_argument("--only", help="comma-separated steps: " + ",".join(s[0] for s in STEPS))
    ap.add_argument("--cleanup", action="store_true", help="delete the work folder and exit")
    ap.add_argument("--prebuilt", help="development: take our binaries from this local folder")
    ap.add_argument("--move", action="store_true", help="move downloads into stage/ (no cache kept in dl/)")
    ap.add_argument("--frame-source", choices=["recovery", "ota"], help="override sources.json frame_source")
    a = ap.parse_args()
    global LOCAL_PREBUILT, MOVE
    LOCAL_PREBUILT, MOVE = a.prebuilt, a.move
    if a.cleanup:
        shutil.rmtree(a.workdir, ignore_errors=True)
        log("removed", a.workdir)
        return
    src = json.load(open(os.path.join(HERE, "sources.json")))
    if a.frame_source:
        src["frame_source"] = a.frame_source
    dl, stage = os.path.join(a.workdir, "dl"), os.path.join(a.workdir, "stage")
    only = set(a.only.split(",")) if a.only else None
    steps = [s for s in STEPS if not only or s[0] in only]
    check_space(src, a.workdir, steps, dl)
    os.makedirs(stage, exist_ok=True)
    rp = os.path.join(stage, "report.json")
    rep = json.load(open(rp)) if os.path.exists(rp) else {}
    for name, fn, key, est, _ in steps:
        s = src[key] if key else src
        total = est or (head_size(s["url"]) if "url" in s else 0)
        if name == "frame" and src.get("frame_source", "recovery") == "recovery":
            total = head_size(src["steam_frame"]["url"])
        event("step", step=name, status="start")
        log("==", name)
        fn(s, dl, stage, rep, Progress(name, total))
        event("step", step=name, status="done")
        with open(rp, "w") as f:
            json.dump(rep, f, indent=2)
    log("done:", stage)


if __name__ == "__main__":
    main()
