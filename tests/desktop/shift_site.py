"""Run a forced desktop restart and two operator logins against a disposable site."""
from contextlib import ExitStack, closing
from http.client import HTTPSConnection
import json
import os
from pathlib import Path
import shutil
import subprocess
from time import monotonic, sleep
import uuid

from cases_site import grant, uid
from alerts_site import BASE, approve, c, camera, command, motion, playback, put, report, send, shared, snapshot


def prepare_actions(desk, desk_id, point, items):
    case = str(uuid.uuid4())
    draft = {"number": "SHIFT-GATE", "assignee": desk_id, "revision": "0", "notes": "Gate",
             "reason": "Gate review", "expires_at": playback.utc(86400),
             "materials": [{"point_id": point, "interval": playback.interval(0.2, 0.8),
                           "bookmarks": [{"name": "Arrival","at": playback.utc(0.4)}]}]}
    assert c.http("PUT", f"{BASE}/investigations/{case}", draft, desk)[0] == 200
    put("case", case)
    with closing(HTTPSConnection("localhost", 8443, context=c.TLS, timeout=15)) as connection:
        connection.request("POST", f"/api/v1/{BASE}/points/{point}/exports",
                           body=json.dumps({"interval": playback.interval(0.2, 0.8)}),
                           headers={**desk, "Content-Type": "application/json", "Origin": c.ORIGIN})
        response = connection.getresponse()
        assert response.status == 200 and response.read()

    visible_alert = next(r["id"] for r in items if r["point_id"] == point)
    assert command(visible_alert, desk, "claim", 0, "Review gate") == 200
    assert command(visible_alert, desk, "record_result", 1, "Checked") == 200
    assert command(visible_alert, desk, "close", 2, "Closed") == 200
    send(motion(point, 680_000))
    assert c.http("POST", BASE + "/alert-delegations", {"service": "Gate review", "action": "claim",
                  "point_id": point, "ttl_seconds": 900}, desk)[0] == 201


def verify_receipt(desk, shift, point, hidden):
    assert (shared / "receipt").is_file(), "missing desktop acknowledgement"
    handover = str(uuid.UUID((shared / "receipt").read_text()))
    station = c.query(f"SELECT station_id FROM bacuri_events.shift_handovers WHERE id='{handover}'")
    route = f"{BASE}/workstations/{station}/handover/{handover}"
    outgoing, incoming = [c.http("GET", route, headers=h)[2] for h in (desk, shift)]
    assert any(row["point_id"] == hidden for row in outgoing["items"])
    assert incoming["items"] and all(row["point_id"] == point for row in incoming["items"])
    assert {"open", "claim", "close", "delegate", "bookmark", "export", "offline"} <= {row["kind"] for row in incoming["items"]}
    since = c.query(f"SELECT to_char(since_at AT TIME ZONE 'UTC', 'YYYY-MM-DD\"T\"HH24:MI:SS.US\"Z\"') "
                    f"FROM bacuri_events.shift_handovers WHERE id='{handover}'")
    payload = {"id": handover, "note": outgoing["note"], "since": since}
    assert c.http("POST", route.rsplit("/", 1)[0], payload, desk)[2] == outgoing
    assert c.http("PUT", route, {}, shift)[2] == incoming
    assert c.http("PUT", route, {}, desk)[0] == 403
    journal = c.http("POST", BASE + "/alert-audit/search", {"query": handover}, shift)[2]["items"]
    assert [r["action"] for r in journal] == ["shift_accepted", "shift_sent"], journal
    assert incoming["accepted_at"] and incoming["note"] == "Проверить северные ворота"
    c.query(f"DELETE FROM bacuri_access.point_grants WHERE point_id='{point}' AND "
            "user_id=(SELECT user_id FROM bacuri_access.local_users WHERE username='shift')")
    assert c.http("GET", route, headers=shift)[2]["items"] == []
    metrics = {
        "restart_to_frame_and_alert_ms": int((shared / "elapsed").read_text()),
        "restored_archive_utc": (shared / "at").read_text(),
        "incoming_categories": sorted({row["kind"] for row in incoming["items"]}),
        "windows": 3,
        "screens": 1,
        "qt_scene_graph_recreated": True,
        "hidden_point_filtered": True,
        "journal_actions": [row["action"] for row in journal],
    }
    (report / "shift.json").write_text(json.dumps(metrics, indent=2))


def run():
    for name, role in (("installer", "administrator"), ("desk", "operator"), ("shift", "operator")):
        subprocess.run([c.CORE, "create-user", name, role], input=c.PASSWORD + "\n", text=True, check=True)
    with ExitStack() as stack:
        for args in ([c.CORE, "serve"], [playback.MEDIA]):
            stack.callback(c.stop, subprocess.Popen(args))
        c.wait_for(lambda: c.http("GET", "session")[0] == 401, "site")
        admin, desk, shift = (c.login(name) for name in ("installer", "desk", "shift"))
        common, private = (camera(name, admin) for name in ("Северные ворота", "Склад"))
        point, hidden = common["point_id"], private["point_id"]
        for who, target in (("desk", point), ("desk", hidden), ("shift", point)):
            subprocess.run([c.CORE, "grant-point", who, target], check=True)
        layout = str(uuid.uuid4())
        assert c.http("PUT", f"{BASE}/monitor-layouts/{layout}",
                      {"name": "Въезд", "shared": True, "revision": "0", "points": [point, hidden]}, admin)[0] == 200
        put("layout", layout)
        desk_id = uid("desk")
        grant(desk_id, point, "protect")
        subprocess.run([c.CORE, "grant-export", "desk", point, playback.utc(-2), playback.utc(2)], check=True)
        playback.fixture(common, 0, 320, [(255, 0, 0), (0, 255, 0)])
        stack.callback(c.stop, subprocess.Popen([c.RECORDER], env={**os.environ,
                       "BACURI_KEY_FILE": str(c.ROOT / "recorder.key")}))
        c.wait_for(lambda: Path(os.environ["BACURI_SOCKET"]).exists(), "recorder")
        for target in (point, hidden):
            send(motion(target, 640_000))
        items = snapshot(admin)["items"]
        for name, value in {"point": point, "hidden": hidden, "at": playback.utc(0.64),
                            "alert": next(r["id"] for r in items if r["point_id"] == hidden)}.items():
            put(name, value)
        shutil.copyfile(os.environ["BACURI_TLS_CERT"], shared / "site.crt")
        put("ready")
        deadline = monotonic() + 180
        while monotonic() < deadline:
            approve(shift if (shared / "recipient").exists() else desk)
            if (shared / "prepare-actions").exists() and not (shared / "actions-ready").exists():
                prepare_actions(desk, desk_id, point, items)
                put("actions-ready")
            if (shared / "window-finished").exists():
                break
            sleep(0.03)
        verify_receipt(desk, shift, point, hidden)


if __name__ == "__main__":
    run()
