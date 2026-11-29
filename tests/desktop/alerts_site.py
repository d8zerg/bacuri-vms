"""Exercise two operator sessions, a native window and the browser audit on an isolated site."""
from contextlib import ExitStack
import json
import os
from pathlib import Path
import shutil
import subprocess
import sys
import time
import uuid

from commissioning_site import approve, browser_session, c, capture, js, playback, put, report, shared, wait
from scenarios import button, field

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "alerts"))
from feed import motion, send, snapshot

BASE = f"sites/{c.SITE}"


def camera(name, admin):
    body = {"name": name, "main_url": "rtsp://127.0.0.1:8554/main", "secondary_url": "rtsp://127.0.0.1:8554/sub"}
    status, _, row = c.http("POST", BASE + "/cameras", body, {**admin, "Idempotency-Key": str(uuid.uuid4())})
    assert status == 201, (status, row.get("code"))
    return row


def command(alert_id, operator, action, version, reason):
    body = {"action": action, "version": version, "reason": reason}
    return c.http("POST", f"{BASE}/alerts/{alert_id}/work", body, {**operator, "Idempotency-Key": str(uuid.uuid4())})[0]


def browser_journal(operator):
    with browser_session("chrome", operator, f"/audit?site={c.SITE}") as (call, browser_version):
        field(call, "query", "Dispatch")
        button(call, "Найти")
        selector = "Array.from(document.querySelectorAll('.ws-history-result'), e => e.textContent)"
        wait(call, f"({selector})[0] === 'Dispatch 53'", "filtered audit")
        first = js(call, "return " + selector)
        assert len(first) == 50
        capture(call, "chrome", "alert-journal")
        button(call, "Следующая страница")
        wait(call, f"({selector}).length === 4", "earlier actions")
        put("web-results", "\n".join(first + js(call, "return " + selector)))
        return browser_version


def verify_work(admin, main, contest, browser_version):
    def work(alert_id):
        status, _, value = c.http("GET", f"{BASE}/alerts/{alert_id}/work", headers=admin)
        assert status == 200
        return value

    def applied(row):
        return [r["action"] for r in row["history"] if r["outcome"] == "applied"]

    card, competing = work(main), work(contest)
    assert card["state"] == "closed" and card["owner"] == "desk" and card["version"] == 3
    assert competing["version"] == 1 and competing["owner"] in ("desk", "shift")
    actions = applied(card)
    assert sorted(a for a in actions if a in ("claim", "record_result", "close")) == ["claim", "close", "record_result"]
    assert applied(competing).count("claim") == 1
    evidence = {"owner": competing["owner"], "raceVersion": competing["version"], "closedVersion": card["version"],
                "actions": actions, "chrome": browser_version, "journalRows": 54}
    (report / "alerts.json").write_text(json.dumps(evidence, indent=2))


def run():
    for name, role in (("installer", "administrator"), ("desk", "operator"), ("shift", "operator")):
        subprocess.run([c.CORE, "create-user", name, role], input=c.PASSWORD + "\n", text=True, check=True)
    with ExitStack() as stack:
        for argv in ([c.CORE, "serve"], [playback.MEDIA]):
            stack.callback(c.stop, subprocess.Popen(argv))
        c.wait_for(lambda: c.http("GET", "session")[0] == 401, "site")
        admin = c.login("installer")
        cam, other = camera("Северные ворота", admin), camera("Restricted", admin)
        point = cam["point_id"]
        for user in ("desk", "shift"):
            subprocess.run([c.CORE, "grant-point", user, point], check=True)
        desk, shift = c.login("desk"), c.login("shift")
        playback.fixture(cam, 0, 320, [(255, 0, 0), (0, 255, 0)])
        c.query(f"""INSERT INTO bacuri_archive.gaps VALUES
            ('{c.SITE}','{point}',1,{playback.ORIGIN_US + 2_000_000},{playback.ORIGIN_US + 3_000_000},'source_offline')""")

        def alert(at=640_000, target=point):
            send(motion(target, at))
            return snapshot(admin)["items"][-1]["id"]

        main, contest, gap, hidden = alert(), alert(), alert(2_500_000), alert(target=other["point_id"])
        status, _, missing = c.http("GET", f"{BASE}/alerts/{gap}/archive", headers=desk)
        assert (status, missing.get("state"), missing.get("reason")) == (200, "gap", "source_offline"), missing
        grant = {"service": "classifier", "action": "claim", "point_id": other["point_id"], "ttl_seconds": 900}
        denied, _, _ = c.http("POST", BASE + "/alert-delegations", grant, desk)
        assert denied in (403, 404), denied
        journal = alert()
        assert command(journal, shift, "claim", 0, "Dispatch") == 200
        for version in range(1, 54):
            assert command(journal, shift, "record_result", version, f"Dispatch {version}") == 200
        for name, value in (("main-alert", main), ("race-alert", contest), ("gap-alert", gap), ("hidden-alert", hidden)):
            put(name, value)
        browser_version = browser_journal(shift)
        shutil.copyfile(os.environ["BACURI_TLS_CERT"], shared / "site.crt")
        put("ready")
        deadline = time.monotonic() + 240
        while time.monotonic() < deadline:
            approve(desk)
            if (shared / "offline").exists() and not (shared / "new-alert").exists():
                put("new-alert", alert())
            if (shared / "expire").exists() and not (shared / "expected-feed").exists():
                alert()
                alert()
                c.query(f"DELETE FROM bacuri_events.alert_outbox WHERE site_id='{c.SITE}'")
                put("expected-feed", "\n".join(row["id"] for row in reversed(snapshot(desk)["items"])))
            if (shared / "race").exists() and not (shared / "other-receipt").exists():
                status = command(contest, shift, "claim", 0, "Shift review")
                assert status in (200, 409), status
                put("other-receipt", str(status))
            if (shared / "withdraw").exists() and not (shared / "withdrawn").exists():
                c.query(f"""DELETE FROM bacuri_access.point_grants WHERE point_id='{point}'
                    AND user_id=(SELECT user_id FROM bacuri_access.local_users WHERE username='desk')""")
                put("withdrawn")
            if (shared / "window-finished").exists():
                verify_work(admin, main, contest, browser_version)
                return
            time.sleep(0.02)
        raise TimeoutError("Native alert workflow")


if __name__ == "__main__":
    run()
