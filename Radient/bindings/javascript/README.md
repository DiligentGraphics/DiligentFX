# Radient JavaScript bindings

The bindings expose Radient APIs for scenes, components, mesh and texture
assets, material creation and editing, skeletons, skins, morph targets, animation,
and GLTF/OBJ scene import. They use the real Radient implementation compiled to
Wasm and run in browsers or Node without a graphics device. Owning read-only and
mutable data blobs can also be created without an engine. Renderer and view
bindings also support WebGPU through the [browser adapter](#browser-rendering). See
[API execution coverage](tests/API_COVERAGE.md) for the tested methods and exclusions.

## Build and test

Install the LLVM 22 Python requirements described in
[the generator README](../../../BuildTools/Bindings/README.md), then configure
the DiligentEngine project with the Emscripten toolchain and bindings enabled:

```sh
emcmake cmake -S . -B build/web -G Ninja \
    -DCMAKE_BUILD_TYPE=Debug \
    -DRADIENT_GENERATE_BINDINGS=ON \
    -DRADIENT_BINDINGS_PYTHON_EXECUTABLE=/path/to/bindings-env/bin/python \
    -DRADIENT_BINDINGS_LIBCLANG=/path/to/LLVM-22/lib/libclang.so
cmake --build build/web --target RadientWasm
ctest --test-dir build/web/DiligentFX/Radient/bindings \
    -C Debug -LE Browser --output-on-failure --no-tests=error
```

On Windows, use the environment's `Scripts/python.exe` and LLVM's
`bin/libclang.dll`. `RADIENT_BINDINGS_NODE_EXECUTABLE` can select Node explicitly.
Node 18 or newer is required.

`Radient-GenerateBindingModel` extracts the platform-independent native API.
`Radient-GenerateJavaScript` extracts its browser extension through `Model.json`
and emits wrappers using the adapter configuration in `API.json`. Both files
extend shared configuration in the parent directory. `RadientWasm` compiles the
generated wrapper and links the
existing `Radient` library. Build `RadientWasm` to generate and compile all
required artifacts, then run CTest separately for the model, generation, and Node
integration tests. CTest never generates or rebuilds artifacts. Use `ctest -N` to
list suites and `ctest -R <pattern>` to select them.

Binding tests are registered in the `DiligentFX/Radient/bindings` build directory,
so point `ctest --test-dir` there. Pass `-C Release` for a Release build. Native
builds and standalone configurations of `Radient/bindings` provide only model
generation and tests.

The generated files are under
`build/web/DiligentFX/Radient/bindings/javascript/generated/`.
Keep `Radient.mjs`, `RadientWasm.mjs`, `RadientWasm.wasm`, `runtime.mjs`, and
`byte_access.mjs` together when using the module. `Radient.d.mts` supplies
TypeScript declarations. Generated files are build artifacts, not source files.

The module uses Diligent's threaded Emscripten build. Browser deployments require
cross-origin isolation to make `SharedArrayBuffer` available.

### Reviewing API changes

The checked-in `api_surface.json` sits beside `API.json` and records the reviewed
binding contract. `API.json` supplies generation configuration. The snapshot
contains the selected native declarations and effective JavaScript binding
policies: signatures, descriptor fields and defaults,
inheritance, constants, typedefs, ownership, nullability, array counts, and adapter
contracts. It omits comments, source locations, and generated implementation details.
Native-only fields and methods replaced by scoped access are omitted; the scope's
acquire/release contract is recorded instead. The snapshot always uses Wasm32.

Binding generation writes the current surface to the build directory and compares
it with the reviewed snapshot. Additions, removals, and changes fail the build with
a diff, including APIs generated automatically. Production and browser render-test
bindings both require this check before their generated glue can be compiled.
Normal builds never update the checked-in snapshot. Unit tests separately verify
the checker's behavior.

For an intentional API change, let the build regenerate the current surface (it
will stop at the comparison). Add or update the corresponding tests, then explicitly
accept the generated surface by running this script from the DiligentEngine root:

```sh
python DiligentFX/BuildTools/Bindings/api_surface.py \
    --actual build/web/DiligentFX/Radient/bindings/javascript/generated/api_surface.json \
    --baseline DiligentFX/Radient/bindings/javascript/api_surface.json --update
```

Use your configured build directory in place of `build/web`. The script copies the
freshly generated contract; it does not parse headers or rebuild bindings. Review
and commit the snapshot diff together with the API and test changes, then resume
the build and run the binding tests. There is no CMake update target or option.
The snapshot requires acknowledgment of API changes; it does not prove that new
tests were added or that behavior changed without a declaration change is covered.

### Browser tests

After building `RadientWasm`, with Chrome, Chromium, or Edge installed, run:

```sh
ctest --test-dir build/web/DiligentFX/Radient/bindings \
    -C Debug -L Browser --output-on-failure --no-tests=error
```

The runner discovers the browser automatically. Set the environment variable
`BINDINGS_TEST_BROWSER_EXECUTABLE` when running CTest to select a specific
executable. This setting is shared with the generic binding tests and requires
no reconfiguration or rebuild. No browser automation package or download is needed.

The `Radient-JavaScript-Browser-*` CTest suites run the same cases as Node
against the generated production Wasm module. A temporary local server sends the
cross-origin isolation headers needed for shared memory. The test checks that isolation and shared memory are active.
Chrome runs headlessly with a temporary profile; the runner closes it after the
tests. Failed assertions, loading errors, and a 60-second timeout fail the test.
The runner also supports headless Edge for local Windows testing.

## Owning blobs

Both factories accept `{Size?: bigint, pData?: Uint8Array | null}` and return
`{status, value}`. `CreateRadientDataBlob` always selects COPY storage; its
JavaScript signature has no storage-mode argument. `CreateRadientMutableDataBlob`
creates owning mutable storage. Omitted sizes default to zero; an omitted or null
`pData` initializes the requested storage to zero. When supplied, the first `Size`
bytes of the array view are copied during creation.

```javascript
import loadRadient from "./generated/Radient.mjs";

const api = await loadRadient();
const {status, value: blob} = api.CreateRadientMutableDataBlob({Size: 4n});
if (blob === null) throw new Error(`Blob creation failed: ${status}`);

try {
    const result = blob.BeginWrite();
    if (result.value === null) throw new Error(`Write access failed: ${result.status}`);
    try {
        result.value.copyFrom(new Uint8Array([17, 128, 254, 42]));
    } finally {
        result.value.dispose();
    }

    console.log(blob.GetSize()); // 4n
} finally {
    blob.dispose();
}
```

`OnLastReaderReleased`, `OnDestroy`, and `pUserData` are native-only fields.
Supplying them in a JavaScript descriptor is an error, even with a null value.
They retain their null native defaults. REFERENCE storage is not exposed. The
native headers and language-neutral model still include all these capabilities.

## Access and ownership

`BeginRead()` and `BeginWrite()` return a status and a scoped access object, or
null on failure. Read access supports `readByte`, `copyTo`, and `toUint8Array`;
write access additionally supports `writeByte` and `copyFrom`. See the
[general byte-access contract](../../../BuildTools/Bindings/javascript/README.md#scoped-byte-access)
for the method signatures and bounds rules.

The scope retains the blob until `dispose()` ends access. Native memory is never
exposed as a JavaScript array view. Copies returned by `toUint8Array()` remain
usable after the scope ends. Access methods fail after disposal, and garbage
collection does not close scopes or release interface wrappers.

Multiple readers may coexist. Writes and `Resize(NewSize)` fail with
`RADIENT_STATUS_INVALID_OPERATION` while conflicting access is active. Native
statuses are returned unchanged; invalid JavaScript values throw before calling
the native API. Resizing preserves the retained prefix and zero-initializes added
bytes.

`QueryInterface(api.IRadientDataBlob)` and
`QueryInterface(api.IRadientMutableDataBlob)` return separately owned wrappers.
All wrappers for the same native blob share its access state. A read-only blob
cannot be queried for the mutable interface. Dispose every acquired wrapper.

## Tests

The integration tests call production Radient through the generated JavaScript
and Wasm module. They cover creation, initial-data ownership, access conflicts,
resizing, error statuses, interface queries, scope lifetimes, and active access
across Wasm memory growth. The Node and browser runners share these test cases.
Detailed marshalling tests remain in the general generator's mock-based suite.
CI runs the Node suites and the browser tests on Linux in Debug and Release,
using the runner image's preinstalled Chrome. No renderer or GPU is needed.

## Engine resource configuration

`RadientEngineCreateInfo.Resources` accepts a partial
`RadientResourceManagerCreateInfo` to configure GPU resource pools. Omitted fields
keep their native defaults. The three 64-bit byte limits (`MaxIndexBufferSize`,
`MaxMorphTargetBufferSize`, and `TextureAtlasMipLevel0Size`) use JavaScript `bigint`;
the other fields use `number`. Zero retains each field's documented native meaning.
These settings take effect when the engine has a GPU backend.

```js
const browser = await createRadientBrowser({
    engineCreateInfo: {Resources: {
        TextureAtlasSize: 1024,
        TextureAtlasMipLevel0Size: 4n * 1024n * 1024n,
        VertexPoolSize: 32768,
    }},
});
```

## Scenes

`Radient/bindings/API.json` selects entry points and supplies semantic overrides;
referenced types, ordinary reference policies, and inherited interface ownership
are discovered automatically. `javascript/Model.json` adds browser-specific
entry points. Portable adapters live in `bindings/Adapters.json` and
`bindings/NativeAdapters.*`; `javascript/API.json` adds JavaScript exclusions.
The Wasm target links the production Radient library.
In addition to owning data blobs, it exposes engine/scene creation and scene writers
for entity names, hierarchy, visibility, and transforms. `CreateRadientEngine`
creates an engine without a GPU backend; use the browser adapter for WebGPU.
Externally supplied thread pools and native backend objects are not exposed.

```js
const {status, value: engine} = api.CreateRadientEngine({WorkerThreadCount: 1});
if (status !== api.RADIENT_STATUS.RADIENT_STATUS_OK) throw new Error("Engine creation failed");
const {value: scene} = engine.CreateScene({Desc: {Name: "Example"}});
const {value: writer} = engine.CreateSceneWriter(scene);
try {
    const {value: entity} = writer.CreateEntity({Name: "Root"});
    writer.SetLocalTransform(entity, {Position: {x: 2, y: 3, z: 4}});
    writer.CommitChanges();
    console.log(scene.GetWorldMatrix(entity).value.Data); // Float32Array snapshot
    console.log(scene.GetRootEntities(10).value.pEntities); // BigUint64Array snapshot
} finally {
    writer.dispose();
    scene.dispose();
    engine.dispose();
}
```

Check native status values when using the API. Entity IDs and revisions use `bigint`;
outputs are independent JavaScript snapshots. `GetScene()` returns a retained wrapper
that must also be disposed. Writers modify the shared scene immediately;
`CommitChanges()` refreshes derived transforms and visibility, rather than publishing
a transaction. Omitted descriptor members and default arguments keep native defaults.

Standalone `createRadient()` preloads `RADIENT_BINDINGS_PTHREAD_POOL_SIZE` workers
(one by default). The WebGPU browser adapter sizes its own pools as described below.
For standalone modules, set `WorkerThreadCount` explicitly and size the pool for
all simultaneously active engines. `WorkerThreadCount: 0` retains native automatic
sizing and can exceed the preloaded pool. Additional workers need the browser
event loop to start. Joining those workers synchronously can deadlock. Preloading
allows immediate engine creation and disposal in synchronous JavaScript code.
Browser hosting must supply the cross-origin isolation headers required by shared
Wasm memory.

Real-library integration suites in `Radient/bindings/javascript/tests/*_tests.mjs` are
discovered by CMake and run unchanged in Node and a browser. They check public API
selection, metadata, marshalling, ownership, and a few connected scene operations;
native tests remain responsible for exhaustive scene behavior.

## Transmission filtering

Views use high-quality filtering by default to reduce shimmer through rough
glass as the camera moves. For lower GPU cost, select standard filtering with
`Transmission.Filter` when creating a view or call `SetTransmission` on an
existing view.

```js
view.SetTransmission({
    Filter: api.RADIENT_TRANSMISSION_FILTER.RADIENT_TRANSMISSION_FILTER_STANDARD,
});
```

Call `view.SetTransmission({})` to restore the default settings.

## Post-processing quality profiles

`ApplyRadientSSAOQualitySettings`, `ApplyRadientSSRQualitySettings` and
`ApplyRadientTAAQualitySettings` each return a copy of the descriptor with the
selected quality profile applied. They preserve whether the effect is enabled.
You can override individual settings before passing the result to `SetSSAO`,
`SetSSR` or `SetTemporalAntiAliasing`.

For TAA, you can override `HistoryFilter` and `ClippingNeighborhood`
independently. The profile preserves `TemporalStabilityFactor`.

```js
const profile = api.RADIENT_QUALITY_PROFILE.RADIENT_QUALITY_PROFILE_BALANCED;
const occlusion = api.ApplyRadientSSAOQualitySettings(profile, ssao);
if (occlusion.status === api.RADIENT_STATUS.RADIENT_STATUS_OK) {
    occlusion.value.Enabled = true;
    view.SetSSAO(occlusion.value);
}

const reflections = api.ApplyRadientSSRQualitySettings(profile, ssr);
if (reflections.status === api.RADIENT_STATUS.RADIENT_STATUS_OK) {
    reflections.value.Enabled = true;
    view.SetSSR(reflections.value);
}

const antiAliasing = api.ApplyRadientTAAQualitySettings(profile, taa);
if (antiAliasing.status === api.RADIENT_STATUS.RADIENT_STATUS_OK) {
    antiAliasing.value.Enabled = true;
    view.SetTemporalAntiAliasing(antiAliasing.value);
}
```

## Camera and light components

`SetCamera(entity, descriptor)` and `SetLight(entity, descriptor)` add or replace
components through a scene writer. Omitted fields take native defaults on each
call; these methods replace the component rather than patching individual fields.
`GetCamera(entity)` and `GetLight(entity)` return `{status, value}` with independent
descriptor snapshots, including nested clipping-range and color objects. Check
the status: absent components return `RADIENT_STATUS_NOT_FOUND` with default data.

```js
writer.SetCamera(cameraEntity, {
    Projection: api.RADIENT_CAMERA_PROJECTION.RADIENT_CAMERA_PROJECTION_PERSPECTIVE,
    FocalLength: 35,
    ClippingRange: {x: 0.1, y: 500},
});
writer.SetLight(lightEntity, {
    Type: api.RADIENT_LIGHT_TYPE.RADIENT_LIGHT_TYPE_POINT,
    Color: {x: 1, y: 0.75, z: 0.5},
    Intensity: 4,
});
scene.HasComponent(cameraEntity, api.RADIENT_COMPONENT_TYPE_CAMERA);
writer.RemoveComponent(lightEntity, api.RADIENT_COMPONENT_TYPE_LIGHT);
```

Component type constants are `bigint`; projection/light-type enumerators are
numbers. Camera and light units and validation rules follow the native descriptors.
Setting these components does not create a renderer or require a graphics device.

## Mesh assets

Use `engine.GetAssetManager()` to create meshes from blob-backed vertex/index
data or the cube/sphere helpers. Vertex layouts use nested descriptor arrays;
`ppVertexBuffers` contains one blob wrapper per `VertexLayout.BufferCount`.
Radient retains source blobs during processing. Loading can return either `OK`
or `PENDING`; poll `GetRadientAssetLoadStatus()` asynchronously. CPU-only loading
completes without GPU uploads.

Mesh descriptions are copied snapshots. Interface fields returned by scene or
asset getters are retained wrappers and must be disposed separately.

## Textures

`LoadTexture` accepts either an encoded `pDataBlob` or a `pTextureData` descriptor
with per-mip blobs, offsets, and strides. Native defaults apply, including
generation of missing mip levels for uncompressed raw data.
`EncodedTextureIsSRGB` applies only to encoded images; raw data uses its format.
Loading retains its blobs, so their JS wrappers can be disposed after submission.
Await CPU load completion before inspecting the final texture description.

## Materials

Create a standard definition through the asset manager, then create materials
from that definition. Parameter names are exported as constants; definitions
also enumerate their actual parameter set and resolve names to handles.
Reflected default values are copied `Uint8Array` snapshots; their byte count is
computed by Radient from the parameter type and array size. Texture references
returned in descriptions and component snapshots are separate owned wrappers.

Material `GetParameter(handle, byteCount)` returns copied bytes;
`SetParameter(handle, bytes, byteCount)` accepts a `Uint8Array`. Use a byte view
of a typed array for numeric values. Counts must match the reflected type and
array size. Writers copy assignments and apply them on `Commit()`. Texture
assignments follow the native contract: initialize them before querying material
load status; texture changes after finalization are rejected.

## Skeletons and skins

Skeleton/skin descriptions and joint arrays are copied snapshots. Pose writers
support deferred propagation just like native code. `ComputeSkinningMatrices`
queries the skin joint count natively and returns an array of matrix snapshots;
JavaScript does not allocate or size native matrix storage. Its optional boolean
arguments retain their native defaults.

Morph data uses blob-backed deltas in mesh creation. Create weights after mesh
CPU loading completes. `GetWeights()` returns a copied `Float32Array`, sized from
`GetWeightCount()` natively; use `SetWeights()` to modify the native object.

## Animation

Clips accept typed keyframe times and copied value bytes. Bind targets to the
scene writer, a material, a skeleton pose, or morph weights through
`QueryInterface(api.IRadientAnimationDestination)`. `Evaluate()` performs the
native update; direct writable native output pointers are never exposed.
Registry snapshots retain every returned clip and binding independently, so
dispose those wrappers after use, including when the registry entry is removed.

### Scene imports without a GPU

Pass model files and their relative dependencies when creating the module:

```js
const api = await createRadient({files: {
    "/assets/model.glb": new Uint8Array(await (await fetch("model.glb")).arrayBuffer()),
}});
const result = manager.LoadScene({URI: "/assets/model.glb"});
```

`files` copies bytes into the module's virtual filesystem before initialization.
Paths are absolute POSIX paths. Native loaders can resolve adjacent files using
ordinary relative URIs; provide those files under the corresponding paths too.
Poll `GetRadientAssetLoadStatus()` while yielding to the JavaScript event loop.
Use `InstantiateScene()` for an existing scene asset, or `ImportScene()` to load
and instantiate together. Call `ProcessPendingImports()` to finish pending scene
instantiations. An optional animation registry receives the imported bindings.

Use `ImportSceneWithInfo()` or `InstantiateSceneWithInfo()` to match animation
targets to entities in a specific instance. Both return an owned
`value.ppInstantiation` on success or while pending. Call its `GetState()`
method to check that instance's status. While pending, only `value.RootEntity`
is available. Keep the importer alive and call `ProcessPendingImports()` as
loading progresses.

On success, read `value.pAnimationEntityMaps ?? []` from the snapshot. Match
`Schema` by value, then look up the target's `Object` in `pObjects`. Each
matching index in `pEntities` identifies an instance of that object. Both
arrays are copied `BigUint64Array` values. The maps include nodes, morph
weights and lights even without an animation registry. Dispose the
instantiation wrapper after copying the snapshot.

The integration tests load generated GLB and OBJ/MTL files, inspect their scene
components, and evaluate imported animation in both Node and Chromium.

## Browser rendering

Build with `-DDILIGENT_NO_WEBGPU=OFF`. The browser entry point,
`RadientBrowser.mjs`, is copied alongside the generated bindings, with
`RadientBrowser.d.mts` for TypeScript (using the browser WebGPU types).
It requests a WebGPU adapter and device asynchronously and creates a GPU-backed
engine in a new Wasm module. Initialization requires no canvas. You can create a canvas target before
creating a renderer by passing an `HTMLCanvasElement` to
`browser.createCanvasRenderTarget()`.
The canvas must have an unconfigured WebGPU context, and the browser must
support `GPUCanvasContext.getConfiguration()` to verify that it is available.
Leave the context under Radient's control until the target and all views
referencing it have been released. The generated factory is an internal bridge
and cannot select a canvas directly.
Use HTTPS or localhost and serve the cross-origin isolation headers required by
Wasm workers.

```js
import createRadientBrowser from "./generated/RadientBrowser.mjs";

const browser = await createRadientBrowser();
const {engine, api} = browser;
function value(result) {
    if (result.status < 0 || result.value === null) throw new Error(`Radient status ${result.status}`);
    return result.value;
}
const canvas = document.querySelector("canvas");
const target = browser.createCanvasRenderTarget(canvas);
const renderer = value(engine.CreateRenderer({}));
const scene = value(engine.CreateScene({}));
const view = value(renderer.CreateView({pScene: scene, pRenderTarget: target}));
// Populate the scene and set view.Camera through the regular generated API.

function render(time, deltaTime) {
    const status = renderer.BeginFrame({Time: time, DeltaTime: deltaTime});
    if (status < 0) throw new Error(`BeginFrame failed: ${status}`);
    try {
        const result = renderer.Render({pView: view});
        if (result < 0) throw new Error(`Render failed: ${result}`);
    } finally {
        renderer.EndFrame();
        browser.present(target);
    }
}
// Invoke render from requestAnimationFrame, with time values in seconds.
// Do not await between rendering and presentation: canvas textures expire
// when control returns to the browser.

target.resize(1280, 720); // Physical pixels; call between frames.
console.log(target.GetSize()); // {Width: 1280, Height: 720}; the target is retained.

// Stop the animation loop, then release all application-owned objects.
view.dispose();
scene.dispose();
target.dispose();
renderer.dispose();
browser.dispose();
```

Call `browser.present(...targets)` once from the main render loop after drawing
and before yielding to the browser. Include each canvas used by the batch exactly
once. The adapter processes targets in order without checking for duplicates.
All browser swap chains are non-primary, so the adapter performs frame cleanup
once after presenting the targets. Each swap chain can still submit GPU commands
separately. For a batch without a canvas, `browser.present()` flushes the
immediate context and performs the same cleanup.

When rendering is paused, call `browser.updateGPUResources(true)` on the render
thread between frames to advance queued uploads and submit all commands on the
immediate context. Submission does not wait for GPU completion. To batch updates,
pass `false` and submit later with `browser.updateGPUResources(true)` or
`browser.present(...targets)`. Without submission, uploads can stall when staging
pages run out. During normal rendering, `BeginFrame()` already advances uploads.

The browser helper throws on failure. The underlying
`api.UpdateRadientGPUResources(engine, flushContext)` returns the native status.
On CPU-only engines it returns `RADIENT_STATUS_OK` without doing any GPU work.

`moduleOptions` accepts the same options as `Radient.mjs`, including virtual
filesystem `files` for asset loading. `powerPreference` and `forceFallbackAdapter`
are forwarded to WebGPU adapter selection.

`createRadientBrowser()` preloads separate pools for asset processing and shader
compilation before creating the engine. This allows immediate disposal even if
canvas setup fails. The browser uses `navigator.hardwareConcurrency` (or four
if unavailable) to choose the defaults.

| Option | Automatic worker count |
| --- | --- |
| `engineCreateInfo.WorkerThreadCount` | Logical processors, capped at 16 |
| `shaderWorkerCount` | Logical processors minus one, clamped to 1 through 8 |

Omit an option or pass zero for automatic sizing. Each explicit count must be
an integer from 1 through 128. Allow network loads to finish before disposal
because their callbacks need the browser event loop.

The lower-level `api.CreateRadientBrowserEngine()` takes a single
`RadientBrowserEngineCreateInfo`. Its `Engine` field contains the portable
Radient settings, and `NumShaderCompilationThreads` configures the WebGPU
device. Both `Engine.WorkerThreadCount` and `NumShaderCompilationThreads` must
already be positive and fit within the available preloaded workers.

The returned `RadientCanvasRenderTarget` is an `IRadientRenderTarget` with a
`canvas` property and a `resize(width, height)` method. It takes its initial
size from `canvas.width` and `canvas.height`. Resize between frames using positive
physical pixel dimensions. The adapter leaves CSS sizing to the application.
Skip rendering while a canvas has zero size. To switch canvases, release views
using the target, dispose the target, and create a target for the new canvas.
Observe `device.lost` and `uncapturederror` on `browser.device`. The application
is responsible for device recovery.

Renderer and view methods are exercised without a GPU in both Node and the
browser. WebGPU-enabled builds additionally register
`Radient-JavaScript-Browser-WebGPU`, which checks real device attachment, headless
and multi-canvas presentation, resizing an existing target, and shutdown. This
test requires a working browser WebGPU adapter and fails if one is unavailable.
The golden-image suite below covers rendered glTF scenes.

### Render state cache

Pass a trusted `Uint8Array` from the same Radient build as `renderStateCache`
when creating a browser. The engine copies the archive during initialization.
If the archive is missing, empty, corrupt, or incompatible, the engine starts
with an empty cache and collects shaders and pipelines as it renders. A later
export can replace the saved archive.

To overlap loading with startup, start reading the archive before calling
`createRadientBrowser()` and pass `renderStateCache: () => download`, where
`download` is the pending promise. Radient calls the function once after Wasm
initialization and awaits it immediately before creating the native engine.
The callback can limit the remaining wait and resolve with `undefined` to
skip the archive. If the callback throws or rejects, Radient logs a warning
and starts with an empty cache. Returning a value other than a `Uint8Array`
or `undefined` raises a `TypeError`.

If cache creation fails, rendering continues without caching.
`exportRenderStateCache()` and `getRenderStateCacheStats()` then throw.

```js
const browser = await createRadientBrowser({
    renderStateCache: savedBytes,
    renderStateCacheCompression: "fast",
});
// Render the desired scenes and wait for pending pipelines to become ready.
const updatedBytes = browser.exportRenderStateCache();
```

`renderStateCacheCompression` controls how the engine stores newly archived
shaders on export. The default `"fast"` favors compression speed. Use `"high"`
to favor smaller archives or `"none"` to disable compression. Imported shaders
retain their original compression, so start with an empty cache to apply a
new mode to all shaders. The engine decompresses shaders automatically.

The returned `Uint8Array` contains the imported shaders and pipelines together
with newly cached ones. It remains valid after `browser.dispose()`. Export is
synchronous and can wait for compilation. Call it between frames at an
occasional checkpoint. The application controls storage and should discard
saved archives when updating the SDK.

`browser.getRenderStateCacheStats()` returns cumulative lookup counts for
`Shaders` and `Pipelines`. Each has `NumMemoryHits`, `NumArchiveHits`, and
`NumMisses` as `bigint` values. The query does not wait for pending work.
For an exact interval, take snapshots before and after the workload with
all outstanding pipelines ready at both points.

`browser.getArchiveStats(updatedBytes)` inspects a trusted archive without
loading it into the engine. `NumStandaloneShaders` counts named shaders.
`CompressedShaders` and `UncompressedShaders` report the number and stored
data size of shader records, including those used by pipelines. Records
can be shared. Compare the sum of their `DataSize` fields with
`OriginalShaderDataSize` to measure compression independently of metadata.

### Texture previews

`renderer.RenderTexture()` draws a filterable 2D texture asset from the same
engine into an existing render target. It requires no scene, view, or active
frame. JavaScript uses the engine's immediate context automatically.

For a standalone preview, call this function from `requestAnimationFrame`
with the browser, renderer, and canvas target created above. Keep the wrappers
alive and retry on the next animation frame if it returns `false`.

```js
function drawAlpha(texture) {
    const {RADIENT_TEXTURE_COMPONENT_SWIZZLE_A: A,
           RADIENT_TEXTURE_COMPONENT_SWIZZLE_ONE: ONE} = api.RADIENT_TEXTURE_COMPONENT_SWIZZLE;
    browser.updateGPUResources(false);
    const status = renderer.RenderTexture({
        pTexture: texture,
        pRenderTarget: target,
        Swizzle: {R: A, G: A, B: A, A: ONE},
    });
    // Submit uploads even when the texture or pipeline is still pending.
    browser.present(target);
    if (status === api.RADIENT_STATUS.RADIENT_STATUS_PENDING) return false;
    if (status !== api.RADIENT_STATUS.RADIENT_STATUS_OK) throw new Error(`RenderTexture failed: ${status}`);
    return true;
}
```

Omit `Swizzle` for RGBA over a checkerboard. Each component defaults to
identity. For a packed metallic-roughness preview, set R to
`RADIENT_TEXTURE_COMPONENT_SWIZZLE_ZERO` and A to
`RADIENT_TEXTURE_COMPONENT_SWIZZLE_ONE` to preserve green and blue and ignore
transparency. Set `IsSRGB: true` to decode source RGB when available before
filtering and swizzling. Only sRGB target views encode output as sRGB.

By default the image fits the full target with its aspect ratio preserved.
Pass `DstRect: {X, Y, Width, Height}`
in physical pixels from the top left to restrict the draw, or set
`PreserveAspectRatio: false` to stretch the image.

When rendering a scene and a preview together, `BeginFrame()` already advances
uploads. Draw the preview after `Render()`, either before or after `EndFrame()`.
For an overlay on the scene canvas, keep `browser.present(target)`. For a
separate preview canvas, call `browser.present(target, previewTarget)` from the
main loop after both draws. The preview component only records its draw.

## Pixel readback

Create a canvas target with `{enableCapture: true}` and a reusable readback with
`browser.engine.CreatePixelReadback()`. After drawing, call `ReadPixels()`
before the main loop presents the target. The copy reads the current back
buffer. Omit `SrcRect` for the full view or specify `{X, Y, Width, Height}`
in physical pixels from the top left.

```js
const {RADIENT_STATUS_OK: OK, RADIENT_STATUS_PENDING: PENDING} = browser.api.RADIENT_STATUS;
const created = browser.engine.CreatePixelReadback();
if (created.status !== OK) throw new Error("Could not create pixel readback");
const readback = created.value;

// In the main loop, after drawing the frame to capture.
const status = renderer.ReadPixels({pRenderTarget: target, pReadback: readback});
browser.present(target);
if (status !== OK) throw new Error("Could not record pixel readback");

// Call once per subsequent frame until this returns an image.
function pollPixels() {
    const {status, value: bytes} = readback.Map();
    if (status === PENDING) return null;
    if (status !== OK) throw new Error("Could not map pixels");
    try {
        return {desc: readback.GetDesc(), pixels: bytes.toUint8Array()};
    } finally {
        bytes.dispose();
    }
}
```

`Map()` never waits. Yield to the browser between attempts. The read-only
scope exposes tightly packed rows from top to bottom in `GetDesc().Format`.
Use `copyTo()` to reuse an existing array. Disposing the scope calls native
`Unmap()` and allows the next `ReadPixels()` on this object. Each readback
supports one outstanding copy. Call `readback.dispose()` at shutdown.

## Browser golden-image tests

Build `RadientBrowserRenderTest` in a WebGPU-enabled Emscripten configuration.
It links the production Radient library and generated bindings, plus test-only
PNG encoding and image comparison helpers. `RadientWasm` does not contain those helpers.

The suite reads `Tests/RadientRenderTest/assets/RadientRenderTests.json` unchanged.
Every entry, animation timestamp, and debug visualization runs by default at
512 x 512 pixels. A single browser page and Wasm instance share the engine,
renderer, view, and pixel readback across cases. Scene import, cameras, lighting,
animation, frame preparation, and readback requests all use the production
JavaScript bindings.

Provide a checkout of glTF-Sample-Assets and the `radient` branch of
DiligentGraphics/DiligentTestData. Chrome references live in
`GoldenImages/Chrome/GLTF/<case>/<capture>_wgpu.png`, alongside the native
references in `GoldenImages/GLTF`. Shared assets, including environment maps,
remain common to both suites. `GoldenImages/Chrome/metadata.json` records the
browser and rendering configuration used for the reference images.

```sh
python Radient/bindings/javascript/tests/browser/render/run_render_tests.py \
  --module <build>/DiligentFX/Radient/bindings/javascript/tests/browser/render/generated/Radient.mjs \
  --models <glTF-Sample-Assets> --assets <DiligentTestData> \
  --output <BrowserRenderResults> --browser <chrome-executable-or-wrapper>
```

The browser executable and asset locations are run-time settings. CTest uses
`BINDINGS_TEST_BROWSER_EXECUTABLE`, `RADIENT_BROWSER_TEST_MODELS`,
`RADIENT_BROWSER_TEST_ASSETS`, and `RADIENT_BROWSER_TEST_OUTPUT` for these paths.
Use `--reference-directory` (or `RADIENT_BROWSER_TEST_REFERENCES`) to override
the reference directory, for example for a future `GoldenImages/Safari/GLTF`
baseline in the same branch.

Run `ctest -R Radient-Browser-GoldenImages --verbose` from the bindings build
directory. The Emscripten workflow runs Chrome/SwiftShader in `update` mode.
The browser test artifact contains the logs and `results.json` with capture,
case, and total timings. A [separate comparison job](../../../Tests/README.md#comparing-ci-captures-again)
checks the captured PNGs against the current references and uploads differences.

The `Radient-Browser-GoldenImages` CTest uses `renderStateCacheCompression: "high"`
and exports the shared engine's render state cache once after all captures
succeed. It writes
`<build>/DiligentFX/Radient/bindings/javascript/generated/RadientRenderStateCache.bin`
alongside the SDK. The archive contains the shaders and pipelines used by the
rendered cases. Each run removes the previous archive before rendering.

When invoking `run_render_tests.py` directly, pass `--cache-output-dir <directory>`
to request an archive. Use a separate directory for filtered runs so a partial
archive cannot replace the full build's cache.

Use `--filter 'Animated*'` to narrow a local run. Set `--golden_image_mode`
(also `--golden-image-mode` or `RADIENT_BROWSER_TEST_GOLDEN_IMAGE_MODE` for CTest)
to select a [golden image mode](../../../Tests/README.md#radient-render-tests).
The default `compare` leaves references untouched. Use `update` to write new
images without reading references, or `compare_update` to compare first and
replace the references even when comparison fails.

Before rendering, the runner writes `manifest_chrome_wgpu.json` to `--output`
in `compare` mode and to `<assets>/GoldenImages` in both update modes. Image paths
are relative to `GoldenImages` and include `Chrome/GLTF`. With an explicit
`--reference-directory`, that directory becomes the root for image paths and
for the manifest in update modes. The manifest records the effective RGB
comparison limits for each selected capture. The defaults are a channel error
of 2 and a bad-pixel ratio of 0.0001.

The runner calls `renderer.ReadPixels()` before presenting the canvas. After
presentation it polls `SaveBrowserImageCapture(readback, path)`, yielding to
the browser while the copy is pending. The helper maps the readback, encodes
the PNG directly from the mapped rows, and unmaps it for the next capture.
The test runner passes `{enableCapture: true}` as the second argument to
`browser.createCanvasRenderTarget()` to enable copy-source usage on the target's
swap chain. Capture is disabled by default.

The filesystem resolver can be created with `CreateRadientFilesystemAssetResolver`
and supplied through `RadientEngineCreateInfo.Assets.pAssetResolver`. Its optional
`BaseDirectory` supplies the base for relative top-level requests; dependencies
resolve relative to their referring asset. The engine retains the resolver, so
its application wrapper may be released after engine creation. Resolver I/O
methods are native-only. Without an explicit resolver, the engine routes local paths to the
filesystem and HTTP/HTTPS URLs to the network. Browser paths refer to the virtual filesystem.

`CreateRadientNetworkAssetResolver` accepts `ConnectTimeoutMs`, `RequestTimeoutMs`,
and `MaxRedirects`. Pass its returned resolver through
`RadientEngineCreateInfo.Assets.pAssetResolver`; the engine retains it, so the
language wrapper can be closed/disposed after engine creation. Resolver methods
remain native-only. Use the factory when custom network settings are needed;
default routing already supports ordinary HTTP/HTTPS loading.

Browser networking uses fetch and obeys CORS. Load through the asset manager and
poll `GetRadientAssetLoadStatus()` asynchronously so the browser can process
network callbacks. No JSPI or Asyncify is required. Browser timeout and redirect
semantics are documented in the [network resolver contract](../../readme.md#network-asset-resolver).

## npm package assembly and validation

`package/` owns the `@diligentgraphics/radient` package metadata, public loaders,
asset-copy command, and installed-consumer tests. Generated runtime files remain
build artifacts. The reusable `package-radient-npm` action runs in Linux
Release CI in FX and the main repository after the browser tests. It packages
the existing `RadientWasm` and the matching `RadientRenderStateCache.bin` from
the full golden-image run. Both files go in `dist/` and their SHA-256 hashes
go in `build-info.json`.

The small package loaders are maintained as `index.mts`, `browser.mts`, and an
internal `runtime-loader.mts`. Assembly installs the locked TypeScript compiler
in the package staging directory and emits `.mjs` and `.d.mts` files together.
Do not maintain separate loader declarations. Compiler errors stop assembly;
only emitted loaders/declarations and runtime assets enter the npm tarball.
The larger Radient bindings and declarations remain generated from the native API.

For local validation, build the Release/WebGPU SDK and run the full
`Radient-Browser-GoldenImages` test from that build. Then run the following
commands from the engine root.

```sh
python DiligentFX/Radient/bindings/javascript/package/assemble.py \
  --build-dir build/web-release --output package-check/package
npm pack ./package-check/package --pack-destination package-check --json
python DiligentFX/Radient/bindings/javascript/package/tests/run_tests.py \
  --tarball package-check/diligentgraphics-radient-0.1.0-dev.0.tgz \
  --work-dir package-check/consumer --browser /path/to/chrome
```

For local iteration without the golden-image run, pass
`--skip-render-state-cache` to `assemble.py`. This creates a private package
and excludes the cache even if a previous run left one in the build directory.
The installed-package tests require the full package.

Assembly and consumer directories must be new. Node 24, npm, Python 3.10+, and a
WebGPU-capable Chrome are required; CI selects SwiftShader through the shared
action wrapper. Tests install the exact tarball, compile a strict TypeScript
consumer, verify runtime hashes and blob access in Node, build with Vite and Webpack, and
serve the browser application under `/viewer/`. Only installed
package files are used at runtime. Both browser consumers fetch the packaged
cache, verify that the engine accepted it, and export the extended cache after
rendering scenes and a texture preview. The shared HTTP fixture supplies external
GLTF buffers/textures and redirected GLB loading. Local loading uses the same
fixture bytes through the supported preloaded-files option.

The action uploads the tested tarball, SHA-256, source revisions/runtime hashes,
and logs. FX never publishes. The main repository publishes the tested tarball
without rebuilding or repacking it. `--version` overrides the development
placeholder in the checked-in manifest.
