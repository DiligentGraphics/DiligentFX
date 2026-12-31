# Radient SDK

Prebuilt JavaScript/TypeScript bindings and threaded WebAssembly with WebGPU.
No native compiler or Emscripten installation is needed by consumers.

Copy the matching runtime assets into your application's static directory during
its build (for example, Vite's `public` directory):

```sh
npm install @diligentgraphics/radient
npx radient-copy-assets public/radient
```

```ts
import createRadientBrowser from "@diligentgraphics/radient/browser";

const browser = await createRadientBrowser({
    assetBaseURL: new URL("/radient/", location.href),
});
const canvas = document.querySelector<HTMLCanvasElement>("canvas")!;
const target = browser.createCanvasRenderTarget(canvas);
const {status, value: renderer} = browser.engine.CreateRenderer({});
if (status < 0 || !renderer) throw new Error(`CreateRenderer failed: ${status}`);
```

The WebGPU engine can initialize before a canvas exists. Canvas targets require
`GPUCanvasContext.getConfiguration()` and exclusive use of an unconfigured WebGPU
context. Release the target and all views that reference it before reusing the
canvas. The target uses the canvas's initial pixel dimensions.
Call `target.resize(width, height)` between frames to resize it.

After drawing, call `browser.present(target)` once from the main loop before
returning to the browser event loop. For multiple canvases, include each used
target exactly once in the same call, e.g. `browser.present(target, previewTarget)`.
Each canvas can submit GPU work separately. Frame cleanup runs once per call.
For work without a canvas, `browser.present()` flushes commands and finishes the frame.

Use your application's deployment prefix instead of `/` when hosting below a
subdirectory. `assetBaseURL` must be absolute and end with `/`. Keep these files
together: the Wasm binary, its JavaScript runtime, workers, and binding helpers
belong to one package version. Do not bundle or transform the copied files.
Serve `.wasm` as `application/wasm` and `.mjs` as JavaScript. Version the asset
URL when upgrading, so cached files from different releases cannot be mixed.

The published SDK includes `RadientRenderStateCache.bin` alongside the Wasm
module. To reuse the shaders and pipelines from the golden-image suite, fetch
the archive from the same deployment while the browser initializes. Radient
invokes the callback once after Wasm initialization, just before creating the
native engine. Resolve with `undefined` to skip the archive. If the callback
throws or rejects, Radient warns and starts with an empty cache. Any result
other than a `Uint8Array` or `undefined` raises a `TypeError`. You can also pass
a `Uint8Array` directly.

```ts
const assetBaseURL = new URL("/radient/", location.href);
const download = fetch(new URL("RadientRenderStateCache.bin", assetBaseURL))
    .then(async response => response.ok ? new Uint8Array(await response.arrayBuffer()) : undefined)
    .catch(() => undefined);
const browser = await createRadientBrowser({assetBaseURL, renderStateCache: () => download});
```

`browser.exportRenderStateCache()` returns the imported states together with
new shaders and pipelines. Use saved archives only with the matching SDK build.

Hosting requires HTTPS (localhost works for development), WebGPU, and these
response headers:

```
Cross-Origin-Opener-Policy: same-origin
Cross-Origin-Embedder-Policy: require-corp
```

Remote models must allow CORS. Local paths refer to the Wasm virtual filesystem;
`moduleOptions.files` preloads a map of absolute paths to `Uint8Array` values.
Relative GLTF dependencies must also be supplied, preserving directory structure.
Runtime file-picker mounting helpers are not included yet.

The browser preloads one asset worker per logical processor (up to 16) and
one fewer shader compilation worker than logical processors (between 1 and 8).
Override either count with `engineCreateInfo.WorkerThreadCount` or
`shaderWorkerCount`. Use zero for automatic sizing or an integer from 1 through
128 for an explicit count.

Poll asset status between frames while yielding to the browser. Let network
requests finish before disposal. Release acquired interface wrappers with
`dispose()`. Garbage collection does not release native objects. Dispose views
before their render target and release all application objects, including the
renderer, before calling `browser.dispose()`.

For a texture preview, pass a texture asset and the canvas target directly to
`renderer.RenderTexture({pTexture: texture, pRenderTarget: target})`.
The default view composites RGBA over a checkerboard. Set `Swizzle` to map
each output component to a source channel, zero, or one. Set `IsSRGB: true`
to decode source RGB before swizzling. Only sRGB target views encode the
output as sRGB. `RenderTexture()` requires no active scene
frame. For a standalone preview, call
`browser.updateGPUResources(false)` before drawing and `browser.present(target)`
before returning to the event loop. Retry on a later animation frame if the
draw returns `browser.api.RADIENT_STATUS.RADIENT_STATUS_PENDING`.

To read pixels, create the target with `{enableCapture: true}` and allocate a
reusable readback with `browser.engine.CreatePixelReadback()`. Call
`renderer.ReadPixels({pRenderTarget: target, pReadback: readback})` before
presentation. Poll `readback.Map()` on later frames while pending. On success,
`value.toUint8Array()` copies tightly packed rows in the source format.
Call `value.dispose()` in a `finally` block to unmap before reuse.

For CPU-only use, import the default loader from `@diligentgraphics/radient` with
`{assetBaseURL, ...moduleOptions}`. It returns the generated API. In Node,
`assetBaseURL` can be a `file:` URL. GPU browser initialization uses the separate
`/browser` entry point.

`build-info.json` records checkout revisions at packaging time, configuration, and
runtime hashes. Rebuild after source changes before packaging; checkout metadata
does not prove that pre-existing binaries are up to date.
Third-party license texts are included under `licenses/`.
