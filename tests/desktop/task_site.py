"""Exercise site-owned alert policies, transfers and the workstation queue on an isolated site."""
from contextlib import ExitStack
import base64
import os
from pathlib import Path
import shutil
import subprocess
from time import monotonic, sleep
import uuid

from alerts_site import BASE, approve, c, camera, command, motion, playback, put, send, shared, snapshot
from maps_site import place


def run():
    for name, role in (("installer", "administrator"), ("desk", "operator"), ("peer", "operator"), ("limited", "operator")):
        subprocess.run([c.CORE, "create-user", name, role], input=c.PASSWORD + "\n", text=True, check=True)
    with ExitStack() as stack:
        for args in ([c.BIN / "tests/fixtures/bacuri-vms-test-rtsp-camera"], [c.CORE, "serve"], [playback.MEDIA]):
            stack.callback(c.stop, subprocess.Popen(args))
        c.wait_for(lambda: c.http("GET", "session")[0] == 401, "site")
        admin, desk, peer = (c.login(name) for name in ("installer", "desk", "peer"))
        main, side = (camera(name, admin) for name in ("Вход", "Двор"))
        point, neighbor = main["point_id"], side["point_id"]
        for user in ("desk", "peer"):
            for target in (point, neighbor):
                subprocess.run([c.CORE, "grant-point", user, target], check=True)
        playback.fixture(main, 0, 320, [(255, 0, 0), (0, 255, 0)])
        playback.fixture(side, 0, 320, [(255, 0, 0), (0, 0, 255)])
        stack.callback(c.stop, subprocess.Popen([c.RECORDER], env={**os.environ, "BACURI_KEY_FILE": str(c.ROOT / "recorder.key")}))
        png = base64.b64encode(Path("web/client/stories/floor.png").read_bytes()).decode()
        code, _, floor = c.http("POST", BASE + "/maps/plans", {"name": "Входная группа", "png": png}, admin)
        assert code == 201, floor
        place(admin, point, floor["id"], .2, .5)
        place(admin, neighbor, floor["id"], .8, .5)
        assert c.http("PUT", BASE + "/maps/neighbor", {"point_id": point, "direction": "right", "target_point_id": neighbor}, admin)[0] == 204
        layout = str(uuid.uuid4())
        assert c.http("PUT", f"{BASE}/monitor-layouts/{layout}", {"name": "Периметр", "shared": True,
                      "points": [point, neighbor], "revision": "0"}, admin)[0] == 200
        put("layout", layout)
        put("neighbor", neighbor)
        put("at", playback.utc(.64))

        def policy(target, priority, procedure):
            route = f"{BASE}/alert-policies/{target}"
            body = {"priority": priority, "procedure": procedure}
            assert c.http("PUT", route, body, desk)[0] == 403
            assert c.http("PUT", route, body, admin)[0] == 204
            assert c.http("GET", route, headers=admin)[2] == body

        def alarm(target=point):
            send(motion(target))
            return snapshot(desk)["items"][-1]["id"]

        def work(id):
            return c.http("GET", f"{BASE}/alerts/{id}/work", headers=desk)[2]

        legacy = alarm()
        policy(point, "normal", "Проверить вход по записи")
        policy(neighbor, "critical", "Проверить двор")
        assert work(legacy)["priority"] == "normal" and not work(legacy)["procedure"]
        transfer = alarm()
        assert command(transfer, desk, "claim", 0, "Review") == 200
        recipients = {r["name"]: r["id"] for r in work(transfer)["recipients"]}
        assert set(recipients) == {"installer", "peer"}
        route = f"{BASE}/alerts/{transfer}/work"
        key = {**desk, "Idempotency-Key": str(uuid.uuid4())}
        request = {"action": "transfer", "version": 1, "reason": "Review at second post", "recipient_id": recipients["peer"]}
        restricted = c.query("SELECT user_id FROM bacuri_access.local_users WHERE username='limited'")
        assert c.http("POST", route, {**request, "recipient_id": restricted}, key)[0] == 403
        code, _, receipt = c.http("POST", route, request, key)
        assert code == 200 and c.http("POST", route, request, key)[2] == receipt
        assert c.http("POST", route, {**request, "recipient_id": recipients["installer"]}, key)[0] == 409
        assert work(transfer)["history"][0]["owner"] == "peer"
        assert command(transfer, desk, "defer", 2, "Not owner") == 403
        assert command(transfer, peer, "defer", 1, "Stale") == 409
        assert command(transfer, peer, "defer", 2, "Return to queue") == 200
        assert work(transfer)["owner"] is None and work(transfer)["actions"] == ["claim"]
        for name in ("baseline", "task", "handoff", "postpone", "leave"):
            put(name, alarm())
        shutil.copyfile(os.environ["BACURI_TLS_CERT"], shared / "site.crt")
        put("ready")
        deadline = monotonic() + 220
        while monotonic() < deadline and not (shared / "window-finished").exists():
            approve(desk)
            for name in ("baseline", "task", "switch"):
                if (shared / ("incoming-" + name)).exists() and not (shared / ("critical-" + name)).exists():
                    alarm()
                    alarm()
                    put("critical-" + name, alarm(neighbor))
            sleep(.02)
        assert (shared / "completed").exists()
        for name in ("baseline", "task"):
            card = work((shared / name).read_text().strip())
            assert card["state"] == "closed" and card["version"] == 3
        assert work((shared / "critical-switch").read_text().strip())["owner"] == "peer"
        assert work((shared / "postpone").read_text().strip())["state"] == "new"
        owned = (shared / "leave").read_text().strip()
        assert work(owned)["owner"] == "desk"
        route = f"{BASE}/alerts/{owned}/queue"
        code, _, start = c.http("POST", route, {}, desk)
        assert code == 200 and start["count"] == 0
        assert c.http("POST", route, {}, peer)[0] == 409
        subprocess.run([c.CORE, "grant-point", "limited", point], check=True)
        limited = c.login("limited")
        assert command(transfer, limited, "claim", 3, "Review") == 200
        limited_queue = f"{BASE}/alerts/{transfer}/queue"
        limited_start = c.http("POST", limited_queue, {}, limited)[2]["after"]
        first = alarm(neighbor)
        for _ in range(101):
            send(motion(point))
        last = alarm(neighbor)
        assert first not in {row["id"] for row in snapshot(desk)["items"]}
        page = c.http("POST", route, {"after": start["after"]}, desk)[2]
        assert page["count"] == 103 and page["critical"]["id"] == first
        page = c.http("POST", route, {"after": start["after"], "after_critical": first}, desk)[2]
        assert page["count"] == 103 and page["critical"]["id"] == last
        page = c.http("POST", limited_queue, {"after": limited_start}, limited)[2]
        assert page["count"] == 101 and "critical" not in page
        assert c.http("POST", limited_queue, {"after": first}, limited)[0] == 404
        print("Task queue: 103 alerts, 101 for the restricted account, oldest critical selectable beyond the feed snapshot")


if __name__ == "__main__":
    run()
