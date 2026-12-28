"""Small web API for the private simulation network."""
import json
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
from pathlib import Path
from threading import Thread

MAX_BODY = 4096


def serve(system, address, port):
    page = Path(__file__).with_name("index.html").read_bytes()

    class Handler(BaseHTTPRequestHandler):
        def setup(self):
            self.request.settimeout(5)
            super().setup()

        def respond(self, code, payload):
            content_type = "text/html; charset=utf-8" if isinstance(payload, bytes) else "application/json"
            data = payload if isinstance(payload, bytes) else json.dumps(payload, allow_nan=False).encode()
            self.send_response(code)
            self.send_header("Content-Type", content_type)
            self.send_header("Content-Length", str(len(data)))
            self.send_header("Cache-Control", "no-store")
            self.end_headers()
            self.wfile.write(data)

        def do_GET(self):
            if self.path == "/":
                self.respond(200, page)
            elif self.path == "/api/status":
                self.respond(200, system.status())
            elif self.path == "/api/config":
                self.respond(200, system.settings())
            else:
                self.respond(404, {"error": "Unknown endpoint"})

        def do_POST(self):
            group = {"/api/central": "central", "/api/battery": "battery", "/api/config": ""}.get(self.path)
            if group is None:
                self.respond(404, {"error": "Unknown endpoint"})
                return
            try:
                length = int(self.headers.get("Content-Length", "0"))
                if not 0 < length <= MAX_BODY:
                    raise ValueError("Invalid request length")
                payload = json.loads(self.rfile.read(length))
                state = system.update({group: payload} if group else payload)
            except (ValueError, UnicodeError) as exc:
                self.respond(400, {"error": str(exc)})
                return
            except OSError:
                self.respond(503, {"error": "Configuration could not be saved"})
                return
            self.respond(200, state)

        def log_message(self, fmt, *args):
            if self.command != "GET":
                super().log_message(fmt, *args)

    server = ThreadingHTTPServer((address, port), Handler)
    Thread(target=server.serve_forever, name="system-sim-web", daemon=True).start()
    return server
