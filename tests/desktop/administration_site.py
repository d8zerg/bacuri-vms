"""Compare native administration with the web workspace, operator session and local console."""
from base64 import b64decode
from contextlib import ExitStack
from http.client import HTTPSConnection
from io import BytesIO
import json
import os
from pathlib import Path
import shutil
import ssl
import subprocess
import sys
import tarfile
from time import monotonic, sleep
from urllib.request import urlopen
from uuid import uuid4

from commissioning_site import approve, browser_session, c, capture, playback, put, report, shared, wait
from commissioning import button, streams
sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "live"))
from monitoring import close, gray_frames, representation

BASE = f"sites/{c.SITE}/"
ISSUER = "https://keycloak:8443/realms/bacuri"


def privacy_evidence(point, credentials, span):
    def masked_session(selection):
        headers = {**credentials, "Idempotency-Key": str(uuid4())}
        def open_session():
            code, _, ticket = c.http("POST", BASE + f"points/{point}/media-sessions",
                                     {**selection, "accept_masked": True}, headers)
            if code == 429 and ticket["code"] == "video_transcoder_limit":
                return None
            assert code == 201, (code, ticket)
            return ticket
        return c.wait_for(open_session, "masked session after the previous transcoder is released")

    live = masked_session({"mode": "live", "quality": "main", "hevc": True})
    try:
        with browser_session("chrome", credentials, "/access") as (call, _):
            visible = call("POST", "/execute/async", {
                "script": Path("tests/live/compatible-frame.js").read_text(),
                "args": [live["id"], credentials["X-CSRF-Token"], "h264", {"captureFrame": True}],
            })
            assert visible.get("height", 0) > 0 and visible["maximum"] <= 20, visible
            prefix = "data:image/png;base64,"
            assert visible["png"].startswith(prefix)
            (report / "chrome-masked-live.png").write_bytes(b64decode(visible["png"][len(prefix):], validate=True))
    finally:
        close(live, credentials)
    archive = masked_session({"mode": "archive", "interval": span})
    try:
        archived = gray_frames(representation(archive, credentials, "h264", "h264"))
        assert archived and max(archived) <= 20
    finally:
        close(archive, credentials)
    code, _, rows = c.http("POST", BASE + "archive-search",
                           {"points":[point], "interval":span, "motion":False}, credentials)
    assert code == 200 and rows[0]["hits"]
    thumbnail = b64decode(rows[0]["hits"][0]["preview"])
    assert thumbnail and max(thumbnail) == 0

    conn = HTTPSConnection("localhost", 8443, context=c.TLS, timeout=15)
    try:
        conn.request("POST", "/api/v1/" + BASE + "points/" + point + "/exports",
                     body=json.dumps({"interval":span, "mode":"derivative", "reason":"Privacy check", "audio":False}),
                     headers={**credentials, "Content-Type":"application/json", "Origin":c.ORIGIN})
        res = conn.getresponse()
        payload = res.read()
        assert res.status == 200, (res.status, payload[:256])
    finally:
        conn.close()
    root = c.ROOT / "masked-export"
    with tarfile.open(fileobj=BytesIO(payload)) as bundle:
        bundle.extractall(root, filter="data")
    key = c.ROOT / "trusted.json"
    key.write_bytes(subprocess.check_output([c.CORE,"export-public-key"]))
    manifest = json.loads(subprocess.check_output([c.BIN / "bacuri-vms-verify-export", key, root]))
    clip = next(period for period in manifest["periods"] if period["state"] == "recorded")
    exported = gray_frames((root / clip["file"]).read_bytes())
    assert exported and max(exported) <= 20
    return {"live_maximum":visible["maximum"], "archive_maximum":max(archived),
            "thumbnail_maximum":max(thumbnail), "verified_derivative_maximum":max(exported)}


def run():
    def console(*args):
        subprocess.run([c.CORE, *args], input=c.PASSWORD + "\n", text=True, check=True)

    for name, role in [("installer", "administrator"), ("reviewer", "administrator"), ("observer", "operator")]:
        console("create-user", name, role)
    console("set-retention", "30", "20")
    with ExitStack() as stack:
        def start(args, **kw):
            proc = subprocess.Popen(args, **kw)
            stack.callback(lambda: c.stop(proc) if proc.poll() is None else None)
            return proc

        start([c.CORE, "serve"])
        c.wait_for(lambda: c.http("GET", "session")[0] == 401, "site HTTPS")
        admin, other, operator = (c.login(name) for name in ("installer", "reviewer", "observer"))
        status, _, camera = c.http("POST", BASE + "cameras", {
            "name": "Gate", "main_url": "rtsps://localhost:8554/main", "secondary_url": "rtsps://localhost:8554/sub",
        }, {**admin, "Idempotency-Key": str(uuid4())})
        assert status == 201, (status, camera)
        offset = -3 * 86400
        block = playback.fixture(camera, offset, 320, [(255, 0, 0), (0, 255, 0)])
        span = playback.interval(offset, offset + 1)
        console("grant-export", "reviewer", camera["point_id"], span["start"], span["end"])
        source = playback.ROOT / "blocks" / block["block_id"] / "media.mp4"
        assert max(gray_frames(source.read_bytes())) > 195
        put("mask-interval", json.dumps(span))
        start([playback.MEDIA])
        recorder = start([c.RECORDER], env={**os.environ, "BACURI_KEY_FILE": str(c.ROOT / "recorder.key")})
        def read(path, who=other):
            code, _, value = c.http("GET", BASE + path, headers=who)
            assert code == 200, (path, code, value)
            return value

        c.wait_for(lambda: (read("storage/volumes")["volume"] or {}).get("retention_days") == 30, "recorder policy")
        context = ssl.create_default_context(cafile=os.environ["BACURI_OIDC_CA_FILE"])
        def discovery():
            with urlopen(ISSUER + "/.well-known/openid-configuration", context=context, timeout=2) as response:
                return json.load(response)["issuer"] == ISSUER
        c.wait_for(discovery, "Keycloak")
        shutil.copyfile(os.environ["BACURI_TLS_CERT"], shared / "site.crt")
        put("idp-secret", os.environ["BACURI_TEST_IDP_PASSWORD"])
        put("point", camera["point_id"])
        put("ready")
        deadline = monotonic() + 440
        results = {}
        def stage(name, action):
            if (shared / name).exists() and not (shared / (name + "-ok")).exists():
                action()
                put(name + "-ok")

        def verify_grant():
            assert read("storage/volumes")["volume"]["estimated_depth_seconds"] is None
            results["forecast_before_live_recording"] = None
            stack.enter_context(streams(Path(os.environ["BACURI_TLS_CERT"]), Path(os.environ["BACURI_TLS_KEY"]),
                                        c.BIN / "tests/fixtures", audio=True))
            assert [row["id"] for row in read("points", operator)] == [camera["point_id"]]
            assert c.http("GET", BASE + "users", headers=operator)[0] == 403
            assert c.http("PUT", BASE + "storage/volumes", {"revision":"0","days":1,"reserve_percent":5}, operator)[0] == 403
            results["operator_administration"] = 403

        def verify_revoke():
            assert not read("points", operator)
            results["operator_points_after_revocation"] = 0

        def verify_privacy():
            results["privacy"] = privacy_evidence(camera["point_id"], other, span)
            put("mask-revision", read("points", admin)[0]["access_revision"])

        def verify_binding():
            users = read("users")["data"]
            bound = next(u for u in users if u["username"] == "observer")
            assert bound["subject"] == "desk-subject" and bound["issuer"] == ISSUER
            assert read("identity/provider")["data"]["enabled"]
            assert c.http("GET", "session/oidc/methods")[2]["oidc"]
            with browser_session("chrome", other, "/access") as (call, version):
                wait(call, "document.body.innerText.includes('desk-user')", "desktop-created user")
                button(call, "Вход")
                wait(call, "document.body.innerText.includes('desk-subject')", "external account")
                capture(call, "chrome", "external-account")
                button(call, "Аудит")
                wait(call, "document.querySelector('fieldset li details')", "access audit")
                wait(call, "Array.from(document.querySelectorAll('dd')).some(e => e.textContent === 'Десктоп')", "desktop client in audit")
                capture(call, "chrome", "access-audit")
                results["chrome"] = version
            console("bind-identity", bound["id"], ISSUER, "console-subject")

        def low_space():
            root = playback.ROOT
            stats = os.statvfs(root)
            assert stats.f_blocks * stats.f_frsize == 64 * 1024**2
            with (root / "pressure").open("wb") as stream:
                os.posix_fallocate(stream.fileno(), 0, int((stats.f_bavail - stats.f_blocks * .24) * stats.f_frsize))
            c.wait_for(lambda: read("storage/volumes")["volume"]["state"] == "low_space", "reserve warning")
            results["volume_pressure"] = "low_space"

        def stop_recorder():
            (playback.ROOT / "pressure").unlink()
            c.stop(recorder)
            assert read("storage/volumes")["volume"] is None
            results["recorder_offline"] = True

        def check_final():
            status, _, data = c.http("POST", BASE + "audit/search", {}, other)
            assert status == 200
            results["audit_actions"] = sorted({r["action"] for r in data["data"]})
            identity = [r for r in data["data"] if r["action"].startswith("external_identities.")]
            assert {r["client"] for r in identity} >= {"desktop", "console"}
            results["binding_clients"] = sorted({r["client"] for r in identity})
            stored = read("storage/volumes")
            assert (stored["days"], stored["reserve_percent"]) == (1, 21)
            results["retention_days"], results["reserve_percent"] = stored["days"], stored["reserve_percent"]
            (report / "administration.json").write_text(json.dumps(results, indent=2) + "\n")
        while monotonic() < deadline:
            approve(operator if (shared / "login-operator").exists() else admin)
            stage("other-edit", lambda: console("create-user", "concurrent", "operator"))
            stage("granted", verify_grant)
            stage("live-access", lambda: put("live-revision", read("points", operator)[0]["access_revision"]))
            stage("revoked", verify_revoke)
            stage("masked", verify_privacy)
            stage("bound", verify_binding)
            stage("low-space", low_space)
            stage("offline", stop_recorder)
            if (shared / "window-finished").exists():
                check_final()
                return
            sleep(.05)
        raise TimeoutError("Desktop administration")

if __name__ == "__main__":
    run()
