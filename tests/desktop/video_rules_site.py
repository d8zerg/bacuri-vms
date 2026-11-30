"""Exercise rule simulation, concurrent publication and duplicate camera events on an isolated site."""
from contextlib import ExitStack
import json
import os
from pathlib import Path
import shutil
import subprocess
from time import monotonic, sleep, time
import uuid

from commissioning_site import approve, c, configure, playback, put, report, serve, shared, streams
from commissioning import discover, profiles


def run():
    for name, role in (("installer", "administrator"), ("peer", "administrator"), ("desk", "operator")):
        subprocess.run([c.CORE, "create-user", name, role], input=c.PASSWORD + "\n", text=True, check=True)
    with ExitStack() as stack:
        cert, key = Path(os.environ["BACURI_TLS_CERT"]), Path(os.environ["BACURI_TLS_KEY"])
        device, _ = stack.enter_context(serve(cert, key, multicast=True))
        configure(device)
        stack.enter_context(streams(cert, key, c.BIN / "tests/fixtures"))
        for command in (c.CORE, playback.MEDIA):
            argv = [command, "serve"] if command == c.CORE else [command]
            stack.callback(c.stop, subprocess.Popen(argv))
        c.wait_for(lambda: c.http("GET", "session")[0] == 401, "site")
        admin, peer, viewer = (c.login(name) for name in ("installer", "peer", "desk"))
        status, info = profiles(admin, discover(admin), device.password)
        assert status == 200, info.get("code")
        base = f"sites/{c.SITE}/"
        status, _, cam = c.http("POST", base + "cameras", {
            "name": "Склад", "main_url": info["profiles"][0]["url"], "secondary_url": info["profiles"][1]["url"],
            "credentials": {"username": "fixture", "password": device.password}, "onvif_selection": info["selection"]
        }, {**admin, "Idempotency-Key": str(uuid.uuid4())})
        assert status == 201, cam.get("code")
        point = cam["point_id"]
        subprocess.run([c.CORE, "grant-point", "desk", point], check=True)
        path = base + f"points/{point}/video-rule"
        assert c.http("GET", path, headers=viewer)[0] == 403
        policy = {"scope": "point", "target": point, "priority": 50, "revision": "0",
                  "rule": {"continuous": False, "event": False, "manual": True, "audio": False,
                           "pre": 0, "post": 1, "days": None, "zone": "UTC", "schedule": []}}
        assert c.http("PUT", base + f"recording-policies/{uuid.uuid4()}", policy, admin)[0] == 200
        block = playback.fixture(cam, 0, 320, [(255, 0, 0), (0, 255, 0)])
        stack.callback(c.stop, subprocess.Popen([c.RECORDER], env={**os.environ, "BACURI_KEY_FILE": str(c.ROOT / "recorder.key")}))
        c.wait_for(lambda: c.query(f"SELECT 1 FROM bacuri_archive.motion_indexes WHERE block_id='{block['block_id']}' AND samples IS NOT NULL"), "reference index")
        shutil.copyfile(cert, shared / "site.crt")
        put("point", point)
        put("start", playback.utc(0))
        put("end", playback.utc(1))
        put("ready")
        deadline = monotonic() + 200
        while monotonic() < deadline:
            approve(viewer if (shared / "alarm-verified").exists() else admin)
            if (shared / "checked-trial").exists() and not (shared / "trial-isolated").exists():
                assert c.http("GET", path, headers=peer)[2] == {"revision": "0", "rule": None}
                assert c.query(f"SELECT count(*) FROM bacuri_events.alerts WHERE point_id='{point}'") == "0"
                put("trial-isolated")
            if (shared / "concurrent").exists() and not (shared / "concurrent-ready").exists():
                before = c.http("GET", path, headers=peer)[2]
                saved = before["rule"]
                assert before["revision"] == "1" and len(saved["include"]) == len(saved["exclude"]) == 1
                assert len(saved["line"]) == 4 and len(saved["schedule"]) == 1
                next_rule = {**saved, "cooldown": 11, "schedule": []}
                assert c.http("PUT", path, {"rule": next_rule, "revision": "1"}, peer)[0] == 200
                put("concurrent-ready")
            if (shared / "published").exists() and not (shared / "alarm-verified").exists():
                result = c.http("GET", path, headers=peer)[2]
                assert result["revision"] == "3" and result["rule"]["source"] == "onvif" and result["rule"]["enabled"]
                assert result["rule"]["cooldown"] == 11 and result["rule"]["line"] is None
                c.wait_for(lambda: device.active, "event subscription")
                offset = int(time() - playback.BASE.timestamp()) - 1
                playback.fixture(cam, offset, 320, [(255, 0, 0), (0, 255, 0)], seconds=6, frame_bits=8)
                stamp = playback.utc(offset + 3.2)
                sleep(max(0, playback.BASE.timestamp() + offset + 3.2 - time()))
                device.motion(stamp)
                device.motion(stamp)
                query = (f"SELECT count(*) FROM bacuri_events.alerts a JOIN bacuri_events.video_matches m "
                         f"USING(site_id,source_id,observation_id) WHERE m.point_id='{point}' AND m.revision=3")
                c.wait_for(lambda: c.query(query) == "1", "single rule alarm")
                assert c.http("PUT", path, {"revision": "3", "rule": result["rule"]}, viewer)[0] == 403
                alert = c.query(f"SELECT alert_id FROM bacuri_events.alerts WHERE point_id='{point}'")
                status, _, link = c.http("GET", base + f"alerts/{alert}/archive", headers=viewer)
                assert status == 200 and link["state"] == "ready" and link["point_id"] == point, link
                put("event-time", stamp)
                put("alert", alert)
                put("alarm-verified")
            if (shared / "window-finished").exists():
                assert (shared / "alarm-verified").exists() and c.query(query) == "1"
                work = c.http("GET", base + f"alerts/{alert}/work", headers=viewer)[2]
                assert work["rule"]["revision"] == "3" and work["result"] == "Ложная тревога"
                subprocess.run([c.CORE, "revoke-point", "desk", point], check=True)
                for endpoint in (f"alerts/{alert}/work", f"alerts/{alert}/archive"):
                    status, _, body = c.http("GET", base + endpoint, headers=viewer)
                    assert status in (403, 404) and not {"point_id", "rule", "position"}.intersection(body), status
                (report / "video-rules.json").write_text(json.dumps({
                    "trialIsolated": True, "publishedGeometryRevision": "1", "concurrentRevision": "2",
                    "publishedCameraEventRevision": "3", "alertsForRepeatedEvent": 1, "operatorWriteDenied": True,
                    "operatorResult": work["result"], "eventFrameOrdinal": 80, "revokedPointHidden": True
                }, indent=2) + "\n")
                return
            sleep(.05)
        raise TimeoutError("Native video rule editor")


if __name__ == "__main__":
    run()
