"""Exercise the native PNG comparison in Node and the browser capture writer."""

import argparse
import json
from pathlib import Path
import struct
import subprocess
import tempfile
import zlib

from run_render_tests import CaptureWriter


def png(width, height, pixels):
    def chunk(kind, data):
        return struct.pack('>I', len(data)) + kind + data + struct.pack('>I', zlib.crc32(kind + data))
    rows = b''.join(b'\0' + pixels[y * width * 3:(y + 1) * width * 3] for y in range(height))
    return (b'\x89PNG\r\n\x1a\n' + chunk(b'IHDR', struct.pack('>IIBBBBB', width, height, 8, 2, 0, 0, 0)) +
            chunk(b'IDAT', zlib.compress(rows)) + chunk(b'IEND', b''))


parser = argparse.ArgumentParser(description=__doc__)
parser.add_argument('--module', type=Path, required=True)
parser.add_argument('--node', required=True)
args = parser.parse_args()
with tempfile.TemporaryDirectory() as directory:
    path = Path(directory)
    (path / 'actual.png').write_bytes(png(2, 1, bytes([10, 20, 30, 40, 50, 60])))
    (path / 'near.png').write_bytes(png(2, 1, bytes([11, 20, 30, 40, 50, 60])))
    (path / 'different.png').write_bytes(png(2, 1, bytes([110, 20, 30, 40, 50, 60])))
    (path / 'size.png').write_bytes(png(1, 1, bytes([10, 20, 30])))
    result = subprocess.run([args.node, str(Path(__file__).with_name('image_tests.mjs')), str(args.module.resolve()), directory])
    if result.returncode:
        raise SystemExit(result.returncode)

    image = {"path": "A/A_wgpu.png", "maxChannelError": 2, "maxBadPixelRatio": 0.0001}
    writer = CaptureWriter("update", path / "results", path / "GoldenImages", Path("Chrome/GLTF"))
    for duplicate in (image["path"], "A/a_wgpu.png", "a/a_wgpu.png"):
        try:
            writer.write_manifest([image, {**image, "path": duplicate}])
        except ValueError as error:
            assert duplicate in str(error)
        else:
            raise AssertionError(f"Duplicate capture was accepted: {duplicate}")
        assert not (path / "GoldenImages/manifest_chrome_wgpu.json").exists()

    # A run without a cache destination only requires the selected PNGs.
    data = (path / "actual.png").read_bytes()
    writer.write_manifest([image])
    writer.write_artifact(image["path"], data)
    writer.finish()

    old = (path / "different.png").read_bytes()
    for mode in ("compare", "update", "compare_update"):
        output = path / mode / "results"
        golden = path / mode / "GoldenImages"
        reference = golden / "Chrome/GLTF" / image["path"]
        reference.parent.mkdir(parents=True)
        reference.write_bytes(old)
        # Each mode must publish only the current run's cache, outside the golden images.
        cache = path / mode / "generated" / "RadientRenderStateCache.bin"
        cache.parent.mkdir()
        cache.write_bytes(b"stale")
        writer = CaptureWriter(mode, output, golden, Path("Chrome/GLTF"), cache.parent)
        assert not cache.exists()
        writer.write_manifest([image])
        manifest = (output if mode == "compare" else golden) / "manifest_chrome_wgpu.json"
        expected = {**image, "path": "Chrome/GLTF/A/A_wgpu.png"}
        assert json.loads(manifest.read_text(encoding="utf-8")) == {"version": 1, "images": [expected]}

        # The reference file already exists, but no new capture has arrived.
        try:
            writer.finish()
        except RuntimeError as error:
            assert image["path"] in str(error)
        else:
            raise AssertionError("Missing capture was accepted")
        writer.write_artifact(image["path"], data)
        assert reference.read_bytes() == (old if mode == "compare" else data)
        if mode != "update":
            assert (output / image["path"]).read_bytes() == data
            writer.write_artifact("A/A_wgpu_diff.png", data)
            assert (output / "A/A_wgpu_diff.png").read_bytes() == data
            assert not (reference.parent / "A_wgpu_diff.png").exists()

        try:
            writer.finish()
        except RuntimeError as error:
            assert "Missing render state cache" in str(error)
        else:
            raise AssertionError("Missing render state cache was accepted")

        archive = b"\x00\x01\xffcache"
        writer.write_artifact(cache.name, archive)
        assert not cache.exists()
        writer.finish()
        assert cache.read_bytes() == archive
        assert not any(golden.rglob(cache.name))
    print("PASS: browser capture manifests, images and render state cache in all three golden image modes")
