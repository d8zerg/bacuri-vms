"""Serve authorized site resources and media commands for the workstation integration tests."""

from datetime import UTC, datetime, timedelta
import json
import tarfile
from io import BytesIO
import ssl
import subprocess
import os
import uuid
import sys
from base64 import b64encode
from hashlib import sha1
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
from pathlib import Path
from time import monotonic, sleep
from struct import unpack_from
from urllib.parse import parse_qs, urlsplit


site_id = "00000000-0000-4000-8000-000000000001"
point = "00000000-0000-4000-8000-000000000003"
comparison_point = "00000000-0000-4000-8000-000000000009"
sample_case = "00000000-0000-4000-8000-000000000072"
density_points = [f"00000000-0000-4000-8000-{100+i:012d}" for i in range(16)]
camera_path = f"/api/v1/sites/{site_id}/cameras"
layout_path = f"/api/v1/sites/{site_id}/monitor-layouts"
point_path = f"/api/v1/sites/{site_id}/points/{point}"
second_site = "00000000-0000-4000-8000-000000000004"
archive_ids = [str(uuid.uuid4()), str(uuid.uuid4())]


files = Path(os.environ["BACURI_COMMAND_FILES"])


def fragment(interval, point_id):
    epoch = datetime(1970, 1, 1, tzinfo=UTC)
    def micros(stamp):
        return (datetime.fromisoformat(stamp) - epoch) // timedelta(microseconds=1)
    bounds = {"begin_utc_us": micros(interval["start"]), "end_utc_us": micros(interval["end"])}
    clip = b"test export payload"
    manifest = {"format": "bacuri.vms.export.v1", "site_id": site_id, "point_id": point_id, **bounds,
                "periods": [{**bounds, "state": "recorded", "file": "clip-1.mp4", "size_bytes": len(clip)}]}
    data = BytesIO()
    with tarfile.open(fileobj=data, mode="w") as tar:
        for name, contents in (("manifest.json", json.dumps(manifest).encode()), ("manifest.sig", b"fixture"), ("clip-1.mp4", clip)):
            member = tarfile.TarInfo(name)
            member.size = len(contents)
            tar.addfile(member, BytesIO(contents))
    return data.getvalue()


class Site(BaseHTTPRequestHandler):
    def handle(self):
        try:
            super().handle()
        except (BrokenPipeError, ConnectionResetError, ssl.SSLError):
            pass

    def feed(self):
        accept = b64encode(sha1((self.headers["Sec-WebSocket-Key"] + "258EAFA5-E914-47DA-95CA-C5AB0DC85B11").encode()).digest()).decode()
        self.protocol_version = "HTTP/1.1"
        self.send_response(101)
        self.send_header("Upgrade", "websocket")
        self.send_header("Connection", "Upgrade")
        self.send_header("Sec-WebSocket-Accept", accept)
        self.send_header("Sec-WebSocket-Protocol", "bacuri.vms.alerts.v1")
        self.end_headers()
        self.close_connection = True
        self.connection.settimeout(5)
        header = self.rfile.read(2)
        if len(header) != 2 or not header[1] & 128:
            return
        length = header[1] & 127
        if length > 125:
            return
        mask, data = self.rfile.read(4), self.rfile.read(length)
        subscription = json.loads(bytes(byte ^ mask[i % 4] for i, byte in enumerate(data)))
        if subscription != {"type": "subscribe", "after": "1"}:
            return
        if (files / "wall-layouts").exists():
            events = [
                (f"wall-alarm-{i}", {"type": "upsert", "cursor": str(i + 2),
                 "alert": {"id": f"wall-alarm-{i}", "point_id": camera, "work_state": "in_progress" if i == 1 else "new",
                           "observed_at": "2000-01-01T12:15:00Z"}})
                for i, camera in enumerate([comparison_point, point, comparison_point])
            ]
        else:
            events = [
                ("upsert", {"type": "upsert", "cursor": "2", "alert": {"id": "streamed", "point_id": point, "observed_at": "2000-01-01T12:15:00Z"}}),
                ("remove", {"type": "remove", "cursor": "3", "alert_id": "streamed"})
            ]
        for trigger, event in events:
            deadline = monotonic() + 30
            while not (files / trigger).exists():
                if monotonic() > deadline:
                    return
                sleep(.025)
            payload = json.dumps(event, separators=(",", ":")).encode()
            size = len(payload)
            self.wfile.write(bytes([129, size]) + payload if size < 126 else bytes([129, 126]) + size.to_bytes(2, "big") + payload)
        try:
            self.connection.settimeout(30)
            self.rfile.read(2)
        except TimeoutError:
            pass

    def log_message(self, *_):
        pass

    def respond(self, status, body):
        data = json.dumps(body).encode() if body is not None else b""
        self.send_body(status, "application/json", data)

    def send_body(self, status, content_type, data, etag=None):
        self.send_response(status)
        if etag:
            self.send_header("ETag", etag)
        self.send_header("Content-Type", content_type)
        self.send_header("Content-Length", str(len(data)))
        self.end_headers()
        self.wfile.write(data)

    def do_POST(self):
        raw = self.rfile.read(int(self.headers["Content-Length"]))
        sid = self.path.split("/")[-2]
        if self.path == f"/api/v1/media-sessions/{sid}/offer" and sid in self.server.media:
            if not self.authorized():
                return self.respond(401, {})
            codec = "h265" if b"H265/90000" in raw else "h264"
            peer = subprocess.Popen([os.environ["BACURI_TEST_PEER"], str(len(raw)), codec],
                                    stdin=subprocess.PIPE, stdout=subprocess.PIPE)
            self.server.media[sid] = peer
            peer.stdin.write(raw)
            peer.stdin.flush()
            size = int(peer.stdout.readline())
            return self.send_body(200, "application/sdp", peer.stdout.read(size))
        body = json.loads(raw)
        queue_fixture = (files / "export-queue").exists()
        varied = (files / "comparison").exists() or (files / "wall-layouts").exists() or queue_fixture
        available = [point] + ([comparison_point] if varied else [])
        if (files / "wall-density").exists():
            available += density_points
        elif queue_fixture:
            available.append(density_points[0])
        target = next((camera for camera in available if f"/points/{camera}/" in self.path), point)
        target_path = f"/api/v1/sites/{site_id}/points/{target}"
        if self.path == camera_path and self.authorized():
            key = self.headers.get("Idempotency-Key")
            if not key or str(uuid.UUID(key)) != key:
                return self.respond(400, {"code": "invalid_request"})
            if not hasattr(self.server, "registration"):
                self.server.registration = (key, body)
                self.server.camera = dict(body, id=str(uuid.uuid4()), point_id=point, binding_revision="2",
                                          desired_revision="1", applied_revision="1", state="applied")
                return self.respond(503, {"code": "dependency_unavailable"})
            if self.server.registration != (key, body):
                return self.respond(409, {"code": "idempotency_conflict"})
            return self.send_body(201, "application/json", json.dumps(self.server.camera).encode(), '"opaque-tag"')
        if self.path.startswith(target_path) or self.path == f"/api/v1/sites/{site_id}/archive-search":
            if not self.authorized():
                return self.respond(401, {})
            if self.path == target_path + "/media-sessions":
                if not self.headers.get("Idempotency-Key") or body.get("accept_masked") is not True:
                    return self.respond(400, {})
                if (files / "wall-density").exists() and len(self.server.media) >= 16:
                    return self.respond(429, {"code": "rate_limited"})
                if body.get("quality") == "main" and (files / "main-bandwidth-limit").exists():
                    return self.respond(409, {"code": "video_bandwidth_limit"})
                key = self.headers["Idempotency-Key"]
                pending = getattr(self.server, "lost_allocation", None)
                if pending and key == pending[0]:
                    assert (target, body) == pending[1:3]
                    (files / "allocation-replayed").touch()
                    return self.respond(201, pending[3])
                sid = str(uuid.uuid4())
                if body.get("mode") == "archive":
                    if (files / "delay-archive").exists():
                        sleep(.4)
                    self.server.archives[sid] = (target, body["interval"])
                    (files / "archive-created").write_text(sid)
                self.server.media[sid] = None
                if (files / "wrong-binding").exists():
                    body["binding_revision"] = "1"
                profile = body.get("quality", "secondary")
                video = {"codec": "h264", "source_codec": "h264", "profile": profile, "width": 320, "height": 180}
                if profile == "main" and (files / "comparison").exists():
                    video.update(codec="h265", source_codec="h265", width=640, height=360)
                if body.get("mode") == "live" and (files / "wall-layouts").exists():
                    with (files / "wall-sessions").open("a") as log:
                        print(target, profile, file=log)
                allocation = {"id": sid, "point_id": target, "selection": body, "video": video,
                              "expires_at": (datetime.now(UTC) + timedelta(minutes=1)).isoformat()}
                if body.get("mode") == "archive" and (files / "lose-allocation").exists():
                    (files / "lose-allocation").unlink()
                    self.server.lost_allocation = (key, target, body, allocation)
                    self.send_response(201)
                    self.send_header("Content-Type", "application/json")
                    self.send_header("Content-Length", "20")
                    self.end_headers()
                    self.wfile.write(b"{")
                    self.close_connection = True
                    return
                return self.respond(201, allocation)
            if self.path == point_path + "/snapshot-receipts" and body.get("access_revision") == "1":
                if body.get("width") == 320 and body.get("height") == 180 and len(body.get("sha256_rgba8","")) == 64:
                    return self.respond(200, {"receipt": "e8af2570-ef06-42f4-a70a-5831317a9e7b"})
            if self.path == point_path + "/audio":
                mode = body["mode"]
                if body.get("device_id") != "device" or (mode == "talk" and (files / "deny-talk").exists()):
                    return self.respond(403, {"code": "forbidden"})
                if mode == "talk" and (not body.get("pcm") or "sequence" not in body or not body.get("session")):
                    return self.respond(400, {})
                with (files / "audio.log").open("a") as log:
                    print(mode, body.get("sequence", ""), file=log)
                if mode in ("listen", "archive"):
                    return self.respond(200, {"start_us": body.get("at_us", 1000000), "pcm": b64encode(bytes(1600)).decode()})
                return self.respond(200, {})
            if self.path == f"/api/v1/sites/{site_id}/archive-search":
                span = body["interval"]
                indexed = (files / "comparison").exists()
                frames = ([datetime.fromisoformat(span["start"]) + timedelta(milliseconds=40*i)
                           for i in range(150)] if indexed else [datetime.fromisoformat(span["start"])])
                coverage = [{"interval": span, "indexed": indexed}]
                if (files / "incomplete-index-interval").exists():
                    coverage.append({"interval": {"end": span["end"]}, "indexed": True})
                return self.respond(200, [{"point_id": body["points"][0], "coverage": coverage,
                    "hits": [], "events": [{"at": span["start"]}, {"at": span["end"]}],
                    "frames": [t.isoformat().replace("+00:00", "Z") for t in frames
                               if t < datetime.fromisoformat(span["end"])], "next": None}])
            if self.path == point_path + "/ptz":
                if (files / "lose-ptz-reply").exists() and body.get("command") != "stop":
                    (files / "lost-ptz").touch()
                    self.close_connection = True
                    return
                if (files / "ptz-busy").exists() and body.get("command") != "stop":
                    return self.respond(409, {"code": "camera_ptz_busy"})
                if body.get("device_id") == "device" and body.get("command") in ("left", "stop", "zoom_in", "preset_goto") and self.headers.get("Idempotency-Key"):
                    with (files / "ptz.log").open("a") as log:
                        print(body["command"], body.get("target", ""), file=log)
                    return self.respond(204, None)
            if self.path == target_path + "/exports" and (target == point or queue_fixture):
                if queue_fixture:
                    with (files / "export-requests").open("a") as log:
                        print(target, file=log)
                    deadline = monotonic() + 10
                    while (files / "hold-exports").exists() and monotonic() < deadline:
                        sleep(.05)
                    if (files / "export-denied").exists() and target == density_points[0]:
                        return self.respond(403, {"code": "forbidden"})
                interval = body.get("interval", {})
                if body.get("mode") == "selection" and interval.get("start", "") < interval.get("end", ""):
                    if interval.get("start", "").startswith("2001-"): sleep(.35)
                    fault = files / "invalid-export"
                    kind = fault.read_text() if fault.exists() else ""
                    payload = fragment(interval, second_site if kind == "wrong-point" else target)
                    if kind in ("truncated", "oversize"):
                        self.send_response(200)
                        self.send_header("Content-Type", "application/x-tar")
                        self.send_header("Content-Length", str(512 * 1024 * 1024 if kind == "oversize" else len(payload)))
                        self.end_headers()
                        self.wfile.write(payload[:1024])
                        self.close_connection = True
                        return
                    return self.send_body(200, "application/x-tar", payload)
            return self.respond(400, {})
        if self.headers.get("Authorization") is not None:
            return self.respond(400, {})
        if self.path != "/api/v1/session/desktop" or body.get("code") != "test-code":
            return self.respond(400, {})
        self.server.active = True
        self.server.session = {"site_roles": [{"site_id": site_id, "role": "administrator" if (files / "commission-admin").exists() else "operator", "time_zone": "Europe/Berlin" if (files / "operator-controls").exists() else "Europe/Moscow"}, {"site_id": second_site, "role": "viewer"}],
                           "user_id": "00000000-0000-4000-8000-000000000002", "username": "operator",
                           "expires_at": (datetime.now(UTC) + timedelta(minutes=5)).isoformat()}
        self.respond(201, {"token": self.server.token, "api_major": 2 if (files / "incompatible").exists() else 1, **self.server.session})

    def authorized(self):
        return self.server.active and self.headers.get("Authorization") == "Bearer " + self.server.token

    def do_GET(self):
        if self.path == "/help":
            if self.headers.get("Authorization") or self.headers.get("Cookie"):
                return self.respond(403, {})
            if (files / "help-offline").exists():
                self.close_connection = True
                return
            if portal := os.environ.get("BACURI_TEST_HELP_ORIGIN"):
                self.send_response(307)
                self.send_header("Location", portal + "/help")
                self.end_headers()
                return
            return self.send_body(200, "text/html", b"<title>Bacuri VMS</title>")
        if not self.authorized():
            return self.respond(401, {})
        if (files / "session-responses").exists():
            if self.path == point_path + "/holds":
                return self.respond(403, {"code": "forbidden"})
            if self.path == f"/api/v1/sites/{site_id}/maps":
                return self.respond(401, {"code": "unauthenticated"})
            if self.path == "/api/v1/session":
                (files / "session-rechecked").touch()

        if self.path == "/api/v1/session":
            if (files / "session-expired").exists():
                return self.respond(401, {"code": "unauthenticated"})
            if (files / "site-offline").exists():
                self.close_connection = True
                return
            return self.respond(200, self.server.session)
        if self.path == camera_path:
            return self.respond(200, [self.server.camera] if hasattr(self.server, "camera") else [])
        if hasattr(self.server, "camera") and self.path == camera_path + "/" + self.server.camera["id"]:
            return self.send_body(200, "application/json", json.dumps(self.server.camera).encode(), '"opaque-tag"')
        path = self.path.split("/")
        if len(path) >= 6 and path[3] == "media-sessions" and path[4] in self.server.archives:
            if (files / "archive-revoked").exists():
                return self.respond(410, {"code": "media_session_closed"})
            if path[5:] == ["manifest"]:
                target, span = self.server.archives[path[4]]
                if target == comparison_point:
                    return self.respond(200, {"mime_type": "video/mp4", "parts": [
                        {"init_id": site_id, "media_id": archive_ids[1], "codec": "h264", "interval": span}]})
                start = datetime.fromisoformat(span["start"])
                bounds = [(start + timedelta(seconds=s)).isoformat().replace("+00:00", "Z") for s in (0, 1, 6)]
                return self.respond(200, {"mime_type": "video/mp4", "parts": [
                    {"init_id": site_id, "media_id": media, "codec": "h264",
                     "interval": {"start": bounds[i], "end": bounds[i+1]}}
                    for i, media in enumerate(archive_ids)]})
            if path[5:] == ["parts", site_id]:
                return self.send_body(200, "video/mp4", self.server.init)
            if len(path) == 7 and path[5] == "parts" and path[6] in archive_ids:
                return self.send_body(200, "video/mp4", self.server.fragments[archive_ids.index(path[6])])
        if self.path == point_path + "/holds":
            return self.respond(200, [])
        if self.path == point_path + "/recording":
            return self.respond(200, {"enabled": True, "active": getattr(self.server, "manual", False), "until_us": None})
        if self.path == point_path + "/ptz":
            actions = [{"command": "preset_goto", "target": f"position-{i}", "label": f"Position {i}"} for i in range(1, 10)]
            return self.respond(200, {"device_id": "device", "actions": actions, "inputs": [], "history": []})
        if self.path == layout_path:
            if (files / "wall-layouts").exists():
                return self.respond(200, list(self.server.layouts.values()))
            return self.respond(200, [{"id": "wall", "name": "Entrance wall", "points": [point,None]}])
        if self.path == f"/api/v1/sites/{site_id}/alerts/stream":
            return self.feed()
        if self.path == f"/api/v1/sites/{site_id}/alerts":
            return self.respond(200, {"cursor": "1", "items": [{"id": "alarm", "point_id":point, "observed_at": "2026-01-02T12:00:00Z"},
                                              {"id": "forbidden-alarm", "point_id": "hidden", "observed_at": "2026-01-02T12:00:00Z"}]})
        if self.path == f"/api/v1/sites/{site_id}/investigations":
            return self.respond(200, [{"id": sample_case, "number": "CASE-72", "notes": "Gate inspection", "materials": []}])
        if self.path == f"/api/v1/sites/{site_id}/investigations/{sample_case}":
            return self.respond(200, {"id": sample_case, "number": "CASE-72", "notes": "Gate inspection", "materials": []})
        if self.path == f"/api/v1/sites/{second_site}/investigations":
            return self.respond(403, {"code": "forbidden"})
        compare = (files / "comparison").exists()
        comparison_archive = f"/api/v1/sites/{site_id}/points/{comparison_point}/archive"
        if urlsplit(self.path).path == point_path + "/archive" or (compare and urlsplit(self.path).path == comparison_archive):
            query = parse_qs(urlsplit(self.path).query)
            if "end" not in query or "start" not in query:
                return self.respond(400, {})
            start, end = query["start"][0], query["end"][0]
            if compare:
                first = datetime.fromisoformat("2000-01-01T12:00:00+00:00")
                last = first + timedelta(seconds=6)
                available = first + timedelta(seconds=urlsplit(self.path).path == comparison_archive)
                items = []
                for state, left, right in (("gap", datetime.fromisoformat(start), available),
                                           ("recorded", available, last), ("gap", last, datetime.fromisoformat(end))):
                    left, right = max(left, datetime.fromisoformat(start)), min(right, datetime.fromisoformat(end))
                    if left < right:
                        interval = {k: v.isoformat().replace("+00:00", "Z") for k, v in (("start", left), ("end", right))}
                        items.append({"state": state, "interval": interval, **(
                            {"time_basis": "reception"} if state == "recorded" else {"reason": "source_offline"})})
                return self.respond(200, {"items": items})
            if (files / "operator-controls").exists() and start.startswith("2024-10-27T00:59:59"):
                first = datetime.fromisoformat(start)
                states = ["recorded", "gap", "pending_catalog", "unavailable"]
                def boundary(i):
                    return (first + timedelta(milliseconds=i*500)).isoformat(timespec="microseconds").replace("+00:00", "Z")
                items = [{"state": state, "interval": {"start": boundary(i), "end": boundary(i+1)}}
                         for i, state in enumerate(states)]
                items[0].update(time_basis="reception", uncertainty_us=150)
                return self.respond(200, {"items": items})
            first, last = datetime.fromisoformat(start), datetime.fromisoformat(end)
            middle = (first + (last-first)/2).isoformat(timespec="microseconds").replace("+00:00", "Z")
            if "cursor" not in query:
                return self.respond(200, {"items": [{"state": "recorded", "interval": {"start": start, "end": middle},
                    "time_basis": "reception"}], "next_cursor": "next"})
            if query["cursor"] != ["next"]:
                return self.respond(400, {})
            return self.respond(200, {"items": [{"state": "recorded", "interval": {"start": middle, "end": end},
                "time_basis": "source_clock", "uncertainty_us": "20"}]})
        if self.path == f"/api/v1/sites/{second_site}/points":
            return self.respond(200, [{"id": "second", "name": "South", "connection": "offline", "recording": "stopped"}])
        if self.path != f"/api/v1/sites/{site_id}/points":
            return self.respond(404, {})
        self.server.reads += 1
        wall = (files / "wall-layouts").exists()
        queue_fixture = (files / "export-queue").exists()
        if self.server.reads == 2 and not (files / "operator-controls").exists() and not compare and not wall and not queue_fixture:
            return self.respond(503, {"code": "dependency_unavailable"})
        controls = {}
        if (files / "operator-controls").exists():
            controls = {"can_record": True, "audio": {"device_id": "device", "listen": True, "archive": True,
                        "record": True, "talk": not (files / "deny-talk").exists()}}
        rows = [{
            **controls, "id": point, "name": "Gate A", "can_preview": True, "can_snapshot": True, "can_export": True, "access_revision": "1",
            "ptz": {"device_id": "device", "commands": ["left", "stop"] + (["zoom_in"] if controls else [])},
            "connection": "offline" if (files / "comparison-camera-offline").exists() else "online",
            "recording": "current",
        }]
        if compare or wall or queue_fixture:
            rows.append(dict(rows[0], id=comparison_point, name="Gate B"))
        if queue_fixture:
            rows.append(dict(rows[0], id=density_points[0], name="Gate C",
                             can_export=not (files / "export-denied").exists()))
        if (files / "wall-density").exists():
            rows.extend(dict(rows[0], id=id, name=f"Camera {index + 1:02d}")
                        for index, id in enumerate(density_points))
        if wall and (files / "wall-revoked").exists():
            rows = rows[1:]
        self.respond(200, rows)

    def do_PUT(self):
        if self.authorized() and self.path.startswith(layout_path + "/") and (files / "wall-layouts").exists():
            id = self.path.rsplit("/", 1)[-1]
            body = json.loads(self.rfile.read(int(self.headers["Content-Length"])))
            current = self.server.layouts.get(id, {"editable": True, "revision": "0"})
            if not current["editable"] or body["shared"]:
                return self.respond(403, {"code": "forbidden"})
            if body["revision"] != current["revision"]:
                return self.respond(409, {"code": "revision_conflict"})
            rev = str(int(current["revision"]) + 1)
            self.server.layouts[id] = dict(body, id=id, editable=True, revision=rev)
            return self.respond(200, {"id": id, "revision": rev})
        if self.authorized() and self.path == point_path + "/recording":
            self.server.manual = json.loads(self.rfile.read(int(self.headers["Content-Length"])))["active"]
            return self.respond(200, {"enabled": True, "active": self.server.manual, "until_us": None})
        return self.respond(404, {})

    def do_DELETE(self):
        sid = self.path.split("/")[-1]
        if self.authorized() and self.path.startswith(layout_path + "/") and (files / "wall-layouts").exists():
            row = self.server.layouts.get(sid)
            if not row or not row["editable"]:
                return self.respond(404, {"code": "not_found"})
            if self.headers.get("If-Match") != f'"{row["revision"]}"':
                return self.respond(409, {"code": "revision_conflict"})
            del self.server.layouts[sid]
            return self.respond(204, None)
        if self.authorized() and self.path == f"/api/v1/media-sessions/{sid}" and sid in self.server.media:
            if self.server.archives.pop(sid, None) is not None:
                (files / ("released-" + sid)).touch()
            peer = self.server.media.pop(sid)
            if peer:
                peer.stdin.close()
                peer.wait(timeout=3)
            return self.respond(204, None)
        if self.path != "/api/v1/session" or self.headers.get("Authorization") != "Bearer " + self.server.token:
            return self.respond(403, {})
        self.server.active = False
        self.respond(204, None)


with ThreadingHTTPServer(("127.0.0.1", int(sys.argv[3]) if len(sys.argv) > 3 else 0), Site) as site:
    tls = ssl.SSLContext(ssl.PROTOCOL_TLS_SERVER)
    tls.load_cert_chain(sys.argv[1], sys.argv[2])
    site.socket = tls.wrap_socket(site.socket, server_side=True)
    site.token = "d1." + f"{site.server_port:064x}"
    site.media = {}
    site.archives = {}
    shared_layout = "00000000-0000-4000-8000-000000000070"
    site.layouts = {shared_layout: dict(id=shared_layout, name="Shared entrance", points=[point, None],
                                     shared=True, editable=False, revision="1")}
    recording = (files / "recording.mp4").read_bytes()
    offset = 0
    fragments = []
    while offset < len(recording):
        size = unpack_from(">I", recording, offset)[0]
        assert 8 <= size <= len(recording) - offset
        if recording[offset+4:offset+8] == b"moof":
            fragments.append(offset)
        offset += size
    assert len(fragments) >= 2
    first, second = fragments[:2]
    site.init = recording[:first]
    site.fragments = [recording[first:second], recording[second:]]
    site.active = False
    site.reads = 0
    print(f"https://127.0.0.1:{site.server_port}", flush=True)
    site.serve_forever()
