// Browser-only lifecycle tests. Image capture and glTF golden comparisons belong to
// the rendering suites; this checks the reusable WebGPU/canvas adapter itself.
// Observe the resources created by one initialization attempt. Always clean up
// after a failed assertion too, so a regression cannot leak workers into later tests.
function trackInitializationResources(t, maxWorkers = Infinity) {
    const NativeWorker = globalThis.Worker;
    const nativeSetInterval = globalThis.setInterval;
    const nativeClearInterval = globalThis.clearInterval;
    const requestDevice = GPUAdapter.prototype.requestDevice;
    const workers = new Set();
    const intervals = new Set();
    const devices = [];
    const destroyedDevices = new Set();
    let workerCount = 0;
    t.after(() => {
        globalThis.Worker = NativeWorker;
        globalThis.setInterval = nativeSetInterval;
        globalThis.clearInterval = nativeClearInterval;
        GPUAdapter.prototype.requestDevice = requestDevice;
        for (const worker of workers) worker.terminate();
        for (const interval of intervals) nativeClearInterval(interval);
        for (const device of devices) device.destroy();
    });
    globalThis.setInterval = (...args) => {
        const interval = nativeSetInterval(...args);
        intervals.add(interval);
        return interval;
    };
    globalThis.clearInterval = interval => {
        intervals.delete(interval);
        nativeClearInterval(interval);
    };
    globalThis.Worker = class extends NativeWorker {
        constructor(...args) {
            if (workers.size >= maxWorkers) {
                throw new Error("Unexpected worker allocation");
            }
            super(...args);
            workers.add(this);
            ++workerCount;
        }
        terminate() {
            workers.delete(this);
            super.terminate();
        }
    };
    GPUAdapter.prototype.requestDevice = async function(...args) {
        const device = await requestDevice.apply(this, args);
        devices.push(device);
        const destroy = device.destroy;
        device.destroy = function() {
            destroyedDevices.add(this);
            destroy.call(this);
        };
        return device;
    };
    return {workers, intervals, devices, destroyedDevices, get workerCount() { return workerCount; }};
}

// Draw before the first scene frame. The upload is initially pending, and only
// an in-bounds rectangle should succeed once the texture and pipeline are ready.
async function checkTexturePreview(browser, renderer, target, assert) {
    const {api} = browser;
    const {RADIENT_STATUS_OK: OK, RADIENT_STATUS_PENDING: PENDING,
        RADIENT_STATUS_INVALID_ARGUMENT: INVALID} = api.RADIENT_STATUS;
    const owned = [];
    function value(result) {
        if (result.value) owned.push(result.value);
        assert.ok(result.status === OK || result.status === PENDING);
        assert.ok(result.value);
        return result.value;
    }
    try {
        const manager = value(browser.engine.GetAssetManager());
        // Draw one texel per pixel. Red identifies the column, green the row,
        // and alpha varies along both axes to expose crop errors after swizzling.
        const DstRect = {X: 2, Y: 3, Width: 16, Height: 8};
        const source = new Uint8Array(DstRect.Width * DstRect.Height * 4);
        for (let y = 0; y < DstRect.Height; ++y) {
            for (let x = 0; x < DstRect.Width; ++x) {
                source.set([32 + 12 * x, 48 + 24 * y, 224 - 8 * x - 10 * y, 32 + 4 * x + 22 * y],
                    (y * DstRect.Width + x) * 4);
            }
        }
        const blob = value(api.CreateRadientDataBlob({Size: BigInt(source.byteLength), pData: source}));
        const pTexture = value(manager.LoadTexture({pTextureData: {
            Width: DstRect.Width, Height: DstRect.Height, Format: api.RADIENT_TEXTURE_FORMAT.RADIENT_TEXTURE_FORMAT_RGBA8_UNORM,
            MipLevelCount: 1, pMipLevels: [{pDataBlob: blob}],
        }}));
        const preview = {pTexture, pRenderTarget: target};
        const {RADIENT_TEXTURE_COMPONENT_SWIZZLE_COUNT: COUNT, RADIENT_TEXTURE_COMPONENT_SWIZZLE_A: A,
            RADIENT_TEXTURE_COMPONENT_SWIZZLE_ONE: ONE} = api.RADIENT_TEXTURE_COMPONENT_SWIZZLE;
        for (const channel of ["R", "G", "B", "A"]) {
            assert.equal(renderer.RenderTexture({...preview, Swizzle: {[channel]: COUNT}}), INVALID);
        }
        assert.equal(renderer.RenderTexture({...preview, DstRect: {X: 47, Y: 0, Width: 2, Height: 1}}), INVALID);
        assert.equal(renderer.RenderTexture(preview), PENDING);
        const alpha = {...preview, DstRect,
            Swizzle: {R: A, G: A, B: A, A: ONE}, PreserveAspectRatio: false, IsSRGB: true};
        const deadline = Date.now() + 15000;
        let status = PENDING;
        while (status === PENDING && Date.now() < deadline) {
            browser.updateGPUResources(true);
            status = renderer.RenderTexture(alpha);
            if (status === PENDING) await new Promise(resolve => setTimeout(resolve, 1));
        }
        assert.equal(status, OK);
        browser.present(target);
        await browser.device.queue.onSubmittedWorkDone();
        await checkPixelReadback(browser, renderer, target, alpha, source, assert);
        // Keep the ready texture for the scene + preview frames below.
        return pTexture.QueryInterface(api.IRadientTextureAsset);
    } finally {
        for (const object of owned.reverse()) object.dispose();
    }
}

// Read small crops from successive frames. Map exposes tightly packed bytes
// even when the GPU aligns each staging row to a much larger boundary.
async function checkPixelReadback(browser, renderer, target, preview, source, assert) {
    const {api} = browser;
    const {RADIENT_STATUS_OK: OK, RADIENT_STATUS_PENDING: PENDING,
        RADIENT_STATUS_INVALID_OPERATION: BUSY} = api.RADIENT_STATUS;
    const created = browser.engine.CreatePixelReadback();
    assert.equal(created.status, OK);
    const readback = created.value;
    const SrcRect = {X: 4, Y: 4, Width: 5, Height: 3};
    const request = {pRenderTarget: target, pReadback: readback, SrcRect};
    try {
        assert.deepEqual(readback.Map(), {status: BUSY, value: null});
        const {RADIENT_TEXTURE_COMPONENT_SWIZZLE_ZERO: ZERO, RADIENT_TEXTURE_COMPONENT_SWIZZLE_ONE: ONE,
            RADIENT_TEXTURE_COMPONENT_SWIZZLE_A: A} = api.RADIENT_TEXTURE_COMPONENT_SWIZZLE;
        // Source alpha is linear. All fixture values are above the sRGB linear segment.
        const encode = a => Math.round(255 * (1.055 * (a / 255) ** (1 / 2.4) - 0.055));
        for (const [Swizzle, map] of [
            [{A: ONE}, (r, g, b) => [r, g, b, 255]],
            [{R: ZERO, A: ONE}, (r, g, b) => [0, g, b, 255]],
            [{R: A, G: A, B: A, A: ONE}, (r, g, b, a) => [encode(a), encode(a), encode(a), 255]],
        ]) {
            // Translate the canvas crop back to the source texture, starting at texel (2, 1).
            const expected = new Uint8Array(SrcRect.Width * SrcRect.Height * 4);
            for (let y = 0; y < SrcRect.Height; ++y) {
                for (let x = 0; x < SrcRect.Width; ++x) {
                    const u = SrcRect.X - preview.DstRect.X + x;
                    const v = SrcRect.Y - preview.DstRect.Y + y;
                    const offset = (v * preview.DstRect.Width + u) * 4;
                    expected.set(map(...source.subarray(offset, offset + 4)), (y * SrcRect.Width + x) * 4);
                }
            }
            assert.equal(renderer.RenderTexture({...preview, Swizzle}), OK);
            assert.equal(renderer.ReadPixels(request), OK);
            assert.deepEqual(readback.Map(), {status: PENDING, value: null});
            browser.present(target);
            const deadline = Date.now() + 15000;
            let result;
            do {
                await new Promise(resolve => setTimeout(resolve, 1));
                result = readback.Map();
            } while (result.status === PENDING && Date.now() < deadline);
            assert.equal(result.status, OK);
            const bytes = result.value;
            try {
                const desc = readback.GetDesc();
                assert.equal(desc.Width, SrcRect.Width);
                assert.equal(desc.Height, SrcRect.Height);
                assert.equal(desc.Format, api.RADIENT_TEXTURE_FORMAT.RADIENT_TEXTURE_FORMAT_RGBA8_UNORM_SRGB);
                assert.equal(renderer.ReadPixels(request), BUSY);
                assert.equal(bytes.byteLength, expected.length);
                const actual = bytes.toUint8Array();
                // Allow one byte of hardware sRGB rounding for linear alpha only.
                for (let i = 0; i < expected.length; ++i) {
                    const tolerance = Swizzle.R === A && i % 4 !== 3 ? 1 : 0;
                    assert.ok(Math.abs(actual[i] - expected[i]) <= tolerance, "Unexpected preview byte " + i);
                }
                const partial = new Uint8Array(25);
                bytes.copyTo(partial, 18);
                assert.deepEqual(partial, actual.slice(18, 43));
                assert.equal(bytes.readByte(40), actual[40]);
            } finally {
                bytes.dispose();
            }
            assert.throws(() => bytes.readByte(0), Error);
        }
    } finally {
        readback.dispose();
    }
}

// Each fresh engine requests one vertex shader, one pixel shader and one graphics pipeline.
async function renderCachedPreview(browser, assert, {restored = false} = {}) {
    const canvas = document.createElement("canvas");
    canvas.width = 48;
    canvas.height = 32;
    const target = browser.createCanvasRenderTarget(canvas, {enableCapture: true});
    let renderer;
    try {
        const result = browser.engine.CreateRenderer({});
        renderer = result.value;
        assert.equal(result.status, browser.api.RADIENT_STATUS.RADIENT_STATUS_OK);
        const texture = await checkTexturePreview(browser, renderer, target, assert);
        texture.dispose();
    } finally {
        renderer?.dispose();
        target.dispose();
    }
    // Pixel readback completes before we inspect the asynchronous pipeline lookup.
    const lookups = count => ({
        NumMemoryHits: 0n,
        NumArchiveHits: restored ? count : 0n,
        NumMisses: restored ? 0n : count,
    });
    assert.deepEqual(browser.getRenderStateCacheStats(), {Shaders: lookups(2n), Pipelines: lookups(1n)});

    const cache = browser.exportRenderStateCache();
    assert.ok(cache instanceof Uint8Array);
    const stats = browser.getArchiveStats(cache);
    assert.equal(stats.NumStandaloneShaders, 2);
    assert.equal(stats.NumGraphicsPipelines, 1);
    return {cache, stats};
}

export function registerTests({test, assert, wasm: standalone}) {
    test("WebGPU startup retries a cancelled device request and a missing adapter but propagates other errors", async t => {
        const {default: createTestBrowser} = await import("./render/create_test_browser.mjs");
        const cancelled = new DOMException("Failed to execute 'requestDevice' on 'GPUAdapter': " +
            "A valid external Instance reference no longer exists.", "OperationError");
        const invalidLimits = new DOMException("Unsupported device limits", "OperationError");
        const requestAdapter = GPU.prototype.requestAdapter;
        t.after(() => { GPU.prototype.requestAdapter = requestAdapter; });
        let attempts = 0;
        GPU.prototype.requestAdapter = async () => {
            if (++attempts === 2) return null;
            return {
                features: new Set(), limits: {},
                async requestDevice() { throw attempts === 1 ? cancelled : invalidLimits; },
            };
        };
        const error = await createTestBrowser().catch(reason => reason);
        assert.equal(attempts, 3, `Unexpected number of adapter requests before ${error}`);
        assert.equal(error, invalidLimits, "The third attempt must propagate the device limits error");
    });

    for (const phase of ["device creation", "queue verification", "Wasm loading"]) {
        test(`WebGPU startup retries loss during ${phase} before creating the engine`, async t => {
            const {default: createTestBrowser} = await import("./render/create_test_browser.mjs");
            const resources = trackInitializationResources(t);
            const requestDevice = GPUAdapter.prototype.requestDevice;
            const retry = new Error("Reached the second device request");
            const loss = {reason: "unknown", message: "A valid external Instance reference no longer exists."};
            const {promise, resolve} = Promise.withResolvers();
            GPUAdapter.prototype.requestDevice = async function(...args) {
                if (resources.devices.length) throw retry;
                const device = await requestDevice.apply(this, args);
                Object.defineProperty(device, "lost", {value: promise});
                if (phase === "device creation") resolve(loss);
                if (phase === "queue verification") {
                    device.queue.onSubmittedWorkDone = async () => { throw new DOMException(loss.message, "OperationError"); };
                }
                return device;
            };
            // Stop at the retry. A failed attempt must release the preloaded
            // workers before requesting another device.
            const error = await createTestBrowser({moduleOptions: {
                preRun() { if (phase === "Wasm loading") resolve(loss); },
                onRuntimeInitialized() { throw new Error("Unexpected engine initialization"); },
            }}).catch(reason => reason);
            assert.equal(error, retry);
            assert.equal(resources.destroyedDevices.size, 1);
            assert.equal(resources.workerCount > 0, phase === "Wasm loading");
            assert.equal(resources.workers.size, 0);
            assert.equal(resources.intervals.size, 0);
        });
    }

    for (const [name, options, injectFailure] of [
        ["initial Wasm memory allocation failure", {}, t => {
            // Fail the initial allocation without exhausting actual memory.
            // Emscripten has created workers but has not exported PThread yet.
            const Memory = WebAssembly.Memory;
            const error = new RangeError("Injected initial Wasm memory allocation failure");
            t.after(() => { WebAssembly.Memory = Memory; });
            WebAssembly.Memory = new Proxy(Memory, {construct() { throw error; }});
            return error;
        }],
        ["missing Wasm", {locateFile(path, prefix) {
            return prefix + (path.endsWith(".wasm") ? "missing.wasm" : path);
        }}],
        ["conflicting virtual file paths", {files: {
            "/conflict": new Uint8Array([1]),
            "/conflict/child": new Uint8Array([2]),
        }}],
    ]) {
        test(`WebGPU initialization releases workers, timers, and device after ${name}`, async t => {
            const {default: createRadientBrowser} = await import("./render/create_test_browser.mjs");
            const resources = trackInitializationResources(t);
            const injectedError = injectFailure?.(t);
            let initialized = false;
            let error;
            try {
                const browser = await createRadientBrowser({
                    moduleOptions: {...options, onRuntimeInitialized() { initialized = true; }},
                });
                t.after(() => browser.dispose());
            } catch (caught) {
                error = caught;
            }
            assert.ok(error, "Initialization must reject");
            if (injectedError) assert.equal(error, injectedError);
            assert.equal(initialized, false, "The failure must precede onRuntimeInitialized");
            assert.equal(resources.devices.length, 1);
            assert.ok(resources.destroyedDevices.has(resources.devices[0]), "The GPU device must be destroyed");
            assert.equal((await resources.devices[0].lost).reason, "destroyed");
            assert.ok(resources.workerCount > 0, "The module must have preloaded workers before failing");
            assert.equal(resources.workers.size, 0, "All preloaded workers must be terminated");
            assert.equal(resources.intervals.size, 0, "Dependency timers must not retain the failed module");
        });
    }

    // Even raw module options must never give Emscripten a fractional countdown.
    test("Standalone Wasm ignores an invalid browser preload count", async t => {
        const {default: createRadient} = await import("/generated/Radient.mjs");
        const expected = standalone.PThread.unusedWorkers.length;
        const resources = trackInitializationResources(t, expected);
        let module;
        try {
            await createRadient({radientWorkerCount: 1.5, onRuntimeInitialized() { module = this; }});
            assert.equal(resources.workerCount, expected);
        } finally {
            module?.PThread.terminateAllThreads();
        }
    });

    // Reject invalid pool sizes before allocating either a device or workers.
    test("WebGPU rejects invalid worker counts before initialization", async t => {
        const {default: createRadientBrowser} = await import("/generated/RadientBrowser.mjs");
        const resources = trackInitializationResources(t);
        for (const [count, expected] of [[-1, RangeError], [1.5, TypeError], [129, RangeError]]) {
            for (const options of [{engineCreateInfo: {WorkerThreadCount: count}}, {shaderWorkerCount: count}]) {
                const result = await createRadientBrowser(options).catch(error => error);
                result.dispose?.();
                assert.ok(result instanceof expected);
            }
        }
        assert.equal(resources.workerCount, 0);
        assert.equal(resources.devices.length, 0);
    });

    // A worker started dynamically during engine creation cannot be joined
    // synchronously until the browser yields. The external runner detects hangs.
    for (const [name, cores, options, expectedWorkers, invalidCanvas] of [
        ["with one logical processor", 1, {}, 1 + 1],
        ["after a rejected canvas", 4, {}, 4 + 3, true],
        ["with capped shader workers", 12, {}, 12 + 8],
        ["with both pools capped", 24, {}, 16 + 8],
        ["with automatic sizing", undefined, {engineCreateInfo: {WorkerThreadCount: 0}, shaderWorkerCount: 0}, 4 + 3],
        ["with an asset override", 4, {engineCreateInfo: {WorkerThreadCount: 2}}, 2 + 3],
        ["with a shader override", 4, {shaderWorkerCount: 1}, 4 + 1],
    ]) {
        test(`WebGPU engine disposes immediately ${name}`, async t => {
            const {default: createTestBrowser} = await import("./render/create_test_browser.mjs");
            const resources = trackInitializationResources(t);
            Object.defineProperty(navigator, "hardwareConcurrency", {value: cores, configurable: true});
            t.after(() => { delete navigator.hardwareConcurrency; });
            let wasm;
            let preloaded;
            const browser = await createTestBrowser({
                ...options,
                moduleOptions: {onRuntimeInitialized() {
                    wasm = this;
                    preloaded = resources.workers.size;
                }},
            });
            // Do not yield between engine creation, the canvas failure and disposal.
            let renderer;
            try {
                assert.equal(preloaded, expectedWorkers);
                assert.equal(resources.workers.size, preloaded, "Engine created an extra worker");
                assert.equal(wasm.PThread.unusedWorkers.length, 0, "A preloaded worker was left idle");
                if (invalidCanvas) {
                    renderer = browser.engine.CreateRenderer({}).value;
                    assert.ok(renderer);
                    const canvas = document.createElement("canvas");
                    canvas.width = 0;
                    assert.throws(() => browser.createCanvasRenderTarget(canvas), RangeError);
                }
            } finally {
                renderer?.dispose();
                browser.dispose();
            }
            assert.equal(resources.workers.size, 0);
            assert.ok(resources.destroyedDevices.has(browser.device));
        });
    }

    test("The raw browser factory reports invalid worker counts and insufficient preloaded workers", async t => {
        const {default: createTestBrowser} = await import("./render/create_test_browser.mjs");
        const messages = [];
        const log = message => messages.push(message);
        const browser = await createTestBrowser({
            engineCreateInfo: {WorkerThreadCount: 1},
            shaderWorkerCount: 1,
            moduleOptions: {print: log, printErr: log},
        });
        t.after(() => browser.dispose());
        const {RADIENT_STATUS_INVALID_ARGUMENT, RADIENT_STATUS_INVALID_OPERATION} = browser.api.RADIENT_STATUS;
        function checkFailure(info, status, ...details) {
            messages.length = 0;
            const result = browser.api.CreateRadientBrowserEngine(info);
            assert.equal(result.status, status);
            assert.equal(result.value, null);
            const output = messages.join("\n");
            for (const detail of details) {
                assert.ok(output.includes(detail), `Missing "${detail}" in browser log: ${output}`);
            }
        }

        // Omitted counts arrive as zeros. Check that the log identifies the missing field.
        checkFailure({Engine: {WorkerThreadCount: 1}}, RADIENT_STATUS_INVALID_ARGUMENT,
            "CreateInfo.NumShaderCompilationThreads", "greater than zero");
        checkFailure({NumShaderCompilationThreads: 1}, RADIENT_STATUS_INVALID_ARGUMENT,
            "CreateInfo.Engine.WorkerThreadCount", "greater than zero");
        // The first engine consumed all preloaded workers.
        checkFailure({Engine: {WorkerThreadCount: 3}, NumShaderCompilationThreads: 2}, RADIENT_STATUS_INVALID_OPERATION,
            "5 workers", "3 for assets", "2 for shader compilation", "0 preloaded workers");
    });

    // Use a fresh module so both workers are available when the raw factory checks the cache descriptor.
    test("The raw browser factory rejects invalid cache data and compression settings", async t => {
        const {default: createRadient} = await import("/generated/Radient.mjs");
        const {default: createTestBrowser} = await import("./render/create_test_browser.mjs");
        const browser = await createTestBrowser({engineCreateInfo: {WorkerThreadCount: 1}, shaderWorkerCount: 1});
        t.after(() => browser.dispose());
        const raw = await createRadient({
            preinitializedWebGPUDevice: browser.device,
            radientWorkerCount: 2,
            onRuntimeInitialized() { t.after(() => this.PThread.terminateAllThreads()); },
        });
        for (const invalid of [
            {pRenderStateCacheData: null, RenderStateCacheSize: 32},
            {ShaderCacheCompressionMode: 255},
        ]) {
            const result = raw.CreateRadientBrowserEngine({
                Engine: {WorkerThreadCount: 1}, NumShaderCompilationThreads: 1, ...invalid,
            });
            result.value?.dispose();
            assert.equal(result.status, browser.api.RADIENT_STATUS.RADIENT_STATUS_INVALID_ARGUMENT);
            assert.equal(result.value, null);
        }
    });

    test("WebGPU compresses and restores a render state cache across fresh engines", async () => {
        const {default: createBrowser} = await import("./render/create_test_browser.mjs");
        const options = {engineCreateInfo: {WorkerThreadCount: 1}, shaderWorkerCount: 1};
        async function exportCache(renderStateCacheCompression) {
            const cold = await createBrowser({
                ...options, renderStateCache: new Uint8Array(), renderStateCacheCompression,
            });
            let result;
            try {
                const empty = cold.getArchiveStats(cold.exportRenderStateCache());
                assert.equal(empty.NumStandaloneShaders, 0);
                assert.equal(empty.NumGraphicsPipelines, 0);
                result = await renderCachedPreview(cold, assert);
            } finally {
                cold.dispose();
            }
            assert.throws(() => cold.exportRenderStateCache(), Error);
            assert.throws(() => cold.getRenderStateCacheStats(), Error);
            assert.throws(() => cold.getArchiveStats(result.cache), Error);
            return result;
        }

        // Each mode needs a fresh cache because imported shaders keep their original compression.
        const {stats: none} = await exportCache("none");
        const {cache, stats: defaults} = await exportCache();
        const {stats: fast} = await exportCache("fast");
        const {stats: high} = await exportCache("high");
        assert.equal(none.CompressedShaders.NumShaders, 0);
        assert.equal(none.UncompressedShaders.DataSize, none.OriginalShaderDataSize);
        assert.deepEqual(defaults.CompressedShaders, fast.CompressedShaders, "The default should use fast compression");
        for (const stats of [fast, high]) {
            // Standalone and patched pipeline shaders can share records. Small records may stay uncompressed.
            assert.equal(stats.CompressedShaders.NumShaders + stats.UncompressedShaders.NumShaders,
                none.UncompressedShaders.NumShaders);
            assert.equal(stats.OriginalShaderDataSize, none.OriginalShaderDataSize);
            assert.ok(stats.CompressedShaders.NumShaders > 0);
            assert.ok(stats.CompressedShaders.DataSize + stats.UncompressedShaders.DataSize < stats.OriginalShaderDataSize);
        }

        // Disabling compression for new shaders must still allow reading compressed shaders.
        const warm = await createBrowser({...options, renderStateCache: cache, renderStateCacheCompression: "none"});
        try {
            cache.fill(0); // The engine owns its copy independently of JavaScript.
            const {stats} = await renderCachedPreview(warm, assert, {restored: true});
            assert.deepEqual(stats.CompressedShaders, defaults.CompressedShaders);
            assert.deepEqual(stats.UncompressedShaders, defaults.UncompressedShaders);
        } finally {
            warm.dispose();
        }
    });

    // A cache supplier can finish after Wasm loads. The engine must wait for its bytes
    // before claiming the preloaded workers, or start cold if it returns undefined.
    test("WebGPU awaits the render state cache callback between Wasm and engine creation", async () => {
        const {default: createBrowser} = await import("./render/create_test_browser.mjs");
        const options = {engineCreateInfo: {WorkerThreadCount: 1}, shaderWorkerCount: 1};
        const cold = await createBrowser({...options, renderStateCache: async () => undefined});
        let cache;
        try {
            ({cache} = await renderCachedPreview(cold, assert));
        } finally {
            cold.dispose();
        }

        let wasm;
        let calls = 0;
        let initialized;
        let idleWorkers;
        const warm = await createBrowser({
            ...options,
            moduleOptions: {onRuntimeInitialized() { wasm = this; }},
            async renderStateCache() {
                ++calls;
                initialized = !!wasm;
                await Promise.resolve();
                idleWorkers = wasm?.PThread.unusedWorkers.length;
                return cache;
            },
        });
        try {
            assert.equal(calls, 1);
            assert.ok(initialized, "The callback ran before Wasm initialization");
            assert.equal(idleWorkers, 2, "The engine started before the cache resolved");
            await renderCachedPreview(warm, assert, {restored: true});
        } finally {
            warm.dispose();
        }
    });

    // Both synchronous errors and rejected promises should warn and leave a usable cache.
    test("WebGPU starts with an empty cache when the cache callback fails", async t => {
        const {default: createBrowser} = await import("./render/create_test_browser.mjs");
        const warn = console.warn;
        t.after(() => { console.warn = warn; });
        const failure = new TypeError("Cache read failed");
        for (const renderStateCache of [() => { throw failure; }, () => Promise.reject(failure)]) {
            const warnings = [];
            console.warn = (...args) => warnings.push(args);
            const browser = await createBrowser({
                engineCreateInfo: {WorkerThreadCount: 1}, shaderWorkerCount: 1,
                renderStateCache,
            });
            try {
                assert.ok(warnings.some(([message, cause]) =>
                    cause === failure && message.includes("Starting with an empty cache")));
                await renderCachedPreview(browser, assert);
            } finally {
                browser.dispose();
            }
        }
    });

    // A successfully resolved value of the wrong type must still release the device and workers.
    test("WebGPU rejects an invalid render state cache callback result", async t => {
        const {default: createBrowser} = await import("./render/create_test_browser.mjs");
        const resources = trackInitializationResources(t);
        const result = await createBrowser({
            engineCreateInfo: {WorkerThreadCount: 1}, shaderWorkerCount: 1,
            async renderStateCache() { return null; },
        }).catch(error => error);
        result.dispose?.();
        assert.ok(result instanceof TypeError);
        assert.ok(result.message.includes("Uint8Array"));
        assert.ok(resources.workerCount > 0);
        assert.equal(resources.workers.size, 0);
        assert.ok(resources.devices.length > 0);
        assert.equal(resources.destroyedDevices.size, resources.devices.length);
    });

    // A caller passing the wrong JavaScript type still gets a diagnostic before GPU setup.
    test("WebGPU requires a Uint8Array for the render state cache", async t => {
        const {default: createBrowser} = await import("/generated/RadientBrowser.mjs");
        const resources = trackInitializationResources(t);
        const result = await createBrowser({renderStateCache: {}}).catch(error => error);
        result.dispose?.();
        assert.ok(result instanceof TypeError);
        assert.equal(resources.devices.length, 0);
    });

    test("WebGPU rejects invalid render state cache compression before initialization", async t => {
        const {default: createBrowser} = await import("/generated/RadientBrowser.mjs");
        const resources = trackInitializationResources(t);
        for (const renderStateCacheCompression of ["unknown", null, 1]) {
            const result = await createBrowser({renderStateCacheCompression}).catch(error => error);
            result.dispose?.();
            assert.ok(result instanceof TypeError);
            assert.ok(result.message.includes("renderStateCacheCompression"));
        }
        assert.equal(resources.workerCount, 0);
        assert.equal(resources.devices.length, 0);
    });

    // A rejected archive must leave a usable cache for newly rendered content.
    test("WebGPU populates a fresh cache after rejecting invalid archive data", async t => {
        const {default: createBrowser} = await import("./render/create_test_browser.mjs");
        const resources = trackInitializationResources(t);
        const messages = [];
        const log = message => messages.push(message);
        const browser = await createBrowser({
            engineCreateInfo: {WorkerThreadCount: 1}, shaderWorkerCount: 1,
            renderStateCache: new Uint8Array(32),
            moduleOptions: {print: log, printErr: log},
        });
        try {
            assert.ok(messages.some(line => line.includes("Starting with an empty cache")));
            assert.throws(() => browser.getArchiveStats(new Uint8Array(32)), Error);
            await renderCachedPreview(browser, assert);
        } finally {
            browser.dispose();
        }
        assert.equal(resources.workers.size, 0);
        assert.equal(resources.destroyedDevices.size, resources.devices.length);
    });

    test("WebGPU engine presents without a canvas, presents multiple canvases, and reuses targets", async t => {
        const {default: createRadientBrowser} = await import("./render/create_test_browser.mjs");
        let wasm;
        const browser = await createRadientBrowser({moduleOptions: {
            onRuntimeInitialized() { wasm = this; },
        }, engineCreateInfo: {Resources: {
            IndexBufferSize: 4096, MaxIndexBufferSize: 65536n,
            MorphTargetBufferSize: 4096, MaxMorphTargetBufferSize: 65536n,
            VertexPoolSize: 1024,
            TextureAtlasSize: 64, TextureAtlasMipLevel0Size: 65536n,
            TextureAtlasSlices: 1, TextureAtlasMaxSlices: 8,
        }}});
        t.after(() => browser.dispose());
        const errors = [];
        browser.device.addEventListener("uncapturederror", event => errors.push(event.error.message));
        const {RADIENT_STATUS_OK: OK} = browser.api.RADIENT_STATUS;
        const {queue} = browser.device;
        const submit = queue.submit;
        let submissions = 0;
        queue.submit = function(commands) {
            ++submissions;
            return submit.call(this, commands);
        };
        t.after(() => { delete queue.submit; });
        // Uploads can advance before the application has a canvas, renderer, or frame.
        browser.updateGPUResources(false);
        const beforePresent = submissions;
        browser.present();
        assert.ok(submissions > beforePresent);
        const {CreateRadientCanvasRenderTarget, RADIENT_STATUS} = browser.api;
        function checkRejectedRegistration(canvas) {
            // Even direct access to the module must not let an invalid canvas reach Emdawn.
            const selector = "!radient-canvas";
            assert.equal(wasm.specialHTMLTargets[selector], undefined);
            if (canvas) wasm.specialHTMLTargets[selector] = canvas;
            try {
                const rejected = CreateRadientCanvasRenderTarget(browser.engine);
                assert.equal(rejected.status, RADIENT_STATUS.RADIENT_STATUS_INVALID_OPERATION);
                assert.equal(rejected.value, null);
            } finally {
                delete wasm.specialHTMLTargets[selector];
            }
        }
        checkRejectedRegistration();
        assert.throws(() => browser.createCanvasRenderTarget(document.createElement("div")), TypeError);
        const occupied = document.createElement("canvas");
        occupied.getContext("2d");
        assert.throws(() => browser.createCanvasRenderTarget(occupied), Error);
        checkRejectedRegistration(occupied);
        const canvas = document.createElement("canvas");
        canvas.width = 0;
        canvas.height = 32;
        assert.throws(() => browser.createCanvasRenderTarget(canvas), RangeError);
        canvas.width = 48;
        const context = canvas.getContext("webgpu");
        Object.defineProperty(context, "getConfiguration", {value: undefined, configurable: true});
        try {
            assert.throws(() => browser.createCanvasRenderTarget(canvas), Error);
            checkRejectedRegistration(canvas);
        } finally {
            delete context.getConfiguration;
        }
        assert.equal(context.getConfiguration(), null);
        // Argument conversion can fail after registration but before entering Wasm.
        assert.throws(() => browser.createCanvasRenderTarget(canvas, {enableCapture: 1}), TypeError);
        checkRejectedRegistration();
        const preview = browser.createCanvasRenderTarget(canvas, {enableCapture: true});
        t.after(() => preview.dispose());
        assert.equal(preview.canvas, canvas);
        assert.deepEqual(preview.GetSize(), {Width: 48, Height: 32});
        assert.throws(() => browser.createCanvasRenderTarget(canvas), Error);
        checkRejectedRegistration(canvas);
        assert.equal(context.getConfiguration().device, browser.device);

        const result = browser.engine.CreateRenderer({});
        assert.equal(result.status, OK);
        const renderer = result.value;
        t.after(() => renderer.dispose());
        const pTexture = await checkTexturePreview(browser, renderer, preview, assert);
        t.after(() => pTexture.dispose());
        preview.dispose();

        // Reuse the canvas and engine for a scene after releasing the standalone preview.
        document.body.append(canvas);
        t.after(() => canvas.remove());
        const target = browser.createCanvasRenderTarget(canvas);
        t.after(() => target.dispose());
        checkRejectedRegistration();
        assert.throws(() => preview.resize(12, 16), Error);
        assert.equal(canvas.width, 48);
        assert.equal(canvas.height, 32);
        assert.throws(() => browser.present(preview), Error);
        assert.equal(target.canvas, canvas);
        const sceneResult = browser.engine.CreateScene({});
        assert.equal(sceneResult.status, OK);
        const scene = sceneResult.value;
        t.after(() => scene.dispose());
        const viewResult = renderer.CreateView({pScene: scene, pRenderTarget: target, EnableIBL: false});
        assert.equal(viewResult.status, OK);
        const view = viewResult.value;
        t.after(() => view.dispose());
        const previewTarget = browser.createCanvasRenderTarget(document.createElement("canvas"));
        t.after(() => previewTarget.dispose());
        const anotherPreview = browser.createCanvasRenderTarget(document.createElement("canvas"));
        t.after(() => anotherPreview.dispose());
        const previewContext = previewTarget.canvas.getContext("webgpu");
        const acquire = previewContext.getCurrentTexture;
        let acquisitions = 0;
        previewContext.getCurrentTexture = function() {
            ++acquisitions;
            return acquire.call(this);
        };
        t.after(() => { delete previewContext.getCurrentTexture; });
        assert.deepEqual(target.GetSize(), {Width: 48, Height: 32});
        assert.ok(renderer.BeginFrame({Time: 1, DeltaTime: 1 / 60}) >= 0);
        try {
            assert.ok(renderer.Render({pView: view}) >= 0);
        } finally {
            assert.equal(renderer.EndFrame(), OK);
        }
        assert.equal(renderer.RenderTexture({pTexture, pRenderTarget: previewTarget}), OK);
        const beforeInvalid = submissions;
        assert.throws(() => browser.present(target, preview), Error);
        assert.equal(submissions, beforeInvalid, "Invalid lists must not present the first canvas");
        // Repeating a target, including through an alias, must not reacquire its back buffer.
        const alias = previewTarget.QueryInterface(browser.api.IRadientRenderTarget);
        try {
            browser.present(previewTarget, target, target, alias);
        } finally {
            alias.dispose();
        }
        assert.ok(submissions > beforeInvalid);
        assert.equal(acquisitions, 1, "Presentation must not reacquire the preview texture");
        await browser.device.queue.onSubmittedWorkDone();

        target.resize(80, 40);
        assert.equal(canvas.width, 80);
        assert.equal(canvas.height, 40);
        assert.deepEqual(target.GetSize(), {Width: 80, Height: 40});
        assert.throws(() => target.resize(0, 40), RangeError);
        assert.deepEqual(target.GetSize(), {Width: 80, Height: 40});
        assert.ok(renderer.BeginFrame({Time: 2, DeltaTime: 1}) >= 0);
        try {
            assert.ok(renderer.Render({pView: view}) >= 0);
        } finally {
            assert.equal(renderer.EndFrame(), OK);
        }
        assert.equal(renderer.RenderTexture({pTexture, pRenderTarget: previewTarget}), OK);
        assert.equal(acquisitions, 2, "The second canvas must reacquire its texture after presentation");
        assert.equal(renderer.RenderTexture({pTexture, pRenderTarget: anotherPreview}), OK);
        browser.present(previewTarget, target, anotherPreview);
        await browser.device.queue.onSubmittedWorkDone();
        assert.deepEqual(errors, []);
        anotherPreview.dispose();
        previewTarget.dispose();
        pTexture.dispose();
        // The view retains the native swap chain after the JS target is disposed.
        target.dispose();
        assert.throws(() => browser.createCanvasRenderTarget(canvas), Error);
        view.dispose();
        assert.equal(context.getConfiguration(), null);
        browser.createCanvasRenderTarget(canvas).dispose();
        scene.dispose();
        renderer.dispose();
        browser.dispose();
        assert.equal((await browser.device.lost).reason, "destroyed");
        browser.dispose(); // Idempotent, including the unconditional cleanup.
        assert.throws(() => browser.present(target), Error);
        assert.throws(() => browser.updateGPUResources(true), Error);
    });
}
