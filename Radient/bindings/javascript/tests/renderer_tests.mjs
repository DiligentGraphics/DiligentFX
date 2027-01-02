import {createAssetFixture} from "./asset_test_helpers.mjs";
import {readFixtures} from "./fixtures.mjs";

export const assetFiles = ["colors.tga"];

export function registerTests({test, assert, api, constants, testData, assets}) {
    const data = readFixtures(testData);
    const {RADIENT_STATUS_OK: OK, RADIENT_STATUS_NO_CHANGE: NO_CHANGE,
        RADIENT_STATUS_INVALID_ARGUMENT: INVALID_ARGUMENT} = constants.RADIENT_STATUS;

    function fixture(t) {
        const owned = [];
        t.after(() => { for (const object of owned.reverse()) object.dispose(); });
        function value(result) {
            assert.equal(result.status, OK);
            assert.ok(result.value);
            owned.push(result.value);
            return result.value;
        }
        const engine = value(api.CreateRadientEngine({WorkerThreadCount: 1}));
        const target = value(engine.CreateRenderTarget({Name: data.string("renderer.targetName")}));
        const renderer = value(engine.CreateRenderer({
            Name: data.string("renderer.name"),
            MultiDrawBatchSize: data.number("renderer.batchSize"),
            OITLayerCount: data.number("renderer.oitLayerCount"),
        }));
        const scene = value(engine.CreateScene({Desc: {Name: data.string("renderer.sceneName")}}));
        const view = value(renderer.CreateView({Name: data.string("renderer.viewName"), pScene: scene, pRenderTarget: target}));
        function snapshot() {
            const desc = view.GetDesc();
            for (const object of [desc.pScene, desc.pRenderTarget, desc.Environment.pEnvironmentMap, desc.Skybox.pTexture]) {
                if (object) owned.push(object);
            }
            return desc;
        }
        return {engine, renderer, target, scene, view, snapshot, value};
    }

    test("preview material creation needs a source", t => {
        const {renderer} = fixture(t);
        assert.deepEqual(renderer.CreatePreviewMaterial({}), {status: INVALID_ARGUMENT, value: null});
    });

    test("pixel readback requires a GPU-backed engine", t => {
        const {engine, renderer, target} = fixture(t);
        assert.deepEqual(engine.CreatePixelReadback(),
            {status: constants.RADIENT_STATUS.RADIENT_STATUS_INVALID_OPERATION, value: null});
        assert.equal(renderer.ReadPixels({pRenderTarget: target}), INVALID_ARGUMENT);
    });

    test("renderer and view descriptors retain interfaces and copy settings", t => {
        const {renderer, target, scene, view, snapshot} = fixture(t);
        assert.equal(renderer.GetDesc().Name, data.string("renderer.name"));
        assert.equal(renderer.GetDesc().MultiDrawBatchSize, data.number("renderer.batchSize"));
        assert.equal(renderer.GetDesc().OITLayerCount, data.number("renderer.oitLayerCount"));
        assert.deepEqual(target.GetDesc(), {Name: data.string("renderer.targetName")});
        assert.deepEqual(target.GetSize(), {Width: 0, Height: 0});
        const before = snapshot();
        assert.equal(before.pScene.GetDesc().Name, data.string("renderer.sceneName"));
        assert.equal(before.pRenderTarget.GetDesc().Name, data.string("renderer.targetName"));
        assert.equal(view.SetScene(null), OK);
        assert.equal(view.SetRenderTarget(null), OK);
        assert.equal(snapshot().pScene, null);
        assert.equal(snapshot().pRenderTarget, null);
        assert.equal(before.pScene.GetDesc().Name, data.string("renderer.sceneName"));
        assert.equal(view.SetScene(scene), OK);
        assert.equal(view.SetRenderTarget(target), OK);
        assert.equal(view.SetScene(scene), NO_CHANGE);
        const camera = BigInt(data.string("renderer.camera"));
        assert.equal(view.SetCamera(camera), OK);
        assert.equal(snapshot().Camera, camera);
        const color = data.vector("renderer.clearColor");
        assert.equal(view.SetClearColor(color), OK);
        color.x = data.number("renderer.mutatedColorX");
        assert.equal(snapshot().ClearColor.x, data.vector("renderer.clearColor").x);
        const debug = constants.RADIENT_DEBUG_VISUALIZATION.RADIENT_DEBUG_VISUALIZATION_BASE_COLOR;
        assert.equal(view.SetDebugVisualization(debug), OK);
        assert.equal(snapshot().DebugVisualization, debug);
        assert.equal(view.SetIBLEnabled(false), OK);
        assert.equal(snapshot().EnableIBL, false);
    });

    test("all view effect descriptors marshal nested settings and native defaults", t => {
        const {view, snapshot} = fixture(t);
        const [Saturation, Slope, Power, Offset] = data.numbers("renderer.agx");
        const cases = [
            ["Environment", {Intensity: data.number("renderer.environmentIntensity"), Yaw: data.number("renderer.environmentYaw")},
                "Intensity", data.number("renderer.environmentIntensity")],
            ["Skybox", {Exposure: data.number("renderer.skyboxExposure")},
                "Exposure", data.number("renderer.skyboxExposure")],
            ["ToneMapping", {AgX: {Slope}}, "AgX", {Saturation, Slope, Power, Offset}],
            ["Bloom", {Enabled: true, Intensity: data.number("renderer.bloomIntensity")},
                "Intensity", data.number("renderer.bloomIntensity")],
            ["TemporalAntiAliasing", {Enabled: true, TemporalStabilityFactor: data.number("renderer.taaStability")},
                "TemporalStabilityFactor", data.number("renderer.taaStability")],
            ["SSAO", {Enabled: true, EffectRadius: data.number("renderer.ssaoRadius")},
                "EffectRadius", data.number("renderer.ssaoRadius")],
            ["SSR", {HalfResolution: true}, "HalfResolution", true],
            ["SSR", {Enabled: true, MaxTraversalIntersections: data.number("renderer.ssrIntersections")},
                "MaxTraversalIntersections", data.number("renderer.ssrIntersections")],
            ["DepthOfField", {Enabled: true, BokehKernelRingCount: data.number("renderer.dofRings")},
                "BokehKernelRingCount", data.number("renderer.dofRings")],
        ];
        for (const [name, settings, field, expected] of cases) {
            assert.equal(view[`Set${name}`](settings), OK, name);
            assert.deepEqual(snapshot()[name][field], expected, name);
            assert.equal(view[`Set${name}`](settings), NO_CHANGE, name);
        }
    });

    test("transmission filtering defaults to high quality and can be reset", t => {
        const {view, snapshot} = fixture(t);
        const filter = constants.RADIENT_TRANSMISSION_FILTER;
        const standard = {Filter: filter.RADIENT_TRANSMISSION_FILTER_STANDARD};
        assert.equal(snapshot().Transmission.Filter, filter.RADIENT_TRANSMISSION_FILTER_HIGH_QUALITY);
        assert.equal(view.SetTransmission(standard), OK);
        assert.deepEqual(snapshot().Transmission, standard);
        assert.equal(view.SetTransmission(standard), NO_CHANGE);
        assert.equal(view.SetTransmission({Filter: filter.RADIENT_TRANSMISSION_FILTER_COUNT}), INVALID_ARGUMENT);
        assert.deepEqual(snapshot().Transmission, standard);
        assert.equal(view.SetTransmission({}), OK);
        assert.equal(snapshot().Transmission.Filter, filter.RADIENT_TRANSMISSION_FILTER_HIGH_QUALITY);
    });

    test("SSAO quality settings return a copy that supports manual overrides", t => {
        const {view, snapshot} = fixture(t);
        const input = {Enabled: true, EffectRadius: 2, HalfResolution: false};
        const {status, value} = api.ApplyRadientSSAOQualitySettings(
            constants.RADIENT_QUALITY_PROFILE.RADIENT_QUALITY_PROFILE_BALANCED, input);
        assert.equal(status, OK);
        assert.equal(input.HalfResolution, false);
        assert.equal(value.HalfResolution, true);
        assert.equal(value.Enabled, true);
        assert.equal(value.EffectRadius, input.EffectRadius);

        value.SamplesPerSlice = 4;
        assert.equal(view.SetSSAO(value), OK);
        assert.deepEqual(snapshot().SSAO, value);
    });

    test("SSR quality settings return a copy that supports manual overrides", t => {
        const {view, snapshot} = fixture(t);
        const input = {Enabled: true, RoughnessThreshold: 0.5, HalfResolution: false};
        const {status, value} = api.ApplyRadientSSRQualitySettings(
            constants.RADIENT_QUALITY_PROFILE.RADIENT_QUALITY_PROFILE_BALANCED, input);
        assert.equal(status, OK);
        assert.equal(input.HalfResolution, false);
        assert.equal(value.HalfResolution, true);
        assert.equal(value.Enabled, true);
        assert.equal(value.RoughnessThreshold, input.RoughnessThreshold);

        value.MaxTraversalIntersections = data.number("renderer.ssrIntersections");
        assert.equal(view.SetSSR(value), OK);
        assert.deepEqual(snapshot().SSR, value);
    });

    test("TAA quality settings return a copy that supports manual overrides", t => {
        const {view, snapshot} = fixture(t);
        const filter = constants.RADIENT_TAA_HISTORY_FILTER;
        const neighborhood = constants.RADIENT_TAA_CLIPPING_NEIGHBORHOOD;
        const input = {Enabled: true, TemporalStabilityFactor: data.number("renderer.taaStability"),
            HistoryFilter: filter.RADIENT_TAA_HISTORY_FILTER_CATMULL_ROM,
            ClippingNeighborhood: neighborhood.RADIENT_TAA_CLIPPING_NEIGHBORHOOD_FULL_3X3};
        const {status, value} = api.ApplyRadientTAAQualitySettings(
            constants.RADIENT_QUALITY_PROFILE.RADIENT_QUALITY_PROFILE_PERFORMANCE, input);
        assert.equal(status, OK);
        assert.equal(input.HistoryFilter, filter.RADIENT_TAA_HISTORY_FILTER_CATMULL_ROM);
        assert.equal(input.ClippingNeighborhood, neighborhood.RADIENT_TAA_CLIPPING_NEIGHBORHOOD_FULL_3X3);
        assert.equal(value.HistoryFilter, filter.RADIENT_TAA_HISTORY_FILTER_BILINEAR);
        assert.equal(value.ClippingNeighborhood, neighborhood.RADIENT_TAA_CLIPPING_NEIGHBORHOOD_CROSS);
        assert.equal(value.Enabled, true);
        assert.equal(value.TemporalStabilityFactor, input.TemporalStabilityFactor);
        assert.equal(view.SetTemporalAntiAliasing(value), OK);
        assert.deepEqual(snapshot().TemporalAntiAliasing, value);

        value.HistoryFilter = input.HistoryFilter;
        assert.equal(view.SetTemporalAntiAliasing(value), OK);
        assert.deepEqual(snapshot().TemporalAntiAliasing, value);
        value.ClippingNeighborhood = input.ClippingNeighborhood;
        assert.equal(view.SetTemporalAntiAliasing(value), OK);
        assert.deepEqual(snapshot().TemporalAntiAliasing, value);
    });

    test("SSAO resolution, slice count and samples per slice can change independently", t => {
        const {view, snapshot} = fixture(t);
        assert.equal(snapshot().SSAO.SliceCount, 3);
        assert.equal(view.SetSSAO({SliceCount: 2}), OK);
        assert.equal(snapshot().SSAO.SliceCount, 2);
        assert.equal(view.SetSSAO({SliceCount: 2}), NO_CHANGE);
        assert.equal(view.SetSSAO({SliceCount: 1}), INVALID_ARGUMENT);
        assert.equal(snapshot().SSAO.SliceCount, 2);
        assert.equal(snapshot().SSAO.HalfResolution, false);
        assert.equal(view.SetSSAO({SliceCount: 2, HalfResolution: true}), OK);
        assert.equal(snapshot().SSAO.HalfResolution, true);
        assert.equal(view.SetSSAO({SliceCount: 2, HalfResolution: true}), NO_CHANGE);
        assert.equal(snapshot().SSAO.SamplesPerSlice, 3);
        const settings = {SliceCount: 2, HalfResolution: true, SamplesPerSlice: 4};
        assert.equal(view.SetSSAO(settings), OK);
        assert.equal(snapshot().SSAO.SamplesPerSlice, 4);
        assert.equal(view.SetSSAO(settings), NO_CHANGE);
        assert.equal(view.SetSSAO({...settings, SamplesPerSlice: 5}), INVALID_ARGUMENT);
        assert.equal(snapshot().SSAO.SamplesPerSlice, 4);
    });

    test("grid settings round-trip and preserve native defaults", t => {
        const {view, snapshot} = fixture(t);
        const flags = constants.RADIENT_GRID_FLAGS;
        const defaults = snapshot().Grid;
        assert.equal(defaults.Enabled, false);
        assert.equal(defaults.Flags, flags.RADIENT_GRID_FLAG_PLANE_XZ | flags.RADIENT_GRID_FLAG_AXIS_X | flags.RADIENT_GRID_FLAG_AXIS_Z);
        assert.equal(view.SetGrid({Enabled: true}), OK);
        assert.deepEqual(snapshot().Grid, {...defaults, Enabled: true});

        const grid = {
            Enabled: true,
            Flags: flags.RADIENT_GRID_FLAG_PLANE_XY | flags.RADIENT_GRID_FLAG_AXIS_Y,
            MajorLineColor: data.vector("renderer.gridMajorColor"),
            MinorLineColor: data.vector("renderer.gridMinorColor"),
            LineWidth: data.number("renderer.gridLineWidth"),
        };
        assert.equal(view.SetGrid(grid), OK);
        assert.deepEqual(snapshot().Grid, grid);
        assert.equal(view.SetGrid(grid), NO_CHANGE);
    });

    test("outline settings and entity selections round-trip through the view", t => {
        const {engine, scene, view, snapshot, value} = fixture(t);
        const defaults = snapshot().SelectionOutline;
        assert.equal(defaults.Enabled, false);
        assert.equal(defaults.Width, 4);
        const outline = {...defaults, Enabled: true, Width: 2.5,
            OccludedColor: {x: 0.25, y: 0.125, z: 0.5, w: 0.75}};
        assert.equal(view.SetSelectionOutline(outline), OK);
        assert.deepEqual(snapshot().SelectionOutline, outline);
        assert.equal(view.SetSelectionOutline(outline), NO_CHANGE);
        assert.equal(view.SetSelectionOutline({...outline, Width: -1}), INVALID_ARGUMENT);

        const writer = value(engine.CreateSceneWriter(scene));
        const first = writer.CreateEntity({});
        const second = writer.CreateEntity({});
        assert.equal(first.status, OK);
        assert.equal(second.status, OK);
        const entities = new BigUint64Array([second.value, first.value, second.value]);
        assert.equal(view.SetSelectedEntities(entities, entities.length), OK);
        entities.fill(constants.InvalidRadientEntityID);
        assert.equal(view.GetSelectedEntityCount(), 2);
        assert.equal(view.SetSelectedEntities(entities, entities.length), INVALID_ARGUMENT);

        const limited = view.GetSelectedEntities(1);
        assert.equal(limited.status, OK);
        assert.equal(limited.value.NumEntitiesWritten, 1);
        assert.ok(limited.value.pEntities instanceof BigUint64Array);
        assert.deepEqual(Array.from(limited.value.pEntities), [first.value]);
        const selected = view.GetSelectedEntities(3);
        assert.equal(selected.status, OK);
        assert.equal(selected.value.NumEntitiesWritten, 2);
        assert.equal(view.SetSelectedEntities(null, 0), OK);
        assert.equal(view.GetSelectedEntityCount(), 0);
        const empty = view.GetSelectedEntities(1);
        assert.equal(empty.status, OK);
        assert.equal(empty.value.NumEntitiesWritten, 0);
        assert.ok(empty.value.pEntities instanceof BigUint64Array);
        assert.deepEqual(Array.from(empty.value.pEntities), []);
        assert.ok(selected.value.pEntities instanceof BigUint64Array);
        assert.deepEqual(Array.from(selected.value.pEntities), [first.value, second.value]);
    });

    test("texture previews marshal assets, targets and display settings outside a frame", async t => {
        const f = createAssetFixture(t, api, assert, constants, testData);
        const renderer = f.keep(f.value(f.engine.CreateRenderer({})));
        const pRenderTarget = f.keep(f.value(f.engine.CreateRenderTarget({})));
        const pTexture = await f.ready(f.asset(f.manager.LoadTexture({pDataBlob: f.blob(assets["colors.tga"])})));
        // Omitted fields retain their native defaults. Explicit null handles are rejected by JS.
        assert.equal(renderer.RenderTexture({pTexture}), INVALID_ARGUMENT);
        assert.throws(() => renderer.RenderTexture({pTexture, pRenderTarget: null}), TypeError);
        assert.throws(() => renderer.RenderTexture({pTexture: null, pRenderTarget}), TypeError);
        // The native renderer rejects this CPU target because it has no color attachment.
        assert.equal(renderer.RenderTexture({pTexture, pRenderTarget}), INVALID_ARGUMENT);
        assert.equal(renderer.RenderTexture({
            pTexture, pRenderTarget, DstRect: {X: 2, Y: 3, Width: 16, Height: 8},
            Swizzle: {R: constants.RADIENT_TEXTURE_COMPONENT_SWIZZLE.RADIENT_TEXTURE_COMPONENT_SWIZZLE_ZERO,
                A: constants.RADIENT_TEXTURE_COMPONENT_SWIZZLE.RADIENT_TEXTURE_COMPONENT_SWIZZLE_ONE},
            PreserveAspectRatio: false, IsSRGB: true,
        }), INVALID_ARGUMENT);
    });

    test("frame calls marshal times and view references without a GPU", t => {
        const {renderer, view} = fixture(t);
        assert.ok(renderer.BeginFrame({
            Time: data.number("renderer.frameTime"),
            DeltaTime: data.number("renderer.frameDeltaTime"),
        }) >= 0);
        try {
            // A CPU target has no attachment and consequently has zero size.
            assert.equal(renderer.Render({pView: view}), INVALID_ARGUMENT);
            assert.throws(() => renderer.Render({pView: null}), TypeError);
        } finally {
            assert.equal(renderer.EndFrame(), OK);
        }
        assert.ok(renderer.BeginFrame({}) >= 0);
        assert.equal(renderer.EndFrame(), OK);
    });
}
