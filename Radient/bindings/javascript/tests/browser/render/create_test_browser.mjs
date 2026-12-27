import createRadientBrowser from "/generated/RadientBrowser.mjs";
import {initializeWebGPUModule} from "/webgpu.mjs";

export default function createTestBrowser(options = {}) {
    const create = (moduleOptions, prepareDevice) =>
        createRadientBrowser({...options, moduleOptions, __prepareDevice: prepareDevice});
    return initializeWebGPUModule(create, options.moduleOptions, {
        // Radient turns a null requestAdapter result into an Error.
        isAdapterUnavailable: error => error?.name === "Error" && error.message === "No WebGPU adapter is available",
    });
}
