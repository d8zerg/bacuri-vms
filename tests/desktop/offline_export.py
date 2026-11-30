"""Build test packages and compare the CLI with the native offline viewer."""

import ctypes
import hashlib
import io
import json
import os
from pathlib import Path
import subprocess
import sys
import tarfile
import tempfile


def identifier(n):
    return f"00000000-0000-4000-8000-{n:012d}"


def write_tar(path, files):
    with tarfile.open(path, "w", format=tarfile.USTAR_FORMAT) as tar:
        for name, data in files.items():
            entry = tarfile.TarInfo(name)
            entry.size = len(data)
            tar.addfile(entry, io.BytesIO(data))


def package(root, codec, signing_key):
    media = root / f"{codec}.mp4"
    hevc = codec == "h265"
    subprocess.run([
        "gst-launch-1.0", "-qe", "videotestsrc", "num-buffers=10",
        f"pattern={'ball' if hevc else 'smpte'}",
        "!", "video/x-raw,format=I420,width=320,height=180,framerate=10/1",
        "!", "x265enc" if hevc else "x264enc", "tune=zerolatency", "speed-preset=ultrafast",
        "!", f"{codec}parse", "!", "mp4mux", "!", "filesink", f"location={media}",
    ], check=True)
    contents = media.read_bytes()
    digest = hashlib.sha256(contents).hexdigest()
    duration = 600_000 if hevc else 1_000_000
    begin = 946_728_000_000_000
    clip_end = begin + duration
    next_begin = clip_end + 700_000

    def clip(a, number):
        b = a + duration
        recorded = a - (200_000 if hevc else 0)
        source = {
            "manifest_version": 1, "site_id": identifier(1), "owner_generation": 1,
            "block_id": identifier(100 + number), "binding_revision": 1,
            **{f"{name}_id": identifier(index + 2) for index, name in enumerate(
               ("point", "recording_node", "recording_epoch", "device", "channel", "profile"))},
            "begin_utc_us": recorded, "end_utc_us": recorded + 1_000_000,
            "time": {"basis": "reception", "received_at_utc_us": recorded,
                     "source_time_us": None, "clock_epoch_id": None, "uncertainty_us": None},
            "media": {"file": "media.mp4", "size_bytes": len(contents), "sha256": digest,
                      "tracks": [{"id": 1, "kind": "video", "codec": codec, "time_scale": 1000}]},
        }
        data = {"state": "recorded", "file": f"clip-{number}.mp4", "begin_utc_us": a, "end_utc_us": b,
                "source": source, "sha256": digest, "size_bytes": len(contents), "transform": "original"}
        if hevc:
            data.update(transform="original_with_decode_context", codec=codec, masks=[], audio=None)
        return data

    manifest = {
        "format": f"bacuri.vms.export.v{2 if hevc else 1}", "site_id": identifier(1), "point_id": identifier(2),
        "export_id": identifier(21 if hevc else 20), "begin_utc_us": begin, "end_utc_us": next_begin + duration,
        "periods": [clip(begin, 1), {"state": "gap", "begin_utc_us": clip_end, "end_utc_us": next_begin,
                                   "reason": "source_offline"}, clip(next_begin, 2)],
    }
    if hevc:
        manifest.update(mode="original", reason="offline playback fixture", audio_requested=False)
    body = json.dumps(manifest).encode()
    signature = ctypes.create_string_buffer(64)
    assert sodium.crypto_sign_detached(signature, None, body, ctypes.c_ulonglong(len(body)), signing_key) == 0
    files = {"manifest.json": body, "manifest.sig": signature.raw.hex().encode(),
             "clip-1.mp4": contents, "clip-2.mp4": contents}
    write_tar(root / f"{codec}.tar", files)
    return files, manifest


def verify(binary, root, package_path, key, expected):
    with tempfile.TemporaryDirectory(dir=root) as temporary:
        with tarfile.open(package_path) as tar:
            tar.extractall(temporary, filter="data")
        result = subprocess.run([binary, key, temporary], capture_output=True, check=False, timeout=10)
    if expected is None:
        assert result.returncode != 0, package_path
    else:
        assert result.returncode == 0 and json.loads(result.stdout) == expected, result.stderr


if __name__ == "__main__":
    assert os.listdir("/sys/class/net") == ["lo"], "Run the offline scenario in a container without a network"
    output, verifier = map(Path, sys.argv[1:])
    sodium = ctypes.CDLL("libsodium.so.23")
    assert sodium.sodium_init() >= 0
    public, secret = ctypes.create_string_buffer(32), ctypes.create_string_buffer(64)
    assert sodium.crypto_sign_keypair(public, secret) == 0
    trust = {"site_id": identifier(1), "algorithm": "Ed25519", "public_key": public.raw.hex()}
    key = output / "trusted-key.json"
    key.write_text(json.dumps(trust))
    wrong = output / "wrong-key.json"
    wrong.write_text(json.dumps(dict(trust, public_key="00" * 32)))
    for codec in ("h264", "h265"):
        members, expected = package(output, codec, secret)
        verify(verifier, output, output / f"{codec}.tar", key, expected)
    verify(verifier, output, output / "h265.tar", wrong, None)
    for name, changed in {
        "signature": dict(members, **{"manifest.sig": b"0" * 128}),
        "media": dict(members, **{"clip-1.mp4": b"changed"}),
        "extra": dict(members, **{"audio-1.wav": b"extra"}),
        "missing": {name: data for name, data in members.items() if name != "clip-2.mp4"},
        "traversal": dict(members, **{"../outside": b"extra"}),
    }.items():
        target = output / f"{name}.tar"
        write_tar(target, changed)
        if name != "traversal":
            verify(verifier, output, target, key, None)
    print("C++ CLI accepted both codecs and refused the changed file sets, signature, media and key")
