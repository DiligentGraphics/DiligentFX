import type {Bindings, ModuleOptions, RadientEngineCreateInfo, IRadientEngine,
    IRadientRenderTarget} from "./Radient.mjs";

export interface BrowserOptions {
    moduleOptions?: ModuleOptions;
    /** WorkerThreadCount defaults to the logical processor count capped at 16. Zero selects this default. */
    engineCreateInfo?: RadientEngineCreateInfo;
    /** Shader workers default to one fewer than the logical processor count, clamped to 1-8. Zero selects this default. */
    shaderWorkerCount?: number;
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
    /** Stop uploads and release the engine/device after disposing application objects. */
    dispose(): void;
}

export default function createRadientBrowser(options?: BrowserOptions): Promise<RadientBrowser>;
