"""Observe bounded movement independently while the Qt window controls a development camera."""

import json
import os
import signal
import ssl
import subprocess
import uuid
from contextlib import ExitStack
from http.client import HTTPSConnection
from base64 import b64decode, b64encode
from pathlib import Path
from time import monotonic, sleep
from urllib.parse import urlsplit

from commissioning_site import approve, c, playback, put, report, shared
from commissioning import CAMERAS, SITE, post
from soap import NS, call, child, node


def displacement(first, second):
    # Match a central grid, excluding the timestamp and image borders.
    samples = [(y * 320 + x, first[y * 320 + x]) for y in range(45, 145, 9) for x in range(52, 266, 8)]

    def score(shift):
        return sum(abs(value - second[i + shift]) for i, value in samples)

    shift = min(range(-45, 46), key=score)
    return shift if score(shift) < score(0) * 0.85 else 0


def check_ownership(point, device, direction, user, second, results):
    path = SITE + "/points/" + point + "/ptz"

    def operate(who, direction):
        return post(path, {"device_id": device, "command": direction}, who, str(uuid.uuid4()))

    assert operate(user, "stop")[0] == 204
    assert operate(second, direction)[0] == 204
    assert operate(user, direction)[0] == 204
    code, failure = operate(second, direction)
    assert code == 409 and failure["code"] == "camera_ptz_busy"
    assert operate(user, "stop")[0] == 204
    results["ownership"] = {"priority_takeover": True, "busy": failure["code"]}
    key = str(uuid.uuid4())
    command = {"device_id": device, "command": "stop"}
    connection = HTTPSConnection("localhost", 8443, context=c.TLS, timeout=3)
    try:
        connection.request(
            "POST",
            "/api/v1/" + path,
            body=json.dumps(command),
            headers={**user, "Content-Type": "application/json", "Origin": c.ORIGIN, "Idempotency-Key": key},
        )
    finally:
        connection.close()
    c.wait_for(
        lambda: c.query(
            "SELECT count(*) FROM bacuri_inventory.ptz_commands WHERE request_key='" + key + "' AND status=204"
        )
        == "1",
        "camera acknowledgement after lost client response",
    )
    assert post(path, command, user, key)[0] == 204
    results["lost_reply"] = "acknowledged"


def check_audio(point, device, user, second, results):
    row = next(r for r in c.http("GET", SITE + "/points", headers=user)[2] if r["id"] == point)
    audio = row.get("audio", {})
    sound = {}
    speech = str(uuid.uuid4())

    def exchange(mode, who=user, **fields):
        return post(SITE + "/points/" + point + "/audio", {"mode": mode, "device_id": device, **fields}, who)

    for mode in ("listen", "record", "talk"):
        assert exchange(mode, second)[0] == 403
    results["audio_without_grant"] = "forbidden"

    for mode in ("listen", "record", "talk"):
        if not audio.get(mode):
            sound[mode] = "not_advertised"
            continue
        try:
            args = (
                {"session": speech, "sequence": 0, "pcm": b64encode(bytes(1600)).decode()}
                if mode == "talk"
                else {}
            )
            status, body = exchange(mode, **args)
            sound[mode] = "acknowledged" if status == 200 else body.get("code")
            if mode == "listen" and status == 200 and not b64decode(body.get("pcm", "")):
                sound[mode] = "no_samples"
            if mode == "record" and status == 200:
                for _ in range(2):
                    sleep(0.8)
                    assert exchange("record")[0] == 200
        finally:
            if mode == "talk":
                assert exchange("mute", session=speech)[0] == 200
            elif mode == "record":
                assert exchange("record_stop")[0] == 200
    if sound["record"] == "acknowledged":
        query = ("SELECT manifest->'audio'->>'start_us' FROM bacuri_archive.blocks "
                 f"WHERE point_id='{point}' AND manifest ? 'audio' ORDER BY begin_utc_us DESC LIMIT 1")
        deadline = monotonic() + 12
        while monotonic() < deadline:
            at = c.query(query)
            if at:
                assert exchange("archive", second, at_us=int(at))[0] == 403
                status, clip = exchange("archive", at_us=int(at))
                if status == 200 and b64decode(clip["pcm"]):
                    sound["archive"] = "acknowledged"
                    break
            sleep(0.3)
        else:
            sound["archive"] = "no_recorded_samples"
    results["audio"] = sound


def run():
    host = os.environ["BACURI_PTZ_HOST"]
    credentials = json.loads(Path("/run/camera-account").read_text())
    context = ssl.SSLContext(ssl.PROTOCOL_TLS_CLIENT)
    context.load_verify_locations(os.environ["BACURI_CAMERA_CA_FILE"])
    cert = Path(os.environ["BACURI_TLS_CERT"])
    results = {}
    with ExitStack() as stack:

        def start(program, env=None):
            process = subprocess.Popen(program, env=env)
            stack.callback(c.stop, process)
            return process

        subprocess.run(
            [c.CORE, "create-user", "stand-operator", "administrator"],
            input=c.PASSWORD + "\n",
            text=True,
            check=True,
        )
        subprocess.run(
            [c.CORE, "create-user", "second-operator", "operator"],
            input=c.PASSWORD + "\n",
            text=True,
            check=True,
        )
        core = start([c.CORE, "serve"])
        c.wait_for(lambda: c.http("GET", "session")[0] == 401, "site HTTPS")
        user = c.login("stand-operator")

        def discover():
            status, devices = post(SITE + "/onvif/discovery", None, user)
            assert status == 200
            return next((d for d in devices if urlsplit(d["device_service"]).hostname == host), None)

        device = None
        for _ in range(5):
            device = discover()
            if device:
                break
            sleep(0.3)
        assert device, "Development camera did not answer directed discovery"
        status, data = post(SITE + "/onvif/profiles", {"selection": device["selection"], **credentials}, user)
        assert status == 200, data.get("code")
        profiles = data["profiles"]
        main = profiles[0]
        secondary = next(p for p in profiles[1:] if p["channel"] == main["channel"] and p["url"] != main["url"])
        status, cam = post(
            CAMERAS,
            {
                "name": "PTZ",
                "main_url": main["url"],
                "secondary_url": secondary["url"],
                "onvif_selection": data["selection"],
                "credentials": credentials,
            },
            user,
            str(uuid.uuid4()),
        )
        assert status == 201, cam.get("code")
        start([c.RECORDER], {**os.environ, "BACURI_KEY_FILE": str(c.ROOT / "recorder.key")})
        start([playback.MEDIA])
        point = cam["point_id"]
        subprocess.run([c.CORE, "grant-point", "second-operator", point], check=True)
        second = c.login("second-operator")

        def soap(url, service, operation, body):
            return call(
                url,
                host,
                context,
                body,
                NS[service] + "/" + operation,
                (credentials["username"], credentials["password"]),
            )

        caps = node("tds:GetCapabilities")
        child(caps, "tds:Category", "PTZ")
        url = soap(device["device_service"], "tds", "GetCapabilities", caps).findtext(
            ".//tt:PTZ/tt:XAddr", namespaces=NS
        )

        def operation(name):
            op = node("tptz:" + name)
            child(op, "tptz:ProfileToken", main["token"])
            return op

        def ptz(name, op=None):
            return soap(url, "tptz", name, op if op is not None else operation(name))

        def position():
            data = ptz("GetStatus")
            pan = data.find(".//tt:Position/tt:PanTilt", NS)
            assert pan is not None, "No independent pan/tilt feedback"
            return dict(pan.attrib), data.findtext(".//tt:MoveStatus/tt:PanTilt", namespaces=NS)

        def stop():
            op = operation("Stop")
            child(op, "tptz:PanTilt", "true")
            child(op, "tptz:Zoom", "true")
            ptz("Stop", op)

        last_pts = None

        def picture(wait=0.18):
            nonlocal last_pts
            path = shared / "luminance"
            deadline = monotonic() + wait
            while monotonic() < deadline:
                if path.exists():
                    pts, _, raw = path.read_bytes().partition(b"\n")
                    if pts != last_pts and len(raw) == 320 * 180:
                        last_pts = pts
                        return raw
                sleep(0.02)
            return None

        before, _ = position()

        def restore():
            stop()
            op = operation("AbsoluteMove")
            child(child(op, "tptz:Position"), "tt:PanTilt", **before)
            ptz("AbsoluteMove", op)

        stack.callback(restore)

        def online():
            status, _, rows = c.http("GET", SITE + "/points", headers=user)
            return status == 200 and any(r["id"] == point and r["connection"] == "online" for r in rows)

        c.wait_for(online, "recorder receiving the source")
        (shared / "site.crt").write_bytes(cert.read_bytes())
        put("point", point)
        put("ready")
        def history():
            return c.http("GET", SITE + "/points/" + point + "/ptz", headers=user)[2]["history"]

        for mode in ("release", "focus", "disconnect"):
            deadline = monotonic() + 95
            while not (shared / (mode + "-begin")).exists():
                if (shared / "window-finished").exists() or monotonic() >= deadline:
                    break
                approve(user)
                sleep(0.025)
            if not (shared / (mode + "-begin")).exists():
                results[mode] = {"bounded_stop": False, "reason": "window did not start gesture"}
                continue
            initial, _ = position()
            previous = {entry["at"] for entry in history()}
            start_frame = picture(0.8)
            put(mode + "-observe", "right" if float(initial["x"]) < 0 else "left")
            begin = monotonic()
            moved = False
            shift = 0
            frame_pairs = 0
            position_changed = False
            while monotonic() - begin < 1.2:
                current, state = position()
                frame = picture()
                if start_frame is not None and frame is not None:
                    frame_pairs += 1
                    shift = displacement(start_frame, frame)
                position_changed = state == "MOVING" or abs(float(initial["x"]) - float(current["x"])) > 0.0005
                if position_changed or abs(shift) >= 2:
                    moved = True
                    break
                sleep(0.025)
            if not moved:
                # Acknowledgement alone cannot qualify a physical stop.
                assert any(r["at"] not in previous and r["command"] in ("right", "left")
                           and r["outcome"] == "acknowledged" for r in history())
            suspended = mode == "disconnect"
            if suspended:
                core.send_signal(signal.SIGSTOP)
            try:
                put(mode + "-observed")
                released = monotonic()
                last = current
                last_frame = frame
                stable = 0
                last_change = released
                while monotonic() - released < 1.6:
                    pan, state = position()
                    frame = picture()
                    now = monotonic()
                    fresh_pair = last_frame is not None and frame is not None
                    if (
                        state == "MOVING"
                        or pan != last
                        or (fresh_pair and abs(displacement(last_frame, frame)) >= 2)
                    ):
                        last_change = now
                        stable = 0
                    elif (position_changed and state == "IDLE") or fresh_pair:
                        stable += 1
                    last = pan
                    if frame is not None:
                        last_frame = frame
                    if (shared / (mode + "-released")).exists() and stable >= 2 and now - last_change >= 0.2:
                        break
                    sleep(0.025)
                stable_picture = (shared / (mode + "-released")).exists() and stable >= 2 and now - last_change >= 0.2
                results[mode] = {
                    "movement_confirmed": moved,
                    "observation_ms": round((now - released) * 1000),
                    "status": state,
                    "frame_comparisons": frame_pairs,
                    "image_shift_px": shift if frame_pairs else None,
                    "last_position_change_ms": round((last_change - released) * 1000),
                }
                print(mode, results[mode], flush=True)
                results[mode]["bounded_stop"] = moved and stable_picture and now - released <= 1
            finally:
                if suspended:
                    core.send_signal(signal.SIGCONT)
                stop()
            put(mode + "-stopped")
        direction = "right" if float(position()[0]["x"]) < 0 else "left"
        check_ownership(point, cam["id"], direction, user, second, results)
        check_audio(point, cam["id"], user, second, results)
        (report / "ptz.json").write_text(json.dumps(results, indent=2) + "\n")
        deadline = monotonic() + 10
        while not (shared / "window-finished").exists() and monotonic() < deadline:
            sleep(0.1)
        assert all(
            outcome in {"acknowledged", "not_advertised"} for outcome in results["audio"].values()
        ), "Audio exchange failed"
        assert all(
            results[mode]["bounded_stop"] for mode in ("release", "focus", "disconnect")
        ), "Physical stop unconfirmed"


if __name__ == "__main__":
    run()
