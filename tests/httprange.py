"""A small web server for the download tests: files in memory, byte ranges, and faults on demand."""
import http.server
import threading

class Server:
    """files: {path: bytes}. cut: {path: [bytes to send before closing, ...]}, one per request. log: (path, Range).
    before: called with a request's path before it is answered (files may be changed there)."""

    def __init__(self, files, ranges=True):
        self.files, self.ranges, self.cut, self.log, self.before = files, ranges, {}, [], lambda path: None
        outer = self

        class H(http.server.BaseHTTPRequestHandler):
            protocol_version = "HTTP/1.1"

            def log_message(self, *a):
                pass

            def do_GET(self):
                r = self.headers.get("Range")
                path = self.path
                outer.log.append((path, r))
                outer.before(path)
                data = outer.files.get(path)
                if data is None:
                    self.send_response(404)
                    self.send_header("Content-Length", "0")
                    self.end_headers()
                    return
                status = 200
                if r and outer.ranges:
                    a, b = r.split("=")[1].split("-")
                    if int(a) >= len(data):
                        self.send_response(416)
                        self.send_header("Content-Length", "0")
                        self.end_headers()
                        return
                    data, status = data[int(a):int(b) + 1 if b else None], 206
                self.send_response(status)
                self.send_header("Content-Length", str(len(data)))
                self.end_headers()
                cuts = outer.cut.get(path)
                if cuts:
                    self.wfile.write(data[:cuts.pop(0)])
                    self.wfile.flush()
                    self.close_connection = True
                    return
                self.wfile.write(data)
        self.srv = http.server.ThreadingHTTPServer(("127.0.0.1", 0), H)
        self.srv.daemon_threads = True
        threading.Thread(target=self.srv.serve_forever, daemon=True).start()
        self.url = "http://127.0.0.1:%d" % self.srv.server_port

    def __enter__(self):
        return self

    def __exit__(self, *a):
        self.srv.shutdown()
        self.srv.server_close()
