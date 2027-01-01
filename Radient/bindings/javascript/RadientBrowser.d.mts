import type {Bindings, ModuleOptions, RadientEngineCreateInfo, IRadientEngine,
    IRadientRenderTarget, ArchiveStats, RenderStateCacheStats} from "./Radient.mjs";

export interface BrowserOptions {
    moduleOptions?: ModuleOptions;
    /** WorkerThreadCount defaults to the logical processor count capped at 16. Zero selects this default. */
    engineCreateInfo?: RadientEngineCreateInfo;
    /** Shader workers default to one fewer than the logical processor count, clamped to 1-8. Zero selects this default. */
    shaderWorkerCount?: number;
    /**
     * Trusted archive from the same SDK build, or a callback invoked once after
     * Wasm initialization and awaited immediately before engine creation.
     * Resolve with undefined to skip the archive. If the callback throws or rejects,
     * Radient logs a warning and starts with an empty cache. Other return types
     * cause a TypeError. Empty or incompatible archives also start with an empty cache.
     */
    renderStateCache?: Uint8Array | (() => Promise<Uint8Array | undefined>);
    /** Compression for newly exported shaders. Defaults to "fast". Imported shaders keep their original compression. */
    renderStateCacheCompression?: "none" | "fast" | "high";
    powerPreference?: GPUPowerPreference;
    forceFallbackAdapter?: boolean;
}

export interface CanvasRenderTargetOptions {
    /** Allow native image readback from the canvas swap chain. Defaults to false. */
    enableCapture?: boolean;
}

export interface RadientCanvasRenderTarget extends IRadientRenderTarget {
    readonly canvas: HTMLCanvasElement;
    /** Resize between frames using physical pixel dimensions. */
    resize(width: number, height: number): void;
}

export interface RadientBrowser {
    readonly api: Bindings;
    readonly engine: IRadientEngine;
    /** Observe device.lost and uncapturederror here; automatic recovery is not provided. */
    readonly device: GPUDevice;
    /**
     * Use the canvas's current pixel dimensions. Requires an unconfigured WebGPU
     * context with getConfiguration(). The target and its views retain exclusive use.
     */
    createCanvasRenderTarget(canvas: HTMLCanvasElement,
                             options?: CanvasRenderTargetOptions): RadientCanvasRenderTarget;
    /**
     * Advance queued GPU uploads between frames. Pass true to submit all recorded
     * commands while rendering is paused, or false to defer submission until a
     * later update with true or the next present call. BeginFrame already advances uploads.
     */
    updateGPUResources(flushContext: boolean): void;
    /**
     * Complete one batch after EndFrame or standalone draws, before yielding to the browser.
     * Pass each canvas target used by the batch exactly once. Omit targets for offscreen work.
     */
    present(...targets: RadientCanvasRenderTarget[]): void;
    /** Cumulative shader and pipeline lookups. Pending lookups count when resolved. */
    getRenderStateCacheStats(): RenderStateCacheStats;
    /** Inspect a trusted serialized archive without loading it into the engine. */
    getArchiveStats(archive: Uint8Array): ArchiveStats;
    /**
     * Return an independent copy of the loaded and newly created shaders and pipelines.
     * Call between frames after compilation finishes. Serialization is synchronous.
     * Throws if the engine has no render state cache.
     */
    exportRenderStateCache(): Uint8Array;
    /** Stop uploads and release the engine/device after disposing application objects. */
    dispose(): void;
}

export default function createRadientBrowser(options?: BrowserOptions): Promise<RadientBrowser>;
