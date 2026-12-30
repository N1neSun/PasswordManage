"""Loopback-only HTTPS WebDAV/S3 fixture with independent SigV4 validation."""
import argparse
import base64
import datetime
import hashlib
import hmac
import http.server
import json
import os
import ssl
import threading
import time


class State:
    def __init__(self):
        self.lock = threading.RLock()
        self.objects = {}
        self.revisions = {}
        self.directories = set()
        self.password = "test-login-old"
        self.s3_secret = "fictional-s3-secret"
        self.faults = {}
        self.writes = 0
        self.active_delays = 0

    def etag(self, path):
        return '"' + hashlib.sha256(self.objects[path] + str(self.revisions.get(path, 0)).encode()).hexdigest() + '"'


state = State()


class Handler(http.server.BaseHTTPRequestHandler):
    protocol_version = "HTTP/1.1"

    def log_message(self, *_args):
        pass

    def reply(self, code, body=b"", headers=None):
        self.send_response(code)
        self.send_header("Content-Length", str(len(body)))
        for name, value in (headers or {}).items():
            self.send_header(name, value)
        self.end_headers()
        if self.command != "HEAD" and body:
            try:
                self.wfile.write(body)
            except (BrokenPipeError, ConnectionResetError, ssl.SSLError):
                pass

    def signed(self, body):
        try:
            authorization = self.headers["Authorization"]
            scheme, parameters = authorization.split(" ", 1)
            if scheme != "AWS4-HMAC-SHA256":
                return False
            fields = dict(part.strip().split("=", 1) for part in parameters.split(","))
            access, date, region, service, end = fields["Credential"].split("/")
            if (access, region, service, end) != ("AKIATESTEXAMPLE", "us-east-1", "s3", "aws4_request"):
                return False
            timestamp = self.headers["x-amz-date"]
            instant = datetime.datetime.strptime(timestamp, "%Y%m%dT%H%M%SZ").replace(tzinfo=datetime.timezone.utc)
            if abs((datetime.datetime.now(datetime.timezone.utc) - instant).total_seconds()) > 900:
                return False
            if self.headers.get("x-amz-security-token") != "test-session":
                return False
            payload_hash = hashlib.sha256(body).hexdigest()
            if self.headers["x-amz-content-sha256"] != payload_hash:
                return False
            names = fields["SignedHeaders"].split(";")
            if names != sorted(names) or "host" not in names:
                return False
            canonical_headers = "".join(name + ":" + " ".join(self.headers[name].split()) + "\n" for name in names)
            path, _, query = self.path.partition("?")
            canonical = self.command + "\n" + path + "\n" + query + "\n" + canonical_headers + "\n" + fields["SignedHeaders"] + "\n" + payload_hash
            scope = "/".join((date, region, service, end))
            to_sign = "AWS4-HMAC-SHA256\n" + timestamp + "\n" + scope + "\n" + hashlib.sha256(canonical.encode()).hexdigest()
            key = ("AWS4" + state.s3_secret).encode()
            for value in (date, region, service, end):
                key = hmac.new(key, value.encode(), hashlib.sha256).digest()
            signature = hmac.new(key, to_sign.encode(), hashlib.sha256).hexdigest()
            return hmac.compare_digest(signature, fields["Signature"])
        except (AttributeError, KeyError, TypeError, ValueError):
            return False

    def handle_request(self):
        size = int(self.headers.get("Content-Length", "0"))
        if size < 0 or size > 64 * 1024 * 1024:
            return self.reply(413)
        body = self.rfile.read(size) if size else b""
        path = self.path.partition("?")[0]
        if path.rstrip("/") == "/__admin":
            expected = "Basic " + base64.b64encode(b"admin:fixture-admin").decode()
            if self.headers.get("Authorization") != expected:
                return self.reply(401)
            with state.lock:
                if self.command == "POST":
                    data = json.loads(body)
                    if "password" in data:
                        state.password = data.pop("password")
                    if "s3_secret" in data:
                        state.s3_secret = data.pop("s3_secret")
                    state.faults.update(data)
                response = json.dumps({"writes": state.writes, "active_delays": state.active_delays}).encode()
            return self.reply(200, response)
        s3 = path.startswith("/test-bucket")
        if s3:
            if not self.signed(body):
                return self.reply(403)
        else:
            expected = "Basic " + base64.b64encode(("tester:" + state.password).encode()).decode()
            if self.headers.get("Authorization") != expected:
                return self.reply(401)
        if self.command == "PROPFIND" and path.rstrip("/") == "/dav":
            if self.headers.get("Depth") != "0":
                return self.reply(403)
            return self.reply(207, b'<?xml version="1.0"?><multistatus xmlns="DAV:"/>')
        if self.command == "HEAD" and path.rstrip("/") == "/test-bucket":
            return self.reply(200)
        if self.command == "MKCOL":
            if s3:
                return self.reply(405)
            with state.lock:
                existed = path in state.directories
                state.directories.add(path)
            return self.reply(405 if existed else 201)
        if self.command in ("GET", "HEAD"):
            with state.lock:
                if state.faults.pop("drop_next_get", False):
                    self.close_connection = True
                    self.connection.close()
                    return
                if state.faults.pop("fail_next_get", False):
                    return self.reply(503)
                delay = state.faults.pop("delay_next_get", 0)
                if delay:
                    state.active_delays += 1
            if delay:
                try:
                    time.sleep(delay)
                finally:
                    with state.lock:
                        state.active_delays -= 1
            with state.lock:
                if path not in state.objects:
                    return self.reply(404)
                etag = state.etag(path)
                response = state.objects[path]
                if state.faults.pop("missing_etag", False):
                    return self.reply(200, response)
                if state.faults.pop("weak_etag", False):
                    etag = "W/" + etag
            return self.reply(200, response, {"ETag": etag})
        if self.command == "PUT":
            with state.lock:
                existed = path in state.objects
                if state.faults.pop("change_before_put", False) and existed:
                    state.revisions[path] = state.revisions.get(path, 0) + 1
                if existed:
                    if self.headers.get("If-Match") != state.etag(path):
                        return self.reply(412)
                elif self.headers.get("If-None-Match") != "*":
                    return self.reply(428)
                state.objects[path] = body
                state.revisions[path] = state.revisions.get(path, 0) + 1
                state.writes += 1
                etag = state.etag(path)
                if state.faults.pop("drop_put_response", False):
                    self.close_connection = True
                    self.connection.close()
                    return
            return self.reply(200 if s3 else (204 if existed else 201), headers={"ETag": etag})
        return self.reply(405)

    do_GET = do_HEAD = do_POST = do_PUT = do_MKCOL = do_PROPFIND = handle_request


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("--cert", required=True)
    parser.add_argument("--key", required=True)
    parser.add_argument("--ready", required=True)
    args = parser.parse_args()
    server = http.server.ThreadingHTTPServer(("127.0.0.1", 0), Handler)
    server.daemon_threads = True
    context = ssl.SSLContext(ssl.PROTOCOL_TLS_SERVER)
    context.minimum_version = ssl.TLSVersion.TLSv1_2
    context.load_cert_chain(args.cert, args.key)
    server.socket = context.wrap_socket(server.socket, server_side=True)
    with open(args.ready + ".tmp", "w", encoding="utf-8") as ready:
        json.dump({"url": f"https://localhost:{server.server_port}"}, ready)
    os.replace(args.ready + ".tmp", args.ready)
    server.serve_forever(poll_interval=0.1)


if __name__ == "__main__":
    main()
