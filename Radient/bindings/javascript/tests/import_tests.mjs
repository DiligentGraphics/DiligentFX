import {createAssetFixture} from "./asset_test_helpers.mjs";
import {sceneEntities} from "./import_test_helpers.mjs";

// Both bindings read these exact files. The JS runners preload them into MEMFS.
export const assetFiles = ["animated.glb", "colors.tga", "obj/triangle.obj", "obj/triangle.mtl"];

export function registerTests({test, assert, api, constants, testData, wasm}) {
    const {RADIENT_STATUS_OK: OK, RADIENT_STATUS_PENDING: PENDING, RADIENT_STATUS_UNSUPPORTED: UNSUPPORTED} = constants.RADIENT_STATUS;

    test("GLB loading exposes clips and instantiates hierarchy, meshes, and animation bindings", async t => {
        const f = createAssetFixture(t, api, assert, constants, testData);
        const asset = await f.ready(f.asset(f.manager.LoadScene({URI: "/assets/animated.glb"})));
        assert.equal(asset.GetType(), constants.RADIENT_ASSET_TYPE.RADIENT_ASSET_TYPE_SCENE);
        const desc = asset.GetDesc();
        assert.equal(desc.MeshCount, 1);
        const meshes = f.value(asset.GetMeshes(0, 3));
        meshes.ppMeshes.forEach(f.keep);
        assert.equal(meshes.NumMeshesWritten, 1);
        assert.equal(meshes.ppMeshes.length, 1);
        assert.deepEqual(f.value(asset.GetMeshes(1, 1)), {ppMeshes: [], NumMeshesWritten: 0});
        assert.deepEqual(f.value(asset.GetMeshes(0, 0)), {ppMeshes: [], NumMeshesWritten: 0});
        assert.equal(desc.TextureCount, 0);
        assert.deepEqual(f.value(asset.GetTextures(0, 1)), {ppTextures: [], NumTexturesWritten: 0});
        // The GLB has no authored material. Its primitive uses the shared default.
        assert.equal(desc.MaterialCount, 1);
        const materials = f.value(asset.GetMaterials(0, 3));
        materials.ppMaterials.forEach(f.keep);
        assert.equal(materials.NumMaterialsWritten, 1);
        assert.equal(materials.ppMaterials.length, 1);
        assert.equal(materials.ppMaterials[0].GetName(), f.data.string("import.defaultMaterialName"));
        assert.equal(materials.ppMaterials[0].IsReadOnly(), true);
        assert.deepEqual(f.value(asset.GetMaterials(1, 1)), {ppMaterials: [], NumMaterialsWritten: 0});
        assert.deepEqual(f.value(asset.GetMaterials(0, 0)), {ppMaterials: [], NumMaterialsWritten: 0});
        assert.equal(desc.AnimationClipCount, 1);
        const page = f.value(asset.GetAnimationClips(0, 3));
        page.ppClips.forEach(f.keep);
        assert.equal(page.NumClipsWritten, 1);
        assert.equal(page.ppClips.length, 1);
        assert.deepEqual(f.value(asset.GetAnimationClips(1, 1)), {ppClips: [], NumClipsWritten: 0});
        assert.deepEqual(f.value(asset.GetAnimationClips(0, 0)), {ppClips: [], NumClipsWritten: 0});
        assert.equal(page.ppClips[0].GetDesc().Name, f.data.string("import.clipName"));
        assert.equal(page.ppClips[0].GetName(), f.data.string("import.clipName"));
        const importer = f.keep(f.value(f.engine.CreateSceneImporter(f.writer)));
        const registry = f.keep(f.value(f.engine.CreateAnimationRegistry(f.scene)));
        const root = f.value(importer.InstantiateScene(asset, {
            Name: f.data.string("import.instanceName"), RootTransform: {Position: {x: f.data.number("import.rootX")}}, pAnimationRegistry: registry,
            SceneIndex: constants.InvalidRadientSceneIndex,
        }));
        assert.equal(importer.ProcessPendingImports(), OK);
        assert.equal(f.value(f.scene.GetEntityName(root)), f.data.string("import.instanceName"));
        const entities = sceneEntities(f, root);
        const node = entities.find(entity => f.value(f.scene.GetEntityName(entity)) === f.data.string("import.nodeName"));
        assert.ok(node !== undefined);
        const meshEntity = entities.find(entity => f.value(f.scene.HasComponent(entity, constants.RADIENT_COMPONENT_TYPE_MESH)));
        assert.ok(meshEntity !== undefined);
        const mesh = f.keep(f.value(f.scene.GetMesh(meshEntity)).pMesh);
        await f.ready(mesh);
        assert.equal(mesh.GetName(), null);
        const meshDesc = mesh.GetDesc();
        meshDesc.pPrimitives.forEach(primitive => f.keep(primitive.pMaterial));
        assert.equal(meshDesc.pGeometries[0].VertexCount, 3);
        assert.equal(meshDesc.pPrimitives[0].ElementCount, 3);
        const defaultMaterial = meshDesc.pPrimitives[0].pMaterial;
        assert.equal(defaultMaterial.IsReadOnly(), true);
        assert.equal(defaultMaterial.CreateWriter().status, constants.RADIENT_STATUS.RADIENT_STATUS_INVALID_OPERATION);
        const state = registry.GetState();
        assert.equal(state.EntryCount, 1);
        for (const entry of state.pEntries) {
            f.keep(entry.pClip);
            for (const binding of entry.ppBindings) {
                f.keep(binding);
                assert.equal(binding.Evaluate({Time: f.data.number("import.time")}), OK);
            }
        }
        assert.equal(f.value(f.scene.GetLocalTransform(node)).Position.x, f.data.number("import.localX"));
        assert.equal(f.value(f.scene.GetWorldMatrix(node)).Data[12], f.data.number("import.worldX"));
        const x = f.data.number("import.worldX");
        assert.deepEqual(f.value(f.scene.ComputeWorldBounds(root)), {
            Min: {x, y: 0, z: 0}, Max: {x: x + 1, y: 1, z: 0},
        });
        assert.equal(f.scene.ComputeWorldBounds(constants.InvalidRadientEntityID).status,
            constants.RADIENT_STATUS.RADIENT_STATUS_NOT_FOUND);
        asset.dispose();
        assert.equal(page.ppClips[0].GetDesc().Duration, f.data.number("import.duration"));
        assert.deepEqual(meshes.ppMeshes[0].GetReference(), mesh.GetReference());
        assert.deepEqual(materials.ppMaterials[0].GetReference(), meshDesc.pPrimitives[0].pMaterial.GetReference());
    });

    test("glTF catalogs unused and shared materials, then the default once", async t => {
        const f = createAssetFixture(t, api, assert, constants, testData);
        const path = "/mixed-materials.gltf";
        const attributes = {POSITION: 0};
        wasm.FS.writeFile(path, JSON.stringify({
            asset: {version: "2.0"}, scenes: [{nodes: [0]}], nodes: [{mesh: 0}], scene: 0,
            buffers: [{byteLength: 36, uri: "data:application/octet-stream;base64,AAAAAAAAAAAAAAAAAACAPwAAAAAAAAAAAAAAAAAAgD8AAAAA"}],
            bufferViews: [{buffer: 0, byteLength: 36}],
            accessors: [{bufferView: 0, componentType: 5126, count: 3, type: "VEC3", min: [0, 0, 0], max: [1, 1, 0]}],
            materials: [{name: "Unused"}, {name: "Shared"}],
            meshes: [{primitives: [{attributes}, {attributes, material: 1}, {attributes}, {attributes, material: 1}]}],
        }));
        t.after(() => wasm.FS.unlink(path));
        const asset = await f.ready(f.asset(f.manager.LoadScene({URI: path})));
        assert.equal(asset.GetDesc().MaterialCount, 3);
        const page = f.value(asset.GetMaterials(1, 3));
        page.ppMaterials.forEach(f.keep);
        asset.dispose();
        assert.equal(page.NumMaterialsWritten, 2);
        assert.deepEqual(page.ppMaterials.map(material => material.GetName()), ["Shared", f.data.string("import.defaultMaterialName")]);
        assert.deepEqual(page.ppMaterials.map(material => material.IsReadOnly()), [false, true]);
    });

    test("OBJ ImportScene marshals both outputs and resolves a relative material library", async t => {
        const created = api.CreateRadientFilesystemAssetResolver({BaseDirectory: "/assets"});
        assert.equal(created.status, OK);
        const resolver = created.value;
        t.after(() => resolver?.dispose());
        assert.equal(typeof resolver.OpenAsset, "undefined");
        const f = createAssetFixture(t, api, assert, constants, testData, {Assets: {pAssetResolver: resolver}});
        resolver.dispose(); // The engine must retain the resolver during asynchronous loading.
        const importer = f.keep(f.value(f.engine.CreateSceneImporter(f.writer)));
        const result = importer.ImportScene({URI: "obj/triangle.obj", ImporterId: "obj"}, {Name: f.data.string("import.objInstanceName")});
        assert.ok(result.status === OK || result.status === PENDING);
        const {ppScene: asset, RootEntity: root} = result.value;
        f.keep(asset);
        assert.ok(asset !== null);
        assert.ok(root !== constants.InvalidRadientEntityID);
        await f.ready(asset);
        assert.equal(importer.ProcessPendingImports(), OK);
        assert.equal(importer.ProcessPendingImports(), OK);
        assert.equal(asset.GetDesc().AnimationClipCount, 0);
        assert.equal(asset.GetDesc().MeshCount, 1);
        const meshes = f.value(asset.GetMeshes(0, 1));
        meshes.ppMeshes.forEach(f.keep);
        assert.equal(meshes.NumMeshesWritten, 1);
        assert.equal(meshes.ppMeshes[0].GetName(), f.data.string("import.objMeshName"));
        assert.equal(asset.GetDesc().MaterialCount, 1);
        const materials = f.value(asset.GetMaterials(0, 1));
        materials.ppMaterials.forEach(f.keep);
        assert.equal(materials.NumMaterialsWritten, 1);
        assert.equal(materials.ppMaterials[0].GetName(), f.data.string("import.objMaterialName"));
        const entity = sceneEntities(f, root).find(entity => f.value(f.scene.HasComponent(entity, constants.RADIENT_COMPONENT_TYPE_MESH)));
        assert.ok(entity !== undefined);
        const mesh = await f.ready(f.keep(f.value(f.scene.GetMesh(entity)).pMesh));
        const desc = mesh.GetDesc();
        desc.pPrimitives.forEach(primitive => f.keep(primitive.pMaterial));
        assert.equal(desc.pGeometries[0].VertexCount, 3);
        const material = desc.pPrimitives[0].pMaterial;
        assert.ok(material !== null);
        assert.equal(mesh.GetName(), f.data.string("import.objMeshName"));
        assert.equal(material.GetName(), f.data.string("import.objMaterialName"));
        assert.equal(material.IsReadOnly(), false);
        const definition = f.keep(material.GetDefinition());
        assert.equal(asset.GetDesc().TextureCount, 1);
        const textures = f.value(asset.GetTextures(0, 3));
        textures.ppTextures.forEach(f.keep);
        assert.equal(textures.NumTexturesWritten, 1);
        assert.equal(textures.ppTextures.length, 1);
        assert.deepEqual(f.value(asset.GetTextures(1, 1)), {ppTextures: [], NumTexturesWritten: 0});
        assert.deepEqual(f.value(asset.GetTextures(0, 0)), {ppTextures: [], NumTexturesWritten: 0});
        const textureHandle = f.value(definition.FindParameter(constants.RadientStandardMaterialDiffuseTextureName));
        const diffuse = f.keep(f.value(material.GetTexture(textureHandle, 0)));
        assert.deepEqual(textures.ppTextures[0].GetReference(), diffuse.GetReference());
        assert.equal(textures.ppTextures[0].GetDesc().Width, 2);
        const handle = f.value(definition.FindParameter(constants.RadientStandardMaterialDiffuseFactorName));
        const value = new Float32Array(f.value(material.GetParameter(handle, 16)).buffer);
        assert.ok(Math.abs(value[1] - f.data.number("import.objGreen")) < 1e-6);
    });

    test("scene instantiation maps the same animation target to each instance without a registry", async t => {
        const f = createAssetFixture(t, api, assert, constants, testData);
        const importer = f.keep(f.value(f.engine.CreateSceneImporter(f.writer)));
        const imported = importer.ImportSceneWithInfo({URI: "/assets/animated.glb"}, {});
        const asset = f.keep(imported.value.ppScene);
        f.keep(imported.value.ppInstantiation);
        assert.ok(imported.status === OK || imported.status === PENDING);
        assert.ok(asset !== null && imported.value.ppInstantiation !== null);
        if (imported.status === PENDING) {
            const pending = imported.value.ppInstantiation.GetState();
            assert.equal(pending.status, PENDING);
            assert.equal(pending.value.RootEntity, imported.value.RootEntity);
            assert.equal(pending.value.SceneIndex, constants.InvalidRadientSceneIndex);
            assert.equal(pending.value.AnimationEntityMapCount, 0);
            assert.equal(pending.value.pAnimationEntityMaps, null);
        }
        await f.ready(asset);
        assert.equal(importer.ProcessPendingImports(), OK);

        const clips = f.value(asset.GetAnimationClips(0, 1));
        const target = f.keep(clips.ppClips[0]).GetDesc().pTargets[0];
        const instance = f.value(importer.InstantiateSceneWithInfo(asset, {}));
        f.keep(instance.ppInstantiation);
        assert.ok(imported.value.RootEntity !== instance.RootEntity);
        importer.dispose();
        asset.dispose();
        for (const {RootEntity: root, ppInstantiation} of [imported.value, instance]) {
            const state = f.value(ppInstantiation.GetState());
            assert.equal(state.RootEntity, root);
            assert.equal(state.SceneIndex, 0);
            assert.equal(state.AnimationEntityMapCount, 1);
            assert.equal(state.pAnimationEntityMaps.length, 1);
            const map = state.pAnimationEntityMaps[0];
            assert.deepEqual(map.Schema, target.Schema);
            assert.equal(map.MappingCount, 1);
            assert.ok(map.pObjects instanceof BigUint64Array && map.pEntities instanceof BigUint64Array);
            assert.deepEqual(Array.from(map.pObjects), [target.Object]);
            const children = f.value(f.scene.GetChildren(root, 0, 1));
            assert.equal(children.NumChildrenWritten, 1);
            assert.deepEqual(Array.from(map.pEntities), Array.from(children.pChildren));

            // Managed snapshots must not share native storage.
            map.pEntities[0] = constants.InvalidRadientEntityID;
            const fresh = f.value(ppInstantiation.GetState());
            assert.deepEqual(Array.from(fresh.pAnimationEntityMaps[0].pEntities), Array.from(children.pChildren));
        }
    });

    test("unsupported importers return empty outputs without adding an entity", t => {
        const f = createAssetFixture(t, api, assert, constants, testData);
        const importer = f.keep(f.value(f.engine.CreateSceneImporter(f.writer)));
        const load = {URI: "/assets/animated.glb", ImporterId: "missing"};
        const result = importer.ImportScene(load, {});
        assert.equal(result.status, UNSUPPORTED);
        assert.equal(result.value.ppScene, null);
        assert.equal(result.value.RootEntity, constants.InvalidRadientEntityID);
        const withInfo = importer.ImportSceneWithInfo(load, {});
        f.keep(withInfo.value.ppScene);
        f.keep(withInfo.value.ppInstantiation);
        assert.equal(withInfo.status, UNSUPPORTED);
        assert.deepEqual(withInfo.value, {ppScene: null, RootEntity: constants.InvalidRadientEntityID, ppInstantiation: null});
        assert.equal(f.scene.GetRootEntityCount(), 0);
    });

    test("bindings can copy data into memory grown by the import worker", async t => {
        const f = createAssetFixture(t, api, assert, constants, testData);
        const path = "/worker-growth.gltf";
        const document = {asset: {version: "2.0"}, scenes: [{nodes: [0]}], nodes: [{}], scene: 0};
        // MEMFS holds the file in JavaScript. Reading and parsing it on the
        // import worker forces native allocations larger than the original heap.
        wasm.FS.writeFile(path, JSON.stringify(document) + " ".repeat(wasm.HEAPU8.byteLength));
        t.after(() => wasm.FS.unlink(path));
        const asset = await f.ready(f.asset(f.manager.LoadScene({URI: path})));
        asset.dispose();

        // At a nonzero native address this copy extends past the end of the
        // last exported heap view unless the bindings see the worker's growth.
        const bytes = new Uint8Array(wasm.HEAPU8.byteLength);
        bytes[bytes.length - 1] = 0x79;
        const blob = f.blob(bytes);
        const reader = f.keep(f.value(blob.BeginRead()));
        assert.equal(reader.readByte(bytes.length - 1), 0x79);
    });
}
