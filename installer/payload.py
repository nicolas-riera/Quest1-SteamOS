"""The partitions of a full Android OTA (an A/B payload.bin stored in a zip), read from its server: a part of the
partition is downloaded when it is read. Used for Meta's Quest 1 OTA (system, modem) and Quest 2 OTA (hand tracking),
0.8 and 1.1 GB, of which the system takes about half and 7 %.

What is trusted: sources.json pins the sha256 of the payload's metadata (its header and manifest). The manifest holds
the sha256 of each operation's data, checked before the data is unpacked."""
import bz2, hashlib, lzma, struct

from q1net import Error, Pieces

# InstallOperation.Type
REPLACE, REPLACE_BZ, ZERO, DISCARD, REPLACE_XZ = 0, 1, 6, 7, 8


def varint(b, i):
    r = s = 0
    while True:
        c = b[i]
        i += 1
        r |= (c & 0x7F) << s
        s += 7
        if c < 0x80:
            return r, i


def pb(b):
    """Decode a protobuf message into {field: [values]} (bytes for len-delimited)."""
    out, i = {}, 0
    while i < len(b):
        key, i = varint(b, i)
        f, wt = key >> 3, key & 7
        if wt == 0:
            v, i = varint(b, i)
        elif wt == 1:
            v = struct.unpack_from("<Q", b, i)[0]
            i += 8
        elif wt == 2:
            n, i = varint(b, i)
            v = b[i:i + n]
            i += n
        elif wt == 5:
            v = struct.unpack_from("<I", b, i)[0]
            i += 4
        else:
            raise Error("payload: wire type %d" % wt)
        out.setdefault(f, []).append(v)
    return out


def find_member(read, size, name):
    """(offset, length) of a stored member of a zip, from its central directory. read(offset, length)."""
    tail = read(max(0, size - 65557), min(size, 65557))
    e = tail.rfind(b"PK\5\6")
    if e < 0:
        raise Error("payload: not a zip")
    n, dlen, doff = struct.unpack_from("<HII", tail, e + 10)
    d, p = read(doff, dlen), 0
    for _ in range(n):
        if d[p:p + 4] != b"PK\1\2":
            raise Error("payload: bad zip directory")
        method, csize, usize, nlen, xlen, clen, off = struct.unpack_from("<10xH8xIIHHH8xI", d, p)
        if d[p + 46:p + 46 + nlen] == name.encode():
            if method:
                raise Error("payload: %s is compressed" % name)
            h = read(off, 30)
            return off + 30 + sum(struct.unpack_from("<HH", h, 26)), csize
        p += 46 + nlen + xlen + clen
    raise Error("payload: no %s in the zip" % name)


class Payload:
    """src: sources.json's entry ("url", "size", "payload_sha256": of the metadata)."""

    def __init__(self, src, net):
        self.url, self.net = src["url"], net
        base, _ = find_member(self.get, src["size"], "payload.bin")
        head = self.get(base, 24)
        magic, ver, msize = struct.unpack(">4sQQ", head[:20])
        if magic != b"CrAU" or ver != 2 or msize > 64 << 20:
            raise Error("%s: not a version 2 payload" % self.url)
        sig, = struct.unpack(">I", head[20:])
        meta = self.get(base, 24 + msize)
        self.metadata_sha256 = hashlib.sha256(meta).hexdigest()
        if src["payload_sha256"] and self.metadata_sha256 != src["payload_sha256"]:
            raise Error("%s: the payload's metadata is %s, expected %s" % (self.url, self.metadata_sha256,
                                                                        src["payload_sha256"]))
        man = pb(meta[24:])
        self.bs = man.get(3, [4096])[0]
        self.data = base + 24 + msize + sig
        self.parts = {}
        for p in man.get(13, []):
            part = pb(p)
            info = pb(part[7][0])
            self.parts[part[1][0].decode()] = (info[1][0], info[2][0].hex(), [pb(o) for o in part.get(8, [])])

    def get(self, off, n):
        return self.net.get(self.url, off, n)

    def partition(self, name, threads=6, ahead=12, cache=24):
        """(a reader of the partition, its size, its sha256)"""
        size, sha, ops = self.parts[name]
        runs = []  # (start, end, operation or None, offset in what it unpacks to)
        for op in ops:
            t = op[1][0]
            if t not in (REPLACE, REPLACE_BZ, REPLACE_XZ, ZERO, DISCARD):
                raise Error("%s: operation %d (not a full OTA)" % (name, t))
            pos = 0
            for x in op.get(6, []):
                x = pb(x)
                a, n = x.get(1, [0])[0] * self.bs, x[2][0] * self.bs
                runs.append((a, a + n, None if t in (ZERO, DISCARD) else op, pos))
                pos += n
        runs.sort(key=lambda r: r[0])
        ends, full = [], []
        for a, e, op, pos in runs:
            if a != (ends[-1] if ends else 0):  # blocks no operation writes: zeros
                if a < (ends[-1] if ends else 0):
                    raise Error("%s: operations overlap" % name)
                ends.append(a)
                full.append(None)
            ends.append(e)
            full.append((op, pos, e - a))

        def load(i):
            if full[i] is None or full[i][0] is None:
                return None
            op, pos, n = full[i]
            for last in (False, True):
                raw = self.get(self.data + op.get(2, [0])[0], op[3][0])
                if hashlib.sha256(raw).digest() == op[8][0]:
                    break
                if last:
                    raise Error("%s: a part of the OTA is corrupt" % name)
            t = op[1][0]
            d = bz2.decompress(raw) if t == REPLACE_BZ else lzma.decompress(raw) if t == REPLACE_XZ else raw
            if len(d) < pos + n:
                d += bytes(pos + n - len(d))
            return d[pos:pos + n]
        return Pieces(ends, load, threads=threads, ahead=ahead, cache=cache), size, sha
