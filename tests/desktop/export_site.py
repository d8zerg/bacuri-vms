"""Verify the packages saved by the native client against camera frames and the site audit."""
from contextlib import ExitStack
from datetime import datetime
import json
import os
from pathlib import Path
import shutil
import subprocess
import sys
import tarfile
from tempfile import TemporaryDirectory
from time import monotonic, sleep

from alerts_site import BASE, approve, c, camera, motion, playback, put, report, send, shared, snapshot

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "archive"))
from verify_export import decode_ordinals, independently


def verify(point, alert, blocks, admin):
    origin = playback.ORIGIN_US
    key = report / "trusted-key.json"
    with key.open("wb") as stream:
        subprocess.run([c.CORE, "export-public-key"], stdout=stream, check=True)
    results = []
    for filename, context in (("alert.tar", alert), ("archive.tar", None)):
        path = shared / filename
        with TemporaryDirectory() as temp:
            root = Path(temp)
            with tarfile.open(path) as package:
                package.extractall(root, filter="data")
            m = independently(key, root)
            assert m and (m["site_id"], m["point_id"], m.get("alert_id")) == (c.SITE, point, context)
            assert (m["begin_utc_us"] - origin, m["end_utc_us"] - origin) == (221000, 3779000)
            periods = [(p["state"], p["begin_utc_us"] - origin, p["end_utc_us"] - origin) for p in m["periods"]]
            assert periods == [("gap", 221000, 240000), ("recorded", 240000, 1000000),
                               ("recorded", 1000000, 2000000), ("gap", 2000000, 3000000), ("recorded", 3000000, 3779000)]
            assert [p["reason"] for p in m["periods"] if p["state"] == "gap"] == ["no_frame", "source_offline"]
            clips = [p for p in m["periods"] if p["state"] == "recorded"]
            assert [p["source"] for p in clips] == blocks
            frames = [decode_ordinals(root / p["file"]) for p in clips]
            assert frames == [list(range(6, 25)), list(range(25)), list(range(20))]
            results.append({"export_id": m["export_id"], "alert": context, "frames": frames, "periods": periods})
        shutil.copyfile(path, report / filename)
    status, _, page = c.http("POST", BASE + "/alert-audit/search", {}, admin)
    assert status == 200
    exports = [r for r in page["items"] if r["action"] == "export"]
    for entry in results:
        rows = [r for r in exports if r.get("export", {}).get("id") == entry["export_id"]]
        assert len(rows) == 1
        row = rows[0]
        assert (row["point_id"], row.get("alert_id"), row["outcome"], row["reason"]) == (point, entry["alert"], "applied", "release")
        for name, stamp in playback.interval(.221, 3.779).items():
            assert datetime.fromisoformat(row["export"]["interval"][name]) == datetime.fromisoformat(stamp)
    assert any(r["outcome"] == "denied" and r["reason"] == "export_too_large" for r in exports)
    (report / "verification.json").write_text(json.dumps({"packages": results, "audit": exports}, indent=2))


def run():
    for name, role in (("installer", "administrator"), ("desk", "operator")):
        subprocess.run([c.CORE, "create-user", name, role], input=c.PASSWORD + "\n", text=True, check=True)
    with ExitStack() as stack:
        for argv in ([c.CORE, "serve"], [playback.MEDIA]):
            stack.callback(c.stop, subprocess.Popen(argv))
        c.wait_for(lambda: c.http("GET", "session")[0] == 401, "site")
        admin = c.login("installer")
        cam = camera("Северные ворота", admin)
        point = cam["point_id"]
        subprocess.run([c.CORE, "grant-point", "desk", point], check=True)
        subprocess.run([c.CORE, "grant-export", "desk", point, playback.utc(-20), playback.utc(20)], check=True)
        operator = c.login("desk")
        colors = [(255, 0, 0), (0, 255, 0)]
        blocks = [playback.fixture(cam, i, 320, colors) for i in (0, 1, 3)]
        playback.fixture(cam, 5, 320, colors, 16 * 1024 * 1024)
        large = playback.fixture(cam, 8, 320, colors)
        c.query(f"""UPDATE bacuri_archive.blocks SET manifest=jsonb_set(manifest,'{{media,size_bytes}}','268435457')
                    WHERE block_id='{large["block_id"]}'""")
        c.query(f"""INSERT INTO bacuri_archive.gaps VALUES
                    ('{c.SITE}','{point}',1,{playback.ORIGIN_US+2_000_000},{playback.ORIGIN_US+3_000_000},'source_offline')""")
        send(motion(point))
        event = snapshot(admin)["items"][0]["id"]
        for name, value in (("point", point), ("alert", event), ("origin", playback.utc(0))):
            put(name, value)
        shutil.copyfile(os.environ["BACURI_TLS_CERT"], shared / "site.crt")
        (shared / "downloads").mkdir()
        put("ready")
        deadline = monotonic() + 200
        while monotonic() < deadline:
            approve(operator)
            if (shared / "revoke").exists() and not (shared / "revoked").exists():
                subprocess.run([c.CORE, "revoke-export", "desk", point], check=True)
                put("revoked")
            if (shared / "window-finished").exists():
                verify(point, event, blocks, admin)
                return
            sleep(.025)
        raise TimeoutError("Native export")


if __name__ == "__main__":
    run()
