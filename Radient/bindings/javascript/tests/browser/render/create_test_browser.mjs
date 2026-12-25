import createRadientBrowser from "/generated/RadientBrowser.mjs";
import {retryWebGPUInitialization} from "/webgpu.mjs";

export default function createTestBrowser(options) {
    return retryWebGPUInitialization(() => createRadientBrowser(options), {
        // Radient turns a null requestAdapter result into an Error.
        isAdapterUnavailable: error => error?.name === "Error" && error.message === "No WebGPU adapter is available",
    });
}
