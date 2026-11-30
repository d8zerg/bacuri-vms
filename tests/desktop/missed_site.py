"""Check a real alert, camera-only observations and dense history on an isolated site."""
from contextlib import ExitStack
import json
import os
import shutil
import subprocess
from time import monotonic, sleep
import uuid

from alerts_site import BASE, approve, c, camera, motion, playback, put, send, shared


def observations(point, stamp_us, count):
    source = str(uuid.uuid4())
    return c.query(f"""
        INSERT INTO bacuri_events.observations
        (site_id,source_id,observation_id,type,schema_version,point_id,binding_revision,origin,
         observed_at_utc_us,received_at_utc_us,time_basis,attributes)
        SELECT '{c.SITE}','{source}',gen_random_uuid(),'motion',1,'{point}',1,'onvif',
               {stamp_us},{stamp_us},'reception','{{"topic":"Motion"}}'::jsonb
        FROM generate_series(1,{count}) RETURNING observation_id
    """).splitlines()


def run():
    for name, role in (("installer", "administrator"), ("desk", "operator"), ("limited", "operator")):
        subprocess.run([c.CORE, "create-user", name, role], input=c.PASSWORD + "\n", text=True, check=True)
    with ExitStack() as stack:
        for args in ([c.BIN / "tests/fixtures/bacuri-vms-test-rtsp-camera"], [c.CORE, "serve"], [playback.MEDIA]):
            stack.callback(c.stop, subprocess.Popen(args))
        c.wait_for(lambda: c.http("GET", "session")[0] == 401, "site")
        admin, desk = (c.login(name) for name in ("installer", "desk"))
        cameras = [camera("Въезд", admin)]
        for number in range(2, 18):
            if number == 16:
                cameras.append(camera("Камера 16", admin))
                continue
            status, _, row = c.http("POST", BASE + "/cameras",
                                    {"name": f"Камера {number:02}", "main_url": f"rtsp://127.0.0.1:8554/off{number}",
                                     "secondary_url": f"rtsp://127.0.0.1:8554/sub{number}"},
                                    {**admin, "Idempotency-Key": str(uuid.uuid4())})
            assert status == 201, row
            cameras.append(row)
        points = [cam["point_id"] for cam in cameras[:16]]
        for point in points:
            subprocess.run([c.CORE, "grant-point", "desk", point], check=True)
        main = points[0]
        playback.fixture(cameras[0], 0, 320, [(255, 0, 0), (0, 255, 0)])
        stack.callback(c.stop, subprocess.Popen([c.RECORDER], env={**os.environ,
            "BACURI_KEY_FILE": str(c.ROOT / "recorder.key")}))
        mark = motion(main, 640000)
        send(mark)
        put("reference", mark["observationId"])
        put("at", playback.utc(.64))
        for point in points[1:]:
            observations(point, playback.ORIGIN_US + 680000, 1)
        hidden = cameras[16]["point_id"]
        observations(hidden, playback.ORIGIN_US + 680000, 1)
        layout = str(uuid.uuid4())
        assert c.http("PUT", f"{BASE}/monitor-layouts/{layout}", {"name": "Периметр", "shared": True,
                      "points": points, "revision": "0"}, admin)[0] == 200
        put("layout", layout)
        put("point", main)
        put("other", points[-1])
        # A time-only continuation would skip the 257th observation at the same instant.
        dense_at = playback.ORIGIN_US - 7200000000
        ids = set(observations(main, dense_at, 263))
        search = {"events_only": True, "points": [main], "interval": playback.interval(-7201,-7199)}
        route = BASE + "/archive-search"
        page = c.http("POST", route, search, desk)[2][0]
        assert len(page["events"]) == 256 and not page["frames"] and not page["hits"]
        following = c.http("POST", route, {**search, "after_event": page["next_event"]}, desk)[2][0]
        assert {e["id"] for e in page["events"] + following["events"]} == ids and "next_event" not in following
        assert c.http("POST", route, {**search, "points": [hidden]}, desk)[2] == []
        limited = c.login("limited")
        lower = playback.ORIGIN_US + 650000
        c.query(f"INSERT INTO bacuri_access.scoped_grants SELECT gen_random_uuid(),'{c.SITE}',user_id,"
                f"'{points[1]}',NULL,'view',{lower},{lower + 50000} FROM bacuri_access.local_users "
                "WHERE username='limited'")
        allowed = c.http("POST", route, {"events_only": True, "points": points[:2],
                         "interval": playback.interval(0,1)}, limited)[2]
        assert len(allowed) == 1 and allowed[0]["point_id"] == points[1] and len(allowed[0]["events"]) == 1
        c.query(f"INSERT INTO bacuri_access.privacy_policies(site_id,point_id,live,archive,thumbnail,export) "
                f"VALUES('{c.SITE}','{main}',false,true,true,false)")
        masked = c.http("POST", route, {"events_only": True, "points": [main],
                        "interval": playback.interval(0,1)}, desk)[2][0]["events"]
        assert len(masked) == 1 and masked[0]["alert_id"] and "metadata" not in masked[0]
        c.query(f"DELETE FROM bacuri_access.privacy_policies WHERE site_id='{c.SITE}' AND point_id='{main}'")
        shutil.copyfile(os.environ["BACURI_TLS_CERT"], shared / "site.crt")
        put("ready")
        deadline = monotonic() + 180
        while monotonic() < deadline and not (shared / "window-finished").exists():
            approve(desk)
            if (shared / "stamps").exists() and not (shared / "event-ids").exists():
                stamps = json.loads((shared / "stamps").read_text())
                put("event-ids", json.dumps([observations(main, ms * 1000, 1)[0] for ms in stamps]))
            if (shared / "revoke").exists() and not (shared / "revoked").exists():
                subprocess.run([c.CORE, "revoke-point", "desk", main], check=True)
                put("revoked")
            sleep(.03)
        assert (shared / "completed").is_file()


if __name__ == "__main__":
    run()
