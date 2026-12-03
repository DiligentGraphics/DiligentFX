import {readFixtures} from "./fixtures.mjs";
import {createSceneFixture} from "./scene_test_helpers.mjs";

export function registerTests({test, assert, api, constants, testData}) {
    const data = readFixtures(testData);
    const {
        RADIENT_STATUS_OK: OK,
        RADIENT_STATUS_NO_CHANGE: NO_CHANGE,
        RADIENT_STATUS_NOT_FOUND: NOT_FOUND,
        RADIENT_STATUS_OUT_OF_DATE: OUT_OF_DATE,
    } = constants.RADIENT_STATUS;
    const {RADIENT_ENTITY_FLAG_VISIBLE: VISIBLE, RADIENT_ENTITY_FLAG_NONE: NONE} = constants.RADIENT_ENTITY_FLAGS;
    const invalid = constants.InvalidRadientEntityID;

    test("engine resource configuration accepts partial descriptors and validates integer types", t => {
        for (const Resources of [{}, {VertexPoolSize: data.number("resources.VertexPoolSize"), MaxIndexBufferSize: BigInt(data.string("resources.MaxIndexBufferSize"))}]) {
            const result = api.CreateRadientEngine({WorkerThreadCount: 1, Resources});
            t.after(() => result.value?.dispose());
            assert.equal(result.status, OK);
            assert.ok(result.value !== null);
            result.value.dispose();
        }
        assert.throws(() => api.CreateRadientEngine({Resources: {MaxIndexBufferSize: 4096}}), TypeError);
        assert.throws(() => api.CreateRadientEngine({Resources: {TextureAtlasSize: 64n}}), TypeError);
        assert.throws(() => api.CreateRadientEngine({Resources: {VertexPoolSize: -1}}), RangeError);
    });

    test("scene and entity names are copied, with native defaults and 64-bit IDs", t => {
        const {engine, scene, writer, value} = createSceneFixture(t, api, assert, OK, data.string("scene.name"));
        assert.deepEqual(scene.GetDesc(), {Name: data.string("scene.name")});
        const desc = {Name: data.string("scene.entityName")};
        const entity = value(writer.CreateEntity(desc));
        desc.Name = "changed JS descriptor";
        assert.equal(typeof entity, "bigint");
        assert.ok(entity !== invalid);
        assert.equal(scene.IsEntityAlive(entity), OK);
        assert.equal(value(scene.GetParent(entity)), invalid);
        assert.equal(value(scene.GetEntityFlags(entity)), VISIBLE);
        assert.equal(value(scene.GetEntityOwnVisibility(entity)), true);
        assert.deepEqual(value(scene.GetLocalTransform(entity)), {
            Position: {x: 0, y: 0, z: 0}, Rotation: {x: 0, y: 0, z: 0, w: 1}, Scale: {x: 1, y: 1, z: 1},
        });
        const name = value(scene.GetEntityName(entity));
        assert.equal(name, data.string("scene.entityName"));
        assert.equal(writer.SetEntityName(entity, data.string("scene.renamed")), OK);
        assert.equal(value(scene.GetEntityName(entity)), data.string("scene.renamed"));
        assert.equal(name, data.string("scene.entityName"));
        assert.equal(writer.SetEntityName(entity, data.string("scene.renamed")), NO_CHANGE);
        assert.equal(writer.SetEntityName(entity, null), OK);
        assert.equal(value(scene.GetEntityName(entity)), "");
    });

    test("hierarchy enumeration copies written IDs and subtree destruction invalidates handles", t => {
        const {scene, writer, value} = createSceneFixture(t, api, assert, OK);
        const root = value(writer.CreateEntity({}));
        const other = value(writer.CreateEntity({}));
        const first = value(writer.CreateEntity({Parent: root}));
        const second = value(writer.CreateEntity({Parent: root}));
        assert.equal(scene.GetRootEntityCount(), 2);
        const empty = value(scene.GetRootEntities(0));
        assert.equal(empty.NumEntitiesWritten, 0);
        assert.equal(empty.pEntities.length, 0);
        const limited = value(scene.GetRootEntities(1));
        assert.equal(limited.NumEntitiesWritten, 1);
        assert.deepEqual(Array.from(limited.pEntities), [root]);
        const roots = value(scene.GetRootEntities(5));
        assert.equal(roots.NumEntitiesWritten, 2);
        assert.ok(roots.pEntities instanceof BigUint64Array);
        assert.deepEqual(Array.from(roots.pEntities), [root, other]);
        assert.equal(value(scene.GetParent(second)), root);
        assert.equal(value(scene.GetChildCount(root)), 2);
        const children = value(scene.GetChildren(root, 0, 5));
        assert.equal(children.NumChildrenWritten, 2);
        assert.deepEqual(Array.from(children.pChildren), [first, second]);
        const page = value(scene.GetChildren(root, 1, 1));
        assert.equal(page.NumChildrenWritten, 1);
        assert.deepEqual(Array.from(page.pChildren), [second]);
        assert.equal(writer.DestroyEntity(root), OK);
        for (const entity of [root, first, second]) {
            assert.equal(scene.IsEntityAlive(entity), NOT_FOUND);
        }
        assert.deepEqual(scene.GetEntityName(first), {status: NOT_FOUND, value: null});
        assert.equal(scene.IsEntityAlive(other), OK);
        assert.deepEqual(Array.from(children.pChildren), [first, second]);
        assert.deepEqual(Array.from(roots.pEntities), [root, other]);
        assert.deepEqual(Array.from(value(scene.GetRootEntities(5)).pEntities), [other]);
    });

    test("nested transforms, matrix snapshots, revisions, and default reparenting cross the binding", t => {
        const {scene, writer, value} = createSceneFixture(t, api, assert, OK);
        const parent = value(writer.CreateEntity({Transform: {Position: data.vector("scene.parentPosition")}}));
        const child = value(writer.CreateEntity({Parent: parent}));
        const revisions = scene.GetSceneRevisions();
        const transform = {Position: data.vector("scene.childPosition"), Scale: data.vector("scene.childScale")};
        assert.equal(writer.SetLocalTransform(child, transform), OK);
        transform.Position.x = 999;
        assert.equal(value(scene.GetLocalTransform(child)).Position.x, data.vector("scene.childPosition").x);
        assert.equal(typeof revisions.Transforms, "bigint");
        assert.ok(scene.GetSceneRevisions().Transforms > revisions.Transforms);
        assert.equal(revisions.Hierarchy, 2n);
        assert.equal(scene.GetSceneRevisions().Hierarchy, revisions.Hierarchy);
        assert.equal(scene.GetCachedWorldMatrix(child).status, OUT_OF_DATE);
        assert.equal(writer.CommitChanges(), OK);
        const expected = data.numbers("scene.worldMatrix");
        const snapshot = value(scene.GetWorldMatrix(child));
        assert.ok(snapshot.Data instanceof Float32Array);
        assert.deepEqual(Array.from(snapshot.Data), expected);
        assert.deepEqual(Array.from(value(scene.GetCachedWorldMatrix(child)).Data), expected);
        snapshot.Data[12] = 999;
        assert.deepEqual(Array.from(value(scene.GetWorldMatrix(child)).Data), expected);
        assert.equal(writer.SetParent(child, invalid), OK); // Native default: keep world transform.
        assert.equal(scene.GetSceneRevisions().Hierarchy, revisions.Hierarchy + 1n);
        assert.equal(value(scene.GetParent(child)), invalid);
        assert.deepEqual(Array.from(value(scene.GetWorldMatrix(child)).Data), expected);
        assert.equal(writer.SetParent(child, parent, false), OK);
        assert.equal(value(scene.GetWorldMatrix(child)).Data[12], data.number("scene.reparentedWorldX"));
    });

    test("visibility edits and cached queries preserve native status and boolean semantics", t => {
        const {scene, writer, value} = createSceneFixture(t, api, assert, OK);
        const parent = value(writer.CreateEntity({}));
        const child = value(writer.CreateEntity({Parent: parent}));
        assert.equal(writer.CommitChanges(), OK);
        assert.equal(writer.SetEntityOwnVisibility(parent, false), OK);
        assert.equal(scene.GetCachedEntityEffectiveVisibility(child).status, OUT_OF_DATE);
        assert.equal(value(scene.GetEntityOwnVisibility(child)), true);
        assert.equal(value(scene.GetEntityEffectiveVisibility(child)), false);
        // Preserve the original Java restoration/cached-query check as well.
        assert.equal(writer.SetEntityOwnVisibility(parent, true), OK);
        assert.equal(writer.CommitChanges(), OK);
        assert.equal(value(scene.GetCachedEntityEffectiveVisibility(child)), true);
        assert.equal(writer.SetEntityOwnVisibility(parent, false), OK);
        assert.equal(writer.SetEntityFlags(parent, VISIBLE), OK);
        assert.equal(writer.SetEntityFlags(child, NONE), OK);
        assert.equal(writer.CommitChanges(), OK);
        assert.equal(value(scene.GetCachedEntityEffectiveVisibility(parent)), true);
        assert.equal(value(scene.GetCachedEntityEffectiveVisibility(child)), false);
        assert.equal(value(scene.GetEntityFlags(child)), NONE);
    });

    test("borrowed scene wrappers retain the native scene after other owners are disposed", t => {
        const {engine, scene, writer, value} = createSceneFixture(t, api, assert, OK, data.string("scene.retainedName"));
        const entity = value(writer.CreateEntity({Name: data.string("scene.retainedEntityName")}));
        const retained = writer.GetScene();
        t.after(() => retained.dispose());
        writer.dispose();
        scene.dispose();
        engine.dispose();
        assert.throws(() => scene.GetDesc(), /disposed/);
        assert.equal(retained.IsEntityAlive(entity), OK);
        assert.deepEqual(retained.GetDesc(), {Name: data.string("scene.retainedName")});
        assert.equal(value(retained.GetEntityName(entity)), data.string("scene.retainedEntityName"));
        retained.dispose();
        assert.throws(() => retained.GetDesc(), /disposed/);
    });
}
