#!/usr/bin/env python3
"""Tiny Telegram Bot API relay for the Mac when the keychain cannot reach api.telegram.org directly
(the Mac's VPN can). Pip talks plain HTTP to this Mac on the home LAN; the relay makes the HTTPS call.

    python3 tools/tg_relay.py [port]

Only /bot... and /file/bot... paths are forwarded. The bot token is passed through as in the normal URL.
"""
import http.server
import socketserver
import sys
import urllib.request
import urllib.error

UPSTREAM = "https://api.telegram.org"
MAX_BODY = 4 * 1024 * 1024


class Handler(http.server.BaseHTTPRequestHandler):
    protocol_version = "HTTP/1.1"

    def log_message(self, fmt, *args):
        sys.stderr.write("tg_relay: %s\n" % (fmt % args))

    def _ok_path(self, path):
        return path.startswith("/bot") or path.startswith("/file/bot")

    def _forward(self, method):
        if not self._ok_path(self.path):
            self.send_error(404)
            return
        length = int(self.headers.get("Content-Length") or 0)
        body = self.rfile.read(length) if length > 0 else None
        if length > MAX_BODY:
            self.send_error(413)
            return
        req = urllib.request.Request(UPSTREAM + self.path, data=body, method=method)
        ct = self.headers.get("Content-Type")
        if ct:
            req.add_header("Content-Type", ct)
        try:
            with urllib.request.urlopen(req, timeout=45) as r:
                data = r.read()
                self.send_response(r.status)
                self.send_header("Content-Type", r.headers.get("Content-Type", "application/json"))
                self.send_header("Content-Length", str(len(data)))
                self.end_headers()
                self.wfile.write(data)
        except urllib.error.HTTPError as e:
            data = e.read()
            self.send_response(e.code)
            self.send_header("Content-Type", e.headers.get("Content-Type", "application/json"))
            self.send_header("Content-Length", str(len(data)))
            self.end_headers()
            self.wfile.write(data)
        except Exception as e:  # network/VPN down: tell Pip like Telegram would
            data = ('{"ok":false,"description":"relay: %s"}' % str(e).replace('"', "'")).encode()
            self.send_response(502)
            self.send_header("Content-Type", "application/json")
            self.send_header("Content-Length", str(len(data)))
            self.end_headers()
            self.wfile.write(data)

    def do_GET(self):
        self._forward("GET")

    def do_POST(self):
        self._forward("POST")


class Server(socketserver.ThreadingMixIn, http.server.HTTPServer):
    daemon_threads = True


if __name__ == "__main__":
    port = int(sys.argv[1]) if len(sys.argv) > 1 else 8765
    with Server(("0.0.0.0", port), Handler) as srv:
        print("tg_relay listening on 0.0.0.0:%d -> %s" % (port, UPSTREAM), flush=True)
        srv.serve_forever()
