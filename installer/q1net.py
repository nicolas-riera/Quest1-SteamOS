#!/usr/bin/env python3
"""Downloads for the installer and the updates (installer/update.py), standard library only.

Rule: nothing that was not checked is ever used. fetch() writes to <dest>.part and only gives the file its name once its
sha256 is the wanted one; Pieces (below) hands out a piece of a big remote file only after its own hash was checked.
Interrupted downloads go on where they stopped (HTTP ranges), within a run and in the next one."""
import collections, hashlib, http.client, json, os, queue, socket, struct, threading, time, urllib.error, urllib.request
from concurrent.futures import ThreadPoolExecutor
from urllib.parse import urlsplit

UA = {"User-Agent": "Quest1-SteamOS-installer"}
RETRIES, RETRY_WAIT = 5, 3


class Error(Exception):
    """Something the user is told as it is."""


class NoRoom(Error):
    pass


def log(*a):
    print(time.strftime("%H:%M:%S"), *a, flush=True)


def event(kind, **kw):
    print("@%s %s" % (kind, json.dumps(kw)), flush=True)


class Meter:
    """Bytes downloaded, for the log."""

    def __init__(self):
        self.n, self.lock = 0, threading.Lock()

    def add(self, n):
        with self.lock:
            self.n += n


METER = Meter()


class Progress:
    """@progress lines of the current step, at most twice a second."""

    def __init__(self, step, total=0):
        self.step, self.total, self.done, self.last = step, max(total, 1), 0, 0
        self.lock = threading.Lock()

    def add(self, n):
        with self.lock:
            self.done += n
            if time.monotonic() - self.last > 0.5 or self.done >= self.total:
                self.last = time.monotonic()
                event("progress", step=self.step, done=min(self.done, self.total), total=self.total)


def sha256_file(path):
    h = hashlib.sha256()
    with open(path, "rb") as f:
        for b in iter(lambda: f.read(1 << 20), b""):
            h.update(b)
    return h.hexdigest()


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


def retrying(what, fn):
    for attempt in range(1, RETRIES + 1):
        try:
            return fn()
        except (OSError, http.client.HTTPException) as e:  # URLError and timeouts are OSErrors, IncompleteRead is not
            if not transient(e) or attempt == RETRIES:
                raise Error("%s: %s: %s" % (what, type(e).__name__, e))
            log("retry", what, "(%s: %s)" % (type(e).__name__, e))
            time.sleep(RETRY_WAIT * attempt)


def read_url(url, sha256=None, timeout=60):
    """A small file in memory; with sha256, checked."""
    def get():
        with urllib.request.urlopen(urllib.request.Request(url, headers=UA), timeout=timeout) as r:
            return r.read()
    data = retrying(url.rsplit("/", 1)[-1], get)
    METER.add(len(data))
    if sha256 and hashlib.sha256(data).hexdigest() != sha256:
        raise Error("%s: sha256 %s, expected %s" % (url, hashlib.sha256(data).hexdigest(), sha256))
    return data


def landed(url):
    """Where a page's redirections end (GitHub's releases/latest: the last release's own address)."""
    def get():
        with urllib.request.urlopen(urllib.request.Request(url, headers=UA), timeout=60) as r:
            return r.geturl()
    return retrying(url.rsplit("/", 1)[-1], get)


def fetch(url, dest, sha256, size=None, prog=None):
    """url into dest, checked. dest already there with the right hash: nothing to do. What an earlier try left in
    dest.part is kept and the rest asked for with a range; a whole file with the wrong hash is downloaded once more from
    the start (the .part of a file that changed on the server), then refused."""
    if os.path.exists(dest) and sha256_file(dest) == sha256:
        if prog:
            prog.add(size or os.path.getsize(dest))
        return dest
    os.makedirs(os.path.dirname(dest) or ".", exist_ok=True)
    tmp = dest + ".part"
    for fresh in (False, True):
        if fresh and os.path.exists(tmp):
            os.remove(tmp)
        counted = [0]

        def get():
            have = os.path.getsize(tmp) if os.path.exists(tmp) else 0
            if size and have > size:
                os.remove(tmp)
                have = 0
            if prog and have > counted[0]:
                prog.add(have - counted[0])
                counted[0] = have
            if size and have == size:
                return
            h = dict(UA, **({"Range": "bytes=%d-" % have} if have else {}))
            try:
                r = urllib.request.urlopen(urllib.request.Request(url, headers=h), timeout=120)
            except urllib.error.HTTPError as e:
                if e.code == 416 and have:  # the whole file is there already (its size was not known)
                    return
                raise
            with r:
                want = r.headers.get("Content-Length")
                if have and r.status != 206:  # no ranges on this server: from the start
                    have = 0
                got = 0
                with open(tmp, "ab" if have else "wb") as f:
                    for b in iter(lambda: r.read(1 << 18), b""):
                        f.write(b)
                        got += len(b)
                        METER.add(len(b))
                        if prog and have + got > counted[0]:
                            prog.add(have + got - counted[0])
                            counted[0] = have + got
                if want and got < int(want):
                    raise OSError("the connection closed after %d of %s bytes" % (got, want))

        retrying(os.path.basename(dest), get)
        got = sha256_file(tmp)
        if got == sha256:
            os.replace(tmp, dest)
            return dest
        if prog:
            prog.add(-counted[0])
    os.remove(tmp)
    raise Error("%s: sha256 %s, expected %s" % (url, got, sha256))


class Remote:
    """Byte ranges of files on a server, over connections that stay open (one per thread): thousands of small reads."""

    def __init__(self):
        self.local, self.pid = threading.local(), os.getpid()

    def _conn(self, u):
        if self.pid != os.getpid():  # a worker (below): the connections are its parent's
            self.local, self.pid = threading.local(), os.getpid()
        c = getattr(self.local, "conns", None)
        if c is None:
            c = self.local.conns = {}
        key = (u.scheme, u.netloc)
        if key not in c:
            proxy = os.environ.get("%s_proxy" % u.scheme) if u.hostname not in ("127.0.0.1", "localhost") else None
            cls = http.client.HTTPSConnection if u.scheme == "https" else http.client.HTTPConnection
            if proxy:  # the micro Linux: through the PC (installer/agent.py)
                p = urlsplit(proxy)
                c[key] = cls(p.hostname, p.port, timeout=60)
                c[key].set_tunnel(u.hostname, u.port or (443 if u.scheme == "https" else 80))
            else:
                c[key] = cls(u.hostname, u.port, timeout=60)
        return c[key]

    def drop(self, u):
        c = getattr(self.local, "conns", {}).pop((u.scheme, u.netloc), None)
        if c:
            c.close()

    def get(self, url, off=None, n=None):
        """The file, or n bytes of it from off."""
        def once():
            u = urlsplit(url)
            h = dict(UA, **({"Range": "bytes=%d-%d" % (off, off + n - 1)} if n else {}))
            try:
                c = self._conn(u)
                c.request("GET", u.path + ("?" + u.query if u.query else ""), headers=h)
                r = c.getresponse()
                data = r.read()
                status = r.status
            except (OSError, http.client.HTTPException):
                self.drop(u)
                raise
            if status in (301, 302, 303, 307, 308):  # urllib follows it
                with urllib.request.urlopen(urllib.request.Request(url, headers=h), timeout=60) as r:
                    status, data = r.status, r.read()
            if status == 200 and n:
                raise Error("%s: this server does not send parts of a file" % u.netloc)
            if status not in (200, 206):
                self.drop(u)
                raise urllib.error.HTTPError(url, status, "HTTP %d" % status, None, None)
            METER.add(len(data))
            if n and len(data) != n:
                raise OSError("%d bytes of %d" % (len(data), n))
            return data
        return retrying(url.rsplit("/", 1)[-1], once)


class Workers:
    """load(i) run in n processes instead of this one's threads. A piece costs far more Python (a request, its headers, two layers
    of checks) than network: 36000 pieces of the Frame's image came at 0.9 MB/s on the headset (2026-12-23, 638 s of a
    20 minute install), its other seven cores idle, because threads of one Python run one at a time.

    Made before any thread starts one (a fork takes the calling thread only, and the locks as they are)."""

    def __init__(self, load, n):
        self.free, self.socks, self.pids = queue.Queue(), [], []
        for _ in range(n):
            ours, its = socket.socketpair()
            pid = os.fork()
            if not pid:
                try:
                    ours.close()
                    for s in self.socks:  # or the end of this process would not be seen by the others
                        s.close()
                    self._serve(its, load)
                finally:
                    os._exit(0)
            its.close()
            self.socks.append(ours)
            self.pids.append(pid)
            self.free.put(ours)

    @staticmethod
    def _read(s, n):
        b, at = bytearray(n), 0
        while at < n:
            got = s.recv_into(memoryview(b)[at:])
            if not got:
                raise EOFError
            at += got
        return bytes(b)

    def _serve(self, s, load):
        while True:
            try:
                i, = struct.unpack("<Q", self._read(s, 8))
            except (EOFError, OSError):
                return
            before = METER.n
            try:
                data = load(i)
                kind = 1 if data is None else 0
            except Exception as e:
                kind, data = 2, str(e).encode()
            data = data or b""
            s.sendall(struct.pack("<BQQ", kind, len(data), METER.n - before) + data)

    def __call__(self, i):
        s = self.free.get()
        try:
            s.sendall(struct.pack("<Q", i))
            kind, n, came = struct.unpack("<BQQ", self._read(s, 17))
            data = self._read(s, n)
        except (EOFError, OSError):
            raise Error("a download process ended (not enough memory?)") from None
        finally:
            self.free.put(s)
        METER.add(came)
        if kind == 2:
            raise Error(data.decode(errors="replace"))
        return None if kind else data

    def close(self):
        for s in self.socks:
            s.close()
        for p in self.pids:
            os.waitpid(p, 0)
        self.socks, self.pids = [], []


class Pieces:
    """A big file (a disk image) made of pieces that are downloaded, checked and unpacked one by one, as they are read.
    Only the pieces a read needs are ever fetched, and nothing goes to the disk: the Frame's 10 GiB rootfs and Meta's
    2 GB system partition used to be rebuilt whole next to the system being installed.

    ends: the offset where each piece ends; load(i): piece i's bytes, checked, or None for zeros. procs: that many processes do it."""

    def __init__(self, ends, load, threads=8, ahead=24, cache=32, procs=0):
        import bisect
        self.workers = Workers(load, procs) if procs and hasattr(os, "fork") else None
        if self.workers:
            load, threads = self.workers, procs
        self.bisect = bisect.bisect_right
        self.ends, self.load, self.ahead, self.cap = ends, load, ahead, cache
        self.size = ends[-1] if ends else 0
        self.order, self.pos = [], 0
        self.cache, self.running = collections.OrderedDict(), {}
        self.pool = ThreadPoolExecutor(threads)

    def close(self):
        self.pool.shutdown(wait=True, cancel_futures=True)
        if self.workers:
            self.workers.close()

    def start(self, i):
        return self.ends[i - 1] if i else 0

    def index(self, off):
        return self.bisect(self.ends, off)

    def plan(self, ranges):
        """The reads to come, [(offset, length)] in their order: their pieces are fetched ahead of them."""
        order = []
        for off, n in ranges:
            for i in range(self.index(off), self.index(off + n - 1) + 1 if n else 0):
                if not order or order[-1] != i:
                    order.append(i)
        self.order, self.pos = order, 0
        self._ahead()
        return len(set(order))

    def _ahead(self):
        for i in self.order[self.pos:self.pos + self.ahead]:
            if i not in self.cache and i not in self.running:
                self.running[i] = self.pool.submit(self.load, i)

    def piece(self, i):
        if i in self.cache:
            self.cache.move_to_end(i)
            return self.cache[i]
        f = self.running.pop(i, None)
        data = f.result() if f else self.load(i)
        self.cache[i] = data
        while len(self.cache) > self.cap:
            self.cache.popitem(last=False)
        # the plan's cursor moves to this piece when it is one of the next ones
        for k in range(self.pos, min(self.pos + 4 * self.ahead, len(self.order))):
            if self.order[k] == i:
                self.pos = k + 1
                self._ahead()
                break
        return data

    def read_at(self, off, n):
        out = []
        while n:
            if off >= self.size:
                raise Error("read past the end of the image (%d)" % off)
            i = self.index(off)
            a, e = off - self.start(i), min(n, self.ends[i] - off)
            data = self.piece(i)
            out.append(bytes(e) if data is None else data[a:a + e])
            off += e
            n -= e
        return out[0] if len(out) == 1 else b"".join(out)


class FileReader:
    """The same reads from a local image file."""

    def __init__(self, path):
        self.f = open(path, "rb")

    def read_at(self, off, n):
        self.f.seek(off)
        return self.f.read(n)

    def plan(self, ranges):
        pass

    def close(self):
        self.f.close()
