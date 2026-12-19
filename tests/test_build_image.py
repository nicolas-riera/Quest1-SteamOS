"""installer/build_image.py: the Android sparse image the installer flashes, and the GPT lookup."""
import os
import struct

import pytest

import build_image

BLK = 4096

# sparse_plan finds the data of a raw image with SEEK_DATA / SEEK_HOLE: not on Windows, and a filesystem that keeps no
# holes (FAT, some network and container mounts) reports the whole file as data. The round trip holds either way;
# what depends on the holes is skipped there.
needs_seek_data = pytest.mark.skipif(not hasattr(os, "SEEK_DATA"), reason="no SEEK_DATA on this OS")


def keeps_holes(tmp_path):
    probe = tmp_path / "probe"
    with open(probe, "wb") as f:
        f.truncate(64 * BLK)
        f.seek(63 * BLK)
        f.write(b"x")
    return sum(n for _, n in build_image.data_extents(str(probe))) < 32 * BLK


def unsparse(data):
    """Decode an Android sparse image (RAW and DONT_CARE chunks) back to its raw bytes."""
    magic, major, minor, hdr, chdr, blk, nblk, nchunks, _ = struct.unpack_from("<IHHHHIIII", data, 0)
    assert (magic, major, hdr, chdr) == (0xED26FF3A, 1, 28, 12)
    out, pos = bytearray(), hdr
    for _ in range(nchunks):
        kind, _, n, total = struct.unpack_from("<HHII", data, pos)
        pos += chdr
        if kind == 0xCAC1:
            assert total == chdr + n * blk
            out += data[pos:pos + n * blk]
            pos += n * blk
        else:
            assert (kind, total) == (0xCAC3, chdr)
            out += bytes(n * blk)
    assert pos == len(data) and len(out) == nblk * blk
    return bytes(out)


def make_raw(path, size, writes):
    with open(path, "wb") as f:
        f.truncate(size)
        for off, b in writes:
            f.seek(off)
            f.write(b)


def sparse_of(raw, chunk=64 << 20):
    chunks, length, data = build_image.sparse_plan(raw, chunk=chunk)
    parts = []
    build_image.sparse_stream(raw, chunks, parts.append)
    img = b"".join(parts)
    assert len(img) == length
    return chunks, img, data


@needs_seek_data
def test_sparse_round_trip(tmp_path):
    raw = tmp_path / "raw.img"
    writes = [(0, b"head"), (5 * BLK + 100, b"x" * 9000), (40 * BLK - 3, b"end")]
    make_raw(raw, 40 * BLK, writes)
    chunks, img, data = sparse_of(str(raw))
    assert unsparse(img) == raw.read_bytes()
    assert data == sum(e - s for k, s, e in chunks if k == "raw")
    if keeps_holes(tmp_path):
        assert any(k == "skip" for k, _, _ in chunks)


@needs_seek_data
def test_sparse_empty_file_is_one_skip(tmp_path):
    if not keeps_holes(tmp_path):
        pytest.skip("this filesystem keeps no holes")
    raw = tmp_path / "raw.img"
    make_raw(raw, 8 * BLK, [])
    chunks, img, data = sparse_of(str(raw))
    assert data == 0 and [k for k, _, _ in chunks] == ["skip"]
    assert unsparse(img) == bytes(8 * BLK)


@needs_seek_data
def test_sparse_splits_big_regions(tmp_path):
    raw = tmp_path / "raw.img"
    make_raw(raw, 16 * BLK, [(0, b"\1" * (16 * BLK))])
    chunks, img, _ = sparse_of(str(raw), chunk=4 * BLK)
    assert [k for k, _, _ in chunks] == ["raw"] * 4
    assert unsparse(img) == raw.read_bytes()


def gpt(parts):
    """A minimal GPT head (protective sector, header at LBA 1, entries at LBA 2) with (name, first, last) entries."""
    head = bytearray(512 * 34)
    head[512:520] = b"EFI PART"
    struct.pack_into("<QII", head, 512 + 72, 2, len(parts), 128)
    for i, (name, first, last) in enumerate(parts):
        e = 1024 + i * 128
        struct.pack_into("<QQ", head, e + 32, first, last)
        n = name.encode("utf-16le")
        head[e + 56:e + 56 + len(n)] = n
    return bytes(head)


def test_gpt_find():
    head = gpt([("boot_a", 100, 199), ("userdata", 1000, 4999)])
    assert build_image.gpt_find(head, "userdata") == (1000 * 512, 5000 * 512)
    assert build_image.gpt_find(head, "boot_a") == (100 * 512, 200 * 512)


def test_device_scripts_find_their_files_in_the_image():
    """Every repository folder a device/ script reaches through "../" (holo-qam.sh: ../src/q1qam) is one the image
    build copies next to device/: the full-image build stopped at holo-qam.sh when src/ was not copied (2026-12-18)."""
    import re
    root = os.path.join(os.path.dirname(__file__), "..")
    used = set()
    for name in os.listdir(os.path.join(root, "device")):
        if name.endswith(".sh"):
            with open(os.path.join(root, "device", name), encoding="utf-8") as f:
                for line in f:
                    if line.lstrip().startswith("#"):
                        continue
                    used.update(re.findall(r'(?:\$D|\$\(dirname "\$0"\)|\$\{D\})/\.\./([A-Za-z0-9_-]+)(?=[/"\s]|$)', line))
    assert used, "the pattern no longer finds the device scripts' references"
    missing = sorted(used - set(build_image.IMAGE_REPO_DIRS))
    assert not missing, "device scripts read %s, which the image build does not copy" % missing
