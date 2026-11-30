"""Exercise investigation transfer, protection and signed export through the desktop client."""
from contextlib import ExitStack
import json
import os
from pathlib import Path
import shutil
import struct
import subprocess
import tarfile
from time import monotonic, sleep
import uuid

from alerts_site import BASE, approve, c, camera, playback, put, report, shared


def uid(username):
    return c.query(f"SELECT user_id FROM bacuri_access.local_users WHERE username='{username}'")


def grant(user, point, action):
    c.query(f"INSERT INTO bacuri_access.scoped_grants VALUES(gen_random_uuid(),'{c.SITE}','{user}',"
            f"'{point}',NULL,'{action}',NULL,NULL)")


def run():
    for name, role in (("installer", "administrator"), ("desk", "operator"), ("recipient", "operator")):
        subprocess.run([c.CORE, "create-user", name, role], input=c.PASSWORD + "\n", text=True, check=True)
    with ExitStack() as stack:
        for argv, environment in (([c.CORE, "serve"], os.environ), ([playback.MEDIA], os.environ)):
            stack.callback(c.stop, subprocess.Popen(argv, env=environment))
        c.wait_for(lambda: c.http("GET", "session")[0] == 401, "site")
        admin, desk, recipient = (c.login(name) for name in ("installer", "desk", "recipient"))
        cameras = [camera(name, admin) for name in ("Dock", "Gate")]
        points = [item["point_id"] for item in cameras]
        desk_id, recipient_id = uid("desk"), uid("recipient")
        for user, user_id in (("desk", desk_id), ("recipient", recipient_id)):
            for point in points:
                subprocess.run([c.CORE, "grant-point", user, point], check=True)
                grant(user_id, point, "protect")
                grant(user_id, point, "audio")
                if (user, point) == ("recipient", points[1]):
                    grant(user_id, point, "export_masked")
                else:
                    subprocess.run([c.CORE, "grant-export", user, point, playback.utc(-2), playback.utc(2)], check=True)
        pcm = struct.pack("<8000h", *range(-4000, 4000))
        blocks = [playback.fixture(cam, 0, 320, [(255, 0, 0), (0, 255, 0)], codec=codec, pcm=pcm)
                  for cam, codec in zip(cameras, ("h265", "h264"))]
        stack.callback(c.stop, subprocess.Popen([c.RECORDER], env={**os.environ,
                       "BACURI_KEY_FILE": str(c.ROOT / "recorder.key")}))
        c.wait_for(lambda: Path(os.environ["BACURI_SOCKET"]).exists(), "recorder")
        status, _, independent = c.http("POST", f"{BASE}/points/{points[0]}/holds",
                                        {"interval": playback.interval(0, 1), "reason": "Independent protection",
                                         "expires_at": playback.utc(86400)}, admin)
        assert status == 201, status
        for name, value in {"point-first": points[0], "point-second": points[1], "origin": playback.utc(0),
                            "site-id": c.SITE, "recipient-id": recipient_id}.items():
            put(name, value)
        shutil.copyfile(os.environ["BACURI_TLS_CERT"], shared / "site.crt")
        with (report / "trusted-key.json").open("wb") as key:
            subprocess.run([c.CORE, "export-public-key"], stdout=key, check=True)
        put("ready")
        mask_applied = False
        deadline = monotonic() + 180
        while monotonic() < deadline:
            second_session = (shared / "recipient").exists()
            if second_session and not mask_applied:
                case = str(uuid.UUID((shared / "case-id").read_text()))
                route = f"{BASE}/investigations/{case}"
                status, _, saved = c.http("GET", route, headers=recipient)
                assert status == 200 and saved["revision"] == "2", saved
                list_path = f"{BASE}/investigations"
                assert c.http("GET", list_path + "?view=summary", headers=recipient)[2] == [
                    {"id": case, "number": saved["number"]}]
                assert c.http("GET", list_path, headers=recipient)[2] == [saved]
                assert c.http("GET", list_path + "?view=summary", headers=desk)[2] == []
                c.query(f"DELETE FROM bacuri_access.scoped_grants WHERE site_id='{c.SITE}' AND user_id='{recipient_id}' "
                        f"AND point_id='{points[0]}' AND action='protect'")
                change = {key: saved[key] for key in ("number", "assignee", "notes", "revision", "expires_at")}
                change["reason"] = "Attempt to release protection"
                change["materials"] = [{key: item[key] for key in ("point_id", "interval", "bookmarks")}
                                       for item in saved["materials"][1:]]
                assert c.http("PUT", route, change, recipient)[0] == 403
                assert c.http("GET", route, headers=recipient)[2] == saved
                grant(recipient_id, points[0], "protect")
                mask = json.dumps([dict(left=0, top=0, right=1, bottom=1)])
                c.query(f"INSERT INTO bacuri_access.privacy_policies VALUES('{c.SITE}','{points[0]}',false,true,true,true,'{mask}')")
                mask_applied = True
            approve(recipient if second_session else desk)
            if (shared / "window-finished").exists():
                break
            sleep(.04)
        else:
            raise TimeoutError("Native case test")
        assert not (shared / "case-denied.tar").exists()
        ids = set()
        for mode in ("original", "derivative"):
            shutil.copyfile(shared / f"case-{mode}.tar", report / f"case-{mode}.tar")
            with tarfile.open(report / f"case-{mode}.tar") as package:
                ids.add(json.load(package.extractfile("manifest.json"))["export_id"])
        case_id = str(uuid.UUID((shared / "case-id").read_text()))
        path = f"{BASE}/investigations/{case_id}"
        assert c.http("GET", path, headers=desk)[0] == 404
        status, _, saved = c.http("GET", path, headers=recipient)
        assert status == 200 and saved["assignee"] == recipient_id and saved["revision"] == "3", saved
        assert [entry["point_id"] for entry in saved["materials"]] == [points[1]]
        holds = {row.split("|")[0]: row.split("|")[1] for row in c.query(
            f"SELECT id,point_id FROM bacuri_archive.archive_holds WHERE site_id='{c.SITE}'").splitlines()}
        assert holds == {independent["id"]: points[0], saved["materials"][0]["hold_id"]: points[1]}, holds
        end = playback.ORIGIN_US + 1_000_000
        c.query(f"""BEGIN; SELECT pg_advisory_xact_lock(hashtextextended('{c.SITE}',1));
                 INSERT INTO bacuri_archive.retired_through VALUES('{c.SITE}',{end})
                    ON CONFLICT(site_id) DO UPDATE SET end_us=greatest(bacuri_archive.retired_through.end_us,excluded.end_us);
                 SELECT bacuri_archive.reap_expired('{c.SITE}',{end}); COMMIT""")
        assert all(c.query(f"SELECT 1 FROM bacuri_archive.retained_blocks WHERE block_id='{block['block_id']}'") == "1"
                   for block in blocks)
        status, _, audit = c.http("POST", BASE + "/alert-audit/search", {}, admin)
        assert status == 200
        applied = [row for row in audit["items"] if row["action"] == "export" and row["outcome"] == "applied"]
        denied = [row for row in audit["items"] if row["action"] == "export" and row["outcome"] == "denied"]
        assert len(applied) == 4 and denied, (applied, denied)
        assert {row["export"]["id"] for row in applied} == ids
        protection_denied = [row for row in audit["items"] if row["action"] == "case_change" and row["outcome"] == "denied"]
        assert len(protection_denied) == 1 and protection_denied[0]["details"] == {"case": case_id, "revision": "2"}
        (report / "case-verification.json").write_text(json.dumps({
            "id": case_id, "revision": saved["revision"], "remaining_holds": holds,
            "protected_blocks_after_cleanup": [row["block_id"] for row in blocks],
            "applied": applied, "denied": denied, "protection_denied": protection_denied,
        }, indent=2))
        print("Verified case transfer, retained overlapping protection and release audit", flush=True)


if __name__ == "__main__":
    run()
