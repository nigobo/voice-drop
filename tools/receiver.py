#!/usr/bin/env python3
"""Local test receiver for VoiceDrop uploads (stand-in for the Node-RED /voice-in flow).

  python3 tools/receiver.py [--port 8787] [--token TOKEN] [--dir inbox]

POST /audio/inbox as multipart/form-data: an "audio" WAV file part plus client, deviceId, recordingId and
recordedAt (ms since epoch) fields; headers X-Client, X-Device-ID, X-Recording-ID, optional Bearer token.
The file is fsynced to <dir>/<recording-id>.wav before answering. Replies:
  201 {"status":"stored"}     new recording
  200 {"status":"duplicate"}  recording ID already stored (device may safely delete its copy)
  400/401/411/413             rejected, device keeps the file and retries
Plain HTTP only: for LAN testing, never expose it publicly.
"""
import argparse
import json
import os
import re
import sys
import tempfile
from datetime import datetime
from email.parser import BytesParser
from email.policy import HTTP
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer

MAX_BYTES = 64 * 1024 * 1024
ID_RE = re.compile(r"^[A-Za-z0-9._-]{1,80}$")


class Handler(BaseHTTPRequestHandler):
    def reply(self, code, status, **extra):
        body = json.dumps({"status": status, **extra}).encode()
        self.send_response(code)
        self.send_header("Content-Type", "application/json")
        self.send_header("Content-Length", str(len(body)))
        self.end_headers()
        self.wfile.write(body)
        print(f"  -> {code} {status}")

    def do_POST(self):
        rec_id = self.headers.get("X-Recording-ID", "")
        print(f"POST {self.path} X-Client={self.headers.get('X-Client')} device={self.headers.get('X-Device-ID')} "
              f"id={rec_id} len={self.headers.get('Content-Length')}")
        if self.path != "/audio/inbox":
            return self.reply(404, "not found")
        if self.server.token and self.headers.get("Authorization") != f"Bearer {self.server.token}":
            return self.reply(401, "unauthorized")
        if not ID_RE.match(rec_id):
            return self.reply(400, "bad recording id")
        length = int(self.headers.get("Content-Length") or 0)
        if not length:
            return self.reply(411, "length required")
        if length > MAX_BYTES:
            return self.reply(413, "too large")

        final = os.path.join(self.server.dir, rec_id + ".wav")
        if os.path.exists(final):
            self.rfile.read(length)
            return self.reply(200, "duplicate", id=rec_id)

        body = self.rfile.read(length)
        if len(body) != length:
            return self.reply(400, "incomplete body")
        msg = BytesParser(policy=HTTP).parsebytes(
            f"Content-Type: {self.headers.get('Content-Type', '')}\r\n\r\n".encode() + body)
        fields, data = {}, b""
        for part in msg.iter_parts() if msg.is_multipart() else []:
            name = part.get_param("name", header="content-disposition")
            if name == "audio":
                data = part.get_payload(decode=True)
            else:
                fields[name] = part.get_content().strip()
        if "recordedAt" in fields:
            fields["recordedAt"] += " (" + datetime.fromtimestamp(int(fields["recordedAt"]) / 1000).isoformat() + ")"
        print(f"  fields {fields}")
        if data[:4] != b"RIFF" or data[8:12] != b"WAVE":
            return self.reply(400, "no WAV audio part")
        fd, tmp = tempfile.mkstemp(dir=self.server.dir, suffix=".tmp")
        with os.fdopen(fd, "wb") as f:
            f.write(data)
            f.flush()
            os.fsync(f.fileno())
        os.replace(tmp, final)
        print(f"  stored {final} ({len(data)} bytes, {(len(data) - 44) / 32000:.1f} s)")
        self.reply(201, "stored", id=rec_id)

    def log_message(self, *args):
        pass


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--port", type=int, default=8787)
    ap.add_argument("--token", default=os.environ.get("VD_TOKEN", ""))
    ap.add_argument("--dir", default="inbox")
    args = ap.parse_args()
    sys.stdout.reconfigure(line_buffering=True)
    os.makedirs(args.dir, exist_ok=True)
    srv = ThreadingHTTPServer(("0.0.0.0", args.port), Handler)
    srv.token, srv.dir = args.token, args.dir
    print(f"listening on :{args.port}, saving to {args.dir}/, token {'set' if args.token else 'NOT set'}")
    srv.serve_forever()


if __name__ == "__main__":
    main()
