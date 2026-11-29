"""Coordinate a native desktop window, a second administrator and the browser on one isolated site."""
from contextlib import ExitStack
from datetime import datetime, timedelta
import json
import os
from pathlib import Path
import shutil
import subprocess
import sys
from time import monotonic, sleep
from urllib.parse import parse_qs, urlencode, urlsplit
from urllib.request import urlopen

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "cameras"))
from commissioning import browser_session, c, cameras, capture, configure, js, playback, serve, streams, wait

shared = Path(os.environ["BACURI_COMMISSION_RUNTIME"])
report = Path(os.environ["BACURI_WORKSPACE_RESULTS"])


def put(name, value="ok"):
    tmp = shared / (name + ".part")
    tmp.write_text(value)
    tmp.replace(shared / name)


def approve(admin):
    uri = shared / "url"
    if not uri.exists() or not uri.stat().st_size:
        return
    bits = parse_qs(urlsplit(uri.read_text()).query)
    redirect = bits["redirect_uri"][0]
    assert urlsplit(redirect).hostname == "127.0.0.1"
    status, _, result = c.http("POST", "session/desktop/codes", {
        "code_challenge": bits["code_challenge"][0], "code_challenge_method": "S256", "redirect_uri": redirect,
    }, headers=admin)
    assert status == 201, status
    uri.unlink()
    with urlopen(redirect + "?" + urlencode({"state": bits["state"][0], "code": result["code"]}), timeout=5) as response:
        assert response.status == 200


def browser_check(admin, evidence):
    camera, = cameras(admin)
    assert camera["point_id"] == evidence["point"] and camera["id"] == evidence["device"]
    assert camera["desired_revision"] == camera["applied_revision"] == evidence["revision"]
    with browser_session("chrome", admin, "/cameras") as (call, version):
        wait(call, "document.body.innerText.includes(arguments[0])", "camera catalogue", camera["name"])
        frames = {}
        for key, width in [("previous", 1280), ("current", 640)]:
            # The native position is rounded down to milliseconds. Stay inside the decoded 25 fps frame.
            at = datetime.fromisoformat(evidence[key]) + timedelta(milliseconds=1)
            query = urlencode({"site": c.SITE, "point": camera["point_id"], "mode": "archive", "at": at.isoformat(timespec="milliseconds").replace("+00:00", "Z")})
            call("POST", "/url", {"url": c.ORIGIN + "/monitor?" + query})
            wait(call, "document.querySelector('video')?.videoWidth === arguments[0] && document.querySelector('video').readyState >= 2",
                 key + " archive frame", width)
            frames[key] = js(call, "const v=document.querySelector('video');return [v.videoWidth,v.videoHeight]")
            capture(call, "chrome", key + "-recording")
            print(f"Chrome {version}: {key} recording, {width}px", flush=True)
        # Read the configuration through the authenticated browser session used for playback.
        values = call("POST", "/execute/async", {"script": """
          const [path, done] = arguments;
          fetch(path).then(r => r.json()).then(c => done([c.point_id, c.id, c.desired_revision, c.applied_revision]));
        """, "args": [f"/api/v1/sites/{c.SITE}/cameras/{camera['id']}"]})
        assert values == [evidence["point"], evidence["device"], evidence["revision"], evidence["revision"]]
        return {"version": version, "frames": frames, "applied_revision": values[-1]}


def run():
    cert = Path(os.environ["BACURI_TLS_CERT"])
    key = Path(os.environ["BACURI_TLS_KEY"])
    for user in ("installer", "second-installer"):
        subprocess.run([c.CORE, "create-user", user, "administrator"], input=c.PASSWORD + "\n", text=True, check=True)
    with ExitStack() as stack:
        def start(argv, **kwargs):
            process = subprocess.Popen(argv, **kwargs)
            stack.callback(lambda: c.stop(process) if process.poll() is None else None)
            return process
        start([c.CORE, "serve"])
        c.wait_for(lambda: c.http("GET", "session")[0] == 401, "site HTTPS")
        admin, other = c.login("installer"), c.login("second-installer")
        device, _ = stack.enter_context(serve(cert, key, multicast=True))
        configure(device, replacement=True)
        correct = device.base
        device.base = correct.replace("localhost", "127.0.0.1")
        stack.enter_context(streams(cert, key, c.BIN / "tests/fixtures", audio=True))
        start([c.RECORDER], env={**os.environ, "BACURI_KEY_FILE": str(c.ROOT / "recorder.key")})
        start([playback.MEDIA])
        shutil.copyfile(cert, shared / "site.crt")
        put("password", device.password)
        put("ready")
        deadline = monotonic() + 300
        while monotonic() < deadline:
            approve(admin)
            if (shared / "correct-host").exists() and not (shared / "host-ready").exists():
                device.base = correct
                put("host-ready")
            if (shared / "edit").exists() and not (shared / "edited").exists():
                first, = cameras(other)
                path = f"sites/{c.SITE}/cameras/{first['id']}"
                status, headers, row = c.http("GET", path, headers=other)
                assert status == 200
                status, _, _ = c.http("PUT", path, {"name": "Concurrent edit", "main_url": row["main_url"],
                                      "secondary_url": row["secondary_url"]}, {**other, "If-Match": headers["ETag"]})
                assert status == 200
                put("edited")
            if (shared / "evidence.json").exists():
                evidence = json.loads((shared / "evidence.json").read_text())
                evidence["browser"] = browser_check(admin, evidence)
                (report / "recordings.json").write_text(json.dumps(evidence, indent=2) + "\n")
                return
            sleep(.05)
        raise TimeoutError("Desktop commissioning")


if __name__ == "__main__":
    run()
