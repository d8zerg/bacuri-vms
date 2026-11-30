"""Serve four frame-numbered recordings and delay the fourth archive session after its gap."""
from contextlib import ExitStack
import json
import math
import os
import shutil
import subprocess
from time import monotonic, sleep
import uuid

from alerts_site import approve, c, camera, playback, put, report, shared


def percentiles(values):
    ordered = sorted(values)
    return {f"p{q}": ordered[math.ceil(q * len(ordered) / 100) - 1] for q in (50, 95, 99)}


def summarize():
    raw = json.loads((report / "four-camera-metrics.json").read_text())
    pairs, playing = raw["paired_seeks"], raw["playback"]
    summary = {"paired_trials": len(pairs), "playback_samples": len(playing), "frame_period_ms": 40}
    for key in ("cold_ms", "warm_ms"):
        summary[key] = percentiles(pair[key] for pair in pairs)
    for key in ("spread_ms", "utc_frame_error_ms"):
        summary[key] = percentiles(sample[key] for sample in playing)
    (report / "four-camera-summary.json").write_text(json.dumps(summary, indent=2) + "\n")


def check_frame_pages(point, blocks, operator):
    index = {"frames": list(range(3000)), "samples": [{"at": 0, "cells": "A" * 256, "image": "A" * 4096}]}
    block_ids = ",".join(f"'{uuid.UUID(block)}'" for block in blocks)
    # Both disposable blocks are pending, and the recorder starts after this check.
    changed = c.query(f"UPDATE bacuri_archive.motion_indexes SET samples='{json.dumps(index)}' "
                      f"WHERE block_id IN ({block_ids}) AND samples IS NULL RETURNING block_id")
    assert set(changed.splitlines()) == set(blocks)
    try:
        interval = {"start": playback.utc(0), "end": playback.utc(8)}
        path = f"sites/{c.SITE}/archive-search"

        def page():
            status, _, rows = c.http("POST", path, {"points": [point], "interval": interval}, operator)
            assert status == 200 and len(rows) == 1
            return rows[0]

        first = page()
        assert len(first["frames"]) == 4096 and first["coverage"][-1]["interval"]["end"] == first["next"]
        interval["start"] = first["next"]
        second = page()
        assert second["frames"][0] == first["next"] and second["next"] is None
        frames = first["frames"] + second["frames"]
        assert len(frames) == len(set(frames)) == 6000
    finally:
        c.query(f"UPDATE bacuri_archive.motion_indexes SET samples=NULL WHERE block_id IN ({block_ids})")


def run():
    for name, role in (("installer", "administrator"), ("desk", "operator")):
        subprocess.run([c.CORE, "create-user", name, role], input=c.PASSWORD + "\n", text=True, check=True)
    with ExitStack() as stack:
        for argv in ([c.CORE, "serve"], [playback.MEDIA]):
            stack.callback(c.stop, subprocess.Popen(argv))
        c.wait_for(lambda: c.http("GET", "session")[0] == 401, "site")
        admin, desk = c.login("installer"), c.login("desk")
        points = []
        page_blocks = []
        epoch = str(uuid.uuid4())
        for index, color in enumerate(("#ff0000", "#00ff00", "#0000ff", "#ffff00")):
            cam = camera(f"Archive {index + 1}", admin)
            point = cam["point_id"]
            points.append({"id": point, "color": color})
            subprocess.run([c.CORE, "grant-point", "desk", point], check=True)
            subprocess.run([c.CORE, "grant-export", "desk", point, playback.utc(-1), playback.utc(21)], check=True)
            rgb = bytes.fromhex(color[1:])
            for offset in range(0, 20, 4):
                if index == 3 and offset == 12:
                    start = playback.ORIGIN_US + offset * 1_000_000
                    c.query(f"INSERT INTO bacuri_archive.gaps(site_id,point_id,binding_revision,begin_utc_us,"
                            f"end_utc_us,reason) VALUES('{c.SITE}','{point}',1,{start},{start+4_000_000},'source_offline')")
                    continue
                # Keep the other three sessions in the same media block at the delayed camera's return.
                if index != 3 and offset == 16:
                    continue
                seconds = 8 if index != 3 and offset == 12 else 4
                changed = index == 2 and offset >= 4
                block = playback.fixture(cam, offset, 320, [rgb, rgb], seconds=seconds, frame_bits=10, first_frame=25 * offset,
                                         source_offset=5_000_000 if changed else 0, clock_epoch=epoch if changed else None,
                                         reception=index == 2 and offset >= 8)
                if index == 0 and offset in (0, 4):
                    page_blocks.append(block["block_id"])
        check_frame_pages(points[0]["id"], page_blocks, desk)
        stack.callback(c.stop, subprocess.Popen([c.RECORDER], env={**os.environ, "BACURI_KEY_FILE": str(c.ROOT / "recorder.key")}))
        shutil.copyfile(os.environ["BACURI_TLS_CERT"], shared / "site.crt")
        put("references", json.dumps({"origin": playback.utc(0), "points": points}))
        put("ready")
        lock = None
        deadline = monotonic() + 240
        while monotonic() < deadline:
            approve(desk)
            if (shared / "arm-delay").exists() and lock is None:
                # The point foreign key blocks only the new session for the camera returning from the gap.
                lock = stack.enter_context(subprocess.Popen(["psql", "-XAtq", "-v", "ON_ERROR_STOP=1"],
                                           stdin=subprocess.PIPE, stdout=subprocess.PIPE, text=True))
                stack.callback(lock.terminate)
                lock.stdin.write(f"BEGIN; SELECT point_id FROM bacuri_inventory.observation_points "
                                 f"WHERE point_id='{points[-1]['id']}' FOR UPDATE;\n")
                lock.stdin.flush()
                assert lock.stdout.readline().strip() == points[-1]["id"]
                put("delay-armed")
            if lock and (shared / "release-delay").exists() and lock.poll() is None:
                lock.communicate("COMMIT;\n", timeout=2)
                assert lock.returncode == 0
            if (shared / "window-finished").exists():
                if (report / "four-camera-metrics.json").exists():
                    summarize()
                return
            sleep(.02)
        raise TimeoutError("Four-camera archive window")


if __name__ == "__main__":
    run()
