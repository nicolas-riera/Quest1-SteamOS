"""installer/prepare.py: the parser of Valve's KeyValues text (the Steam client's manifest), and downloads that retry."""
import prepare


def test_vdf_nested():
    text = '"win" { "version" "123" "pkg" { "file" "a.zip" "size" "10" } "empty" { } }'
    assert prepare.vdf(text) == {"win": {"version": "123", "pkg": {"file": "a.zip", "size": "10"}, "empty": {}}}


def test_vdf_escaped_quotes():
    assert prepare.vdf(r'"k" "a \"b\" c"') == {"k": r'a \"b\" c'}


class _Body:
    """A urlopen() answer that gives `chunks`, then raises `fail` if set."""

    def __init__(self, chunks, fail=None):
        self.chunks, self.fail = list(chunks), fail

    def read(self, n=-1):
        if self.chunks:
            return self.chunks.pop(0)
        if self.fail:
            raise self.fail
        return b""

    def __enter__(self):
        return self

    def __exit__(self, *a):
        return False


def test_fetch_retries_a_cut_download(tmp_path, monkeypatch):
    import hashlib, http.client
    answers = [_Body([b"abc"], http.client.IncompleteRead(b"", 164)), _Body([b"abc", b"def"])]
    monkeypatch.setattr(prepare.urllib.request, "urlopen", lambda *a, **k: answers.pop(0))
    monkeypatch.setattr(prepare, "RETRY_WAIT", 0)
    prog = prepare.Progress("pkgs", 6)
    want = hashlib.sha256(b"abcdef").hexdigest()
    assert prepare.fetch("http://x/f", str(tmp_path / "f"), want, prog) == want
    assert (tmp_path / "f").read_bytes() == b"abcdef"
    assert prog.done == 6  # the cut attempt's 3 bytes are not counted twice


def test_fetch_does_not_retry_a_404(tmp_path, monkeypatch):
    import pytest, urllib.error
    calls = []

    def urlopen(*a, **k):
        calls.append(1)
        raise urllib.error.HTTPError("http://x/f", 404, "Not Found", {}, None)
    monkeypatch.setattr(prepare.urllib.request, "urlopen", urlopen)
    with pytest.raises(urllib.error.HTTPError):
        prepare.fetch("http://x/f", str(tmp_path / "f"))
    assert len(calls) == 1


def test_read_url_retries(monkeypatch):
    import http.client
    answers = [_Body([], http.client.IncompleteRead(b"", 10)), _Body([b"{}"])]
    monkeypatch.setattr(prepare.urllib.request, "urlopen", lambda *a, **k: answers.pop(0))
    monkeypatch.setattr(prepare, "RETRY_WAIT", 0)
    assert prepare.read_url("http://x/manifest.json") == b"{}"


def test_redirect_with_a_body_never_sent(monkeypatch):
    """A 302 that announces a body and closes the connection without it (a package mirror, 2026-12-21) is followed."""
    import socket, threading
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
    monkeypatch.setattr(prepare, "RETRIES", 1)
    try:
        assert prepare.read_url("http://127.0.0.1:%d/a" % port, timeout=10) == b"ok"
    finally:
        srv.close()
