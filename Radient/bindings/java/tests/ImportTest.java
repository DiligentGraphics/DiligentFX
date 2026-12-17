// Copyright 2026 Diligent Graphics LLC. Licensed under the Apache License, Version 2.0.
package diligent.radient.tests;

import static diligent.radient.Radient.*;
import static diligent.radient.Radient.RADIENT_STATUS.*;
import static diligent.radient.tests.TestSupport.*;

public final class ImportTest {
    private static RadientSceneLoadInfo loadInfo(String file) {
        RadientSceneLoadInfo result = new RadientSceneLoadInfo();
        result.URI = Fixtures.assetPath(file).toString();
        return result;
    }

    private static IRadientSceneImporter importer(AssetFixture f) {
        var result = f.engine.CreateSceneImporter(f.writer);
        return f.value(result.ppImporter, result.returnValue);
    }

    private static void checkNodeMapping(AssetFixture f, IRadientSceneInstantiation instance, long root,
                                         RadientAnimationTargetDesc target) {
        var result = instance.GetState();
        ok(result.returnValue);
        var state = result.State;
        equal(root, state.RootEntity);
        equal(0L, state.SceneIndex);
        equal(1L, state.AnimationEntityMapCount);
        equal(1, state.pAnimationEntityMaps.length);
        var map = state.pAnimationEntityMaps[0];
        descriptorEqual(target.Schema, map.Schema);
        equal(1L, map.MappingCount);
        equal(new long[]{target.Object}, map.pObjects);
        var children = f.scene.GetChildren(root, 0, 1);
        ok(children.returnValue);
        equal(1L, children.NumChildrenWritten);
        equal(children.pChildren, map.pEntities);

        // Managed snapshots must not share native storage.
        map.pEntities[0] = InvalidRadientEntityID;
        var fresh = instance.GetState();
        ok(fresh.returnValue);
        equal(children.pChildren, fresh.State.pAnimationEntityMaps[0].pEntities);
    }

    public static void main(String[] args) {
        run("network resolver factory marshals configuration and engine ownership", () -> {
            RadientNetworkAssetResolverCreateInfo info = new RadientNetworkAssetResolverCreateInfo();
            equal(10000L, info.ConnectTimeoutMs);
            equal(60000L, info.RequestTimeoutMs);
            equal(10L, info.MaxRedirects);
            var created = CreateRadientNetworkAssetResolver(info);
            ok(created.returnValue);
            try (var resolver = created.ppResolver) {
                RadientEngineCreateInfo engineInfo = new RadientEngineCreateInfo();
                engineInfo.Assets.pAssetResolver = resolver;
                try (AssetFixture f = new AssetFixture(engineInfo)) {
                    check(f.engine != null);
                }
            }
            info.RequestTimeoutMs = 0;
            var invalid = CreateRadientNetworkAssetResolver(info);
            equal(RADIENT_STATUS_INVALID_ARGUMENT, invalid.returnValue);
            check(invalid.ppResolver == null);
        });

        run("GLB loading exposes clips and instantiates hierarchy, meshes, and animation bindings", () -> {
            try (AssetFixture f = new AssetFixture()) {
                var loaded = f.manager.LoadScene(loadInfo("animated.glb"));
                var asset = f.ready(f.asset(loaded.ppScene, loaded.returnValue));
                equal(RADIENT_ASSET_TYPE.RADIENT_ASSET_TYPE_SCENE, asset.GetType());
                var desc = asset.GetDesc();
                equal(1L, desc.MeshCount);
                var meshes = asset.GetMeshes(0, 3);
                ok(meshes.returnValue);
                for (var entry : meshes.ppMeshes) f.keep(entry);
                equal(1L, meshes.NumMeshesWritten);
                equal(1, meshes.ppMeshes.length);
                var emptyMeshes = asset.GetMeshes(1, 1);
                ok(emptyMeshes.returnValue);
                equal(0L, emptyMeshes.NumMeshesWritten);
                equal(0, emptyMeshes.ppMeshes.length);
                equal(0L, desc.TextureCount);
                var emptyTextures = asset.GetTextures(0, 1);
                ok(emptyTextures.returnValue);
                equal(0L, emptyTextures.NumTexturesWritten);
                equal(0, emptyTextures.ppTextures.length);
                equal(1L, desc.MaterialCount);
                var materials = asset.GetMaterials(0, 3);
                ok(materials.returnValue);
                for (var entry : materials.ppMaterials) f.keep(entry);
                equal(1L, materials.NumMaterialsWritten);
                equal(1, materials.ppMaterials.length);
                equal(Fixtures.string("import.defaultMaterialName"), materials.ppMaterials[0].GetName());
                check(materials.ppMaterials[0].IsReadOnly());
                var emptyMaterials = asset.GetMaterials(1, 1);
                ok(emptyMaterials.returnValue);
                equal(0L, emptyMaterials.NumMaterialsWritten);
                equal(0, emptyMaterials.ppMaterials.length);
                equal(1L, desc.AnimationClipCount);
                var page = asset.GetAnimationClips(0, 3);
                ok(page.returnValue);
                for (var clip : page.ppClips) f.keep(clip);
                equal(1L, page.NumClipsWritten);
                equal(1, page.ppClips.length);
                var empty = asset.GetAnimationClips(1, 1);
                ok(empty.returnValue);
                equal(0L, empty.NumClipsWritten);
                equal(0, empty.ppClips.length);
                equal(Fixtures.string("import.clipName"), page.ppClips[0].GetDesc().Name);
                equal(Fixtures.string("import.clipName"), page.ppClips[0].GetName());
                var importer = importer(f);
                var createdRegistry = f.engine.CreateAnimationRegistry(f.scene);
                var registry = f.value(createdRegistry.ppRegistry, createdRegistry.returnValue);
                RadientSceneInstantiateInfo info = new RadientSceneInstantiateInfo();
                info.Name = Fixtures.string("import.instanceName");
                info.RootTransform.Position.x = Fixtures.number("import.rootX");
                info.pAnimationRegistry = registry;
                info.SceneIndex = InvalidRadientSceneIndex;
                var instance = importer.InstantiateScene(asset, info);
                ok(instance.returnValue);
                long root = instance.RootEntity;
                ok(importer.ProcessPendingImports());
                var name = f.scene.GetEntityName(root);
                ok(name.returnValue);
                equal(Fixtures.string("import.instanceName"), name.Name);
                var entities = f.sceneEntities(root);
                long node = entities.stream().filter(entity -> {
                    var nodeName = f.scene.GetEntityName(entity);
                    ok(nodeName.returnValue);
                    return Fixtures.string("import.nodeName").equals(nodeName.Name);
                }).findFirst().orElseThrow(() -> new AssertionError("Missing animated node"));
                long meshEntity = entities.stream().filter(entity -> f.hasComponent(entity, RADIENT_COMPONENT_TYPE_MESH))
                    .findFirst().orElseThrow(() -> new AssertionError("Missing mesh entity"));
                var mesh = f.ready(f.mesh(meshEntity));
                equal(null, mesh.GetName());
                var meshDesc = f.meshDesc(mesh);
                equal(3L, meshDesc.pGeometries[0].VertexCount);
                equal(3L, meshDesc.pPrimitives[0].ElementCount);
                var defaultMaterial = meshDesc.pPrimitives[0].pMaterial;
                check(defaultMaterial.IsReadOnly());
                var denied = defaultMaterial.CreateWriter();
                equal(RADIENT_STATUS_INVALID_OPERATION, denied.returnValue);
                check(denied.ppWriter == null);
                var state = registry.GetState();
                // Snapshots own references: retain every entry before asserting its contents.
                for (var entry : state.pEntries) {
                    f.keep(entry.pClip);
                    for (var binding : entry.ppBindings) f.keep(binding);
                }
                equal(1L, state.EntryCount);
                RadientAnimationEvaluateInfo evaluate = new RadientAnimationEvaluateInfo();
                evaluate.Time = Fixtures.number("import.time");
                for (var entry : state.pEntries)
                    for (var binding : entry.ppBindings) ok(binding.Evaluate(evaluate));
                var local = f.scene.GetLocalTransform(node);
                var world = f.scene.GetWorldMatrix(node);
                ok(local.returnValue);
                ok(world.returnValue);
                equal(Fixtures.number("import.localX"), local.Transform.Position.x);
                equal(Fixtures.number("import.worldX"), world.Matrix.Data[12]);
                var bounds = f.scene.ComputeWorldBounds(root);
                ok(bounds.returnValue);
                equal(Fixtures.number("import.worldX"), bounds.Bounds.Min.x);
                equal(Fixtures.number("import.worldX") + 1f, bounds.Bounds.Max.x);
                equal(1f, bounds.Bounds.Max.y);
                equal(0f, bounds.Bounds.Max.z);
                equal(RADIENT_STATUS_NOT_FOUND, f.scene.ComputeWorldBounds(InvalidRadientEntityID).returnValue);
                asset.close();
                equal(Fixtures.number("import.duration"), page.ppClips[0].GetDesc().Duration);
                equal(mesh.GetReference().URI, meshes.ppMeshes[0].GetReference().URI);
                equal(meshDesc.pPrimitives[0].pMaterial.GetReference().URI, materials.ppMaterials[0].GetReference().URI);
            }
        });

        run("OBJ ImportScene marshals both outputs and resolves a relative material library", () -> {
            RadientFilesystemAssetResolverCreateInfo resolverInfo = new RadientFilesystemAssetResolverCreateInfo();
            resolverInfo.BaseDirectory = Fixtures.assetPath("obj/triangle.obj").getParent().getParent().toString();
            var created = CreateRadientFilesystemAssetResolver(resolverInfo);
            ok(created.returnValue);
            var resolver = created.ppResolver;
            try {
                RadientEngineCreateInfo engineInfo = new RadientEngineCreateInfo();
                engineInfo.Assets.pAssetResolver = resolver;
                try (AssetFixture f = new AssetFixture(engineInfo)) {
                    resolver.close(); // Only the engine retains the resolver while the asset loads.
                    var importer = importer(f);
                    RadientSceneLoadInfo load = loadInfo("obj/triangle.obj");
                    load.URI = "obj/triangle.obj";
                    load.ImporterId = "obj";
                    RadientSceneInstantiateInfo info = new RadientSceneInstantiateInfo();
                    info.Name = Fixtures.string("import.objInstanceName");
                    var result = importer.ImportScene(load, info);
                    var asset = f.asset(result.ppScene, result.returnValue);
                    long root = result.RootEntity;
                    check(root != InvalidRadientEntityID);
                    f.ready(asset);
                    ok(importer.ProcessPendingImports());
                    ok(importer.ProcessPendingImports());
                    var sceneDesc = asset.GetDesc();
                    equal(0L, sceneDesc.AnimationClipCount);
                    equal(1L, sceneDesc.MeshCount);
                    var meshes = asset.GetMeshes(0, 1);
                    ok(meshes.returnValue);
                    for (var entry : meshes.ppMeshes) f.keep(entry);
                    equal(1L, meshes.NumMeshesWritten);
                    equal(Fixtures.string("import.objMeshName"), meshes.ppMeshes[0].GetName());
                    equal(1L, sceneDesc.MaterialCount);
                    var materials = asset.GetMaterials(0, 1);
                    ok(materials.returnValue);
                    for (var entry : materials.ppMaterials) f.keep(entry);
                    equal(1L, materials.NumMaterialsWritten);
                    equal(Fixtures.string("import.objMaterialName"), materials.ppMaterials[0].GetName());
                    long entity = f.sceneEntities(root).stream().filter(e -> f.hasComponent(e, RADIENT_COMPONENT_TYPE_MESH))
                        .findFirst().orElseThrow(() -> new AssertionError("Missing OBJ mesh"));
                    var mesh = f.ready(f.mesh(entity));
                    var desc = f.meshDesc(mesh);
                    equal(3L, desc.pGeometries[0].VertexCount);
                    var material = desc.pPrimitives[0].pMaterial;
                    check(material != null);
                    equal(Fixtures.string("import.objMeshName"), mesh.GetName());
                    equal(Fixtures.string("import.objMaterialName"), material.GetName());
                    check(!material.IsReadOnly());
                    var definition = f.keep(material.GetDefinition());
                    check(definition != null);
                    equal(1L, sceneDesc.TextureCount);
                    var textures = asset.GetTextures(0, 3);
                    ok(textures.returnValue);
                    for (var entry : textures.ppTextures) f.keep(entry);
                    equal(1L, textures.NumTexturesWritten);
                    equal(1, textures.ppTextures.length);
                    var textureHandle = f.parameter(definition, RadientStandardMaterialDiffuseTextureName);
                    var selected = material.GetTexture(textureHandle, 0);
                    var diffuse = f.value(selected.ppTexture, selected.returnValue);
                    equal(diffuse.GetReference().URI, textures.ppTextures[0].GetReference().URI);
                    equal(2L, textures.ppTextures[0].GetDesc().Width);
                    var handle = f.parameter(definition, RadientStandardMaterialDiffuseFactorName);
                    float[] value = AssetFixture.floats(f.parameterBytes(material, handle, 16));
                    check(Math.abs(value[1] - Fixtures.number("import.objGreen")) < 1e-6);
                }
            } finally { resolver.close(); }
        });

        run("scene instantiation maps the same animation target to each instance without a registry", () -> {
            try (AssetFixture f = new AssetFixture()) {
                var importer = importer(f);
                var info = new RadientSceneInstantiateInfo();
                var imported = importer.ImportSceneWithInfo(loadInfo("animated.glb"), info);
                f.keep(imported.ppInstantiation);
                var asset = f.asset(imported.ppScene, imported.returnValue);
                check(imported.ppInstantiation != null);
                if (imported.returnValue == RADIENT_STATUS_PENDING) {
                    var pending = imported.ppInstantiation.GetState();
                    equal(RADIENT_STATUS_PENDING, pending.returnValue);
                    equal(imported.RootEntity, pending.State.RootEntity);
                    equal(InvalidRadientSceneIndex, pending.State.SceneIndex);
                    equal(0L, pending.State.AnimationEntityMapCount);
                    equal(null, pending.State.pAnimationEntityMaps);
                }
                f.ready(asset);
                ok(importer.ProcessPendingImports());

                var clips = asset.GetAnimationClips(0, 1);
                ok(clips.returnValue);
                var target = f.keep(clips.ppClips[0]).GetDesc().pTargets[0];
                var instance = importer.InstantiateSceneWithInfo(asset, info);
                f.value(instance.ppInstantiation, instance.returnValue);
                check(imported.RootEntity != instance.RootEntity);
                importer.close();
                asset.close();
                checkNodeMapping(f, imported.ppInstantiation, imported.RootEntity, target);
                checkNodeMapping(f, instance.ppInstantiation, instance.RootEntity, target);
            }
        });

        run("unsupported importers return empty outputs without adding an entity", () -> {
            try (AssetFixture f = new AssetFixture()) {
                var importer = importer(f);
                RadientSceneLoadInfo load = loadInfo("animated.glb");
                load.ImporterId = "missing";
                var result = importer.ImportScene(load, new RadientSceneInstantiateInfo());
                f.keep(result.ppScene);
                equal(RADIENT_STATUS_UNSUPPORTED, result.returnValue);
                equal(null, result.ppScene);
                equal(InvalidRadientEntityID, result.RootEntity);
                var withInfo = importer.ImportSceneWithInfo(load, new RadientSceneInstantiateInfo());
                f.keep(withInfo.ppScene);
                f.keep(withInfo.ppInstantiation);
                equal(RADIENT_STATUS_UNSUPPORTED, withInfo.returnValue);
                equal(null, withInfo.ppScene);
                equal(InvalidRadientEntityID, withInfo.RootEntity);
                equal(null, withInfo.ppInstantiation);
                equal(0L, f.scene.GetRootEntityCount());
            }
        });
    }
}
