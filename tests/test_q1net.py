"""installer/q1net.py: downloads that go on where they stopped, are tried again, and never give out unchecked data."""
import hashlib
import os
import socket
import threading

import pytest

import q1net
from httprange import Server

DATA = bytes(range(256)) * 2000


def sha(b):
    return hashlib.sha256(b).hexdigest()


@pytest.fixture(autouse=True)
def no_wait(monkeypatch):
    monkeypatch.setattr(q1net, "RETRY_WAIT", 0)


def test_a_cut_download_goes_on_where_it_stopped(tmp_path):
    with Server({"/f": DATA}) as s:
        s.cut["/f"] = [300000, 100000]
        prog = q1net.Progress("pkgs", len(DATA))
        q1net.fetch(s.url + "/f", str(tmp_path / "f"), sha(DATA), len(DATA), prog)
        assert (tmp_path / "f").read_bytes() == DATA
        assert prog.done == len(DATA)  # nothing is counted twice
        assert [r for _, r in s.log] == [None, "bytes=300000-", "bytes=400000-"]


def test_the_next_run_goes_on_too_and_a_finished_file_is_not_asked_for(tmp_path):
    (tmp_path / "f.part").write_bytes(DATA[:1000])
    with Server({"/f": DATA}) as s:
        q1net.fetch(s.url + "/f", str(tmp_path / "f"), sha(DATA), len(DATA))
        q1net.fetch(s.url + "/f", str(tmp_path / "f"), sha(DATA), len(DATA))
        assert s.log == [("/f", "bytes=1000-")]
        assert not (tmp_path / "f.part").exists()


def test_a_wrong_part_is_downloaded_again_from_the_start(tmp_path):
    (tmp_path / "f.part").write_bytes(b"\0" * 1000)
    with Server({"/f": DATA}) as s:
        q1net.fetch(s.url + "/f", str(tmp_path / "f"), sha(DATA), len(DATA))
        assert (tmp_path / "f").read_bytes() == DATA and s.log[-1] == ("/f", None)


def test_a_server_without_ranges(tmp_path):
    (tmp_path / "f.part").write_bytes(DATA[:1000])
    with Server({"/f": DATA}, ranges=False) as s:
        q1net.fetch(s.url + "/f", str(tmp_path / "f"), sha(DATA))
        assert (tmp_path / "f").read_bytes() == DATA


def test_wrong_data_never_gets_the_files_name(tmp_path):
    with Server({"/f": DATA}) as s:
        with pytest.raises(q1net.Error, match="sha256"):
            q1net.fetch(s.url + "/f", str(tmp_path / "f"), sha(b"other"), len(DATA))
        assert os.listdir(tmp_path) == []
        with pytest.raises(q1net.Error, match="sha256"):
            q1net.read_url(s.url + "/f", sha(b"other"))


def test_a_404_is_not_tried_again(tmp_path):
    with Server({}) as s:
        with pytest.raises(q1net.Error, match="404"):
            q1net.fetch(s.url + "/f", str(tmp_path / "f"), sha(b""))
        assert len(s.log) == 1


def test_a_file_that_was_replaced_is_told_from_a_failure(tmp_path, monkeypatch):
    """What update.py settled() waits for: no such file, or another one. Not a server or a network that fails."""
    monkeypatch.setattr(q1net, "RETRIES", 1)
    monkeypatch.setattr(q1net, "SILENCES", 1)
    with Server({"/f": DATA}) as s:
        for ask in (lambda: q1net.read_url(s.url + "/gone"), lambda: q1net.fetch(s.url + "/gone", str(tmp_path / "g"), "x"),
                    lambda: q1net.fetch(s.url + "/f", str(tmp_path / "f"), sha(b"other"), len(DATA))):
            with pytest.raises(q1net.Replaced):
                ask()
        s.cut["/f"] = [10]
        with pytest.raises(q1net.Error) as e:
            q1net.fetch(s.url + "/f", str(tmp_path / "f"), sha(DATA), len(DATA))
        assert not isinstance(e.value, q1net.Replaced)


def test_redirect_with_a_body_never_sent(monkeypatch):
    """A 302 that announces a body and closes the connection without it (a package mirror, 2026-12-21) is followed."""
    srv = socket.socket()
    srv.bind(("127.0.0.1", 0))
    srv.listen(4)
    port = srv.getsockname()[1]

    def serve():
        for _ in range(2):
            c, _a = srv.accept()
            req = b""
            while b"\r\n\r\n" not in req:
                req += c.recv(4096)
            if req.startswith(b"GET /a "):
                c.sendall(b"HTTP/1.1 302 Found\r\nLocation: http://127.0.0.1:%d/b\r\nContent-Length: 164\r\n"
                          b"Connection: close\r\n\r\n" % port)
            else:
                c.sendall(b"HTTP/1.1 200 OK\r\nContent-Length: 2\r\nConnection: close\r\n\r\nok")
            c.close()

    threading.Thread(target=serve, daemon=True).start()
    monkeypatch.setattr(q1net, "RETRIES", 1)
    try:
        assert q1net.read_url("http://127.0.0.1:%d/a" % port, timeout=10) == b"ok"
    finally:
        srv.close()


def test_remote_ranges_are_tried_again():
    with Server({"/f": DATA}) as s:
        s.cut["/f"] = [10]
        assert q1net.Remote().get(s.url + "/f", 5000, 1000) == DATA[5000:6000]
        assert len(s.log) == 2


def test_remote_refuses_a_server_that_sends_everything():
    with Server({"/f": DATA}, ranges=False) as s:
        with pytest.raises(q1net.Error, match="does not send parts"):
            q1net.Remote().get(s.url + "/f", 5000, 1000)


def test_pieces_are_loaded_once_and_only_when_needed():
    loads, lock = [], threading.Lock()
    size = 1000

    def load(i):
        with lock:
            loads.append(i)
        return None if i == 3 else bytes([i]) * size
    p = q1net.Pieces([size * (i + 1) for i in range(50)], load, threads=4, ahead=4, cache=6)
    want = b"".join(bytes([0 if i == 3 else i]) * size for i in range(50))
    ranges = [(100, 50), (900, 2200), (20000, 5000), (25000, 1000)]
    p.plan(ranges)
    for off, n in ranges:
        assert p.read_at(off, n) == want[off:off + n]
    assert sorted(loads) == [0, 1, 2, 3, 20, 21, 22, 23, 24, 25]
    with pytest.raises(q1net.Error):
        p.read_at(size * 50 - 10, 20)
    p.close()


def test_a_piece_that_does_not_check_stops_the_read():
    def load(i):
        raise q1net.Error("chunk is corrupt")
    p = q1net.Pieces([10, 20], load)
    p.plan([(0, 20)])
    with pytest.raises(q1net.Error, match="corrupt"):
        p.read_at(0, 5)
    p.close()


def test_the_next_address_when_one_has_no_such_file(tmp_path):
    """The hand models' two hosts (sources.json): one that is gone, or that answers a page of its own instead of the file."""
    page = b"<html>too many downloads</html>"
    with Server({"/f": DATA, "/page": page}) as s:
        for first in ("/gone", "/page"):
            f = tmp_path / first[1:]
            q1net.fetch_any([s.url + first, s.url + "/f"], str(f), sha(DATA))
            assert f.read_bytes() == DATA
        with pytest.raises(q1net.Error, match="sha256"):
            q1net.fetch_any([s.url + "/gone", s.url + "/page"], str(tmp_path / "no"), sha(DATA))
