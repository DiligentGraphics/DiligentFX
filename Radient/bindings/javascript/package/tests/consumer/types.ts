import loadRadient, {type PackageOptions, type Bindings,
    type IRadientRenderTarget} from "@diligentgraphics/radient";
import createRadientBrowser, {type RadientBrowser,
    type RadientCanvasRenderTarget, type CanvasRenderTargetOptions} from "@diligentgraphics/radient/browser";

// Compile-only contract checks against declarations from the installed tarball.
function checkTypes(assets: URL) {
    const options: PackageOptions = {assetBaseURL: assets};
    const api: Promise<Bindings> = loadRadient(options);
    const browser: Promise<RadientBrowser> = createRadientBrowser({assetBaseURL: assets});
    return {api, browser};
}

function checkCanvasTarget(browser: RadientBrowser, canvas: HTMLCanvasElement,
                           preview: RadientCanvasRenderTarget) {
    const options: CanvasRenderTargetOptions = {enableCapture: true};
    const target: RadientCanvasRenderTarget = browser.createCanvasRenderTarget(canvas, options);
    target.resize(target.canvas.width, target.canvas.height);
    browser.present();
    browser.present(target);
    browser.present(target, preview);
    const output: IRadientRenderTarget = target;
    output.dispose();
}
