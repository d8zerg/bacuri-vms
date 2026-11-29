"""Drive the native map with an internal-only site, numbered archive frames and an RTSP source."""
from contextlib import ExitStack
import base64
import json
import os
from pathlib import Path
import shutil
import sqlite3
import subprocess
import time

from alerts_site import approve, c, camera, motion, playback, put, report, send, shared, snapshot
from maps import install

BASE = f"sites/{c.SITE}/maps"


def place(admin, point, plan, x, y):
    status, _, body = c.http("PUT", BASE + "/placement", {"plan_id": plan, "point_id": point, "x": x, "y": y}, admin)
    assert status == 204, body


def add_scene(admin, cam, ptz, hidden):
    install("current")
    image = base64.b64encode(Path("web/client/stories/floor.png").read_bytes()).decode()
    def floor(name):
        status, _, row = c.http("POST", BASE + "/plans", {"name": name, "png": image}, admin)
        assert status == 201, row
        return row["id"]
    plan = floor("Первый этаж")
    place(admin, cam["point_id"], None, 7.402, 43.723)
    place(admin, cam["point_id"], plan, .48, .48)
    place(admin, ptz["point_id"], plan, .69, .67)
    place(admin, hidden["point_id"], floor("Закрытый этаж"), .45, .45)
    assert c.http("PUT", BASE + "/calibration", {"point_id": cam["point_id"], "device_id": cam["id"],
                  "plan_id": plan, "bearing": 36, "hfov": 84}, admin)[0] == 204
    # Reproduce the last known position of an offline PTZ source.
    device = ptz["id"]
    cfg = json.dumps({"device_id": device, "ptz": True, "bearing": 20, "hfov": 65, "profile": "main",
                      "space": "degrees", "reference_pan": 0, "degrees_per_unit": 1})
    c.query(f"""UPDATE bacuri_inventory.configuration_versions SET settings=jsonb_set(settings,'{{onvif_control}}',
        '{{"PTZ":"fixture","profile":"main"}}'::jsonb) WHERE device_id='{device}';
        INSERT INTO bacuri_inventory.ptz_telemetry(site_id,device_id,revision,sample,observed_at,available,next_poll)
        SELECT site_id,device_id,desired_revision,'{{"pan":15,"space":"degrees"}}',now()-interval '1 minute',
        false,now()+interval '1 hour' FROM bacuri_inventory.configuration_progress WHERE device_id='{device}'
        ON CONFLICT(site_id,device_id) DO UPDATE SET sample=excluded.sample,observed_at=excluded.observed_at,
        revision=excluded.revision,next_poll=excluded.next_poll;
        UPDATE bacuri_maps.point_placements SET calibration='{cfg}' WHERE plan_id='{plan}' AND point_id='{ptz["point_id"]}'""")
    return plan


def run():
    for name, role in (("installer", "administrator"), ("desk", "operator")):
        subprocess.run([c.CORE, "create-user", name, role], input=c.PASSWORD + "\n", text=True, check=True)
    with ExitStack() as stack:
        def start(args, **kwargs):
            proc = subprocess.Popen(args, **kwargs)
            stack.callback(c.stop, proc)
            return proc

        start([c.BIN / "tests/fixtures/bacuri-vms-test-rtsp-camera"])
        start([c.CORE, "serve"])
        c.wait_for(lambda: c.http("GET", "session")[0] == 401, "HTTPS")
        admin, operator = c.login("installer"), c.login("desk")
        start([c.RECORDER], env={**os.environ, "BACURI_KEY_FILE": str(c.ROOT / "recorder.key")})
        start([playback.MEDIA])
        cam, ptz, hidden = [camera(name, admin) for name in ("Вход", "Камера двора", "Закрытая камера")]
        point = cam["point_id"]
        for p in (point, ptz["point_id"]):
            subprocess.run([c.CORE, "grant-point", "desk", p], check=True)
        playback.fixture(cam, 0, 320, [(255, 0, 0), (0, 255, 0)])
        def event(offset=640_000):
            send(motion(point, offset))
            return snapshot(operator)["items"][-1]["id"]
        put("event", event())
        put("point", point)
        put("ptz", ptz["point_id"])
        shutil.copyfile(os.environ["BACURI_TLS_CERT"], shared / "site.crt")
        put("ready")
        lock = None
        plan = None
        deadline = time.monotonic() + 220
        while time.monotonic() < deadline:
            approve(operator)
            if (shared / "install").exists() and not plan:
                plan = add_scene(admin, cam, ptz, hidden)
                actual = c.http("GET", BASE, headers=operator)[2]
                assert len(actual["regions"]) == len(actual["plans"]) == 1
                assert any(m.get("view", {}).get("state") == "stale" for m in actual["placements"]), actual
                put("plan", plan)
            if (shared / "incoming").exists() and not (shared / "new").exists():
                put("new", event(2_000_000))
            if (shared / "hold").exists() and not lock:
                lock = start(["psql", "-XAtq", "-v", "ON_ERROR_STOP=1"], stdin=subprocess.PIPE, stdout=subprocess.PIPE, text=True)
                lock.stdin.write("BEGIN; LOCK bacuri_archive.blocks IN SHARE MODE; SELECT 'locked';\n")
                lock.stdin.flush()
                assert lock.stdout.readline().strip() == "locked"
                def unregistered():
                    with sqlite3.connect(playback.ROOT / "journal.db") as db:
                        return db.execute("""SELECT manifest_json->>'begin_utc_us',manifest_json->>'end_utc_us'
                            FROM committed_blocks WHERE registered_at_utc_us IS NULL AND manifest_json->>'point_id'=?
                            AND manifest_json->>'$.time.basis'='source_clock' ORDER BY 1 DESC LIMIT 1""", (point,)).fetchone()
                begin, end = c.wait_for(unregistered, "awaiting publication")
                pending = event((begin + end) // 2 - playback.ORIGIN_US)
                result = c.http("GET", f"sites/{c.SITE}/alerts/{pending}/archive", headers=operator)[2]
                assert result["state"] == "pending_catalog", result
                put("pending", pending)
            if (shared / "release").exists() and not (shared / "released").exists():
                lock.stdin.write("COMMIT;\n\\q\n")
                lock.stdin.flush()
                put("released")
            if (shared / "remove").exists() and not (shared / "removed").exists():
                c.query(f"DELETE FROM bacuri_maps.point_placements WHERE plan_id='{plan}'")
                put("removed")
            if (shared / "window-finished").exists():
                if (shared / "removed").exists():
                    evidence = {"visibleRegions": len(actual["regions"]), "visiblePlans": len(actual["plans"]),
                                "pendingCatalog": result["state"], "catalogReleased": (shared / "released").exists()}
                    (report / "map-site.json").write_text(json.dumps(evidence, indent=2))
                return
            time.sleep(.04)
        raise TimeoutError("Native map scenario")


if __name__ == "__main__":
    run()
