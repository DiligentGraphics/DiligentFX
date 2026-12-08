import loadRadient, {type PackageOptions, type Bindings,
    type IRadientRenderer, type IRadientRenderTarget, type IRadientPixelReadback, type ReadByteAccess} from "@diligentgraphics/radient";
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

function checkReadback(browser: RadientBrowser, renderer: IRadientRenderer, target: RadientCanvasRenderTarget) {
    const readback: IRadientPixelReadback | null = browser.engine.CreatePixelReadback().value;
    if (!readback) return;
    const request = () => renderer.ReadPixels({
        pReadback: readback, pRenderTarget: target, SrcRect: {X: 1, Y: 2, Width: 3, Height: 4},
    });
    const poll = () => {
        const bytes: ReadByteAccess | null = readback.Map().value;
        if (!bytes) return;
        try {
            const pixels: Uint8Array = bytes.toUint8Array();
            return {pixels, desc: readback.GetDesc()};
        } finally {
            bytes.dispose();
        }
    };
    return {readback, request, poll};
}
