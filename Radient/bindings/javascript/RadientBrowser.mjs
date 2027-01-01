import createRadient, {RADIENT_SHADER_CACHE_COMPRESSION_MODE as CompressionMode} from "./Radient.mjs";
import {byteArray} from "./byte_access.mjs";

// Match the optional WebGPU capabilities enabled by Diligent's browser samples.
const optionalFeatures = [
    "depth-clip-control", "depth32float-stencil8", "texture-compression-bc",
    "indirect-first-instance", "shader-f16", "rg11b10ufloat-renderable",
    "bgra8unorm-storage", "float32-filterable", "float32-blendable",
    "texture-formats-tier1", "texture-formats-tier2",
    "unorm16-texture-formats", "snorm16-texture-formats",
];

// Check overrides before Emscripten allocates a Worker for each requested thread.
function workerCount(name, requested, automatic) {
    if (requested === undefined || requested === 0) return automatic;
    if (!Number.isInteger(requested)) {
        throw new TypeError(`${name} must be an integer`);
    }
    if (requested < 0 || requested > 128) {
        throw new RangeError(`${name} must be between 0 and 128`);
    }
    return requested;
}

function shaderCacheCompressionMode(mode) {
    switch (mode) {
        case "none": return CompressionMode.RADIENT_SHADER_CACHE_COMPRESSION_MODE_NONE;
        case "fast": return CompressionMode.RADIENT_SHADER_CACHE_COMPRESSION_MODE_FAST;
        case "high": return CompressionMode.RADIENT_SHADER_CACHE_COMPRESSION_MODE_HIGH;
        default: throw new TypeError('renderStateCacheCompression must be "none", "fast", or "high"');
    }
}

function cacheBytes(value) {
    return value === undefined ? undefined : byteArray(value);
}

async function loadRenderStateCache(callback) {
    let bytes;
    try {
        bytes = await callback();
    } catch (error) {
        console.warn("Radient renderStateCache callback failed. Starting with an empty cache.", error);
        return undefined;
    }
    // Validate outside the catch so incorrect return types remain caller errors.
    return cacheBytes(bytes);
}

/** Create a GPU-backed Radient engine in a new Wasm module. */
export default async function createRadientBrowser({
    moduleOptions = {}, engineCreateInfo = {}, shaderWorkerCount, renderStateCache,
    renderStateCacheCompression = "fast",
    powerPreference = "high-performance", forceFallbackAdapter = false,
    __prepareDevice,
} = {}) {
    if (!globalThis.crossOriginIsolated) {
        throw new Error("Radient requires cross-origin isolation for its Wasm workers");
    }
    if (!navigator.gpu) {
        throw new Error("WebGPU is unavailable in this browser");
    }
    const deferredCache = typeof renderStateCache === "function";
    let cache = deferredCache ? undefined : cacheBytes(renderStateCache);
    const compression = shaderCacheCompressionMode(renderStateCacheCompression);
    // Resolve both pools before loading Wasm. Native shutdown joins them
    // synchronously, even if canvas setup fails in the same event-loop turn.
    const reported = navigator.hardwareConcurrency;
    const cores = Number.isInteger(reported) && reported > 0 ? reported : 4;
    const assetWorkers = workerCount("WorkerThreadCount", engineCreateInfo.WorkerThreadCount, Math.min(cores, 16));
    const shaderWorkers = workerCount("shaderWorkerCount", shaderWorkerCount, Math.min(Math.max(cores - 1, 1), 8));
    const adapter = await navigator.gpu.requestAdapter({powerPreference, forceFallbackAdapter});
    if (!adapter) throw new Error("No WebGPU adapter is available");
    const maxDimension = adapter.limits.maxTextureDimension2D;
    function validateSize(width, height) {
        if (!Number.isInteger(width) || !Number.isInteger(height) ||
            width <= 0 || height <= 0 || width > maxDimension || height > maxDimension) {
            throw new RangeError(`Canvas dimensions must be positive integers no larger than ${maxDimension}`);
        }
    }
    const device = await adapter.requestDevice({
        requiredFeatures: optionalFeatures.filter(feature => adapter.features.has(feature)),
        requiredLimits: {
            maxTextureDimension2D: maxDimension,
            maxColorAttachmentBytesPerSample: adapter.limits.maxColorAttachmentBytesPerSample,
        },
    });
    let engine;
    let api;
    let wasm;
    function check(status, operation) {
        if (status < 0) throw new Error(`${operation} failed (Radient status ${status})`);
    }
    function alive() {
        if (!engine) throw new Error("The Radient browser instance has been disposed");
    }
    try {
        // Let the browser test harness check the device before starting Wasm.
        if (__prepareDevice) await __prepareDevice(device);
        api = await createRadient({
            ...moduleOptions, preinitializedWebGPUDevice: device,
            radientWorkerCount: assetWorkers + shaderWorkers,
            onRuntimeInitialized() {
                wasm = this;
                moduleOptions.onRuntimeInitialized?.call(this);
            },
        });
        // Let the application overlap archive loading with WebGPU and Wasm setup.
        if (deferredCache) {
            cache = await loadRenderStateCache(renderStateCache);
        }
        const result = api.CreateRadientBrowserEngine({
            Engine: {...engineCreateInfo, WorkerThreadCount: assetWorkers},
            NumShaderCompilationThreads: shaderWorkers,
            pRenderStateCacheData: cache ?? null,
            RenderStateCacheSize: cache?.byteLength ?? 0,
            ShaderCacheCompressionMode: compression,
        });
        check(result.status, "Creating the WebGPU engine");
        engine = result.value;
        if (!engine) throw new Error("The WebGPU engine was not created; build RadientWasm with WebGPU enabled");
    } catch (error) {
        wasm?.PThread.terminateAllThreads();
        device.destroy();
        throw error;
    }
    return {
        api, engine, device,
        createCanvasRenderTarget(canvas, {enableCapture = false} = {}) {
            alive();
            if (typeof HTMLCanvasElement === "undefined" || !(canvas instanceof HTMLCanvasElement)) {
                throw new TypeError("canvas must be an HTMLCanvasElement");
            }
            validateSize(canvas.width, canvas.height);
            const context = canvas.getContext("webgpu");
            if (!context) throw new Error("The canvas is unavailable for WebGPU");
            if (typeof context.getConfiguration !== "function") {
                throw new Error("Canvas ownership requires GPUCanvasContext.getConfiguration()");
            }
            if (context.getConfiguration() !== null) throw new Error("The canvas is already configured for WebGPU");

            // WebGPU resolves the element synchronously, even for a detached canvas without a DOM id.
            const selector = "!radient-canvas";
            wasm.specialHTMLTargets[selector] = canvas;
            let result;
            try {
                result = api.CreateRadientCanvasRenderTarget(engine, enableCapture);
            } finally {
                delete wasm.specialHTMLTargets[selector];
            }
            check(result.status, "Creating the canvas render target");
            // Keep the original native handle so views and RenderTexture can use it directly.
            const target = result.value;
            Object.defineProperty(target, "canvas", {value: canvas});
            target.resize = (width, height) => {
                alive();
                if (target.disposed) throw new Error("The canvas target has been disposed");
                validateSize(width, height);
                if (canvas.width !== width) canvas.width = width;
                if (canvas.height !== height) canvas.height = height;
                check(api.ResizeRadientCanvas(target, width, height), "Resizing the canvas");
            };
            return target;
        },
        getRenderStateCacheStats() {
            alive();
            const result = api.GetRadientRenderStateCacheStats(engine);
            check(result.status, "Reading render state cache statistics");
            return result.value;
        },
        getArchiveStats(archive) {
            alive();
            const data = byteArray(archive);
            const result = api.GetRadientArchiveStats(data, data.byteLength);
            check(result.status, "Reading archive statistics");
            return result.value;
        },
        exportRenderStateCache() {
            alive();
            const archive = api.ExportRadientRenderStateCache(engine);
            check(archive.status, "Exporting the render state cache");
            let reader;
            try {
                const access = archive.value.BeginRead();
                check(access.status, "Reading the render state cache");
                reader = access.value;
                return reader.toUint8Array();
            } finally {
                reader?.dispose();
                archive.value.dispose();
            }
        },
        updateGPUResources(flushContext) {
            alive();
            check(api.UpdateRadientGPUResources(engine, flushContext), "Updating GPU resources");
        },
        present(...targets) {
            alive();
            check(api.PresentRadientFrame(engine, targets, targets.length), "Presenting the frame");
        },
        // Dispose views, renderers, scenes, and assets first. Stop cancels uploads
        // so engine destruction cannot wait for staging space on this thread.
        dispose() {
            if (!engine) return;
            check(api.StopRadientBrowserEngine(engine), "Stopping the WebGPU engine");
            engine.dispose();
            engine = null;
            // Native engine shutdown joins its threads. Release the module's
            // idle/preloaded workers too, so they do not retain the Wasm memory.
            wasm.PThread.terminateAllThreads();
            device.destroy();
        },
    };
}
