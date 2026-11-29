"""Check desktop fleet receipts and policy revisions with an independent browser and recorder."""

from contextlib import ExitStack
import json
import os
from pathlib import Path
import shutil
import subprocess
from time import monotonic, sleep
import uuid

from commissioning_site import approve, browser_session, c, cameras, put, report, serve, shared, streams
from commissioning import SITE, discover, profiles
from batches import request


def browser_request(call, method, path, body=None, etag=None):
    result = call("POST", "/execute/async", {"args": [method, "/api/v1/" + path, body, etag], "script": """
        const [method, path, body, tag, done] = arguments;
        (async () => {
            const session = await (await fetch('/api/v1/session')).json();
            const headers = {'Content-Type':'application/json','X-CSRF-Token':session.csrf_token};
            if (tag) headers['If-Match'] = tag;
            const res = await fetch(path, {method, headers, body: body ? JSON.stringify(body) : undefined});
            done([res.status, res.headers.get('ETag'), await res.json()]);
        })().catch(e => done([0,null,String(e)]));
    """})
    assert result[0] == 200, (method, path, result[0])
    return result[1:]


def run():
    cert, key = Path(os.environ["BACURI_TLS_CERT"]), Path(os.environ["BACURI_TLS_KEY"])
    subprocess.run([c.CORE, "create-user", "installer", "administrator"], input=c.PASSWORD + "\n",
                   text=True, check=True)
    with ExitStack() as stack:
        def start(args, **kwargs):
            process = subprocess.Popen(args, **kwargs)
            stack.callback(lambda: c.stop(process) if process.poll() is None else None)

        start([c.CORE, "serve"])
        c.wait_for(lambda: c.http("GET", "session")[0] == 401, "site")
        admin, independent = c.login("installer"), c.login("installer")
        device, _ = stack.enter_context(serve(cert, key, multicast=True))
        device.model, device.services = "Encoder", ["Media", "Imaging"]
        channels = ["channel1", "channel2", "channel3"]
        device.sources = {ch + "/" + p: ch for ch in channels for p in ("main", "sub")}
        device.tokens = {t: (1280,720) if t.endswith("main") else (640,360) for t in device.sources}
        device.brightness = dict.fromkeys(channels, 30)
        stack.enter_context(streams(cert, key, c.BIN / "tests/fixtures", audio=True))
        start([c.RECORDER], env={**os.environ, "BACURI_KEY_FILE": str(c.ROOT / "recorder.key")})
        code, info = profiles(admin, discover(admin), device.password)
        assert code == 200
        first = SITE + "/camera-batches/" + str(uuid.uuid4())
        for channel in channels:
            item = first + "/" + str(uuid.uuid4())
            request("PUT", item, admin, {"selection":info["selection"], "channel":channel, "name":channel,
                                         "record_quality":"high", "username":"fixture", "password":device.password})
            assert request("POST", item + "/apply", admin)["state"] == "saved"
        c.wait_for(lambda: all(r["state"] == "applied" for r in cameras(admin)), "three cameras recording")
        group_path = SITE + "/resource-groups"
        _, headers, _ = c.http("GET", group_path, headers=admin)
        request("POST", group_path, {**admin, "If-Match":headers["ETag"]},
                {"name":"Entrances", "points":[r["point_id"] for r in cameras(admin)]})
        shutil.copyfile(cert, shared / "site.crt")
        put("password", device.password)
        put("ready")
        evidence = {}
        deadline = monotonic() + 240
        while monotonic() < deadline:
            approve(admin)
            if (shared / "interrupt").exists() and not (shared / "interrupted").exists():
                call, version = stack.enter_context(browser_session("chrome", independent, "/cameras"))
                evidence["browser"] = version
                _, templates = browser_request(call, "GET", SITE + "/camera-templates")
                assert len(templates) == 1 and templates[0]["name"] == "Entrances"
                camera = next(r for r in cameras(admin) if r["name"] == "channel3")
                path = SITE + "/cameras/" + camera["id"]
                tag, row = browser_request(call, "GET", path)
                browser_request(call, "PUT", path, {k: row[k] for k in ("main_url", "secondary_url")} |
                                {"name":"Browser edit"}, tag)
                device.disconnected.add("channel2")
                put("interrupted")
            if (shared / "reconnect").exists() and not (shared / "reconnected").exists():
                device.disconnected.clear()
                put("reconnected")
            if (shared / "edit-policy").exists() and not (shared / "policy-edited").exists():
                path = SITE + "/recording-policies"
                _, catalog = browser_request(call, "GET", path)
                policy, = catalog["policies"]
                assert policy["scope"] == "group" and policy["rule"]["schedule"] == [{"day":1,"start":540,"end":1140}]
                assert policy["rule"]["event"] and policy["rule"]["audio"] and len(catalog["effective"]) == 3
                body = {k:policy[k] for k in ("scope","target","rule","priority","revision")}
                _, policy = browser_request(call, "PUT", path + "/" + policy["id"], {**body, "priority":45})
                evidence["browserPolicyRevision"] = policy["revision"]
                put("policy-edited")
            if (shared / "window-finished").exists():
                _, batches = browser_request(call, "GET", SITE + "/camera-batches")
                recent = next(b for b in batches if not first.endswith(b["id"]))
                path = SITE + "/camera-batches/" + recent["id"]

                def confirmed():
                    _, receipts = browser_request(call, "GET", path)
                    return all(r["current"]["state"] == "applied" and
                               r["current"]["applied_revision"] == r["current"]["desired_revision"] for r in receipts)

                c.wait_for(confirmed, "recorder acknowledged retry, rollback and independent edit")
                _, rows = browser_request(call, "GET", path)
                evidence["channels"] = {
                    r["camera"]["channel_token"]: {k: r[k] for k in ("state", "revision", "error", "current") if k in r}
                    for r in rows
                }
                rolled_back = evidence["channels"]["channel1"]
                assert rolled_back["state"] == "rolled_back" and rolled_back["current"]["applied_revision"] == "3"
                assert evidence["channels"]["channel2"]["current"]["applied_revision"] == "2"
                assert evidence["channels"]["channel3"]["error"] == "revision_conflict"
                assert not browser_request(call, "GET", SITE + "/recording-policies")[1]["policies"]
                (report / "fleet.json").write_text(json.dumps(evidence,indent=2) + "\n")
                return
            sleep(.05)
        raise TimeoutError("Desktop fleet workflow")


if __name__ == "__main__":
    run()
