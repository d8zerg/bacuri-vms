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


def wall_sessions(expected):
    def matching():
        rows = c.query("SELECT point_id, presentation->>'profile', id FROM bacuri_media_sessions.media_sessions "
                       "WHERE begin_us IS NULL AND NOT closed").splitlines()
        sessions = {(point, profile): session for point, profile, session in (row.split("|") for row in rows)}
        return sessions if len(rows) == len(expected) and sessions.keys() == expected else None
    return c.wait_for(matching, "active wall camera profiles")


def add_scene(admin, cam, ptz, hall, exit_camera, hidden):
    install("current")
    image = base64.b64encode(Path("web/client/stories/floor.png").read_bytes()).decode()
    def floor(name):
        status, _, row = c.http("POST", BASE + "/plans", {"name": name, "png": image}, admin)
        assert status == 201, row
        return row["id"]
    plan = floor("Первый этаж")
    place(admin, cam["point_id"], None, 7.402, 43.723)
    place(admin, cam["point_id"], plan, .48, .48)
    place(admin, ptz["point_id"], plan, .72, .48)
    place(admin, hall["point_id"], plan, .72, .76)
    place(admin, exit_camera["point_id"], plan, .48, .76)
    place(admin, hidden["point_id"], floor("Закрытый этаж"), .45, .45)
    for camera_row in (cam, hall, exit_camera):
        assert c.http("PUT", BASE + "/calibration", {"point_id": camera_row["point_id"],
                      "device_id": camera_row["id"], "plan_id": plan, "bearing": 0, "hfov": 84}, admin)[0] == 204
    # Reproduce the last known position of an offline PTZ source.
    device = ptz["id"]
    cfg = json.dumps({"device_id": device, "ptz": True, "bearing": 0, "hfov": 65, "profile": "main",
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
    for name, role in (("installer", "administrator"), ("desk", "operator"), ("peer", "operator")):
        subprocess.run([c.CORE, "create-user", name, role], input=c.PASSWORD + "\n", text=True, check=True)
    with ExitStack() as stack:
        def start(args, **kwargs):
            proc = subprocess.Popen(args, **kwargs)
            stack.callback(c.stop, proc)
            return proc

        start([c.BIN / "tests/fixtures/bacuri-vms-test-rtsp-camera"])
        start([c.CORE, "serve"])
        c.wait_for(lambda: c.http("GET", "session")[0] == 401, "HTTPS")
        admin, operator, peer = c.login("installer"), c.login("desk"), c.login("peer")
        start([c.RECORDER], env={**os.environ, "BACURI_KEY_FILE": str(c.ROOT / "recorder.key")})
        start([playback.MEDIA])
        cam, ptz, hall, exit_camera, unplaced, hidden = [camera(name, admin) for name in
            ("Вход", "Камера двора", "Коридор", "Выход", "Без размещения", "Закрытая камера")]
        point = cam["point_id"]
        for row in (cam, ptz, hall, exit_camera, unplaced):
            for account in ("desk", "peer"):
                subprocess.run([c.CORE, "grant-point", account, row["point_id"]], check=True)
        for row, color in zip((cam, ptz, hall, exit_camera), ((0, 255, 0), (56, 100, 240), (244, 196, 32), (220, 96, 50))):
            playback.fixture(row, 0, 320, [(255, 0, 0), color])
        def event(offset=640_000):
            send(motion(point, offset))
            return snapshot(operator)["items"][-1]["id"]
        put("event", event())
        put("point", point)
        put("ptz", ptz["point_id"])
        put("hall", hall["point_id"])
        put("exit", exit_camera["point_id"])
        put("unplaced", unplaced["point_id"])
        shutil.copyfile(os.environ["BACURI_TLS_CERT"], shared / "site.crt")
        put("ready")
        lock = None
        plan = None
        hover_session = None
        strip_sessions = []
        exit_profile = (exit_camera["point_id"], "secondary")
        shared_session = None
        deadline = time.monotonic() + 240
        while time.monotonic() < deadline:
            approve(operator)
            if (shared / "install").exists() and not plan:
                plan = add_scene(admin, cam, ptz, hall, exit_camera, hidden)
                actual = c.http("GET", BASE, headers=operator)[2]
                assert len(actual["regions"]) == len(actual["plans"]) == 1
                assert any(m.get("view", {}).get("state") == "stale" for m in actual["placements"]), actual
                put("plan", plan)
            if (shared / "hover-ready").exists() and not hover_session:
                hover_session = c.query(f"SELECT id FROM bacuri_media_sessions.media_sessions "
                                        f"WHERE point_id='{point}' AND begin_us IS NULL AND NOT closed")
                assert hover_session and "\n" not in hover_session, hover_session
                put("hover-session")
            if (shared / "hover-left").exists() and not (shared / "hover-released").exists():
                assert hover_session
                c.wait_for(lambda: c.query(f"SELECT id FROM bacuri_media_sessions.media_sessions "
                                           f"WHERE id='{hover_session}' AND NOT closed") == "",
                           "map hover session released")
                put("hover-released")
            if (shared / "revoke-strip-camera").exists() and not (shared / "strip-camera-revoked").exists():
                strip_sessions = c.query("SELECT point_id FROM bacuri_media_sessions.media_sessions "
                                        "WHERE begin_us IS NULL AND NOT closed").splitlines()
                assert strip_sessions == [point], strip_sessions
                subprocess.run([c.CORE, "revoke-point", "desk", ptz["point_id"]], check=True)
                put("strip-camera-revoked")
            if (shared / "restore-strip-camera").exists() and not (shared / "strip-camera-restored").exists():
                subprocess.run([c.CORE, "grant-point", "desk", ptz["point_id"]], check=True)
                put("strip-camera-restored")
            if (shared / "wall-cold-switch").exists() and not (shared / "wall-session-cold").exists():
                wall_sessions({(point, "main"), (hall["point_id"], "secondary")})
                put("wall-session-cold")
            if (shared / "wall-before-switch").exists() and not shared_session:
                shared_session = wall_sessions({(point, "main"), exit_profile})[exit_profile]
                put("wall-session-saved")
            if (shared / "wall-after-switch").exists() and not (shared / "wall-session-shared").exists():
                assert wall_sessions({(exit_camera["point_id"], "main"), exit_profile})[exit_profile] == shared_session
                put("wall-session-shared")
            if (shared / "wall-left-shared").exists() and not (shared / "wall-session-released").exists():
                assert wall_sessions({(ptz["point_id"], "main"), exit_profile})[exit_profile] == shared_session
                put("wall-session-released")
            if (shared / "override").exists() and not (shared / "override-ready").exists():
                endpoint = BASE + "/neighbor"
                link = {"point_id": point, "direction": "right", "target_point_id": exit_camera["point_id"]}
                assert c.http("PUT", endpoint, link, operator)[0] == 403
                assert c.http("PUT", endpoint, {**link, "target_point_id": unplaced["point_id"]}, admin)[0] == 404
                assert c.http("PUT", endpoint, {**link, "target_point_id": point}, admin)[0] == 400
                assert c.http("PUT", endpoint, link, admin)[0] == 204
                private = {**link, "direction": "up", "target_point_id": hidden["point_id"]}
                assert c.http("PUT", endpoint, private, admin)[0] == 204
                assert len(c.http("GET", BASE, headers=admin)[2]["neighbors"]) == 2
                assert c.http("GET", BASE, headers=peer)[2]["neighbors"] == [link]
                put("override-ready")
            if (shared / "clear-override").exists() and not (shared / "override-cleared").exists():
                assert c.http("PUT", BASE + "/neighbor",
                              {"point_id": point, "direction": "right", "target_point_id": None}, admin)[0] == 204
                assert c.http("GET", BASE, headers=peer)[2]["neighbors"] == []
                put("override-cleared")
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
                                "pendingCatalog": result["state"], "catalogReleased": (shared / "released").exists(),
                                "hoverSessionReleased": (shared / "hover-released").exists(),
                                "sharedManualNeighbor": (shared / "override-ready").exists(),
                                "automaticNeighborRestored": (shared / "override-cleared").exists(),
                                "liveSessionsWithNeighborStrip": len(strip_sessions),
                                "wallSecondarySessionReused": (shared / "wall-session-shared").exists(),
                                "wallPreviousMainReleased": (shared / "wall-session-released").exists(),
                                "neighborAccessRestored": (shared / "strip-camera-restored").exists()}
                    (report / "map-site.json").write_text(json.dumps(evidence, indent=2))
                return
            time.sleep(.04)
        raise TimeoutError("Native map scenario")


if __name__ == "__main__":
    run()
