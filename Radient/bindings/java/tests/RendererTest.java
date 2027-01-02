// Copyright 2026-2027 Diligent Graphics LLC. Licensed under the Apache License, Version 2.0.
package diligent.radient.tests;

import java.util.Arrays;
import java.util.function.ToIntFunction;
import static diligent.radient.Radient.*;
import static diligent.radient.Radient.RADIENT_STATUS.*;
import static diligent.radient.tests.TestSupport.*;

public final class RendererTest {
    // Same three checks as the JS effect table, with statically typed setters.
    private static <T> void effect(T settings, ToIntFunction<T> setter, Runnable checkSnapshot) {
        ok(setter.applyAsInt(settings));
        checkSnapshot.run();
        equal(RADIENT_STATUS_NO_CHANGE, setter.applyAsInt(settings));
    }

    public static void main(String[] args) {
        run("preview material creation needs a source", () -> {
            try (RendererFixture f = new RendererFixture()) {
                var result = f.renderer.CreatePreviewMaterial(new RadientPreviewMaterialCreateInfo());
                equal(RADIENT_STATUS_INVALID_ARGUMENT, result.returnValue);
                equal(null, result.ppMaterial);
            }
        });

        run("pixel readback requires a GPU-backed engine", () -> {
            try (RendererFixture f = new RendererFixture()) {
                var result = f.engine.CreatePixelReadback();
                equal(RADIENT_STATUS_INVALID_OPERATION, result.returnValue);
                equal(null, result.ppReadback);
                var attribs = new RadientReadPixelsAttribs();
                attribs.pRenderTarget = f.target;
                throwsType(IllegalArgumentException.class, () -> f.renderer.ReadPixels(attribs));
            }
        });

        run("renderer and view descriptors retain interfaces and copy settings", () -> {
            try (RendererFixture f = new RendererFixture()) {
                equal(Fixtures.string("renderer.name"), f.renderer.GetDesc().Name);
                equal(Fixtures.integer("renderer.batchSize"), f.renderer.GetDesc().MultiDrawBatchSize);
                equal(Fixtures.integer("renderer.oitLayerCount"), f.renderer.GetDesc().OITLayerCount);
                RadientRenderTargetDesc expectedTarget = new RadientRenderTargetDesc();
                expectedTarget.Name = Fixtures.string("renderer.targetName");
                descriptorEqual(expectedTarget, f.target.GetDesc());
                RadientExtent2D expectedSize = new RadientExtent2D();
                expectedSize.Width = 0;
                expectedSize.Height = 0;
                descriptorEqual(expectedSize, f.target.GetSize().Size);
                var before = f.snapshot();
                equal(Fixtures.string("renderer.sceneName"), before.pScene.GetDesc().Name);
                equal(Fixtures.string("renderer.targetName"), before.pRenderTarget.GetDesc().Name);
                ok(f.view.SetScene(null));
                ok(f.view.SetRenderTarget(null));
                equal(null, f.snapshot().pScene);
                equal(null, f.snapshot().pRenderTarget);
                equal(Fixtures.string("renderer.sceneName"), before.pScene.GetDesc().Name);
                ok(f.view.SetScene(f.scene));
                ok(f.view.SetRenderTarget(f.target));
                equal(RADIENT_STATUS_NO_CHANGE, f.view.SetScene(f.scene));
                long camera = Fixtures.integer("renderer.camera");
                ok(f.view.SetCamera(camera));
                equal(camera, f.snapshot().Camera);
                var color = Fixtures.vector4("renderer.clearColor");
                ok(f.view.SetClearColor(color));
                color.x = Fixtures.number("renderer.mutatedColorX");
                equal(Fixtures.vector4("renderer.clearColor").x, f.snapshot().ClearColor.x);
                short debug = RADIENT_DEBUG_VISUALIZATION.RADIENT_DEBUG_VISUALIZATION_BASE_COLOR;
                ok(f.view.SetDebugVisualization(debug));
                equal(debug, f.snapshot().DebugVisualization);
                ok(f.view.SetIBLEnabled(false));
                equal(false, f.snapshot().EnableIBL);
            }
        });

        run("all view effect descriptors marshal nested settings and native defaults", () -> {
            try (RendererFixture f = new RendererFixture()) {
                RadientEnvironmentDesc environment = new RadientEnvironmentDesc();
                environment.Intensity = Fixtures.number("renderer.environmentIntensity");
                environment.Yaw = Fixtures.number("renderer.environmentYaw");
                effect(environment, f.view::SetEnvironment,
                    () -> equal(Fixtures.number("renderer.environmentIntensity"), f.snapshot().Environment.Intensity));

                RadientSkyboxDesc skybox = new RadientSkyboxDesc();
                skybox.Exposure = Fixtures.number("renderer.skyboxExposure");
                effect(skybox, f.view::SetSkybox,
                    () -> equal(Fixtures.number("renderer.skyboxExposure"), f.snapshot().Skybox.Exposure));

                float[] agx = Fixtures.floats("renderer.agx"); // Saturation, slope, power, offset.
                equal(4, agx.length);
                RadientToneMappingDesc toneMapping = new RadientToneMappingDesc();
                toneMapping.AgX.Slope = agx[1]; // Leave the other input fields at native defaults.
                RadientToneMappingAgXDesc expectedAgX = new RadientToneMappingAgXDesc();
                expectedAgX.Saturation = agx[0];
                expectedAgX.Slope = agx[1];
                expectedAgX.Power = agx[2];
                expectedAgX.Offset = agx[3];
                effect(toneMapping, f.view::SetToneMapping,
                    () -> descriptorEqual(expectedAgX, f.snapshot().ToneMapping.AgX));

                RadientBloomDesc bloom = new RadientBloomDesc();
                bloom.Enabled = true;
                bloom.Intensity = Fixtures.number("renderer.bloomIntensity");
                effect(bloom, f.view::SetBloom,
                    () -> equal(Fixtures.number("renderer.bloomIntensity"), f.snapshot().Bloom.Intensity));

                RadientTemporalAntiAliasingDesc taa = new RadientTemporalAntiAliasingDesc();
                taa.Enabled = true;
                taa.TemporalStabilityFactor = Fixtures.number("renderer.taaStability");
                effect(taa, f.view::SetTemporalAntiAliasing,
                    () -> equal(Fixtures.number("renderer.taaStability"), f.snapshot().TemporalAntiAliasing.TemporalStabilityFactor));

                RadientSSAODesc ssao = new RadientSSAODesc();
                ssao.Enabled = true;
                ssao.EffectRadius = Fixtures.number("renderer.ssaoRadius");
                effect(ssao, f.view::SetSSAO,
                    () -> equal(Fixtures.number("renderer.ssaoRadius"), f.snapshot().SSAO.EffectRadius));

                RadientSSRDesc ssr = new RadientSSRDesc();
                equal(false, ssr.HalfResolution);
                ssr.HalfResolution = true;
                effect(ssr, f.view::SetSSR, () -> equal(true, f.snapshot().SSR.HalfResolution));
                ssr.Enabled = true;
                ssr.MaxTraversalIntersections = Fixtures.integer("renderer.ssrIntersections");
                effect(ssr, f.view::SetSSR,
                    () -> equal(Fixtures.integer("renderer.ssrIntersections"), f.snapshot().SSR.MaxTraversalIntersections));

                RadientDepthOfFieldDesc dof = new RadientDepthOfFieldDesc();
                dof.Enabled = true;
                dof.BokehKernelRingCount = Fixtures.integer("renderer.dofRings");
                effect(dof, f.view::SetDepthOfField,
                    () -> equal(Fixtures.integer("renderer.dofRings"), f.snapshot().DepthOfField.BokehKernelRingCount));
            }
        });

        run("transmission filtering defaults to high quality and can be reset", () -> {
            try (RendererFixture f = new RendererFixture()) {
                RadientTransmissionDesc transmission = new RadientTransmissionDesc();
                equal(RADIENT_TRANSMISSION_FILTER.RADIENT_TRANSMISSION_FILTER_HIGH_QUALITY, transmission.Filter);
                descriptorEqual(transmission, f.snapshot().Transmission);
                transmission.Filter = RADIENT_TRANSMISSION_FILTER.RADIENT_TRANSMISSION_FILTER_STANDARD;
                effect(transmission, f.view::SetTransmission,
                    () -> descriptorEqual(transmission, f.snapshot().Transmission));
                ok(f.view.SetTransmission(new RadientTransmissionDesc()));
                equal(RADIENT_TRANSMISSION_FILTER.RADIENT_TRANSMISSION_FILTER_HIGH_QUALITY, f.snapshot().Transmission.Filter);
            }
        });

        run("SSAO quality settings return a copy that supports manual overrides", () -> {
            try (RendererFixture f = new RendererFixture()) {
                RadientSSAODesc input = new RadientSSAODesc();
                input.Enabled = true;
                input.EffectRadius = 2.f;
                var result = ApplyRadientSSAOQualitySettings(RADIENT_QUALITY_PROFILE.RADIENT_QUALITY_PROFILE_BALANCED, input);
                ok(result.returnValue);
                equal(false, input.HalfResolution);
                equal(true, result.SSAO.HalfResolution);
                equal(true, result.SSAO.Enabled);
                equal(input.EffectRadius, result.SSAO.EffectRadius);

                result.SSAO.SamplesPerSlice = 4;
                ok(f.view.SetSSAO(result.SSAO));
                descriptorEqual(result.SSAO, f.snapshot().SSAO);
            }
        });

        run("SSR quality settings return a copy that supports manual overrides", () -> {
            try (RendererFixture f = new RendererFixture()) {
                RadientSSRDesc input = new RadientSSRDesc();
                input.Enabled = true;
                input.RoughnessThreshold = 0.5f;
                var result = ApplyRadientSSRQualitySettings(RADIENT_QUALITY_PROFILE.RADIENT_QUALITY_PROFILE_BALANCED, input);
                ok(result.returnValue);
                equal(false, input.HalfResolution);
                equal(true, result.SSR.HalfResolution);
                equal(true, result.SSR.Enabled);
                equal(input.RoughnessThreshold, result.SSR.RoughnessThreshold);

                result.SSR.MaxTraversalIntersections = Fixtures.integer("renderer.ssrIntersections");
                ok(f.view.SetSSR(result.SSR));
                descriptorEqual(result.SSR, f.snapshot().SSR);
            }
        });

        run("TAA quality settings return a copy that supports manual overrides", () -> {
            try (RendererFixture f = new RendererFixture()) {
                RadientTemporalAntiAliasingDesc input = new RadientTemporalAntiAliasingDesc();
                input.Enabled = true;
                input.TemporalStabilityFactor = Fixtures.number("renderer.taaStability");
                var result = ApplyRadientTAAQualitySettings(RADIENT_QUALITY_PROFILE.RADIENT_QUALITY_PROFILE_PERFORMANCE, input);
                ok(result.returnValue);
                equal(RADIENT_TAA_HISTORY_FILTER.RADIENT_TAA_HISTORY_FILTER_CATMULL_ROM, input.HistoryFilter);
                equal(RADIENT_TAA_CLIPPING_NEIGHBORHOOD.RADIENT_TAA_CLIPPING_NEIGHBORHOOD_FULL_3X3, input.ClippingNeighborhood);
                equal(RADIENT_TAA_HISTORY_FILTER.RADIENT_TAA_HISTORY_FILTER_BILINEAR, result.TAA.HistoryFilter);
                equal(RADIENT_TAA_CLIPPING_NEIGHBORHOOD.RADIENT_TAA_CLIPPING_NEIGHBORHOOD_CROSS, result.TAA.ClippingNeighborhood);
                equal(true, result.TAA.Enabled);
                equal(input.TemporalStabilityFactor, result.TAA.TemporalStabilityFactor);
                ok(f.view.SetTemporalAntiAliasing(result.TAA));
                descriptorEqual(result.TAA, f.snapshot().TemporalAntiAliasing);

                result.TAA.HistoryFilter = input.HistoryFilter;
                ok(f.view.SetTemporalAntiAliasing(result.TAA));
                descriptorEqual(result.TAA, f.snapshot().TemporalAntiAliasing);
                result.TAA.ClippingNeighborhood = input.ClippingNeighborhood;
                ok(f.view.SetTemporalAntiAliasing(result.TAA));
                descriptorEqual(result.TAA, f.snapshot().TemporalAntiAliasing);
            }
        });

        run("SSAO resolution, slice count and samples per slice can change independently", () -> {
            try (RendererFixture f = new RendererFixture()) {
                RadientSSAODesc ssao = new RadientSSAODesc();
                equal(false, ssao.HalfResolution);
                ssao.HalfResolution = true;
                effect(ssao, f.view::SetSSAO, () -> equal(true, f.snapshot().SSAO.HalfResolution));
                equal(3L, ssao.SliceCount);
                ssao.SliceCount = 2;
                effect(ssao, f.view::SetSSAO, () -> equal(2L, f.snapshot().SSAO.SliceCount));
                ssao.SliceCount = 1;
                equal(RADIENT_STATUS_INVALID_ARGUMENT, f.view.SetSSAO(ssao));
                equal(2L, f.snapshot().SSAO.SliceCount);
                ssao.SliceCount = 2;
                equal(3L, ssao.SamplesPerSlice);
                ssao.SamplesPerSlice = 4;
                effect(ssao, f.view::SetSSAO, () -> equal(4L, f.snapshot().SSAO.SamplesPerSlice));
                ssao.SamplesPerSlice = 5;
                equal(RADIENT_STATUS_INVALID_ARGUMENT, f.view.SetSSAO(ssao));
                equal(4L, f.snapshot().SSAO.SamplesPerSlice);
            }
        });

        run("grid settings round-trip and preserve native defaults", () -> {
            try (RendererFixture f = new RendererFixture()) {
                RadientGridDesc grid = new RadientGridDesc();
                descriptorEqual(grid, f.snapshot().Grid);
                equal(false, grid.Enabled);
                equal(RADIENT_GRID_FLAGS.RADIENT_GRID_FLAG_PLANE_XZ | RADIENT_GRID_FLAGS.RADIENT_GRID_FLAG_AXIS_X |
                    RADIENT_GRID_FLAGS.RADIENT_GRID_FLAG_AXIS_Z, grid.Flags);
                grid.Enabled = true;
                ok(f.view.SetGrid(grid));
                descriptorEqual(grid, f.snapshot().Grid);

                grid.Flags = RADIENT_GRID_FLAGS.RADIENT_GRID_FLAG_PLANE_XY | RADIENT_GRID_FLAGS.RADIENT_GRID_FLAG_AXIS_Y;
                grid.MajorLineColor = Fixtures.vector3("renderer.gridMajorColor");
                grid.MinorLineColor = Fixtures.vector3("renderer.gridMinorColor");
                grid.LineWidth = Fixtures.number("renderer.gridLineWidth");
                effect(grid, f.view::SetGrid, () -> descriptorEqual(grid, f.snapshot().Grid));
            }
        });

        run("outline settings and entity selections round-trip through the view", () -> {
            try (RendererFixture f = new RendererFixture()) {
                RadientSelectionOutlineDesc outline = new RadientSelectionOutlineDesc();
                descriptorEqual(outline, f.snapshot().SelectionOutline);
                equal(false, outline.Enabled);
                equal(4.f, outline.Width);
                outline.Enabled = true;
                outline.Width = 2.5f;
                outline.OccludedColor.x = 0.25f;
                outline.OccludedColor.y = 0.125f;
                outline.OccludedColor.z = 0.5f;
                outline.OccludedColor.w = 0.75f;
                effect(outline, f.view::SetSelectionOutline, () -> descriptorEqual(outline, f.snapshot().SelectionOutline));
                outline.Width = -1;
                equal(RADIENT_STATUS_INVALID_ARGUMENT, f.view.SetSelectionOutline(outline));

                var createdWriter = f.engine.CreateSceneWriter(f.scene);
                try (var writer = createdWriter.ppWriter) {
                    ok(createdWriter.returnValue);
                    var first = writer.CreateEntity(new RadientEntityDesc());
                    var second = writer.CreateEntity(new RadientEntityDesc());
                    ok(first.returnValue);
                    ok(second.returnValue);
                    long[] entities = {second.Entity, first.Entity, second.Entity};
                    ok(f.view.SetSelectedEntities(entities, entities.length));
                    Arrays.fill(entities, InvalidRadientEntityID);
                    equal(2L, f.view.GetSelectedEntityCount());
                    equal(RADIENT_STATUS_INVALID_ARGUMENT, f.view.SetSelectedEntities(entities, entities.length));

                    var limited = f.view.GetSelectedEntities(1);
                    ok(limited.returnValue);
                    equal(1L, limited.NumEntitiesWritten);
                    equal(new long[]{first.Entity}, limited.pEntities);
                    var selected = f.view.GetSelectedEntities(3);
                    ok(selected.returnValue);
                    equal(2L, selected.NumEntitiesWritten);
                    ok(f.view.SetSelectedEntities(null, 0));
                    equal(0L, f.view.GetSelectedEntityCount());
                    var empty = f.view.GetSelectedEntities(1);
                    ok(empty.returnValue);
                    equal(0L, empty.NumEntitiesWritten);
                    equal(new long[0], empty.pEntities);
                    equal(new long[]{first.Entity, second.Entity}, selected.pEntities);
                }
            }
        });

        run("texture previews marshal assets, targets and display settings outside a frame", () -> {
            try (AssetFixture f = new AssetFixture()) {
                var created = f.engine.CreateRenderer(new RadientRendererDesc());
                var renderer = f.value(created.ppRenderer, created.returnValue);
                var createdTarget = f.engine.CreateRenderTarget(new RadientRenderTargetDesc());
                var target = f.value(createdTarget.ppTarget, createdTarget.returnValue);
                RadientTextureLoadInfo info = new RadientTextureLoadInfo();
                info.pDataBlob = f.blob(Fixtures.assetBytes("colors.tga"));
                var loaded = f.manager.LoadTexture(info);

                RadientRenderTextureAttribs preview = new RadientRenderTextureAttribs();
                descriptorEqual(new RadientRect(), preview.DstRect);
                descriptorEqual(new RadientTextureComponentMapping(), preview.Swizzle);
                equal(true, preview.PreserveAspectRatio);
                equal(false, preview.IsSRGB);
                preview.pTexture = f.ready(f.asset(loaded.ppTexture, loaded.returnValue));
                throwsType(IllegalArgumentException.class, () -> renderer.RenderTexture(preview));
                preview.pRenderTarget = target;
                // The native renderer rejects this CPU target because it has no color attachment.
                equal(RADIENT_STATUS_INVALID_ARGUMENT, renderer.RenderTexture(preview));
                preview.DstRect.X = 2;
                preview.DstRect.Y = 3;
                preview.DstRect.Width = 16;
                preview.DstRect.Height = 8;
                preview.Swizzle.R = RADIENT_TEXTURE_COMPONENT_SWIZZLE.RADIENT_TEXTURE_COMPONENT_SWIZZLE_ZERO;
                preview.Swizzle.A = RADIENT_TEXTURE_COMPONENT_SWIZZLE.RADIENT_TEXTURE_COMPONENT_SWIZZLE_ONE;
                preview.PreserveAspectRatio = false;
                preview.IsSRGB = true;
                equal(RADIENT_STATUS_INVALID_ARGUMENT, renderer.RenderTexture(preview));
                preview.pTexture = null;
                throwsType(IllegalArgumentException.class, () -> renderer.RenderTexture(preview));
            }
        });

        run("frame calls marshal times and view references without a GPU", () -> {
            try (RendererFixture f = new RendererFixture()) {
                RadientFrameAttribs frame = new RadientFrameAttribs();
                frame.Time = Double.parseDouble(Fixtures.string("renderer.frameTime"));
                frame.DeltaTime = Double.parseDouble(Fixtures.string("renderer.frameDeltaTime"));
                check(f.renderer.BeginFrame(frame) >= 0);
                try {
                    // A CPU target has no attachment and consequently has zero size.
                    RadientRenderAttribs render = new RadientRenderAttribs();
                    render.pView = f.view;
                    equal(RADIENT_STATUS_INVALID_ARGUMENT, f.renderer.Render(render));
                    render.pView = null;
                    throwsType(IllegalArgumentException.class, () -> f.renderer.Render(render));
                } finally {
                    ok(f.renderer.EndFrame());
                }
                check(f.renderer.BeginFrame(new RadientFrameAttribs()) >= 0);
                ok(f.renderer.EndFrame());
            }
        });
    }
}
