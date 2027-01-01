import loadRadient, {type NativeObject, type IRadientAsset, type IRadientSceneAsset} from "@diligentgraphics/radient";
import createRadientBrowser from "@diligentgraphics/radient/browser";

const config = JSON.parse(document.querySelector("#config")!.textContent!);
const results: {name: string; errors: string[]}[] = [];
// Both bundlers are served under this prefix by the package test harness.
const assetBaseURL = new URL("/viewer/radient/", location.href);
const delay = () => new Promise(resolve => setTimeout(resolve, 1));
function check(status: number) {
    if (status < 0) throw new Error(`Radient status ${status}`);
    return status;
}
function value<T>(result: {status: number; value: T | null}): T {
    check(result.status);
    if (result.value === null) throw new Error("Missing result");
    return result.value;
}
async function test(name: string, run: () => Promise<void>) {
    const result = {name, errors: [] as string[]};
    try { await run(); } catch (error) { result.errors.push(error instanceof Error ? error.stack ?? error.message : String(error)); }
    results.push(result);
}

await test("installed root export initializes and creates an owning blob", async () => {
    // Do not leave a second worker pool alive during the GPU test.
    let wasm: any;
    const api = await loadRadient({assetBaseURL, ...{
        onRuntimeInitialized(this: unknown) { wasm = this; },
    }});
    try {
        const blob = value(api.CreateRadientDataBlob({Size: 3n, pData: new Uint8Array([1, 2, 3])}));
        try { if (blob.GetSize() !== 3n) throw new Error("Incorrect blob size"); }
        finally { blob.dispose(); }
    } finally { wasm.PThread.terminateAllThreads(); }
});

async function bytes(url: URL | string) {
    const response = await fetch(url);
    if (!response.ok) throw new Error(`HTTP ${response.status} loading ${url}`);
    return new Uint8Array(await response.arrayBuffer());
}

// Load the packaged archive in the same WebGPU engine that exercises both scene imports.
await test("installed browser loads the packaged cache, renders local/network GLTF and extends the cache", async () => {
    const base = config.test.networkBase;
    const renderStateCache = await bytes(new URL("RadientRenderStateCache.bin", assetBaseURL));
    // Use the shared HTTP fixture bytes for local-file loading as well.
    const files = Object.fromEntries(await Promise.all(["scene.gltf", "mesh.bin", "image.tga"].map(async name =>
        [`/local/${name}`, await bytes(`${base}/model/${name}`)])));
    const canvas = document.createElement("canvas");
    canvas.width = canvas.height = 64;
    document.body.append(canvas);
    const browser = await createRadientBrowser({assetBaseURL, renderStateCache, moduleOptions: {files}});
    const owned: NativeObject[] = [];
    const keep = <T extends NativeObject>(object: T): T => { owned.push(object); return object; };
    const errors: string[] = [];
    browser.device.addEventListener("uncapturederror", event => errors.push(event.error.message));
    try {
        const packaged = browser.getArchiveStats(renderStateCache);
        if (!packaged.NumStandaloneShaders || !packaged.NumGraphicsPipelines) {
            throw new Error("The packaged archive must contain shaders and graphics pipelines");
        }
        const loaded = browser.getArchiveStats(browser.exportRenderStateCache());
        if (loaded.NumStandaloneShaders !== packaged.NumStandaloneShaders ||
            loaded.NumGraphicsPipelines !== packaged.NumGraphicsPipelines) {
            throw new Error("The browser did not load the packaged render state cache");
        }
        const {api, engine} = browser;
        const renderer = keep(value(engine.CreateRenderer({})));
        const target = keep(browser.createCanvasRenderTarget(canvas));
        const scene = keep(value(engine.CreateScene({})));
        const writer = keep(value(engine.CreateSceneWriter(scene)));
        const importer = keep(value(engine.CreateSceneImporter(writer)));
        const view = keep(value(renderer.CreateView({pScene: scene, pRenderTarget: target, EnableIBL: false})));
        const camera = value(writer.CreateEntity({Transform: {Position: {x: 0, y: 0, z: 3}}}));
        check(writer.SetCamera(camera, {ClippingRange: {x: 0.1, y: 100}}));
        check(view.SetCamera(camera));
        async function present() {
            browser.present(target);
            await browser.device.queue.onSubmittedWorkDone();
            await delay();
            if (errors.length) throw new Error(errors.join("\n"));
        }
        let frame = 0;
        async function renderUntilReady(asset: IRadientAsset) {
            const deadline = performance.now() + 45000;
            for (;;) {
                const imported = check(importer.ProcessPendingImports());
                check(writer.CommitChanges());
                const loaded = check(api.GetRadientAssetLoadStatus(asset));
                const begun = check(renderer.BeginFrame({Time: frame++ / 60, DeltaTime: 1 / 60}));
                let rendered: number;
                try { rendered = check(renderer.Render({pView: view})); }
                finally { check(renderer.EndFrame()); }
                await present();
                if (imported === 0 && loaded === 0 && begun === 0 && rendered === 0) break;
                if (performance.now() > deadline) throw new Error("Import/render timed out");
            }
        }
        // Exercise a texture preview pipeline outside the golden suite, even if all scene shaders hit.
        async function renderPreview(asset: IRadientSceneAsset) {
            const [texture] = value(asset.GetTextures(0, 1)).ppTextures;
            if (!texture) throw new Error("Missing fixture texture");
            const preview = {pTexture: keep(texture), pRenderTarget: target};
            const deadline = performance.now() + 15000;
            for (;;) {
                browser.updateGPUResources(true);
                const status = check(renderer.RenderTexture(preview));
                if (status === api.RADIENT_STATUS.RADIENT_STATUS_OK) break;
                if (status !== api.RADIENT_STATUS.RADIENT_STATUS_PENDING) throw new Error(`Unexpected preview status ${status}`);
                if (performance.now() > deadline) throw new Error("Texture preview timed out");
                await delay();
            }
            await present();
        }
        for (const uri of ["/local/scene.gltf", base + "/entry.glb"]) {
            const previousRoots = scene.GetRootEntityCount();
            const imported = value(importer.ImportScene({URI: uri}, {}));
            const asset = keep(imported.ppScene!);
            await renderUntilReady(asset);
            if (scene.GetRootEntityCount() !== previousRoots + 1 ||
                value(scene.GetChildCount(imported.RootEntity)) === 0) {
                throw new Error("Scene hierarchy was not instantiated");
            }
            if (uri === "/local/scene.gltf") {
                const before = browser.getRenderStateCacheStats();
                if (before.Shaders.NumArchiveHits === 0n || before.Pipelines.NumArchiveHits === 0n) {
                    throw new Error("The scene must reuse both shaders and pipelines from the packaged archive");
                }
                await renderPreview(asset);
                const after = browser.getRenderStateCacheStats();
                const misses = after.Pipelines.NumMisses - before.Pipelines.NumMisses;
                if (misses !== 1n) {
                    throw new Error(`Expected one texture preview pipeline miss, got ${misses}`);
                }
            }
        }
        const extended = browser.getArchiveStats(browser.exportRenderStateCache());
        if (extended.NumStandaloneShaders <= loaded.NumStandaloneShaders ||
            extended.NumGraphicsPipelines <= loaded.NumGraphicsPipelines) {
            throw new Error("The exported cache is missing newly rendered states");
        }
        target.resize(80, 48);
        if (target.GetSize().Width !== 80) throw new Error("Canvas resize failed");
    } finally {
        for (const object of owned.reverse()) object.dispose();
        browser.dispose();
        canvas.remove();
    }
});

await fetch("/result", {method: "POST", headers: {"Content-Type": "application/json"}, body: JSON.stringify({
    tests: results, userAgent: navigator.userAgent, crossOriginIsolated,
    sharedMemory: typeof SharedArrayBuffer !== "undefined" && crossOriginIsolated,
})});
