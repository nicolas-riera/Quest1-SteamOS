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


@pytest.mark.skipif(not hasattr(os, "fork"), reason="needs fork")
def test_pieces_loaded_by_processes_of_their_own():
    """The same bytes, zeros and errors as with threads; each process has its own connections, and what it downloads is counted here."""
    size, n = 7001, 60
    parts = [hashlib.sha256(b"%d" % i).digest() * 300 for i in range(n)]
    parts = [p[:size] for p in parts]
    with Server({"/f": b"".join(parts)}) as s:
        net = q1net.Remote()
        net.get(s.url + "/f", 0, 10)  # a connection of the parent's, which the workers must not use

        def load(i):
            if i == 5:
                return None
            if i == 50:
                raise q1net.Error("chunk 50 is corrupt")
            return net.get(s.url + "/f", i * size, size)
        before = q1net.METER.n
        p = q1net.Pieces([size * (i + 1) for i in range(n)], load, ahead=12, cache=20, procs=4)
        want = b"".join(bytes(size) if i == 5 else parts[i] for i in range(50))
        p.plan([(0, size * 50)])
        assert b"".join(p.read_at(o, 5000) for o in range(0, 350000, 5000)) == want[:350000]
        assert q1net.METER.n - before >= 48 * size
        with pytest.raises(q1net.Error, match="chunk 50 is corrupt"):
            p.read_at(size * 50, 10)
        pids = list(p.workers.pids)
        p.close()
        for pid in pids:
            with pytest.raises(OSError):
                os.kill(pid, 0)


@pytest.mark.skipif(not hasattr(os, "fork"), reason="needs fork")
def test_a_worker_that_dies_is_an_error_not_a_wait():
    p = q1net.Pieces([10, 20], lambda i: os._exit(1), procs=1)
    with pytest.raises(q1net.Error, match="process ended"):
        p.read_at(0, 5)
    p.close()
