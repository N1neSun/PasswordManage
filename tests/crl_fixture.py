"""Publish only a signed test CRL over loopback HTTP for Schannel validation."""
import argparse
import http.server
import json
import os
from pathlib import Path

parser = argparse.ArgumentParser()
parser.add_argument("--directory", required=True)
parser.add_argument("--ready", required=True)
args = parser.parse_args()
crl = Path(args.directory) / "fixture.crl"


class Handler(http.server.BaseHTTPRequestHandler):
    def log_message(self, *_args):
        pass

    def do_GET(self):
        if self.path != "/fixture.crl" or not crl.exists():
            self.send_error(404)
            return
        body = crl.read_bytes()
        self.send_response(200)
        self.send_header("Content-Type", "application/pkix-crl")
        self.send_header("Content-Length", str(len(body)))
        self.end_headers()
        self.wfile.write(body)


server = http.server.ThreadingHTTPServer(("127.0.0.1", 0), Handler)
with open(args.ready + ".tmp", "w", encoding="utf-8") as output:
    json.dump({"crl_url": f"http://127.0.0.1:{server.server_port}/fixture.crl"}, output)
os.replace(args.ready + ".tmp", args.ready)
server.serve_forever(poll_interval=0.1)
