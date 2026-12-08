import loadRadient, {type PackageOptions, type Bindings,
    type IRadientRenderer, type IRadientRenderTarget} from "@diligentgraphics/radient";
import createRadientBrowser, {type RadientBrowser,
    type RadientCanvasRenderTarget, type CanvasRenderTargetOptions} from "@diligentgraphics/radient/browser";

// Compile-only contract checks against declarations from the installed tarball.
function checkTypes(canvas: HTMLCanvasElement, assets: URL) {
    const options: PackageOptions = {assetBaseURL: assets};
    const api: Promise<Bindings> = loadRadient(options);
    const browser: Promise<RadientBrowser> = createRadientBrowser({assetBaseURL: assets});
    // @ts-expect-error The asset location is required.
    loadRadient({});
    // @ts-expect-error Asset locations must be strings or URLs.
    loadRadient({assetBaseURL: 123});
    // @ts-expect-error The package browser entry point still requires an asset location.
    createRadientBrowser({});
    // @ts-expect-error The canvas belongs to the render target.
    createRadientBrowser({assetBaseURL: assets, canvas});
    // @ts-expect-error Capture is configured per target.
    createRadientBrowser({assetBaseURL: assets, enableCapture: true});
    return {api, browser};
}

function checkCanvasTarget(browser: RadientBrowser, renderer: IRadientRenderer, canvas: HTMLCanvasElement,
                           preview: RadientCanvasRenderTarget) {
    const options: CanvasRenderTargetOptions = {enableCapture: true};
    const target: RadientCanvasRenderTarget = browser.createCanvasRenderTarget(canvas, options);
    const output: IRadientRenderTarget = target;
    target.resize(target.canvas.width, target.canvas.height);
    browser.present();
    browser.present(target);
    browser.present(target, preview);
    // @ts-expect-error A canvas is required.
    browser.createCanvasRenderTarget();
    // @ts-expect-error Canvas creation no longer takes a renderer.
    browser.createCanvasRenderTarget(renderer, canvas);
    // @ts-expect-error A generic element is not a canvas.
    browser.createCanvasRenderTarget(document.createElement("div"));
    // @ts-expect-error An arbitrary render target need not be presentable.
    browser.present(output);
    // @ts-expect-error Every argument in a batch must be a canvas target.
    browser.present(target, output);
    target.dispose();
}

// @ts-expect-error Runtime loading is an internal helper, not a public export.
type InternalHelper = typeof import("@diligentgraphics/radient").importRuntime;
