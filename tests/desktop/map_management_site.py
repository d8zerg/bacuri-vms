"""Run the map editor against a site shared by the workstation and an authenticated browser."""
from contextlib import ExitStack
from http.server import ThreadingHTTPServer
import json
import os
import shutil
import ssl
import subprocess
import threading
import time
import zipfile

from alerts_site import approve, browser_session, button, c, camera, capture, js, playback, put, report, shared, wait
from maps import click, install
from map_packages import Mirror, package

BASE = f"sites/{c.SITE}/maps"


def exercise_browser(admin, plan, point):
    with browser_session("chrome", admin, "/maps?plan=" + plan + "&point=" + point,
                         software_map=True) as (call, version):
        image = wait(call, "document.querySelector('.ws-plan img')?.naturalWidth && document.querySelector('.ws-plan img')",
                     "uploaded floor image")
        wait(call, "document.querySelector('.ws-plan .ws-sector')?.dataset.state === 'fixed'", "Qt calibration")
        capture(call, "chrome", "map-calibration")
        js(call, "document.querySelector('.ws-placement-form').closest('details').querySelector('summary').click()")
        click(call, image)
        button(call, "Сохранить положение")
        wait(call, "document.body.innerText.includes('Положение сохранено')", "browser placement")
        return version


def run():
    for name, role in (("installer", "administrator"), ("desk", "operator")):
        subprocess.run([c.CORE, "create-user", name, role], input=c.PASSWORD + "\n", text=True, check=True)
    with ExitStack() as stack:
        for args in ([c.BIN / "tests/fixtures/bacuri-vms-test-rtsp-camera"], [c.CORE, "serve"]):
            stack.callback(c.stop, subprocess.Popen(args))
        c.wait_for(lambda: c.http("GET", "session")[0] == 401, "site")
        stack.callback(c.stop, subprocess.Popen([c.RECORDER], env={**os.environ, "BACURI_KEY_FILE": str(c.ROOT / "recorder.key")}))
        stack.callback(c.stop, subprocess.Popen([playback.MEDIA]))
        admin, viewer = c.login("installer"), c.login("desk")
        cam = camera("Вход", admin)
        neighbor = camera("Соседняя камера", admin)["point_id"]
        point = cam["point_id"]
        subprocess.run([c.CORE, "grant-point", "desk", point], check=True)
        install("current")
        def api(method, path, body=None, status=200):
            code, _, result = c.http(method, BASE + path, body, admin)
            assert code == status, (code, result)
            return result
        api("PUT", "/placement", {"plan_id": None, "point_id": point, "x": 7.405, "y": 43.726}, 204)
        api("PUT", "/placement", {"plan_id": None, "point_id": neighbor, "x": 7.406, "y": 43.726}, 204)
        offline = package("local.mbtiles", "North", "2020-01-01T00:00:00Z", large=True)
        shutil.copyfile(offline,shared/"north.mbtiles")
        with zipfile.ZipFile(shared / "regions.zip", "w") as bundle:
            bundle.write(offline, "north.mbtiles")
            bundle.write(package("other.mbtiles","South","2020-01-01T00:00:00Z"), "south.mbtiles")
        update = package("update.mbtiles", "North", "2020-01-02T00:00:00Z", large=True)
        server = ThreadingHTTPServer(("localhost", 0), Mirror)
        stack.callback(server.server_close)
        server.folder = c.ROOT / "catalog"
        subprocess.run(["python3","tools/map-catalog.py",server.folder,update],check=True)
        filename = json.loads((server.folder/"catalog.json").read_text())["regions"][0]["sha256"]+".mbtiles"
        remote = server.folder/filename
        with remote.open("r+b") as target:
            target.seek(-1, os.SEEK_END)
            target.write(b"x")
        server.interrupt = {filename}
        server.connected = threading.Event()
        server.ranges = {filename: []}
        server.pause_file = None
        tls = ssl.SSLContext(ssl.PROTOCOL_TLS_SERVER)
        tls.load_cert_chain(os.environ["BACURI_TLS_CERT"],os.environ["BACURI_TLS_KEY"])
        server.socket = tls.wrap_socket(server.socket, server_side=True)
        threading.Thread(target=server.serve_forever,daemon=True).start()
        stack.callback(server.shutdown)
        put("catalog",f"https://localhost:{server.server_port}/catalog.json")
        put("point",point)
        put("neighbor", neighbor)
        shutil.copyfile(os.environ["BACURI_TLS_CERT"],shared/"site.crt")
        put("ready")
        checks = {}
        plan = None
        def requested(name):
            return (shared/name).exists() and name not in checks
        deadline = time.monotonic()+240
        while time.monotonic() < deadline:
            approve(viewer if (shared/"viewer-mode").exists() else admin)
            if requested("closed-client"):
                jobs = api("GET","/management")["jobs"]
                assert any(j["region_id"] == "North" and j["state"] == "paused" for j in jobs), jobs
                regions = api("GET","")["regions"]
                assert not any(r["id"]=="South" for r in regions)
                checks["closed-client"] = next(r["revision"] for r in regions if r["id"]=="North")
                server.connected.set()
                put("queue-retained",checks["closed-client"])
            if requested("repair"):
                jobs = api("GET","/management")["jobs"]
                assert any(j["error"]=="checksum_mismatch" for j in jobs), jobs
                assert next(r["revision"] for r in api("GET","")["regions"] if r["id"]=="North") == checks["closed-client"]
                checks["repair"] = True
                shutil.copyfile(update,remote)
                put("repaired")
            if requested("browser"):
                scene = api("GET","")
                plan = next(p["id"] for p in scene["plans"] if p["name"]=="Первый этаж")
                marker = next(m for m in scene["placements"] if m["plan_id"]==plan and m["point_id"]==point)
                assert (marker["x"],marker["y"],marker["view"]["bearing"],marker["view"]["hfov"]) == (.30,.35,36,84),marker
                checks["browser"] = exercise_browser(admin,plan,point)
                put("browser-edit")
            if requested("linked"):
                marker = next(m for m in api("GET","")["placements"] if m["point_id"]==point and not m["plan_id"])
                assert marker["source_plan_id"] == plan,marker
                checks["linked"] = True
                put("link-seen")
            if requested("viewer-mode"):
                scene = api("GET","")
                floor = next(p for p in scene["plans"] if p["id"] == plan)
                assert "definition" not in floor and "footprint" not in floor
                assert any(p["id"] == plan for p in c.http("GET",BASE,headers=viewer)[2]["plans"])
                checks["viewer-mode"] = True
                put("viewer-plan",plan)
            if requested("revoke"):
                c.query(f"DELETE FROM bacuri_access.point_grants WHERE point_id='{point}'")
                assert c.http("GET", BASE+"/plans/"+plan,headers=viewer)[0] in (403,404)
                scene = c.http("GET",BASE,headers=viewer)[2]
                assert not scene["plans"] and not scene["placements"],scene
                checks["revoke"] = True
            if (shared/"window-finished").exists():
                if checks.get("revoke"):
                    (report/"map-management-site.json").write_text(json.dumps(checks,indent=2))
                return
            time.sleep(.05)
        raise TimeoutError("Map management workstation")


if __name__ == "__main__":
    run()

