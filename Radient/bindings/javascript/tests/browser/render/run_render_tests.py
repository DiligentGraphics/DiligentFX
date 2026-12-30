"""Run the complete Radient render manifest in one browser/Wasm session."""

import argparse
import json
import os
from pathlib import Path
import re
import sys

ROOT = Path(__file__).resolve().parents[6]
sys.path.insert(0, str(ROOT / "BuildTools/Bindings/javascript/tests"))
from run_browser_tests import run


class CaptureWriter:
    """Write the selected image list before rendering, then account for every upload."""

    def __init__(self, mode, output, golden_root, prefix, cache_output_dir=None):
        self.mode = mode
        self.output = output
        self.golden_root = golden_root
        self.prefix = prefix
        self.pending = None
        self.cache_path = cache_output_dir / "RadientRenderStateCache.bin" if cache_output_dir else None
        self.cache_data = None
        if self.cache_path:
            # A failed run must not leave a previous build's cache available for packaging.
            self.cache_path.unlink(missing_ok=True)

    def write_manifest(self, plan):
        if self.pending is not None or not plan:
            raise ValueError("Duplicate or empty capture manifest")
        images = []
        pending = set()
        seen = set()
        for image in plan:
            name = image["path"]
            # Paths must be unique on case-insensitive filesystems. Uploads use the original spelling.
            if not re.fullmatch(r"[A-Za-z0-9_]+/[A-Za-z0-9_]+_wgpu\.png", name) or name.casefold() in seen:
                raise ValueError(f"Invalid or duplicate capture name: {name}")
            seen.add(name.casefold())
            images.append({**image, "path": (self.prefix / name).as_posix()})
            pending.add(name)
        directory = self.output if self.mode == "compare" else self.golden_root
        directory.mkdir(parents=True, exist_ok=True)
        with (directory / "manifest_chrome_wgpu.json").open("w", encoding="utf-8") as stream:
            json.dump({"version": 1, "images": images}, stream, indent=2, allow_nan=False)
            stream.write("\n")
        self.pending = pending

    def write_artifact(self, name, data):
        if self.cache_path and name == self.cache_path.name:
            # Defer publishing the archive until the browser reports a successful run.
            if self.pending is None or self.pending:
                raise ValueError("Received render state cache before all captures")
            if not data or self.cache_data is not None:
                raise ValueError("Empty or duplicate render state cache")
            self.cache_data = data
            return

        difference = re.fullmatch(r"[A-Za-z0-9_]+/[A-Za-z0-9_]+_wgpu_diff\.png", name)
        if self.pending is None or not (difference or name in self.pending):
            raise ValueError(f"Unexpected capture: {name}")
        if self.mode != "update":
            output = self.output / name
            output.parent.mkdir(parents=True, exist_ok=True)
            output.write_bytes(data)
        if not difference:
            if self.mode != "compare":
                reference = self.golden_root / self.prefix / name
                reference.parent.mkdir(parents=True, exist_ok=True)
                reference.write_bytes(data)
            # An old PNG on disk is no evidence this invocation captured it.
            self.pending.remove(name)

    def finish(self):
        if self.pending is None:
            raise RuntimeError("Missing capture manifest")
        if self.pending:
            raise RuntimeError(f"Missing captures: {', '.join(self.pending)}")
        if self.cache_path:
            if self.cache_data is None:
                raise RuntimeError("Missing render state cache")
            self.cache_path.parent.mkdir(parents=True, exist_ok=True)
            temporary = self.cache_path.with_suffix(".bin.tmp")
            temporary.write_bytes(self.cache_data)
            temporary.replace(self.cache_path)
            print(f"Saved render state cache: {self.cache_path} ({len(self.cache_data)} bytes)")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--module", type=Path, required=True)
    parser.add_argument("--models", type=Path, default=os.environ.get("RADIENT_BROWSER_TEST_MODELS"))
    parser.add_argument("--assets", type=Path, default=os.environ.get("RADIENT_BROWSER_TEST_ASSETS"))
    parser.add_argument("--reference-directory", type=Path, default=os.environ.get("RADIENT_BROWSER_TEST_REFERENCES"),
                        help="Reference image directory (defaults to <assets>/GoldenImages/Chrome/GLTF)")
    parser.add_argument("--output", type=Path, default=os.environ.get("RADIENT_BROWSER_TEST_OUTPUT", "BrowserRenderResults"))
    parser.add_argument("--cache-output-dir", type=Path,
                        help="Save RadientRenderStateCache.bin here after a successful run")
    parser.add_argument("--manifest", type=Path, default=ROOT / "Tests/RadientRenderTest/assets/RadientRenderTests.json")
    parser.add_argument("--filter", default="*", help="Optional case-name glob; all manifest entries run by default")
    parser.add_argument("--browser", default=os.environ.get("BINDINGS_TEST_BROWSER_EXECUTABLE"))
    parser.add_argument("--width", type=int, default=512)
    parser.add_argument("--height", type=int, default=512)
    parser.add_argument("--timeout", type=float, default=7100)
    parser.add_argument("--case-timeout", type=float, default=180)
    parser.add_argument("--max-channel-error", type=int, default=2)
    parser.add_argument("--max-bad-pixel-ratio", type=float, default=0.0001)
    modes = ("compare", "update", "compare_update")
    parser.add_argument("--golden-image-mode", "--golden_image_mode", choices=modes,
                        default=os.environ.get("RADIENT_BROWSER_TEST_GOLDEN_IMAGE_MODE", "compare"),
                        help="Compare (default), update references, or compare before updating")
    args = parser.parse_args()
    if args.golden_image_mode not in modes:
        parser.error("Invalid RADIENT_BROWSER_TEST_GOLDEN_IMAGE_MODE")
    if not args.models or not args.assets:
        parser.error("Set --models/--assets or RADIENT_BROWSER_TEST_MODELS/RADIENT_BROWSER_TEST_ASSETS")
    if min(args.width, args.height, args.timeout, args.case_timeout) <= 0:
        parser.error("Dimensions and timeouts must be positive")
    if not 0 <= args.max_channel_error <= 255 or not 0 <= args.max_bad_pixel_ratio <= 1:
        parser.error("Invalid comparison tolerance")
    args.models = args.models.resolve(strict=True)
    args.assets = args.assets.resolve(strict=True)
    args.output = args.output.resolve()
    golden_root = (args.reference_directory or args.assets / "GoldenImages").resolve()
    prefix = Path() if args.reference_directory else Path("Chrome/GLTF")
    references = (golden_root / prefix).resolve()
    if args.output == references:
        parser.error("--output and the reference directory must be different")
    captures = CaptureWriter(args.golden_image_mode, args.output, golden_root, prefix, args.cache_output_dir)
    compare = args.golden_image_mode != "update"
    roots = {"models": args.models, "assets": args.assets}
    if compare:
        roots["references"] = references
    args.output.mkdir(parents=True, exist_ok=True)
    args.suite = Path(__file__).with_name("run.mjs")
    args.shared_memory = True
    config = {"manifest": json.loads(args.manifest.read_text(encoding="utf-8")),
              "filter": args.filter, "width": args.width, "height": args.height,
              "caseTimeout": args.case_timeout, "compare": compare,
              "cacheName": captures.cache_path.name if captures.cache_path else None,
              "maxChannelError": args.max_channel_error, "maxBadPixelRatio": args.max_bad_pixel_ratio}

    def handle_post(handler):
        if handler.path not in ("/progress", "/artifact", "/render-report", "/capture-manifest"):
            return False
        size = int(handler.headers.get("Content-Length", "0"))
        if not 0 < size <= 32 * 1024 * 1024:
            handler.send_error(400, "Invalid report size")
            return True
        data = handler.rfile.read(size)
        if len(data) != size:
            handler.send_error(400, "Incomplete report")
            return True
        if handler.path in ("/capture-manifest", "/artifact"):
            try:
                if handler.path == "/capture-manifest":
                    captures.write_manifest(json.loads(data))
                else:
                    captures.write_artifact(handler.headers.get("X-Artifact-Name", ""), data)
            except (OSError, ValueError) as error:
                print(f"Failed to save capture: {error}", file=sys.stderr)
                handler.send_error(400, "Failed to save capture")
                return True
        elif handler.path == "/progress":
            print(json.loads(data)["message"], flush=True)
        else:
            report = json.loads(data)
            (args.output / "results.json").write_text(json.dumps(report, indent=2) + "\n", encoding="utf-8")
        handler.send_response(204)
        handler.end_headers()
        return True

    status = run(args, extra_roots=roots, test_config=config, entry_point="/tests/run.mjs", handle_post=handle_post)
    if status == 0:
        captures.finish()
    return status


if __name__ == "__main__":
    try:
        sys.exit(main())
    except (OSError, ValueError, RuntimeError) as error:
        print(f"Browser render tests failed: {error}", file=sys.stderr)
        sys.exit(1)
